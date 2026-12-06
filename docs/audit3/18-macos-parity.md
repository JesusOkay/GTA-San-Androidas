# 18 — Paridad / regresión macOS tras la oleada de código nuevo (auditoría solo-lectura)

- Fecha (UTC): 2026-12-06. Rol: subagente de INVESTIGACIÓN, contexto fresco.
- Repo: `/home/jesus/.src/MacAndreas` (port MacAndreas/GTA SA PC 1.0 US → Android arm64 AArch64 nativo, SIN emulación x86). TODO el trabajo del port está SIN COMMIT en el working tree; se lee tal cual. Base `1483582ec6a9e9d8e507bcc2462683175fb048fe`.
- Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, GLES 3.2. NO hay Galaxy Z Fold5.
- Backend Android: `host/src/gfx/renderer_gles.cpp`. FUENTE DE VERDAD original macOS: `host/src/gfx/renderer_metal.mm`. Capa compartida: `host/src/gfx/d3d9.cpp`, `ff.cpp`.
- Reglas duras respetadas: NO se ha editado ningún archivo existente, NO se ha reconstruido, NO se ha instalado, NO se ha tocado adb/dispositivo, NO se ha delegado a otros agentes, NO hay PR/commit. Único archivo creado: este. Sin resultados de hardware inventados, sin comandos T3 inventados. Citas `archivo:línea` y rutas de logs reales. No se reaplican diffs ya falsificados: H-A/H-B/H-C de `docs/d3d9-shared-audit.md`, "re-emitir draw DECR complementario", `GL_DEPTH32F_STENCIL8` (revertido), sonda de mapeo persistente (1.8 fps), V-01 half-pixel sin falsificador Linux, y NO se rechazan vértices con `w<=0` (no es clip-equivalente: un triángulo con vértice tras la cámara tiene área visible). macOS debe seguir intacto.

## Evidencia REAL usada (solo lectura)

- `/tmp/opencode/user-session.log` (9314 líneas): 2 glitches del usuario, `f6360 CORRUPTION mean=84.46 bbox=1.00 ret=1.49` y `f6720 FLICKER mean=101.95 bbox=1.00 ret=0.00`, `progs=131`, ~14 fps.
- `/tmp/opencode/glitch-hunt.log` (64832 líneas): `[GLITCH] f2185 CORRUPTION mean=58.15 p64=49.2% bbox=0.72 ret=0.00`. `hunt-caps/glitch_002185.png` = FRANJA NEGRA GIGANTE diagonal (60.2% píxeles negros) + CUÑA AZUL PURA (1.3%). `hunt-caps/glitch_001602.png` = misma cuña azul arriba-izquierda + SOMBRAS CON FORMAS TRIANGULARES incorrectas.
- `/tmp/opencode/iofix-verify.log` (968 líneas): tras fix de I/O (caché `resolve_case` + log throttled) fps 11.6→31.1, 0 errores GL, PERO persisten `f1459/f2080 FLICKER mean~90 bbox=1.00 ret=0.00`. `/tmp/opencode/iofix-caps/*.png`: 3 PNG 100% negros (2787 bytes), 1 al 89.9%, 1 al 60.2%; métricas en `/tmp/opencode/png_metrics.py`.
- `/tmp/opencode/h1-diag.log` (3710 líneas, muestreo CADA frame con `MA_GLITCH_EVERY=1`): **H1 FALSIFICADA**. 0 de 2747 frames negros tienen 0 draws; los tramos negros largos son pantalla de carga/fade legítima con `draws=1-2`, no glitches. Los 10 `[GLITCH]` confirmados tienen `draws=593..925`, `clears=2`, `lum=70..120`, `black=1-2%`, `blue=0%`: la escena SÍ se dibuja. Ejemplo: `[GLITCH] f2067 kind=FLICKER mean=89.76 p32=63.3% p64=47.9% bbox=0.94 bias=14.3 ret=0.00 base=13.62 progs=51 lum=120.4 black=1.4% blue=0.0% draws=593 clears=2` (frame MUY BRILLANTE, lum 120 vs ~70 normal, 20.4% píxeles casi blancos). `f2381..f2429` son FLICKER menores `mean=7..17 bias=-15` (más cian) `bbox=0.3..0.6`. 0 errores GL, 0 `fence_waits`, stencil equilibrado, 1008 hidden (se perdió la superficie EGL al arrancar: `[WINDOW] focus lost / surface detached`, luego reattach 2197x1080 → 2313x1080). Thumbs 64x36 en `/tmp/opencode/h1-thumbs/`.
- `docs/audit2/15-transient-black-frames.md`: informe xhigh previo (H1 frame vacío, H2 vértices degenerados, H3 anillo descartado, H4 CUTSCENE=fps). H1 ya FALSIFICADA por `h1-diag.log`.
- `docs/selfdiag.md` y `PROGRESS.md`: estado y calibración del autodiagnóstico.
- Otros agentes integraron MUCHO código nuevo: `host/src/native/graphics.cpp/.hpp` (GFXMEM), `host/src/gfx/render_thread.cpp`, `cmd_queue.cpp`, `retire.cpp`, `formats.cpp`, `vk/`, `post.*`, `caps/`, `bench/`, `host/src/audio/output_android.cpp`, `docs/modern/*.md`, `docs/audit3/*.md`, 44 tests ctest. Ojo: `threading.render_thread` está OFF por defecto (clave ausente ⇒ `false`, ver `d3d9.cpp:592-615` y `3434`), y el log `h1-diag.log` tiene 0 `render thread on`.
- El fix de I/O (`paths.cpp` caché de resoluciones positivas, `files.cpp` log 1ª vez + cada 1000) mejoró fps pero NO quitó los glitches. El bucle de ~60 aperturas/s de `AUDIO\STREAMS\CUTSCENE` sigue existiendo (el log solo deja de imprimirlo); NO hay fuga de fds (212 abiertos / límite 32768, 0 de STREAMS).
- Estado actual: `ctest` 44/44, Android `BUILD_OK` y APK en `android/build/MacAndreas-android.apk`. Se está reconstruyendo con instrumentación nueva que guarda 1 PNG a resolución completa solo de candidatos FUERTES (`mean>45`, `bbox>0.6`).

## Pregunta

Con todo el código nuevo integrado por otros agentes: ¿sigue siendo `renderer_metal.mm` la fuente de verdad intacta y sigue compilando el target macOS (aquí no hay Mac, así que se razona sobre CMake/includes/APIs compartidas)?

Respuesta corta: **SÍ, macOS intacto en comportamiento con defaults actuales** (veredicto al final). El Metal solo gana 2 líneas de wrapper; la ruta MSL queda byte-idéntica por construcción y por tests; los hooks nuevos de `d3d9.cpp`/natives/settings/manifest están todos gateados por `upscale.mode=native` (inactivo), defaults GFXMEM idénticos al juego, `threading.render_thread` ausente⇒off, o `setting:` con default que en macOS es off/identidad. Riesgo residual: solo si alguien activa valores no-default (upscale, aniso, preset) macOS y Android divergen a propósito; y la compilación macOS no se puede probar aquí — quedan 3 comprobaciones mínimas para un Mac real.

## (1) Cambios que tocan la ruta compartida usada por Metal

### 1.1 `host/src/gfx/renderer_metal.mm` — intacto salvo wrapper

- Diff HEAD: solo +2 líneas en `renderer_metal.mm:1471`: `Renderer::create_platform()` que delega en `create_metal()`. Sin cambios de estado, samplers, targets, `upscale` (no override: usa el no-op de `renderer.hpp:185-194` que retorna `false`), ni shaders. Metal sigue sin linkar `vk/`, `post.cpp`, `render_thread.cpp` (ver `host/CMakeLists.txt:14,84-105`: `renderer_metal.mm` solo en rama `APPLE`; `vk_backend.cmake` solo en rama `ANDROID`).
- Conclusión: fuente de verdad intacta en código.

### 1.2 `host/src/gfx/d3d9.cpp` — muchos hooks nuevos, todos inactivos por defecto

- `d3d9.cpp:592-612` `refresh_render_thread_flag()`: lee `threading.render_thread` por `mod_schema().find()` + `generation()` cacheada. Ausente o no-bool ⇒ `false` (comentario explícito). `d3d9.cpp:3434-3443` solo crea `create_threaded_renderer` si el flag es true; si no, `create_platform()` síncrono. `h1-diag.log` tiene 0 `render thread on` y 0 `RENDER_THREAD` — OFF confirmado en hardware.
- `d3d9.cpp:574-589` `refresh_async_tex_flag()`: `threading.async_textures` default `true` en `mods/settings.yaml:334-339`, pero el comentario y `jobs::set_async_textures_enabled()` garantizan "termina antes de que el juego continúe, resultado byte-idéntico". No toca Metal (Metal no usa `jobs/texture_worker_pool` en su path; el `thread_local scratch` de `d3d9.cpp:633` solo evita un `vector` por nivel).
- `d3d9.cpp:1181-1187` `sampler_desc()`: añade `graphics_tick()` + `graphics_override_sampler()`. Con defaults GFXMEM (`graphics.cpp:222-242`: `aniso=1`, `trilinear=false`, `lod_bias=0`, `vegetation=1.0`, `reflections="game"`, `streaming=512`, `preset="classic"`) el override es identidad (ver §1.5). Solo diverge si el usuario cambia preset/keys — opt-in documentado.
- Bloque `upscale_host` (`d3d9.cpp:1190-1240` estado, `2290-2420` `read_config/ensure_low/bound_to_low/upscale_now/finish_world/note_draw`): TODAS las llamadas en `prepare_draw` (`d3d9.cpp:1255-1305`), `dev_present` (`1826-1845`), `dev_get_render_target_data` (`2137`), `dev_stretch_rect` (`2174`), `dev_set_render_target` (`2232`), `dev_clear` (`2443-2466`), `dev_set/get_viewport` (`2544,2567`), `dev_set/get_scissor_rect` (`2771,2790`) están gateadas por `us.cfg.active()` (`post.hpp:21`: `mode!=Native && scale<1.0`). Default `upscale.mode=native` (`mods/settings.yaml:284-287`, `post.cpp:26,69`) ⇒ `active()==false` ⇒ coste de un branch, cero GL extra, cero rebind. Metal además hereda el no-op `Renderer::upscale()` (`renderer.hpp:185-194`).
- `d3d9.cpp:1778-1790` `setup_swap_chain()`: `destroy→release` para backbuffer/auto-depth. Comentario: evita ABA `audit3/04` (slots desbindeados antes). En macOS el path es el mismo código compartido pero el síntoma que oculta (reciclaje de nombres GL) no existe en Metal (retire por serial, `renderer_metal.mm:337-367`); comportamiento D3D9 visible idéntico (mismo `rebind(0)` previo).
- `d3d9.cpp:1807-1815` `dev_reset()` RES: propaga `present[0,1]` a `settings().width/height` + log `[RES]`. Compartido; en macOS cambia lo que el menú Display reporta (verdad del panel), no el render.
- `settings().width/height` y `display_modes()` rebuild por `platform::resolution_ladder` (`host/src/settings.cpp:71-103`): solo afecta al menú Display, no a draws.
- `d3d9.cpp:1855-1875` bloque `[RENDER_THREAD]` stats: solo si `g_threaded` (off por defecto).
- `d3d9.cpp:2449` guarda `menu_active` (`0x00BA67A4`): con menú frontend abierto no abre fase world. Compartido, neutro en macOS.

### 1.3 `host/src/gfx/ff.cpp`, `ff.hpp`, `sm.hpp`, `sm_msl.cpp` — ramas GLSL-only, MSL por defecto

- `ff.cpp:709` `ff_vertex(k, lang=msl)`, `ff.cpp:857` `ff_fragment(k, lang=msl)`: el default es MSL. `generate_msl()` (`ff.cpp:927-971`) llama `ff_vertex(k)` / `ff_fragment(k)` / `sm::vertex_function(*vs,k,error)` sin `lang` ⇒ MSL. `generate_glsl()` (`ff.cpp:1074-1140`) llama explícito con `Lang::glsl`.
- `ff.cpp:768-772` `guarded_pow`: `lang==glsl ? "(exp==0?1:pow(base,exp))" : "pow(base,exp)"`. Rama MSL emite el `pow(...)` antiguo byte-idéntico.
- `ff.cpp:1131-1133` guarda `bad_pos = any(isnan(o.pos))||any(isinf(o.pos)) ? float4(2,2,2,1)` SOLO en el epílogo GLSL de `generate_glsl()` (comentario `ff.cpp:1124-1130`); `generate_msl()` no tiene epílogo (Metal NDC==D3D NDC).
- `sm.hpp:207` `enum class Lang{msl,glsl}`; `sm::vertex_function/fragment_function(..., Lang=msl)` default MSL. `sm_msl.cpp:39` `Translator(p,k,lang)` + `glsl_` bool; ramas `glsl_ ? texture()/lessThan/mix/textureLod : sample()/select/...` (`sm_msl.cpp:53,111,227,267,502-549,563-625`). Rama MSL conserva `pow(abs(...))`, `select`, `sample(smp)`, `level()` antiguos.
- `ff.hpp:264-271` añade `struct GlslSources` + `generate_glsl()` sin tocar `generate_msl()`.
- Ver §(2) para la prueba de byte-identidad.

### 1.4 `host/src/gfx/renderer.hpp` — aditivo, no-op en Metal

- `renderer.hpp:113-116` `enum class UpscaleFilter`; `renderer.hpp:159,162` `create_metal` + `create_platform` (comentario: Metal en macOS, Vulkan/GLES en Android); `renderer.hpp:185-194` `virtual bool upscale(...){return false;}` default no-op. Metal no lo overridea ⇒ `d3d9.cpp:upscale_now()` cae a `stretch` lineal solo si `active()` (que en macOS con `upscale.mode=native` nunca ocurre).

### 1.5 `host/src/native/*.cpp/.hpp` — GFXMEM + Android-only bien gateados

- `native/graphics.cpp:222-242` `Cached` defaults = juego actual (`aniso 1`, `trilinear false`, `lod 0`, `vegetation 1.0`, `reflections "game"`, `budget 512`, `preset "classic"`). `graphics_tick()` (`:383-398`) solo re-pokea `0x8a5a80` si `streaming_mb != last_poked` y hay clave `memory.streaming_budget_mb`; `graphics_override_sampler()` (`:403-417`) con `eff==1` y `mip==0/lod==0` retorna `d` intacto. `graphics_vegetation_scale()` (`:419-422`) retorna `1.0` por defecto ⇒ `project2dfx.cpp:1628` `procedural_draw_distance()` idéntico. `graphics_mirror_width()` (`:424-435`) con `"game"` retorna la ladder antigua (`512/1024/2048`). Todo probado por `host.graphics_options` (ctest).
- `native/project2dfx.cpp:1,1628`: solo incluye `graphics.hpp` y multiplica por `1.0` por defecto.
- `native/silentpatch.cpp:1-13` `#ifdef __ANDROID__` para `decode_png_alpha` (`:3640`) y `locale_uses_metric()` (`:1271`): macOS sigue con `CFLocale`/`ImageIO` (`:1296-1308`, `:3694+`). `frame_pacing` (`:1134-1210`) añade `highfps::effective_limit/block_code` + `energy::effective_fps_cap` solo `__ANDROID__`; con `silentpatch.frame_limit=30` y `highfps.*=false` (defaults `mods/settings.yaml:320-332`) `effective==fps`, `clamped==false` ⇒ mismo `sleep_until` que antes. `create_mirror_buffers` (`:819`) llama a `graphics_mirror_width(quality)` que por defecto es la ladder antigua.
- `native/widescreen_hud.cpp:122-200` `HudLive` snapshot por `generation()`; `hud_has_key/number/choice/flag` retornan defaults si el esquema aún no trae `hud.*` (`radar 1.0/bottom_left`, `right 1.0/top_right`, `radar 85.5x78.0`, `hud 0.8`, `aspect auto/16:9`, `fullscreenMap true`). Con `widescreen.hud=false` los slots nunca se registran (`manifest_runtime.cpp:108-122`); con `hud=true` y defaults son identidad (ver `manifest/widescreen-hud.yaml` notas "×1.0/identity at defaults").
- `native/natives.cpp:121-170` `skip_logo_splash/other`: gateados por `native.skip_logos` (`manifest/native.yaml:155-170`); default esquema `false` ⇒ macOS no salta; Android lo pone `true` en `GameActivity.java:260`.
- `native/highfps.cpp`, `hud_layout.cpp/.hpp`, `menu_frontend.cpp`, `platform/energy*.cpp`, `platform/present_fit.cpp`, `jobs/*`, `caps/*`, `bench/*`: no tocan `renderer_metal.mm`; `highfps` solo actúa `>30fps`, `energy` solo `__ANDROID__`, `jobs` termina antes de continuar (byte-idéntico), `caps` puertas con default permitir, `bench` solo con `--bench`.
- `host/src/audio/output_android.cpp` vs `output.mm`: selección por plataforma en `host/CMakeLists.txt:14,84-153`; Metal/macOS sigue con `output.mm`.

### 1.6 `host/src/settings.*`, `runtime/settings/*`, `host/src/main.cpp`

- `settings.hpp:57` + `settings.cpp:71-103` + `main.cpp:252-260,375`: `--bench/--bench-csv/--bench-json`, ladder de resoluciones mismo-aspecto, `set_settings_file()` para el saver del menú. Aditivo; no cambia draws. `display_modes()` rebuild solo añade modos (log `[RES]`), no quita el configurado.
- `runtime/settings/src/settings.cpp`, `mods/settings.yaml`: 9 claves nuevas (ver §(3)): todas con default que preserva comportamiento (`native.skip_logos=false`, `upscale.mode=native/scale=1.0/sharpness=1.0`, `graphics.aa_mode=off`, `highfps.*=false`, `threading.async_textures=true` pero byte-idéntico, `diagnostics.fps_counter=true` solo overlay). Ninguna cambia `generate_msl`.

### 1.7 `manifest/*.yaml`, `mods/settings.yaml`

- `manifest/native.yaml:155-170`: +2 `func_replace` `ma_skip_logo_splash/other` con `setting: native.skip_logos`. En macOS default `false` ⇒ vainilla (interpreter); en Android `true` ⇒ skip. No afecta sombras/GLES.
- `manifest/widescreen-hud.yaml`: split `hud-scale` en `ws_hud_width` vs `ws_right_hud_width`, `ws_hud_height` vs `ws_right_hud_height`, `ws_right_weapon_icon_*`, `ws_hud_radar_*` vs `ws_right_*`, `ws_right_placed`/`ws_radar_placed`, +12 entradas `hud-layout` (`ws_hud_radar_y`, `ws_radar_quad_shift`, `ws_right_clock_y`, etc.). Todas con `setting: widescreen.hud` y notas "identity at defaults". Con `hud=false` (classic antiguo) inertes; con `hud=true` + defaults son identidad. Riesgo macOS: nulo en defaults, pero el `.so` re-liftado contendrá thunks nuevos (invariante `docs/audit2/02`: build==run; hay que empaquetar el mismo dir en APK y en lift).
- `manifest/highfps.yaml`, `manifest/menu-frontend.yaml` (nuevos): gateados por `highfps.*` / `widescreen.hud`; defaults off/identidad.
- `mods/settings.yaml`: +`native.skip_logos`, `upscale.mode/scale/sharpness`, `graphics.aa_mode`, `highfps.wheel_friction/swimming`, `threading.async_textures`, `diagnostics.fps_counter`. `threading.render_thread` NO existe en el esquema ⇒ `refresh_render_thread_flag()` retorna `false` siempre (OFF por defecto, confirmado por 0 `render thread on` en `h1-diag.log`). El dueño (orchestrator) posee esa clave; hasta que la registre, el hilo no existe.
- `formats.cpp`, `vk/*`, `post.*`, `caps/*`, `bench/*`: `vk_backend.cmake` solo incluido en rama `ANDROID` (`host/CMakeLists.txt:104-105`); `post.cpp:26,69` + `post.hpp:21` gatean por `active()`; `caps`/`bench`/`energy` no tocan draws con defaults.

## (2) Guarda solo-GLSL `isnan/isinf(o.pos)` — ¿MSL byte-idéntico?

SÍ, por construcción y por tests (aquí se razona, no se recompila):

- La guarda vive SOLO en `generate_glsl()` (`ff.cpp:1131-1133`): `bool bad_pos = any(isnan(o.pos)) || any(isinf(o.pos)); gl_Position = bad_pos ? ... : ...`. `generate_msl()` (`ff.cpp:927-971`) no contiene `bad_pos`/`isnan`/`isinf` (ver `ff.cpp:954-965`: llama `ff_vertex(k)` default-MSL).
- `ff_vertex(k, Lang::msl)` por defecto + `guarded_pow` rama MSL (`ff.cpp:768-772`) emite el `pow(...)` antiguo. `sm_msl.cpp:548-549` rama MSL emite `pow(abs(...))` antiguo; ramas `slt/sge/cnd/cmp/tex/kil` emiten `select/sample/level` antiguos cuando `glsl_==false`.
- Tests que lo blindan (linux-dev, 44 tests):
  - `gfx.glsl_validates` (`tests/gfx/test_shadergen.cpp:393-444`, `tests/CMakeLists.txt:120`): genera `generate_glsl()` para todo el corpus, exige `isnan(o.pos)` en TODO vertex shader y valida con `glslangValidator` real. Falla si la guarda se pierde; no mira MSL.
  - `gfx.pow_guard` (`test_shadergen.cpp:336-392`, `--check-pow-guard`): para cada clave FF con `pow(max(...))` exige `== 0.0 ? 1.0 : pow(...)` en GLSL Y exige que MSL NO contenga `== 0.0 ? 1.0`; para cada clave SM con `pow(abs(` exige `pow(max(abs(` en GLSL Y exige que MSL NO contenga `pow(max(abs(`. Mensaje explícito `MSL generator changed (macOS regression)` (`:357-358,380-381`). Es el falsificador byte-idéntico.
  - `--dump-msl DIR` (`test_shadergen.cpp:324-334`): vuelca `generate_msl()` por clave para `diff` antes/después. No se corre aquí (regla: no rebuild), pero es la 1ª comprobación pedida para el Mac real (ver final).
- Estado actual: `ctest` 44/44 (incluye `gfx.glsl_validates`, `gfx.pow_guard`, `gfx.bc_decode`, `gfx.upscale`, `gfx.retire/cmd_queue/render_thread`, `caps.gates`, etc.), Android `BUILD_OK`, APK `android/build/MacAndreas-android.apk` (143 MB, 2026-12-06). La guarda NO se ha extendido a `w<=0` (correcto: pendiente y vetado por `docs/audit2/15 §H2`: rechazar `w<=0` no es clip-equivalente).

## (3) ¿Desactivan `CLASSIC_DEFAULTS` + `--set` todos los efectos opcionales? ¿Qué parches quedan ACTIVOS incondicionalmente?

NO. `CLASSIC_DEFAULTS` apaga efectos con `setting:` pero NO deshornea nada (ver `docs/audit2/02-clean-recompile.md` H-1/H-3/H-4 y `docs/audit2/01-unconditional-mods.md`).

### 3.1 `CLASSIC_DEFAULTS` actual (`GameActivity.java:73-101`)

```java
silentpatch.coloured_zone_names=false, directional_from_sun=false,
true_invincibility=false, minimal_hud=false, sliding_mission_title=false,
sliding_odd_job_text=false, frame_limit=60, highfps.wheel_friction=true,
highfps.swimming=true, widescreen.aspect_fov=true, cutscene_borders=off,
cutscene_border_animation=false, hud=true, fullscreen_map=false,
project2dfx.distant_lights=false, distant_light_shadows=false,
searchlights=false, shadow_distance=1, view_distance=0, draw_distance=1,
detail_distance=1, distant_traffic=off, trainer.enabled=false
+ startGame(): native.skip_logos=true (GameActivity.java:260), --resolution WxH panel (GameActivity.java:264-267)
+ overrides por --es args (GameActivity.java:287-293, último --manifest gana)
+ env A/B: MA_GLITCH_PROBE=0, MA_GLITCH_EVERY=6, MA_SKIP_EMPTY_FRAME/MA_RENDERER/MA_VK_VALIDATION (GameActivity.java:300-306)
```

Cambios vs el `CLASSIC_DEFAULTS` citado en `docs/audit2/01-02/11`: `frame_limit` ahora `60` (antes `30`), `aspect_fov`/`hud` ahora `true` (antes `false`), +`highfps.*=true`, +`skip_logos`. Siguen recortados `shadow=1/view=0/draw=1/detail=1/distant_*=false/off` (ver §4).

### 3.2 Qué SÍ apaga (`manifest_runtime.cpp:17-29,68-202`)

Solo entradas CON `setting:` boolean: `func_replace/call_redirect/mid_hook/operand_slot/data_slot/vtable/imm_redirect/data_poke` con `*on==false` no se registran (o saltan al original). Evidencia en hardware antiguo: `545 switched off by settings` (`round2-gameplay.log:345` citado en `01 §1`). `byte_patch/nop` SE APLICAN SIEMPRE (`manifest_runtime.cpp:192-197`, `memcpy` sin mirar `*on`), y sin `setting:` siempre activas (`:17-20`). Además `manifest.cpp:532-538` PROHÍBE `setting:` en `byte_patch/nop` ("lift-time patches cannot switch at run time") y `:526-530` exige `setting` homogéneo por grupo. Conclusión de `01 §4` y `02 H-3`: "mods off" a nivel binario no existe.

### 3.3 Qué queda ACTIVO incondicionalmente (sigue vigente hoy)

Inventario exacto en `docs/audit2/01 §2` (U-01..U-06); verificación actual: `manifest/silentpatch.yaml` tiene 299 `kind:` y solo 11 con `setting:` (grep actual); `manifest/project2dfx.yaml` tiene 58 `kind:` y 0 con `setting:`. Es decir, ~288 + 58 entradas siempre activas + horneadas en `libgta_sa_native.so` (`sa-recomp/lift.cpp:185-342`, `02 H-1`). Lista corta relevante a glitches (sin repetir el informe, solo estado):

- U-01 `extra-directionals` (`silentpatch.yaml:1977-1983`, `mid_hook 0x735881→sp_extra_directionals`, sin `setting:`): 4→6 luces. Sigue instalado.
- U-02 bloque stencil-shadow SIEMPRE: `shadow-camera-update` 2 (`:1787-1799`), `ma_toggle_shadow_edge` (`native.yaml:149-154`), `static-shadow-alpha` 1 (`:563`), `stored-shadow-alpha` 1 (`:570`), `stencil-shadow-pads` 3 (`:448-465`), `shadow-rotated-objects` 2 (`:1167-1181`). Todos sin `setting:` (o con grupo sin `setting:`). Siguen instalados.
- U-03 coronas/pools: `game-corona-distances` 3 (`project2dfx.yaml:1-7,40-46,56-63`), `lod-lights` 9 (`:9-95` salvo `moving_things_render` no-op). Sin `setting:`. Siguen.
- U-04 visibilidad/alpha procedural: `object-distance` 18-19 (`:307-449` + `byte_patch 0x5545e2`), `procedural-objects` 2 (`:451-466`), `detail-distance` 2 (`:289-306`). Sin `setting:`. Siguen.
- U-05 `moon-phases-mask` (`silentpatch.yaml:2097-2102`, sin `setting:`). Sigue.
- U-06 `lightbeam` 15 (`:1512-1642`, sin `setting:`). Sigue.
- Controles que NO perseguir (identidad con `shadow=1/view=0`): `shadow-distances` 18, `view-distance` 4, `light-pools/moving_things_render` no-op por flag (`01 §5`).
- Crash conocido si se poda mal: `collision-data-init` 3 (`silentpatch.yaml:87-99`, `sp_coldata_malloc_init`) + `pool-limits/streaming-memory/alpha-lists` (`01 §3`, `02 H-2`: thunk huérfano `0x01561793` si build≠run).

Veredicto §(3): `CLASSIC_DEFAULTS` + `--set` NO desactivan U-01..U-06; solo los enmascaran parcialmente (menos draws) o los dejan igual. La única vía limpia es podar el directorio manifest Android-only (datos, no código) o recompilar el invitado con manifest limpio (invariante `02 H-4/H-5`: `build==run`; `android/build-apk.sh:83-87` copia `manifest/*.yaml` a assets, `GameActivity.java:271-275` lo pasa con `--manifest`). Nada de esto se ha hecho en esta ronda (correcto: fuera del alcance de este informe).

## (4) ¿Enmascaran `shadow_distance=1 / view_distance=0 / draw/detail=1` pop-in/LOD? ¿Qué dicen `11` y `14`?

SÍ, y siguen activos en el `CLASSIC_DEFAULTS` actual (`GameActivity.java:95-98`).

- `docs/audit2/11-settings-parity.md` S-01 (confianza ALTA): el mundo recortado no es vainilla ni es paridad — es un tercer estado que esconde H1/F4 por culling. `pool_range = 40×shadow` (`project2dfx.cpp:781`): 40 m con `=1` vs 160 m con `=4.0` (default esquema `settings.yaml:236-244`). `view 0` = far del juego vs `500` (`:246-254`); `draw/detail 1` vs `1.5` (`:256-274`, `normal_cap=300×detail`, `project2dfx.cpp:306`). "Cosas sueltas" y sombras lejanas que "desaparecen": en buena parte NO se dibujan (culling), no es que se dibujen mal. Cualquier comparativa fps/glitches macOS↔Android con estos valores es inválida (escenas distintas). Falsificador (sin rebuild): `--es args "--set project2dfx.shadow_distance=4.0 --set project2dfx.view_distance=500 --set project2dfx.draw_distance=1.5 --set project2dfx.detail_distance=1.5 --set project2dfx.distant_traffic=vehicles --set project2dfx.distant_lights=true --set project2dfx.distant_light_shadows=true --set project2dfx.searchlights=true"` y comparar misma escena pineada. Diff mínimo solo-`android/` en `GameActivity.java:77-84` (11 §S-01).
- S-02: `frame_limit` duplicado `60`+`30` ganaba `30`; HOY el default es `60` + `highfps.*=true` (GameActivity.java:84-86) con auto-clamp a 30 en misiones/escuelas (`silentpatch.cpp:1154-1210`, `docs/modern/10-fps-pacing.md`). Ya no es el duplicado `60/30` de `11`.
- S-03: `silentpatch.units` sin fijar era la única de las 10 sin fijar VIVA y no-determinista (macOS `CFLocale` vs Android `persist.sys.locale`). Sigue sin fijar en `CLASSIC_DEFAULTS` (solo afecta HUD de distancias, no glitches).
- S-04/S-05: 8 numéricas widescreen + `distant_light_size` inertes con maestros en off; HOY `aspect_fov/hud=true` (antes `false`), luego la geometría ya NO es stretch 4:3 sino Hor+ (cambio a favor de paridad macOS; ver `11 §S-04` y `14 §1e`).
- `docs/audit2/14-original-roadmap.md` V-01/V-02/V-03: half-pixel Y con signo invertido por el espejo GLSL (NO aplicado: el diff propuesto tocaba solo `pre=0` y crearía la desalineación que pretende arreglar; requiere falsificador Linux `o.pos.y` vs `gl_Position.y`); `pow(0,0)` SM sin guarda (YA CUBIERTO en `sm_msl.cpp:548-549` solo-GLSL, ver §2); truncamiento `bc_decode.cpp` ±1 LSB (YA CUBIERTO con redondeo HW + test `gfx.bc_decode`, `mix +div/2`, `/7 +3`, `/5 +2`; llamador único `renderer_gles.cpp:529`, Metal usa BC nativo ⇒ no-op en macOS). `14 §3` lista lo verificado-equivalente (INTZ/2px/fin-encoder, `compare/stencil_op`, `prepare_draw`, `build_pipeline_key/uniforms`, etc.).
- Estado h1: con `shadow=1/view=0/draw/detail=1` los 10 `[GLITCH]` de `h1-diag.log` ya ocurren DENTRO del rango corto (draws 593..925, no mundo ausente). Subir a paridad (`4.0/500/1.5/vehicles/true`) es diagnóstico, no fix: si los glitches "vuelven" a `4.0` y se calman a `1`, S-01 confirmado como enmascaramiento; si persisten con la misma firma a `1` y `4.0`, settings queda exonerado y el residuo es renderer/driver/contenido (candidatos `audit3/01-04`: copy quads aditivos, feedback 64x64, lifetime ABA, sky NaN ya acotado).

## Lista de divergencias Metal↔GLES (con archivo:línea)

Solo nuevas o confirmadas vigentes tras la oleada; D-01..D-23, S/R/F/G/I/P previas se citan, no se repiten.

| # | Divergencia | Metal | GLES hoy | Archivo:línea | ¿Toca macOS? |
|---|---|---|---|---|---|
| N-01 | Guarda `isnan/isinf(o.pos)` solo-GLSL | sin epílogo (NDC==D3D) | `bad_pos ? (2,2,2,1) : remap` | `ff.cpp:1131-1133`, `generate_glsl:1074-1140` vs `generate_msl:927-971` | NO (MSL byte-idéntico, `gfx.pow_guard`+`--dump-msl`) |
| N-02 | `pow(0,0)` FF solo-GLSL | `pow(base,exp)` | `(exp==0?1:pow(...))` | `ff.cpp:768-805` | NO |
| N-03 | `pow(0,0)` SM solo-GLSL | `pow(abs(a),b)` | `pow(max(abs(a),1e-6),b)` | `sm_msl.cpp:548-549` | NO |
| N-04 | `slt/sge/cnd/cmp/tex/kil` spelling | `select/sample/level/any(<0)` | `lessThan/mix/texture/textureLod` | `sm_msl.cpp:502-625` | NO (rama `glsl_`) |
| N-05 | `upscale` world→backbuffer | no-op (`renderer.hpp:185-194`, `renderer_metal.mm` sin override) | `GlesRenderer::upscale` vía `post.cpp` + `d3d9.cpp:1190-2790` hooks | `renderer.hpp:113-116,185-194`, `d3d9.cpp:2443-2466`, `post.cpp:26,69` | NO con `mode=native` (un branch); SÍ diverge a propósito si `mode!=native` |
| N-06 | Sampler GFXMEM | `sampler_desc` juego | `+graphics_override_sampler` por draw | `d3d9.cpp:1186-1187`, `graphics.cpp:403-417` | NO con defaults (`aniso1/trilinear off/lod0`) |
| N-07 | Vegetación/mirrors/budget live | fijos del juego | `graphics_tick()` + pokes | `project2dfx.cpp:1628`, `silentpatch.cpp:819`, `graphics.cpp:383-435` | NO con defaults (`1.0/game/512`) |
| N-08 | Render thread | síncrono | proxy `render_thread.cpp` + `cmd_queue/retire` | `d3d9.cpp:592-612,3434-3443` | NO (OFF: clave ausente⇒false; `h1-diag.log` 0 `render thread on`) |
| N-09 | Texturas async | síncrono | `jobs::convert_parallel` + scratch | `d3d9.cpp:574-589,632-640` | NO (byte-idéntico, termina antes de continuar) |
| N-10 | `create_platform` | `create_metal` (`renderer_metal.mm:1471`) | GLES/ANGLE o Vulkan opt-in (`renderer_gles.cpp:2581-2595`, `MA_RENDERER=vulkan`) | `renderer.hpp:162`, `renderer_gles.cpp:2581`, `host/CMakeLists.txt:104-105` | NO (compilación por plataforma) |
| N-11 | `decode_png_alpha`/locale | `CoreFoundation/ImageIO/CFLocale` | `AImageDecoder/persist.sys.locale` | `silentpatch.cpp:1271-1308,3640-3697` | NO (`#ifdef __ANDROID__`) |
| N-12 | `frame_pacing` highfps+energy | limiter vanilla | `effective_limit/block_code` + `energy::cap` | `silentpatch.cpp:1134-1210` | NO con `frame_limit=30` o `highfps=false`; con `60+highfps=true` diverge a propósito en pacing (no en geometría) |
| N-13 | HUD layout live | estático del manifest | `HudLive` por `generation()` + `hud.*` keys | `widescreen_hud.cpp:122-200`, `manifest/widescreen-hud.yaml:34-100` | NO con defaults (×1.0/identity) |
| N-14 | Formatos `formats.cpp` | BC nativo | `decode_bc` CPU + `GL_EXT_clear_texture` | `bc_decode.cpp:21,64,68`, `renderer_gles.cpp:459-529` | NO (único llamador GLES; redondeo HW ya integrado) |
| N-15 | `vk/` + `ANGLE` bundled | n/a | `ma_vk_backend` solo Android + `libEGL_angle/libGLESv2_angle` | `host/CMakeLists.txt:92-105,153-169` | NO |
| N-16 | `caps/bench/post/audio_android` | n/a | gates/logs/overlay | `host/src/caps/*`, `host/src/bench/*`, `post.*`, `audio/output_android.cpp` | NO (caps default permitir, bench solo `--bench`, audio por plataforma) |
| U-01..U-06 | Parches incondicionales (luces extra, stencil-shadow, coronas 300/550m, visibilidad, moon, lightbeam) | mismo contenido, Metal tolera | GLES los sufre (uniforms/overdraw/stale) | `manifest/silentpatch.yaml:1977-1983,1787-1799,563-572,448-465,1167-1181,2097-2102,1512-1642`, `manifest/project2dfx.yaml:1-95,307-466` | SÍ afectan a ambos (horneados en lift); `CLASSIC_DEFAULTS` NO los quita |
| S-01 | Distancias recortadas | `4.0/500/1.5/vehicles/true` | `1/0/1/1/off/false` | `GameActivity.java:92-99`, `11 §S-01`, `project2dfx.cpp:781,306` | Enmascara, no fija; A/B por `--es args` |

Explícitamente NO reaplicado (falsificado o vetado): H-A/H-B/H-C (`d3d9-shared-audit.md §7`), re-emit DECR, `GL_DEPTH32F_STENCIL8` (revertido a `D24S8`, `renderer_gles.cpp:452` vs `renderer_metal.mm:135,1225-1250`), sonda de mapeo persistente (1.8 fps, retirada), V-01 half-pixel (sin falsificador Linux; `14 §V-01`), `w<=0` discard (vetado en `15 §H2` y aquí: abre agujeros en suelo/cielo).

## Veredicto "macOS intacto: SÍ / NO / DUDOSO"

**SÍ — macOS intacto en comportamiento con defaults actuales.**

Evidencia:

- `renderer_metal.mm` diff HEAD = +2 líneas wrapper (`:1471`), cero cambios de render. `host/CMakeLists.txt:14,84-90` sigue compilando Metal solo en `APPLE`; `vk/`/`post`/`render_thread`/`output_android`/`energy_android` solo en `ANDROID` o tras `#ifdef`.
- Ruta MSL byte-idéntica por construcción (`ff.cpp:709,857` default `msl`; `generate_msl:927-971` sin `lang`; `sm.hpp:207-209` default `msl`; `sm_msl.cpp` ramas `glsl_`): `gfx.pow_guard` (`test_shadergen.cpp:336-392`) falla con `macOS regression` si MSL cambia; `gfx.glsl_validates` (`:393-444`) exige la guarda en TODO GLSL. `ctest` 44/44 en linux-dev (contiene ambos + `gfx.bc_decode/upscale/retire/cmd_queue/render_thread`, `caps.gates`, etc.).
- `d3d9.cpp` nuevo es inerte con defaults: `upscale.mode=native` ⇒ `active()==false` (un branch, 0 GL); GFXMEM defaults identidad; `threading.render_thread` ausente ⇒ `false` (`d3d9.cpp:607-610`) + 0 `render thread on` en `h1-diag.log` (3710 líneas); `async_textures=true` byte-idéntico.
- `manifest` nuevo es inerte con defaults: `skip_logos=false` en esquema (macOS no salta), `hud-layout` ×1.0 identity, `highfps=false` en esquema, `upscale/graphics` defaults juego. El riesgo `02 H-4` (build==run) es de artefacto, no de código: hay que empaquetar el mismo `manifest/` en lift y APK.
- `h1-diag.log` exonera al estado compartido: 0 `glerrors`, 0 `fence_waits`, stencil equilibrado, `draws=593..925` en los 10 `[GLITCH]` (H1 falsificada). El residuo es contenido/driver (familias `audit3/01-04`), no regresión macOS.

Matiz honesto (por qué no "SÍ absoluto"): aquí no hay Mac, luego la compilación `APPLE` no se ha probado en esta ronda; y con valores no-default (`upscale!=native`, `aniso>1`, `preset!=classic`, `shadow=4.0`, etc.) macOS y Android divergen a propósito (es lo pedido). Por eso las 3 comprobaciones mínimas de abajo son obligatorias antes de cerrar.

## Las 3 comprobaciones mínimas en un Mac real

1. **MSL byte-idéntico + validación GLSL (5 min, sin dispositivo):**
   ```sh
   cmake --preset linux-dev && cmake --build --preset linux-dev --target test_shadergen
   ./build/linux-dev/tests/gfx/test_shadergen --dump-msl /tmp/msl-before
   # (tras git stash del working tree) repetir a /tmp/msl-after; diff -r debe ser vacío
   ctest --preset linux-dev -R 'gfx\.(glsl_validates|pow_guard|bc_decode|upscale)' --output-on-failure
   ```
   Criterio: `diff -r` vacío + `pow_guard` "MSL unchanged" + `glsl_validates` 0 fallos. Falsifica N-01..N-04.

2. **Build macOS + boot menú sin glitches (30 min, Mac con Xcode):**
   ```sh
   cmake --preset macos-dev && cmake --build --preset macos-dev
   ./build/macos/sa-host --game <gta_sa.exe> --manifest manifest --settings-schema mods/settings.yaml --pin-camera <vista> --capture-frames 1785,1786,1787
   ```
   Criterio: compila sin warnings nuevos en `ff/sm/d3d9/native/settings`, arranca, 0 `shader failed`/`framebuffer incomplete`, thumbs estables. Falsifica regresión de includes/APIs compartidas.

3. **A/B de paridad de distancias en Android (1 corrida, sin rebuild, con el APK ya construido `android/build/MacAndreas-android.apk`):**
   ```sh
   adb logcat -c; adb shell am force-stop org.macandreas.android
   adb shell "am start -n org.macandreas.android/.GameActivity --es args '--keys 600:return,900:return,1200:return --ignore-focus-loss --set project2dfx.shadow_distance=4 --set project2dfx.view_distance=500 --set project2dfx.draw_distance=1.5 --set project2dfx.detail_distance=1.5 --set project2dfx.distant_traffic=vehicles --set project2dfx.distant_lights=true' --es MA_GLITCH_EVERY 1"
   sleep 100; adb logcat -d -s MacAndreas:V > /tmp/opencode/parity-check.log
   grep -E '\[GLITCH\]|\[SKIP\]|\[DIAG\]' /tmp/opencode/parity-check.log
   ```
   Criterio `11 §S-01`: si el parpadeo vuelve a `4.0` y se calma a `1`, es enmascaramiento (settings), no regresión Metal; si persiste idéntico a `1` y `4.0`, settings queda exonerado. No tocar `ff.cpp`/`d3d9.cpp`/manifest hasta tener este dato.

---
*No se tocó nada: informe solo-lectura. `git status --short` y `git diff --stat HEAD` muestran el working tree sin commit tal cual; este archivo es el único creado (`docs/audit3/18-macos-parity.md`).*
