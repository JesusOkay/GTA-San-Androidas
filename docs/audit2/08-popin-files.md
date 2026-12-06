# Pop-in / LOD tardío como «cosas sueltas»: F1/F2/F3 de files-memory

Fecha: 2026-12-05. Rol: subagente de investigación (solo lectura, sin edición de existentes).
Repo: `/home/jesus/.src/MacAndreas` (port MacAndreas → Android ARM64; TODO el trabajo sin commit; se respeta).
Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2, páginas 4 KiB.
Backend bueno conocido: `host/src/gfx/renderer_metal.mm` (macOS/Metal).
Backend nuevo: `host/src/gfx/renderer_gles.cpp` (Android).
Capa compartida: `host/src/gfx/d3d9.cpp`, `ff.cpp`/`ff.hpp`, `host/src/win32/files.cpp`, `host/src/win32/paths.cpp`, `host/src/guest_memory.cpp`, `host/src/win32/kernel32.cpp`, `host/src/win32/sync.cpp`, `host/src/native/silentpatch.cpp`.

Idioma: español. Este es el archivo de salida único: `docs/audit2/08-popin-files.md`.
Tema asignado: `docs/audit/09-files-memory.md` F1/F2/F3 (`resolve_case()` sin caché, `MapViewOfFile` sin liberar, `pread` síncrono en CdStream).

Restricciones respetadas: NO se ha editado ningún archivo existente, NO se ha ejecutado `adb`, NO se ha reiniciado la app, NO se ha reconstruido el APK, NO se ha instalado nada, NO se ha tocado hardware, NO se ha delegado. Solo lectura (`read`, `grep`, `glob`, `shell` con `timeout`) + creación de este archivo.

Documentos previos leídos y NO repetidos: `docs/shadow-glitch.md` (H1–H5), `docs/d3d9-shared-audit.md` (H-A/H-B/H-C + H-D), `docs/gles-vs-metal.md` (D-01..D-23), `docs/audit/01-state-cache.md` … `docs/audit/20-diff-review.md` (en particular `09-files-memory.md` F1..F7, que es el punto de partida y aquí solo se convierte en falsificador ejecutable + diff mínimo).

Estado actual asumido como dado (no re-analizado):
- `android/app/src/main/java/org/macandreas/android/GameActivity.java:60-86` (`CLASSIC_DEFAULTS`; ~72 entradas `[MANIFEST] … [off]`): mods desactivados por defecto; los parches del manifiesto siguen horneados en `libgta_sa_native.so`.
- Solo `renderer_gles.cpp`: D-18 (`glColorMask(ALL)` antes del reset de `State{}` tras `draw_light_pools`), D-21 `glDisable(GL_DITHER)`, D-22 `MIRRORONCE→GL_CLAMP_TO_EDGE`, D-02 cero-inicialización de TODOS los niveles con `GL_EXT_clear_texture`, H-1/17 cero-inicialización TAMBIÉN de `GL_DEPTH24_STENCIL8` con `GL_DEPTH_STENCIL`/`GL_UNSIGNED_INT_24_8`, R-01 `Ring::wait_for` drena todos los fences del lap anterior, R-02 anillo de índices 8→32 MB, R-03 `glFinish()` si expira un fence, `debug_callback` que siempre registra `GL_DEBUG_TYPE_ERROR`.
- Solo rama `Lang::glsl` de `ff.cpp` (`guarded_pow` anti `pow(0,0)→NaN` en especular FF y falloff spot; MSL byte-idéntico, test `gfx.pow_guard`); contador `[GLES] dsy shader` en `renderer_gles.cpp`.
- Revertido `GL_DEPTH32F_STENCIL8→GL_DEPTH24_STENCIL8` (no mejoró sombras, doblaba ancho de banda).
- Falsificado con evidencia real (no re-proponer): H-A/H-B/H-C (246 INCR/`cull=3` y 249 DECR/`cull=2`, 0 `shader failed` / `framebuffer incomplete`, ningún clear de stencil con `depth=0`); G-01 (`dFdy` con signo invertido: 0 programas `dsy` en partida real); centinela magenta negativo en partida real; fallback `glBufferSubData` 1.8–2.0 fps inviable y retirado; «no vertex buffer bound» 0 apariciones; 0 errores GL / 0 crashes / 0 `MA_BLOCKER` en la última corrida.

Evidencia de hardware usada (solo lectura):
- `/tmp/opencode/round2-gameplay.log` (8763 líneas) = PARTIDA REAL: 74 programas, 264 draws con `st=1`, 12–25 fps en juego (59.6 fps en menú), 6 capturas en frames 1785–1787 y 2085–2087. Ver §4 para conteos exactos.
- `/tmp/opencode/round2-verify.log` (menú, 60 fps, 4 programas), `/tmp/opencode/fixes-verify.log`, `/tmp/opencode/final-verify.log` (referencia de menú/arranque; no aportan streaming).

---

## 0. Qué NO es este informe (para no repetir trabajo cerrado)

- H-A (falta pasada DECR), H-B (DECR descartada en silencio por `shader failed`/`framebuffer incomplete`), H-C (stencil rancio por clear con `depth=0`): **falsificadas**. En `round2-gameplay.log` hay `129× F(1,7,1,f8) B(1,7,1,f8) cull=3` (INCR frontal) + `129× … cull=2` (DECR espalda) + `6× cull=1`, 0 `shader failed`, 0 `framebuffer incomplete`, 12 `[CLEAR]` todas con `depth=1` cuando `flags` lleva bit stencil o con `flags=1` (solo color) cuando `depth=0`. El stream stencil está balanceado; el parpadeo restante NO es conteo stencil. No se propone ningún diff stencil.
- G-01 (`dFdy`), D-18/D-21/D-22/D-02/H-1/17/R-01/R-02/R-03, `guarded_pow`, centinela magenta, `glBufferSubData`: ya aplicados o descartados. No se tocan.
- F4 (`narrow()`→`'?'`), F5 (`VirtualAlloc(addr!=0)` finge éxito), F6 (colisiones de case en `tools/android/import-game.sh:40-58`), F7 (`GetDiskFreeSpaceA`/`GetDriveTypeA`/entorno): bugs reales pero con síntoma estable (un asset siempre ausente / saves), no parpadeo. Se citan solo para separar «estable» de «transitorio» en la tabla de decisión (§4).

Lo que queda por explicar: **sombras que parpadean / formas incorrectas + «cosas sueltas» (artefactos dispersos) con estados depth/stencil perfectos y stencil balanceado**. Hipótesis de esta capa: no es el dibujo de la sombra, es que **el caster / oclusor / LOD llega una frame tarde (pop-in) o no llega nunca (arena agotada)**. La sombra blob/estática de un caster ausente parpadea por ausencia, no por stencil.

Convenciones de cita: `paths:<n>` = `host/src/win32/paths.cpp`, `files:<n>` = `host/src/win32/files.cpp`, `gmem:<n>` = `host/src/guest_memory.cpp`, `ghpp:<n>` = `host/src/guest_memory.hpp`, `k32:<n>` = `host/src/win32/kernel32.cpp`, `sync:<n>` = `host/src/win32/sync.cpp`, `sp:<n>` = `host/src/native/silentpatch.cpp`.

---

## 1. F1 — `resolve_case()` sin caché + `FindFirstFileA` escanea el directorio entero (CONFIDENCIA: alta como bug, media-alta como causa del parpadeo restante)

### Original (macOS / vainilla)

- `resolve_case()` (`paths:108-134`): intenta `exact = current / part` + `exists()` (`paths:113-116`). En APFS normalmente **insensible a mayúsculas** el fast-path acierta; coste ≈ 1–2 `stat` por `CreateFile`.
- `FindFirstFileA` (`files:561-584`) + `wildcard_match()` (`paths:164-190`) existe igual en macOS, pero las sesiones citadas son cortas (menú/arranque) y el FS no penaliza.
- En PC/vainilla (NTFS, insensible a case) el coste es igualmente despreciable.

### Android hoy

- Mismo código compartido, distinto FS: `tools/android/import-game.sh:41-42` (`tar -C … -cf - . | exec-in … tar -x`) preserva el case mixto de Windows (`MODELS/GTA3.IMG`, `models/gta3.img`, `DATA/MAPS/…`) sobre f2fs/ext4 **sensible a mayúsculas**.
- Cada `CreateFile` con case distinto al almacenado falla el `exists()` y cae al bucle `directory_iterator` + `iequals()` por componente (`paths:119-125`). Cada `FindFirstFileA` itera **todo** el directorio (`files:571-575`) con `wildcard_match()` por entrada.
- **Sin caché**: cada `CreateFile`/`FindFirst` repite el escaneo. Símbolos: `host_path_for()` (`paths:153-162`), `resolve_case()` (`paths:108-134`), `create_file()` (`files:107-150`), `FindFirstFileA`/`FindNextFileA` (`files:561-595`).
- Agravante Android: el hilo que paga el stall es el de streaming (CdStream `0x00406560`, `manifest/native.yaml:36-41`, creado en `sync:243-279` como `PTHREAD_CREATE_DETACHED` con 64 MiB de pila host `sync:33,265`). Decenas de ms en `open()` → `CStreaming` no tiene el DFF/TXD a tiempo para este frame.

### Síntoma esperado

- **Transitorio, dependiente de cámara/velocidad**: modelos/texturas en LOD bajo un frame, oclusores que aparecen una frame tarde, **sombras blob/estáticas ausentes un frame porque el caster aún no ha llegado** → se percibe como «la sombra parpadea» aunque el stencil esté balanceado. Intermitente; parado no glitchea, conduciendo rápido o girando 360° sí. Encaja con «ya casi lo tienes».
- Estable NO: si el asset falta siempre (misma esquina, misma misión), no es F1 (ver F2/F4/F6).

### Falsificador barato (una sola corrida de 2–3 min, solo logcat existente + `grep`, sin hardware nuevo)

La trampa que invalida el conteo ingenuo: en `round2-gameplay.log` hay **1840 `[FILE] open`** (`files:147`), pero **1368 son `AUDIO\STREAMS\CUTSCENE` + 204 `AUDIO\STREAMS\AMBIENCE`** (streaming de audio a ~20 Hz, handles `0x3774→0x1d5c` monótonos porque `handle_insert()` en `host/src/win32/process.cpp:51-57` hace `g_next_handle += 4` sin reutilizar; número alto ≠ fuga). Solo ~268 opens son datos del juego (`MODELS\GTA3.IMG×3`, `MODELS\PLAYER.IMG×3`, `ANIM\CUTS.IMG×5`, `main.scm`, `grass*.dff/txd`, `TIMECYC.DAT`, etc.) y **36 `CreateFile … failed: 2`** (`files:138,540`), casi todas benignas (`GTASAsf1-8.b` inexistentes, `sa-utrax.dat`, `gta3.ini`, `models/generic/player.bmp`). Contar `[FILE]` a ciegas da falso positivo de audio.

Protocolo (el coordinador lo ejecuta; este rol no ejecuta `adb`):

1. Sesión 2–3 min: 30 s parado (baseline) → 60 s conducción rápida en recta (stress streaming) → 30 s giros de cámara 360° (stress LOD) → 30 s parado. Con `MA_TRACE_TRIGGER` en dos puntos (como los ya existentes `frame 1785` y `frame 2085` en `round2-gameplay.log`) para obtener `[DRAW]` + `[CLEAR]` + `[CAPTURE]` (`trigger_001785.png` … `trigger_002087.png`).
2. Greps (todos con `timeout`, solo lectura):
   ```sh
   timeout 20 grep "MacAndreas: \[FILE\]" logcat.txt | grep -v "AUDIO\\\\STREAMS" | head -n 100
   timeout 20 grep -c 'MacAndreas: \[FILE\] CreateFile.*failed' logcat.txt
   timeout 20 grep "GLES.*fps," logcat.txt
   timeout 20 grep "D3D9.*frame" logcat.txt
   timeout 20 grep -c "st=1" logcat.txt; timeout 20 grep "st=1" logcat.txt | grep -o "cull=[0-9]" | sort | uniq -c
   timeout 20 grep "CLEAR" logcat.txt
   ```
3. Criterio F1:
   - **Confirma F1** si: glitch visible en capturas justo después de ráfagas de `[FILE] open` **no-audio** (p. ej. `grass*.dff`, `GTA3.IMG`, `CUTS.IMG`, `SCRIPT.IMG`, `CARREC.IMG`) + bajón de fps en la línea `[GLES] … fps` coincidente + `[D3D9] frame N: … staged` saltando (en round2: `frame 600: 2075 staged` → `1200: 5317` → `1800: 31869` → `2400: 62025`; `renames 140→11924`), mientras los `[DRAW] st=1` siguen balanceados INCR/DECR y los `[CLEAR]` no muestran `depth=0` con stencil. Es decir: estados perfectos pero el contenido llega tarde.
   - **Descarta F1** para ese glitch si: el glitch aparece en captura **parado y sin ningún `[FILE] open` no-audio en ±2 s**, o con fps estable de menú (~60 fps, 4 programas como en `round2-verify.log`). Entonces el caster ya estaba en memoria; mirar F3 (stall de lectura) o fuera de files (anillo/texturas, ya cubiertos).
   - Nota `FindFirstFileA`: hoy NO loguea. Si la ráfaga es de `FindFirst` (carga de nivel con `*.dff`/`*.txd`), no se verá en `[FILE]`. La ausencia de `[FILE]` no descarta F1 al 100 %; el diff diagnóstico de §1.5 añade ese log. Pero con los logs de hoy el filtro «no-audio» ya separa audio de streaming real.

Dato ya disponible que apunta a F1 como contribuyente: `round2-gameplay.log` pasa de 4 programas/596 frames/59.6 fps (menú, `20:40:09`) a 74 programas/2323 frames/11–25 fps en juego con `614–645 GPU buffers`, `41853–99740 updates`, `6762–11924 renames` (`[D3D9] frame 1800/2400`). El juego está pidiendo geometría nueva continuamente; cualquier stall de `open()` se convierte en LOD tardío visible.

### Diff mínimo exacto (propuesto, NO aplicado)

- Archivo: `host/src/win32/paths.cpp`. Función: `resolve_case()` (`paths:108-134`).
- Antes (`paths:108-134`): sin caché; cada componente miss itera el directorio; `FindFirstFileA` (`files:561-584`) itera todo el directorio por búsqueda.
- Después (opción A, recomendada, solo-lectura del resultado): LRU pequeña (≈64 entradas) `lower(dir) → vector<filename>` con TTL corto o invalidación en `DeleteFileA`/`CreateDirectoryA`/`WriteFile` (`files:510-534,403-434`):
  ```cpp
  // En paths.cpp, ámbito anónimo junto a iequals()/split():
  // Antes: resolve_case() itera directory_iterator en cada miss (paths:119-125).
  // Después: static thread-safe unordered_map<string, vector<string>> s_dirCache;
  //   lookup(lower(dir)) → si hit, iequals() contra el vector cacheado;
  //   si miss, un solo directory_iterator puebla la entrada; invalidar en
  //   las lambdas DeleteFileA/CreateDirectoryA/WriteFile.
  ```
- Alternativa aún menor y **riesgo macOS cero** (si el coordinador exige no tocar el host): no tocar `paths.cpp`; normalizar el case **una vez en el PC antes de `import-game.sh`** (renombrar `files/game` al case que el juego pide, p. ej. todo-mayúsculas donde toque) o precargar al arranque la tabla `lower→real` de `files/game` una vez (contenido inmutable tras `import-game.sh:58` `mv … files/game`). Mismo efecto sin cambiar código compartido.
- ¿Toca macOS? **Sí si se edita `paths.cpp`/`files.cpp` (compartidos)**. Riesgo funcional ≈ 0 (mismo resultado, solo perf), pero si el encargo es «solo `renderer_gles.cpp`», entonces NO aplicar aquí: documentar como causa contribuyente y mitigar desde fuera (normalización offline). Aislamiento Android si se quiere código: `#ifdef __ANDROID__` alrededor de la caché, o nuevo `host/src/win32/paths_android.cpp` con la tabla precargada solo en Android; macOS usa el camino actual.

---

## 2. F3 — Lecturas solapadas síncronas: el hilo CdStream se bloquea en `pread` (CONFIDENCIA: media-alta como mecanismo, media como causa del parpadeo)

### Original (macOS / vainilla)

- `ReadFile` con `OVERLAPPED != 0` hace `::pread()` síncrono + `complete_overlapped()` inmediato (`files:376-400`), y `GetOverlappedResult` lee `status/transferred` (`files:445-459`). Funcionalmente correcto en ambas plataformas.
- En macOS el juego está en NVMe con caché unificada: `pread` de un sector (2 KiB) vuelve en microsegundos; el `WaitForSingleObject(INFINITE)` de `CdStreamSync` (`sync:335-352`, invocado desde `sp:cdstream_sync` `sp:1177-1193`) dura microsegundos.

### Android hoy

- Mismo `pread()` sobre `files/game` (flash del vivo V2244, posible contención térmica/CPU, páginas 4 KiB) tarda más, y lo hace **dentro del hilo invitado CdStream** (`sync:243-279`, `PTHREAD_CREATE_DETACHED`). El protocolo espera solapamiento: `CdStreamThread` (`0x00406560`, `manifest/native.yaml:36-41` con `tso:true`) publica `nSectorsToRead = 0` y `ReleaseSemaphore` bajo `cdstream_lock` (`sp:1195-1206`); `CdStreamSync` (`0x0156cd80`, `:1177-1193` + `manifest/silentpatch.yaml:181-192` `cdstream-race`) espera en `WaitForSingleObject(INFINITE)`. Con I/O síncrona el wait dura toda la latencia del `pread` en vez de solaparse con descompresión. El manifiesto ya reconoce la zona (`manifest/silentpatch.yaml:178-192`, `ROADMAP.md:275` «Overlapped I/O … ignores Windows buffering flags (ROADMAP 3.9)»).
- `FileObject::overlapped` (`files:49,145`) + `complete_overlapped()` (`files:152-158`) + `signal_event()` (`sync:354-365`) son correctos; el problema es solo latencia, no corrección.

### Síntoma esperado

- **Hitches con ritmo de I/O**: al girar la cámara o conducir, una tanda de sectores llega una frame tarde → modelos en LOD bajo un frame, sombras blob ausentes un frame, «cosas sueltas» que entran tarde. Se confunde con parpadeo de stencil pero con ritmo de I/O (coincide con giros/cargas, no con distancia/ángulo de luz). A diferencia de F1 (stall en `open()`), aquí el handle ya está abierto (`GTA3.IMG×3` abiertos al inicio en round2) y el stall está en cada sector.
- En `round2-gameplay.log` el patrón fps `59.6→50.4→35.2→25.5→11.3→18.1→12.3→19.8` con draws acumulados explotando (`frame 1800: 465817 draws`, `frame 2400: 1101267`) es compatible con streaming que va justo (F1+F3), pero con los logs de hoy F1 y F3 son indistinguibles entre sí (ambos dan «contenido tardío»); ver §4 para separarlos con una sola instrumentación.

### Falsificador barato

1. Con logs de hoy (sin código nuevo): el mismo protocolo §1.3, pero mirando **fps + `[D3D9] frame` sin `[FILE] open` no-audio**. Si el glitch coincide con bajón de fps y salto de `staged/renames` **sin** ningún `open` no-audio en ±2 s, el stall no es `resolve_case()` sino `pread()` (o anillo, ya cubierto por R-01/R-02/R-03). En round2 los `[FILE]` no-audio son escasos tras el arranque (la mayoría es audio), mientras los fps caen igual → **indicio débil a favor de F3 sobre F1 para la fase tardía** (frames 1785+/2085+), pero no concluyente sin temporización.
2. Confirmación definitiva (una línea de log, sin cambiar semántica): medir `pread()` en la lambda `ReadFile` (`files:367-402`) con `clock_gettime` y `fprintf` si tarda >8 ms. Coste ≈ 0, riesgo macOS ≈ 0 (log tras `#ifndef NDEBUG` o variable de entorno). Si los glitches ocurren sin ningún `pread` lento, F3 descartado para esos frames.

### Diff mínimo exacto (propuesto, NO aplicado)

- Archivo: `host/src/win32/files.cpp`, lambda `ReadFile` (`files:367-402`, punto exacto `files:380` `n = ::pread(…)`).
- Antes:
  ```cpp
  n = ::pread(file->fd, mem::ptr(c.arg(1)), c.arg(2), offset);
  ```
- Después (diagnóstico primero, sin cambiar semántica):
  ```cpp
  // Solo diagnóstico: medir con clock_gettime; fprintf a stderr si >8 ms
  // con el overlapped offset/size. No cambia el valor devuelto ni el orden.
  n = ::pread(file->fd, mem::ptr(c.arg(1)), c.arg(2), offset);
  // + temporización + fprintf("[FILE] pread %u bytes @%lld took %.2f ms\n", …)
  ```
- Arreglo real = cola de I/O con hilo worker (ROADMAP 3.9 ya lo prevé) — explícitamente NO de una línea, por eso F3 va segundo aunque el mecanismo sea probable: primero confirmar con la temporización.
- ¿Toca macOS? El `fprintf` sí (`files.cpp` compartido, inocuo). El worker real también tocaría ambas; hacerlo solo-Android exigiría un `files_android.cpp` nuevo, fuera del encargo mínimo. Recomendación: solo el `fprintf` diagnóstico detrás de `__ANDROID__` o `NDEBUG`; el worker queda como ROADMAP, no como hotfix de sombras.

---

## 3. F2 — `MapViewOfFile` reserva arena invitada que `UnmapViewOfFile` nunca libera (CONFIDENCIA: alta como fuga, baja-media como causa del parpadeo *actual*)

### Original (macOS / vainilla)

- Idéntico código compartido, pero las sesiones de prueba citadas son cortas (menú/arranque hasta `CreateDevice`) y el estado se descarta al salir. En PC real `UnmapViewOfFile` sí libera (VM del SO); aquí es arena manual.

### Android hoy

- `CreateFileMappingA` (`files:666-680`) + `MapViewOfFile` (`files:681-708`) hacen `allocator().reserve(size)` (`gmem:95-105`, `ghpp:55-62`), copian con `pread()` (`files:697`) y devuelven la vista. `UnmapViewOfFile` (`files:709`) es `return 1` **sin liberar nada**: el cursor de `GuestAllocator` (`gmem:77,96-104`, arena `[kAllocStart,kAllocEnd) = [0x02000000,0x70000000)` ≈ 1.7 GiB, `ghpp:21-22`) solo avanza. Además `reserve()` hace `memset` de **todo** el rango (`gmem:103`) antes del `pread` (toca cada página dos veces; con `MAP_NORESERVE` en `gmem:57-70` el primer toque es el que pagina).
- Agravantes: poke `CStreaming::Init2: ms_memoryAvailable = 512 MB` (`manifest/native.yaml:121-126`) + pools agrandados (dummies 8000, edificios 20000, nodos 140 k) reservan cientos de MB vía `VirtualAlloc → reserve()` (`k32:177-186`); pilas de hilos (`sync:245-246`, `sync:33` 64 MiB host por hilo, invitada `kDefaultStack = 1 MiB` `sync:32` + `reserve(stack_size)` `sync:246`); un solo `MapViewOfFile` de clase `GTA3.IMG` (cientos de MB–1 GB) acerca el cursor a `kAllocEnd`; el siguiente `reserve()` devuelve 0 → `MapView` devuelve 0 o `CreateThread` devuelve 0 (`sync:247-250`).
- Estructura: `MappingObject{file,size}` (`files:63-66`) no guarda la vista; `GuestAllocator::free()` (`gmem:141-159`) existe y gestiona `free_lists_` para `alloc()` (`gmem:107-139`) pero `reserve()` (`gmem:95-105`) no pasa por ella; `free()` de un bloque `reserve()` solo escribe `{0,0}` y retorna sin reuso para `kLarge` (`gmem:154-155`). Es decir: ni siquiera llamando a `free()` se recuperaría un `reserve()` grande hoy.

### Síntoma esperado

- **Estable, no parpadeo**: modelos/texturas que faltan de forma permanente (interiores, LODs, un caster entero ausente) tras un rato de juego o tras cargar segunda ciudad; si el mapa fallido es audio/vídeo, congelamiento, no sombra. Estable ≠ parpadeo: sirve para separar «formas incorrectas fijas» de H-A/H-B (ya descartadas) y de F1/F3 (transitorias).
- Por eso, aunque la fuga es segura (alta), como causa del parpadeo actual va última (baja-media): el parpadeo observado oscila por frame; F2 daría ausencia persistente.

### Falsificador barato

- En el log existente: buscar `MapViewOfFile` con `size=` grande + cualquier `reserve` que devuelva 0. Hoy NO hay ese log (solo existe el aviso de escritura no persistida `files:703-706` y `[HEAP] free of unknown block` en `gmem:149`). Falsificador con logs de hoy:
  ```sh
  timeout 20 grep -c "MapViewOfFile\|reserve\|HEAP\|CreateThread.*-> 0" /tmp/opencode/round2-gameplay.log
  # round2-gameplay.log: 3 (solo [THREAD] CreateThread tid 260/264/268, todos éxito; 0 fallos)
  timeout 20 grep "THREAD.*-> 0\|failed: 8\|HEAP" logcat.txt
  ```
- **Descarta F2 para esa sesión si**: 0 `CreateThread → 0`, 0 `MapView → 0` / `failed: 8`, y el glitch es transitorio (aparece y desaparece entre capturas `trigger_001785↔001787` / `002085↔002087`). En round2 se cumple: 3 hilos creados con éxito (`0x00406560` CdStream + `0x004eee90`/`0x004f15c0` audio), 0 fallos de reserva, glitch intermitente → **F2 descartado para esta sesión** (la fuga existe pero aún no muerde; la arena de 1.7 GiB aguanta 2–3 min con 512 MB de streaming + 645 buffers/5 MB GPU).
- Confirmación positiva (si algún día el glitch se vuelve estable): añadir **una sola línea** de diagnóstico en `reserve()` (`gmem:95-105`, ya existe el patrón `[HEAP]` en `gmem:149`) o en `MapViewOfFile` (`files:691`) con `size=` y cursor. Si el cursor se acerca a `0x70000000` cuando aparece la ausencia estable, confirmado.

### Diff mínimo exacto (propuesto, NO aplicado; el arreglo completo se desaconseja como primer paso)

- Archivo: `host/src/win32/files.cpp`. Funciones: `CreateFileMappingA`/`MapViewOfFile`/`UnmapViewOfFile` (`files:666-709`).
- Antes: `UnmapViewOfFile` retorna 1 sin hacer nada (`files:709`).
- Después (mínimo diagnóstico, riesgo ≈ 0):
  ```cpp
  // Antes (files:709):
  {"KERNEL32.dll", "UnmapViewOfFile", 0, 1, Conv::stdcall, [](ApiCall& c) { c.ret(1); }},
  // Después diagnóstico (NO cambia semántica):
  {"KERNEL32.dll", "UnmapViewOfFile", 0, 1, Conv::stdcall, [](ApiCall& c) {
      std::fprintf(stderr, "[FILE] UnmapViewOfFile(0x%08x) (no-op; cursor still advances)\n", c.arg(0));
      c.ret(1);
  }},
  // + en MapViewOfFile tras reserve(): fprintf("[FILE] MapViewOfFile size=%u -> 0x%08x\n", size, view);
  ```
- Arreglo real (solo si el diagnóstico confirma): guardar `{view,size}` en `MappingObject` (`files:63-66`) y en `UnmapViewOfFile` marcar reuso (freelist mínima para `reserve()`), o implementar `free_reserve()` en `GuestAllocator`. Es más grande y cambia el ciclo de vida de la arena; no se recomienda como hotfix de sombras.
- ¿Toca macOS? **Sí** (`files.cpp` + `guest_memory.cpp` compartidos). Riesgo macOS bajo pero no cero (cambia la arena). Si se exige riesgo cero: solo el `fprintf` diagnóstico detrás de `#ifndef NDEBUG` o variable de entorno, que no cambia comportamiento; el freelist real queda fuera del encargo mínimo. Aislamiento Android limpio: el `fprintf` tras `__ANDROID__`.

---

## 4. Protocolo «una sola corrida» 2–3 min que distingue F1 / F3 / F2 de todo lo ya cerrado

Objetivo: con **una** sesión como `round2-gameplay.log` (partida real, no menú) decidir si las «cosas sueltas» son pop-in tardío (F1/F3) o ausencia estable (F2), sin confundirlas con stencil (ya balanceado) ni con audio.

Condiciones (para el coordinador; no ejecutadas aquí):

- Build actual (D-18/D-21/D-22/D-02/H-1/17/R-01/R-02/R-03 + `guarded_pow` solo-GLSL). `CLASSIC_DEFAULTS` como en round2 (mods off).
- Recorrido fijo: 30 s parado → 60 s conducción rápida en recta → 30 s giros 360° → 30 s parado. Dos `MA_TRACE_TRIGGER` (frames ≈1785 y ≈2085 como en round2) para forzar `[DRAW]`+`[CLEAR]`+`[CAPTURE]`.
- Guardar logcat completo (`[FILE]`, `[D3D9] frame`, `[GLES] fps`, `[DRAW]`, `[CLEAR]`, `[TRACE]`, `[CAPTURE]`, `[THREAD]`, `[HEAP]`).

Comandos (todos `timeout 20`, solo lectura; copiar tal cual):

```sh
timeout 20 grep "GLES.*fps," logcat.txt
timeout 20 grep "D3D9.*frame" logcat.txt
timeout 20 grep "MacAndreas: \[FILE\]" logcat.txt | grep -v "AUDIO\\\\STREAMS" | tail -n 100
timeout 20 grep -c "MacAndreas: \[FILE\] CreateFile.*failed" logcat.txt
timeout 20 grep -c "st=1" logcat.txt
timeout 20 grep "st=1" logcat.txt | grep -o "cull=[0-9]" | sort | uniq -c
timeout 20 grep "CLEAR" logcat.txt
timeout 20 grep -c "shader failed\|framebuffer incomplete\|GL_DEBUG_TYPE_ERROR\|MA_BLOCKER" logcat.txt
timeout 20 grep "THREAD.*CreateThread\|HEAP\|MapViewOfFile" logcat.txt
```

Tabla de decisión (orden de comprobación, la más barata primero):

| Observación en esa única corrida | Conclusión |
|---|---|
| `st=1` balanceado INCR/DECR (p. ej. round2: 129 `cull=3` INCR + 129 `cull=2` DECR + 6 `cull=1` = 264; 0 `shader failed`/`framebuffer incomplete`; `[CLEAR]` sin `depth=0`+stencil) | Stencil OK (H-A/H-B/H-C siguen descartadas). El glitch restante es contenido, no estado. Pasar a filas siguientes. |
| Glitch en captura **parado, sin `[FILE]` no-audio en ±2 s y fps estable (~60 fps, pocos programas)** | Ni F1 ni F3 para ese caso. Mirar fuera de files (anillo/texturas; ya cubiertos) o F2 si es estable. |
| Glitch **solo conduciendo/girando**, con ráfaga `[FILE]` no-audio justo antes + bajón fps + salto `staged/renames` en `[D3D9] frame`, y se recupera en 1–2 frames | **F1** (stall en `open`/`FindFirst`). Caster/LOD llegó tarde. |
| Mismo timing que F1 pero **sin ningún `[FILE]` no-audio en ±2 s**, con fps igualmente hundido y `staged` creciendo | **F3** (stall en `pread` sobre handle ya abierto, típ. `GTA3.IMG`). Necesita la temporización de `pread >8 ms` para confirmación final. |
| Ausencia **estable** (mismo modelo/caster falta en las 6 capturas `1785–1787` + `2085–2087`, no parpadea) + `CreateThread→0` o `MapView→0`/`failed: 8` o cursor cerca de `0x70000000` | **F2** (arena agotada). En round2 no se da (3 hilos OK, glitch intermitente) → descartado para esta sesión. |
| `1368 CUTSCENE + 204 AMBIENCE` dominando `[FILE]` | Ignorar (audio). Solo cuentan los `[FILE]` filtrados con `grep -v "AUDIO\\STREAMS"`. No usar el número de handle (`0x…→0x1d5c`) como prueba de fuga: `handle_insert()` (`host/src/win32/process.cpp:51-57`) es monótono `+=4` por diseño. |

Referencia round2 ya disponible: 74 programas en juego vs 4 en menú (`round2-verify.log`), 264 `st=1` balanceados 129/129/6, 12 `[CLEAR]` sin `depth=0`+stencil, 0 errores GL, 6 capturas en dos ventanas. Es decir: la corrida modelo ya contiene los tres tipos de líneas necesarias; solo falta el recorrido «parado→recta→giros» etiquetado por tiempo para correlacionar captura↔`[FILE]`↔fps.

---

## 5. Las 3 causas más probables de los glitches RESTANTES (ordenadas) y cómo distinguirlas en esa única corrida

1. **F1 — stalls de `resolve_case()`/`FindFirstFileA` en FS sensible a mayúsculas.** Único mecanismo nuevo que produce **parpadeo dependiente de cámara/velocidad con estados perfectos**: el caster llega una frame tarde. Falsificador más barato (solo leer `[FILE]` filtrado no-audio + fps + `[D3D9] frame`). En round2 el streaming va exigido (74 programas, `renames 140→11924`, `updates 1263→99740`) y los `[FILE]` no-audio son escasos pero presentes al inicio (`GTA3.IMG`, `CUTS.IMG`, `grass*.dff`); encaja con «cosas sueltas» al entrar a zona nueva.
2. **F3 — I/O solapada serializada (`pread` síncrono en CdStream).** Mismo síntoma que F1 pero sin `open()` previo (handle `GTA3.IMG` ya abierto, stall por sector). Explica hitches con ritmo de I/O que se confunden con parpadeo. Va segundo solo porque el arreglo completo (worker ROADMAP 3.9) es grande: primero confirmar con la temporización de `pread()` de una línea. En la única corrida se distingue de F1 por «fps hundido + `staged` creciendo **sin** `[FILE]` no-audio previo».
3. **F2 — agotamiento de la arena por `MapViewOfFile` sin `Unmap` (+ `memset` completo en `reserve()` + 512 MB de streaming + pilas).** Explica «cosas sueltas» **estables** (no parpadeo) tras jugar un rato o al exigir dos ciudades. Falsificador barato (un log del cursor / `CreateThread→0`). En la sesión round2 (2–3 min, 3 hilos OK, glitch intermitente) está **provisionalmente descartado como causa del parpadeo actual**, pero la fuga es real y morderá en sesiones largas; por eso cierra el top-3.

Si la única corrida muestra glitch parado sin I/O y sin ausencia estable, entonces ninguna de las tres es la causa y hay que mirar fuera de files-memory (anillo R-01/R-02/R-03 ya aplicados, texturas D-02 ya aplicado); pero con la evidencia actual (estados balanceados + streaming exigido + fps 11–25 en juego vs 60 en menú) F1/F3 son las que mejor encajan con «ya casi lo tienes, quedan los últimos».

---

## 6. Riesgos: qué puede romper en macOS y cómo evitarlo + regresión

- Los tres diffs tocan código compartido (`paths.cpp`, `files.cpp`, `guest_memory.cpp`, `kernel32.cpp` vía `reserve()`, `sync.cpp` vía hilos). **Riesgo macOS del diagnóstico ≈ 0** si se limita a `fprintf` tras `__ANDROID__` / `#ifndef NDEBUG` o variable de entorno: no cambia semántica, MSL/`renderer_metal.mm` intactos, `d3d9.cpp`/`ff.*`/manifests/tests intactos.
- Riesgo Android a vigilar tras cada diff: LRU de `resolve_case()` con TTL/invalidación incorrecta devolvería un path rancio (asset equivocado estable; detectable con `CreateFile failed` + colisiones `sort -f | uniq -di` en el PC); `pread`-timing no cambia timing (solo mide); `MapView`-diagnóstico no cambia la arena. El freelist real de F2 y el worker real de F3 quedan **explícitamente fuera** del hotfix mínimo.
- Red de seguridad tras cada cambio: 0 `framebuffer incomplete`, 0 `shader failed`, misma línea `[GLES] fps` antes/después en la misma escena (D32FS8 ya revertido a D24S8; no re-proponer 32F), `ctest -N` sigue listando 24 tests (`tests/manifest/test_manifest.cpp:198-230` cubre `cdstream-tso`; `tests/gfx/*` cubre `build_pipeline_key`). Ningún test existente cubre `resolve_case`/`reserve`/`pread`; el primer test nuevo debería ser Linux-puro (sin GL): tabla `lower→real` para F1 y `reserve/free` para F2, sin tocar `tests/CMakeLists.txt` más de lo necesario.
- Costes ya pagados que no deben revertirse: `GL_EXT_clear_texture` (D-02+H-1/17), `glColorMask(ALL)` tras pools (D-18), `glDisable(GL_DITHER)` (D-21), `CLAMP_TO_EDGE` (D-22), anillo 32 MB + drenaje + `glFinish` condicional (R-01/R-02/R-03). Este informe no los toca.

---

## 7. Referencias exactas (para verificación sin re-leer todo)

- `host/src/win32/paths.cpp:108-134` (`resolve_case`), `:153-162` (`host_path_for`), `:164-190` (`wildcard_match`); `host/src/win32/files.cpp:107-150` (`create_file`, `[FILE] open` en `:147`, `failed` en `:138`), `:367-402` (`ReadFile`/`pread` en `:380`), `:445-459` (`GetOverlappedResult`), `:561-595` (`FindFirst/NextFileA`), `:666-709` (`CreateFileMappingA`/`MapViewOfFile`/`UnmapViewOfFile` en `:709`), `:703-706` (aviso escritura no persistida); `host/src/guest_memory.hpp:21-22` (arena `0x02000000–0x70000000`), `:55-62` (`GuestAllocator`); `host/src/guest_memory.cpp:95-105` (`reserve`, `memset` en `:103`, `return 0` en `:99-101`), `:107-139` (`alloc`/freelist), `:141-159` (`free`, `[HEAP]` en `:149`); `host/src/win32/kernel32.cpp:177-186` (`VirtualAlloc→reserve`), `:187` (`VirtualFree` no-op), `:367` (`CloseHandle→handle_close`); `host/src/win32/sync.cpp:32-33` (pilas), `:243-279` (`CreateThread→reserve` en `:246`, `→0` en `:247-250`), `:335-352` (`wait_for`), `:354-365` (`signal_event`); `host/src/win32/process.cpp:51-68` (`handle_insert` monótono, `handle_close`); `host/src/native/silentpatch.cpp:1172-1206` (`cdstream_lock`/`sync`/`thread_done`); `manifest/native.yaml:36-55` (`cdstream-tso`), `manifest/silentpatch.yaml:178-192` (`cdstream-race`); `tools/android/import-game.sh:41-58` (preserva case, sin chequeo de colisiones); `android/app/src/main/java/org/macandreas/android/GameActivity.java:60-86,188-195` (`CLASSIC_DEFAULTS`); `ROADMAP.md:275` (worker I/O futuro).
- Logs: `/tmp/opencode/round2-gameplay.log` (partida: 74 prog, 264 `st=1` = 129 INCR `cull=3` + 129 DECR `cull=2` + 6 `cull=1`, 12 `[CLEAR]`, 6 `[CAPTURE]` f1785-1787/f2085-2087, fps 11–25 en juego, `[D3D9] frame 600/1200/1800/2400`, 1840 `[FILE]` = 1368 CUTSCENE + 204 AMBIENCE + ~268 resto, 36 `failed`, 3 `[THREAD]` OK); `/tmp/opencode/round2-verify.log` (menú 60 fps/4 prog); `docs/audit/09-files-memory.md:32-300` (F1–F7 y top-3 original, aquí convertido en protocolo ejecutable).
