# android/ — reproducible APK build + verified run

Base: `1483582ec6a9e9d8e507bcc2462683175fb048fe`. Todo el trabajo actual
está **SIN COMMIT** (ver `git status`). No hacer commit/push/PR desde esta
tarea.

Entorno verificado: Linux x86_64, NDK **29.0.14206865**, `arm64-v8a`.
Niveles de API: bitcode del fixture **21** (primer AArch64,
`tools/recomp/build_android_fixture.sh --api`, `API=21` por defecto),
host/app **30** (`AImageDecoder`, `ANDROID_PLATFORM=android-30`,
`AndroidManifest.xml minSdk 30`), target/compile **34**
(`ANDROID_COMPILE_SDK=34`, `targetSdk 34`, `platform android-34`,
build-tools 34).

Dispositivo verificado (según `PROGRESS.md`, sin re-verificar en esta ronda
docs-only, sin tocar `adb`): **vivo V2244**, Android 15 / API 35,
arm64-v8a, `PAGE_SIZE` 4096, Adreno 619, GLES 3.2. **No hay Galaxy Z Fold5**:
no extrapolar resolución, frame times ni minutos.

Backend GLES por defecto: **ANGLE 2.1.0 (GLES sobre Vulkan, Adreno 619)**,
empaquetado en el APK (`libEGL_angle.so`, `libGLESv2_angle.so` desde
`.cache/angle-device/`). Log de arranque esperado:
`[GLES] ANGLE (Qualcomm, Vulkan 1.1.128 (Adreno (TM) 619 ...), ... OpenGL ES
3.2.0 (ANGLE 2.1.0 ...)` (cita de `PROGRESS.md` 01:15 / 22:50; la
confirmación válida es la observación del usuario con ANGLE, no un conteo
de `[GLITCH]`).

## Verified build (offline, no Gradle download)

```bash
export ANDROID_HOME="$HOME/Android/Sdk"
export ANDROID_NDK_ROOT="$ANDROID_HOME/ndk/29.0.14206865"
./android/build-apk.sh
```

Usa solo SDK/NDK locales y produce `android/build/MacAndreas-android.apk`
(debug-signed con clave desechable generada en `.cache/`, persistente entre
builds para no invalidar `files/game` — ver `android/build-apk.sh`).
Sin secretos.

| Choice | Value | Justification |
|---|---|---|
| NDK | 29.0.14206865 | Pinned toolchain; override con `ANDROID_NDK_ROOT`. |
| ABI | `arm64-v8a` only | La reserva de 4 GiB del guest exige 64 bits. |
| App `minSdk` | 30 | `libma_host.so` decodifica con `AImageDecoder` (API 30). Rechazado por debajo de 30 si hay host. |
| Guest target API | 21 | Primer AArch64; override con `build_android_fixture.sh --api`. |
| `targetSdk` / compile | 34 | Plataforma instalada; override con `ANDROID_COMPILE_SDK`. |
| ELF | `-z max-page-size=16384` | Instalable en dispositivos de 16 KiB; verificado con `llvm-readelf`. |
| `extractNativeLibs` | `true` | `.so` reales bajo `nativeLibraryDir` para que ELF-parse + `dlopen` vean lo mismo. |

## APK de prueba (fixture) y APK del juego (guest real)

Fixture x86 → AArch64 (ver `tests/recomp/README-android.md`), empaquetado
bajo el nombre que espera la sonda:

```bash
export ANDROID_HOME="$HOME/Android/Sdk"
export ANDROID_NDK_ROOT="$ANDROID_HOME/ndk/29.0.14206865"
export ANDROID_NDK_SYSROOT="$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/sysroot"
export MA_ANDROID_FIXTURE_LIB="$PWD/build/android-fixture/out/libgta_sa_native.so"
./android/build-apk.sh
```

El build rechaza una biblioteca que no sea AArch64 ET_DYN o sin
`ma_fixture_run` / `ma_android_fixture_check`.

Pipeline real del juego (verificado en `tools/android/build-game-apk.sh`:
paso 1 `sa-verify`, paso 2 host `android-arm64`, paso 3
`sa-recomp build --target android-aarch64 --host-lib`, paso 4
`android/build-apk.sh`):

```bash
tools/android/build-game-apk.sh "/ruta/a/tu/copia"   # sa-verify → sa-recomp → sa-host → android/build-apk.sh
```

Guest correcto (verificado hoy con `ls -l`): el bueno es
`out/android-game-w2/libgta_sa_native.so` (**106574128 B**, el de los APK
`w2..w7`); el viejo de ayer 17:37 es `out/android-game/libgta_sa_native.so`
(**123267424 B**) y **ROMPE el menú MODERN** (hooks de
`manifest/menu-frontend.yaml` calibrados para el guest de Claude; ver
`PROGRESS.md` "INCIDENCIA GRAVE"). Ningún APK lleva `MA_MOD` en el ELF: los
`data_poke` se aplican en runtime (`host/src/manifest_runtime.cpp`), así que
hay que usar el guest correcto, no recompilar por este motivo.

Comando de reconstrucción verificado (con `ANDROID_HOME` /
`ANDROID_NDK_ROOT` apuntando al NDK 29):

```bash
MA_ANDROID_HOST_LIB="$PWD/build/android-arm64/host/libma_host.so" \
MA_ANDROID_GAME_LIB="$PWD/out/android-game-w2/libgta_sa_native.so" \
  ./android/build-apk.sh
```

Artefactos: `build/android-arm64/host/libma_host.so` (verificado hoy:
`SONAME libma_host.so`, `NEEDED libEGL_angle.so + libGLESv2_angle.so` por
`llvm-readelf -d`) y `android/build/MacAndreas-android.apk` (verificado hoy:
contiene `libma_host.so`, `libgta_sa_native.so` de 106574128 B y las dos libs
ANGLE). `tools/android/build-game-apk.sh` además lo copia a
`out/android-game*/MacAndreas-personal.apk`.

Importar datos (nunca van en el APK ni en Git):

```bash
tools/android/import-game.sh "/ruta/a/tu/copia"   # tar por adb exec-in a files/game; verifica sha256 y nº de archivos
```

## Arranque en partida SIN overrides de diagnóstico (comando verificado)

```bash
adb install -r android/build/MacAndreas-android.apk
adb shell "am start -n org.macandreas.android/.GameActivity --es args '--keys 600:return,900:return,1200:return --ignore-focus-loss'"
```

Prohibido en arranque normal: `MA_GLITCH_PROBE`, `MA_GLITCH_EVERY=1`,
`--resolution 1280x720`, `--set silentpatch.frame_limit=30`. Las teclas van
tardías (600/900/1200 ≈ 10/15/20 s) porque con el menú a 60 fps las
90/180/270 caen durante la carga (`PROGRESS.md` 00:36). `CLASSIC_DEFAULTS`
se añade **antes de `--manifest`** y `--es args` va **al final (gana el
último)** (`GameActivity.java:246-293`).

Para ejecutar estados / logcat:

```bash
adb shell am start -n org.macandreas.android/.MainActivity   # solo fixture
adb logcat -s MacAndreas:V
adb logcat -d -s MacAndreas:V | grep -E '\[GLITCH\]|\[DIAG\]|\[SKIPMASK\]|\[CRASH\]|GL error:|MA_BLOCKER|framebuffer incomplete|shader failed'
```

`STATE1_ELF`, `STATE2_LOADED` y `STATE3_EXECUTED` son claims separados. Sin
fixture la app queda `PENDING`. Con `libgta_sa_native.so` sin fixture la
sonda reporta `GAME_LIB_PRESENT_IMPORT_PENDING`: empaquetar no es arranque
verificado.

## Behavior contract (no faked success)

- No fixture y no game lib → tres estados `PENDING` (`FIXTURE_MISSING_PENDING`).
- `libgta_sa_native.so` presente → `GAME_LIB_PRESENT_IMPORT_PENDING`: se
  reporta, nunca se hace `dlopen`, nunca cuenta como éxito.
- Fixture presente → `dlopen` + `dlsym(ma_android_fixture_check)` + llamada;
  `rc == 0` es el único `OK` para `STATE3_EXECUTED`; todo retorno distinto
  es `FAIL`. `PENDING` es trabajo no intentado.
- `GameActivity` reporta cada precondición incumplida en pantalla y logcat
  como `MA_GAME status=...` (`HOST_LIB_MISSING`, `GAME_LIB_MISSING`,
  `GAME_DATA_MISSING`, `HOST_LOAD_FAILED`). Salida del host bajo el tag
  `MacAndreas`; subsistemas no implementados como `MA_BLOCKER`.

## Diagnóstico (APAGADO por defecto; solo para cazar, nunca para jugar)

`GameActivity.java:302` fija `MA_GLITCH_PROBE=0`, `MA_GLITCH_EVERY=6`.
Sonda temporal: thumb 64×36 (9 KB cada 6 frames), `[DIAG]`/10 s, `[GLITCH]`
confirmado una muestra después. Confirmar un glitch exige **A-B-A** (vuelve
a la muestra siguiente); un corte/load/giro persiste y no se reporta. Ver
`docs/selfdiag.md`.

Solo para diagnóstico (lo ejecuta el orquestador, no esta tarea):

```bash
adb shell "am start -n org.macandreas.android/.GameActivity --es args '--keys 600:return,900:return,1200:return --ignore-focus-loss' --es MA_GLITCH_PROBE 1 --es MA_GLITCH_EVERY 6"
adb shell run-as org.macandreas.android touch files/trace_now   # burst 30 frames
adb shell "echo 16 | run-as org.macandreas.android tee files/skip_mask"  # bisección por clase de draw; ver [SKIPMASK]
```

`MA_GLITCH_EVERY=1` y los PNG a resolución completa cuestan fps y stalls;
`files/skip_mask` (bits 1/2/4/8/16/32/64/128) es el falsificador sin rebuild.
El A/B `MA_SKIP_EMPTY_FRAME` se retiró (H1 falsificada).

## Privacidad (tu copia nunca sale de tu máquina)

El EXE, los assets y todo lo que derive de ellos (`out/`, `*.so`, el APK
personal) están ignorados por Git (`.gitignore`: `/out/`, `/build/`,
`/android/build/`, `/.cache/`, `*.so`, `*.exe`, `*.img`, etc.). No los
publiques ni los subas a releases públicos. `import-game.sh` usa `run-as` y
`adb exec-in`; nada va a almacenamiento compartido ni se sube a ningún
servidor.

## Estado abierto honesto (2026-12-06; sin promesas)

- `ctest --preset linux-dev --timeout 180` verificado hoy: **44/44**
  (1 skip: `game.lift_smoke` necesita el EXE). ASan/UBSan/TSan limpios en
  `render_thread` según `PROGRESS.md` 00:40/01:16; no re-ejecutados con
  sanitizers en esta ronda docs-only.
- `cmake --build --preset android-arm64` enlaza `libma_host.so` (verificado
  por `readelf` hoy; último `BUILD_OK` en `PROGRESS.md` 01:16).
- Target macOS/Metal **NO verificado**: no se ha compilado localmente
  (no hay Mac). Cambios del renderer solo tocan Android, pero falta compilar
  el preset `dev` en un Mac antes de integrar.
- Triángulo azul/violeta del cielo: **abierto**. `docs/audit3/20-fsr-menu-
  scaling.md` es **OTRO tema** (menú ampliado ~1,49× por FSR, ya
  diagnosticado, fix propuesto para el dueño de `d3d9.cpp`, no aplicado).
- FSR (`upscale.mode=fsr1`, `scale=0.67` en `files/mod-settings.yaml` del
  usuario): actividad en partida **no confirmada** en esta ronda.
- ~30 fps en partida sin explicación cerrada; la confirmación visual final
  del usuario sigue **pendiente** (una corrida con 0 `[GLITCH]` no es prueba;
  la sonda no ve franjas persistentes; la prueba es observación + grabación
  con ANGLE).

Java: compilado con `javac` contra `android.jar` y dexado con `d8` de
build-tools 34. Sin lambdas (`LambdaMetafactory` ausente en `android.jar`)
ni clases internas/anónimas (ese `d8` falla con metadatos de JDK 27). Usar
clases top-level package-private.
