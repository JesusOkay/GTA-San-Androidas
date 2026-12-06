# 02 — Recompilación LIMPIA sin mods: por qué `--manifest` en runtime revienta y plan exacto

Fecha: 2026-12-05. Dispositivo referencia: vivo V2244, Android 15/API 35, Adreno 619, GLES 3.2.
Repo: `/home/jesus/.src/MacAndreas`. Solo lectura en esta auditoría; salida en este archivo nuevo.
Documentos ya cerrados (no se repiten): `docs/shadow-glitch.md`, `docs/d3d9-shared-audit.md`,
`docs/gles-vs-metal.md`, `docs/audit/01-*.md`, `PROGRESS.md:73-123`.

## Resumen (una línea por hallazgo, ordenados por confianza)

1. **H-1 (muy alta): el `.so` hornea los parches en `lift`.** `--manifest <solo-native>` en
   *runtime* no los quita: el binario ya llama a thunks `0xE0000000+site`.
2. **H-2 (muy alta): el crash `0x01561793 sp_coldata_malloc_init` es un thunk sin registrar.**
   El `.so` horneado llama al thunk de silentpatch; el runtime limpio nunca hace
   `register_redirect` para ese site → `guest_fatal REDIRECT` / signal 11.
3. **H-3 (alta): `--set ...=false` (CLASSIC_DEFAULTS) NO deshornea nada.** Solo apaga entradas
   con campo `setting:`; y `byte_patch`/`nop` ni siquiera miran `*on` en runtime.
4. **H-4 (alta): invariante `manifest-build == manifest-run`.** `load_directory` lee TODOS los
   `*.yaml` del dir; si build y runtime difieren, hay thunks huérfanos o parches fantasma.
5. **H-5 (plan): flujo limpio reproducible** `sa-verify → sa-recomp → sa-host/build-apk`,
   con dir de manifest limpio en `/tmp`, copia PC fuera de Git, verificación del `.so`
   y reversión. Sin ejecutar nada en esta sesión.

---

## H-1 — Los `call_redirect`/`byte_patch` se hornean en el lift, no en el arranque

### Original (macOS / vainilla)

En macOS el flujo es el mismo por diseño: `sa-recomp build --manifest <dir>` parchea la
imagen invitada **antes** de levantar IR (`tools/recomp/sa-recomp/lift.cpp:387-394`), y el
host en arranque vuelve a aplicar el runtime manifest sobre la memoria invitada
(`host/src/main.cpp:369-395`). Con el manifest completo en ambos lados, todo concuerda.

### Android hoy

`tools/android/build-game-apk.sh:54` compila el invitado con `--manifest "$REPO/manifest"`
(es decir, **todos** los `manifest/*.yaml`: `native`, `silentpatch`, `widescreen`,
`widescreen-hud/map`, `project2dfx`). El lift (`tools/recomp/sa-recomp/lift.cpp:185-342`,
`apply_manifest`):

- `call_redirect` (`lift.cpp:269-290`): reescribe el `call rel32 / call [mem]` del sitio a
  `0xE8 <rel>` hacia `ma::manifest::redirect_address(e.addr)` (`= 0xE0000000 + site`,
  `runtime/manifest/include/macandreas/manifest.hpp:14-16`). El IR levantado ya contiene la
  llamada al thunk. **No hay consulta de settings aquí**: `LiftOptions` no tiene settings.
- `imm_redirect` / `operand_slot` (`lift.cpp:292-327`): igual, reescritura horneada.
- `byte_patch` / `nop` (`lift.cpp:328-336`): `image.patch(e.addr, bytes)` directo, incondicional.
- `mid_hook` (`lift.cpp:253-268`): el sitio se vuelve cabeza de traza
  (`sub_<addr>_body` + `__ma_mid_hook` con `resume:`, cf. `ROADMAP.md:1142-1151`).

O sea: `libgta_sa_native.so` lleva dentro llamadas a thunks `0xE...` y bytes parcheados.
Pasar otro `--manifest` al arrancar **no recompila nada**; solo cambia qué registra el host.

### Síntoma esperado

Quitar yamls del `--manifest` de runtime (o filtrar por `--set`) deja el renderizado
casi igual —los glitches "de sombras y cosas sueltas" persisten— y además puede crashear
(H-2). Es exactamente lo observado en `PROGRESS.md:81-86,101`.

### Falsificador barato (sin rebuild, solo lectura + logcat ya capturado)

```sh
# En cualquier log existente (p. ej. /tmp/opencode/round2-gameplay.log):
timeout 30 grep -c '\[MANIFEST\].*\[off\]' /tmp/opencode/round2-gameplay.log
timeout 30 grep '\[MANIFEST\]' /tmp/opencode/round2-gameplay.log | head -5
timeout 30 grep -E 'REDIRECT|CRASH|MA_BLOCKER|signal 11' /tmp/opencode/round2-gameplay.log | head
```

72 líneas `[MANIFEST] ... [off]` + glitches persistentes = los efectos con `setting:` están
off pero lo horneado sin `setting:` sigue activo. Cero `REDIRECT` con manifest completo =
invariante H-4 cumplida en la build actual.

### Diff mínimo (orientativo; NO aplicar en esta sesión)

Ninguno en código: el fix es **de artefacto** (recompilar con otro `--manifest`, ver H-5).
No toca macOS. No editar `lift.cpp`, `manifest_runtime.cpp`, `GameActivity.java`.

---

## H-2 — Por qué `--manifest` con solo `native.yaml` crashea en `0x01561793`

### Original (vainilla)

`0x01561793` es un `call` dentro de `CColModel::AllocateData` (movido por DRM a
`0x1561730`; `manifest/silentpatch.yaml:87-92`, grupo `collision-data-init`). En vainilla
hace `malloc` de `CColData` sin limpiar flags ni el contador de malla de sombra.

### Android hoy

- Build actual: el lift reescribió ese `call` al thunk `0xE0000000+0x01561793` y compiló la
  traza así. El nativo `sp_coldata_malloc_init`
  (`host/src/native/silentpatch.cpp:88-102`) limpia `col+0x07`, `col+0x20..0x2c` y vuelve
  vía `redirect_original()` (`host/src/dispatch.cpp:212-215`).
- Runtime limpio (solo `native.yaml`): `apply_runtime_manifest`
  (`host/src/manifest_runtime.cpp:55-209`) jamás ve la entrada de silentpatch, luego jamás
  llama a `register_redirect(0x01561793, ...)` (`host/src/dispatch.cpp:205-208`). Pero la
  traza horneada **sí** salta al thunk.
- Thunk sin registro (`host/src/dispatch.cpp:179-184`, `redirect_trace`): `g_redirects`
  no contiene el site → `guest_fatal(s, "REDIRECT", site)` (`dispatch.cpp:236-242`,
  `_Exit(4)` + backtrace). Según por qué camino llegue (traza compilada vs `force_interpret`
  / `interp_has_native`, `dispatch.cpp:272-279,346-363`), en el log del teléfono se vio
  como `[CRASH] signal 11` en `0x01561793` (`PROGRESS.md:81-84`). La dirección del crash
  **es el site**, no el thunk: firma típica de "el `.so` llama a donde el runtime no registró".

### Síntoma esperado

Arranque con manifest de runtime ⊂ manifest de build → muerte temprana en la primera
traza horneada que toque un thunk no registrado (aquí, alocación de `CColData` al streamear
colisiones). Con el manifest completo no hay crash (los 264 draws con `st=1` del log real
prueban que el juego corre).

### Falsificador barato

```sh
timeout 30 grep -n '01561793\|REDIRECT\|sp_coldata' /tmp/opencode/round2-gameplay.log | head
timeout 30 rg -n 'sp_coldata_malloc_init|collision-data-init' /home/jesus/.src/MacAndreas/manifest/silentpatch.yaml
timeout 60 rg -n 'redirect_trace|guest_fatal|REDIRECT' /home/jesus/.src/MacAndreas/host/src/dispatch.cpp
```

Si el crash coincide con el primer `CColModel::AllocateData` tras quitar silentpatch del
runtime, H-2 queda confirmada sin recompilar nada. Test Linux existente que cubre el
mecanismo (no el crash en teléfono): `tests/manifest/test_manifest.cpp:149-175`
(`call_redirect` fuera de límite / no-call se rechaza en `check`).

### Diff mínimo

Ninguno en código. El fix es H-5 (build y runtime con el **mismo** manifest limpio).
No toca macOS.

---

## H-3 — `CLASSIC_DEFAULTS` / `--set` solo apaga lo que tiene `setting:` (y ni siquiera todo)

### Original (macOS / vainilla)

`host/src/manifest_runtime.cpp:17-29` (`enabled(e)`): sin campo `setting:` → siempre `true`.
Con `setting:` booleano → `mod_settings().flag(...)`. El esquema vive en
`mods/settings.yaml:1-287`.

### Android hoy

`GameActivity.java:60-86` (`CLASSIC_DEFAULTS`, 25 `--set`) + `GameActivity.java:187-196`
(`frame_limit=60` y `skip_logos=true` primero, luego los CLASSIC; el último `--set` gana:
`frame_limit=30` efectivo) + `--manifest files/macandreas/manifest`
(`GameActivity.java:197-200`, copiado del APK en cada arranque, `GameActivity.java:153-175`).

Qué apaga de verdad cada `--set=false` (rama `*on == false` en
`host/src/manifest_runtime.cpp:55-209`):

| kind | off ⇒ | cita |
|---|---|---|
| `func_replace` con `setting:` | no registra traza (vainilla) | `manifest_runtime.cpp:74-77` |
| `call_redirect` con `setting:` | reescribe el `call` al thunk igual, pero `register_redirect(site, orig, nullptr)` → `redirect_trace` salta al original (`dispatch.cpp:185-188`) | `manifest_runtime.cpp:96-105` |
| `mid_hook` con `setting:` | no registra (vainilla) | `manifest_runtime.cpp:114-117` |
| `operand/data_slot`, `vtable/imm_redirect`, `data_poke` con `setting:` | valor original / sin poke | `manifest_runtime.cpp:123-191` |
| **`byte_patch` / `nop`** | **SE APLICA SIEMPRE** (`memcpy` sin mirar `*on`) | `manifest_runtime.cpp:192-197` |
| **cualquier entrada sin `setting:`** | **siempre activa** | `manifest_runtime.cpp:17-20` |

Y `manifest/native.yaml:1-154` está lleno de entradas **sin** `setting:` que por tanto
siguen activas con todo en `off`: `data_poke` de modo de vídeo (`native.yaml:8-33`),
aumento de pools (`native.yaml:79-127`, seis `byte_patch`: nodos, dummies, edificios,
lista alfa, `ms_memoryAvailable` a 512 MB), `call_redirect` de joypad
(`native.yaml:128-133`), trainer (`native.yaml:135-148`), `func_replace`
`ma_toggle_shadow_edge` (`native.yaml:149-154`, índice hash del borde de sombra de stencil),
`crt-math` (`native.yaml:65-78`), `mid_hook` limitador `sp_frame_pacing`
(`native.yaml:57-63`, sin `setting:`; el nativo lee `silentpatch.frame_limit` por su cuenta).
Solo `ma_skip_logo_splash` tiene `setting: native.skip_logos` (`native.yaml:156-162`).
En `mods/silentpatch/triage.yaml:920,984` hay más `call_redirect` incondicionales
(colisiones, timers). El `enabled()` del trainer (`host/src/native/trainer.cpp:211,466-485`)
sí mira `trainer.enabled`, pero el **hook** sigue instalado y pagando la indirección.

### Síntoma esperado

Exacto al parte: "sombras que parpadean / formas incorrectas y cosas sueltas" que sobreviven
a 72 `[MANIFEST] ... [off]`. Candidatos horneados que tocan sombras/streaming y ningún
`--set` puede quitar: `sp_coldata_malloc_init/new_init` (flags + `shadow mesh` a cero),
`ma_toggle_shadow_edge` (hash-index del contorno stencil), pools/presupuesto de streaming
(cambian qué se ve / cuándo se degrada a LOD), `byte_patch` varios.

### Falsificador barato

```sh
timeout 30 rg -n 'setting:' /home/jesus/.src/MacAndreas/manifest/native.yaml | head
timeout 30 rg -cn 'kind: byte_patch|kind: nop' /home/jesus/.src/MacAndreas/manifest/*.yaml
timeout 30 grep -c '\[MANIFEST\]' /tmp/opencode/round2-gameplay.log
timeout 120 ctest --preset linux-dev -R manifest --output-on-failure 2>&1 | tail -5
```

Muchos `byte_patch` sin `setting:` + glitches con todo `[off]` = H-3 confirmada.
(`ctest -N` primero para no lanzar nada pesado; los comandos de arriba son solo lectura.)

### Diff mínimo

Ninguno en código existente. El fix es recompilar sin esas entradas (H-5), no añadir
`setting:` a ciegas (eso **sí** tocaría macOS/shared y está prohibido aquí).

---

## H-4 — Invariante: el dir de manifest de build y el de runtime deben ser el MISMO conjunto

### Dónde está atado

- Formato: `load_directory` lee **todos** los `*.yaml`/`*.yml` del directorio, ordenados
  (`runtime/manifest/src/manifest.cpp:446-478`). No hay lista de inclusión/exclusión.
- Build: `--manifest "$REPO/manifest"` fijo en `tools/android/build-game-apk.sh:54`.
- APK: `android/build-apk.sh:83-87` copia `"$REPO"/manifest/*.yaml` a
  `assets/macandreas/manifest/`; `android/build-apk.sh:105-111` exige además
  `DT_NEEDED libma_host.so` en el `.so` del juego (relink con `sa-recomp link --host-lib`).
- Runtime: `GameActivity.java:196-200` pasa ese dir extraído como `--manifest`;
  `host/src/main.cpp:369-395` lo carga y registra, imprimiendo el resumen
  `manifest: {} replacements, {} redirects, {} hooks, ... {} switched off`.
- Overlap check: `runtime/manifest/src/manifest.cpp:480-499` (dos entradas sobre el mismo
  rango se denuncian en `check`, tanto en lift `lift.cpp:245-247` como en runtime
  `main.cpp:377-385`).

### Consecuencias (tabla de compatibilidad)

| build \ run | mismo dir | run ⊂ build (quitar yamls) | run ⊃ build (añadir yamls) |
|---|---|---|---|
| `call/mid/func` | OK | **thunk huérfano → H-2** | registro huérfano (casi inocuo en trazas compiladas; DIVERGE en trazas interpretadas/`--interpret-over`) |
| `byte_patch/nop` | OK | guest-mem vainilla pero **código horneado parcheado** (peor de los dos mundos) | guest-mem parcheada pero código horneado vainilla (diverge en interpretadas) |

### Falsificador barato

Comparar los dos resúmenes (los dos existen en logs/build):

```sh
timeout 30 grep -h 'sa-recomp:.*manifest\|manifest patches\|manifest:' /tmp/opencode/*.log | head
timeout 30 grep -h 'sa-host: manifest:' /tmp/opencode/*.log | head
```

`lift: N patches` (de `lift_program`, `lift.cpp:387-394`) debe cuadrar con
`replaced+redirected+hooked+slotted+poked+lift_time+disabled` del arranque; si no,
los dirs difieren.

### Diff mínimo

Ninguno en código. Procedimiento en H-5 (usar un **directorio limpio** para las DOS puntas).

---

## H-5 — Plan EXACTO de recompilación limpia (sin ejecutar nada en esta sesión)

Objetivo: `libgta_sa_native.so` que **no hornee** ningún redirect/hook/byte_patch de
`silentpatch|widescreen|project2dfx|trainer`, manteniendo
`sa-verify → sa-recomp → sa-host` y la copia PC 1.0 US del usuario **fuera de Git**.

### H-5.1 Qué "limpio" significa aquí (tres niveles, de menor a mayor riesgo)

- **Nivel A (recomendado): `native.yaml` íntegro.** Conserva lo necesario para arrancar y
  lo específico del port: modos de vídeo (`native.yaml:8-33`), `cdstream-tso`
  (`native.yaml:36-56`), `frame-limiter` (`native.yaml:57-63`), `crt-math`
  (`native.yaml:65-78`), pools/streaming (`native.yaml:79-127`), joypad
  (`native.yaml:128-133`), stencil `ma_toggle_shadow_edge` (`native.yaml:149-154`),
  `skip_logos` (`native.yaml:156-162`). Sigue horneando joypad/trainer/pools, pero elimina
  de raíz silentpatch/widescreen/project2dfx. Si las sombras se curan en A, el culpable
  estaba en esos tres.
- **Nivel B (experimento): `native.yaml` menos grupo `trainer`.** Quitar las dos entradas
  `call_redirect` `tr_process`/`tr_draw` (`native.yaml:135-148`). Ojo: `trainer.enabled=false`
  ya lo silencia en runtime (`trainer.cpp:211`); B solo elimina la indirección horneada.
- **Nivel C (no recomendado de entrada): mínimo de arranque.** Recortar además pools y
  pokes de vídeo. Riesgo de `CPools` nulos / modos no ofrecidos; solo si A/B apuntan a pools.

Tres causas probables de lo RESTANTE, mapeadas a niveles (ver § Cierre): sombras →
silentpatch `collision-data-init` + `ma_toggle_shadow_edge` (A lo decide);
"cosas sueltas" → pools/streaming/alpha-list `byte_patch` (C lo decide);
indirecciones residuales → trainer/joypad (B lo decide).

### H-5.2 Pre-requisitos y variables (los mismos del flujo bueno conocido)

```sh
# Toolchain y sysroot (cf. tools/android/build-game-apk.sh:30-33, android/build-apk.sh:9-13):
export ANDROID_NDK_ROOT="${ANDROID_NDK_ROOT:-$HOME/Android/Sdk/ndk/29.0.14206865}"
export ANDROID_NDK_SYSROOT="$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/sysroot"
export MACANDREAS_REMILL_PREFIX="${MACANDREAS_REMILL_PREFIX:-$REPO/.cache/remill}"
export ANDROID_SDK_ROOT="${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}"
# Claves: NDK 29, build-tools 34.0.0, compileSdk 34, minSdk/API 30 (API>=30 exige AImageDecoder,
# android/build-apk.sh:30-33). Dispositivo API 35 la instala igual.
```

- `REPO=/home/jesus/.src/MacAndreas` (git limpio salvo el trabajo SIN COMMIT actual:
  comprobar `git status --short` antes y después; el plan NO toca el árbol salvo backups fuera de Git).
- Copia PC 1.0 US del usuario: **directorio privado fuera del repo**, p. ej. `~/games/gta-sa-pc/`
  con `gta_sa.exe` dentro. Nunca dentro de `REPO/` (`.gitignore:1,18-29` ignora `/gamefiles/`,
  `*.exe`, `out/`, `build/`, `*.so`; la regla de `build-game-apk.sh:8-9` lo exige también).
- Artefactos intermedios ya necesarios: preset `build/linux-dev` con `sa-verify`,
  `sa-recomp`, `guest_intrinsics.bc` (`build-game-apk.sh:33-38,56`); preset
  `build/android-arm64` con `libma_host.so` (`build-game-apk.sh:40-44`); `analysis/sa-1.0us/`
  (meta/functions/jumptables). Si `build/linux-dev` no existe: `cmake --preset linux-dev &&
  cmake --build --preset linux-dev` primero (una vez).

### H-5.3 Secuencia exacta (copiar/pegar por el ejecutor; todos con `timeout`)

```sh
REPO=/home/jesus/.src/MacAndreas
GAME_DIR="$HOME/games/gta-sa-pc"          # gta_sa.exe del usuario, FUERA del repo
OUT="$REPO/out/android-game-clean"        # git-ignorado (.gitignore:4)
CLEAN_MANIFEST=/tmp/maclean-manifest      # dir limpio, FUERA del repo
JOBS="$(nproc)"; API=30
DESK="$REPO/build/linux-dev"

# 0. Higiene: el trabajo sin commit no se toca; el manifest del repo no se toca.
timeout 60 git -C "$REPO" status --short | head -20
timeout 60 git -C "$REPO" stash list | head

# 1. sa-verify (cadena sa-verify -> sa-recomp -> sa-host; lift comprueba el sha
#    contra analysis/sa-1.0us, lift.cpp:361-364):
timeout 300 "$DESK/tools/pe-inspect/sa-verify" "$(find "$GAME_DIR" -maxdepth 1 -iname gta_sa.exe | head -1)"

# 2. Directorio limpio NIVEL A (solo lectura del repo, escritura solo en /tmp):
rm -rf "$CLEAN_MANIFEST" && mkdir -p "$CLEAN_MANIFEST"
cp "$REPO/manifest/native.yaml" "$CLEAN_MANIFEST/native.yaml"
ls "$CLEAN_MANIFEST"   # debe listar SOLO native.yaml
# (Nivel B: copiar y borrar con awk SOLO en /tmp el bloque group: trainer.)
# (El esquema mods/settings.yaml se sigue pasando al host; las claves sin entradas
#  quedan inertes: main.cpp:356-368.)

# 3. Host Android (libma_host.so del preset android-arm64):
timeout 600 "$REPO/tools/android/build-deps.sh" --api "$API"
timeout 600 cmake --preset android-arm64 -DMACANDREAS_REMILL_PREFIX="$MACANDREAS_REMILL_PREFIX"
timeout 900 cmake --build --preset android-arm64
HOST_LIB="$REPO/build/android-arm64/host/libma_host.so"
ls -la "$HOST_LIB"

# 4. Recompilar el invitado contra el manifest LIMPIO (mismos flags que el flujo bueno
#    build-game-apk.sh:51-57, cambiando SOLO --manifest y --out):
mkdir -p "$OUT"
timeout 3600 "$DESK/tools/recomp/sa-recomp/sa-recomp" build \
  --target android-aarch64 --android-api "$API" --android-sysroot "$ANDROID_NDK_SYSROOT" \
  --host-lib "$HOST_LIB" --interpret-over 2000000 \
  --exe "$(find "$GAME_DIR" -maxdepth 1 -iname gta_sa.exe | head -1)" \
  --analysis "$REPO/analysis/sa-1.0us" --manifest "$CLEAN_MANIFEST" \
  --runtime "$DESK/runtime/recomp/guest_intrinsics.bc" \
  --out "$OUT" --jobs "$JOBS"
GAME_LIB="$OUT/libgta_sa_native.so"; ls -la "$GAME_LIB"

# 5. Empaquetar. ATENCIÓN al invariante H-4: android/build-apk.sh:83-87 copia
#    SIEMPRE "$REPO"/manifest/*.yaml a assets. Para que build==run, el APK limpio debe
#    llevar SOLO native.yaml en assets. Como NO se puede editar el script en esta
#    auditoría, el ejecutor tiene DOS opciones (elegir una y documentarla):
#  (a) temporal y reversible: backup de manifest/*.yaml fuera del repo, dejar solo
#      native.yaml, correr el paso 6, restaurar y verificar con git status; o
#  (b) nuevo script tools/android/build-clean-game-apk.sh (archivo NUEVO, permitido a
#      futuro) que parametrize --manifest y el staging de assets.
#  Con (a):
BACKUP=/tmp/manifest-backup-$(date +%Y%m%d-%H%M%S); mkdir -p "$BACKUP"
cp "$REPO"/manifest/*.yaml "$BACKUP"/ && ls "$BACKUP"
# mover temporalmente los no-native FUERA del repo (no borrar):
mkdir -p /tmp/manifest-hold && mv "$REPO"/manifest/silentpatch.yaml \
  "$REPO"/manifest/widescreen*.yaml "$REPO"/manifest/project2dfx.yaml /tmp/manifest-hold/
ls "$REPO"/manifest   # solo native.yaml

# 6. APK personal limpio (mismas entradas que build-game-apk.sh:59-63):
timeout 900 env MA_ANDROID_HOST_LIB="$HOST_LIB" MA_ANDROID_GAME_LIB="$GAME_LIB" \
  ANDROID_API="$API" "$REPO/android/build-apk.sh"
# El script ya verifica: tests host, ELF, DT_NEEDED libma_host.so (build-apk.sh:105-111),
# apksigner con keystore persistente .cache/ (build-apk.sh:152-164, git-ignorado).
APK="$REPO/android/build/MacAndreas-android.apk"
cp "$APK" "$OUT/MacAndreas-clean.apk"; ls -la "$OUT/MacAndreas-clean.apk"

# 7. Restaurar el manifest del repo INMEDIATAMENTE (opción a):
mv /tmp/manifest-hold/*.yaml "$REPO"/manifest/ && ls "$REPO"/manifest
timeout 60 git -C "$REPO" status --short | head -20   # debe mostrar SOLO el trabajo previo
# diff de $BACKUP vs restaurado como prueba:
diff -r "$BACKUP" "$REPO/manifest" && echo MANIFEST_RESTORED_OK
```

Salida esperada del paso 6: `BUILD_OK .../MacAndreas-android.apk` (y el ELF del `.so`
limpio pasa `--elf` + `NEEDED libma_host.so`).

### H-5.4 Verificar que el `.so` nuevo NO contiene los hooks (solo lectura)

```sh
SO="$OUT/libgta_sa_native.so"
READELF=llvm-readelf
timeout 60 $READELF -d "$SO" | grep -E 'NEEDED.*libma_host'   # exigido por build-apk.sh:109
timeout 60 $READELF --dyn-syms "$SO" | grep -cE 'sp_|tr_|ws_|p2dfx_' || true
# Esperado limpio (nivel A): 0 símbolos silentpatch/widescreen/project2dfx/trainer.
# Referencia sucia (build actual): ese conteo es >> 0.
timeout 60 llvm-nm -D "$SO" 2>/dev/null | grep -ciE 'coldata|escalator|trainer|widescreen|project2dfx' || true
timeout 60 strings -a "$SO" | grep -ciE 'sp_coldata|tr_process|widescreen|project2dfx' || true
# Trazabilidad lift: el log del paso 4 debe decir "manifest: N patches" con N == entradas
# de native.yaml (unas ~25) y NO las ~miles de los otros yamls:
timeout 30 rg -c '^- addr' "$CLEAN_MANIFEST/native.yaml"
```

Criterio de aceptación: `NEEDED libma_host.so` presente, conteos de `sp_/tr_/ws_/p2dfx_`
a cero (nivel A conserva `ma_*`, `tr_*` solo si nivel A mantiene trainer —ver nota—),
y `sa-host: manifest:` del primer arranque limpio cuadrando con H-4.

> Nota de precisión: el nivel A conserva `native.yaml` íntegro, luego `tr_process` /
> `tr_draw` y `ma_toggle_shadow_edge` **sí** aparecerán en el `.so` limpio-A (es lo
> buscado: A solo expulsa silentpatch/widescreen/project2dfx). El nivel B los elimina.
> Documentar qué nivel se construyó en el nombre del artefacto (`*-cleanA.so`).

### H-5.5 Instalar, probar con UNA sola corrida y revertir

```sh
# Instalar SIN borrar datos (la key .cache/ persiste: build-apk.sh:152-160):
timeout 120 adb install -r --no-incremental "$OUT/MacAndreas-clean.apk"
# La copia del juego en el teléfono NO se reimporta (files/game intacto).
# Corrida única de decisión (misma escena que round2: entrar en partida con keys):
timeout 300 adb logcat -c
timeout 300 adb shell am start -n org.macandreas.android/.GameActivity \
  --es args "--keys 90:return,180:return,270:return --capture-frames 1785,1786,1787,2085,2086,2087 --exit-after-frames 2100"
# Recoger veredicto (UNA sola ventana de log):
timeout 120 adb logcat -d -s MacAndreas:V | grep -E 'MA_GAME|MANIFEST|CRASH|REDIRECT|BLOCKER|framebuffer|shader failed|fps' | tail -40
```

Criterio go/no-go: sin `CRASH`/`REDIRECT`/`MA_BLOCKER`, `sa-host: manifest:` con el conteo
limpio, y comparación de los 6 fotogramas contra `round2-gameplay.log` (mismos frames).

Reversión (el plan falla-safe):

```sh
# 1. Reinstalar el APK anterior (guardar ANTES el actual bueno):
cp "$REPO/android/build/MacAndreas-android.apk" /tmp/MacAndreas-prev.apk  # antes del paso 6
timeout 120 adb install -r --no-incremental /tmp/MacAndreas-prev.apk
# 2. Repo: si se usó la opción (a), el manifest ya se restauró en 5.7; verificar:
diff -r "$BACKUP" "$REPO/manifest" && echo MANIFEST_RESTORED_OK
timeout 60 git -C "$REPO" status --short | head -20
# 3. El .so sucio original NO se conserva dentro del repo (out/ es git-ignorado);
#    si hizo falta, se reconstruye con el flujo estándar build-game-apk.sh:11-63.
```

Nada de lo anterior mete la copia PC en Git: el juego vive en `$GAME_DIR` y
`files/game` del teléfono; el repo solo ve `gta_sa.exe` por `--exe`/`--game` de paso.

---

## Cierre — las 3 causas más probables de los glitches RESTANTES y cómo distinguirlas con UNA sola corrida

Ordenadas por confianza **dentro del tema de esta auditoría** (flujo limpio; el backend
GLES queda para `docs/audit/*`):

1. **Parches horneados de silentpatch que tocan datos de sombra/colisión (muy alta).**
   `collision-data-init` (`silentpatch.yaml:87-99`, `silentpatch.cpp:88-112`) + hash-index
   de bordes stencil (`native.yaml:149-154`, `ma_toggle_shadow_edge`). Ningún `--set`
   los quita (H-3); el runtime-limpio crashea en vez de curar (H-2). *Síntoma esperado:*
   sombras con formas incorrectas/parpadeo ligado a allocs de `CColData`, no a clears
   (H-A/H-B/H-C ya falsificadas).
2. **`byte_patch` de pools/streaming/alpha-list horneados (alta).**
   `native.yaml:79-127` (nodos/dummies/edificios/lista alfa/`ms_memoryAvailable`).
   Ni `--set` (H-3, `manifest_runtime.cpp:192-197` no mira `*on`) ni manifest-runtime los
   quitan; cambian lifetimes y degradación a LOD → "cosas sueltas". El nivel C los decide.
3. **Indirección residual trainer/joypad + `sp_frame_pacing` (media).**
   `native.yaml:128-148,57-63` siempre instalados; funcionalmente casi-vanilla con todo
   en `off` (`trainer.cpp:211,466-485`, `dispatch.cpp:185-188`), pero el código horneado
   difiere del vainilla (thunk → original) y el limitador altera el *timing* de presentación
   (puede leerse como "parpadeo"). El nivel B lo decide.

**UNA sola corrida que las distingue** (tras construir el `.so` limpio-A según H-5.3):

- Misma escena/semilla que `round2-gameplay.log`, mismos 6 frames
  (`1785-1787`, `2085-2087`), manifest limpio-A en build Y run, `frame_limit=30`,
  `shadow_distance=1` (los CLASSIC): `adb logcat` filtrado por
  `MA_GAME|MANIFEST|CRASH|REDIRECT|fps` + diff visual de los 6 PNG.
- **Si las sombras se estabilizan con A** → causa 1 (mods horneados),_AREA cerrada sin
  tocar GLES; seguir con B/C para aislar trainer vs pools.
- **Si TODO sigue igual con A** → causa fuera de manifests (backend GLES: estado,
  anillo, D-02/H-1 ya aplicados); no insistir con manifests.
- **Si aparecen "cosas sueltas" nuevas pero sombras OK** → causa 2 (pools): el vainilla
  sin pools ampliados hace `CBuilding/C Dummy::operator new → null` en escenas densas
  (`native.yaml:86-106` notes); entonces A necesita el sub-nivel "A+pools".

Huella de falsificación en el propio log limpio: `sa-host: manifest:` debe mostrar
`disabled: 0` (casi nada con `setting:` salvo `skip_logos`) y el conteo total igual al
número de entradas de `native.yaml`; cualquier `[off]` restante delata que el APK llevó
assets del manifest completo (fallo del paso H-5.3.5, no del juego).
