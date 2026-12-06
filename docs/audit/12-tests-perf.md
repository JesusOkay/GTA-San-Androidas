# 12 — Cobertura y rendimiento: tests/, ctest linux-dev y contadores GLES

> Sub-agente de investigación (solo lectura). Sin adb, sin rebuild APK, sin
> tocar hardware. Todo el port Android está SIN COMMIT (`git status` muestra
> `renderer_gles.cpp`, `bc_decode.*`, `docs/*.md`, `runtime/android/`,
> `tools/android/` como `??` sin trackear). Este documento es NUEVO y no repite
> `docs/shadow-glitch.md` (H1 D24S8, DECR/INCR 249/246 verificados),
> `docs/d3d9-shared-audit.md` (H-A/H-B/H-C falsificadas) ni `docs/gles-vs-metal.md`
> (D-01…D-23, D-18 y D-21/D-22/D-02 ya integrados: dither off, write_mask restore,
> MIRRORONCE→CLAMP, zero-init con `GL_EXT_clear_texture`).

Método (solo lectura, siempre con `timeout`):

- `timeout 20 ctest -N --preset linux-dev` → 24 tests listados, **sin**
  `host.gfx` / `host.runtime` / `host.audio_exit`.
- `timeout 20 git status --porcelain=v1` + `git diff --stat` → confirma trabajo
  sin commit (37 ficheros `M`, port Android entero en `??`).
- Lectura directa de `tests/CMakeLists.txt`, `tests/gfx/*.cpp`,
  `host/src/gfx/renderer_gles.cpp`, `host/src/gfx/renderer_metal.mm`,
  `host/src/gfx/renderer.hpp`, `host/src/gfx/d3d9.cpp`,
  `host/CMakeLists.txt`, `CMakePresets.json`, `.github/workflows/ci.yml`.

Alcance asignado: (a) tests de regresión que faltan para bugs ya arreglados y
(b) cuellos de botella que expliquen 15–23 fps en vivo V2244 (Android 15/API 35,
Adreno 619, GLES 3.2). Contadores en la mira: `buffer_stats()`,
`report_progress()`, `shader_cache_`, `programs_`, `cache_hits_` en
`host/src/gfx/renderer_gles.cpp`.

---

## Leyenda de cada hallazgo

- **Metal (bueno-conocido):** qué hace `renderer_metal.mm`.
- **Android:** qué hace `renderer_gles.cpp`.
- **Síntoma:** glitch visual o fps esperado si el hallazgo es real.
- **Falsificador barato:** comprobación sin dispositivo (grep/log/test host,
  `ctest`, inspección de `stderr` con `MA_SHADER_CACHE` / `MA_TRACE_TRIGGER`).
- **DIFF MÍNIMO:** archivo + función + antes/después. Interfaz mínima:
  preferencia estricta por cambios solo en `renderer_gles.cpp` o en `tests/`;
  se marca explícitamente si tocaría macOS (evitar).

---

## P-01 — `host.gfx` no corre en `ctest --preset linux-dev`: todo el camino FF→key→uniformes sin cobertura ejecutada

- **Confianza:** muy alta.
- **Evidencia:**
  - `tests/CMakeLists.txt:85-99` registra `test_host_runtime`, `test_audio_exit`
    y `test_gfx` solo `if(TARGET sa-host-core)`.
  - `host/CMakeLists.txt:1-10` hace `return()` antes de definir `sa-host-core`
    si no hay cabeceras Remill (`MA_REMILL_INCLUDE`); en Linux sin Remill el
    target no existe. Además `host/CMakeLists.txt:68-85` solo añade
    `renderer_metal.mm` (APPLE) o `renderer_gles.cpp` + `bc_decode.cpp`
    (ANDROID); en otro caso `FATAL_ERROR`.
  - `CMakePresets.json:23-36` (`linux-dev`) usa `MA_RECOMP_TARGET=android-aarch64`
    pero no es `ANDROID`, así que `sa-host-core` no se define igual que en el
    APK.
  - `timeout 20 ctest -N --preset linux-dev` lista 24 tests (`repo_guard`,
    `loader.pe_synthetic`, `manifest.*`, `settings`, `recomp.*`, `android.*`,
    `game.*`, `gfx.glsl_validates`, `gfx.bc_decode`) y **ningún `host.gfx`**.
- **Metal:** en macOS `test_gfx` (`tests/gfx/test_gfx.cpp:213-269,375-431`)
  compila MSL contra el driver real (`compile_msl`, skip si `no Metal device`).
- **Android:** el backend que corre en el vivo (`renderer_gles.cpp`) nunca es
  ejercitado por `ctest --preset linux-dev`; solo `ma_shadergen`
  (`tests/CMakeLists.txt:103-112`) y `bc_decode` corren headless.
- **Síntoma:** cualquier regresión en `ff.cpp` / `sm.cpp` / `sm_msl.cpp` o en la
  semántica GLES (wrap, write_mask, zero-init, dither, depth) llega al
  dispositivo sin red. Explica "glitches por todas partes" sin señal en CI.
- **Falsificador barato:** `timeout 20 ctest -N --preset linux-dev | grep -c host.gfx`
  → `0`. Y `grep -n "TARGET sa-host-core" tests/CMakeLists.txt`.
- **DIFF MÍNIMO (solo tests + CMake, no toca macOS):**
  - Archivo: `tests/CMakeLists.txt`, función: registro de tests (nivel CMake).
  - Antes: `test_gfx`/`test_host_runtime` solo `if(TARGET sa-host-core)`.
  - Después: añadir un `test_gfx_headless` ligado a `ma_shadergen`
    (ya compila en Linux, `tests/CMakeLists.txt:103`) que ejecute
    `test_pipeline_key`, `test_lighting_key_and_uniforms`,
    `test_formats` sin Metal ni EGL. No cambia `renderer_metal.mm` ni `d3d9.cpp`.

## P-02 — `gfx.glsl_validates` puede pasar en verde sin validar nada (SKIP 77 + CI sin validator)

- **Confianza:** muy alta.
- **Evidencia:**
  - `tests/gfx/test_shadergen.cpp:314` `validator_present()` =
    `command -v glslangValidator`; `tests/gfx/test_shadergen.cpp:333-336`
    imprime `... skipped` y retorna `77` si falta.
  - `tests/CMakeLists.txt:111-112` marca `SKIP_RETURN_CODE 77`.
  - `.github/workflows/ci.yml:22-37` corre `cmake --preset dev` +
    `ctest --preset dev` en `macos-26` sin `brew install glslang`, sin paso de
    validación GLSL.
- **Metal:** `test_gfx.cpp:205-211,375-380` salta MSL si no hay dispositivo, pero
  en el Mac de CI sí hay Metal: MSL se valida de verdad.
- **Android:** el corpus GLSL (`test_shadergen.cpp:167-296`, ~60 keys: TOPs,
  fog×alphafunc, luces, texgen, `skin_vs`/`combine_ps`/`compare_ps20`/`math_vs`)
  solo se valida si el binario existe en el host. En un checkout sin validator,
  `gfx.glsl_validates` queda en `Skipped` y un GLSL que el Adreno 619 rechaza
  (o que usa macro `#define name()` prohibida, chequeada en
  `test_shadergen.cpp:348-360`) entra igual.
- **Síntoma:** shaders que compilan en `glslang` pero fallan en Adreno → draws
  descartados (`program_lookup` retorna 0, `renderer_gles.cpp:1159-1180`),
  geometría negra/plana o ausente ("cosas sueltas"). Coherente con
  `0 shader failed` en logs viejos pero glitches persistentes: el fallo puede
  ser link-time en el driver, no en el host.
- **Falsificador barato:** `timeout 20 ctest --preset linux-dev -R glsl_validates -V`
  y buscar `skipped`/`Not Run` vs `keys, 0 failures`
  (`test_shadergen.cpp:377`). En CI, `grep -rn glslang .github/`.
- **DIFF MÍNIMO (solo tests/CI, no toca macOS):**
  - Archivo: `tests/gfx/test_shadergen.cpp`, función: `main --check-glsl`.
  - Antes: `if (!validator_present()) { printf(...skipped); return 77; }`.
  - Después: mantener `77` solo en preset local, pero en CI instalar
    `glslang` y convertir ausencia en fallo (`return 1`) o añadir test
    `gfx.glsl_validator_present` que falle si no hay binario. No toca
    `renderer_gles.cpp` ni `renderer_metal.mm`.

## P-03 — Falta regresión del fix `write_mask` tras `draw_light_pools` (el `State{}` resetea `write_mask=0xff`)

- **Confianza:** alta.
- **Evidencia:**
  - Fix actual: `renderer_gles.cpp:796-799` comenta `every later draw with
    write_mask 0xf leaves the alpha channel frozen` y restaura
    `glColorMask(...,TRUE)` + `state_ = State{.program=...,.vao=...}` (que deja
    `write_mask=0xff` por `renderer_gles.cpp:925`).
  - Único test cercano: `tests/gfx/test_gfx.cpp:85` `CHECK(key.write_mask == 0xf)`
    sobre `build_pipeline_key`, no sobre el backend.
  - `apply_blend` (`renderer_gles.cpp:1394-1397`) solo emite `glColorMask` si
    `k.write_mask != state_.write_mask`; el valor inicial erróneo antes del fix
    era invisible para `test_gfx`.
- **Metal:** `renderer_metal.mm:1262-1283` (`pool_pipeline`) fija
  `writeMask = RGB` en el pipeline; no hay `glColorMask` global que se quede
  pegado.
- **Android:** si alguien reordena `draw_light_pools` o añade otro early-return
  entre `glColorMask(...,GL_FALSE)` (`renderer_gles.cpp:791`) y la restauración,
  el canal alfa queda congelado para todos los draws con `write_mask 0xf`
  (sombras/alpha-test con formas incorrectas).
- **Síntoma:** alfa congelado → cutouts de sombra parpadeantes, halos.
- **Falsificador barato:** `grep -n "write_mask" host/src/gfx/renderer_gles.cpp
  tests/gfx/test_gfx.cpp` → backend tiene 4 toques, test solo 1 assert de key.
- **DIFF MÍNIMO (solo `tests/`, no toca macOS):**
  - Archivo: `tests/gfx/test_gfx.cpp` (nuevo `test_write_mask_key_roundtrip`)
    o un `test_gles_state` headless con un `Renderer` fake que grabe
    `glColorMask`.
  - Antes: nada cubre `pool → write_mask 0xf`.
  - Después: `build_pipeline_key(write_mask=0xf)` → simular `draw_light_pools`
    → assert `apply_blend` emite `glColorMask(1,1,1,1)`. Solo tests.

## P-04 — Falta regresión del fallback `MIRRORONCE → CLAMP_TO_EDGE`

- **Confianza:** alta.
- **Evidencia:**
  - Backend: `renderer_gles.cpp:382` `mirror_once_`, `renderer_gles.cpp:1316-1324`
    `wrap()` caso `5: mirror_once_ ? GL_MIRROR_CLAMP_TO_EDGE_EXT : GL_CLAMP_TO_EDGE`.
  - Tests: `grep MIRROR tests/gfx/*` → 0 resultados; `test_shadergen.cpp` no
    parametriza `SamplerDesc.address_u/v/w`.
- **Metal:** Metal soporta `MirroredRepeat`/`ClampToEdge` nativos; el fallback
  es exclusivo GLES.
- **Android:** en Adreno sin `GL_EXT_texture_mirror_clamp_to_edge`, el modo 5
  cae a `CLAMP`; si el juego lo usa en sombras/proyectadas, el borde muestrea
  distinto que en macOS.
- **Síntoma:** bandas/tiles en bordes de sombras o "suelo suelto".
- **Falsificador barato:** `grep -rn "mirror_once_\|MIRROR" host/src/gfx/renderer_gles.cpp
  tests/` → backend sí, tests no.
- **DIFF MÍNIMO (solo `tests/` + opcional `renderer_gles.cpp`, no macOS):**
  - Archivo: `tests/gfx/test_shadergen.cpp` o nuevo `test_sampler_wrap.cpp`.
  - Antes: sin tabla `address_{u,v,w} × {mirror_once true,false}`.
  - Después: test puro de la función `wrap` (extraerla a `static` testeable o
    duplicar la tabla en el test) con los 6 modos D3D. No toca `renderer_metal.mm`.

## P-05 — Falta regresión del zero-init con `GL_EXT_clear_texture` (+ `bgra_storage`/`opaque`)

- **Confianza:** alta.
- **Evidencia:**
  - Backend: `renderer_gles.cpp:402-403` log `GL_EXT_clear_texture %s`,
    `renderer_gles.cpp:444-467` (`create_texture`: `GL_DEPTH24_STENCIL8` /
    `GL_RGBA8`, loop `clear_tex_image_(t->tex,l,...zero)` en `456-458`,
    `bgra_storage` swizzle R↔B en `460-463`, `opaque → SWIZZLE_A=ONE` en `464-466`).
  - Tests: `test_bc_decode.cpp` y `test_gfx.cpp:test_formats` cubren
    descompresión y `convert_to_bgra8`, pero ningún test crea una textura con
    niveles sin subir y verifica ceros, ni el swizzle, ni `opaque`.
  - En el vivo con `clear_tex_image_==nullptr` (extensión ausente) el código
    deja `glTexStorage2D` sin inicializar: comentario `450-453` admite
    `Adreno garbage (shimmer, bad alpha-test cutouts on shadows)`.
- **Metal:** `MTLTexture` recién creada está a cero; no hay rama "ausente".
- **Android:** dos configuraciones reales (ext presente/ausente) con distinto
  comportamiento visual y ningún test que fije cuál se espera.
- **Síntoma:** shimmer, cutouts de sombra con basura, alfa aleatorio en mips no
  subidos.
- **Falsificador barato:** `grep -n "clear_tex_image_" host/src/gfx/renderer_gles.cpp`
  (4 toques: 402,447,454,457) vs `grep -rn "clear_tex" tests/` → 0.
- **DIFF MÍNIMO (solo `tests/` + `renderer_gles.cpp`, no macOS):**
  - Archivo: `tests/gfx/` nuevo `test_texture_init.cpp` (headless, con fake GL
    que registre `glTexStorage2D`/`glClearTexImageEXT`/parámetros swizzle).
  - Antes: 0 asserts sobre niveles a cero.
  - Después: `create_texture({w=256,h=64,levels=N})` → assert N llamadas de
    borrado a cero cuando la ext existe; assert fallback documentado (p.ej.
    subir ceros por `glTexSubImage2D` o test que falle si se olvida) cuando no.
    Solo GLES/tests.

## P-06 — Tabla `sampler()` sin test: `mip`/`min`/`mag`/anisotropía/`border_white`

- **Confianza:** media-alta.
- **Evidencia:** `renderer_gles.cpp:1307-1348` construye `GL_TEXTURE_MIN_FILTER`
  (`1330-1336`), `MAG` (`1338`), anisotropía solo si `k.min==3||k.mag==3`
  (`1339-1341`), `BORDER_COLOR` blanco/negro (`1342-1344`), `MIN_LOD=k.max_mip_level`
  (`1345`); con `!mipmapped` fuerza `mip=0,max_mip_level=0` (`1309-1312`).
  Ningún test en `tests/gfx/` toca `SamplerDesc`.
- **Metal:** sampler en `renderer_metal.mm:1442` + descriptores Metal; la tabla
  GLES es nueva y driver-dependiente.
- **Android:** un `min/mag/mip` mal mapeado cambia filtrado de sombras (PCF vs
  punto) o deshabilita anisotropía esperada.
- **Síntoma:** sombras que parpadean al moverse (aliasing por min-filter
  incorrecto) o bordes duros.
- **Falsificador barato:** `grep -n "sampler(" host/src/gfx/renderer_gles.cpp`
  (definición 1307 + usos 703,1350-1362,1364) vs `grep -rn SamplerDesc tests/` → 0.
- **DIFF MÍNIMO (solo `tests/`, no macOS):** nuevo test tabular puro
  `desc→{MIN_FILTER,MAG_FILTER,aniso,BORDER,MIN_LOD}` con las ramas
  `mipmapped true/false`. Extraer el mapeo a función `static` testeable en el
  `.cpp` si se quiere evitar fixture GL.

## P-07 — `shader_cache_` en disco sin test de roundtrip ni versión del generador

- **Confianza:** media-alta.
- **Evidencia:**
  - `renderer_gles.cpp:367-368` `driver_ = renderer|version`;
    `1165-1166` `id = driver_ + vs + fs`, `hash_bytes` → `cache_file()`
    (`1187-1189` `{:016x}.bin`); `1191-1221` `load_cached_program`
    (lee 4 B formato + blob, `glProgramBinary`, `++cache_hits_`, borra si
    `LINK_STATUS!=OK` en `1215-1217`); `1223-1246` `store_cached_program`
    (`GL_PROGRAM_BINARY_RETRIEVABLE_HINT` en `294`, `.tmp`+`rename`).
  - Clave = driver + GLSL actual, **sin versión del generador** (`ff.cpp`
    `generate_glsl`). Tras cada cambio sin commit en `ff.cpp` (hay 227 líneas
    cambiadas en `git diff --stat`), un `.bin` viejo con el mismo `driver_`
    se reutiliza aunque el generador haya cambiado.
  - `programs_` (`1676`) y `cache_hits_` (`1645`) solo se exponen en
    `report_progress()` (`1622-1627`) cada 10 s; `buffer_stats()` ni siquiera
    los incluye (`renderer.hpp:113-120` solo buffers/updates/renames).
- **Metal:** `renderer_metal.mm:1140-1160,1162-1235` cachea en memoria
  (`libraries_`, `pipelines_`, `depth_states_`, `samplers_`) por proceso; no hay
  `.bin` persistente que sobreviva a un cambio del generador.
- **Android:** primera sesión tras actualizar el generador puede cargar
  binarios obsoletos → píxeles incorrectos persistentes hasta borrar
  `MA_SHADER_CACHE`/`files/shadercache`.
- **Síntoma:** glitches "fijos" que sobreviven a reinstalación parcial o que
  cambian al borrar caché; fps bimodal (primera vuelta compila, siguientes
  cargan).
- **Falsificador barato:** `MA_SHADER_CACHE=/tmp/sc1` correr dos veces la misma
  escena tras tocar `ff.cpp` sin limpiar caché → `programs_ (N from cache)`
  distinto con el mismo `driver_`. Inspección: `ls files/shadercache | wc -l` y
  `stderr | grep GLES`.
- **DIFF MÍNIMO (solo `renderer_gles.cpp` + `tests/`, no macOS):**
  - Archivo: `renderer_gles.cpp`, funciones: `cache_file()` / `program_lookup()`.
  - Antes: `id = driver_ + vs + fs`.
  - Después: `id = driver_ + kGlesGeneratorVersion + vs + fs` (p.ej.
    `constexpr uint32_t kGlslGeneratorVersion = 1;` bump en cada cambio de
    `generate_glsl`), más test headless del nombre del fichero (versión cambia
    → distinto `{:016x}.bin`). No toca `renderer_metal.mm`.

## P-08 — Contadores inútiles para depurar 15–23 fps: `report_progress` cada 10 s y `buffer_stats` cada 600 frames

- **Confianza:** alta (perf, no glitch directo).
- **Evidencia:**
  - `renderer_gles.cpp:1614-1631`: `if (now-last >= 10s)` imprime
    `fps, frames, movie frames, programs (N from cache), hidden`. Sin
    draws/frame, sin tiempo de compilación, sin esperas de ring, sin hit-rate
    de uniformes, sin p95.
  - `d3d9.cpp:1640-1650`: `BufferStats` solo en `frame==1||10||%600`.
  - `renderer.hpp:113-120`: `BufferStats{buffers,bytes,updates,updated_bytes,
    renames,renamed_bytes}` — sin `waits`, `wait_ns`, `compile_ms`,
    `uniform_skips`, `vao_hits`.
  - En el vivo 15–23 fps, una ventana de 10 s promedia 150–230 frames y esconde
    jank de compilación o stalls de 100+ ms.
- **Metal:** `renderer_metal.mm:851-880` ni siquiera tiene `report_progress`;
  el diagnóstico de fps vive fuera (`perf.cpp` / `d3d9.cpp`). La ventana de
  10 s es invención GLES.
- **Android:** imposible atribuir si el costo es compilación, `glBufferSubData`,
  fences, `eglSwapBuffers` o fill-rate.
- **Síntoma:** fps bajo sin saber dónde; se ajusta a ciegas (DITHER, D24S8…).
- **Falsificador barato:** `grep -n report_progress host/src/gfx/renderer_gles.cpp`
  → 3 toques (875,910,1614); `grep -n buffer_stats host/src/gfx/d3d9.cpp` → 1641.
- **DIFF MÍNIMO (solo `renderer_gles.cpp` + `renderer.hpp`, no macOS):**
  - Archivos: `renderer.hpp` (`BufferStats`) + `renderer_gles.cpp`
    (`report_progress()`, `Ring::wait()`, `program_lookup()`, `uniform()`).
  - Antes: `BufferStats{6 campos}`, log cada 10 s con 5 números.
  - Después (solo GLES): añadir `uint64_t waits, wait_ns, compile_ms,
    uniform_skips;` acumular en `Ring::wait()` (`1057-1062`),
    `link()` (`281-310`) y `uniform()` (`1132-1141`); log cada 120 frames con
    `draws/frame`, `ms/compile`, `ms/waits`, `uniform skip %`. No toca Metal.

## P-09 — `draw_light_pools()` hace 2× `glGetUniformLocation` por llamada

- **Confianza:** alta (perf; posible glitch indirecto por stalls).
- **Evidencia:** `renderer_gles.cpp:776-779`:
  `glUseProgram(pool_program_); glUniformMatrix4fv(glGetUniformLocation(pool_program_,
  "u_inverse"),...); glUniform4fv(glGetUniformLocation(pool_program_,"u_fog"),...);`
  en cada pass, cada frame. `link()` (`281-310`) no cachea locations;
  `quad_program_` sí cachea (`409-410` `quad_dst_/_src_`).
- **Metal:** `pool_pipeline()` (`renderer_metal.mm:1262-1283`) usa buffers de
  argumentos codificados una vez; no hay lookup de uniformes por nombre por draw.
- **Android:** en Adreno el lookup por string es trabajo CPU por frame sobre la
  ruta de screen-space light pools (pantalla completa). Con 15–23 fps, cada
  micro-stall cuenta; además `show()` (`1530-1538`) también hace
  `glUniform4f(quad_dst_/src_)` pero al menos cacheado.
- **Síntoma:** fps bajo constante; raramente glitch, pero un stall en el pass
  aditivo (`ONE,ONE` en `788-790`) puede dejar el frame a medias si el
  surface se pierde (`eglSwapBuffers` falla → `release_window_surface`,
  `1541-1544`).
- **Falsificador barato:** `grep -n GetUniformLocation host/src/gfx/renderer_gles.cpp`
  → 4 toques: 409,410 (cacheados) vs 778,779 (sin cachear).
- **DIFF MÍNIMO (solo `renderer_gles.cpp`, no macOS):**
  - Archivo: `renderer_gles.cpp`, miembros `pool_program_`/`pool_vao_`
    (`1667-1668`) + `draw_light_pools()`.
  - Antes: dos `glGetUniformLocation` por llamada.
  - Después: `GLint pool_inverse_=-1, pool_fog_=-1;` inicializados tras
    `link(kPoolVs,kPoolFs)` junto a `pool_vao_`; usar los `GLint` cacheados.
    No toca Metal.

## P-10 — Compilación/link síncrono dentro de `draw()`: jank de primera vuelta

- **Confianza:** alta.
- **Evidencia:**
  - `draw()` (`646-751`) → `program_for()` (`1143-1152`, `memcmp` de todo el
    `ShaderKey` en `1144`) → `program_lookup()` (`1154-1181`: zero offsets
    `1156-1158`, `find` en `programs_`, `generate_glsl` en `1162`,
    `load_cached_program` o `link(src.vertex,src.fragment)` en `1170` con
    `fprintf [GLES] shader failed` en `1172-1173`, `store_cached_program` en
    `1175`, `programs_[k]=p` en `1179`).
  - Comentario propio (`1183-1186`): `Adreno compiler takes tens of ms per
    program, which stalled the first frames of every new scene`.
  - `programs_` (`1676`) y `samplers_` (`1678`), `vaos_` (`1677`), `fbos_`
    (`1675`) sin evicción: crecen con cada `ShaderKey`/`FboKey` único.
- **Metal:** `library()`/`find_or_create_pipeline`
  (`renderer_metal.mm:1140-1235`) también compila bajo demanda, pero en macOS el
  driver compila MSL offline-friendly y el juego corre a 60; en Adreno el costo
  por programa es 10–50 ms en el hilo de render.
- **Android:** cada programa nuevo (nueva zona/efecto/clima) congela el hilo
  dentro de un `draw()` → media 15–23 fps con dientes de sierra; `report_progress`
  lo promedia y lo esconde (P-08).
- **Síntoma:** fps bajo los primeros segundos de cada escena + tirones al girar
  cámara; si el link falla, draw silenciosamente descartado (`return` en
  `650-652`) → objetos que aparecen/desaparecen.
- **Falsificador barato:** `MA_SHADER_CACHE` vacío vs lleno: primera corrida
  `programs (N from cache=0)` y fps bajo; segunda `from cache=N` y fps mejor.
  `stderr | grep -c "shader failed"`.
- **DIFF MÍNIMO (solo `renderer_gles.cpp`, no macOS):**
  - Archivo: `renderer_gles.cpp`, funciones: `program_lookup()` + `present()`.
  - Antes: `link()` dentro de `draw()`.
  - Después (mínimo): medir y loguear `compile_ms` por programa (P-08) y
    precargar el corpus de `test_shadergen.cpp:167-296` en un hilo/worker al
    arrancar (o al menos tras `eglMakeCurrent`), sin cambiar `ff.*` ni Metal.
    Alternativa menor: cachear `last_program_` ya existe (`1144-1151`), pero
    solo cubre 1 key consecutiva.

## P-11 — Anillo uniform/vertex/index de 32/8/32 MB con `memcmp`+`vector::assign` por draw y fences por frame

- **Confianza:** media.
- **Evidencia:**
  - Init (`388-390`): `vertex 32MB / index 8MB / uniform 32MB`,
    `EXT_buffer_storage` persistente o fallback `glBufferSubData`
    (`391-392`); UBO align (`393-395`).
  - `Ring::write()` (`1087-1110`): fallback sin `ptr` hace `glBufferSubData`
    directo al buffer en vuelo; comentario (`1026-1029`) admite que eso era
    `1 fps` por flush+wait en cada draw.
  - `Ring::wait()` (`1057-1062`) espera hasta 2 s (`glClientWaitSync`); `wait_for`
    (`1073-1085`); `close_frame()` (`1112-1120`) inserta 1 fence por anillo por
    `present()`/`present_image()` (`1123-1127`, llamados en `867` y `906`) y
    retiene hasta 8.
  - `uniform()` (`1132-1141`): `memcmp` + `glBindBufferRange` +
    `b.data.assign(...)` (copia CPU) por binding (0..3) por draw
    (`682-689`: vs, fs, vs_consts, ps_consts); `BoundUniform{lap,vector}` en
    (`1648-1651`, `bound_uniforms_[4]` en `1652`).
  - Vertex/index dinámicos (`679-680`, `740-743`, `785-786`) escriben en el ring
    por cada draw sin batching visible.
- **Metal:** `renderer_metal.mm:960-1064` usa chunks por frame + semáforo
  `kFramesInFlight` (`268`) y `pooled_buffer`/staging para uploads
  (`403-429`); no hay `memcpy`+`memcmp` doble por uniforme.
- **Android:** si el vivo no expone `GL_EXT_buffer_storage`, todo cae al
  fallback `glBufferSubData` en vuelo → stalls por draw; si sí lo expone, el
  doble `memcmp`+`assign` de `VertexUniforms` (~1–2 KB) + `FragmentUniforms` por
  draw sigue siendo CPU quemada por frame con miles de draws.
- **Síntoma:** fps bajo lineal con nº de draws; en el peor caso (fallback)
  geometría a medio actualizar ("cosas sueltas") si el wrap (`1093-1099`)
  huérfana el buffer mientras la GPU lee.
- **Falsificador barato:** `stderr | grep "stream rings"` (`391`) → dice
  `persistent mapping` o `glBufferSubData fallback`; `grep "fence wait"`
  (`1060`) → stalls reales. Sin dispositivo: contar `uniform(` por `draw()`
  (4) y `sizeof(VertexUniforms)+sizeof(FragmentUniforms)`.
- **DIFF MÍNIMO (solo `renderer_gles.cpp`, no macOS):**
  - Archivo: `renderer_gles.cpp`, funciones: `uniform()`, `Ring::write()`.
  - Antes: `memcmp` + `assign` (copia) por binding por draw.
  - Después: hash de 64 bits del bloque (reusar `hash_key`) antes del `memcmp`
    para salida rápida, o comparar solo `wvp`+dirty-bits si `d3d9.cpp` los
    provee; añadir contador `uniform_skips` (P-08). No toca Metal ni `ff.*`.

## P-12 — `show()`/`present()` a resolución nativa con `eglQuerySurface`×2 + `glClear` + blit + vsync

- **Confianza:** media.
- **Evidencia:**
  - `show()` (`1501-1549`): `eglQuerySurface(WIDTH,HEIGHT)` por frame
    (`1509-1512`), `glClear` ventana (`1516-1518`), letterbox `scale`
    (`1520-1524`), `glDisable`×4 + `glUseProgram(quad)` + `bind_unit0(...,
    linear_sampler())` (`1525-1539`, con lookup en `samplers_` cada present),
    `glDrawArrays(TRIANGLE_STRIP)` (`1540`), `eglSwapBuffers` (`1541`) con
    `eglSwapInterval(display_,1)` (`1474`).
  - `window_surface()` (`1459-1486`) re-negocia surface por generación;
    `hidden_frames_` (`1506`, `1684`) solo cuenta frames sin ventana.
- **Metal:** presenta vía `CAMetalLayer` sin blit de letterbox CPU-visible ni
  `glClear` de ventana.
- **Android:** en un panel 1080×2400 el blit a pantalla completa + vsync limita
  a 60 y, con GPU cargada por sombras/pools, cae a 15–23 con tearing de
  semáforos; `eglQuerySurface`×2 es IPC por frame.
- **Síntoma:** fps techo bajo aunque los draws sean baratos; frames ocultos
  (`hidden` en `report_progress`) no distinguen obcecado vs minimizado.
- **Falsificador barato:** `grep -n "eglQuerySurface\|eglSwapInterval\|hidden_frames_"
  host/src/gfx/renderer_gles.cpp` → 1509-1512,1474,1506,1684.
- **DIFF MÍNIMO (solo `renderer_gles.cpp`, no macOS):**
  - Archivo: `renderer_gles.cpp`, función: `show()`.
  - Antes: query + clear + blit siempre.
  - Después: cachear `(sw,sh)` y solo re-query si `surface_generation_` cambia;
    evitar `glClear` cuando el quad cubre toda la ventana (`vx==0&&vy==0&&
    vw==sw&&vh==sh`). No toca Metal.

---

## Huecos de test ya existentes que NO hay que re-abrir (para no duplicar)

- `test_gfx.cpp:34-58,60-72` (FVF/declaration), `74-113` (pipeline key +
  `write_mask==0xf` por defecto), `115-166` (luces 0..8+), `168-203`
  (formatos/`convert_to_bgra8`), `298-431` (parse SM + MSL con corpus
  `skin_vs`/`combine_ps`).
- `test_shadergen.cpp:167-296` corpus GLSL+MSL y check anti-macro Adreno
  (`351-360`); `test_bc_decode.cpp` BC1 punch-through/BC2/BC3/partial-level.

Lo que falta es justo la capa que esos tests no tocan: **estado GL por frame**
  (máscaras, samplers, VAOs, FBOs, pools), **caché en disco**, **anillos/fences** y
**contadores**.

---

## Las 3 causas más probables NO cubiertas por los documentos previos

1. **Compilación/link síncrono en el primer `draw()` de cada programa (P-10 +
   P-07).** El comentario `renderer_gles.cpp:1183-1186` ya admite decenas de ms
   por programa en Adreno; `report_progress()` lo promedia cada 10 s (P-08) y la
   clave de disco no versiona el generador (P-07). Explica 15–23 fps en
   escenas nuevas y objetos que faltan si el link falla (`1159-1180` retorna 0
   y `draw()` hace `return`). Falsificador: comparar fps con
   `MA_SHADER_CACHE` vacío vs precalentado; fix solo en `renderer_gles.cpp`
   (medir `compile_ms`, prewarm del corpus, versionar clave).
2. **Stalls de subida por frame: `uniform()` + `Ring` + `glGetUniformLocation`
   en pools (P-11 + P-09).** Cuatro `memcmp`+`assign` por draw
   (`682-689`→`1132-1141`), fences por frame (`1112-1120`), y 2 lookups por
   string por light-pool pass (`778-779`). En el mejor caso es CPU quemada
   lineal con draws; en el peor (sin `EXT_buffer_storage`, ver log
   `391-392`) es `glBufferSubData` en vuelo (el propio código dice `1 fps` en
   `1026-1029`). Explica suelo de fps aunque los shaders ya estén cacheados.
   Fix solo en `renderer_gles.cpp` (cachear locations, hash rápido, contadores
   de waits).
3. **Caché de binarios obsoletos + tablas sin test (P-07 + P-04/P-05/P-06).**
   Tras los ~1165 cambios sin commit (`git diff --stat`, `ff.cpp` 227 líneas),
   un `.bin` con el mismo `driver_` se reutiliza aunque `generate_glsl`
   haya cambiado → glitches "fijos" que solo se van borrando
   `files/shadercache`. Las tablas que más difieren de Metal (wrap
   MIRRORONCE→CLAMP `1316-1324`, zero-init `454-458`, `sampler()` `1330-1345`,
   `write_mask` `1394-1397`) no tienen ningún assert en `tests/gfx/`, así que
   una regresión entra sin señal en `ctest --preset linux-dev` (P-01/P-02).
   Falsificador: borrar caché y comparar capturas; fix en `tests/` + versión
   de clave en `renderer_gles.cpp`, sin tocar macOS.
