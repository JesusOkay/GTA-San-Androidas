# Port Android ARM64: estado verificable

> **Versión del juego: la original de 2004 (PC 1.0 US).** GTA San Androidas
> (`com.sanandroidas.game`) recompila estáticamente el `gta_sa.exe` 1.0 US de PC
> (la versión de PC de 2005 del juego original de PS2 de 2004) a ARM64 y lo
> ejecuta con los archivos de PC del propio usuario. **No** es el remaster de
> móvil de 2013 (port de War Drum Studios, `libGTASA.so` v2.10) ni usa nada de
> él: contenido, menús y mods (SilentPatch, Widescreen Fix, Project2DFX) son los
> de PC.

Base: `1483582ec6a9e9d8e507bcc2462683175fb048fe`. Todo el trabajo actual
está **SIN COMMIT**. Hecho en Linux x86_64 (Clang/LLVM 23.1.5, CMake 4.5.1,
Remill `66c488c`, qemu 11.1.3) con NDK **29.0.14206865** (Clang 21),
`arm64-v8a`. Niveles de API: bitcode del fixture **21** (primer AArch64),
host y app **30** (`AImageDecoder`), target/compile **34**. Dispositivo
verificado por `adb`: vivo V2244 con Android 15 (API 35, arm64-v8a,
`PAGE_SIZE` 4096, Adreno 619, GLES 3.2), usado para las filas marcadas.
Backend GLES por defecto: **ANGLE 2.1.0 (GLES sobre Vulkan)** empaquetado
en el APK. No hay Galaxy Z Fold5; no extrapolar resoluciones ni frame times.

Para las pruebas sin dispositivo se usa el **enlazador real de Android**:
`linker64`, bionic y `/system/lib64` extraídos de la imagen oficial del SDK
`system-images;android-34;default;arm64-v8a`
(`Android/sdk_phone64_arm64/emu64a:14/UE1A.230829.036.A1/11228894`), ejecutados
con `qemu-aarch64` en modo usuario. Esto demuestra la ABI de carga (relocations,
`DT_NEEDED`, símbolos) y la ejecución del código recompilado tras un `dlopen`
real de bionic. **No** equivale a un proceso de app en hardware: no hay ART,
SELinux, namespaces del linker, SurfaceFlinger, servidor de AAudio ni logcat.

## Estado por hito

| Hito | Estado | Evidencia |
|---|---|---|
| 1a. ELF generado | **Hecho** | PE32 propio (1536 B) → `sa-recomp build/lift/compile/link` → `ELF64 DYN AArch64`, SONAME, sin símbolos sin proveedor (comprobado en el script). |
| 1b. Biblioteca cargada por bionic | **Hecho en bionic Android 14 bajo qemu** | `STATE2_LOADED status=OK` con `linker64` real (`run_android_bionic_qemu.sh`). |
| 1c. Función recompilada ejecutada tras `dlopen` | **Hecho en bionic bajo qemu** | `ma_android_fixture_check: ok (result=42, import x1 arg=7)` y `STATE3_EXECUTED status=OK rc=0`. |
| 1d. Lo mismo dentro de la app en un teléfono | **Hecho en vivo V2244 (Android 15, API 35, arm64-v8a, páginas 4 KiB)** | logcat: `MA_ANDROID_GUESTMEM status=OK base=0x6c00000000 page=4096`, `STATE1_ELF`, `STATE2_LOADED dlopen=ok` y `STATE3_EXECUTED status=OK rc=0`. |
| 2a'. Host cargado en un proceso de app real | **Hecho en vivo V2244** | `GameActivity`: `MA_GAME status=HOST_LOADED` y después `GAME_LIB_MISSING` (no hay biblioteca del juego). |
| 2a. Host del juego compilado para Android | **Hecho** | `libma_host.so` (todo `sa-host-core` + capas Android) enlaza con `--no-undefined`; ELF AArch64 con LOAD de 16 KiB. |
| 2b. Host cargado y `main` ejecutado en bionic | **Hecho bajo qemu** | Carga con todo su grafo `DT_NEEDED` (libandroid, libaaudio, ICU…) y se detiene en `sa-host: …/gta_sa.exe does not exist`, el punto exacto donde hace falta tu copia. |
| 2c. Juego recompilado enlazado contra el host | **Hecho con forma de juego** | Los shards del fixture enlazados con `--host-lib` cargan tras el host con `RTLD_LOCAL` y comparten `ma_guest_base`; el control negativo falla con `cannot locate symbol "ma_guest_base"`. |
| 2d. Flujo verificar → convertir → empaquetar → importar | **Implementado, no ejecutado con el juego** | `tools/android/build-game-apk.sh` y `import-game.sh`. Sin tu EXE no hay biblioteca real del juego ni arranque. |
| 2e. Arranque de tu copia | **Hecho en vivo V2244: host + guest + ANGLE hasta partida** | Guest correcto `out/android-game-w2/libgta_sa_native.so` (106574128 B; el viejo `out/android-game/libgta_sa_native.so` de 123267424 B rompe el menú MODERN). Manifest aplicado, `guest base 0x6c00000000`, AAudio 48 kHz, `Direct3DCreate9` → backend GLES/ANGLE, `[GLES] ANGLE (Qualcomm, Vulkan 1.1.128 …, OpenGL ES 3.2.0 (ANGLE 2.1.0)` en logcat. |
| 3a. Primer frame real | **Hecho en vivo V2244** | Backend OpenGL ES 3.2 sobre ANGLE (`host/src/gfx/renderer_gles.cpp`): `dev_present` con draws reales, `frame 1` y sucesivos. |
| 3b. Menú navegable | **Hecho en vivo V2244 (hub MODERN con el guest w2)** | Menú renderizado; se entra en partida con `--keys 600:return,900:return,1200:return --ignore-focus-loss` (las 90/180/270 caen durante la carga con el menú a 60 fps). Con el guest viejo el menú sale vacío. Verificación del menú tras la última reconstrucción: **PENDIENTE DE VERIFICACIÓN** (requiere 1 captura en hardware). |
| 3c. Partida nueva | **Hecho** | Nueva partida con CJ en bici, misión "Follow the 'CJ' icon", tráfico, peatones y HUD (reloj 07:54→08:52 en la bisección; `bias` alterno ±20-25 = distinta iluminación, no inversión de canal). |
| 3d. Escena controlable | **Parcial** | Se conduce con mando/teclado; conducción, cámara y temporizadores no se han validado en sesión larga. |
| 3e. Glitches gráficos | **Resuelto por driver (ANGLE por defecto); verificación final del usuario pendiente** | El driver GLES nativo de Adreno corrompía frames; con ANGLE el usuario confirma **"NO HAY NINGUN GLITCH"** (grabación 30 s, 12/12 limpios, `PROGRESS.md` 22:50). Bisección válida 6 fases (skip_mask 0/16/4/1/64/0, 4104 frames, ~4 min, sonda cada frame): **0 `[GLITCH]` confirmados, 0 `[CRASH]`**, 0 errores GL, 0 `fence_waits`, 14–20 fps. Fix del doble `ANativeWindow_release` (`renderer_gles.cpp:2291`) convierte el crash de superficie en detach/reattach recuperable. Abierto: triángulo azul/violeta del cielo; `docs/audit3/20-fsr-menu-scaling.md` es OTRO tema (menú ampliado por FSR, diagnosticado, fix no aplicado); FSR en partida no confirmado; ~30 fps sin explicación cerrada. |

## Fallos reales que encontró el enlazador de Android

1. **Runtime de C++ sin proveedor.** `sa-recomp link` para Android enlazaba con
   el driver `clang` de C. Los objetos C++ de `--extra-obj` dejaban
   `__cxa_guard_acquire` sin definir y sin `DT_NEEDED` que lo aportara. El
   runner estático de qemu lo ocultaba, pero bionic rechazaba el `dlopen`. Ahora
   se usa `clang++ -static-libstdc++` (`tools/recomp/sa-recomp/main.cpp`,
   `link_android`) y el script del fixture falla si queda algún símbolo
   indefinido sin versión.
2. **El juego no ve los símbolos del host.** Bionic resuelve una biblioteca
   abierta con `dlopen` contra el grupo global y su propio `DT_NEEDED`, nunca
   contra quien la abrió. En macOS `sa-host` exporta `ma_guest_base` y
   `__remill_*` desde el ejecutable (`host/CMakeLists.txt`, `ENABLE_EXPORTS`).
   En Android el host es `libma_host.so`, y `main.cpp:327` usa `RTLD_LOCAL`.
   Por eso se añadió `sa-recomp link/build --host-lib libma_host.so`, que
   registra `DT_NEEDED` y además activa `--no-undefined`: si el host no exporta
   un import del juego, falla el enlace en el ordenador, no el `dlopen` en el
   teléfono. `build-apk.sh` rechaza una biblioteca del juego sin ese
   `DT_NEEDED`.

## Qué cambió en el código

- **Herramientas (desktop):** `sa-recomp` tiene el destino `android-aarch64`,
  `-static-libstdc++` y `--host-lib`. El loader calcula SHA-256 con una
  implementación portable FIPS 180-4 fuera de Apple, porque el NDK no incluye
  libcrypto. Se eliminó la dependencia de OpenSSL y la prueba usa vectores
  FIPS de varios bloques, incluido 1 M × `a`.
- **Host común, sin cambios de comportamiento en macOS:**
  - `mach_absolute_time` se movió a `platform/clock.hpp` (sigue en macOS;
    `CLOCK_MONOTONIC` en Android).
  - Para el idioma y el PNG de la luna en `silentpatch.cpp`, Android usa
    `persist.sys.locale` y `AImageDecoder`.
  - Fechas de archivo con `statx` (`files.cpp`).
  - `screen_size` usa la pantalla informada por la app (`user32.cpp`).
  - Backtrace con `_Unwind_Backtrace` por debajo de API 33 (`crash.cpp`).
  - `Renderer::create_platform`.
- **Capas Android de `sa-host`:**
  - Ventana: `window_android.cpp`, sobre la superficie de un `SurfaceView` y
    con eventos en cola que se entregan en `pump_events`, igual que AppKit.
  - Audio: `output_android.cpp`, AAudio float estéreo a 48 kHz, con los mismos
    modos de captura WAV, silencio y sin reloj que macOS. Reabre el stream al
    cambiar de dispositivo.
  - Mando: `gamepad_android.cpp`, alimenta el mismo `set_device_pad`.
  - Renderer: `renderer_android.cpp` registra el bloqueo y aborta; no finge
    dibujar.
  - Entrada: `android_entry.cpp` y `android_jni.cpp` llevan stdout/stderr a
    logcat (tag `MacAndreas`, nivel error para `MA_BLOCKER`). El puente C está
    en `android_bridge.h`.
- **App:** `GameActivity` (fullscreen, landscape, sobrevive al plegado gracias
  a `configChanges`) comprueba primero el host, la biblioteca del juego y los
  datos en `files/game`. Si falta algo, lo indica en pantalla y en logcat como
  `MA_GAME status=…`; si no, arranca el hilo del juego con una pila de 64 MiB,
  como `kHostThreadStack`. Admite teclado, ratón y mando físico. Los manifests
  de MacAndreas y `mods/settings.yaml` van como assets, nunca datos del juego.
- **No cambiaron** manifests, mods, ajustes por defecto, parches gráficos o de
  jugabilidad, ritmo de simulación ni límite de FPS. Conducción, cámara y
  timers no se han validado en Android.

## Reproducción desde un checkout limpio (Linux x86_64)

Dependencias: Clang/LLVM 23, CMake ≥ 3.28, Ninja, Python 3, JDK, SDK
(platform 34, build-tools 34), NDK 29.0.14206865, `qemu-aarch64`, `sfdisk`,
`lpunpack`, `debugfs` y `7z`. La primera configuración de CMake descarga
Zydis; `build-deps.sh` descarga libogg/libvorbis comprobando su sha256.

```bash
export ANDROID_HOME="$HOME/Android/Sdk"
export ANDROID_NDK_ROOT="$ANDROID_HOME/ndk/29.0.14206865"
export ANDROID_NDK_SYSROOT="$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/sysroot"
export MACANDREAS_REMILL_PREFIX="$PWD/.cache/remill"

# Herramientas de escritorio y pruebas
LLVM_MAJOR=23 LLVM_PREFIX=/usr ./tools/recomp/setup-remill.sh
cmake --preset linux-dev -DMACANDREAS_REMILL_PREFIX="$MACANDREAS_REMILL_PREFIX"
cmake --build --preset linux-dev
ctest --preset linux-dev --timeout 180          # 44/44 (1 skip: game.lift_smoke, necesita el EXE)
```

Verificado hoy en este checkout (sin tocar el dispositivo):
`ctest --preset linux-dev --timeout 180` → **44/44, 0 fallos**
(14,23 s; `game.lift_smoke` skipped). ASan/UBSan/TSan limpios en
`render_thread` según `PROGRESS.md` 00:40/01:16; no re-ejecutados con
sanitizers en esta ronda docs-only.

# Hito 1: fixture x86 → ELF AArch64 → qemu estático → dlopen real en bionic
"$ANDROID_HOME"/cmdline-tools/latest/bin/sdkmanager 'system-images;android-34;default;arm64-v8a'
./tools/recomp/build_android_fixture.sh --work "$PWD/build/android-fixture" --jobs 8 --api 21

# Hito 2: host Android + comprobaciones en bionic
./tools/android/build-deps.sh
cmake --preset android-arm64 -DMACANDREAS_REMILL_PREFIX="$MACANDREAS_REMILL_PREFIX"
cmake --build --preset android-arm64             # build/android-arm64/host/libma_host.so
./tools/android/check-host-bionic.sh             # termina en HOST_BIONIC_OK

# Verificado hoy por llvm-readelf -d: libma_host.so tiene SONAME
# libma_host.so y NEEDED libEGL_angle.so + libGLESv2_angle.so (ANGLE).

# APK de prueba instalable (fixture + host)
MA_ANDROID_FIXTURE_LIB="$PWD/build/android-fixture/out/libgta_sa_native.so" \
MA_ANDROID_HOST_LIB="$PWD/build/android-arm64/host/libma_host.so" \
  ./android/build-apk.sh                          # android/build/MacAndreas-android.apk
```

Salidas esperadas: `build_android_fixture.sh` termina con
`STATE3_EXECUTED status=OK rc=0` y `bionic_runner exit=0`, y
`check-host-bionic.sh` con `HOST_BIONIC_OK`.

## En el vivo V2244 (verificado; no extrapolar a otros modelos)

```bash
adb install -r android/build/MacAndreas-android.apk
adb shell am start -n org.macandreas.android/.MainActivity
adb logcat -s MacAndreas:V
```

El hito 1 queda completo en el teléfono cuando aparezcan
`STATE1_ELF status=OK`, `STATE2_LOADED status=OK` y
`STATE3_EXECUTED status=OK` con `rc=0` (verificado en el V2244 según
`PROGRESS.md`: `MA_ANDROID_GUESTMEM status=OK base=0x6c00000000 page=4096`).
Modelo verificado: `vivo V2244`, Android 15 / API 35, arm64-v8a,
`PAGE_SIZE` 4096, Adreno 619. No hay Galaxy Z Fold5.

## Continuar con tu copia PC 1.0 US

El EXE, los assets y todo lo que derive de ellos (`out/`, `*.so` y el APK
personal) están ignorados por Git. No los publiques.

```bash
./tools/android/build-game-apk.sh "/ruta/a/tu/copia"        # sa-verify → host → sa-recomp --host-lib → APK
adb install -r android/build/MacAndreas-android.apk
./tools/android/import-game.sh "/ruta/a/tu/copia"           # tar por adb exec-in a files/game; verifica sha256 y nº de archivos
adb shell "am start -n org.macandreas.android/.GameActivity --es args '--keys 600:return,900:return,1200:return --ignore-focus-loss'"
adb logcat -s MacAndreas:V
```

Arranque normal SIN overrides de diagnóstico: nada de `MA_GLITCH_PROBE`,
`MA_GLITCH_EVERY=1`, `--resolution 1280x720` ni
`--set silentpatch.frame_limit=30`. `CLASSIC_DEFAULTS` se añade antes de
`--manifest` y `--es args` va al final (gana el último). Guest correcto:
`out/android-game-w2/libgta_sa_native.so` (106574128 B); el viejo
`out/android-game/libgta_sa_native.so` (123267424 B) rompe el menú MODERN.

Si aparece un bloqueo nuevo (un import sin registrar, un fallo de `mmap` o
una dirección), es el primer bloqueo real del arranque y debe registrarse
aquí. Para localizarlo, añade `--trace-imports` a `GameActivity.startGame`.

## Hallazgos del primer arranque real (vivo V2244; histórico)

- **Fallo de LLVM 23:** emitía `freeze x86_fp80` en `sub_00445f70`, y
  `lower_x86_fp80` no lo soportaba. Corregido en
  `tools/recomp/sa-recomp/ir_fixups.cpp`.
- **Traza desbocada:** `sub_012cc7d0`, de la región de protección (6,9 M
  instrucciones), pasaba más de 1 h en codegen incluso con `optnone`. Con
  `sa-recomp --interpret-over 2000000` su cuerpo llama a
  `__remill_missing_block` y la ejecuta el intérprete del host; el shard
  compila en 5 s.
- **Carpeta de usuario:** `C:\Users\Player\Documents\GTA San Andreas User
  Files` queda fuera de las raíces mapeadas en Android (`CreateFile … failed: 3`,
  `is outside the mapped roots`). En macOS se mapea a Application Support. Sin
  esto no habrá `gta_sa.set` ni partidas guardadas, así que hay que mapearla a
  `files/` de la app.
- **Superficie:** se adjunta en vertical y se suelta enseguida al forzar el
  apaisado. `window_surface()` de `renderer_gles.cpp` re-crea la superficie EGL
  por generación y gestiona ese re-adjuntado.

## Renderer GLES y glitches (diciembre 2026)

La frontera D3D9→renderer se resolvió con **OpenGL ES 3.2**, no con Vulkan:
`host/src/gfx/renderer_gles.cpp` traduce el estado inmediato de D3D9 a GL y
`ff.cpp::generate_glsl` genera los shaders en GLSL (el driver compila; Vulkan
habría exigido shaderc/SPIR-V dentro del APK). `docs/android-renderer.md`
conserva el inventario inicial con la decisión Vulkan-vs-GLES; la decisión
final y su justificación están en la cabecera de `renderer_gles.cpp`.

- **Mods desactivados por defecto.** `GameActivity.java` añade
  `CLASSIC_DEFAULTS` antes de `--manifest` (`GameActivity.java:246-293`):
  efectos de SilentPatch, Project2DFX, widescreen y trainer apagados
  (ver valores actuales en `GameActivity.java:73-101`; incluyen
  `silentpatch.frame_limit=60` y `widescreen.hud=true`). Los parches del
  manifest siguen aplicándose (están horneados en la biblioteca
  recompilada; quitarlos en tiempo de ejecución provoca
  `[CRASH] signal 11` en `0x01561793`, `sp_coldata_malloc_init`), pero sus
  efectos están apagados: en la ronda 00:16 aparecían 72
  `[MANIFEST] ... [off]` en logcat. El conteo con los defaults actuales
  (otros agentes cambiaron `frame_limit` 30→60 y el HUD) está
  **PENDIENTE DE VERIFICACIÓN** (requiere 1 arranque en hardware y contar
  `grep -c '\[MANIFEST\].*\[off\]'`). Cualquier clave se reactiva con
  `--es args "--set clave=valor"` (va al final, por eso gana).
- **Evidencia A/B del glitch cian/negro.** Con los mods activos aparecía una
  trama cian/negra sobre el fondo (`/tmp/macandreas-gfx-dec05/internal/
  trigger_003900.png` limpio vs `trigger_003901.png` con trama; también en
  `adb screencap`). Con los efectos apagados: 57+12+30+18 capturas internas
  limpias, mejor rendimiento y el usuario confirma «mucho mejor».
- **Hipótesis descartadas con datos.** El centinela magenta en partida real
  no mostró magenta (no era textura sin subir en esos frames). El informe
  `docs/d3d9-shared-audit.md` proponía que faltaba la pasada `DECR` de los
  volúmenes stencil: el log tiene 246 `INCR/cull=3` y 249 `DECR/cull=2`,
  0 `shader failed`/`framebuffer incomplete` y ningún clear de stencil con
  `depth=0`; sus H-A/H-B/H-C quedan falsificadas. `D24S8→D32FS8`
  (`docs/shadow-glitch.md`) se aplicó y se revirtió: no mejoró las sombras y
  dobla el ancho de banda de profundidad.
- **Divergencias Metal↔GLES corregidas** (solo `renderer_gles.cpp`, riesgo
  macOS ≈ 0; inventario completo en `docs/gles-vs-metal.md`):
  - D-18: `draw_light_pools` dejaba el alfa enmascarado mientras la caché
    `State{}` decía lo contrario.
  - D-21: `glDisable(GL_DITHER)` (D3D9 y Metal no hacen dithering; GLES sí
    lo habilita por defecto).
  - D-22: `MIRRORONCE` sin la extensión cae a `GL_CLAMP_TO_EDGE`, no a
    `GL_MIRRORED_REPEAT`.
  - D-02: `glTexStorage2D` deja los niveles sin definir; se inicializan a
    cero con `GL_EXT_clear_texture` (disponible en el Adreno 619), igual que
    las páginas frescas de Metal. Es el mecanismo que explica shimmer
    dependiente de cámara en quads con alpha-test (sombras estáticas).
- **Verificación en partida real (round2):** 74 programas, 264 draws con
  `st=1`, 12–25 fps, 0 errores GL, 0 `MA_BLOCKER`/`[CRASH]`; firma
  cian/negro 0,0000 % en 6 capturas y en `adb screencap`; variación temporal
  entre frames consecutivos 0,33–1,03 de media. `docs/audit2/` añade 16
  auditorías más y falsifica con datos el desbalance de stencil, la pérdida
  de superficie/contexto, el polygon-offset (`bias=0` en 6242 draws) y los
  draws omitidos.
- **Correcciones posteriores (solo-Android, con tests):** redondeo HW en
  `bc_decode.cpp`, versión de generador en la caché de programas y guarda
  `pow(0,0)`→NaN para `op::pow` programable. `ctest` **44/44**
  (1 skip: `game.lift_smoke`), ASan limpio en `render_thread`,
  APK `BUILD_OK` e instalado en el vivo V2244.
- **Autodiagnóstico en tiempo de ejecución:** el juego escribe `[GLITCH]` y un
  heartbeat `[DIAG]` cada 10 s en logcat **mientras corre**, sin fotos. Thumb
  de 64×36 (9 KB cada 6 frames) con clasificador de baseline MAD + retorno
  A‑B‑A, más contadores causales (balance stencil, clears, errores GL,
  fences, y ahora `draws`/`clears` **por frame**). Cada anomalía confirmada
  guarda **1 único PNG 64×36 del frame exacto** y añade
  `draws=N clears=M lum/black%/blue%`. Tocar `files/trace_now` activa un
  burst de 30 muestras. Ver `docs/selfdiag.md`.
- **Glitch real identificado y causa raíz = driver (ya sustituido).**
  La sonda capturó glitches de la sesión del usuario (`mean` 84–102,
  `bbox=1.00`, `ret=0.00`). Dos familias con la escena dibujada
  (`draws=593..925`): (1) **bloque negro opaco** sobre el suelo, borde
  superior recto y derecho en escalera (texels de un RT 64×64, máscara de
  sombra); (2) **flash de pantalla completa** (mundo 3D en negro con HUD
  intacto, o `lum≈120` con 20 % casi blanco). Los 3 PNG 100 % negros de
  `iofix-caps` eran pantalla de carga/fade legítimo (racha ~214 frames con
  `draws=1`), NO glitches de 1 frame. En el mismo log había 6097 aperturas
  de `AUDIO\STREAMS\CUTSCENE` a ~60/s con caída de fps 27→14: corregidas
  con caché de `resolve_case()` y log 1ª vez + cada 1000, más guarda
  solo-GLSL `isnan/isinf(o.pos)`. **Falsificado como causa única**: tras el
  fix (`iofix-verify.log`, fps 11.6→31.1) persisten 2 `FLICKER`.
  H1 (frame con 0 draws) **FALSIFICADA** por `h1-diag.log`: 0 de 2747 frames
  negros tienen 0 draws; el A/B `MA_SKIP_EMPTY_FRAME` se retiró. H2 (`w<=0`)
  NO aplicada (no clip-equivalente). macOS intacto (MSL byte-idéntico).
- **Estado de verificación (06-dic, `bisect.log`):** bisección en caliente
  válida de 6 fases con `files/skip_mask` (0/16/4/1/64/0), 4104 frames,
  ~4 min, sonda cada frame: **0 `[GLITCH]` confirmados**, **0 `[CRASH]`**,
  0 errores GL, 0 `fence_waits`, 14–20 fps. El fix del doble
  `ANativeWindow_release` (`renderer_gles.cpp:2291`) convirtió el crash por
  pérdida de superficie en un detach/reattach recuperable (404 `hidden`
  acumulados, sin SIGSEGV). Los 7 `frame-candidate` con PNG full-res son
  escenas normales (verificado con 2 imágenes y métricas), no artefactos.
- **H1 (frame vacío) FALSIFICADA** (`h1-diag.log`): 0 de 2747 frames negros
  tienen 0 draws; los glitches confirmados traen `draws=593..925`. El
  A/B `MA_SKIP_EMPTY_FRAME` se retiró. Ver `docs/selfdiag.md` y
  `docs/audit3/16..19`.
- **Causa raíz de los glitches = driver GLES nativo de Adreno 6xx, ya
  sustituido.** El APK enlaza y empaqueta **ANGLE 2.1.0 (GLES sobre
  Vulkan)** (`host/CMakeLists.txt:158-160`,
  `tools/android/build-game-apk.sh:42-58`, `android/build-apk.sh:142-147`);
  el log de arranque lo confirma: `[GLES] ANGLE (Qualcomm, Vulkan 1.1.128
  (Adreno (TM) 619 …), OpenGL ES 3.2.0 (ANGLE 2.1.0)`. La corrida con
  glitches (`r3-base.log`) tenía 0 menciones de ANGLE. El A/B de driver
  (22:50) dio el veredicto del usuario: **"NO HAY NINGUN GLITCH"**,
  grabación de 30 s con 12/12 fotogramas limpios; desde 22:55 ANGLE va
  dentro del APK sin ajuste del sistema. Es la solución por defecto.
- **Incógnita menor (abierta):** con ANGLE el hook `[SP] stencil shadows:
  three 24 KB pads` no se ejecuta y `stencil=0/0` en los `[DIAG]` (con el
  driver nativo era `25/25`): puede deberse al driver o a la
  resolución/pacing nuevos. No afecta a los glitches, pero sí al look
  clásico de las sombras. El A/B sin rebuild con `--resolution 1280x720` +
  `frame_limit=30` + widescreen off es **solo diagnóstico** y queda
  **PENDIENTE DE VERIFICACIÓN** (lo ejecuta el orquestador; no afirma nada
  sin log).
- **Evidencia de esta ronda:** 4 min con sonda cada frame, 0 `[GLITCH]`
  confirmados, 0 `[CRASH]`, 0 errores GL. La sonda solo mide cambios de
  pantalla completa y no veía las franjas/cuñas persistentes del usuario;
  0 `[GLITCH]` NO es la prueba. La confirmación válida es la observación
  del usuario con ANGLE ("NO HAY NINGUN GLITCH", 30 s, 12/12 limpios) más
  grabación. Comandos exactos en `docs/audit4/24-repro.md`.

## Riesgos y trabajo siguiente (honesto; sin promesas)

- **macOS/Metal NO verificado:** no se ha compilado localmente (no hay Mac).
  Solo se ha comprobado que `sa-recomp` genera Mach-O arm64 por defecto.
  Todos los cambios del renderer están en el archivo Android, pero falta
  compilar el preset `dev` en un Mac antes de integrar.
- **Triángulo azul/violeta del cielo: abierto.** `docs/audit3/20-fsr-menu-
  scaling.md` es **OTRO tema** (menú ampliado ~1,49× por FSR con
  `upscale.scale=0.67`, ya diagnosticado; fix propuesto para el dueño de
  `d3d9.cpp`, no aplicado): no mezclar.
- **FSR en partida no confirmado** (`upscale.mode=fsr1` en el
  `mod-settings.yaml` del usuario, no tocado): PENDIENTE DE VERIFICACIÓN
  con `[UPSCALE] world ... filter=fsr1` en logcat + 1 captura.
- **Ritmo:** ~30 fps en partida sin explicación cerrada; conducción, cámara
  y temporizadores no validados en sesión larga. No subir el límite de FPS
  sin esa comprobación.
- **Páginas de 16 KiB:** comprobadas en el ELF (alineación LOAD 0x4000), no
  en hardware: el V2244 tiene `PAGE_SIZE 4096`.
- **Dispositivo:** vivo V2244 / Android 15 / API 35 / Adreno 619. No hay
  Galaxy Z Fold5; no extrapolar resoluciones ni tiempos de frame.
- **Confirmación visual final del usuario: pendiente.** Sin ella no se
  puede afirmar que esté arreglado.

## Driver de GL ES: ANGLE empaquetado (obligatorio en Adreno)

El driver GLES nativo de Adreno 6xx (probado: Adreno 619, Android 15)
corrompe los frames de este renderer: mundo o cielo negro, franjas claras en
el suelo, bloques negros y cuñas azules. El mismo flujo de comandos sobre ANGLE
(GLES 3.2 → Vulkan) sale limpio y sin errores de validación. Por eso el host se
enlaza contra ANGLE y el APK lo lleva dentro:

```bash
mkdir -p .cache/angle-device
adb pull /system/lib64/libEGL_angle.so .cache/angle-device/
adb pull /system/lib64/libGLESv2_angle.so .cache/angle-device/
cmake --preset android-arm64 -DMA_ANDROID_ANGLE_DIR="$PWD/.cache/angle-device"
cmake --build --preset android-arm64      # NEEDED libEGL_angle.so / libGLESv2_angle.so
```

`build-apk.sh` detecta ese `NEEDED` y empaqueta las dos librerías;
`tools/android/build-game-apk.sh` hace la extracción y la configuración
automáticamente. En logcat, `[GLES] ANGLE (... Vulkan ...)` confirma el driver.
Para comparar con el nativo sin reconstruir el host basta un APK configurado con
`-DMA_ANDROID_ANGLE_DIR=` (vacío).

Herramientas de diagnóstico (APAGADAS por defecto; solo para cazar, nunca
para jugar): `--es MA_GLITCH_PROBE 1` (sonda temporal, `MA_GLITCH_EVERY=6`,
thumb 64×36) y `files/skip_mask` (bisección en caliente por clase de draw;
ver `renderer_gles.cpp`, `skip_draw`). Confirmar un glitch exige A-B-A
(ver `docs/selfdiag.md`). Nunca en arranque normal.
