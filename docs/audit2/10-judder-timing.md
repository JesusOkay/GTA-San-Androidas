# Auditoría 10 — Judder/timing vs glitch de render (07-audio + 08-input-timing)

- Fecha (UTC): 2026-12-05. Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2.
- Rol: sub-agente de investigación, solo lectura. Responde en español.
- Restricciones respetadas: NO se editó ningún archivo existente, NO se ejecutó `adb`, NO se
  reinició la app, NO se reconstruyó el APK, NO se instaló nada, NO se tocó hardware, NO se delegó.
  Solo se crea este archivo nuevo: `docs/audit2/10-judder-timing.md`.
  Comandos de solo lectura usados: `rg`/`grep`/`sed` con `timeout`, `git status`, `ctest -N`
  (listado previo). Lecturas permitidas: `/tmp/opencode/*.log`, `docs/audit/*.md`,
  `docs/shadow-glitch.md`, `docs/d3d9-shared-audit.md`, `docs/gles-vs-metal.md`.
- Tema asignado: `docs/audit/07-audio.md` (audio huérfano en background, formato AAudio
  todo-o-nada, 3 bases de tiempo) + `docs/audit/08-input-timing.md` (doble limitador
  `sp_frame_pacing` 30 + `eglSwapBuffers` bloqueante, `CLASSIC_DEFAULTS` pone
  `frame_limit=30` mientras un `--set` persistente pone 60). Diseñar UNA corrida que separe
  judder/parpadeo por timing de glitch de render.
- Estado de partida (no se re-analiza, solo se cita): D-18 (`glColorMask(ALL)` antes del reset
  de `State{} tras `draw_light_pools`), D-21 `glDisable(GL_DITHER)`, D-22
  `MIRRORONCE→GL_CLAMP_TO_EDGE`, D-02 cero-inicialización de todos los niveles con
  `GL_EXT_clear_texture`, H-1/17 cero-inicialización también de `GL_DEPTH24_STENCIL8` con
  `GL_DEPTH_STENCIL`/`GL_UNSIGNED_INT_24_8`, R-01 `Ring::wait_for` drena todos los fences del
  lap anterior, R-02 anillo de índices 8→32 MB, R-03 `glFinish()` si expira un fence,
  `debug_callback` que siempre registra `GL_DEBUG_TYPE_ERROR`, `guarded_pow` en `ff.cpp` solo
  rama `Lang::glsl` (MSL byte-idéntico, test `gfx.pow_guard`), contador `[GLES] dsy shader`,
  revertido `GL_DEPTH32F_STENCIL8→GL_DEPTH24_STENCIL8`.
- Falsificado con evidencia real (no se re-propone): H-A/H-B/H-C (246 `INCR`/`cull=3` y 249
  `DECR`/`cull=2` balanceados en `round2-gameplay.log`, 0 `shader failed` / `framebuffer
  incomplete`, ningún clear de stencil con `depth=0`); G-01 (`dFdy` signo invertido, contador
  `dsy` = 0 programas en partida real); centinela magenta negativo en partida real; fallback
  `glBufferSubData` 1.8-2.0 fps inviable retirado; `no vertex buffer bound` 0 apariciones;
  0 errores GL / 0 crashes / 0 `MA_BLOCKER` en la última corrida.
- Evidencia de hardware usada aquí: `/tmp/opencode/round2-gameplay.log` (8763 líneas, partida
  real: 74 programas, 264 draws con `st=1`, 12-25 fps, 6 capturas en frames 1785-1787 y
  2085-2087), `/tmp/opencode/round2-verify.log` (menú, 60 fps, 4 programas),
  `/tmp/opencode/fixes-verify.log`, `/tmp/opencode/final-verify.log`.

## Corrección previa obligatoria a 08 T-01 (lectura de logs, no re-análisis)

`docs/audit/08-input-timing.md:T-01` afirma "doble limitador en serie: pacer a 33.3 ms
(`frame_limit` efectivo 30) + `eglSwapBuffers` bloqueante". La evidencia real de partida lo
matiza de forma decisiva para gameplay:

- `/tmp/opencode/round2-gameplay.log:843`:
  `[SP] frame limiter: 0 fps (silentpatch.frame_limit = 30, menu limiter off)`.
  Idéntico en `fixes-verify.log:839` y `final-verify.log:838`.
- Código: `frame_pacing` (`host/src/native/silentpatch.cpp:1128-1170`) solo duerme si
  `limited==true` (`silentpatch.cpp:1137-1142`: `prefs_limit` en `kPrefsFrameLimiter=0x00ba6794`
  o `forced` en `kForceFrameLimit=0x00a43088`, o el check del motor de audio en
  `kAudioEngineFrameLimitCheck=0x005071d0` sobre `kAudioEngine=0x00b6bc90`). Si
  `limited==false`, `fps` queda `0` (`silentpatch.cpp:1143-1149`) y la rama es
  `next_frame=now` sin dormir (`silentpatch.cpp:1166-1168`). El `fprintf` de
  `silentpatch.cpp:1151-1152` imprime ese `0 fps` con el `choice` entre paréntesis.
- Por tanto en gameplay real (menu limiter `off`, check de audio `false`) el pacer está
  **inoperante aunque `choice==30`**: el único limitador activo es el vsync bloqueante
  (`eglSwapInterval(display_,1)` en `host/src/gfx/renderer_gles.cpp:1501` +
  `eglSwapBuffers` en `renderer_gles.cpp:1568-1569` dentro de `show()` en
  `renderer_gles.cpp:1528-1577`). La contradicción de config 60-vs-30 sigue siendo real
  (ver TJ-01), pero **no produce doble limitador en gameplay**; produce pacer-30 en menú
  (si el menú está limitado) y pacer-0+vsync en gameplay. El batido 33.3 ms vs vsync de
  08 T-01 solo aplica donde `limited==true`.
- El `[GLES] %.1f fps` de `renderer_gles.cpp:1650-1654` lo confirma: menú
  `round2-verify.log` estable 55-60 fps (4 programas), partida 11-50 fps oscilando
  (`round2-gameplay.log`: 59.6 → 50.4 → 35.2 → 25.5 → 11.3 → 18.1 → 12.3 → 19.8 fps).
  Esa varianza con pacer a 0 solo puede venir de tiempo de GPU + espera a vsync, no de un
  periodo 33.3 ms.

Esta corrección no reabre D3 (`d3d9-shared-audit.md:226-231,341-343`, judder genérico
descartado como causa de stencil) ni lo contradice: precisa *cuándo* hay uno o dos
limitadores, y es la base de la corrida única del §4.

## TJ-01 (confianza: alta) — Contradicción 60-vs-30 real, pero con efecto distinto al descrito en 08

### Qué hace el original (macOS/vanilla)

En PC el limitador es el del juego + `SilentPatch`; `mods/settings.yaml:85-88` documenta
`silentpatch.frame_limit` como `choice [30, 60, uncapped]` con `default: 30`, y la nota dice
"With the in-game Frame Limiter on, frames are paced ... at this rate; uncapped leaves only
the display's refresh". En macOS `presentDrawable:` (`renderer_metal.mm:917`) encola sin
bloquear el hilo del juego: el pacer manda.

### Qué hace Android hoy

Tres capas se pisan en este orden, último gana (`host/src/mod_settings.cpp:39-47`, bucle de
`overrides` con `g_values.set`, sin prioridad adicional):

1. `GameActivity.startGame` (`android/app/src/main/java/org/macandreas/android/GameActivity.java:188-192`)
   pone `--skip-intro` + `--set silentpatch.frame_limit=60` (comentario en `:186-187`:
   "SilentPatch's 60 fps pacing") + `--set native.skip_logos=true`.
2. `CLASSIC_DEFAULTS` (`GameActivity.java:60-86`, 72 entradas `[MANIFEST] ... [off]`) se añade
   después (`GameActivity.java:193-195`), e incluye `--set silentpatch.frame_limit=30`
   (`GameActivity.java:71`). Luego el efectivo sin `--es args` es **30**, no 60.
3. El hook de debug (`GameActivity.java:208-215`) añade al final lo que venga en
   `getIntent().getStringExtra("args")` partido por espacios (con sustitución
   `@files→getFilesDir()` en `:213`). Lo que venga en `--es args "--set ..."` gana a todo.
4. Persistencia: además existe `--settings FILE` (`GameActivity.java:205-206`,
   `mod-settings.yaml` en `getFilesDir()`) cargado antes de los overrides en
   `init_mod_settings` (`host/src/mod_settings.cpp:22-48`): `schema→values→overrides`.
   Un valor guardado en ese archivo pierde siempre contra cualquier `--set` de la línea.

`configured_frame_limit()` (`silentpatch.cpp:1117-1126`) mapea `"60"→60`,
`"uncapped"→0`, resto→30. El log decisivo es `silentpatch.cpp:1151-1152` (`[SP] frame
limiter: %d fps (silentpatch.frame_limit = %s, menu limiter %s)`).

### Síntoma esperado

Confusión de diagnóstico, no píxeles: quien lee `GameActivity.java:186-190` cree que la
partida va a 60; el binario va a 30 en menú (si limitado) y a uncapped+vsync en gameplay
(TJ-01 corrección). Cualquier prueba "a 60" sin `--es args` explícito es en realidad "a 30
o a vsync", y cualquier comparación de ritmo entre corridas sin fijar el `choice` es inválida.
No deforma stencil por sí misma; convierte un bug de ritmo en judder mal atribuido.

### Falsificador barato (solo lectura, ya ejecutable en los logs existentes)

```sh
timeout 10 grep -n "\[SP\] frame limiter\|\[GLES\].*fps\|MA_GAME status=STARTING" /tmp/opencode/round2-gameplay.log
# esperado partida real: "[SP] frame limiter: 0 fps (silentpatch.frame_limit = 30, menu limiter off)"
# + línea MA_GAME status=STARTING args=... con "... silentpatch.frame_limit=60 ... silentpatch.frame_limit=30 ..."
timeout 10 grep -n "MA_GAME status=STARTING" /tmp/opencode/*.log
```

Si aparece `0 fps (... = 30, menu limiter off)`, TJ-01 queda confirmado y 08 T-01 queda
matizado a "pacer-30 solo donde `limited==true`". Si apareciera `30 fps (... menu limiter
on)`, habría doble limitador real y 08 T-01 reviviría sin matiz. En los 4 logs aportados
aparece siempre el primer caso en gameplay. Coste ~0, sin dispositivo nuevo.

Test Linux ya existente: ninguno cubre el orden de `--set`; `ctest -N` lista 24 tests y
ninguno es de `mod_settings`/`main.cpp`. No se propone añadirlo aquí (fuera del tema
timing/GPU); la falsificación es el `grep` de arriba.

### DIFF MÍNIMO exacto (solo Android/documentación; NO toca macOS)

Ningún cambio de lógica: es comportamiento de argv, no bug de una línea. El cambio mínimo
es alinear el comentario mentiroso con el efectivo, para que nadie vuelva a leer "60":

- Archivo: `android/app/src/main/java/org/macandreas/android/GameActivity.java`,
  función `startGame` (`GameActivity.java:177-231`).
- Antes (`GameActivity.java:186-190`):
  ```java
  // Defaults for the Android build: straight to the game's own loading
  // screen (no logo/title movies) and SilentPatch's 60 fps pacing.
  ```
- Después:
  ```java
  // Defaults for the Android build: straight to the game's own loading
  // screen (no logo/title movies). NOTE: the "--set silentpatch.frame_limit=60"
  // below is overridden by CLASSIC_DEFAULTS frame_limit=30 (mod_settings.cpp:39-47,
  // last --set wins); effective gameplay pacer is logged by [SP] frame limiter
  // (silentpatch.cpp:1151-1152) and is 0 fps (uncapped, vsync-only) when the
  // in-game limiter is off. Use --es args "--set silentpatch.frame_limit=..." to force.
  ```
- Toca solo Android/Java (`GameActivity.java` no compila en macOS). Riesgo macOS = 0 por
  construcción. Alternativa de cero líneas: documentarlo solo en este informe y fijar
  siempre el `choice` en la corrida única (§4).

## TJ-02 (confianza: alta) — Un solo limitador bloqueante + trabajo de input después del present

### Qué hace el original (macOS)

`sp_frame_pacing` (`silentpatch.cpp:1128-1170`) duerme con
`sleep_until(next-1 ms)` + spin hasta el periodo (`silentpatch.cpp:1160-1165`) y
`presentDrawable:` (`renderer_metal.mm:917`) **encola** sin bloquear el hilo del juego. El
hilo sigue inmediatamente a `run_key_script` + `pump_events`.

### Qué hace Android hoy

Cuando el pacer está a 0 (gameplay real, ver corrección), la secuencia por frame es:

1. `dev_present` (`host/src/gfx/d3d9.cpp:1631-1669`): `d->renderer->present(...)` en
   `:1637` → `GlesRenderer::show()` (`renderer_gles.cpp:1528-1577`) → `window_surface()`
   (`renderer_gles.cpp:1486-1513`) → `eglSwapBuffers(display_, window_surface_)` bloqueante
   (`renderer_gles.cpp:1568-1569`) tras `eglSwapInterval(display_,1)` fijado al crear la
   superficie (`renderer_gles.cpp:1501`). El hilo del juego se detiene hasta el próximo vsync
   del panel (reloj del display, no `steady_clock`).
2. Solo después: `perf::frame_presented()` (`d3d9.cpp:1639`, escribe en
   `host/src/perf.cpp:70-85` si hay `--frame-times`), `log_watched/camera/apply_calls/
   shadow::note_frame` (`d3d9.cpp:1652-1656`), `input::run_key_script` (`d3d9.cpp:1657`) y
   `platform::pump_events()` (`d3d9.cpp:1658`).

En macOS el paso 1 no bloquea; en Android todo el input del frame siguiente
(`run_key_script`, `pump_events` que entrega foco/teclas/pads desde
`window_android.cpp:333-360`) paga la espera al vsync del frame anterior. Cada frame paga
`render + espera-a-vsync`, con rejilla del display (60/90/120 Hz del panel vivo V2244, fase
no enganchada a nada del juego). El patrón de intervalos presentados no es estable: es
judder puro de presentación.

### Síntoma esperado

Todo lo animado **por número de frame** (barrido de `project2dfx.searchlights`, parpadeo de
luces distantes, tráfico, agua) avanza a intervalos irregulares: a ojo es un "parpadeo" o
"tremble" global con ritmo de segundos, no de frames alternos. Además suma latencia
input→fotón de un vsync. Distinguible de un glitch de stencil porque afecta a **toda la
imagen a la vez** (present tardío) y no a un draw concreto; y porque el `[DRAW]` con
`st=1 ref=0 rm=ff wm=ff F(1,7,1,f8)/F(1,8,1,f8)` es estable entre frames con glitch y sin él
(como en `round2-gameplay.log:2863-2908`, 246 `INCR/cull=3` + `2909`-siguientes
`DECR/cull=2` balanceados).

### Falsificador barato (una sola corrida instrumentada, sin código nuevo)

Usar el `--frame-times` ya existente (`host/src/main.cpp:253-254`,
`host/src/settings.hpp:56`, `host/src/perf.cpp:70-104` con `steady_clock` en
`perf.cpp:75` y CSV `frame,ms` en `perf.cpp:96-99` + resumen `[PERF] ...` en
`perf.cpp:104` con `mean/p50/p95/p99/max/over_20ms/over_33ms`):

```sh
# tras la corrida única del §4 (lleva --frame-times @files/frametimes.csv):
timeout 10 grep -n "\[PERF\]\|\[GLES\].*fps\|\[SP\] frame" /tmp/opencode/<nuevo>.log
# + analizar el CSV fuera del dispositivo (media, p95, max; picos >33.4 ms)
```

Si los frames con parpadeo visible (capturas `--capture-frames`, `[CAPTURE]` en
`renderer_gles.cpp:1637`) caen en intervalos normales (p. ej. ~16.6 ms a 60 Hz) y el
`[DRAW]` stencil es idéntico al de frames limpios, TJ-02 queda descartado como explicación
de *ese* parpadeo concreto (es render). Si los parpadeos coinciden con picos `>33.4 ms` o
con `hidden_frames_>0` (`renderer_gles.cpp:1533,1654`), es judder de presentación. Coste ~0.

### DIFF MÍNIMO exacto (solo Android, diagnóstico reversible; NO toca macOS)

Falta el dato que haría el §4 decisivo en una sola corrida: cuánto del intervalo es espera
a vsync. Añadir medición del bloqueo de `eglSwapBuffers` en el único punto bloqueante.
Archivo único `host/src/gfx/renderer_gles.cpp` (no compila en macOS), función
`GlesRenderer::show()` (`renderer_gles.cpp:1528-1577`):

- Antes (`renderer_gles.cpp:1567-1571`):
  ```cpp
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  if (!eglSwapBuffers(display_, window_surface_)) {
  ```
- Después:
  ```cpp
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  const auto swap_begin = std::chrono::steady_clock::now();
  if (!eglSwapBuffers(display_, window_surface_)) {
  ```
  y tras el `if/else` del `first_shown_` (después de `renderer_gles.cpp:1576`), añadir:
  ```cpp
  {
      const auto swap_ms =
          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - swap_begin).count();
      if ((draws_ & 63) == 0) {
          std::fprintf(stderr, "[GLES] present block %.2f ms (frame %llu)\n", swap_ms,
                       static_cast<unsigned long long>(frame_ + image_frame_));
      }
  }
  ```
- Solo `renderer_gles.cpp`; `renderer_metal.mm`, `d3d9.cpp`, `ff.*`, manifests y tests
  intactos. Riesgo macOS = 0. Reversible con `git checkout`. Frecuencia 1/64 para no
  inundar logcat. Con este log, la corrida única distingue "GPU lenta" (bloqueo corto +
  intervalo largo = render) de "vsync" (bloqueo ≈ intervalo).
- Alternativa sin código (preferible si no se quiere ni este diff): usar solo
  `--frame-times` + `[GLES] fps`; pierde la partición render-vs-espera pero basta para la
  regla de decisión del §4.

## TJ-03 (confianza: media-alta) — Tres bases de tiempo que solo coinciden mientras nada duerme

### Qué hace el original (macOS/vanilla)

El juego lee el tiempo por `CLOCK_MONOTONIC` en Android/Linux y `mach_absolute_time` en
macOS, siempre vía `platform::monotonic_ns()` (`host/src/platform/clock.hpp:15-27`, cuyo
comentario en `clock.hpp:13-14` advierte "do not advance while the device sleeps"). De ahí
derivan `tick_ms` (`host/src/win32/kernel32.cpp:47-52`, `+0x10000` de offset),
`time_ms` (`host/src/win32/small_modules.cpp:66-68`), `QueryPerformanceCounter =
now_ns()/100` con frecuencia fija 10 MHz (`host/src/win32/kernel32.cpp:389-399`) y
`rdtsc = monotonic_ns()*2` (`host/src/dispatch.cpp:124`). En PC/macOS esos relojes y el del
audio avanzan juntos porque el sleep congela ambos (07 H1).

### Qué hace Android hoy

Tres relojes independientes:

1. Reloj del juego: `monotonic_ns` (`CLOCK_MONOTONIC`, `clock.hpp:25`) — no avanza en deep
   sleep (por comentario propio `clock.hpp:13`).
2. Reloj de pacing/fallback/stats: `std::chrono::steady_clock` en `frame_pacing`
   (`silentpatch.cpp:1129,1154,1160-1165`), en `fallback_loop`
   (`host/src/audio/output_android.cpp:105-118`: `next+=10 ms`, corrección `next=now` si
   atraso >200 ms en `:113-115`, `sleep_until` en `:116`), en `perf::frame_presented`
   (`host/src/perf.cpp:75`) y en `report_progress` (`renderer_gles.cpp:1641-1657`).
   `steady_clock` y `CLOCK_MONOTONIC` suelen coincidir pero divergen ante
   Doze/thermal-throttle/sleep parcial.
3. Reloj de audio vivo: posición de frames del stream AAudio (`data_callback` →
   `produce` en `output_android.cpp:98-101`, mezcla a `kRate=48000` en
   `output_android.cpp:75-96`). Solo avanza cuando el callback es invocado; en un cambio de
   ruta hay ventana de cero frames (07 H3, `reopen_locked` en
   `output_android.cpp:205-216`).

`frame_pacing` solo se re-sincroniza si `now-next_frame > period*2`
(`silentpatch.cpp:1157-1159`); un desfase menor se **come** comprimiendo `dt` de simulación
en los frames siguientes. Sin `suspended` de audio (07 H1), al volver de un sleep los tres
relojes discrepan en "cuánto tiempo pasó".

### Síntoma esperado

Tras cualquier transición de energía (apagado 10 s, Doze, thermal-throttle que retrasa el
hilo fallback no-RT): 1-2 s de simulación "acelerada" o "a saltos" (física, animaciones,
partículas, sombras re-evaluadas con `dt` comprimido). Un salto de `position`/tiempo entre
dos `Present` consecutivos hace que las light pools (`draw_light_pools` en
`host/src/gfx/d3d9.cpp:3002-3014` → `GlesRenderer::draw_light_pools` en
`renderer_gles.cpp:749-798`) y los volúmenes stencil se evalúen con un `delta` anómalo un
frame: parpadeo de un frame indistinguible de un glitch de sombra, más "cosas sueltas" que
cambian de sitio.

### Falsificador barato

```sh
timeout 10 grep -n "\[WINDOW\] focus\|hidden_frames\|suspended\|Doze\|sleep" /tmp/opencode/<nuevo>.log
# + comparar QueryPerformanceCounter vs frame de dev_present (d3d9.cpp:1638,1642-1651)
# antes/después de apagar 10 s la pantalla: si los frames presentados no cuadran
# con el QPC transcurrido, hay divergencia de relojes.
```

En `round2-gameplay.log` no hay ningún `focus lost` (solo `focus gained` en `:400`) ni
transición de energía: TJ-03 no es falsable con esa corrida y queda abierto por diseño.
Provocarlo requiere el paso manual del §4 (apagar 10 s). Variante sin instrumentar:
`--audio-capture` (`main.cpp:243-244`, `output_android.cpp:232-241`) + `onPause` 10 s.

### DIFF MÍNIMO exacto

Ninguno propuesto como fix: cualquier normalización de relojes tocaría `clock.hpp`,
`silentpatch.cpp`, `dsound.cpp` o `perf.cpp`, todos compartidos con macOS (prohibido por el
encargo y por riesgo). La mitigación práctica es TJ-04 (suspender el audio como macOS) y la
observabilidad es TJ-02 (`--frame-times` + bloque de present). Se deja como restricción de
diseño a vigilar; este hallazgo no lleva código.

## TJ-04 (confianza: media) — Motor de audio huérfano en background: el `dt` anómalo de un frame

### Qué hace el original (macOS)

`Output::suspended` (`host/src/audio/output.mm:42`) + `set_suspended(bool)`
(`output.mm:243-252`) detiene el `AudioUnit` (`close_unit` en `output.mm:135-143`) y el
fallback (`stop_fallback` en `output.mm:205-211`); `watch_system`
(`output.mm:254-282`) lo conecta a sleep/wake y cambio de dispositivo. `reopen_locked`
(`output.mm:220-231`) no reabre mientras `suspended`. Reloj de audio y de simulación se
congelan juntos.

### Qué hace Android hoy

No existe `suspended`, ni `set_suspended`, ni `watch_system` en
`host/src/audio/output_android.cpp:38-48`. `GameActivity.onPause`
(`GameActivity.java:262-267`) solo llama a `nativeSetFocus(false)` →
`ma_host_android_set_focus` (`host/src/platform/window_android.cpp:216-219`, vía
`host/src/platform/android_jni.cpp:27`), que solo registra estado entregado en
`pump_events` (`window_android.cpp:333-356`, `[WINDOW] focus lost` en `:354`). El stream
AAudio (o el fallback `steady_clock`) **sigue produciendo**: `Buffer::position` sigue
avanzando en `win32::render` (`host/src/win32/dsound.cpp:498-522`), `Stream::data_` se
sigue drenando (`host/src/audio/stream.cpp:38-64`) mientras `Movie::advance`
(`host/src/media/movie.cpp:99-107`, reloj `steady_clock` en `movie.hpp:37`) está parado, y
`GetCurrentPosition` (`dsound.cpp:156-165`) pega un salto al reanudar. (Análisis completo en
07 H1/H3/H5; aquí solo su consecuencia timing.)

### Síntoma esperado (timing, no píxeles directos)

Salto de simulación al reanudar (objetos/partículas/"cosas sueltas" en otro sitio,
animaciones que se saltan un tramo) + un frame de sombras evaluado con `dt` anómalo:
parpadeo de un frame indistinguible de un glitch de sombra. Encaja con reporte intermitente
"por todas partes" en un teléfono real (notificaciones, gestos, pantalla que se apaga).

### Falsificador barato (el decisivo para TJ-04, sin rebuild)

Provocar `focus lost` y comparar `GetCurrentPosition` antes/después; en logcat:

```sh
timeout 10 grep -n "\[WINDOW\] focus\|stream error; reopening\|AAudio output\|capturing the mix" /tmp/opencode/<nuevo>.log
# H1 confirmada si hay "focus lost -> hwnd ..." (window_android.cpp:354) y al volver
# el audio ha avanzado durante el background (WAV de --audio-capture con 10 s de
# mezcla en vez de silencio/gap, o salto de posición).
```

En `round2-gameplay.log` no hay `focus lost` ni `stream error`: TJ-04 ni confirmado ni
descartado con esa corrida. Variante sin instrumentar: `--audio-capture out.wav`
(`main.cpp:243-244`) + `onPause` 10 s (en macOS el WAV contendría silencio/gap por
`suspended`; en Android contendrá mezcla si TJ-04 es cierta).

### DIFF MÍNIMO exacto (solo Android; NO toca macOS — ya documentado en 07 H1, se referencia)

Archivo `host/src/audio/output_android.cpp`, `struct Output` (`:38-48`) y `reopen_locked`
(`:205-216`); espejo de `output.mm:42,243-252,220-231` más un JNI
`ma_host_android_set_audio_suspended(int)` junto a `nativeSetFocus` en
`android_jni.cpp:27`, invocado desde `GameActivity.onPause/onResume`
(`GameActivity.java:253-267`). Ver 07 H1 para el antes/después literal (añadir
`bool suspended=false` bajo `o.mutex`, `set_suspended()`, y `if (o.suspended || ...)` en
`reopen_locked`). No se duplica el parche aquí para no divergir de 07; la corrida única
del §4 decide si aplicarlo. Riesgo macOS = 0 (solo `output_android.cpp` + Java).

## TJ-05 (confianza: media-baja como causa de parpadeo, alta como pérdida de input) — El foco transitorio borra todo el input

### Qué hace el original (macOS)

`pump_events` (`host/src/platform/window.mm:751-769`) no sintetiza foco: deriva `focused`
de `keyWindow` y solo regula `g_raw_motion_allowed`. Sin borrado salvo `KillFocus` real.

### Qué hace Android hoy

`window_android.cpp:343-348` sintetiza el cambio desde el booleano pegajoso `s.focused`
(puesto por `onResume/onPause` en `GameActivity.java:253-267` y `android_jni.cpp:27`), y
`focus_event(hwnd,false)` (`host/src/win32/user32.cpp:786-804`) llama a `input::reset()`
(`host/src/input/input_state.cpp:102-110`: teclas, vks, botones, deltas y `script_pad` a
cero). Las pérdidas transitorias son rutinarias: shade de notificaciones, gesto de barras
(`BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE` en `GameActivity.java:233-239`), `onPause` en cada
rotación/pliegue. Al volver, la tecla que se sigue manteniendo **no se reenvía** (Android
solo reporta cambios, `dispatchKeyEvent` en `GameActivity.java:305-327` no reitera): queda
lógicamente suelta hasta re-pulsar. Detalle: `reset()` no limpia `toggles`
(`input_state.cpp:79-84`). En rotación coincide con `release_window_surface`
(`renderer_gles.cpp:1515-1526`) y frames ocultos (`hidden_frames_++` en
`renderer_gles.cpp:1533`, visibles en `[GLES] ... %llu hidden` de `:1650-1654`): fácil de
correlacionar erróneamente con un glitch.

`--ignore-focus-loss` (`main.cpp:219-220`, default `false` en
`host/src/settings.hpp:24`) solo filtra el callback real
(`host/src/win32/process.cpp:152-155`: `if (active || !ignore_focus_loss)`), no el sink de
scripts (`process.cpp:166` llama a `focus_event` directo). Con el flag, el reset por foco
real se suprime; sin él, siempre borra.

### Síntoma esperado

Teclas "que se pierden" tras cualquier interrupción (el personaje deja de correr, la cámara
deja de girar). Indirecto sobre lo visual: una ráfaga de `KILLFOCUS` en rotación coincide
con superficie destruida y frames ocultos → se lee como "glitch al rotar". No corrompe
stencil (`dev_get_device_state` solo lee `input_state`, `dinput8.cpp:153-176`; estados GL e
input disjuntos, como ya fijó 08).

### Falsificador barato

```sh
timeout 10 grep -n "\[WINDOW\] focus lost\|\bhidden\b" /tmp/opencode/<nuevo>.log
# I-04/TJ-05 confirmado si tras "focus lost -> hwnd ..." (window_android.cpp:354)
# el input muere con la tecla aún pulsada y revive al re-pulsar, y/o hidden_frames_
# crece en la misma ventana (renderer_gles.cpp:1533,1650-1654).
```

En `round2-gameplay.log` hay 0 `focus lost` y `hidden=0` en todas las líneas `[GLES]`:
TJ-05 descartado para *esa* corrida concreta, abierto en general (basta una rotación).

### DIFF MÍNIMO exacto (solo Android/Win32; macOS intacto — referencia a 08 I-04)

Archivo `host/src/win32/user32.cpp`, `focus_event` (`:786-804`); más una línea solo-Android
en `GameActivity.startGame` pasando `--ignore-focus-loss` (o un `onWindowFocusChanged`
que distinga transitoria de real). Ver 08 I-04 para el antes/después literal (puerta
`if (!active && settings().ignore_focus_loss)` que postea mensajes sin `input::reset()`).
No se duplica aquí; la corrida única del §4 lleva `--ignore-focus-loss` para aislarlo sin
código. Riesgo macOS = 0 con el `#if`/puerta propuesta en 08.

## Falsificado / impacto acotado en este dominio (para que no se re-investigue)

- **H2 formato "todo o nada" (07 H2) — falsificada para esta ruta/dispositivo.**
  `open_stream` (`output_android.cpp:160-203`) rechazaría otra tasa/formato con
  `[AUDIO] AAudio granted %d Hz fmt %d ch %d, need 48000 Hz float stereo`
  (`output_android.cpp:188-190`). En las 4 corridas aparece siempre el camino bueno:
  `[AUDIO] AAudio output, 48000 Hz stereo, burst 192 frames`
  (`output_android.cpp:200-201`; p. ej. `round2-gameplay.log:368`,
  `round2-verify.log:364`, `fixes-verify.log:364`, `final-verify.log:364`). Sigue abierta
  para BT SCO/efectos Dolby que re-enruten, pero no explica los glitches actuales con
  altavoz/auricular estándar. No re-proponer sin un log con `granted ... need ...`.
- **Contención `g_mutex` callback-vs-juego (07 H4)** — mecanismo real
  (`dsound.cpp:498-522` bajo `g_mutex`, callback AAudio `LOW_LATENCY` en
  `output_android.cpp:171`), pero sin evidencia en estos logs y su fix tocaría
  `dsound.cpp` compartido (afecta macOS). No es primer cambio; si TJ-02 apunta a
  contención, el paso solo-Android preferido es pedir burst mayor/`PERFORMANCE_MODE_NONE`
  en `open_stream`, no tocar el lock.
- **Ventana de silencio en cada cambio de ruta (07 H3)** — sin `stream error; reopening`
  (`output_android.cpp:148`) en `round2-gameplay.log`, descartada para esta corrida.
- **Reloj fallback idéntico macOS/Android** (`output.mm:190-203` vs
  `output_android.cpp:105-118`): no es divergencia; el riesgo es *llegar* al fallback.
- **`--no-audio`/`clockless`/`silent`** (`output.hpp:10-14`, `main.cpp:241-244`,
  `movie.cpp:86`): con `--no-audio` el "reloj de audio" se para mientras QPC sigue:
  cualquier prueba con `--no-audio` invalida conclusiones sobre ritmo. La corrida única no
  lo usa.
- **08 I-01/I-02/I-03** (ratón sin deltas, BACK tragada, pad atascado): pérdidas reales pero
  sin efecto sobre stencil/depth; no explican parpadeo de sombras y no entran en la corrida
  timing salvo como control (`--ignore-user-input` los silencia).
- **Repetición de teclas, `GetKeyState`/toggles, `write_*_state`, orden
  `present→run_key_script→pump_events`** (`d3d9.cpp:1637,1657-1658`): idéntico en ambas
  plataformas por ser capa compartida; descartados en 08.

## §4 — UNA sola corrida que separa judder de glitch de render

Principio: congelar cámara+input+foco, medir intervalos de present con el instrumento ya
existente (`--frame-times`), capturar los mismos frames con y sin timing anómalo, y provocar
una transición de foco/energía dentro de la misma ejecución. Si el defecto es de timing,
cambia de ritmo o desaparece con intervalos estables/foco congelado; si es de render,
persiste en los mismos draws con intervalos normales.

### 4.1 `--es args` exacto (una sola ejecución, sin rebuild)

```sh
adb shell am start -n org.macandreas.android/.GameActivity \
  --es args "--set silentpatch.frame_limit=30 --frame-times @files/frametimes.csv --capture-frames 1785,1786,1787,2085,2086,2087 --exit-after-frames 2400 --ignore-focus-loss --ignore-user-input --audio-capture @files/mix.wav"
```

Por qué cada pieza (todas son flags ya existentes, `main.cpp:219-256,288-290`):

- `--set silentpatch.frame_limit=30`: fija el `choice` y elimina la ambigüedad TJ-01; al ir
  en `--es args` gana a `GameActivity.java:189-190` (60) y a `CLASSIC_DEFAULTS:71` (30)
  por `mod_settings.cpp:39-47` (último gana). En gameplay el pacer seguirá a 0 si el
  limitador del juego está off (corrección TJ-01) — eso es lo que se quiere medir, no ocultar.
- `--frame-times @files/frametimes.csv`: activa `perf::frame_presented`
  (`perf.cpp:70-85`, `steady_clock`) y al salir escribe CSV + `[PERF] ...`
  (`perf.cpp:87-105`). Es el sismógrafo del judder. (`@files` lo sustituye
  `GameActivity.java:212-213` por `getFilesDir()`; sin `adb` se extrae luego con
  `run-as`.)
- `--capture-frames 1785,1786,1787,2085,2086,2087`: reutiliza los 6 frames con capturas de
  `round2-gameplay.log:1880,2935,3992,5334,6372,7410` (`[CAPTURE] .../trigger_*.png`,
  `renderer_gles.cpp:1637,1616-1619`). Si la escena diverge en número de frame, usar
  `--capture-dir` + `MA_TRACE_TRIGGER` (`renderer_gles.cpp:376,893`) es equivalente; lo
  importante es tener PNG del mismo draw con intervalo normal y con pico.
- `--exit-after-frames 2400`: cierra solo (`d3d9.cpp:1659-1667`, `_Exit(0)` tras
  `finish_output`+`perf::finish`) y garantiza que el CSV/`mix.wav` se vacían
  (`perf.cpp:87,104`, WAV header en `output_android.cpp:232-241`). 2400 cubre los frames
  2085-2087 de la evidencia.
- `--ignore-focus-loss`: aísla TJ-05/I-04 por la puerta ya existente
  (`process.cpp:152-155`); si el parpadeo persiste con el flag, no es el `input::reset()`
  de `user32.cpp:800`.
- `--ignore-user-input` (`main.cpp:246-247`, `platform::set_user_input(false)`): congela
  táctil/teclas para que el judder medido no lo meta el usuario; no silencia el audio (a
  diferencia de `--no-audio`, que invalidaría el test según 07).
- `--audio-capture @files/mix.wav`: registra continuidad del reloj de mezcla
  (`output_android.cpp:232-241`, `produce` en `:75-96`) durante la transición manual de
  abajo; distingue "audio siguió" (TJ-04) de "render falló".

Procedimiento manual dentro de la misma corrida (una sola vez, a mitad):

1. Dejar correr sin tocar hasta ~frame 1800 (primera ráfaga de capturas).
2. Provocar `focus lost` real 10 s: shade de notificaciones o apagar pantalla 10 s y volver
   (genera `[WINDOW] focus lost/gained` en `window_android.cpp:354` y, si TJ-04 es cierta,
   10 s de mezcla en `mix.wav`).
3. No rotar (la rotación añade `release_window_surface` + `hidden_frames_`; se reserva para
   una segunda corrida solo si esta no decide).

Con `TJ-02-diff` aplicado (recomendado, una línea + log 1/64) la misma corrida además emite
`[GLES] present block X ms`; sin él, basta `--frame-times`.

### 4.2 Qué `grep` en logcat (una sola pasada, orden barato→caro)

```sh
# 0) Config efectiva y salud general (descarta lo ya falsificado en 5 s):
timeout 10 grep -n "MA_GAME status=STARTING\|\[SP\] frame limiter\|\[AUDIO\] AAudio\|shader failed\|framebuffer incomplete\|GL_DEBUG.*ERROR" <nuevo>.log
# esperado sano: "... frame_limit=60 ... frame_limit=30 ..." + "0 fps (... = 30, menu limiter off)"
# + "AAudio output, 48000 Hz stereo, burst 192" + 0 shader/framebuffer/GL errors.

# 1) Judder de presentación (TJ-02):
timeout 10 grep -n "\[PERF\]\|\[GLES\].*fps\|present block" <nuevo>.log
# + estadística del CSV: media/p50/p95/p99/max, over_20ms/over_33ms (perf.cpp:63-67 ya lo imprime).

# 2) Foco/ocultos/audio (TJ-04/TJ-05 + H3):
timeout 10 grep -n "\[WINDOW\] focus\|hidden\|stream error; reopening\|capturing the mix" <nuevo>.log

# 3) Estabilidad del draw de sombra en frames con glitch vs limpios (H-A ya falsificada, control):
timeout 10 grep -n "\[DRAW\] f1786\|\[DRAW\] f1787\|\[CLEAR\] f1786\|\[CLEAR\] f1787" <nuevo>.log | head -n 40
# esperado: F(1,7,1,f8) B(1,7,1,f8) cull=3 + F(1,8,1,f8) B(1,8,1,f8) cull=2 balanceados,
# flags CLEAR sin stencil con depth=0 (H-C ya falsificada: flags=1/6 con depth=0/1 en :1882,1900).
```

### 4.3 Regla de decisión (tabla única, sin segunda corrida)

| Observación en la corrida única | Conclusión |
|---|---|
| Capturas con defecto + CSV con intervalos normales (~16.6 ms, `p95` bajo, `hidden=0`, sin `focus lost`, `mix.wav` continuo) + `[DRAW] st=1` idéntico en frames limpios y con glitch | **Glitch de render** (no timing). TJ-01..TJ-05 descartados para ese defecto; volver a pista GPU (no a este informe). |
| Defecto solo en frames con pico `>33.4 ms` / `present block ≈ intervalo` / `[GLES] fps` bajo, y desaparece en intervalos estables | **Judder de presentación TJ-02** (vsync + GPU variable, pacer a 0). El dibujado es correcto, la presentación llega tarde. |
| Salto/“cosas sueltas” solo tras el `focus lost` 10 s + `mix.wav` con 10 s de mezcla + `QPC` descuadrado de `frame` | **Audio huérfano TJ-04 / 3 relojes TJ-03**. Aplicar el `suspended` de 07 H1. |
| Input muerto tras `focus lost` con tecla pulsada + revive al re-pulsar, y/o `hidden>0` en rotación coincidiendo con el reporte | **Foco TJ-05/I-04**, no sombra. El flag `--ignore-focus-loss` lo debe borrar en la repetición. |
| `[AUDIO] AAudio granted ... need 48000` o `stream error; reopening` con hueco en `mix.wav` | **H2/H3** (ruta de audio concreta, p. ej. BT). Fuera de esta corrida con altavoz estándar (ya falsificada aquí). |

Criterio de parada: si la fila 1 se cumple (defecto con intervalos normales y draws
idénticos), el timing queda absuelto con una sola corrida y no se gasta una segunda en
barrer `frame_limit` (inútil en gameplay por la corrección TJ-01: el pacer está a 0).

## Las 3 causas más probables de los glitches RESTANTES y cómo distinguirlas con UNA sola corrida

1. **TJ-02 — Presentación tardía por vsync bloqueante + GPU variable (judder que imita
   parpadeo).** Es la única de este dominio que produce algo indistinguible de "parpadeo" a
   simple vista con el dibujado correcto (0 `shader failed`/`framebuffer incomplete`, draws
   `INCR`/`DECR` balanceados 246/249, clears sin `depth=0`). Encaja con 12-25 fps oscilantes
   y 6 capturas en dos ráfagas. Se distingue en la corrida única por la fila 2 de la tabla:
   defecto correlacionado con picos del CSV/`present block`, ausente a intervalos estables.
   Diff: solo el log de `present block` en `renderer_gles.cpp:show()` (TJ-02); sin él basta
   `--frame-times`.
2. **TJ-04/TJ-03 — Salto de `dt` por audio huérfano + 3 relojes tras foco/sleep.** Única
   divergencia estructural macOS↔Android restante en este dominio (`suspended` en
   `output.mm:42,243-252,254-282` vs nada en `output_android.cpp:38-48`). Encaja con
   "sombras que parpadean + cosas sueltas" intermitentes en un teléfono real. Se distingue
   en la misma corrida por la fila 3: solo tras el `focus lost` 10 s, con `mix.wav` continuo
   y `QPC` descuadrado. Diff: `suspended` de 07 H1 (solo `output_android.cpp` + Java,
   riesgo macOS 0).
3. **Causa GPU residual fuera de este informe (no timing).** Si la fila 1 se cumple
   (defecto con timing normal y draws estables), las tres causas de este informe quedan
   falsificadas a la vez y el residuo es render puro con `write_mask`/pools (D-18 ya
   aplicado), niveles sin inicializar (D-02 ya aplicado) o precisión/bias — pero eso lo
   decide otro informe; este aporta el `grep` que lo absuelve sin segunda corrida.

Riesgo macOS de los diffs de este informe: **≈ 0 por construcción** (TJ-01 toca solo
`GameActivity.java`; TJ-02 toca solo `host/src/gfx/renderer_gles.cpp`, archivo Android que
macOS no compila; TJ-04 referencia el diff solo-Android de 07 H1 en
`host/src/audio/output_android.cpp` + Java; TJ-03 y la alternativa de TJ-05 no llevan
código). `renderer_metal.mm`, `d3d9.cpp`, `ff.cpp/ff.hpp`, manifests, `mods/settings.yaml`
y `tests/CMakeLists.txt` quedan intactos.
