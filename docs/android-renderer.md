# Android renderer — inventario D3D9→Metal y camino a primer frame real

Alcance: solo inventario y propuesta de prueba. No se implementa backend nuevo ni stubs.
Contrato de integración: destino por defecto macOS sin cambios; nuevo destino
`android-aarch64` con Clang/LLD + NDK y biblioteca `libgta_sa_native.so`;
fixture propio independiente del juego (el coordinador integra).

## 1. Frontera real invitado→host (símbolos y archivos)

La frontera es `IDirect3D9 / IDirect3DDevice9 / IDirect3DSwapChain9` del invitado
x86-32 contra `ma::gfx::Renderer` + `platform::metal_layer`, todo en:

- `host/src/gfx/d3d9.cpp` (~3026 líneas): única implementación D3D9.
  - `direct3d_create9` (l. 2971) → envuelve `g_d3d_iface` (l. 2950).
  - `d3d_create_device` (l. 2911): lee `D3DPRESENT_PARAMETERS` del invitado a
    `Device::present` (`std::memcpy`, l. 2920), loguea `CreateDevice … requested
    WxH fmt=… windowed=…` (l. 2927), crea el backend con
    `Renderer::create_metal(options)` (l. 2935) y llama `setup_swap_chain` (l. 2944).
  - `setup_swap_chain` (l. 1572): crea `backbuffer` / `auto_depth` vía
    `make_target_surface`, `rebind`, `reset_state`, `full_viewport` (l. 1563) y
    ata la superficie nativa con `d.renderer->set_layer(platform::metal_layer(d.window))`
    (l. 1615). Log `[D3D9] swap chain WxH …` (l. 1616).
  - `dev_present` (l. 1631) / `sc_present` (l. 982): `renderer->present(bb->gpu)`
    (l. 1637), `perf::frame_presented()`, log cada frame 1/10/600
    (l. 1638–1651), `camera::apply_pins`, `calls::apply_calls`,
    `platform::pump_events()`, salida tras `--exit-after-frames` (l. 1652–1668).
  - Dispositivo y recursos: `struct Device` (l. 360), `struct Texture` (l. 275),
    `struct Surface` (l. 297), `struct SwapChain` (l. 347), `Device* g_device`
    (l. 395). Métodos COM relevantes: `dev_reset` (l. 1620),
    `dev_begin_scene` / `dev_end_scene`, `dev_draw_primitive`,
    `dev_draw_primitive_up`, `dev_set_stream_source(_freq)`, `dev_set_indices`,
    `dev_set_texture`, `dev_set_texture_stage_state`, `dev_create_texture`
    (tabla `g_device_iface`, l. ~2635–2723).
- `host/src/gfx/renderer.hpp`: interfaz portable del backend.
  `class Renderer` (l. 150), `create_metal` (l. 154), `set_layer` (l. 156),
  `create/destroy_texture`, `upload`, `create/update_buffer`, `set_targets`,
  `clear`, `draw(const DrawCall&)`, `draw_light_pools`, `stretch`,
  `generate_mipmaps`, `read_back`, `present` (l. 174),
  `present_image` (l. 175, solo vídeo, no es frame del juego).
  `DrawCall` (l. 79) + `PipelineKey/ShaderKey` (`ff.hpp`) es el loteo real.
- `host/src/gfx/renderer_metal.mm` (~1471 líneas): único backend.
  Imports Apple (l. 3–7): `CoreGraphics`, `Foundation`, `ImageIO`, `Metal`,
  `QuartzCore/CAMetalLayer.h`. `class MetalRenderer` (l. 263).
  `present` (l. 848) → `show(bb)` (l. 889): `nextDrawable` (l. 893),
  quad a pantalla con `quad_pipeline` + `drawPrimitives TriangleStrip` (l. 915),
  `presentDrawable` (l. 917). Captura PNG vía `ImageIO` (`write_png`, `capture`
  l. 922). `compile_msl` declarado en `renderer.hpp` (l. 148).
- `host/src/platform/window.{hpp,mm}`: `metal_layer(hwnd)` (`window.hpp` l. 44;
  `window.mm` l. 743: devuelve `view.layer`). `MAView makeBackingLayer` crea la
  `CAMetalLayer` (`window.mm` l. 238, `pixelFormat BGRA8Unorm`,
  `framebufferOnly YES`). `pump_events` (l. ~752) se llama en cada `Present`.
- `host/CMakeLists.txt`: compila `gfx/renderer_metal.mm` + `platform/window.mm`
  (l. 60–61) con `-fobjc-arc` (l. 67) y enlaza `-framework CoreGraphics AppKit
  Metal QuartzCore ImageIO …` (l. 92). Raíz `CMakeLists.txt:8` exige
  Apple/arm64 hoy: todo lo anterior es el bloqueo Apple.

## 2. Formatos BC/DXT, shaders SM→MSL, superficies y Present

- `host/src/gfx/formats.{hpp,cpp}`: `enum class GpuFormat { bgra8, bc1, bc2,
  bc3, depth }` (`formats.hpp` l. 8). `format_info` (`formats.cpp` l. 24):
  `DXT1→bc1`, `DXT2/3→bc2`, `DXT4/5→bc3` (l. 60–79);
  `D16/D24S8/D24X8/D24X4S4/D15S1/D32/…→depth` (l. 80–92);
  `A8R8G8B8/X8R8G8B8/R5G6B5/…/A8L8` → textura con/sin conversión.
  `level_pitch/level_rows/full_mip_count` (l. 99–122).
  `needs_conversion` (l. 124, todo salvo `A8R8G8B8` y comprimidos) y
  `convert_to_bgra8` (l. 126, CPU, solo no-comprimidos: no hay decodificador BC
  en host; BC viaja comprimido a la GPU).
- Metal (`renderer_metal.mm` l. 130–136): `bc1→BC1_RGBA`, `bc2→BC2_RGBA`,
  `bc3→BC3_RGBA`, `depth→Depth32Float_Stencil8`, resto `BGRA8Unorm`.
  Cubos, `usage RenderTarget`, swizzle L8/A8 (`MTLTextureSwizzle…`, l. 326)
  también viven aquí. Sin BC en el SoC destino hay que transcodificar o caer a
  RGBA (trabajo nuevo, fuera de alcance de este doc).
- Shaders: `gfx/sm.hpp` (`Program`, l. 182; `parse/disassemble`,
  `vertex_function/fragment_function`, registro por hash).
  `gfx/sm_msl.cpp`: `Translator::vertex` (l. 43) y `::fragment` (l. 97)
  rechazan `vs_3_0` (l. 48), `ps_3_0` (l. 102) y `writes_depth` (l. 104);
  más rechazos (`sm_msl.cpp` l. ~335–644: MRT, direccionamiento relativo de
  destino, predicados, `ret` en bloque). `gfx/ff.cpp` `generate_msl` (l. 904,
  preámbulo `#include <metal_stdlib>` l. 679) genera el par VS+FS a partir de
  `ShaderKey` (`ff.hpp` l. 133: estados FF + `vs/ps_program` + varyings +
  8 stages). D3D9 sin shader (`skipped_shader_draws`, `d3d9.cpp` l. 388,
  1081–1091) se salta el draw con `log_once`.
- Superficies/Present: `CreateTexture` rechaza formato no soportado
  (`d3d9.cpp` l. 1705 `log_once`); `CheckDeviceFormat`,
  `CheckDepthStencilMatch`, `CheckDeviceMultiSampleType` (~l. 2880–2899)
  modelan capacidades. `SetRenderTarget(idx>0)` se ignora (l. 1960),
  `CreateVolumeTexture` se rechaza (l. 1754). `read_back` solo se usa para
  superficies lockables de sistema, no para el camino principal.
  `dev_get_back_buffer` solo acepta `index==0` (l. 1671).

## 3. Vulkan vs GLES con el código actual (sin contar pantalla de prueba)

Todo `d3d9.cpp` (máquina de estados, `FixedFunctionState`, `build_pipeline_key`,
`build_uniforms`, `sm::parse`, `formats.*`) es portable y se reutiliza en
ambos. Lo Apple-bloqueado es solo: `renderer_metal.mm`, `window.mm`
(`CAMetalLayer`), `compile_msl` y los frameworks de `host/CMakeLists.txt`.
`generate_msl` (`ff.cpp`) y `sm_msl.cpp` son MSL-únicos: ambos caminos exigen
un traductor nuevo (SPIR-V para Vulkan desde `sm::Program`; GLSL ES para GLES).

- Vulkan: el modelo de `MetalRenderer` (command buffer, encoders, cachés de
  pipelines por `PipelineKey`/`ShaderKey` con hash, descriptores de
  samplers/vértices) mapea 1:1 a `VkPipeline`/`VkDescriptorSet`/render-pass.
  BC1–3 tienen equivalentes directos (`VK_FORMAT_BC*_UNORM_BLOCK`), pero en
  Android exigen `textureCompressionBC`, no garantizado en móviles (verificar
  por dispositivo; si falta, transcodificar a ETC2/ASTC o RGBA). Swapchain
  (`ANativeWindow` + `VkSurfaceKHR`), sincronización y validación son trabajo
  nuevo, con buena herramienta (validation layers, RenderDoc).
- GLES: swapchain EGL + `ANativeWindow` más simple que Vulkan, pero el resto es
  más costoso: sin BC en la mayoría de SoCs (`EXT_texture_compression_s3tc`
  ausente ⇒ decodificar/transcodificar en `upload`), traductor MSL→GLSL ES con
  más impedancia (varyings empaquetados, límites de samplers/uniformes,
  `depth` D24S8→OES_depth24 o RGBA, cubos, `generate_mipmaps` manual) y el
  modelo de estado fijo de GLES choca con el batching por `PipelineKey`.

Decisión: **Vulkan como vía primaria al primer frame real** (reutiliza el 100 %
de la máquina D3D9/FF y el diseño por pipelines; SPIR-V es el salto más corto
desde el IR `sm::Program`), **GLES solo como reserva** si el parque de
dispositivos no expone BC ni presupuesto para transcodificación. En ningún
caso cuenta como "frame del juego" `present_image` (vía de vídeo) ni un
triángulo de prueba: el criterio es `dev_present` del invitado con `frame()==1`
y draws reales (`d->draws>0`, `skipped_shader_draws==0` en el log de
`d3d9.cpp` l. 1638–1651).

## 4. Qué bloquea hoy antes de cualquier frame (main/dispatch/gfx)

Orden en `host/src/main.cpp`: `--game <dir>` → `locate_exe(gta_sa.exe)`
(l. 296) → `pe::parse` + `exe::identify` (l. 301–311, solo EXE soportado) →
reserva de 4 GB + `map_image` → `dlopen(libgta_sa_native)` + `load_function_table`
→ `win32::register_all` (`win32/process.cpp` l. 131–144, incluye
`d3d9::apis()`) → `resolve_imports` (l. 264–269, parchea IAT con
`thunk_for`). El primer import sin implementar aborta con
`[IMPORT] dll!nombre not implemented … _Exit(3)` (`host/src/thunks.cpp`,
`invoke_thunk`). Es decir: **cualquier thunk D3D9/User32/Kernel32 que el juego
o sus DLL (p. ej. `vorbisfile.dll`, `eax.dll`) pidan y no esté en
`register_apis` mata el proceso antes de `Direct3DCreate9`**; después,
`CreateWindowExA` exige clase registrada (`win32/user32.cpp` l. 198) y
`d3d_create_device` exige backend (`create_metal`, l. 2935) + `metal_layer`
no nulo (l. 1615). En Android todo esto está además bloqueado por: (a) `main`
es ejecutable macOS con `dlopen(.dylib)` — hay que partirlo en `sa-host`
(herramienta) + `libgta_sa_native.so` (JNI/`ANativeActivity`, sin `dlopen`
de dylib ni `NSApp`); (b) `window.mm`/`renderer_metal.mm`/frameworks Apple no
compilan con NDK; (c) `reserve_guest_space`/interceptor supone proceso 64-bit
con 4 GB libres y ABI de 32 bits conservada. Sin juego ni dispositivo no se
puede validar ninguno de los parámetros reales (`PRESENT_PARAMETERS` que pide
el EXE, mezcla de shaders, presión de texturas BC).

## 5. Secuencia primer frame → menú → partida (qué observar)

1. `Direct3DCreate9` (log `d3d9.cpp` l. 2972) → `CreateDevice` (l. 2927) →
   `setup_swap_chain` (l. 1616). Esperado: sin `[IMPORT] … not implemented`.
2. Cargas iniciales: `CreateTexture` (DXT1/5 sobre todo), `upload`,
   `generate_mipmaps`; `SetRenderTarget(backbuffer+auto_depth)`, `Clear`,
   draws de intro/pantalla de carga; cada `Present` sube `frame()` (l. 1638).
   **Primer frame real = `frame==1` con `draws>0`** en ese log.
3. Menú: estabiliza `Present` a cadencia de vsync, `read_back` esporádico
   (screenshots), `Reset` en cambios de modo (`dev_reset`, l. 1620).
4. Partida: streaming (`UpdateSurface` copia todo, l. 1858), `SetStreamSource`/
   `SetIndices`/`DrawIndexedPrimitive` continuos, `draw_light_pools`
   (`d3d9.hpp` l. 27), picos de `renames/updates` en el log de frame.
   Regresión útil: `--capture-dir` + `--exit-after-frames N` y diff de PNG.

## 6. Propuesta de prueba gráfica (cuando exista backend, sin implementarla aquí)

Añadir (el coordinador/otro worktree la implementa) un test `tests/gfx`
independiente del juego que ejercite la frontera real contra el backend de
plataforma, reutilizando el patrón de salto actual (`msl_compiles` /
`test_gfx.cpp` l. 205–219, 375–379: si no hay dispositivo, informa y salta,
nunca finge éxito):

- Fixture sintético propio (sin datos del juego): parámetros `CreateDevice`
  640×480, dos texturas (DXT1 4×4 y `A8R8G8B8` 4×4 con mip), un VS `vs_2_0`
  (`mova`+`m4x4`, como `skin_vs`, `test_gfx.cpp` l. 305) y un PS `ps_1_1`
  (`tex`+`mul`+`mad`, como `combine_ps` l. 335), un `DrawPrimitive`
  triangle-list y un `Clear`+`Present`.
- Aserciones sobre el camino real, no sobre píxeles decorativos:
  `format_info(DXT1).gpu==bc1`, `needs_conversion==false` para BC,
  `sm::parse(ok)`, traductor del backend sin `error`, `build_pipeline_key`
  estable por hash, `Device` llega a `dev_present` con `frame()==1`,
  `draws==1`, `skipped_shader_draws==0`, y `read_back` del render-target
  coincide con el color de `Clear` donde el draw no cubre.
- Prohibido: backend nulo/falso, `present_image` como sucedáneo de frame,
  o marcar pass con draws saltados. Si el backend falta, el test salta con
  mensaje (como hoy sin Metal), no falla ni finge.

## 7. No verificable sin juego/dispositivo

- Parámetros `CreateDevice` reales del `gta_sa.exe` soportado, modo de
  `Reset`, y frecuencia/timing de `Present` en menú y partida.
- Mezcla real de shaders del juego+mods (`vs/ps_3_0` o `writes_depth`
  harían fallar draws; uso de MRT/clip planes/frecuencias instanciadas,
  hoy ignorados o no implementados).
- Residencia BC en la GPU Android concreta (BC1–3 vs transcodificación),
  precisión de `convert_to_bgra8`, y fidelidad FF (niebla, TSS
  `dotproduct3/lerp`, `texturetransform`, luces >8) más allá de `test_gfx`.
- Swapchain real (`ANativeWindow`/EGL o `VkSurfaceKHR`), orientación,
  densidad, `drawableSize`, vsync y consumo; captura PNG y `--exit-after-frames`
  en dispositivo.
- Transiciones intro→menú→partida, streaming de texturas y audio/vídeo
  sincronizados: requieren juego completo y dispositivo AArch64.
