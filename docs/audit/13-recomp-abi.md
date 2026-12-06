# Auditoría 13 — Recompilación y ABI Android (sa-recomp, ELF AArch64, 32/64 bits)

- Tema: `tools/recomp/sa-recomp/{target.hpp,compile.cpp,compile.hpp,guest_image.cpp,lift.cpp,ir_fixups.cpp,main.cpp}`,
  `guest_intrinsics_android.bc` / `--host-lib`, ELF AArch64, relocaciones, distinción punteros-32-bits / ejecución-64-bits.
- Método: solo lectura (código + scripts + docs). No se editó nada, no se ejecutó `adb`,
  no se reconstruyó el APK, no se tocó hardware. Sin artefactos `.so` construidos en el árbol
  (`out/**/*.so`, `build/**/*.so`: 0 ficheros), así que no hubo `readelf`/`nm` que pasar:
  las puertas ELF se verifican por construcción (scripts) y se proponen como falsificadores.
- No se repite `docs/shadow-glitch.md`, `docs/d3d9-shared-audit.md` (H-A/H-B/H-C) ni
  `docs/gles-vs-metal.md` (D-01…D-23). Todo lo de abajo es nuevo o es verificación cerrada
  pedida por el encargo ("imports que el host no exporta", "supuestos Mach-O colados").

Lectura diferencial clave: macOS = 1 ejecutable (`sa-host`, `ENABLE_EXPORTS`) + 1 dylib con
`-undefined dynamic_lookup`; Android = 2 DSO (`libma_host.so` + `libgta_sa_native.so`),
unión por `DT_NEEDED` + `dlopen(RTLD_NOW|RTLD_LOCAL)` tras `System.loadLibrary("ma_host")`,
hilo de juego creado por ART (`"sa-game"`, 64 MiB) en vez del hilo `main`.

---

## H1 — `ma_guest_base` duplicado juego-vs-host en bionic (confianza: media)

- Símbolos: `ma_guest_base` (def. `host/src/guest_memory.cpp:10`), `load_function_table`
  (`host/src/dispatch.cpp:153`), `dlopen` (`host/src/main.cpp:333`).
- Qué hace macOS: un solo proceso-imagen. `sa-host` es ejecutable con símbolos exportados y el
  juego (`libgta_sa_native.dylib`) deja `ma_guest_base` y `__remill_*` como indefinidos que dyld
  resuelve con `dynamic_lookup` (`tools/recomp/sa-recomp/main.cpp:427-433`) contra el host.
  No hay copia posible: hay un único `ma_guest_base`.
- Qué hace Android: el juego se enlaza con `--host-lib <ruta-absoluta>/libma_host.so` más
  `-Wl,--no-undefined` (`tools/recomp/sa-recomp/main.cpp:398-401`), lo que registra
  `DT_NEEDED libma_host.so` (vía SONAME, verificado en `android/build-apk.sh:109-110`).
  En el dispositivo, `GameActivity` precarga el host (`android/.../GameActivity.java:102-104`
  `System.loadLibrary("ma_host")`) y después el host hace
  `dlopen(native, RTLD_NOW | RTLD_LOCAL)` (`host/src/main.cpp:333`). Si bionic instanciara el
  host dos veces (espacio de nombres del classloader vs `dlopen` con ruta, o SONAME divergente
  entre el host de enlazado y el empaquetado con `llvm-strip` en `android/build-apk.sh:77`),
  el juego escribiría su RAM en una base privada y el host (incluido el renderer, que lee vía
  `mem::ptr` → `ma_guest_base + addr` en `host/src/guest_memory.hpp:30`) leería otra:
  todo el estado visual nace divergente.
- Síntoma visual esperado: exactamente el reportado — glitches globales, sombras con formas
  incorrectas o parpadeantes, "cosas sueltas": matrices de vista/luz y vértices leídos de una
  base que no es la que escribe el juego. Todo-o-nada por símbolo (GOT), no corrupción parcial.
- Falsificador barato (sin rebuild, sin adb propio — lo corre quien tenga el dispositivo):
  1. `adb logcat | grep 'sa-host: guest base'` → anota el `%p` (`host/src/main.cpp:412-413`).
  2. Extender `tools/android/check-host-bionic.sh:90-100` al `.so` REAL del juego
     (hoy solo verifica la forma-con-fixture): el runner
     `tests/recomp/android_bionic_gamelib_runner.c:37-43` ya afirma
     `dlsym(host,"ma_guest_base") == dlsym(game,"ma_guest_base")` (dirección del símbolo).
     Si el gate pasa con el juego real, H1 queda falsada como causa activa.
  3. Negativo: `readelf -d libgta_sa_native.so | grep NEEDED` debe dar `libma_host.so`
     (basename vía SONAME), nunca una ruta absoluta.
- Diff mínimo (solo-Android, no toca macOS): en `tools/android/check-host-bionic.sh`,
  función implícita del paso 2, añadir paso 4 con el juego real:
  - Antes (`check-host-bionic.sh:90-100`): solo se enlaza y prueba `game-with.so`/`game-without.so`
    a partir de `FIXTURE_OUT/shards/*.o`.
  - Después: aceptar `--game-out DIR` (salida de `tools/android/build-game-apk.sh`, que ya
    contiene `libgta_sa_native.so` real) y correr `gamelib_runner libma_host.so <juego-real.so>`;
    exigir `GUEST_BASE status=OK ... guest_base_shared=yes`.
  - Alternativa en código (más invasiva, también válida): tras `dlopen` en
    `host/src/main.cpp:333-337` comprobar
    `*static_cast<uint8_t**>(dlsym(lib,"ma_guest_base")) == ma_guest_base` y abortar con
    `guest_fatal` si difiere. Alcance macOS: el script no lo toca; la variante en `main.cpp`
    es inocua en macOS (mismo comportamiento).

## H2 — `--interpret-over 2000000` solo en Android: la región de protección corre interpretada (confianza: media-baja como causa de render, alta como divergencia)

- Símbolos: `interpret_over` (`tools/recomp/sa-recomp/compile.hpp:22-23`,
  `tools/recomp/sa-recomp/compile.cpp:110-139,181`), `__remill_missing_block`
  (`host/src/dispatch.cpp:447-450`).
- Qué hace macOS: `interpret_over` por defecto `0`; `sub_012cc7d0` (región de protección 1.0 US,
  6.9M instrucciones IR) se compila como todo lo demás (`compile.cpp:110-139` solo actúa si
  `limit != 0`).
- Qué hace Android: `tools/android/build-game-apk.sh:46-56` pasa `--interpret-over 2000000`,
  así que ese trace se sustituye por una llamada a `__remill_missing_block` y lo ejecuta el
  intérprete del host (`interp/`), mientras el resto va compilado a `-O2`. Cualquier divergencia
  mínima intérprete-vs-compilado (flags, x87, redondeo) dentro de una región que hace
  comprobaciones anti-debug con temporización deja el estado global del juego distinto desde el
  arranque; el efecto mariposa llega al render (constantes, semillas, rutas de código).
- Síntoma visual esperado: diferencias globales no localizables (incluidas sombras), presentes
  desde el primer frame, sin un sistema gráfico concreto culpable.
- Falsificador barato: `adb logcat | grep -E 'INTERP.*012cc7d0|ABI.*call|RET.*return'` al arrancar;
  si `0x012cc7d0` aparece interpretado en Android y compilado en macOS, la divergencia de partida
  existe (no prueba que cause el glitch, pero obliga a descartarla antes de seguir).
- Diff mínimo (solo-Android, no toca macOS): `tools/android/build-game-apk.sh:53`:
  - Antes: `--host-lib "$HOST_LIB" --interpret-over 2000000 \`
  - Después: `--host-lib "$HOST_LIB" --interpret-over 0 \`
  - Coste conocido (motivo del flag): codegen de ese trace tarda horas; es un build de
    diagnóstico, no el flujo por defecto. Alcance macOS: nulo (script solo Android).

## H3 — FPCR del hilo `"sa-game"` (ART) sin normalizar; `__remill_fpu_set_rounding` único escritor (confianza: baja-media)

- Símbolos: `__remill_fpu_set_rounding`/`__remill_fpu_get_rounding`
  (`runtime/recomp/guest_intrinsics.c:202-214`, tabla `modes[4]={0,2,1,3}` correcta x87↔ARM),
  `ma_host_android_run` (`host/src/platform/android_entry.cpp:65-73`),
  hilo `"sa-game"` (`android/.../GameActivity.java:229`, stack `64L<<20` en línea 36).
- Qué hace macOS: el juego corre en el hilo `main` de un proceso recién `exec`: FPCR=0
  garantizado por el kernel (RN, FZ=0). El mapeo x87→FPCR solo lo mueve el propio guest vía FLDCW.
- Qué hace Android: el juego corre en un hilo creado por ART (`new Thread(..., "sa-game", ...)`
  → `GameRunner.run` → `nativeRun` → `ma_host_android_run`). El FPCR se hereda del creador;
  en la práctica es 0 (ART no lo toca), pero nada lo afirma al entrar al host, y el driver
  Adreno/EGL del mismo proceso sí juega con FZ en sus hilos. Si el hilo llegara con FZ=1 o
  redondeo ≠ RN, TODO el FP NEON del guest (incluida la rebaja f80→double de
  `runtime/recomp/guest_intrinsics.c:31-98`, que genera denormales intermedios legítimos como
  `mant_denormal`/`ldexp` extremo en `ir_fixups.cpp:145-173`) divergería del x86 sin que ningún
  FLDCW lo restaure (el guest rara vez toca el CW; el CRT lo deja en RN).
- Síntoma visual esperado: errores FP pequeños y globales (vértices, clipping, fades/PCF de
  sombras con valores tiny): parpadeo, no desplome.
- Falsificador barato (2 líneas de log, sin cambiar comportamiento): al inicio de
  `ma_host_android_run` loguear `__builtin_arm_rsr64("fpcr")` y tras `reserve_guest_space`
  (`host/src/main.cpp:323`); comparar con macOS (debe ser 0 en ambos).
- Diff mínimo (solo-Android, no toca macOS): `host/src/platform/android_entry.cpp`,
  función `ma_host_android_run` (fichero ya Android-only):
  - Antes: `int rc = ma_host_main(argc, argv);` (línea 68) sin preámbulo FP.
  - Después: `__builtin_arm_wsr64("fpcr", 0);` antes de `ma_host_main`, más un
    `__android_log_print(..., "FPCR_ENTRY=0x%llx", __builtin_arm_rsr64("fpcr"))`.
  - Alcance macOS: nulo (fichero no se compila en macOS).

## H4 — `host_to_guest` trunca sin comprobar; variante portable sí comprueba (confianza: baja como causa actual, media como riesgo latente)

- Símbolos: `host_to_guest` (`host/src/guest_memory.cpp:51-53`, decl. `host/src/guest_memory.hpp:48`)
  frente a `ma_android_host_to_guest` (`runtime/android/src/guest_mem_portable.cpp:98-113`,
  decl. `runtime/android/include/ma_android_guest_mem.h:50`).
- Qué hace macOS: `return static_cast<uint32_t>(p - ma_guest_base);` — la resta de punteros es
  `ptrdiff_t` con signo; si `p` cae fuera del span de 4 GiB, el estrechamiento a `uint32_t`
  aliasa silenciosamente dentro del guest.
- Qué hace Android (el host del juego): exactamente lo mismo — usa `host/src/guest_memory.cpp`
  (vía `sa-host-core` en `host/CMakeLists.txt:18-67`), NO la variante portable (esta solo vive
  en `libma_android_runtime.so` de pruebas). La portable valida
  `off > 0xFFFFFFFFull → -1` (`guest_mem_portable.cpp:107-110`).
- Estado: grep en todo el árbol muestra **cero llamadas productivas** a `host_to_guest`
  (solo definición, declaración y tests de la portable) → **falsado como causa de los glitches
  actuales**. Queda como riesgo canónico del tema 32/64 bits: el día que el renderer pase un
  puntero host (textura/vértice) por aquí, aliasa a 4 GiB.
- Síntoma si se activara: escrituras a direcciones guest equivocadas → corrupción de heap
  (texturas/matrices/sombras).
- Diff mínimo: `host/src/guest_memory.cpp`, función `host_to_guest`:
  - Antes: `return static_cast<uint32_t>(static_cast<const uint8_t*>(p) - ma_guest_base);`
  - Después: comprobar `p >= ma_guest_base` y `off <= 0xFFFFFFFFu` como la portable
    (devolver p. ej. `0` + `std::fprintf` o cambiar firma a `expected`; lo más barato es
    replicar el `-1`-con-out-param de la portable).
  - Alcance macOS: sí lo toca, pero es inocuo (hoy sin llamadas; solo endurece casos OOB).

## H5 — El build del juego no corre la puerta de indefinidos-sin-versión del fixture (confianza: baja para glitches; media para robustez de carga)

- Símbolos/puertas: `build_android_fixture.sh:91-96`
  (`llvm-nm -D --undefined-only | awk '$1=="U" && $2 !~ /@/'` debe salir vacío) frente a
  `android/build-apk.sh:105-111` (solo `SONAME` en línea 101 y `NEEDED libma_host.so` en 109-110).
- Qué hace macOS: `-undefined dynamic_lookup` (`main.cpp:427-433`): los indefinidos se resuelven
  en carga; un huérfano falla en `dlopen`, con ruido.
- Qué hace Android (juego): `--no-undefined` + `--host-lib` (`main.cpp:398-401`) convierte el
  huérfano en error de enlace — bien — pero ningún gate posterior verifica que los `U`
  restantes vengan versionados (`@LIBC`) o sean débiles. En el fixture esa puerta cazó
  `__cxa_guard_acquire` sin proveedor (`tests/recomp/README-android.md:103-105`, fix con
  `clang++ -static-libstdc++` en `main.cpp:379-387`). El juego carga (hay glitches, no fallo de
  carga), luego hoy no muerde; pero el juego real nunca pasa la puerta.
- Síntoma si mordiera: fallo de `dlopen` (no glitch) o, en el peor caso débil-a-NULL, crash —
  por eso no entra en el top-3.
- Diff mínimo (solo-Android): `android/build-apk.sh`, tras el bloque `if [[ -n "$GAME" ]]`
  (líneas 105-111):
  - Después: `unresolved="$(llvm-nm -D --undefined-only "$GAME" | awk '$1=="U" && $2 !~ /@/ {print $2}')"`
    + fallo si no vacío (copiar el bloque de `build_android_fixture.sh:91-96`).
  - Alcance macOS: nulo.

## H6 — Clase "imports que el host no exporta": CERRADA por construcción (verificación, confianza alta)

Enumeración exhaustiva de lo que un `.o` levantado puede importar, con su proveedor:

| Símbolo indefinido en el juego | Proveedor | Evidencia |
|---|---|---|
| `ma_guest_base` (dato) | host, `visibility("default")` | `host/src/guest_memory.cpp:10`; `guest_intrinsics.c:8` lo declara `extern` (C, sin mangling) |
| `__remill_function_call` | host | `host/src/dispatch.cpp:422-436` (enruta no-tail a `call_fast`/`dispatch`) |
| `__remill_jump` | host | `dispatch.cpp:442-445` |
| `__remill_missing_block` | host (trazas delegadas `compile.cpp:127`, stubs `lift.cpp:159-166`) | `dispatch.cpp:447-450` |
| `__remill_error` | host | `dispatch.cpp:452-460` |
| `__remill_sync/async_hyper_call` | host | `dispatch.cpp:462-496` (CPUID/RDTSC/segmentos) |
| `__ma_mid_hook` | host | `dispatch.cpp:438-440`; declarado en `ir_fixups.cpp:837` |
| `__remill_read/write_memory_*`, `__remill_*_f80/f128`, `__remill_undefined_*`, `__remill_barrier/atomic_*`, `__remill_fpu_*`, `__remill_*_io_port_*`, `__remill_x86_set_segment_*`, `__remill_function_return` | `guest_intrinsics.c` enlazado por shard (`compile.cpp:199-208`) e internalizado (`compile.cpp:90-103`, prefijos `__remill_`/`ma_`) | `runtime/recomp/guest_intrinsics.c:13-227` |
| `ma_functable`, `ma_functable_count` | definido en el propio juego (`lift.cpp:178-181`) | leído por `dispatch.cpp:153-164` vía `dlsym` |
| `memcpy/memset/memmove`, libm (`sin/cos/pow/...`), `ldexp` | NDK (driver clang en `main.cpp:382-391`) | versionados bionic; el gate del fixture los exige (`build_android_fixture.sh:91-96`) |

Cierre mecánico: `link_android` añade `-Wl,--no-undefined` solo cuando hay `--host-lib`
(`main.cpp:398-401`), y el flujo real siempre lo pasa (`build-game-apk.sh:53`). Un import
huérfano **rompe el enlace**; no puede manifestarse como glitch. El riesgo vivo no es la
ausencia (H6) sino la duplicidad (H1).

## H7 — Barrido Mach-O colado en la ruta Android: confinado (verificación, confianza alta)

- `target.hpp:23-26`: triples separados (`arm64-apple-macosx26.0.0`/`apple-m1` vs
  `aarch64-unknown-linux-android`/`generic`); `target_triple()` añade la API
  (`target.hpp:59-62`). El vendor `unknown` normaliza al mismo triple que el clang del NDK;
  el flujo fixture lo demuestra cargando en bionic real (`check-host-bionic.sh:90-110`).
- Restos Mach-O, todos inalcanzables con `--target android-aarch64` (`main.cpp:407-409`):
  `#include <mach-o/dyld.h>` tras `#if defined(__APPLE__)` (`main.cpp:4-8`, `self_path`
  en `158-186`), `find_linker`/`ld64.lld` (`main.cpp:266-274`), rama `link_dylib` con stub
  `libSystem.tbd` + `-undefined dynamic_lookup` (`main.cpp:405-437`, stub en `425-429`).
- `runtime/recomp/CMakeLists.txt:9-32` compila `guest_intrinsics.c` (fuente portable, sin
  `#ifdef` Apple) con `-target aarch64-linux-android${API} --sysroot NDK`; la rama macOS
  (`34-47`, `xcrun`) no se ejecuta con el preset `linux-dev` (`CMakePresets.json:33-35`).
- Riesgo residual menor (ruido, no glitch): el por defecto es macOS en dos sitios
  (`CompileOptions::target = Target::MacOS` en `compile.hpp:17`;
  `parse_target_opts` usa `"macos"` en `main.cpp:112`). Un `sa-recomp compile/link` manual sin
  `--target` genera/espera Mach-O y LLD lo rechaza en el enlace. Diff cosmético opcional:
  exigir `--target` explícito (falla con `usage()` + código 64 como en `main.cpp:521-524`).
  Alcance macOS: nulo si solo se toca la rama Android.

## Descartados con evidencia (para no reabrirlos)

- Páginas 16 KiB del vivo V2244: `reserve_guest_space` (`guest_memory.cpp:57-70`) reserva con
  base alineada a 4 GiB y ventana `[0x10000, 0xFFFF0000)`; ambos extremos y el tamaño
  (`0xFFFE0000`) son múltiplos de 16 KiB ⇒ `mprotect` válido en 4K y 16K. La portable además
  redondea (`guest_mem_portable.cpp:63-67`). El `mprotect` del modo shadow (`shadow.cpp:178,211`,
  `kTrackLow/High` en `33-34`) también es múltiplo de 16K — y el modo shadow es opt-in
  (`main.cpp:408-410`), inactivo en juego normal.
- `max-page-size` del juego: el host fija `-z max-page-size=16384` (`host/CMakeLists.txt:143`);
  el juego no lo fija (`main.cpp:382-391`) pero como el juego CARGA en el dispositivo, sus
  `LOAD p_align` fueron aceptados; un desalineamiento daría fallo de instalación, no glitches.
- `GUEST(a) = ma_guest_base + (uint32_t)(a)` (`guest_intrinsics.c:11`) y
  `mem::ptr(uint32_t)` (`guest_memory.hpp:30`): la suma puntero + `uint32_t` extiende a cero
  por semántica C en ambas plataformas; la portable lo hace explícito
  (`ma_android_guest_mem.h:44`). Sin `sign-extension` en la ruta caliente.
- Contaminación x87↔SSE vía FPCR (el CW x87 y el MXCSR comparten FPCR en ARM): bug real pero
  **compartido** macOS/Android; el backend macOS es el conocido-bueno, luego no es diferencial.
- LLVM 22 (macOS) vs 23 (`linux-dev`): con `-ffp-model=strict` + `-fno-math-errno`
  (`runtime/recomp/CMakeLists.txt:26`, `build_android_fixture.sh:54-56`) el FP es determinista
  entre versiones salvo bug de codegen; verificar con `clang --version` en ambos flujos si se
  agota todo lo demás.
- `-static-libstdc++` duplicado juego+host (`main.cpp:386`, `host/CMakeLists.txt:131`):
  la libc++ del NDK se compila con visibilidad oculta ⇒ símbolos locales por DSO, sin
  interposición. Bloat, no corrupción.
- `clang`→`clang++` (`main.cpp:379-381`): en el flujo real el driver es `clang` pelado y la
  conversión aplica; solo un `--android-clang` con nombre de wrapper triple la saltaría
  (enlace igual en la práctica: `-static-libstdc++` va explícito).
- Símbolos `sub_*` globales exportados por miles + `.eh_frame` por
  `enable_guest_unwinding` (`ir_fixups.cpp:937-964`): coste de carga/memoria, sin efecto en
  corrección. `__chkstk`/stack-probes: ausentes ⇒ el propio `--no-undefined` lo garantiza.

---

## Las 3 causas más probables (no cubiertas por shadow-glitch / d3d9-shared-audit / gles-vs-metal)

1. **H1 — `ma_guest_base` ligado a una copia privada del juego en bionic.** Único mecanismo
   del tema que explica corrupción *global y silenciosa* (matrices, sombras, objetos sueltos)
   con el juego por lo demás funcional. El gate que lo descarta existe para la fixture
   (`android_bionic_gamelib_runner.c:37-43`, `check-host-bionic.sh:90-110`) pero **nunca se ha
   corrido contra `libgta_sa_native.so` real**. Primer paso: correrlo.
2. **H2 — Región de protección interpretada solo en Android (`--interpret-over 2000000`,
   `build-game-apk.sh:53`).** Divergencia de estado inicial garantizada por construcción entre
   los dos backends; la región inspeccionada (CPUID/RDTSC/antidebug) es justo la más sensible
   a diferencias intérprete-vs-compilado. Descartar por logs antes de tocar render.
3. **H3 — FPCR sin normalizar en el hilo `"sa-game"` de ART.** Diferencia real de ABI de hilos
   macOS-vs-Android; el mapeo x87→FPCR (`guest_intrinsics.c:202-214`) y la rebaja f80→double
   (`guest_intrinsics.c:31-98`) son sensibles a FZ/redondeo. Falsificador de 2 líneas y fix de
   1 línea, todo en `host/src/platform/android_entry.cpp` (Android-only, macOS intacto).
