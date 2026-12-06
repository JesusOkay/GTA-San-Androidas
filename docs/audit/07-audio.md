# Auditoría 07 — Audio Android (AAudio), `platform/clock.hpp` y ritmo de simulación

- Fecha (UTC): 2026-12-05. Dispositivo de referencia: vivo V2244, Android 15/API 35, Adreno 619.
- Alcance asignado: `host/src/audio/output_android.cpp` (AAudio), `host/src/platform/clock.hpp` y su
  relación con el ritmo de simulación. Comparativa contra el backend macOS (`host/src/audio/output.mm`).
- Método: solo lectura (sin adb, sin rebuild, sin editar nada existente). Fuentes primarias citadas
  como `archivo:línea` con símbolos concretos.
- Documentos previos (no se repiten, por encargo): `docs/shadow-glitch.md`, `docs/d3d9-shared-audit.md`
  (hipótesis H-A/H-B/H-C falsificadas con logs: 249 draws DECR/cull=2 y 246 INCR/cull=3, 0 shader
  failed / framebuffer incomplete), `docs/gles-vs-metal.md` (D-01..D-23; D-18 y D-21/D-22/D-02 ya
  integrados). Todo lo de abajo es material NUEVO, del dominio audio/relojes.
- Archivos leídos para este informe: `host/src/audio/output_android.cpp:1-271`,
  `host/src/audio/output.mm:1-338`, `host/src/audio/output.hpp:1-21`, `host/src/audio/mix.cpp`,
  `host/src/audio/mix.hpp`, `host/src/audio/stream.cpp:1-86`, `host/src/audio/stream.hpp:1-33`,
  `host/src/win32/dsound.cpp:1-747` (en especial `render:498-522`, `play_cursor:88-95`,
  `write_cursor:96-102`, `direct_sound_create8:726-733`), `host/src/win32/kernel32.cpp:47-52,389-399`,
  `host/src/win32/small_modules.cpp:66-70,195-205`, `host/src/dispatch.cpp:124`,
  `host/src/platform/clock.hpp:1-30`, `host/src/platform/window_android.cpp`,
  `host/src/platform/android_bridge.h`, `host/src/platform/android_entry.cpp`,
  `host/src/platform/android_jni.cpp:27`, `host/src/native/silentpatch.cpp:1117-1170`
  (`configured_frame_limit`, `frame_pacing`), `host/src/media/movie.cpp:81-112` + `movie.hpp:37`,
  `host/src/gfx/d3d9.cpp:1631-1669` (`dev_present`), `host/src/main.cpp:242`,
  `android/.../GameActivity.java:177-267` (`startGame`, `onResume`, `onPause`).

## Resumen comparativo macOS ↔ Android (base fáctica común a los hallazgos)

| Aspecto | macOS (`output.mm`) | Android (`output_android.cpp`) |
|---|---|---|
| Tasa/formato | Fija `kRate=48000` (`output.mm:26`), pero **impuesta** al `AudioUnit` vía `AudioUnitSetProperty` (`output.mm:158-168`): el SO re-muestrea, casi nunca hay fallback por formato | Fija `kRate=48000` (`output_android.cpp:28`); si `AAudioStream_getSampleRate/Format/ChannelCount` no es exactamente `48000/float/2`, se **rechaza el stream** (`output_android.cpp:185-193`) y se cae al hilo fallback |
| Reloj de emergencia | `fallback_loop` idéntico: 480 frames (`kFallbackFrames`, `output.mm:27`), `sleep_until` + 10 ms, recuperación `next=now` si atraso >200 ms (`output.mm:190-203`) | Idéntico (`output_android.cpp:105-118`). **No es una divergencia**: ambos derivan de `steady_clock`, no del reloj de audio |
| Suspensión sleep/foco | `suspended` (`output.mm:42`), `set_suspended:243-252`, `watch_system:254-282` (sleep/wake + cambio de dispositivo CoreAudio); `reopen_locked:220-231` detiene el fallback si `suspended` | **No existe**: sin campo `suspended`, sin `watch_system`, sin llamada desde `onPause/onResume`. Solo `error_callback:146-158` reabre ante error de stream |
| Cambio de dispositivo | Listener CoreAudio proactivo (`output.mm:259-264`) + `reopen(why)` logueado (`output.mm:233-241`) | Reactivo: AAudio desconecta el stream y `error_callback` reabre en hilo detached (`output_android.cpp:143-158`) |
| Contador de frames mezclados | `rendered` (`output.mm:47`, `fetch_add` en `produce:85`); hoy nadie lo lee (grep: solo se incrementa) | **No existe** |
| Clamp de salida | Doble: en `produce:82-84` y de nuevo al capturar `lrint(clamp(...))` (`output.mm:93`) | Simple: solo en `produce:82-84`; la captura hace `lrint(buffer[i]*32767)` directo (`output_android.cpp:90-93`) |
| Reloj del juego (ambas plataformas, sin cambios) | `tick_ms` (`kernel32.cpp:49-52`), `time_ms` (`small_modules.cpp:66-70`), `QueryPerformanceCounter = now_ns()/100` con frecuencia fija 10 MHz (`kernel32.cpp:390-399`), `rdtsc = monotonic_ns()*2` (`dispatch.cpp:124`); todo deriva de `platform::monotonic_ns()` (`clock.hpp:15-27`, `CLOCK_MONOTONIC` en no-Apple) | Igual |
| Limitador de frames | `frame_pacing` con `steady_clock` (`silentpatch.cpp:1128-1170`) | Igual (código compartido). `GameActivity.java:188-194` pasa `--skip-intro` + `frame_limit=60` y luego `CLASSIC_DEFAULTS` (`GameActivity.java:60-86`) incluye `frame_limit=30`; el valor efectivo depende del orden de `--set` (último gana) |
| Present/bucle | `dev_present` → `present()` + `pump_events()` (`d3d9.cpp:1631-1658`) | Igual (compartido); el foco llega como estado (`window_android.cpp:67-72,216-220,333-349`), no como evento |

## H1 (confianza: alta) — Android no suspende el motor de audio al perder foco o dormir; macOS sí

- **Qué hace macOS**: `Output::suspended` (`output.mm:42`) + `set_suspended(bool)` (`output.mm:243-252`)
  detiene el `AudioUnit` (`close_unit:135-143`) y el fallback (`stop_fallback:205-211`);
  `watch_system` (`output.mm:254-282`) lo conecta a `NSWorkspaceWillSleepNotification/DidWake` y al
  cambio de dispositivo por defecto. `reopen_locked` (`output.mm:220-231`) no reabre nada mientras
  `suspended` sea cierto. Reloj de audio y reloj de simulación se congelan juntos.
- **Qué hace Android**: no hay campo `suspended`, ni `set_suspended`, ni `watch_system` en
  `output_android.cpp:38-48`. `GameActivity.onPause` (`GameActivity.java:262-267`) solo llama a
  `nativeSetFocus(false)` → `ma_host_android_set_focus` (`window_android.cpp:216-220`, vía
  `android_jni.cpp:27`), que únicamente registra estado de foco entregado en `pump_events`
  (`window_android.cpp:333-356`). El stream AAudio (o el fallback) **sigue produciendo** y por tanto:
  - `Buffer::position` sigue avanzando en `win32::render` (`dsound.cpp:498-522`, vía
    `mix_voice(..., b->position)` en `dsound.cpp:514-517`) mientras el juego está en background;
  - `Stream::data_` de películas se sigue drenando en `Stream::mix` (`stream.cpp:38-64`) mientras
    `Movie::advance` (`movie.cpp:99-107`) está parado (su `last_` es `steady_clock` y el `decode`
    deja de correr) → al volver, audio y vídeo de la intro/cutscene nacen desfasados;
  - `GetCurrentPosition` (`dsound.cpp:156-165`, deriva de `play_cursor:88-95`) pega un salto hacia
    adelante al reanudar; las voces que el juego creía sonando aparecen como `playing=false`
    (`dsound.cpp:514-516`), y el juego las reinicia o las deja caer.
- **Síntoma visual esperado**: no es un artefacto de píxel; es un **salto de simulación al reanudar**
  (objetos, partículas, "cosas sueltas" que aparecen en otro sitio, animaciones que se saltan un tramo)
  más cortes de audio. El usuario lo describe igual: "glitches por todas partes" tras tocar el teléfono
  (notificación, gesto, apagado de pantalla, picture-in-picture). En sombras concretamente: un salto de
  `position`/tiempo entre dos `Present` consecutivos hace que las light pools se evalúen con un `delta`
  anómalo un frame → parpadeo de un frame, indistinguible de un glitch de sombra.
- **Falsificador barato** (para quien tenga el dispositivo; yo no ejecuto adb): reproducir con logcat
  filtrado por `MacAndreas`: provocar `focus lost` (`[WINDOW] focus lost`, `window_android.cpp:354`) y
  comparar `GetCurrentPosition` antes/después — si avanza durante el background, H1 confirmada. Variante
  sin instrumentar: `--audio-capture out.wav` (soportado en `main.cpp:244-245` y
  `output_android.cpp:232-241`) + `onPause` de 10 s: el WAV debe contener 10 s de mezcla si H1 es cierta
  (en macOS contendría silencio/gap por `suspended`).
- **DIFF MÍNIMO exacto** (solo Android; **no toca macOS**):
  - Archivo: `host/src/audio/output_android.cpp`, struct `Output` (`output_android.cpp:38-48`) y
    `reopen_locked` (`output_android.cpp:205-216`).
  - Antes:
    ```cpp
    struct Output {
        ...
        std::atomic<bool> reopen_pending{false};
        Capture capture;
    };
    ...
    void reopen_locked(Output& o) {
        close_stream(o);
        if (o.options.clockless) {
    ```
  - Después:
    ```cpp
    struct Output {
        ...
        std::atomic<bool> reopen_pending{false};
        bool suspended = false;  // bajo o.mutex, como en output.mm:42
        Capture capture;
    };
    ...
    void set_suspended(Output& o, bool suspended) {  // espejo de output.mm:243-252
        o.suspended = suspended;
        reopen_locked(o);
    }
    void reopen_locked(Output& o) {
        close_stream(o);
        if (o.suspended || o.options.clockless) {
    ```
    más un JNI `ma_host_android_set_audio_suspended(int)` (en `android_jni.cpp`, junto a
    `nativeSetFocus` en `android_jni.cpp:27`) invocado desde `GameActivity.onPause/onResume`
    (`GameActivity.java:254-267`). Alternativa aún menor sin JNI nuevo: reutilizar el foco existente
    (`ma_host_android_set_focus`) y suspender cuando `focused==false`; pero eso cambiaría la semántica
    de foco del juego, por eso se propone el JNI dedicado.

## H2 (confianza: alta) — Formato "todo o nada" en `open_stream`: si el dispositivo no concede exactamente 48 kHz/float/stereo, todo el audio cae al hilo de `steady_clock`

- **Qué hace macOS**: `open_unit` (`output.mm:145-188`) **impone** `mSampleRate=kRate` y el formato
  (`output.mm:158-168`) al `AudioUnit`; CoreAudio re-muestrea. El fallback de 10 ms
  (`output.mm:190-203`) solo se usa sin dispositivo o en modo `silent/clockless`.
- **Qué hace Android**: `open_stream` (`output_android.cpp:160-203`) pide `kRate`/float/stereo con
  `PERFORMANCE_MODE_LOW_LATENCY` (`output_android.cpp:171`) y **rechaza** lo concedido si difiere
  (`output_android.cpp:185-193`), cayendo a `start_fallback` (`output_android.cpp:214`). En un vivo
  V2244 con ruta BT SCO, efectos Dolby/EQ del sistema o `content_type` re-enrutado, AAudio puede
  conceder otra tasa → el juego entero (que cree que `output_rate()==48000`,
  `output_android.cpp:265`) corre sobre `fallback_loop` (`output_android.cpp:105-118`), cuyo reloj es
  `steady_clock` con corrección de salto (`next=now` si atraso >200 ms, `output_android.cpp:113-115`).
- **Síntoma esperado**: doble. (a) Auditivo: pitch/tempo erróneo si la tasa real difiere, o micro-cortes
  cuando el governor térmico retrasa el hilo fallback (el `sleep_until` no es RT). (b) De simulación: el
  juego sondea `GetCurrentPosition`/`GetStatus` (`dsound.cpp:156-165,224-235`) para temporizar streaming,
  diálogos y cutscenes; esos cursores derivan de `Buffer::position`, avanzada **solo** en `produce`
  (`dsound.cpp:514-517` vía `render`, llamado desde `data_callback:98-101` o `fallback_loop:110`).
  Reloj de audio ≠ `QueryPerformanceCounter`/`timeGetTime` (`kernel32.cpp:389-399`,
  `small_modules.cpp:196`): divergen de forma silenciosa y el juego toma decisiones distintas que en macOS.
- **Falsificador barato**: buscar en logcat la línea de `output_android.cpp:200-201`
  (`[AUDIO] AAudio output, ...`) frente a la de `output_android.cpp:188-189`
  (`[AUDIO] AAudio granted %d Hz fmt %d ch %d, need 48000 Hz float stereo`). Si aparece la segunda, H2
  es la causa con probabilidad ~1. Si aparece la primera, H2 queda falsificada para esa ruta de audio
  (probar también con auriculares BT conectados).
- **DIFF MÍNIMO exacto** (solo Android; **no toca macOS**):
  - Archivo: `host/src/audio/output_android.cpp`, `open_stream` (`output_android.cpp:160-203`).
  - Opción A (mínima, recomendada): reintentar sin exigir baja latencia antes de rendirse al fallback —
    antes:
    ```cpp
        AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    ```
    después: si el primer `openStream` falla o el formato es rechazado, reintentar con
    `AAUDIO_PERFORMANCE_MODE_NONE` (el sistema sí re-muestrea en esa ruta en la mayoría de HALs) y solo
    entonces caer a `start_fallback`. Todo dentro de `open_stream`; ninguna firma cambia.
  - Opción B (correcta pero mayor): aceptar la tasa concedida y pasarla como `rate` a `render`/`mix_streams`
    (hoy reciben `kRate` fijo vía `produce:75-96`). Requiere guardar `o.actual_rate` y usarlo en
    `data_callback` y `fallback_loop`. Sigue siendo solo `output_android.cpp`, pero cambia el invariante
    `output_rate()==48000` que el juego puede asumir.

## H3 (confianza: media-alta) — Ventana de silencio total en cada cambio de dispositivo: ni stream ni fallback producen mientras se reabre

- **Qué hace macOS**: el cambio de dispositivo pasa por `reopen(why)` logueado (`output.mm:233-241`)
  en `dispatch_queue` serial (`output.mm:255`), y el gap es solo `close_unit`+`open_unit`.
- **Qué hace Android**: AAudio deja de invocar `data_callback` al desconectar; `error_callback`
  (`output_android.cpp:146-158`) delega a un hilo detached que toma `o.mutex` y ejecuta `reopen_locked`
  (`output_android.cpp:205-216`): `close_stream` (`AAudioStream_requestStop`+`close`, bloqueantes,
  `output_android.cpp:135-141`) + `open_stream` completo (builder+open+start, `output_android.cpp:160-203`).
  Durante todo ese intervalo **cero frames**: ni AAudio ni fallback (el fallback solo arranca si el open
  fracasa, al final). Mientras tanto `tick_ms/timeGetTime/QPC` (`kernel32.cpp:49-52,390-399`)
  siguen avanzando → el juego mide tiempo que el audio no vivió.
- **Síntoma esperado**: al conectar/desconectar auriculares o BT (o al cambiar de altavoz a llamada):
  bache de audio + salto de `play_cursor`/`write_cursor` (`dsound.cpp:88-102`) → bucles que se cortan y
  efectos que se disparan tarde. Un frame posterior a un gap largo también puede presentar con estado de
  partículas/sombras evaluado con `dt` anómalo (mismo mecanismo que H1, menor magnitud).
- **Falsificador barato**: `--audio-capture` + conectar/desconectar auriculares: el WAV mostrará el hueco
  (duración del `open_stream` en el hilo detached). En logcat: `[AUDIO] stream error ...; reopening`
  (`output_android.cpp:148`) sin `[AUDIO] AAudio output` posterior durante cientos de ms.
- **DIFF MÍNIMO exacto** (solo Android; **no toca macOS**):
  - Archivo: `host/src/audio/output_android.cpp`, `reopen_locked` (`output_android.cpp:205-216`).
  - Antes:
    ```cpp
    void reopen_locked(Output& o) {
        close_stream(o);
        if (o.options.clockless) {
            stop_fallback(o);
            return;
        }
        if (!o.options.silent && open_stream(o)) {
            stop_fallback(o);
        } else {
            start_fallback(o);
        }
    }
    ```
  - Después:
    ```cpp
    void reopen_locked(Output& o) {
        start_fallback(o);  // el reloj de mezcla no se detiene durante el gap...
        close_stream(o);
        if (o.options.clockless) {
            stop_fallback(o);
            return;
        }
        if (!o.options.silent && open_stream(o)) {
            stop_fallback(o);  // ...solo se para si el stream vive
        }
        // si el open falla, el fallback ya está corriendo: sin ventana de silencio
    }
    ```
    Nota: `start_fallback` es idempotente (`output_android.cpp:127-133`, retorna si ya hay hilo), así que
    el cambio es seguro y de 3 líneas. Efecto secundario a vigilar: durante el gap se mezcla dos veces el
    mismo intervalo lógico (fallback + nada de AAudio) — no hay doble sonido porque el stream está
    desconectado; solo avanza `position`, que es exactamente lo que se quiere (reloj continuo).

## H4 (confianza: media) — El callback AAudio comparte `g_mutex` con el hilo de juego durante todo el mix

- **Qué hace macOS**: idéntico diseño — `win32::render` (`dsound.cpp:498-522`) toma `g_mutex`
  (`dsound.cpp:31`, `std::recursive_mutex`) y lo mantiene mientras mezcla **todos** los buffers vivos
  (`dsound.cpp:501-518`) y `Stream::mix` toma además `registry().mutex` (`stream.cpp:80-84`) con el orden
  de locks `g_mutex` → `registry` → `Stream::mutex_`. El callback CoreAudio también lo sufre.
- **Qué hace Android**: lo mismo, pero el callback es de AAudio `LOW_LATENCY` (`output_android.cpp:171`),
  prioritario y con bursts que en el SoC del V2244 compiten con el governor térmico; y el hilo de juego
  llama a `Lock/Play/Stop/GetCurrentPosition` (todas con `std::lock_guard lock(g_mutex)`,
  p. ej. `dsound.cpp:264,321,157`) en el camino crítico de `Present`
  (`dev_present:1631-1658` → `pump_events`, scripts, streaming). Cada colisión retrasa un `Present` →
  el `frame_pacing` (`silentpatch.cpp:1155-1165`, `sleep_until`+spin) se desfasa un periodo → **tirón de
  un frame** que el ojo lee como parpadeo (sombras incluidas).
- **Síntoma visual esperado**: micro-stutter periódico correlacionado con densidad de voces (más voces =
  sección crítica más larga), no con complejidad de dibujado. Distinguible de un glitch de sombras real
  porque afecta a todo el frame (present tardío), no a un draw concreto.
- **Falsificador barato**: instrumentación temporal sin adb por mi parte; para quien tenga el dispositivo:
  medir la duración de `win32::render` (`dsound.cpp:498`) y de `GetCurrentPosition` (`dsound.cpp:156`)
  con `monotonic_ns` y contar colisiones >2 ms durante una escena con muchas voces. Si no hay colisiones,
  H4 queda falsificada. (No propongo dejar esa instrumentación en el árbol: es de diagnóstico.)
- **DIFF MÍNIMO exacto** — **advertencia: tocaría código compartido (`host/src/win32/dsound.cpp`) y por
  tanto afectaría a macOS; se documenta pero NO se recomienda como primer cambio**:
  - Archivo: `host/src/win32/dsound.cpp`, `render` (`dsound.cpp:498-522`).
  - Idea (no aplicar sin `reviewer` + tests, viola "preferir cambios solo en renderer_gles.cpp" y el
    alcance de interfaz mínima): bajo `g_mutex`, copiar los `Voice` + posiciones a un vector local y
    soltar el lock; mezclar (`mix_voice`, `spatial_gains`, `pan_gains`, `db_gain`) fuera del lock;
    re-tomar el lock solo para publicar `position/playing`. Alternativa que **sí** es solo-Android y se
    prefiere: en `open_stream` pedir un burst mayor (o `PERFORMANCE_MODE_NONE`) para reducir la frecuencia
    de callbacks y con ello la tasa de colisiones — a costa de latencia, irrelevante frente a un parpadeo.

## H5 (confianza: media-baja) — Tres bases de tiempo que solo coinciden mientras nada duerme

- **Hecho**: el juego lee el tiempo por `CLOCK_MONOTONIC` (`tick_ms`/`time_ms`/`QPC`/`rdtsc`:
  `kernel32.cpp:47-52,390-399`, `small_modules.cpp:66-70`, `dispatch.cpp:124`,
  `clock.hpp:15-27` — que **no avanza en deep sleep**, según el propio comentario de `clock.hpp:13-14`);
  el `frame_pacing` y el `fallback_loop` usan `steady_clock` (`silentpatch.cpp:1129`,
  `output_android.cpp:108`); y el audio en vivo usa el reloj del stream AAudio (posición de frames).
  En Android estos tres relojes tienen distinto comportamiento ante Doze/thermal-throttle/sleep parcial.
  `frame_pacing` solo se re-sincroniza si `now - next_frame > period*2` (`silentpatch.cpp:1157-1159`):
  un desfase menor se **come** comprimiendo `dt` de simulación en los frames siguientes.
- **Diferencia con macOS**: allí el sleep congela el audio (`set_suspended`, H1), así que al despertar,
  reloj de juego y reloj de audio están de acuerdo en que "no pasó tiempo". En Android el audio (o su
  fallback `steady_clock`) siguió corriendo mientras `CLOCK_MONOTONIC` se comportó distinto → al volver,
  el juego cree que pasó `T1` y el audio que pasó `T2≠T1`.
- **Síntoma esperado**: tras cualquier transición de energía, 1-2 s de simulación "acelerada" o
  "a saltos" (física, animaciones, sombras que parpadean al re-evaluarse con `dt` comprimido).
- **Falsificador barato**: loguear `QueryPerformanceCounter` vs `frame()` de `dev_present`
  (`d3d9.cpp:1638`) antes/después de apagar 10 s la pantalla: si el número de frames presentados no cuadra
  con el QPC transcurrido, hay divergencia de relojes.
- **DIFF MÍNIMO**: ninguno propuesto (cualquier normalización de relojes tocaría `clock.hpp`,
  `silentpatch.cpp` o `dsound.cpp`, todos compartidos con macOS). Se deja como restricción de diseño a
  vigilar; la mitigación práctica es H1 (suspender el audio igual que macOS).

## H6 (confianza: baja como causa, útil como diagnóstico) — Falta el contador `rendered`

- **Qué hace macOS**: `o.rendered.fetch_add(frames)` en cada `produce` (`output.mm:85`), declarado en
  `output.mm:47`. Hoy nadie lo consume (verificado por grep en todo el árbol), pero es el único reloj
  absoluto del mixer: permitiría distinguir "el callback no fue invocado" (underrun/hw) de "el juego no
  presentó" (stall de GPU).
- **Qué hace Android**: no existe (`output_android.cpp:38-48` no lo declara, `produce:75-96` no lo toca).
- **Síntoma**: ninguno directo; es deuda de observabilidad. Sin él, los baches de H2/H3 son indistinguibles
  en un log.
- **Falsificador/uso**: exponerlo en el `[D3D9] frame %llu` de `dev_present` (`d3d9.cpp:1642-1651`) o en la
  línea `[AUDIO]` y correlacionar frames mezclados vs frames presentados.
- **DIFF MÍNIMO** (aditivo, solo Android; **no toca macOS**): añadir
  `std::atomic<uint64_t> rendered{0};` a `Output` (`output_android.cpp:38-48`) y
  `o.rendered.fetch_add(frames, std::memory_order_relaxed);` al final de `produce`
  (`output_android.cpp:75-96`, donde `output.mm:85` lo tiene). Sin lectores, riesgo cero.

## H7 (confianza: baja) — Clamp simple + `lrint` sin saneado de NaN en la ruta de captura

- **Qué hace macOS**: `produce` clamp a [-1,1] (`output.mm:82-84`) **y** la captura vuelve a clampar al
  convertir (`lrint(clamp(...))`, `output.mm:93`).
- **Qué hace Android**: un solo clamp (`output_android.cpp:82-84`); la captura convierte directo
  (`lrint(buffer[i]*32767)`, `output_android.cpp:90-93`). Con muestras finitas es equivalente, pero si
  algún `mix_voice`/`Stream::mix` entrega NaN (puntero `mem::ptr(b->storage)` corrupto tras `realloc` en
  `buf_lock`/`DuplicateSoundBuffer`, `dsound.cpp:237-261,687-701`), `lrint(NaN)` es UB y típicamente un
  pico a full-scale: **pop violentísimo** que el usuario percibe como "glitch" (auditivo). No mueve un
  píxel, pero un pop a volumen alto en un altavoz de teléfono se reporta igual que un glitch.
- **Falsificador barato**: `--audio-capture out.wav` y buscar muestras consecutivas a ±32767 sin ataque
  previo; o compilar con `-fsanitize=float-cast-overflow` la ruta de captura en desktop.
- **DIFF MÍNIMO** (solo Android; **no toca macOS**): en `produce` (`output_android.cpp:90-93`), antes:
  ```cpp
  c.scratch[i] = static_cast<int16_t>(std::lrint(buffer[i] * 32767.0f));
  ```
  después (espejo de `output.mm:93`):
  ```cpp
  c.scratch[i] = static_cast<int16_t>(std::lrint(std::clamp(buffer[i], -1.0f, 1.0f) * 32767.0f));
  ```
  (La mezcla en vivo ya está clampada; esto solo blinda la captura y, por simetría, documenta el invariante.)

## Descartado / impacto acotado (para que no se re-investigue)

- `fallback_loop` idéntico en ambas plataformas (`output.mm:190-203` vs `output_android.cpp:105-118`):
  no es divergencia. El riesgo real es **llegar** al fallback (H2/H3), no su código.
- `Movie::play/pause/advance` (`movie.cpp:81-112`, reloj `steady_clock` en `movie.hpp:37`, tope
  `plm_decode(..., 0.25)` en `movie.cpp:107`): el desync pared-vs-callback existe, pero
  `GameActivity.java:188` pasa `--skip-intro` y `native.skip_logos=true`, así que en Android casi no hay
  películas. Relevante solo si se desactivan esos flags.
- Modos `silent`/`clockless` (`output.hpp:10-14`, `main.cpp:242` `--no-audio`, `movie.cpp:86`
  `start_output(nullptr, ...)`): el `render==nullptr` está contemplado (`produce` lo salta,
  `output_android.cpp:78-80`); el `clockless` detiene el fallback a propósito (`output_android.cpp:207-210`).
  No son bugs, pero implican que con `--no-audio` el "reloj de audio" del juego se para mientras QPC sigue:
  cualquier prueba con `--no-audio` invalida conclusiones sobre ritmo.

## Las 3 causas más probables de glitches NO cubiertas por los documentos previos

1. **Motor de audio huérfano en background/foco perdido (H1).** Es la única divergencia estructural
   macOS↔Android de este dominio: macOS congela audio y simulación juntos (`set_suspended`,
   `output.mm:243-252`); Android deja el mixer corriendo mientras el juego duerme. Al reanudar, los
   cursores DirectSound han viajado al futuro y la simulación da un salto — "cosas sueltas" y un frame de
   sombras evaluado con `dt` anómalo. Encaja con un reporte intermitente ("por todas partes", no un draw
   concreto) y con un teléfono real (notificaciones, gestos, pantalla que se apaga).
2. **Caída silenciosa al reloj de `steady_clock` (H2) + ventana de silencio en cada cambio de ruta (H3).**
   Si el V2244 no concede 48 kHz/float/stereo, o cada vez que se conecta/desconecta audio, el reloj que
   alimenta `GetCurrentPosition` deja de ser el hardware y pasa a ser `sleep_until`+`next=now`: pitch
   erróneo, pops, bucles que se reinician y cutscenes que se desincronizan del QPC. Un `grep` a
   `[AUDIO] AAudio granted` en logcat la confirma o la falsifica en un minuto.
3. **Contención del callback AAudio (RT) con el hilo de juego por `g_mutex` (H4).** Con muchas voces, el
   mix bajo lock retrasa `Present` un periodo del `frame_pacing` → stutter global de un frame que se
   percibe como parpadeo (sombras incluidas) sin ser un bug de sombras. Es la explicación que mejor
   reconcilia "sombras que parpadean + cosas sueltas" con "0 shader failed / framebuffer incomplete" de los
   documentos previos: el dibujado es correcto, la **presentación** llega tarde.
