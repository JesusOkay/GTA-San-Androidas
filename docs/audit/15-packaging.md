# 15 — Packaging Android: flujo irreproducible desde checkout limpio, fugas a Git y mods que se activan sin querer

Tema asignado: `android/build-apk.sh`, `tools/android/{build-game-apk.sh,build-deps.sh,import-game.sh,check-host-bionic.sh}`,
`CMakePresets.json`, `host/CMakeLists.txt`, `.gitignore`, `docs/android.md`.
Idioma: español. Todo el port está SIN COMMIT (respetado: no se edita nada existente, solo se añade este archivo).

## Base verificada (lectura, sin adb/APK/rebuild)

- `git status --porcelain` (solo lectura): el port vive en `M` (modificados) + `??` (nuevos sin commit).
  Modificados: `.gitignore`, `CMakePresets.json`, `host/CMakeLists.txt`, `mods/settings.yaml`, etc.
  Nuevos (`git ls-files --others --exclude-standard`): `android/build-apk.sh`,
  `android/app/src/main/AndroidManifest.xml`,
  `android/app/src/main/java/org/macandreas/android/GameActivity.java`,
  `android/app/src/main/java/org/macandreas/android/MainActivity.java`,
  `tools/android/build-game-apk.sh`, `tools/android/build-deps.sh`,
  `tools/android/import-game.sh`, `tools/android/check-host-bionic.sh`,
  `host/src/gfx/renderer_gles.cpp`, `host/src/audio/output_android.cpp`,
  `host/src/platform/android_entry.cpp`, `host/src/platform/android_jni.cpp`,
  `runtime/android/*`, `tests/recomp/android_*`, `docs/android.md`, entre otros.
- `git ls-files | grep -E "android/build-apk|GameActivity|renderer_gles|build-game-apk|build-deps.sh|import-game|check-host-bionic"`:
  solo devuelve `CMakePresets.json` y `host/CMakeLists.txt`. Es decir, **ningún script del flujo Android está en HEAD**.
- `git diff --stat`: 37 ficheros, +1165/−148; `docs/audit/` ya contiene `07-audio.md` (no colisionar: este archivo es `15-packaging.md`).
- Reglas de ignore verificadas con `git check-ignore -v`:
  `android/build/MacAndreas-android.apk` → `.gitignore:3:/android/build/`,
  `out/android-game/MacAndreas-personal.apk` → `.gitignore:4:/out/`,
  `build/android-arm64/host/libma_host.so` → `.gitignore:2:/build/`,
  `.cache/android-debug.keystore` → `.gitignore:5:/.cache/`.
  Pero `git diff .gitignore` muestra que la línea `/android/build/` es **ella misma un cambio sin commit**
  (HEAD solo tenía `/gamefiles/`, `/build/`, `/out/`, `/.cache/`, …). En HEAD ni siquiera existe `android/`.

No se repite: `docs/shadow-glitch.md`, `docs/d3d9-shared-audit.md` (H-A/H-B/H-C falsificadas),
`docs/gles-vs-metal.md` (D-01…D-23, D-18/D-21/D-22/D-02 integrados). Lo que sigue es nuevo y es de packaging/config.

---

## H-1 (confianza: alta) — El flujo documentado no existe desde un checkout limpio

**Original macOS:** `README.md` + presets `dev`/`release` (`CMakePresets.json:4-21`) compilan `sa-host`
con Homebrew (`host/CMakeLists.txt:116-121` `find_path … /opt/homebrew/… REQUIRED`). No hay APK, ni NDK, ni sysroot.

**Android (árbol actual, sin commit):** `docs/android.md:102-128` promete reproducción con
`tools/recomp/setup-remill.sh` → `cmake --preset linux-dev` → `build_android_fixture.sh` →
`tools/android/build-deps.sh` → `cmake --preset android-arm64` → `check-host-bionic.sh` →
`MA_ANDROID_FIXTURE_LIB=… MA_ANDROID_HOST_LIB=… ./android/build-apk.sh`.

**Problema:** desde `HEAD` limpio (`git clone` + checkout sin el trabajo sin commit) fallan por ausencia,
en este orden, todos estos pasos:

1. `cmake --preset linux-dev` / `android-arm64` no existen (son añadidos sin commit en `CMakePresets.json:22-52`).
2. `./android/build-apk.sh` no existe (`?? android/build-apk.sh`).
3. `tools/android/build-deps.sh`, `build-game-apk.sh`, `import-game.sh`, `check-host-bionic.sh` no existen
   (`?? tools/android/*.sh`, confirmado porque `git ls-files` no los lista).
4. `host/CMakeLists.txt:76-85` rama `elseif(ANDROID)` + `host/src/gfx/renderer_gles.cpp` no existen en HEAD;
   en HEAD `sa-host` solo sabe compilar macOS (`enable_language(OBJCXX)`, `renderer_metal.mm`, `window.mm`).
5. `docs/android.md` es `??` (nuevo): la propia receta de reproducción no está en el checkout.
6. Hasta la regla que haría silencioso el build (`/android/build/` en `.gitignore:3`) es un `M` sin commit;
   en HEAD un build ni siquiera estaría ignorado.

**Síntoma visual esperado:** ninguno directo (no hay APK), pero es la causa raíz de reports irreproducibles:
dos máquinas "limpias" producen árboles distintos (con/sin port), y los glitches "por todas partes"
no se pueden bisecar. También explica "funciona en mi máquina": el `OUT="$REPO/android/build"` de
`android/build-apk.sh:17` y `build/android-arm64` dependen de ficheros que Git no ve.

**Falsificador barato (solo lectura, con timeout):**

```bash
git ls-files | grep -cE "android/build-apk|GameActivity|renderer_gles"   # en HEAD: 0
git ls-files --others --exclude-standard | grep -E "tools/android|android/build-apk"
git diff --name-only | grep -E "CMakePresets|host/CMakeLists|gitignore"
```

**Diff mínimo exacto (propuesta, no aplicada):**

- Archivo: `docs/android.md`, sección `Reproducción desde un checkout limpio (Linux x86_64)` (`docs/android.md:95-101`).
- Antes: `Dependencias: Clang/LLVM 23, … La primera configuración de CMake descarga Zydis; …`
- Después: añadir un bloque `Requiere el árbol con el port (hoy sin commit: android/, tools/android/, runtime/android/, host/src/gfx/renderer_gles.cpp). En HEAD limpio este flujo no existe; ver `git status --porcelain`.`
  Alternativa real: `git add` de la lista `??` + commit de `M .gitignore CMakePresets.json host/CMakeLists.txt`
  (decisión del dueño; aquí no se hace).
- ¿Toca macOS? No. Solo docs + control de versiones. Preferido: no toca `renderer_gles.cpp` ni `renderer_metal.mm`.

---

## H-2 (confianza: alta) — `byte_patch` / `nop` / `marker` ignoran `setting`: "mods off" no es vanilla

**Original macOS:** el manifest aplica lo que dice `manifest/*.yaml`. Las entradas con `setting:` se pueden
apagar por configuración; las sin `setting:` son parte del port base (siempre activas en Mac y Android).

**Android:** `GameActivity.java:55-86` (`CLASSIC_DEFAULTS`) pretende "classic" apagando ~25 claves con
`--set key=false|…`. Pero `host/src/manifest_runtime.cpp:17-29` (`enabled()`) solo se consulta para
`call_redirect`/`func_replace`/`mid_hook`/`operand_slot`/`data_slot`/`vtable_redirect`/`imm_redirect`.
El brazo `host/src/manifest_runtime.cpp:192-202` es incondicional:

```cpp
case manifest::Kind::byte_patch:
case manifest::Kind::nop: { … std::memcpy(…); ++stats.lift_time; break; }
case manifest::Kind::marker: ++stats.lift_time; break;
```

Ni siquiera llama a `enabled()`. Y `enabled()` (`manifest_runtime.cpp:18-20`) devuelve `true` si
`e.setting.empty()`. Resultado: **toda entrada sin `setting:` se aplica siempre**, la pase `CLASSIC_DEFAULTS` o no.

Evidencia contada (solo lectura):

- `grep -n "setting:" manifest/project2dfx.yaml` → **0 resultados** para 58 entradas
  (`grep -c "kind:" manifest/project2dfx.yaml` → 58). Todo Project2DFX a nivel de bytes está siempre activo
  como parche; la parte conmutada por `--set` vive solo dentro de los natives `p2_*`
  (p. ej. `host/src/native/project2dfx.cpp:294-306` `read_settings()` lee `distant_lights`, `pools`,
  `searchlights`, `shadow_distance`, `view_distance`, `draw_distance`, `detail_distance`,
  y `static_shadow_intensity()` en `project2dfx.cpp:1483`, `sun_scale()` en `:1558`,
  `normal_object_cap()` en `:1600` sí consultan `state()`).
- Pero los `byte_patch`/`nop` puros **no tienen función nativa que consulte settings**. Ejemplos visuales concretos:
  - `manifest/project2dfx.yaml:1-7` `game-corona-distances`, `bytes: "6800800944"` — corona de semáforo 50 m → 550 m.
  - `manifest/project2dfx.yaml:40-46` `bytes: "81fb00650400"` — test de reflejo solar ×10.
  - `manifest/project2dfx.yaml:65-71` `p2_lamppost_corona_far_clip` — far clip de corona a 300 m.
  - `manifest/project2dfx.yaml:308-314` `bytes: "e94f0000009090909090"` — `jmp 0x554636` + 5 NOPs (cambia visibilidad/entidades).
  - `manifest/silentpatch.yaml:268-273` `corona-ztest`, `len: 3` — elimina `RwRenderStateSet`, el sol se dibuja como en PS2.
  - `manifest/silentpatch.yaml:276-309` `lens-flare` (flag 1→0 en `0x00c6a15c`, saltos en `0x006fb5ff`/`0x006fb621`, hooks `sp_lens_flush_before_ztest`, `sp_lens_init_after_ztest`).
  - `manifest/silentpatch.yaml:547-559` `corona-rotation` (`nop len 6` + `sp_corona_rotate_aspect`).
  - `manifest/silentpatch.yaml:560-573` `static-shadow-alpha` / `stored-shadow-alpha` (`sp_render_shadows_alpha_always`).
  - `manifest/silentpatch.yaml:1385-1390` `road-reflections` (`sp_road_reflection_depth`, quad a 1.0).
  - `manifest/silentpatch.yaml:445-466` `stencil-shadow-pads` (pads 24 KB una vez, sin `add esp,18h`, sin free).
  - `manifest/native.yaml:86-126` `pool-limits` / `alpha-entity-list` / `streaming-memory` (p. ej. `0x8a5a80 → 0x20000000`, 512 MB): cambian LOD/popping aunque "mods off".

**Síntoma visual esperado:** exactamente lo reportado — halos/coronas demasiado grandes o que parpadean,
lens-flare corrupto, sombras estáticas con alpha incorrecto, reflejos mojados a profundidad 1.0,
entidades que aparecen/desaparecen a distancias no-vanilla y "cosas sueltas" (tráfico/coronas lejanos
aunque `distant_traffic=off`, porque el gancho `p2_distant_cars_scene` en `project2dfx.yaml:467-473`
siempre se instala; solo su cuerpo chequea `state().traffic` en `project2dfx.cpp:928-930`).

**Falsificador barato:**

```bash
grep -n "setting:" manifest/project2dfx.yaml | wc -l   # 0
grep -c "kind:" manifest/project2dfx.yaml                # 58
adb logcat -s MacAndreas:V | grep MANIFEST               # contar "switched off by settings" vs aplicados
```

En `host/src/main.cpp:391-395` el arranque imprime `… replaced, … redirected, … hooked, … slotted, … poked,
… lift-time, … switched off by settings`: con `CLASSIC_DEFAULTS` el contador `lift-time` (bytes/nop)
no baja.

**Diff mínimo exacto (propuesta, no aplicada):** hay dos niveles; el segundo toca macOS y debe evitarse:

1. (Packaging/Android, no toca macOS — preferido pero **incompleto por diseño**): documentar en
   `GameActivity.java:55-59` que `CLASSIC_DEFAULTS` no desactiva `byte_patch`/`nop`. No cambia glitches,
   solo evita el falso "vanilla". Archivo: `android/app/src/main/java/org/macandreas/android/GameActivity.java`,
   comentario sobre `CLASSIC_DEFAULTS`.
2. (Real, **toca macOS — evitar sin dueño**): añadir `setting:` a las entradas de `manifest/project2dfx.yaml`
   y enseñar a `host/src/manifest_runtime.cpp:192-202` a respetar `*on` en `byte_patch`/`nop`/`marker`
   (p. ej. `if (!*on) { ++stats.disabled; break; }`). Esto cambia `sa-host` de escritorio: requiere
   compilación del preset `dev` en Mac antes de integrar (tal como advierte `docs/android.md:189-193`).
   Por eso se propone **no hacerlo** desde este audit; se deja como causa probable nº 1 abajo.

---

## H-3 (confianza: alta) — `CLASSIC_DEFAULTS` incompleta + `frame_limit` contradictorio + `mod-settings.yaml` persistente + hook `--es args`

**Original macOS:** `mods/settings.yaml` define los defaults del port (SilentPatch/Project2DFX/widescreen/trainer ON
en su mayoría). En Mac el usuario los cambia desde el menú; `host/src/mod_settings.cpp:22-48`
(`init_mod_settings`) carga esquema → fichero de valores si existe → overrides `--set` en orden.

**Android:** `GameActivity.java:60-86` fija 25 `--set`, y `GameActivity.java:182-207` (`startGame()`) añade antes
`--skip-intro`, `--set silentpatch.frame_limit=60`, `--set native.skip_logos=true`, y después todo
`CLASSIC_DEFAULTS`; `GameActivity.java:201-206` pasa `--settings-schema …/mods/settings.yaml` y
`--settings …/mod-settings.yaml`; `GameActivity.java:210-214` añade `--es args` troceado por espacios
al final (puede reactivar cualquier mod sin rebuild).

Claves del esquema **no cubiertas** por `CLASSIC_DEFAULTS` (comparado `mods/settings.yaml:1-288` vs
`GameActivity.java:60-86`; 10 claves):

| Clave (schema default) | Estado en Android classic |
|---|---|
| `silentpatch.units=locale` (`settings.yaml:3-5`) | no fijada; `manifest/silentpatch.yaml:43-48` `sp_is_metric` es `func_replace` **sin `setting:`** → siempre locale del dispositivo (`persist.sys.locale`, `docs/android.md:66-68`) |
| `widescreen.fov_factor=1.0` (`:100-108`) | no fijada; leída en `host/src/native/widescreen.cpp:98` (`static const float factor = … mod_settings().number("widescreen.fov_factor")`) |
| `widescreen.hud_aspect=auto` (`:132-138`) | no fijada; usada en `host/src/native/widescreen_hud.cpp:116-126` (`aspect_setting("widescreen.hud_aspect")`) |
| `widescreen.menu_aspect=16:9` (`:140-146`) | no fijada; usada en `widescreen_hud.cpp:452` (`aspect_setting("widescreen.menu_aspect")`) |
| `widescreen.hud_width=0.8` (`:155-163`) / `hud_height=0.8` (`:165-173`) | no fijadas; slots `ws_hud_width`/`ws_hud_height` (`manifest/widescreen-hud.yaml:43-68`, gating `widescreen.hud`) |
| `widescreen.radar_width=85.5` (`:175-183`) / `radar_height=78.0` (`:185-193`) | no fijadas; `widescreen.cpp:344-350` + slots `ws_radar_width/height` (`widescreen-hud.yaml:130-147`) |
| `widescreen.subtitles_scale=1.0` (`:195-203`) | no fijada; `widescreen.cpp:355` + slots `ws_subtitles_*` (`widescreen-hud.yaml:156-193`) |
| `project2dfx.distant_light_size=1.0` (`:212-220`) | no fijada; usada siempre en `project2dfx.cpp:300-301` (`radius_multiplier`) |

Nota honesta: con `widescreen.hud=false` y `aspect_fov=false` y `distant_lights=false`, la mayoría de esos
slots/natives quedan inertes porque sus entradas `manifest` están gateadas (`setting: widescreen.hud` en
81 entradas de `widescreen-hud.yaml`, `setting: widescreen.aspect_fov` en `widescreen.yaml:5-192`) o porque
`read_settings()` los ignora. El riesgo real no es que actúen hoy, sino (a) que cualquier cambio futuro o
`--es args` los reactive sin rebuild, y (b) que `mod-settings.yaml` persista.

Persistencia: `mod_settings.cpp:32-38` — si `files/mod-settings.yaml` existe, se carga y **después** se aplican
los overrides. `CLASSIC_DEFAULTS` gana para las 25 claves listadas, pero las 10 no listadas **sobreviven**
de ejecuciones anteriores (el `files/` se conserva entre updates porque la keystore persiste, ver H-5).
`extractAssets()` (`GameActivity.java:156-175`) sobrescribe `files/macandreas/` en cada arranque pero
**nunca borra** `files/mod-settings.yaml`.

Contradicción `frame_limit`: `GameActivity.java:188-190` añade `silentpatch.frame_limit=60` ("SilentPatch's
60 fps pacing") y `CLASSIC_DEFAULTS` (`GameActivity.java:71`) añade `silentpatch.frame_limit=30` después.
En `mod_settings.cpp:39-47` el último `--set` gana → **30**, no 60. El comentario miente. Con `view_distance=0`
+ `frame_limit=30` + `skip_logos=true` el pacing no es el de Mac.

**Síntoma visual esperado:** "sombras que parpadean / formas incorrectas y cosas sueltas" intermitentes:
un día `hud_aspect`/`radar_*`/`subtitles_scale`/`fov_factor`/`distant_light_size`/`units` valen una cosa
(archivo viejo o `--es args … --set widescreen.hud=true`) y al siguiente otra, sin cambiar el APK.
`shadow_distance=1` (`GameActivity.java:80`) no desinstala los 8 `p2_shadow_distance_push`
(`project2dfx.yaml:105-175`); solo multiplica por 1. El hook sigue corriendo cada frame.

**Falsificador barato (sin instalar nada):**

```bash
grep -n '"--set"' android/app/src/main/java/org/macandreas/android/GameActivity.java
grep -n "key:" mods/settings.yaml | wc -l
# comparar listas; las 10 de arriba no aparecen en CLASSIC_DEFAULTS
grep -n "frame_limit" android/app/src/main/java/org/macandreas/android/GameActivity.java
```

En logcat existente: `MA_GAME status=STARTING args=…` (`GameActivity.java:225`) muestra el argv final;
el último `--set silentpatch.frame_limit=` es el efectivo.

**Diff mínimo exacto (propuesta, no aplicada — solo Android, no toca macOS):**

- Archivo: `android/app/src/main/java/org/macandreas/android/GameActivity.java`, símbolo `CLASSIC_DEFAULTS`
  (`GameActivity.java:60-86`), función `startGame()` (`GameActivity.java:177-231`).
- Antes (`GameActivity.java:60-86`): 25 entradas, sin las 10 de arriba; comentario `:55-59` dice
  "turn every optional effect off".
- Después: añadir al final del array, antes del `};`:
  `"--set", "silentpatch.units=metric",` (o el valor canónico que se elija),
  `"--set", "widescreen.fov_factor=1.0",`,
  `"--set", "widescreen.hud_aspect=auto",`,
  `"--set", "widescreen.menu_aspect=16:9",`,
  `"--set", "widescreen.hud_width=0.8",`,
  `"--set", "widescreen.hud_height=0.8",`,
  `"--set", "widescreen.radar_width=85.5",`,
  `"--set", "widescreen.radar_height=78.0",`,
  `"--set", "widescreen.subtitles_scale=1.0",`,
  `"--set", "project2dfx.distant_light_size=1.0",`
  y corregir el comentario de `startGame()` (`GameActivity.java:186-187`) de "60 fps" a "30 fps (CLASSIC pisa el 60)".
  Opcional: borrar `files/mod-settings.yaml` cuando no venga de `--es args`, o ignorarlo con un flag.
- ¿Toca macOS? No. Solo `GameActivity.java` (capa Android). No toca `renderer_gles.cpp`/`renderer_metal.mm`.

---

## H-4 (confianza: media-alta) — Mezcla de APIs 21/29/30/34 en cinco ficheros

**Original macOS:** sin niveles de API.

**Android:** cada fichero dice un número distinto:

- `android/build-apk.sh:11-14`: `BT_VERSION=34.0.0`, `COMPILE_SDK=34`, `API=30` (default).
- `CMakePresets.json:39-48` (`android-arm64`): `ANDROID_PLATFORM=android-30`.
- `CMakePresets.json:33-35` (`linux-dev`): `MA_ANDROID_API=21`, `MA_ANDROID_SYSROOT=$env{ANDROID_NDK_SYSROOT}`.
- `tools/android/build-deps.sh:11`: `API=29` por defecto (¡no 30!).
- `tools/android/build-game-apk.sh:19`: `API=30`.
- `tools/android/check-host-bionic.sh:40`: `aarch64-linux-android30-clang` + `--android-api 30` fijos.
- `android/app/src/main/AndroidManifest.xml:7`: `minSdkVersion=30`, `targetSdkVersion=34`.
- `docs/android.md:6-7`: "bitcode 21, host y app 30, target/compile 34".

La receta de `docs/android.md:119` (`./tools/android/build-deps.sh` sin `--api`) construye libogg/libvorbis
con `android-29`, y el preset los enlaza en un host `android-30`. Para vorbis/ogg es benigno hoy, pero es
una trampa de checkout limpio: el usuario que sigue la doc al pie de la letra mezcla 29+30 sin aviso.
`host/CMakeLists.txt:102-109` exige `libvorbisfile.a` bajo `.cache/android-deps/install` o `FATAL_ERROR`,
así que el orden importa y no está blindado.

**Síntoma visual esperado:** indirecto. `AImageDecoder` (luna PNG, `docs/android.md:68`) exige API ≥ 30;
`android/build-apk.sh:30-33` lo chequea solo cuando hay `HOST`. Peor: `GameActivity.java:121-123`
(`getMaximumWindowMetrics`), `:234-237` (`WindowInsetsController`), `:218-220` (`Os.setenv`) son API 30+,
pero `android/build-apk.sh:30-33` permite `ANDROID_API<30` cuando no hay `HOST`, y el `sed`
(`build-apk.sh:124-126`) reescribe el manifest a cualquier `API`. Un APK "21" compila y luego muere en
runtime en el primer frame. Las páginas de 16 KiB (`build-apk.sh:112-113`, `host/CMakeLists.txt:143`
`-z,max-page-size=16384`) solo se comprueban en ELF, no en hardware (`docs/android.md:199-202` ya lo dice).

**Falsificador barato:**

```bash
grep -rn "API.*29\|API.*30\|android-2\|android-3\|minSdk\|targetSdk\|ANDROID_PLATFORM\|MA_ANDROID_API" \
  android/build-apk.sh tools/android/build-deps.sh tools/android/build-game-apk.sh \
  tools/android/check-host-bionic.sh CMakePresets.json android/app/src/main/AndroidManifest.xml
```

**Diff mínimo exacto (propuesta, no aplicada — solo scripts, no toca macOS):**

- Archivo: `tools/android/build-deps.sh`, función principal, línea `API=29` (`build-deps.sh:11`).
- Antes: `API=29`.
- Después: `API=30` (igual que `build-game-apk.sh:19` y preset `android-30`), o `API="${ANDROID_API:-30}"`
  para heredar el mismo `ANDROID_API` de `build-apk.sh:13`.
- ¿Toca macOS? No. Solo scripts Android. No toca `renderer_gles.cpp`.

---

## H-5 (confianza: media) — `build-apk.sh` frágil: `sed`, `javac -source 8`, `rm -rf`, `STRIP`, `zip -g`

**Original macOS:** `cmake --build --preset dev/release`; sin `aapt2`/`d8`/`zipalign`/`apksigner`.

**Android (`android/build-apk.sh`):**

1. `build-apk.sh:124-126` reescribe el manifest con `sed -e "s/minSdkVersion=\"30\"/…/" -e "s/targetSdkVersion=\"34\"/…/"`.
   Si `AndroidManifest.xml:7` cambia el literal (espacios, orden), el `sed` no sustituye nada y el APK sale
   con 30/34 aunque `ANDROID_API`/`ANDROID_COMPILE_SDK` digan otra cosa. Sin error.
2. `build-apk.sh:116-120`: `javac -source 8 -target 8 -bootclasspath android.jar` + `$BT/d8 --min-api "$API"`.
   En JDK modernos `source 8` está obsoleto/eliminado y el comentario de `GameActivity.java:226-228`
   ya admite que "el `d8` pineado (build-tools 34) falla con metadatos JDK 27". `docs/android.md:97` dice
   solo "JDK", sin versión. Desde checkout limpio con JDK 21/27 el paso 4 puede fallar o generar `dex`
   con `LambdaMetafactory` ausente (por eso `GameRunner`/`ActivityFinisher` son clases top-level).
3. `build-apk.sh:47` `rm -rf "$OUT"` borra `android/build` sin confirmar; `OUT` no es configurable.
4. `build-apk.sh:77` `"$STRIP" --strip-debug -o …/libma_host.so "$HOST"`: `llvm-strip` sin `--strip-unneeded`
   puede dejar o quitar `.note`/símbolos que `check-host-bionic.sh`/`build-apk.sh:99-111` verifican
   (`SONAME`, `nativeRun`, `DT_NEEDED libma_host.so`). Hoy pasa, pero el margen es cero.
5. `build-apk.sh:131-141` `(cd apk-stage && zip -g …)`: `zip -g` hace grow; como hay `rm -rf` antes, hoy es
   determinista, pero cualquier reuso sin limpieza duplica `classes.dex`.
6. Keystore (`build-apk.sh:155-161`): `MA_ANDROID_KEYSTORE:-$REPO/.cache/android-debug.keystore` persiste
   (bien: evita `INSTALL_FAILED_UPDATE_INCOMPATIBLE`), pero `files/` (juego + `mod-settings.yaml` +
   `shadercache`) sobrevive al update. Un glitch "nuevo" puede ser un `shadercache` viejo
   (`GameActivity.java:218` `MA_SHADER_CACHE`) o un `mod-settings.yaml` viejo (H-3), no el APK.

**Síntoma visual esperado:** APK que compila pero dibuja distinto según JDK/`API`/caché: `d8 --min-api`
distinto cambia desugaring; `shadercache` (`GameActivity.java:218`) reutiliza binarios GLES compilados
con el driver viejo tras update de la app o del sistema (Adreno 619, API 35 en vivo V2244) → programas
de sombra/pools corruptos intermitentes. `zipalign -P 16` vs `-p` (`build-apk.sh:145-151`, fallback por
`--help`) cambia alineación de páginas y, con `extractNativeLibs=true` (`AndroidManifest.xml:12`),
dónde queda cada `.so` en el APK.

**Falsificador barato:**

```bash
ANDROID_API=21 ./android/build-apk.sh            # compila sin HOST pero el dex llama APIs 30 (H-4)
javac -version; "$BT/d8" --version
ls -la .cache/android-debug.keystore android/build/*.apk
```

**Diff mínimo exacto (propuesta, no aplicada — solo Android):**

- Archivo: `android/build-apk.sh`, pasos 5–6 (`build-apk.sh:122-164`), símbolos `MANIFEST`, `PLATFORM`, `KEYSTORE`.
- Antes: `sed -e "s/android:minSdkVersion=\"30\"/…/"` sin verificación.
- Después: tras el `sed`, `grep -q "minSdkVersion=\"$API\"" "$MANIFEST" || { echo "manifest sed no sustituyó"; exit 1; }`
  y fijar `JDK` documentado (`docs/android.md:97`) a una versión probada + `set -o pipefail` ya presente.
  Alternativa: generar el manifest con `aapt2` `--min-sdk-version/--target-sdk-version` ya pasados
  (`build-apk.sh:127-128`) y no depender del literal `30`/`34`.
- ¿Toca macOS? No. Solo `android/build-apk.sh` + docs. No toca `renderer_gles.cpp`.

---

## H-6 (confianza: media) — `import-game.sh` puede dejar `files/game` a medias y parecer glitch gráfico

**Original macOS:** el juego se lee del disco; `C:\Users\…\GTA San Andreas User Files` se mapea a
Application Support (`docs/android.md:179-182`).

**Android (`tools/android/import-game.sh:40-59`):**

- `import-game.sh:42` `tar -C "$GAME_DIR" -cf - . | adb exec-in … tar -x …`: empaqueta **todo** el directorio
  del usuario (`.DS_Store`, `Thumbs.db`, copias `gta_sa.exe.bak`, mods sueltos) sin lista de permitidos.
  Basura que en PC era inerte puede ser leída por el streaming en Android.
- `import-game.sh:45` `ls | grep -i -x gta_sa.exe` + `:47` `sha256sum` en dispositivo (toybox) vs
  `sha256sum` GNU en desktop: formatos distintos rompen la comparación en algunos builds.
- `import-game.sh:52-53` compara `find … -type f | wc -l` local vs remoto: los symlinks (`-type l`) y
  FIFOs no cuentan igual en ambos `find`, y `tr -d '\r'` + quoting `sh -c "'…'"` (`:41`,`:45`,`:58`)
  falla con espacios/acentos en nombres. Un `file count mismatch` aborta **después** de haber subido
  cientos de MB a `files/game.partial`; el siguiente intento reintenta desde cero.
- No verifica espacio libre en `/data/data`, ni hace `fsync`, ni publica versionado: si el `mv`
  (`:58` `rm -rf files/game && mv files/game.partial files/game`) se interrumpe, `files/game` desaparece
  y el siguiente arranque cae en `GAME_DATA_MISSING` (`GameActivity.java:142-143`) o, peor, en
  `GTA3.IMG`/`AMERICAN.GXT` a medias → texturas/modelos corruptos que parecen "glitches por todas partes".

**Síntoma visual esperado:** tras una importación interrumpida o con archivos extra del PC (mods, `.asi`,
parches), el host arranca (manifest OK, 77.980 trazas) pero el streaming lee IMG/GXT mezclados →
edificios/LOD/sombras corruptos. Se parece a un bug de GLES pero es contenido.

**Falsificador barato (sin dispositivo):** `shellcheck tools/android/import-game.sh` +

```bash
grep -n "tar\|sha256sum\|run-as\|wc -l\|game.partial" tools/android/import-game.sh
```

**Diff mínimo exacto (propuesta, no aplicada — solo script Android):**

- Archivo: `tools/android/import-game.sh`, función principal (`import-game.sh:40-59`), símbolos
  `files/game.partial`, `remote_sha`, `remote_files`.
- Antes: `tar -C "$GAME_DIR" -cf - .` y `find … -type f | wc -l`.
- Después: lista explícita de extensiones del 1.0 US + `sha256sum` por fichero grande
  (`gta_sa.exe`, `models/gta3.img`, `data/gta.dat`, `models/*.txd`), `tar --exclude='.DS_Store' --exclude='Thumbs.db'`,
  y conteo con `find … \( -type f -o -type l \)`. Publicar `IMPORT_OK` con manifiesto por fichero.
- ¿Toca macOS? No. Solo `tools/android/import-game.sh`.

---

## H-7 (confianza: media-baja) — `.gitignore` no cubre `*.apk`/`*.dex`/`*.keystore`/`local.properties` ni audio del juego

**Original macOS:** `*.exe`, `*.dll`, `*.asi`, `*.img`, `*.txd`, `*.dff`, `*.col`, `*.ifp`, `*.gxt`, `*.scm`,
`*.mpg` ya ignorados (`.gitignore:18-28`). Suficiente para desktop.

**Android:** el flujo genera artefactos nuevos no listados literalmente:

- `*.apk` (personal en `out/android-game/MacAndreas-personal.apk` vía `build-game-apk.sh:62`,
  prueba en `android/build/MacAndreas-android.apk` vía `build-apk.sh:163-168`): hoy se salvan por
  `/out/` (`.gitignore:4`) y `/android/build/` (`.gitignore:3`), **pero ambas reglas son frágiles**:
  `/android/build/` es `M` sin commit (H-1), y `--out DIR` (`build-game-apk.sh:17-25`) permite sacar el APK
  personal fuera de `/out/` (p. ej. `/tmp` está bien, pero `--out .` o `--out android/` lo dejaría visible a Git).
- `*.dex`, `*.keystore`, `local.properties`, `*.jks`: no aparecen en `.gitignore:1-42`.
  La keystore por defecto cae en `.cache/` (ignorado), pero `MA_ANDROID_KEYSTORE` (`build-apk.sh:155`)
  permite apuntar a cualquier ruta del repo.
- Audio/datos del juego no ignorados: `*.mp3`, `*.wav`, `*.ogg`, `*.avi`, `*.mp4`, `*.b`, `*.sfx`, `*.dat`
  (solo `*.mpg` está en `:28`). `SALodLights.dat` del repo es `mods/project2dfx/data/*.dat` (querido),
  pero un `import-game.sh` o copia manual que deje `*.wav`/`*.mp3`/`*.dat` del juego dentro del repo
  (p. ej. bajo `gamefiles/`, que sí está ignorado en `:1`, o fuera de él por error) no estaría protegido
  por extensión. Las reglas `*.img`/`*.txd`/… cubren modelos, no audio.

**Síntoma:** no es un glitch de frame, es riesgo de filtrar el EXE/assets o binarios firmados a Git
(lo que `build-game-apk.sh:8-9` y `docs/android.md:149-150` prohíben explícitamente:
"El EXE, los assets y todo lo que derive de ellos … están ignorados por Git. No los publiques").

**Falsificador barato:**

```bash
git check-ignore -v out/x.apk android/build/x.apk app.dex foo.keystore local.properties game.mp3 radio.wav
grep -n "apk\|dex\|keystore\|local.properties\|mp3\|wav\|ogg" .gitignore || echo "no cubierto"
```

**Diff mínimo exacto (propuesta, no aplicada — no toca runtime ni macOS):**

- Archivo: `.gitignore`, tras `.DS_Store` (`.gitignore:14`).
- Antes: (nada para Android).
- Después, añadir:
  ```
  *.apk
  *.dex
  *.keystore
  *.jks
  local.properties
  *.mp3
  *.wav
  *.ogg
  ```
- ¿Toca macOS? No. Solo ignore. No toca `renderer_gles.cpp`.

---

## H-8 (confianza: baja-media) — `host/CMakeLists.txt` + presets: sysroot/toolchain por env sin blindaje, embeds que cambian el binario

**Original macOS:** `find_path`/`find_library … /opt/homebrew/… REQUIRED` (`host/CMakeLists.txt:116-121`)
falla con mensaje claro si falta Homebrew.

**Android:**

- `CMakePresets.json:35` `MA_ANDROID_SYSROOT: $env{ANDROID_NDK_SYSROOT}` y `:43`
  `toolchainFile: $env{ANDROID_NDK_ROOT}/build/cmake/android.toolchain.cmake`: si las env no están
  exportadas (`docs/android.md:103-105` las exporta, pero `android/README.md` y el script no las exigen),
  CMake configura con sysroot vacío o toolchain `/build/cmake/…` inexistente. `host/CMakeLists.txt:5-8`
  sí da `FATAL_ERROR` claro para Remill en Android, pero no para NDK.
- `host/CMakeLists.txt:89-98` incrusta `mods/silentpatch/lunar64.png` y
  `mods/project2dfx/data/SALodLights.dat` con `file(READ … HEX)` en cada configure. Cambiar esos datos
  cambia `libma_host.so` sin cambiar versión; el `shadercache`/`manifest` en `files/` (H-5) puede quedar
  desincronizado y parecer glitch.
- `host/CMakeLists.txt:102-109` fija `MA_ANDROID_DEPS_PREFIX=.cache/android-deps/install` y `FATAL_ERROR`
  si falta `libvorbisfile.a`: correcto, pero el mensaje apunta a `tools/android/build-deps.sh` que en HEAD
  no existe (H-1). Bucle de documentación rota.

**Síntoma visual esperado:** ninguno directo; causa builds "verdes" con sysroot equivocado que luego
dibujan distinto (headers EGL/GLES del sysroot 29 vs 30, `bc_decode.cpp` compilado contra otros headers).

**Falsificador:** `env -u ANDROID_NDK_ROOT -u ANDROID_NDK_SYSROOT cmake --preset android-arm64` (debe fallar
en toolchain, no en `libvorbisfile.a`).

**Diff mínimo (propuesta):** en `CMakePresets.json:43` usar `${sourceDir}`-relativo o validar env con
`cmake -E` + mensaje; en `host/CMakeLists.txt:102-109` exigir `ANDROID_NDK_ROOT` con `FATAL_ERROR` propio.
¿Toca macOS? `host/CMakeLists.txt` es compartido: el `if(ANDROID)` aísla el cambio, pero igual requiere
revisar `dev` en Mac. Riesgo bajo si se limita al bloque `if(ANDROID)`.

---

## Las 3 causas más probables de los glitches NO cubiertas por los documentos previos

1. **Parches de bytes incondicionales activos pese a "mods off" (H-2).**
   `manifest_runtime.cpp:192-202` + 58 entradas sin `setting:` en `project2dfx.yaml` + grupos
   `corona-ztest`/`lens-flare`/`corona-rotation`/`static-shadow-alpha`/`road-reflections` en
   `silentpatch.yaml:268-309,547-573,1385-1390` y `game-corona-distances`/`object-distance` en
   `project2dfx.yaml:1-7,308-314`. `CLASSIC_DEFAULTS` (`GameActivity.java:60-86`) no puede apagarlos
   porque no pasan por `enabled()`. En Adreno/GLES (alpha-test, flush de sprite buffer, profundidades
   1.0, coronas 550 m) son exactamente "sombras que parpadean / formas incorrectas y cosas sueltas".
   Ningún doc previo los lista (D-18/D-21/D-22/D-02 son de `renderer_gles.cpp`; H-A/H-B/H-C quedaron falsificadas).
2. **Estado persistente que re-activa mods sin rebuild (H-3 + H-5).**
   `files/mod-settings.yaml` (`mod_settings.cpp:32-38`, `GameActivity.java:201-206`) conserva las 10 claves
   no cubiertas; `--es args` (`GameActivity.java:210-214`) las puede reactivar por `adb` sin tocar el APK;
   `MA_SHADER_CACHE` (`GameActivity.java:218`) y la keystore estable (`build-apk.sh:155-161`) hacen que
   updates conserven binarios GLES y settings viejos. El `frame_limit` efectivo es 30 (último `--set` gana),
   no 60 como dice el comentario (`GameActivity.java:188-194` vs `:71`). Resultado: el mismo APK dibuja
   distinto entre dos arranques/dispositivos.
3. **Contenido importado sin lista cerrada + mezcla de APIs/toolchain (H-6 + H-4).**
   `import-game.sh:42` mete todo el directorio del PC (incluida basura y restos de mods) en `files/game`;
   la verificación por conteo (`:52-53`) es frágil con symlinks/espacios y la `sha256sum` de toybox.
   Un IMG/GXT a medias o con mods se ve como corrupción generalizada. A la vez, `build-deps.sh:11` (API 29)
   vs preset `android-30` (`CMakePresets.json:47`) vs `javac/d8` (`build-apk.sh:116-120`) vs manifest
   `30/34` (`AndroidManifest.xml:7`) vs `sed` silencioso (`build-apk.sh:124-126`) permiten APKs que compilan
   en checkout "limpio" pero linkean/cargan distinto en el vivo V2244 (API 35, Adreno 619, GLES 3.2).
   Tampoco está en los docs previos.

---

## Notas de alcance

- No se tocó ningún archivo existente; no se ejecutó `adb`, no se reconstruyó el APK, no se instaló nada.
- Todos los comandos fueron de solo lectura con `timeout` (`grep`, `git ls-files`, `git status`, `git diff`, `git check-ignore`).
- Cada diff propuesto indica archivo/función/antes/después y si toca macOS. Los únicos que tocarían macOS
  son H-2.nivel-2 (`host/src/manifest_runtime.cpp:192-202` + `manifest/*.yaml`) y parcialmente H-8
  (`host/CMakeLists.txt` bloque `if(ANDROID)`): se marcan como **evitar** salvo decisión del dueño con Mac
  para compilar el preset `dev`. El resto (scripts, `GameActivity.java`, `.gitignore`, docs) es solo-Android.
