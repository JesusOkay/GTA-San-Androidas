# 16 — Invariantes del MacAndreas original (ROADMAP/README, M1–M10) violados por el port Android

- Fecha (UTC): 2026-12-05. Rol: subagente de investigación (solo lectura).
- Repo: `/home/jesus/.src/MacAndreas` (port a Android ARM64; todo el trabajo del port SIN COMMIT).
- Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, GLES 3.2.
- Backend bueno-conocido: `host/src/gfx/renderer_metal.mm` (macOS/Metal).
- Backend nuevo: `host/src/gfx/renderer_gles.cpp` (Android/GLES).
- Método: solo lectura (`read`, `grep`, `git status`, `ctest -N` con timeout). No se editó ningún archivo existente, no se ejecutó `adb`, no se reinició la app, no se reconstruyó el APK, no se delegó.
- Documentos previos NO repetidos: `docs/shadow-glitch.md` (H1–H5), `docs/d3d9-shared-audit.md` (H-A/H-B/H-C falsificadas con logs reales: 249 draws DECR/cull=2 y 246 INCR/cull=3, 0 `shader failed`/`framebuffer incomplete`), `docs/gles-vs-metal.md` (D-01–D-23; D-18, D-21, D-22, D-02 ya integrados: `write_mask` tras pools, `GL_DITHER` off, MIRRORONCE→CLAMP, zero-init con `GL_EXT_clear_texture`), ni `docs/audit/07-audio.md` (reloj/audio/suspensión) ni `docs/audit/12-tests-perf.md` (cobertura/tests). Todo lo de abajo es NUEVO y es del dominio "qué garantiza el original y Android ya no lo cumple".

Fuentes primarias: `ROADMAP.md`, `README.md`, `mods/settings.yaml`, `manifest/native.yaml`, `manifest/silentpatch.yaml`, `manifest/project2dfx.yaml`, `android/app/src/main/java/org/macandreas/android/GameActivity.java`, `host/src/platform/window_android.cpp`, `host/src/platform/android_bridge.h`, `host/src/platform/android_jni.cpp`, `host/src/platform/window.hpp`, `host/src/win32/user32.cpp`, `host/src/win32/process.cpp`, `host/src/win32/paths.cpp`, `host/src/guest_memory.cpp`, `host/src/gfx/renderer_gles.cpp`, `docs/android.md`, `docs/android-renderer.md`, `PROGRESS.md`.

---

## 1. Qué dice el original (invariantes M0–M12 que importan a renderer/sombras/timing/parches)

### M0 — Reglas de base (`ROADMAP.md:41-59`, `ROADMAP.md:13-26`)

- Solo se acepta `gta_sa.exe` 1.0 US de 14.383.616 bytes, SHA-256 `a559aa77…` (`ROADMAP.md:20`). Cualquier otro se rechaza.
- La memoria invitada usa las direcciones x86 originales dentro de una región de 4 GB: `host = guest_base + guest_addr`, nunca relocalizada (`ROADMAP.md:52-53`).
- No hay cargador ASI ni DLL invitadas: el código de los mods se portea, no se carga (`ROADMAP.md:54`).
- Plataforma host: Apple Silicon, macOS 26+ (`ROADMAP.md:21`). Hilos reales, con modo debug `serialize` bajo un lock global (`ROADMAP.md:22`).

### M1 — Lift y boot (`ROADMAP.md:428-529`)

- `GuestCtx` a cero con bases de segmento planas; solo FS apunta al TEB (`ROADMAP.md:399-400`).
- `finish_call`: cada `call` invitada termina en `finish_call` que despacha por `eip` hasta la dirección de retorno esperada, porque `.HOODLUM` usa `push addr; ret` como salto (`ROADMAP.md:462-466`).
- Llamadas directas entre funciones levantadas se rutearon por `__remill_function_call` (tabla hash exportada `ma_functable`), no como llamadas LLVM directas, para que funcionen SEH, `func_replace`, intérprete y la reparación `ret`-como-`jmp` (`ROADMAP.md:467-474`).
- `invoke_thunk` ya no guarda puntero a `std::vector` (carrera que tumbaba al hilo CdStream); la tabla es `std::deque` (`ROADMAP.md:578-580`).
- `__remill_jump` no recursa en la pila host: guarda `pending target` y `dispatch` loopea; si no, el bucle del juego desborda la pila de 8 MB a los ~600 frames (`ROADMAP.md:586-588`).
- Registro virtual mapea `Shell Folders\Personal` a `C:\Users\Player\Documents` → `~/Library/Application Support/MacAndreas/Documents` (`ROADMAP.md:480`).
- `tso: true` en `CdStreamThread` (`0x00406560`), `CdStreamSync` (`0x0156cd80`) y `CdStreamGetStatus` (`0x01563850`) escribe `tso.txt`; el lifter emite `acquire/release` en esas trazas (`ROADMAP.md:819-823`, `manifest/native.yaml:36-55`).
- `CreateDevice` pasa `0x50` (pure + HWVP) sin `D3DCREATE_FPU_PRESERVE`: el original corre x87 en precisión simple desde la creación (`ROADMAP.md:594-595`, `ROADMAP.md:786-794`).
- `LoadLibraryA`/`GetModuleHandleA` fallan para módulos sin implementación nativa (`wmvcore.dll`, `QuickTime.qts`, `mscoree.dll`): desactiva user tracks WMA/QuickTime como en una máquina sin ellos (`ROADMAP.md:596-598`).

### M2 — Primer frame (`ROADMAP.md:530-679`)

- Ventana `NSWindow` + `CAMetalLayer` en píxeles (Retina-aware); el hilo principal invitado ES el hilo host, así que `PeekMessageA` y `Present` bombean AppKit (`ROADMAP.md:541-544`).
- D3D9 subset v0 con vtables completas; lo no implementado loguea una vez y devuelve un default (`ROADMAP.md:546-549`, `ROADMAP.md:629-641`: 59 entry points).
- Fixed-function: pretransformados/transformados con half-pixel offset D3D9, 8 luces, gen/transform de texcoords, todos los stage ops, specular, fog por vértice/tabla, alpha test; blend/depth/stencil/sampler a objetos cacheados (`ROADMAP.md:550-551`).
- Vértices/índices copiados por draw a un staging ring (`ROADMAP.md:552-553`); texturas con copia en memoria invitada, conversión fuera de BGRA8 al `unlock`, DXT1/3/5 como BC1/2/3 (`ROADMAP.md:553-555`).
- `--resolution WxH` es el único modo que reporta el adaptador; `--capture-dir`, `--exit-after-frames` (`ROADMAP.md:554-555`).
- Teclado AppKit→VK + scan-1 con repeat/extended/transition, `GetKeyState` incl. L/R shift, estado DInput (`ROADMAP.md:561-565`); `--keys` con tap que dura hasta que el juego presenta un frame, contado por `PeekMessageA` vacíos (`ROADMAP.md:566`, `ROADMAP.md:829`).
- `GetDXVersion` reemplazada por nativa (`manifest/native.yaml:1-6`); `defaultFullscreenRes` (`0x008d6218`) y `GcurSelVM` (`0x008d6220`→1) + `m_nPrefsVideoMode/m_nDisplayVideoMode` (`0x00ba681c`) con pokes nativos para no pedir 800×600×32 (`manifest/native.yaml:8-34`, `ROADMAP.md:574-576`, `ROADMAP.md:722-728`).
- Movies: fake filter graph con pl_mpeg; `PeekMessageA` avanza por wall-clock; letterbox vía capa Metal; `EC_COMPLETE` al final; skip con Enter/Espacio/Escape/Tab o pad-0 (`ROADMAP.md:603-613`, `ROADMAP.md:581-585`).
- Pausa por foco: `WM_KILLFOCUS` limpia `ForegroundApp` (`0x8d621c`) y el loop duerme 100 ms sin correr frames, en menú y en juego (`ROADMAP.md:710-712`).

### M3 — Menú (`ROADMAP.md:680-759`)

- Ratón AppKit→`WM_MOUSEMOVE` en píxeles de cliente, rueda en notches de 120, coalescing como Windows; `ShowCursor`/`SetCursorPos` con warp real (`ROADMAP.md:690-696`).
- `GetVideoModeList` (`0x745af0`) reemplazada por nativa: cada modo exclusivo ≥640×480 tiene etiqueta; vainilla solo etiquetaba 4:3/5:4/5:3/16:10 y crasheaba copiando la etiqueta NULL de 1280×720 (`manifest/native.yaml:22-27`, `ROADMAP.md:697-703`, `ROADMAP.md:721-722`).
- Settings en `gta_sa.set`; registro virtual sin persistencia; user files en `.../Documents/GTA San Andreas User Files` (`ROADMAP.md:704-706`).
- Heap invitado: los `realloc` que encogen (y los que crecen dentro del bloque) se quedan in place; si no, `effects.fxp` + `FxMemoryPool_c` + audio de 1,2 MB corrompían blueprints y `FxManager_c::Update` caía en el primer frame (`ROADMAP.md:715-720`).
- WinMain sale por el flag de quit del menú (`0xba67a5`), no por `WM_QUIT`; Return sale con código 13 como en Windows (`ROADMAP.md:731-732`).

### M4 — In-world (`ROADMAP.md:760-864`)

- Traductor SM1.1–2.0→MSL (`host/src/gfx/sm.cpp`, `sm_msl.cpp`); constantes en bloques completos; fog/alpha tras el pixel shader; `a0` SM1 floor/SM2 round; SM3/predicación/MRT/depth rechazados (SA no los usa); 0 draws con shader saltados en la ruta (`ROADMAP.md:775-785`).
- x87 con PC=24 tras `CreateDevice`; `FLDCW/FNSTCW` round-trip; `fadd/fsub/fmul/fdiv/fsqrt` redondean a float con PC=0; `fyl2x/f2xm1/fpatan/fprem/fscale` exentos vía `ma_x87_exact_*` (`ROADMAP.md:786-794`); diferencial lifted-vs-intérprete 337/0 en 360 leaf x87 (`ROADMAP.md:810-816`); cobertura intérprete cero en la ruta (`ROADMAP.md:823-828`).
- Ruta de 10 min no frame-determinista: la física avanza por tiempo medido; en máquina cargada cambia el destino (`ROADMAP.md:838-840`).

### M5 — Audio (`ROADMAP.md:865-945`)

- Mezclador a 48 kHz estéreo flotante; volumen en centésimas de dB, pan solo atenúa el lado lejano; suma clampada (`ROADMAP.md:877-879`).
- Los cursores de play avanzan solo cuando el mezclador consume: streaming, `GetCurrentPosition` y timing de cutscenes corren con el reloj de audio, no con wall time; buffers no-loop paran y rebobinan; write cursor +10 ms (`ROADMAP.md:880-882`).
- DS3D solo panea (listener en origen mirando +Y con top −Z, rolloff/doppler a 0, volumen/distancia por `SetVolume`, Doppler por `SetFrequency`) (`ROADMAP.md:883-888`).
- Salida CoreAudio a 48 kHz; con `--no-audio`/sin dispositivo, hilo silencioso de 10 ms con el mismo reloj para no parar el juego (`ROADMAP.md:889-895`).

### M6 — Vanilla jugable (`ROADMAP.md:946-1083`)

- Modos ventana/borderless/fullscreen nativo; carta retenida con aspect, puntero mapeado por el mismo rect (`ROADMAP.md:956-965`).
- Captura de ratón reemplaza `ClipCursor`: puntero congelado/oculto, look con movimiento raw, puntero virtual confinado; Command lo libera (`ROADMAP.md:966-973`).
- Mouse look con deltas raw `GCMouse` (Y negada) como counts DInput; fallback AppKit si no hay raw en 0,25 s; fracciones con carry entre `GetDeviceState` (`ROADMAP.md:974-977`).
- x87 preserva C0–C3 en `fld/fadd/...` (22 escrituras Remill eliminadas); si no, puertas no abrían y peds atravesaban cajas (`ROADMAP.md:978-981`, `ROADMAP.md:1032-1041`).
- Quit con Cmd-Q→`WM_CLOSE` como el botón; segundo Cmd-Q mata (`ROADMAP.md:985`, `ROADMAP.md:1023-1027`).
- Saves `GTASAsfN.b` vía la rutina del menú (`0x619060`), rehusados con `OnAMissionFlag`; chequeo tamaño/bloque/checksum (`ROADMAP.md:986-992`).

### M7 — Infra de mods (`ROADMAP.md:1084-1273`)

- Inventario/pinning/triage; `manifest-check` + `mod_inventory check` en CI; settings unificadas en `mods.conf` (`--settings`, `--set`); `setting` debe ser bool conocido; `byte_patch`/`nop` no aceptan `setting` (se liferían dentro) (`ROADMAP.md:1095-1141`).
- Lowering: `call_redirect` reescribe `call rel32/call [mem]` a `0xE0000000+site`; `mid_hook` convierte la dirección en cabeza de traza `sub_<addr>_body` + wrapper `__ma_mid_hook` con `resume:` (incl. `+N`) (`ROADMAP.md:1142-1151`, `ROADMAP.md:1329-1331`).
- Harness: `--watch-chain`, `image_diff.py`, cámara fijada con `CCamera::SetCamPositionForFixedMode` (`0x50bec0`) + `TakeControlNoEntity` (`0x50c8b0`) + `Restore` (`0x50b930`) sobre `TheCamera` (`0xb6f028`) (`ROADMAP.md:1169-1182`).

### M8 — Widescreen (`ROADMAP.md:1274-1598`)

- `CDraw::CalculateAspectRatio` (`0x6ff420`) con `RsGlobal` (`0xc17044/0xc17048`) en vez de 4:3; `SetFOV` (`0x6ff410`) Hor+ fuera de cutscenes/bordes; `CameraSize` (`0x72fc70`), `CalculateFrustumPlanes` (`0x514d63`), offsets de aim, sky×aspect/(4:3), sprites por ancho/alto de pantalla (`ROADMAP.md:1301-1321`).
- 326 `operand_slot` + 4 `data_slot` refrescados cada frame y al aplicar/restaurar el canvas del menú; `StretchX` (`0x5733e0`) como `func_replace` sin shortcut 640; canvas de menú que estrecha `RsGlobal.width`, refresca slots, mueve 2D y el ratón (`ROADMAP.md:1340-1368`).
- Comprobado: medios 4:3 idénticos a 16:10/16:9/21:9 salvo Hor+ (0,39–0,42%); con `aspect_fov=false` difiere 44–61% (stretch vainilla) (`ROADMAP.md:1489-1490`); HUD 68 px y dinero 127 px a todos los ratios con la capa HUD (`ROADMAP.md:1493-1496`).

### M9 — SilentPatch (`ROADMAP.md:1599-1898`)

- 163 keep / 21 replace / 20 drop; frame limiter nativo (`manifest/native.yaml:57-63`, `silentpatch.frame_limit` 30/60/uncapped, duerme en reloj host, quita el busy-wait de 14 ms) (`ROADMAP.md:1849-1851`).
- D3D9 guarda 16 luces (0–7 slots shader + la primera libre para extras); sin esto CJ dependía del orden de dibujado (1,1–1,3% Hor+) (`ROADMAP.md:1771-1779`).
- Cámara de sombra nativa `CShadowCamera::Update` (arma + jetpack) compartida con `CPed::RenderWeapon` (`ROADMAP.md:1780-1800`); luna con sprite de alfa solo (`D3DCRS_COLORWRITEENABLE`) (`ROADMAP.md:1821-1834`).

### M10 — Project2DFX (`ROADMAP.md:1891-2027`)

- `SALodLights.dat` compilada dentro (no overlay VFS); lámparas de `CFileLoader::LoadObjectInstance` registradas en `CMovingThings::Update`, dibujadas antes de `Render` como `RwIm2DRenderPrimitive` por lotes, handover por `CEntity::ProcessLightsForEntity` (tráfico 550 m, lámparas 300 m) (`ROADMAP.md:1930-1945`).
- Pools en la capa D3D9 (`Renderer::draw_light_pools`): termina el encoder Metal, dibuja rects aditivos leyendo el depth, el siguiente draw reabre con depth; solo con backbuffer+auto-depth; `main_scene_transforms` da view/proj; vecinos horizontales a 2 px (a 1 px eran ruido de columnas) (`ROADMAP.md:1946-1967`).
- Distancias: `push 40.0`×`shadow_distance` (def. 4, clamp 1–8) en 8 sitios; intensidad estática `fmul`→`2/256`; view/draw/detail capadas 500/1,5/1,5 sin limit adjuster; tráfico `vehicles/lights/off` (def. `vehicles`, compilado `-O2`) (`ROADMAP.md:1961-2016`).
- Sin limit adjuster se dropearon la extensión IPL (overflow del pool `CBuilding`→crash) y el escalado procedural (`ROADMAP.md:1980-1986`); pools subidos por `pool-limits` (`manifest/native.yaml:79-119`: dummy 2500→8000, double-link 3200→12800, building 13000→20000, single-link 70k→140k) y streaming 50→512 MB (`manifest/native.yaml:121-126`), o Wasted parpadea a LODs (`ROADMAP.md:2122-2148`).

### Diseño que el port debe conservar (`ROADMAP.md:214-356`, `README.md:76-102`)

- D3D9-primero sobre Metal y luego overrides RW nativos solo por perfilado (`ROADMAP.md:25`, `ROADMAP.md:216-244`); traductor bytecode→MSL cacheado por hash de estado (`ROADMAP.md:229-235`); device-lost/reset triviales (`ROADMAP.md:239`); VFS case-insensitive + overlay user→mods→juego + I/O solapado real + `CreateFileMapping` en la región invitada (`ROADMAP.md:271-278`); determinismo por replay virtualizado de QPC/`timeGetTime`/`GetTickCount` + saves fijos + cámaras (`ROADMAP.md:2271-2285`).

---

## 2. Hallazgos NUEVOS (ordenados por confianza; ninguno es H-A/H-B/H-C ni D-01–D-23)

### I-01 (alta) — Android arranca en "clásico vainilla" pero la verdad-macOS se validó con mods ON

- **Original (macOS):** todos los routes M4/M5/M7/M8/M9/M10 pasan con los mods puestos y sus defaults de `mods/settings.yaml`: `widescreen.aspect_fov=true` (`mods/settings.yaml:93-98`), `widescreen.hud=true` (`mods/settings.yaml:125-130`), `widescreen.fullscreen_map=true` (`mods/settings.yaml:148-153`), `project2dfx.distant_lights=true` (`mods/settings.yaml:205-209`), `distant_light_shadows=true` (`mods/settings.yaml:222-227`), `searchlights=true` (`mods/settings.yaml:229-234`), `shadow_distance=4.0` (`mods/settings.yaml:236-244`), `view_distance=500` / `draw_distance=1.5` / `detail_distance=1.5` (`mods/settings.yaml:246-274`), `distant_traffic=vehicles` (`mods/settings.yaml:276-282`), `silentpatch.frame_limit=30` (`mods/settings.yaml:85-91`), `script_fixes=true` / `rotor_fix=true` / `sun_size_hack=true` (`mods/settings.yaml:22-42`). Las cifras de aceptación dependen de ello: Hor+ 0,39–0,42% (`ROADMAP.md:1487-1488`), HUD 68/127 px a todo ratio (`ROADMAP.md:1493-1496`), 4.323 coronas a las 23:00 y pools +2,68% brillo (`ROADMAP.md:1942-1966`), pacing 33,33/16,67 ms (`ROADMAP.md:1856-1858`).
- **Android hoy:** `GameActivity.java:55-86` (`CLASSIC_DEFAULTS`) apaga casi todo: `silentpatch.script_fixes=false`, `rotor_fix=false`, `sun_size_hack=false`, `directional_from_sun=false`, `true_invincibility=false`, `minimal_hud=false`, sliding off, `frame_limit=30`, `widescreen.aspect_fov=false`, `cutscene_borders=off`, `hud=false`, `fullscreen_map=false`, `project2dfx.distant_lights=false`, `distant_light_shadows=false`, `searchlights=false`, `shadow_distance=1`, `view_distance=0`, `draw_distance=1`, `detail_distance=1`, `distant_traffic=off`, `trainer.enabled=false`. `PROGRESS.md:84-86` aclara que los `call_redirect`/`mid_hook` siguen horneados en `libgta_sa_native.so` (quitar manifests revienta en `0x01561793` `sp_coldata_malloc_init`); solo los *efectos* con `setting:` se apagan. Es decir: se compara un vainilla-estirado contra una referencia Hor+.
- **Síntoma esperado:** "formas incorrectas" globales aunque el depth/stencil esté perfecto: con `aspect_fov=false` el mismo M8 mide 44–61% de diferencia contra Hor+ (`ROADMAP.md:1489-1490`); HUD que crece con la ventana (86/104/115/151 px y 160/192/213/279 px en vez de 68/127 fijos, `ROADMAP.md:1493-1495`); sin `hud` el canvas de menú, `StretchX` sin shortcut-640, offsets 2D y barras de splash/loading no se aplican (pilar 160 px a 16:9, barras 0/96/160/360 px, `ROADMAP.md:1496-1523`); a `shadow_distance=1` el rango vuelve a 40 m pero los quads lejanos usan la intensidad vainilla en vez de `2/256`; sin `script_fixes` vuelven zonas bloqueadas (`0xba37ed`), INITIAL sin parche de baloncesto y `vehicles.ide` con basura de pila (`ROADMAP.md:1860-1865`); sin `rotor_fix` los rotores no hacen blur; con `view_distance=0`/`draw/detail=1` el far clip vuelve a 800 y el LOD a 1,2 (`ROADMAP.md:1988-1990`). Todo estable (no parpadeo), así que no explica el flicker por sí solo, pero contamina cualquier comparación "Android vs macOS".
- **Falsificador barato (sin adb/rebuild):** leer el log existente y contar `[MANIFEST] ... [off]` (72 entradas tras D-18, `PROGRESS.md:109`) + las líneas `[D3D9] swap chain WxH` y `[SP] frame limiter` (`host/src/native/silentpatch.cpp:1145-1152`); y re-habilitar por `--es args` (hook ya previsto en `GameActivity.java:208-215`) solo `widescreen.aspect_fov=true` + `widescreen.hud=true` en una escena fijada con `--pin-camera` (`README.md:227`): si las "formas incorrectas" colapsan hacia la referencia macOS sin tocar stencil, es I-01.
- **Diff mínimo (propuesto, NO aplicado):**
  - Archivo: `android/app/src/main/java/org/macandreas/android/GameActivity.java` (solo-Android; macOS intacto por construcción).
  - Función: bloque `CLASSIC_DEFAULTS` (`GameActivity.java:60-86`) + `startGame()` (`GameActivity.java:177-231`).
  - Antes: `aspect_fov=false`, `hud=false`, `shadow_distance=1`, `view_distance=0`, `draw/detail=1`, `distant_*=off`.
  - Después (diagnóstico, 2 flags): quitar de `CLASSIC_DEFAULTS` las líneas `widescreen.aspect_fov=false` y `widescreen.hud=false` (vuelven a sus defaults `true`), manteniendo el resto off para aislar geometría de sombras/pools.
  - Riesgo macOS: 0 (el archivo no se compila en macOS; `renderer_metal.mm`, `d3d9.cpp`, `ff.*` intactos).

### I-02 (alta) — La lista de modos nace del display de MaximumWindowMetrics pero el swapchain nace del SurfaceHolder: retrato vs apaisado

- **Original:** la ventana nace del tamaño en píxeles pedido (`--resolution WxH`, defecto 1280×720, `README.md:164-166`); el adaptador lista ese modo primero + los estándar que caben en el display (`ROADMAP.md:697-703`); `GetVideoModeList` nativa etiqueta cada modo exclusivo ≥640×480 (`manifest/native.yaml:22-27`); `RsGlobal.width/height` (`0xc17044/0xc17048`, usados en `host/src/native/widescreen_hud.cpp:23-24,103-109`) gobiernan aspect/FOV/HUD/canvas; el present hace letterbox conservando aspect (`docs/gles-vs-metal.md §D-20`, `renderer_gles.cpp:1509-1524`).
- **Android:** `nativeSetDisplay` recibe `getMaximumWindowMetrics().getBounds()` (`GameActivity.java:121-123` → `android_jni.cpp:15-17` → `window_android.cpp:157-163`); `screen_size()`/`display_pixels()` leen ese display (`host/src/win32/user32.cpp:659-674`, `window_android.cpp:241-256`, fallback `{1920,1080}` si 0). Pero el EGL window surface nace de `surfaceChanged(w,h)` del `SurfaceView` (`GameActivity.java:243-247` → `window_android.cpp:165-193`), y `show()` hace letterbox contra `eglQuerySurface(EGL_WIDTH/HEIGHT)` (`renderer_gles.cpp:1509-1524`). `docs/android.md:178-185` ya vio el caso: superficie adjuntada a 1080×2312 vertical y soltada al forzar apaisado; el renderer debe gestionar re-attach y resize. Si `display` dice una cosa (p. ej. máximo retrato) y la superficie otra (apaisado real tras rotar), la mode-list nativa, `RsGlobal`, el canvas de menú (`widescreen_hud.cpp:467-475,494-505`), el scan de agua y el mapeo de puntero (`window.mm` vs `window_android.cpp:312-319`) divergen: la imagen se estira o se descentra y el ratón cae fuera de los botones.
- **Síntoma esperado:** geometría estable pero "incorrecta" (stretch vertical/horizontal, barras donde no tocan, HUD desplazado, clicks que no aciertan), más visible en menú/canvas/mapa que en sombras. No parpadea por sí solo; parpadea si la superficie cambia de tamaño (fold/rotación/gestos) y el viewport/scissor cacheados (`gles` D-20/D-23) tardan un frame en reemitirse.
- **Falsificador barato:** en el mismo log, alinear `[WINDOW] surface attached WxH` (`window_android.cpp:192`), `[D3D9] swap chain WxH` (`host/src/gfx/d3d9.cpp:1616`) y `[GLES] presenting to WxH window (generation N)` (`renderer_gles.cpp:1476-1478`): si el modo pedido, el display y la superficie no coinciden en orientación/aspect, es I-02. No requiere hardware nuevo.
- **Diff mínimo (propuesto, NO aplicado):**
  - Archivo: `host/src/platform/window_android.cpp` (solo-Android; macOS usa `window.mm`).
  - Función: `displays()`/`display_pixels()` (`window_android.cpp:241-256`).
  - Antes: devuelve siempre `{display_width, display_height}` de `nativeSetDisplay` aunque la superficie viva sea otra.
  - Después: si `surface_width/surface_height != 0`, devolver la superficie viva (orientación real) como display primario, manteniendo `display_width/height` como fallback pre-superficie:
  ```cpp
  // Antes (window_android.cpp:250-256):
  auto mode = DisplayMode{list.front().width, list.front().height};
  // Después:
  // Si hay superficie viva, el modo es su tamaño (apaisado real); si no, el display máximo.
  ```
  (detalle de edición lo cierra el coordinador; alternativa sin código: forzar apaisado + `--resolution` igual a la superficie en `GameActivity.startGame`).
  - Riesgo macOS: 0 (`window.mm` intacto).

### I-03 (media-alta) — Sin captura de ratón ni warp: el look se atasca en los bordes; sin táctil no hay entrada en el teléfono

- **Original:** `ClipCursor(NULL)` → captura: puntero congelado/oculto, look con raw motion, puntero virtual confinado al picture; Command lo libera (`ROADMAP.md:966-973`); el look lee deltas raw `GCMouse` Y-negados como counts DInput, con fallback AppKit a 0,25 s y carry fraccional (`ROADMAP.md:974-977`); la rueda son 120-notches con coalescing (`ROADMAP.md:690-696`).
- **Android:** `mouse_captured()` devuelve siempre `false` y `warp_cursor()` es no-op (`window_android.cpp:270-272`, comentario "not wired yet"); el ratón entra como píxeles absolutos de superficie (`ma_host_android_mouse_move`, `window_android.cpp:231`, `GameActivity.java:357-377`) y `mouse_move` postea `WM_MOUSEMOVE` + `set_cursor` (`user32.cpp:747-753`). Sin warp el cursor físico/móvil llega al borde y los deltas se saturan: el giro de cámara se detiene aunque el usuario siga arrastrando. Además no hay camino táctil: `dispatchKeyEvent`/`dispatchGenericMotionEvent` solo atienden teclado/ratón/pad (`GameActivity.java:304-378`); un drag con el dedo no genera `MoveEvent`/`ButtonEvent`. En un vivo sin periféricos el juego es incontrolable aunque renderice bien.
- **Síntoma esperado:** cámara que se queda clavada mirando a una pared tras girar ~180°, menús que no se alcanzan en los bordes, "cosas sueltas" al conducir/volar (la ruta M4 exige `look@DX:DY`, `ROADMAP.md:829`). Estable, no flicker.
- **Falsificador barato:** `--keys` con `look@DX:DY` repetido (mismo que usa `m4_route.py`) vs arrastre manual hasta el borde en la misma vista pineada (`--pin-camera`, `README.md:227`): si el script gira y el borde no, es I-03.
- **Diff mínimo (propuesto, NO aplicado):**
  - Archivo: `host/src/platform/window_android.cpp` + `GameActivity.java` (ambos solo-Android).
  - Función: `mouse_captured`/`warp_cursor` (`window_android.cpp:270-272`) y `dispatchGenericMotionEvent` (`GameActivity.java:332-378`).
  - Antes: `bool mouse_captured() { return false; } void warp_cursor(...) {}`.
  - Después: implementar `requestPointerCapture` en el `SurfaceView` y re-centrar tras cada `WM_MOUSEMOVE` del juego (mismo contrato que `window.mm:566-577`), o como mínimo mapear drag táctil a `nativeMouseMove`+`nativeMouseButton`.
  - Riesgo macOS: 0.

### I-04 (media-alta) — Teclas críticas se dropean en silencio: BACK→Escape y F5 del trainer no existen sin teclado físico

- **Original:** el teclado llega por `WM_KEY*` + `GetKeyState` (incl. L/R shift) y estado DInput (`ROADMAP.md:561-565`); el pad genérico es PS2-order, Start no se mapea y el botón Menu/Options manda Escape para abrir pausa (`ROADMAP.md:2041-2061`); el trainer va en F5 y pausa por `CTimer::m_UserPause` (`0xb7cb49`, `ROADMAP.md:2149-2167`, default `trainer.enabled=true`, `mods/settings.yaml:284-287`).
- **Android:** `ma_host_android_key` descarta sin log lo que `key_name()` no reconoce (`window_android.cpp:90-151,222-229` → `nullptr` → `return`). `key_name` cubre letras/dígitos/numpad/F1–F12/espacio/return/tab/escape/puntuación/flechas/shift/ctrl/alt/caps (`window_android.cpp:90-151`) pero NO `AKEYCODE_BACK`, `AKEYCODE_MENU`, `AKEYCODE_DPAD_CENTER`, ni `AKEYCODE_BUTTON_*` cuando el device no es pad. `GameActivity.java:321-324` deja pasar volumen al sistema. Resultado: el botón atrás del teléfono (que debería ser Escape→pausa) nunca llega a `key_event` (`user32.cpp:701-724`) ni a `focus_event` (`user32.cpp:786-804`); sin teclado físico tampoco hay F5 (`keys.cpp:92` define `f5`, pero `key_name` solo lo alimenta si el evento trae `AKEYCODE_F5`). Con `trainer.enabled=false` (`GameActivity.java:85`) el panel ni siquiera se registra (`manifest/native.yaml:135-147` `tr_process`/`tr_draw`).
- **Síntoma esperado:** sin pausa/menú/save por botón atrás, sin trainer, cheats por código a ciegas; el usuario lo describe como "cosas sueltas" (no puede guardar/salir, el juego sigue corriendo detrás del launcher).
- **Falsificador barato:** pulsar atrás/menú con `--keys`-trace o log de `pump_events` (`window_android.cpp:333-377`): si no aparece `WM_KEYDOWN escape`/`WM_ACTIVATEAPP` y en macOS sí, es I-04. Alternativa inmediata sin código: mandar `escape` por `--es args "--keys …:escape"` (hook `GameActivity.java:208-215`).
- **Diff mínimo (propuesto, NO aplicado):**
  - Archivo: `host/src/platform/window_android.cpp` (solo-Android).
  - Función: `key_name()` (`window_android.cpp:90-151`).
  - Antes: `default: return {};` (BACK/MENU/CENTER caen aquí).
  - Después: añadir `case AKEYCODE_BACK: return "escape"; case AKEYCODE_MENU: return "escape"; case AKEYCODE_DPAD_CENTER: return "return";` (el detalle exacto lo fija el coordinador con la tabla `keys.cpp:17-116`).
  - Riesgo macOS: 0.

### I-05 (media) — Foco como estado + superficie EGL con generación: frames ocultos y re-attach con FBO/texturas viejas

- **Original:** el foco son mensajes (`WM_ACTIVATEAPP/WM_ACTIVATE/WM_SETFOCUS/WM_KILLFOCUS`) posteados al cambiar la key-window; el botón cierra con `WM_CLOSE` (`window.mm:432-439`); pausa verificada (`ROADMAP.md:710-712`); `dev_present` presenta backbuffer, anota frame, `pump_events`, pacing (`docs/android-renderer.md:23-27`).
- **Android:** el foco es estado (`focused`, `focus_delivered`, `window_android.cpp:67-72,216-220`) entregado en `pump_events` (`window_android.cpp:333-356`) a `focus_event` (`user32.cpp:786-804`, respeta `settings().ignore_focus_loss=false`, `host/src/settings.hpp:24`, `process.cpp:152-156`). La superficie es generacional: `ma_host_android_acquire_surface`/`surface_in_use` (`android_bridge.h:41-49`), `ma_host_android_set_surface` espera como máximo 2 s al renderer para no hacer ANR (`window_android.cpp:173-181`), `release_window_surface` vuelve al pbuffer (`renderer_gles.cpp:1488-1499`) y `show()` sin superficie cuenta `hidden_frames_` y no hace swap (`renderer_gles.cpp:1505-1507`). El contexto EGL sobrevive (mismo `context_`), así que texturas/FBOs/programas no se pierden, pero el primer `eglCreateWindowSurface` + `eglMakeCurrent` + `eglSwapInterval(1)` (`renderer_gles.cpp:1466-1475`) corre en el hilo del juego mientras la UI ya cambió de generación: un `Present` en la ventana vieja se descarta y el siguiente reabre depth. Si el juego siguió emitiendo clears/draws a la superficie vieja durante el hueco, el stencil/depth de esos frames nace del pbuffer (1×1) y no del backbuffer real.
- **Síntoma esperado:** tras rotar/plegar/home→volver, 1–N frames con flicker de sombras/pools o negros hasta que `bind_targets` re-fije depth+color; `eglSwapBuffers failed` (`renderer_gles.cpp:1541-1544`) + `surface_generation_ = ~0ull` fuerza re-attach. No es el flicker continuo, pero contamina A/B si se toca el teléfono mid-test.
- **Falsificador barato:** alinear `[WINDOW] surface detached/attached WxH` + `[GLES] presenting to WxH window (generation N)` + `eglSwapBuffers failed` con los frames del glitch en la traza `MA_TRACE_TRIGGER` (`renderer_gles.cpp:878-884,1566-1584`); si el parpadeo solo aparece en ±2 frames del cambio de generación, es I-05.
- **Diff mínimo (propuesto, NO aplicado):**
  - Archivo: `host/src/gfx/renderer_gles.cpp` (solo-Android; el preferido por el encargo).
  - Función: `GlesRenderer::window_surface()` / `show()` (`renderer_gles.cpp:1459-1550`).
  - Antes: tras `release_window_surface()` el siguiente `bind_targets` reutiliza `state_` cacheado (viewport/scissor/programa/VAO) sin invalidar depth/stencil.
  - Después: al cambiar `surface_generation_`, resetear la caché como ya hace `show()` (`renderer_gles.cpp:1532`: `state_ = State{.program=quad_program_, .vao=empty_vao_}`) y forzar `depth_valid=false`/`stencil_ref=~0u` antes del primer draw en la superficie nueva (una línea, mismo patrón que D-18).
  - Riesgo macOS: 0 por construcción.

### I-06 (media) — `gta_sa.set`, user-dir y `mod-settings.yaml`: cada arranque parece el primero

- **Original:** user files en `~/Library/.../Documents/GTA San Andreas User Files` (`ROADMAP.md:704-706`); el registro mapea `Personal` allí (`ROADMAP.md:480`); `LoadSettings` lee `m_nDisplayVideoMode (+0xd8)` y `SaveSettings` escribe `m_nPrefsVideoMode (+0xd4)` en el byte 2870 tras el bloque de controles (`ROADMAP.md:729-730`); la radio NO se lee del set (`ROADMAP.md:730`); sin `joypad defaults` (`manifest/native.yaml:128-133`) un set viejo deja la botonera vacía (`ROADMAP.md:2055-2061`).
- **Android:** `user_dir = game_dir.parent_path()/"user"` (`host/src/win32/process.cpp:120-127`); el VFS resuelve `C:\Users\Player\Documents\...` a `user_dir/"Documents"` (`host/src/win32/paths.cpp:156-159` vía `resolve_case`, `paths.cpp:108`). `docs/android.md:178-179` documentó el fallo previo (`CreateFile … failed: 3, outside the mapped roots`) antes de ese mapeo. `GameActivity.java:196-207` pasa `--settings-schema` + `--settings files/mod-settings.yaml`, pero `preflight()` (`GameActivity.java:138-151`) solo extrae `macandreas/` y nunca crea `mod-settings.yaml`: si el host exige el archivo, la primera arrancada va con defaults (mods ON) y luego `CLASSIC_DEFAULTS` los apaga por `--set` — orden y precedencia dependen del parser (`main.cpp:220-242`), no del launcher. Sin `gta_sa.set` persistente, cada arranque repite los pokes de primer arranque (`defaultFullscreenRes`, `GcurSelVM=1`, `m_nPrefsVideoMode/DisplayVideoMode=1`, `manifest/native.yaml:8-34`) y la workstation nunca conserva resolución/mandos.
- **Síntoma esperado:** resolución que vuelve a 1280×720 o a modo 0 ventana tras cada reinicio (el bug M3 de modo 0, `ROADMAP.md:722-728`), `gta_sa.set` de 0 bytes o ausente, y settings que parecen no pegarse ("pongo X y sigue igual"). Indirecto sobre sombras: a distinta resolución cambian LOD/distancias y el conteo de volúmenes por frame.
- **Falsificador barato:** buscar en log `[FILE] CreateFile("...gta_sa.set")`, `[INPUT] gta_sa.set has no joypad bindings` (`host/src/native/natives.cpp:91`) y el tamaño/fecha de `files/user/Documents/...` (sin adb: pedir al dueño `ls -l`; sin hardware: inspección de `paths.cpp` + `process.cpp` ya hecha).
- **Diff mínimo (propuesto, NO aplicado):**
  - Archivo: `android/.../GameActivity.java` (solo-Android).
  - Función: `preflight()`/`startGame()` (`GameActivity.java:138-151,177-231`).
  - Antes: no se crea `files/mod-settings.yaml` vacío si falta.
  - Después: si no existe, crearlo vacío antes de pasarlo con `--settings` (2 líneas), para que la precedencia sea siempre `schema defaults < file < CLASSIC_DEFAULTS < --es args`.
  - Riesgo macOS: 0.

---

## 3. Las 3 causas más probables NO cubiertas por los documentos previos

1. **Comparar vainilla-estirado contra referencia Hor+ (I-01).** Es la única que explica "formas incorrectas" estables en toda la imagen con depth/stencil perfectos y 0 `shader failed`/`framebuffer incomplete`. El M8 ya midió el tamaño del efecto (44–61% con `aspect_fov=false`). Falsificador inmediato sin rebuild: re-encender `widescreen.aspect_fov=true` + `widescreen.hud=true` vía `--es args` en una vista pineada y ver si la geometría colapsa hacia macOS.
2. **Modo/display retrato vs superficie apaisada (I-02).** Explica HUD/menú/mapa desplazados y clicks fallidos aunque las sombras estén bien, y el resize/fold como fuente de parpadeo de 1–2 frames. Falsificador con logs ya existentes (`surface attached` vs `swap chain` vs `presenting to`).
3. **Entrada sin captura/warp + BACK dropeado (I-03 + I-04).** Explica cámara clavada en bordes y pausa/trainer inalcanzables en el teléfono, que el usuario agrupa como "cosas sueltas". Ambos se confirman con `--keys look@…` vs borde físico y con pulsar atrás buscando `WM_KEYDOWN escape`, sin tocar hardware ni rebuild.

## 4. Qué se verificó equivalente (para no reabrirlo)

- Mapeos `compare`/`stencil_op`, doble cara, máscaras, depth-off, `stencilref & 0xff`, cull/winding con espejo-Y, bias, `write_mask`, fan, attrs, viewport/scissor Y/Z, swizzle BGRA, `upload`/`generate_mipmaps`/`read_back`/`stretch`, gating de `clear`, FBO solo-depth y rebind tras `show`/`stretch` (`docs/gles-vs-metal.md §9`; `docs/d3d9-shared-audit.md §1,§3,§4,§6`).
- D-18/D-21/D-22/D-02 ya integrados (`PROGRESS.md:108-109`).
- Audio/reloj/suspensión y cobertura/tests pertenecen a `docs/audit/07-audio.md` y `docs/audit/12-tests-perf.md`; aquí no se duplican.
- `prepare_draw` (`host/src/gfx/d3d9.cpp:1126-1148`), `dev_set_render_state` (`d3d9.cpp:2180-2192`), `dev_clear` (`d3d9.cpp:2012-2029`), `dev_present` (`d3d9.cpp:1631-1669`), `reset_state` (`host/src/gfx/ff.cpp:184-247`) y `build_pipeline_key`/`build_uniforms` (`ff.cpp:361-363,406-430,523-531,599-635,664-666,744-751,1117-1118`) se auditaron sin divergencia GLES/Metal salvo D-18 (ya fixeado).
