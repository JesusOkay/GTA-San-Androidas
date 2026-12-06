# Archivos, streaming y memoria invitada (Android vs macOS)

Fecha: 2026-12-05. Rol: subagente de investigación (solo lectura).
Repo: `/home/jesus/.src/MacAndreas` (port a Android ARM64; todo el trabajo sin commit).
Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2, páginas 4 KiB.
Backend bueno conocido: macOS/Metal (`host/src/gfx/renderer_metal.mm`).
Backend nuevo: Android (`host/src/gfx/renderer_gles.cpp`).

Alcance asignado: `host/src/win32/files.cpp`, `guest_mem_portable.cpp`
(`runtime/android/src/guest_mem_portable.cpp` vs `host/src/guest_memory.cpp`),
`runtime/android/*`, `android_bridge.h`, `tools/android/import-game.sh`,
y el mapeo de `C:\Users\...\Documents\GTA San Andreas User Files`.

Restricciones respetadas: NO se ha editado ningún archivo existente, no se ha
ejecutado `adb`, no se ha reiniciado la app, no se ha reconstruido el APK, no se
ha instalado nada, no se ha delegado. Solo se crea este archivo.
Comandos de solo lectura ejecutados: `git status/log`, `grep/rg`, `ctest -N`
listado (24 tests, sin ejecutar nada).

No se repite: `docs/shadow-glitch.md` (H1–H5), `docs/d3d9-shared-audit.md`
(H-A/H-B/H-C: 249 draws DECR/cull=2 y 246 INCR/cull=3, 0 shader-failed /
framebuffer-incomplete) ni `docs/gles-vs-metal.md` (D-01..D-23; D-18/D-21/D-22/D-02
ya integrados). Todo lo de abajo son problemas NUEVOS de esta capa.

Convenciones: `files:<n>` = `host/src/win32/files.cpp`,
`paths:<n>` = `host/src/win32/paths.cpp`, `gmem:<n>` = `host/src/guest_memory.cpp`,
`port:<n>` = `runtime/android/src/guest_mem_portable.cpp`,
`k32:<n>` = `host/src/win32/kernel32.cpp`, `sync:<n>` = `host/src/win32/sync.cpp`.

---

## F1 — `resolve_case()` hace un escaneo de directorio por cada `CreateFile` con case distinto (el stall del hilo de streaming)

Confianza: **alta** (código inspeccionado; diverge por FS, no por `#ifdef`).

- Qué hace macOS: `resolve_case()` (`paths:108-134`) intenta primero
  `exact = current / part` y comprueba `exists()` (`paths:113-116`). En macOS el
  juego vive en APFS normalmente **insensible a mayúsculas**: el fast-path
  acierta y no se itera nada. El coste por apertura es una o dos llamadas
  `stat`.
- Qué hace Android: el juego se importa con `tar -C "$GAME_DIR" -cf - . |
  exec-in ... tar -x` (`tools/android/import-game.sh:41-42`), que preserva el
  case mixto de Windows (`MODELS/GTA3.IMG`, `models/gta3.img`,
  `DATA/MAPS/...`) sobre f2fs/ext4 **sensible a mayúsculas**. Cada vez que el
  invitado pide un case distinto al almacenado, `exists()` falla y cae al
  bucle `directory_iterator` con `iequals()` por componente (`paths:119-125`).
  Peor: `FindFirstFileA` (`files:561-584`) itera **todo** el directorio
  (`files:571-575`) con `wildcard_match()` (`paths:164-190`) por cada búsqueda.
  No hay caché: cada `CreateFile`/`FindFirst` repite el escaneo.
- Símbolos concretos: `host_path_for()` (`paths:153-162`),
  `resolve_case()` (`paths:108-134`), `FindFirstFileA` (`files:561-584`),
  `create_file()` (`files:107-150`).
- Síntoma visual esperado: el hilo de streaming (CdStream, `0x00406560`,
  `manifest/native.yaml:36-41`) se atasca decenas de ms en `open()` mientras el
  jugador conduce rápido → `CStreaming` no tiene el DFF/TXD a tiempo para este
  frame → **pop-in de texturas/modelos, LODs que parpadean, oclusores que
  aparecen una frame tarde** ("cosas sueltas"). Las sombras blob/estáticas de un
  oclusor que aún no ha llegado también parpadean por ausencia del caster, no
  por stencil. Es intermitente y depende de la velocidad/cámara: encaja con
  "parpadea".
- Falsificador barato (sin hardware nuevo, solo logcat existente): contar
  líneas `[FILE] open "..." -> 0x...` (`files:147`) por segundo durante
  conducción rápida y buscar `CreateFile("...") failed` (`files:138`) o
  ausencias de `gta_sa.set`/saves. Si el glitch coincide con ráfagas de
  `open` y ningún `framebuffer incomplete`, F1 sigue vivo; si el glitch ocurre
  parado sin ningún `open`, F1 descartado para ese caso.
- DIFF MÍNIMO exacto (propuesto, NO aplicado):
  - Archivo: `host/src/win32/paths.cpp`. Función: `resolve_case()`.
  - Antes (`paths:108-134`): sin caché; cada componente miss itera el
    directorio.
  - Después: LRU pequeña (p. ej. 64 entradas) de
    `mapa<lower(dir)> -> vector<filename>` con TTL corto o invalidación en
    `CreateDirectoryA/DeleteFileA/WriteFile` (`files:403-434,510-534`), solo
    para acelerar el mismo resultado. Alternativa aún menor y solo-Android si
    el coordinador quiere riesgo macOS cero: precargar al arranque la tabla
    `lower -> real` de `files/game` una vez (el contenido es inmutable tras
    `import-game.sh:58` `mv ... files/game`).
  - ¿Toca macOS? Sí si se edita `paths.cpp` (compartido). Riesgo funcional ≈ 0
    (mismo resultado, solo perf), pero si el encargo exige "solo
    `renderer_gles.cpp`", entonces NO aplicar aquí: documentar como causa
    contribuyente y mitigar desde fuera (normalizar el case una vez en el
    PC antes de `import-game.sh`, sin tocar el host).

## F2 — `MapViewOfFile` reserva arena invitada que `UnmapViewOfFile` nunca libera (agotamiento)

Confianza: **alta** (fuga a simple vista); como causa del glitch actual:
**media** (requiere mapas grandes o sesión larga).

- Qué hace macOS: idéntico código (compartido), pero las sesiones de prueba
  citadas son cortas (menú/arranque hasta `CreateDevice`) y el estado se
  descarta al salir.
- Qué hace Android: `CreateFileMappingA` (`files:666-680`) + `MapViewOfFile`
  (`files:681-708`) hacen `allocator().reserve(size)` (`gmem:95-105`), copian
  con `pread()` (`files:697`) y devuelven la vista. `UnmapViewOfFile`
  (`files:709`) es `return 1` **sin liberar nada**: el cursor de
  `GuestAllocator` (`gmem:77,96-104`, arena
  `[kAllocStart,kAllocEnd) = [0x02000000,0x70000000)` ≈ 1,7 GB,
  `guest_memory.hpp:21-22`) solo avanza. Además `reserve()` hace
  `memset` de **todo** el rango (`gmem:103`) antes del `pread`, es decir, toca
  cada página dos veces.
- Qué lo agrava en Android: el poke `CStreaming::Init2: ms_memoryAvailable =
  512 MB` (`manifest/native.yaml:121-126`) + pools agrandados (dummies 8000,
  edificios 20000, nodos 140 k) reservan cientos de MB vía `VirtualAlloc →
  reserve()` (`k32:177-186`). Un solo `MapViewOfFile` de `GTA3.IMG`-clase
  (≈ cientos de MB–1 GB según versión) más 512 MB de streaming más pilas de
  hilos (`sync:245-246`, `sync:33` 64 MB de pila host por hilo) acercan el
  cursor a `kAllocEnd`; el siguiente `reserve()` devuelve 0 → `MapView`
  devuelve 0 o `CreateThread` devuelve 0 (`sync:248-250`).
- Síntoma visual esperado: **modelos/texturas que faltan de forma estable**
  (no parpadeo): interiores, LODs, o un caster de sombra entero ausente tras
  un rato de juego o tras cargar segunda ciudad. Si el mapa fallido es el de
  audio/vídeo, el síntoma es congelamiento, no sombra. Estable ≠ parpadeo:
  sirve para separar "formas incorrectas fijas" de H-A/H-B.
- Falsificador barato: en el log existente buscar `MapViewOfFile` con
  `size=` grande + cualquier `reserve` que devuelva 0 (añadir un `fprintf` de
  una línea en `reserve()` ya existe el patrón `[HEAP]` en `gmem:149`; basta
  leer el log actual: si no hay `MapViewOfFile` de >100 MB en la sesión con
  glitch, F2 descartado para esa sesión).
- DIFF MÍNIMO exacto:
  - Archivo: `host/src/win32/files.cpp`. Funciones:
    `CreateFileMappingA`/`MapViewOfFile`/`UnmapViewOfFile` (`files:666-709`).
  - Antes: `UnmapViewOfFile` retorna 1 sin hacer nada (`files:709`).
  - Después: guardar `{view, size}` en el `MappingObject` (`files:63-66`) y
    en `UnmapViewOfFile` marcar reuso (freelist mínima) o al menos `fprintf`
    del cursor para diagnóstico. El arreglo completo (un `free_reserve()`
    real en `GuestAllocator`) es más grande y se desaconseja como primer paso.
  - ¿Toca macOS? Sí (archivo compartido). Riesgo macOS bajo pero no cero
    (cambia el ciclo de vida de la arena). Si se exige riesgo cero: solo
    añadir el `fprintf` de diagnóstico detrás de `#ifndef NDEBUG` o tras
    variable de entorno, que no cambia comportamiento.

## F3 — Lecturas solapadas síncronas: el hilo CdStream se bloquea en `pread` (hitches)

Confianza: **media-alta** como mecanismo; **media** como causa del parpadeo.

- Qué hace macOS: `ReadFile` con `OVERLAPPED != 0` hace `pread()` síncrono y
  `complete_overlapped()` inmediato (`files:376-400`), y `GetOverlappedResult`
  lee `status/transferred` (`files:445-459`). Funcionalmente correcto en ambas
  plataformas. En macOS el juego está en NVMe con caché unificada: el `pread`
  de un sector (2 KB) vuelve en microsegundos.
- Qué hace Android: el mismo `pread()` sobre `files/game` (flash del vivo
  V2244, con posible contención térmica/CPU y páginas de 4 KiB) tarda más, y lo
  hace **dentro del hilo invitado CdStream** (pthread creado en
  `sync:243-279` con pila host de 64 MB, `sync:33`/`sync:265`, declarado
  `PTHREAD_CREATE_DETACHED`). El protocolo CdStream espera solapamiento:
  `CdStreamThread` (`0x00406560`, `native.yaml:36-41` con `tso:true`) publica
  `nSectorsToRead = 0` y `ReleaseSemaphore` bajo `cdstream_lock`
  (`host/src/native/silentpatch.cpp:1195-1206`); `CdStreamSync`
  (`0x0156cd80`, `:1177-1193`) espera en `WaitForSingleObject(INFINITE)`
  (`sync:335-352`, `silentpatch.cpp:1186-1187`). Con I/O síncrona, el
  `wait` dura toda la latencia del `pread` en vez de solaparse con
  descompresión. El manifiesto ya reconoce la zona (`silentpatch.yaml:178-192`
  `cdstream-race`; `triage.yaml:1064-1068` "Remove FILE_FLAG_NO_BUFFERING...
  host I/O worker, which ignores Windows buffering flags (ROADMAP 3.9)").
- Síntoma visual esperado: **hitches de streaming**: al girar la cámara o
  conducir, una tanda de sectores llega una frame tarde → modelos en LOD bajo
  un frame, sombras blob ausentes un frame, "cosas sueltas" que entran tarde.
  Se confunde con parpadeo de stencil pero con ritmo de I/O (coincide con
  giros/cargas, no con distancia/ángulo de luz).
- Falsificador barato: instrumentar una sola línea con la duración del
  `pread()` en `ReadFile` (`files:380`) y correlacionar picos >8 ms con frames
  con glitch. Si los glitches ocurren sin ningún `pread` lento, F3 descartado.
- DIFF MÍNIMO exacto:
  - Archivo: `host/src/win32/files.cpp`, lambda `ReadFile`
    (`files:367-402`).
  - Antes: `n = ::pread(...); complete_overlapped(...); c.ret(1);`
  - Después (diagnóstico primero, sin cambiar semántica): medir con
    `clock_gettime` y `fprintf` si `n` tardó >X; arreglo real = cola de I/O
    con hilo worker (ROADMAP 3.9 ya lo prevé) — explícitamente NO de una línea,
    por eso va tercero aunque el mecanismo sea probable.
  - ¿Toca macOS? El `fprintf` sí (compartido, inocuo). El worker real también
    tocaría ambas; hacerlo solo-Android exigiría un `files_android.cpp`
    nuevo, fuera del encargo mínimo.

## F4 — `narrow()` convierte todo `>0xFF` en `'?'`: `CreateFileW`/`FindResourceW` rompen con nombres no-Latin1

Confianza: **media** (bug real, impacto hoy probablemente bajo).

- Qué hacen ambas: `narrow()` (`files:99-105`) hace
  `c < 0x100 ? char(c) : '?'`. `CreateFileW` (`files:365-366`) y
  `find_resource(..., wide=true)` (`files:710-718` vía `resource_key`,
  `files:214-232`) usan esta conversión con pérdida.
- Diferencia macOS vs Android: ninguna en el código; la diferencia es el
  contenido: la importación por `tar` (`import-game.sh:41-42`) preserva bytes
  UTF-8 de nombres con tildes/CJK si el usuario renombró algo o si un mod deja
  ficheros así. En Windows esos nombres son UTF-16 y abren bien; aquí se
  convierten a `?` y `host_path_for()` (`paths:153-162`) devuelve otro fichero
  o `nullopt` → `kErrorPathNotFound` (`files:109-112`).
- Síntoma: **un modelo/textura concreto siempre ausente** (determinista),
  no parpadeo generalizado. Falsificador: `ls files/game` con nombres no
  ASCII + línea `[FILE] CreateFile("?...") is outside the mapped roots`
  (`files:110`). Diff mínimo: decodificar UTF-16→UTF-8 real en `narrow()`
  (usa `std::wstring_convert` o manual); toca archivo compartido (macOS se
  beneficia igual).

## F5 — `VirtualAlloc(addr != 0)` finge éxito sin reservar; `VirtualFree/Protect` son no-op

Confianza: **media-baja** (bug real, necesita que el juego pida dirección fija).

- Código: `VirtualAlloc` (`k32:177-186`): si `addr != 0` devuelve
  `addr & ~0xfff` sin comprobar ni reservar; `VirtualFree` (`k32:187`) y
  `VirtualProtect` (`k32:188-194`) siempre éxito. `VirtualQuery`
  (`k32:195-213`) miente de forma plausible (`0x1000/0x20000`). En ambas
  plataformas igual.
- Por qué importa más en Android: la base invitada real difiere
  (`MA_ANDROID_GUESTMEM status=OK base=0x6c00000000` en vivo V2244 según
  `docs/android.md:27` vs dirección macOS distinta). Si alguna fase del juego
  (desempaquetadores, codec de vídeo, driver de sonido) pide dirección fija
  para aliasing deliberado, en una plataforma colisiona y en otra no, de forma
  silenciosa → **corrupción estable de un buffer** (vértices/colisión de una
  zona) que parece "forma incorrecta".
- Síntoma: estable, no parpadeo; ligado a una zona/asset. Falsificador:
  `fprintf` en la rama `addr != 0` (`k32:181-183`): si jamás se pide dirección
  fija en la sesión con glitch, descartado. Diff: devolver 0 o reservar de
  verdad con `reserve_at()`; toca `kernel32.cpp` (compartido).

## F6 — `import-game.sh` verifica sha y conteo pero no colisiones de case ni permisos

Confianza: **media-baja** (agujero de integridad real, fácil de descartar).

- Código: `import-game.sh:40-58` hace `tar | exec-in`, verifica
  `sha256(gta_sa.exe)` (`:47-51`) y `nº ficheros` (`:52-57`), luego `mv`
  atómico (`:58`). No comprueba: (a) dos ficheros que en Windows colisionan
  por case (`Foo.txd` vs `foo.txd`) y en Linux coexisten — `resolve_case()`
  devuelve el primero que itera (`paths:119-125`, orden de FS no
  determinista); (b) ficheros con `:`/`?`/`*` válidos en Linux pero imposibles
  en Windows; (c) `gta_sa.exe` con case distinto (`EXE` se busca con
  `-iname`, `:28`, pero el juego lo abre con case exacto).
- Síntoma: **un asset equivocado de forma estable** (textura de otro modelo)
  o `CreateFile failed` si el case pedido no existe. Falsificador barato en el
  PC (sin `adb`): `find "$GAME_DIR" | sort -f | uniq -di` para colisiones de
  case. Diff: añadir al script una comprobación de colisiones
  (solo-script, riesgo macOS cero; no toca `renderer_gles.cpp` ni el host).

## F7 — `GetDiskFreeSpaceA`/`GetDriveTypeA`/`GetEnvironmentStrings` mienten (saves y `gta_sa.set`)

Confianza: **baja** como causa visual (pero explica "no guarda settings").

- Código: `GetDiskFreeSpaceA` (`files:622-640`) ignora el `root` y siempre
  informa ~2 GB libres (`0x7fffffff` clamp); `GetDriveTypeA` (`files:641-646`)
  dice `C:=3, resto:=1`; `process.cpp:131-134` reserva 4 bytes a cero para
  `environment_a/w` (entorno vacío); no hay `GetTempPath/SHGetFolderPath`
  (shell32 ni siquiera está en `is_native_module`, `process.cpp:82-90`).
- macOS vs Android: mismo código; distinto impacto porque en Android
  `files/user` vive en almacenamiento interno que sí se llena (fotos/vídeos),
  y `gta_sa.set`/saves (`GTASAsfN.b`) se escriben ahí
  (`process.cpp:120-127`: Android `game_dir.parent/"user"`, macOS
  `~/Library/Application Support/MacAndreas`).
- Síntoma: el juego cree que puede guardar, `WriteFile` (`files:403-434`)
  falla con `ENOSPC` (mapeado a genérico 31, `files:68-78`) →
  **`gta_sa.set` corrupto/ausente y saves que no persisten**; al siguiente
  arranque cambian resolución/distancias/límites y el usuario lo percibe como
  "de repente se ve distinto". No produce parpadeo por sí mismo.
- Falsificador: `CreateFile("...gta_sa.set") failed` o `WriteFile` corto en
  logcat + `df` del dispositivo lleno. Diff: informar espacio real de
  `files/user` vía `statvfs` del `user_dir` (hoy usa `game_dir`,
  `files:627`); toca `files.cpp` (compartido, riesgo bajo).

## Descartado / ya cubierto (para no repetir trabajo)

- `guest_mem_portable.cpp` vs `guest_memory.cpp`: las diferencias
  (`port:4-9`: sin `MAP_NORESERVE`, redondeo a `ma_android_page_size()`,
  chequeo de truncamiento `port:98-112`) son **deliberadas y correctas**.
  El host del juego usa `gmem:57-70` (`reserve_guest_space()` con
  `MAP_NORESERVE`), no el portable (el portable solo lo usan
  `runtime/android` y los tests: `runtime/android/CMakeLists.txt:19-20`,
  `android/build-apk.sh:50-61`). En el vivo V2244 `PAGE_SIZE` es 4096
  (`docs/android.md:8-9`), luego el redondeo es identidad y no hay `EINVAL`.
  En un futuro dispositivo de 16 KiB, `gmem:64-65` usa `0x10000` (múltiplo de
  16 KiB) y `GetSystemInfo`/`VirtualQuery` reportan 4 KiB de ABI invitada
  (`k32:214-226,195-213`), que es lo correcto (ABI ≠ página host;
  `runtime/android/README.md:21-32`). **No es causa del glitch en este
  dispositivo.** Verificación: `ma_android_page_size()` en el log
  (`runtime/android/src/ma_android_jni.cpp:33-41`).
- `android_bridge.h` (1-57): solo `ANativeWindow`/input/run; ningún path de
  ficheros ni de memoria por aquí. Sin hallazgo.
- `MA_SHADER_CACHE`/`MA_TRACE_TRIGGER` (`GameActivity.java:217-220`): rutas
  bajo `getFilesDir()` (privado, escribible); no interfieren con `files/game`.
- D-18 (write_mask tras pools), D-02 (mips sin inicializar), D-21 (dither),
  D-22 (mirror-once), H-A/H-B/H-C: ya integrados o falsificados según el
  encargo; no se repiten.

---

## Las 3 causas más probables NO cubiertas por los documentos previos

1. **Stalls de `resolve_case()`/`FindFirstFileA` en FS sensible a mayúsculas
   (F1).** Único mecanismo nuevo que produce **parpadeo dependiente de
   cámara/velocidad** con estados depth/stencil perfectos: el caster llega una
   frame tarde. Falsificador más barato de todo el informe (solo leer el log
   de `[FILE] open`).
2. **Agotamiento de la arena invitada por `MapViewOfFile` sin `Unmap` (F2).**
   Explica "cosas sueltas" **estables** (no parpadeo) tras jugar un rato o al
   exigir dos ciudades/512 MB de streaming. Falsificador barato (un log del
   cursor) y diff acotado.
3. **I/O solapada síncrona que serializa a CdStream (F3).** Explica hitches
   con ritmo de I/O (giros, conducción rápida) que se confunden con parpadeo.
   El arreglo completo es grande (worker de I/O, ya previsto en ROADMAP 3.9),
   por eso va tercero pese a su probabilidad: primero confirmar con
   temporización de `pread()` antes de tocar nada.
