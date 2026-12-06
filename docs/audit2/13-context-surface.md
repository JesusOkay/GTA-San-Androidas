# 13 — Context-loss EGL nunca manejado + flash de superficie vs glitch de sombra (S-05, P-01/P-02)

Fecha: 2026-12-05. Rol: subagente de investigación (endurecimiento Android-only de contexto/superficie).
Repo: `/home/jesus/.src/MacAndreas` — port de MacAndreas (recompilación estática de GTA:SA clásico, PC 1.0 US) a Android ARM64, todo el trabajo SIN COMMIT.
Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2.
Backend referencia: `host/src/gfx/renderer_metal.mm` (macOS/Metal). Backend Android: `host/src/gfx/renderer_gles.cpp`. Capa compartida: `host/src/gfx/d3d9.cpp`, `ff.cpp`/`ff.hpp`, `sm_msl.cpp`, `formats.cpp`, `bc_decode.cpp`.
Responde en español.

Restricciones respetadas: NINGÚN archivo existente editado; sin `adb`, sin reinicio de app, sin rebuild, sin installs, sin hardware; sin delegar; solo lectura (`read`/`grep`, `git status/diff --stat`, `wc`, conteos sobre `/tmp/opencode/*.log`); todo el resultado va en este archivo NUEVO. No se repiten análisis cerrados.

## 0. Punto de partida (no re-analizado; solo anclaje)

Aplicados y verificados como base, no tocados aquí:

- `renderer_gles.cpp`: D-18 (`glColorMask ALL` antes del reset de `State{}` tras `draw_light_pools`), D-21 `glDisable(GL_DITHER)`, D-22 `MIRRORONCE→GL_CLAMP_TO_EDGE`, D-02 cero-init de TODOS los niveles vía `GL_EXT_clear_texture` (disponible en Adreno 619), H-1/17 cero-init también de `GL_DEPTH24_STENCIL8` con `GL_DEPTH_STENCIL`/`GL_UNSIGNED_INT_24_8`, R-01 `Ring::wait_for` drena TODOS los fences del lap anterior, R-02 anillo de índices 8→32 MB, R-03 `glFinish()` si expira un fence, `debug_callback` que SIEMPRE registra `GL_DEBUG_TYPE_ERROR` (antes un tope de 64 lo silenciaba).
- `ff.cpp` solo rama `Lang::glsl` (`MSL` byte-idéntico; test `gfx.pow_guard` lo verifica): `guarded_pow` evita `pow(0,0)→NaN` en especular FF y falloff spot. Contador `[GLES] dsy shader` en `renderer_gles.cpp`.
- Revertido `GL_DEPTH32F_STENCIL8` → `GL_DEPTH24_STENCIL8` (no mejoró sombras y doblaba ancho de banda).
- Falsificado con evidencia real (no re-propuesto): H-A/H-B/H-C (246 `INCR`/cull=3 y 249 `DECR`/cull=2, 0 `shader failed` / `framebuffer incomplete`, ningún clear de stencil con depth=0); G-01 (`dFdy` con signo invertido: contador dio 0 programas con `dsy` en partida real); centinela magenta en partida real negativo; fallback `glBufferSubData` 1.8–2.0 fps inviable y retirado; `no vertex buffer bound` 0 apariciones; 0 errores GL / 0 crashes / 0 `MA_BLOCKER` en la última corrida.
- Leídos y NO repetidos: `docs/shadow-glitch.md`, `docs/d3d9-shared-audit.md`, `docs/gles-vs-metal.md` y `docs/audit/01-state-cache.md`, `docs/audit/02-textures.md`, `docs/audit/03-glsl.md`, `docs/audit/04-d3d9-layer.md`, `docs/audit/05-rings.md`, `docs/audit/06-present-window.md`, `docs/audit/07-audio.md` … `docs/audit/20-diff-review.md`. Este informe solo añade lo que esos dejan abierto en el eje contexto/superficie.

Evidencia de hardware reciente (solo lectura, la que el coordinador autoriza):

- `/tmp/opencode/round2-gameplay.log` (8763 líneas) = PARTIDA REAL: 74 programas, 264 draws con `st=1`, 12–25 fps, 6 capturas en frames 1785–1787 y 2085–2087. Ver conteos abajo.
- `/tmp/opencode/round2-verify.log` (567 líneas) = se quedó en MENÚ, 60 fps, 4 programas.
- `/tmp/opencode/fixes-verify.log`, `/tmp/opencode/final-verify.log`, `/tmp/opencode/glitch-run.log`, `/tmp/opencode/sentinel-*.log` consultados solo para triangular (no se re-falsifica lo ya cerrado).

Nota de deriva de líneas: el encargo cita `renderer_gles.cpp:1462` para la condición de generación. Tras los cambios sin commit R-01/R-02/R-03 esa misma condición vive hoy en `host/src/gfx/renderer_gles.cpp:1489`. Se citan líneas ACTUALES; cuando difieren del encargo se indica `antes:1462→hoy:1489`.

Convención de cita: `gles:<n>` = `host/src/gfx/renderer_gles.cpp`, `win:<n>` = `host/src/platform/window_android.cpp`, `bridge:<n>` = `host/src/platform/android_bridge.h`, `jni:<n>` = `host/src/platform/android_jni.cpp`, `act:<n>` = `android/app/src/main/java/org/macandreas/android/GameActivity.java`, `metal:<n>` = `host/src/gfx/renderer_metal.mm`, `manifest:<n>` = `AndroidManifest.xml`.

## 1. Evidencia logcat que exonera a la superficie en la corrida actual

Comando de solo lectura usado (con `timeout`, sin colgar nada):

```
grep -E 'WINDOW|presenting to|eglSwapBuffers failed|did not release|hidden|GL error|framebuffer incomplete|stream ring' /tmp/opencode/round2-gameplay.log
```

Resultado (13 líneas relevantes sobre 8763; el resto son `[DRAW]`/`[CLEAR]`/`[GLES] fps`):

| logcat | interpretación |
|---|---|
| `[WINDOW] surface attached 2313x1080` (`round2-gameplay.log:9`, 1 sola vez) | un único attach en toda la partida; ningún `detached`, ningún segundo `attached` |
| `[GLES] presenting to 2313x1080 window (generation 1)` (`:403`, 1 sola vez) | una única creación de EGL window surface, generación 1, estable |
| `[GLES] first image on screen: 1920x1080 into 2313x1080, 2 draws so far` (`:404`) | backbuffer invitado 1920x1080 vs superficie 2313x1080 → letterbox + reescalado (P-03 de `06`, agnóstico al contenido; no es sombra) |
| `[GLES] 23.2 … 0 hidden` … `[GLES] 19.8 fps … 0 hidden` (8 reportes `report_progress`, `gles:1641-1658`) | `hidden_frames_==0` en TODOS los reportes; `window_surface()` (`gles:1486-1513`) nunca devolvió falso tras el arranque |
| 0× `[GLES] eglSwapBuffers failed` | la rama `gles:1568-1571` (`release_window_surface()` + `surface_generation_=~0ull`) jamás se ejecutó |
| 0× `[WINDOW] renderer did not release surface generation … in 2 s` | la espera acotada `win:173-182` jamás expiró (y de hecho jamás tuvo que esperar: ver §3) |
| 0× `[GLES] GL error`, 0× `framebuffer incomplete`, 0× `stream ring fence wait` | sin errores GL, sin FBO incompleto, sin timeout de ring en esta ventana |

`round2-verify.log` confirma el mismo patrón en menú: 1× `attached`, 1× `presenting to … (generation 1)`, `0 hidden` en todos los reportes de 60 fps.

Conclusión de alcance (importante para no malgastar el hardening): **en la partida donde el usuario sigue viendo sombras parpadeantes / formas incorrectas + «cosas sueltas», la capa de superficie estuvo inmóvil**. Cualquier mecanismo que exija un `surfaceChanged`, un `detached`, un swap fallido o un frame oculto queda falsificado COMO CAUSA de esos glitches concretos. El hardening S-05/P-01/P-02 sigue siendo correcto y necesario (son huecos reales), pero su confianza como explicación del síntoma ACTUAL es BAJA/MUY BAJA. El §5 cierra con qué sí puede serlo y cómo distinguirlo en UNA sola corrida.

## 2. Método

Solo lectura: `window_surface()` (`gles:1486-1513`), `release_window_surface()` (`gles:1515-1526`), `show()` (`gles:1528-1577`), `current()` (`gles:954-959`), miembros EGL (`gles:1661-1668`), ctor pbuffer (`gles:348-367`), dtor (`gles:424-429`), `ma_host_android_set_surface`/`acquire`/`surface_in_use` (`win:165-214`), `metal_layer` (`win:324-331`), `pump_events` (`win:333-377`), `android_bridge.h:20-49`, `android_jni.cpp:19-24`, `GameActivity.java:121-131,233-267`, `AndroidManifest.xml:23-29`, `renderer_metal.mm:293-300,889-920`. Grep de `EGL_CONTEXT_LOST|eglGetError|CONTEXT_LOST` en `host/` (cero manejos; ver H-03). Sin `adb`, sin rebuild, sin tocar `macOS`.

## 3. Hallazgos ordenados por confianza (hueco real primero; causa del parpadeo actual después)

> Lectura de la tabla: «Confianza hueco» = el bug existe en el código. «Confianza causa actual» = explica las sombras que parpadean en `round2-gameplay.log` con superficie inmóvil. Las tres son hardening válido Android-only; ninguna explica la corrida actual (esa es precisamente la falsificación).

### H-01. P-01 — `ma_host_android_set_surface` bloquea el hilo UI hasta 2 s en CADA `surfaceChanged`, no solo en `surfaceDestroyed` (confianza hueco: ALTA; confianza causa actual: MUY BAJA)

- **Original Metal/macOS/vanilla:** nada parecido. La `CAMetalLayer` vive lo mismo que la vista (`window.mm` + `metal:293-300` `set_layer` guarda layer+device+formato una vez); un resize solo cambia `drawableSize`; el hilo del juego nunca bloquea al hilo UI y no hay recreación de nada. En Android el equivalente sano sería: esperar solo al soltar.
- **Android hoy:** `win:165-193` (`ma_host_android_set_surface`):
  ```cpp
  // win:168 dedup; win:171-172 bump; win:173-182 espera; win:183-192 swap
  if (window && window == s.surface && width == s.surface_width && height == s.height) return;
  uint64_t old = s.surface_generation;   // win:171
  ++s.surface_generation;                 // win:172
  if (s.renderer_generation != 0 && s.renderer_generation == old) {  // win:173
      bool released = s.renderer_released.wait_for(lock, std::chrono::seconds(2),  // win:176
                                                   [&] { return s.renderer_generation != old; });
      if (!released) std::fprintf(stderr, "[WINDOW] renderer did not release surface generation %llu in 2 s\n", ...); // win:179-180
  }
  ```
  La espera existe por un motivo legítimo documentado en `bridge:45-49`: tras `surfaceDestroyed` está prohibido dibujar en la superficie. Pero el código la aplica a **cualquier** cambio: attach inicial con distinto tamaño y cada `surfaceChanged` de resize (`act:243-246` `surfaceChanged→nativeSetSurface`; `jni:19-24` `FromSurface` fresco por llamada). Además cada cambio no filtrado por el dedup destruye y recrea el EGL window surface (`gles:1515-1526` + recreación en `gles:1490-1506` con `eglMakeCurrent` + `eglSwapInterval`). Detalles que agravan:
  - `act:28` `sensorLandscape` + `AndroidManifest.xml:29` `configChanges=orientation|screenSize|…`: el giro 0°↔180° mantiene WxH y aun así dispara el ciclo si el objeto `Surface` cambia.
  - `act:233-239` (`hideSystemBars` + `BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE`): un swipe de barras transitorias redimensiona la superficie en mitad de la partida.
  - `act:177-180` (`sGameThread` persiste ante recreación de Activity): el juego sobrevive al giro/fold; la superficie no.
  - El dedup `win:168` compara el `ANativeWindow*` recién creado por `jni:21` (`ANativeWindow_fromSurface` retorna un wrapper NUEVO por llamada JNI; `jni:22-24` lo suelta tras publicar) con `s.surface`. Dos wrappers del mismo `Surface`/misma cola tienen punteros distintos: el dedup solo filtra el caso «mismo puntero + mismo tamaño», no «misma cola + mismo tamaño». En la práctica cada `surfaceChanged` real sí bumptea generación (correcto para resize; costoso para spurios).
- **Síntoma esperado:** en el caso bueno (juego a 60 fps) cada `surfaceChanged` cuesta 1 frame de stall + churn EGL (ráfaga `surface attached` + `presenting to … (generation N)`). En el caso malo (hitch del juego: compilación de shader, subida de textura, fold con N `surfaceChanged` intermedios) el hilo UI se queda clavado hasta 2 s **por callback**, encadenando stalls; tras el timeout sigue adelante de todos modos, así que la espera ni siquiera garantiza nada. Frame completo congelado/repetido, NUNCA solo sombras. En `round2-gameplay.log` NO aparece (0 timeouts, 1 generación), luego NO es la causa actual.
- **Falsificador barato (logcat, cero rebuild, cero código):**
  ```sh
  adb logcat | grep -E 'WINDOW|GLES.*(presenting to|eglSwapBuffers failed|hidden|fps)'
  ```
  H-01 se confirma si cada evento visible (desbloqueo, swipe de barras, fold, PiP, giro) imprime `surface attached/detached` + `presenting to … (generation N)` y, con hitches, `renderer did not release surface generation … in 2 s`. H-01 queda FALSIFICADO como causa de una racha de glitches si la racha ocurre con `hidden==0` estable, sin líneas `WINDOW`/`presenting to` en ±5 s y sin caída de `fps` correlacionada. Eso es exactamente lo observado en `round2-gameplay.log` (ver §1).
- **Diff mínimo (solo Android, NO toca macOS):** esperar únicamente al soltar. Archivo: `host/src/platform/window_android.cpp`, función `ma_host_android_set_surface` (`win:165-193`). No toca `macOS` (archivo exclusivo de Android; el equivalente `window.mm` no tiene este camino).
  ```cpp
  // ANTES (win:171-173):
      uint64_t old = s.surface_generation;
      ++s.surface_generation;
      if (s.renderer_generation != 0 && s.renderer_generation == old) {
  // DESPUÉS:
      uint64_t old = s.surface_generation;
      ++s.surface_generation;
      // La espera solo es exigible en detach (surfaceDestroyed): tras su retorno
      // está prohibido presentar en la superficie vieja. En attach/resize el
      // renderer converge solo en el próximo present (window_surface()).
      if (window == nullptr && s.renderer_generation != 0 && s.renderer_generation == old) {
  ```
  Riesgo Android del diff: ~nulo en comportamiento (el caso resize pasa de «stall de UI + posible timeout ruidoso» a «convergencia en el próximo `present`»); la disciplina `bridge:45-49` para detach queda intacta. Red de regresión tras el cambio: ausencia de `eglSwapBuffers failed` + `hidden==0` en sesión estable + `presenting to` solo pegado a cambios reales.

### H-02. P-02 — la generación se incrementa ANTES de intercambiar la ventana: el primer present tras un cambio puede ir a la ventana VIEJA (confianza hueco: MEDIA-ALTA; confianza causa actual: MUY BAJA)

- **Original Metal/macOS/vanilla:** `show()` (`metal:889-920`) pide `nextDrawable` a la layer viva (`metal:893-894`); si es nil, salta el frame. Imposible presentar a una superficie obsoleta: la layer es estable.
- **Android hoy:** protocolo ordenado al revés para resize. En `win:171-191` la generación se bumptea (`win:172`) **antes** de esperar (`win:173-182`) e intercambiar punteros (`win:183-191`). Durante la espera el mutex se libera (`wait_for`), así que el renderer puede entrar en `window_surface()` (`gles:1486-1513`, hoy:1489, antes:1462):
  ```cpp
  // gles:1487-1506 (hoy; el encargo la cita como :1462 por deriva sin commit)
  uint64_t generation = 0;
  ANativeWindow* window = ma_host_android_acquire_surface(&generation); // win:195-205: devuelve s.surface + ref extra
  if (generation != surface_generation_ || (window && window_surface_ == EGL_NO_SURFACE && window != window_)) { // gles:1489
      release_window_surface();            // gles:1490 → eglMakeCurrent(pbuffer) + destroy + surface_in_use(0)
      surface_generation_ = generation;    // gles:1491
      if (window) {
          window_surface_ = eglCreateWindowSurface(display_, config_, window, nullptr); // gles:1493
          ...
          window_ = window; window = nullptr; // gles:1498-1499 (conserva la ref mientras vive el EGL surface)
          eglMakeCurrent(display_, window_surface_, window_surface_, context_); // gles:1500
          ma_host_android_surface_in_use(generation); // gles:1502 → despierta al UI (win:207-214)
          std::fprintf(stderr, "[GLES] presenting to %dx%d window (generation %llu)\n", ...); // gles:1503-1505
      }
  }
  ```
  Secuencia de carrera en resize: UI bumptea `old→new`, espera; renderer adquiere **superficie VIEJA con generación NUEVA**, crea el EGL surface sobre ella y publica `surface_in_use(new)`; el UI despierta (el predicado `renderer_generation != old` lo dispara necesariamente un present ligado a la ventana vieja) e intercambia `s.surface` a la NUEVA. A partir de ahí `generation == surface_generation_ == new`, `window_surface_` válido, pero `window_ (=vieja) != s.surface (=nueva)`; la condición `gles:1489` NO lo detecta porque el segundo término exige `window_surface_ == EGL_NO_SURFACE`. El renderer sigue presentando a la cola vieja: 1 frame (a veces más) a la cola equivocada. En resize sobre el **mismo** `Surface` subyacente (lo habitual en `surfaceChanged`: la cola es la misma, solo cambian wrappers `ANativeWindow*` por `jni:21`) es benigno porque ambas referencias alimentan la misma cola (el `window_` viejo sigue vivo por su ref). Tras `surfaceDestroyed`+recreación (nueva cola) es un frame perdido/negro o `[GLES] eglSwapBuffers failed (0x…)` (`gles:1568-1569`) con autocuración (`release_window_surface()` + `surface_generation_ = ~0ull`, `gles:1570-1571`, que fuerza recreación en el siguiente frame).
- **Síntoma esperado:** 1 frame a la cola equivocada: frame congelado, frame negro o swap fallido + autocuración. Un frame antiguo intercalado cada N segundos se lee como parpadeo de FRAME COMPLETO, más visible en zonas con sombras dinámicas en movimiento (el contenido estático enmascara el frame repetido; el contenido en movimiento no). Jamás «solo la sombra con forma incorrecta con el resto del frame estable». En `round2-gameplay.log` NO aparece (0 swaps fallidos, 1 generación, `hidden==0`), luego NO es la causa actual.
- **Falsificador barato (logcat, correlación temporal, cero rebuild):** H-02 se confirma si cada `[GLES] eglSwapBuffers failed` aparece **pegado** (mismo segundo) a `[WINDOW] surface attached/detached` o a un salto de `presenting to … (generation N)`, o si `presenting to WxH` reporta la geometría ANTERIOR (`eglQuerySurface` en `gles:1538-1539` vs `ANativeWindow_getWidth/Height` logueado en `gles:1503-1505`). H-02 queda FALSIFICADO como causa si los parpadeos de sombra ocurren en juego estable sin ningún `eglSwapBuffers failed` ni cambio de generación en ±5 s. Eso es lo observado (§1). Ver también el protocolo unificado del §4 que distingue flash de superficie de glitch de sombra en UNA corrida.
- **Diff mínimo (solo Android, NO toca macOS):** detectar sustitución de objeto aunque la generación coincida. Archivo: `host/src/gfx/renderer_gles.cpp`, función `window_surface()` (`gles:1486-1513`). No toca `macOS`.
  ```cpp
  // ANTES (gles:1489; citada como :1462 en el encargo por deriva sin commit):
          if (generation != surface_generation_ || (window && window_surface_ == EGL_NO_SURFACE && window != window_)) {
  // DESPUÉS:
          // La generación puede llegar ligada a la ventana vieja (el host la
          // incrementa antes de intercambiar s.surface en win:171-191). Si el
          // objeto cambió, recrear aunque la generación coincida; un falso
          // positivo (misma cola tras un wrapper JNI nuevo en jni:21) solo
          // cuesta una recreación EGL benigna.
          if (generation != surface_generation_ || window != window_) {
  ```
  Variante equivalente en `win:165-193` (publicar puntero y generación de forma que el renderer nunca ligue generación nueva a ventana vieja: intercambiar `s.surface` ANTES de `++surface_generation`): más invasiva porque toca el protocolo de espera; preferir la de arriba como hardening mínimo. Riesgo Android del diff: una recreación EGL extra espuria ante wrappers aliasados de la misma cola (un frame de churn, autocurado); a cambio elimina el present a cola muerta. Red de regresión: `eglSwapBuffers failed` solo (o nunca) pegado a cambios reales + `presenting to` con WxH vigente.

### H-03. S-05 — `EGL_CONTEXT_LOST` nunca manejado: el evento que miente TODAS las cachés y nadie comprueba (confianza hueco: ALTA; confianza causa actual: MUY BAJA/NULA en la corrida actual)

- **Original Metal/macOS/vanilla:** sin concepto equivalente (mismo `device_`, `CAMetalLayer` efímera; a lo sumo drawable nil → se salta el frame, `metal:893-894`). En vanila PC/D3D9 el «device lost» sí existe pero el juego lo gestiona vía `Reset`; en Android nada vuelve a pedir `Reset` tras un cambio (ver P-03 en `docs/audit/06-present-window.md:199-253`, no repetido aquí).
- **Android hoy:** `current()` (`gles:954-959`) re-hace `eglMakeCurrent` si el contexto cambió, pero ignora retorno y código:
  ```cpp
  void current() { // gles:954-959
      if (eglGetCurrentContext() != context_) {
          eglMakeCurrent(display_, window_surface_ != EGL_NO_SURFACE ? window_surface_ : pbuffer_,
                         window_surface_ != EGL_NO_SURFACE ? window_surface_ : pbuffer_, context_);
      }
  }
  ```
  Grep en `host/` (solo lectura): 0 apariciones de `EGL_CONTEXT_LOST` / `CONTEXT_LOST`; `eglGetError()` solo se usa en el ctor (`gles:364`), en `eglCreateWindowSurface failed` (`gles:1495`) y en `eglSwapBuffers failed` (`gles:1569`); jamás tras `eglMakeCurrent`. Si el driver reclama el contexto en background (reclamación del driver, reset, colapso de energía), `context_` queda muerto y TODAS las cachés siguen afirmando validez con nombres GL muertos: `programs_`/`vaos_`/`fbos_`/`samplers_` (`gles:1702-1705`), los tres anillos y sus `buffer` names (`gles:1686-1688` + `Ring::buffer`, `gles:1051`), `bound_uniforms_`/`last_*`/`state_`/`bound_fbo_`/`bound_color_/bound_depth_` (`gles:1675-1701`), más el pbuffer de fallback (`gles:1664`, creado una vez en `gles:358-360`). El cambio de superficie del Activity (`window_surface`, `gles:1486-1513`) conserva el contexto y es sano; el caso es la reclamación en background. El dtor (`gles:424-429`) hace `eglMakeCurrent(NO_SURFACE)+destroySurface(pbuffer)+destroyContext` sin comprobar pérdida; correcto por inspección para el apagado, pero tampoco diagnostica.
- **Síntoma esperado si ocurre:** corrupción persistente «por todas partes» y estable (no parpadeo de un sistema): todo mal a la vez — texturas negras/planas, FBOs que de pronto son incompletos, draws descartados en silencio por `fbo()` (`gles:988-999` loguea `framebuffer incomplete`), hasta reiniciar. Solo encaja si hay background/resume, rotación con recreación de Activity, o apagado de pantalla de por medio. En juego continuo sin pausas (caso `round2-gameplay.log`: 8763 líneas sin background, 74 programas cargados desde caché, 0 `MA_BLOCKER`, 0 `GL error`) NO es la causa.
- **Falsificador barato (logcat, cero rebuild):** correlacionar inicio del glitch con background/foreground y buscar `[GLES] presenting to … generation` + `focus lost/gained` (`win:333-348` + `act:253-267`). H-03 se confirma si el glitch persistente-global aparece TRAS mandar la app a background/rotar/apagar pantalla y sobrevive al resume (y típicamente con una ráfaga posterior de `framebuffer incomplete` / `shader failed` / `GL error`, hoy a 0). H-03 queda FALSIFICADO como causa de la racha actual si los glitches aparecen en juego continuo sin pausas y sin líneas de superficie/foco cercanas — el caso actual.
- **Diff mínimo honesto (solo `renderer_gles.cpp`, NO toca macOS):** la recuperación total (recrear todos los objetos: programas, VAOs, FBOs, samplers, anillos, UBO bindings) NO es mínima; lo mínimo es no corromper en silencio: detectar y fallar con diagnóstico (convierte corrupción silenciosa persistente en reinicio diagnosticado; la recreación completa queda como trabajo futuro explícito).
  ```cpp
  // ANTES (gles:954-959), en current():
      void current() {
          if (eglGetCurrentContext() != context_) {
              eglMakeCurrent(display_, window_surface_ != EGL_NO_SURFACE ? window_surface_ : pbuffer_,
                             window_surface_ != EGL_NO_SURFACE ? window_surface_ : pbuffer_, context_);
          }
      }
  // DESPUÉS (solo renderer_gles.cpp; renderer_metal.mm intacto):
      void current() {
          if (eglGetCurrentContext() != context_) {
              EGLSurface surf = window_surface_ != EGL_NO_SURFACE ? window_surface_ : pbuffer_;
              if (!eglMakeCurrent(display_, surf, surf, context_) || eglGetError() == EGL_CONTEXT_LOST) {
                  std::fprintf(stderr, "MA_BLOCKER subsystem=renderer detail=\"EGL context lost\"\n");
                  std::fflush(stderr);
                  std::abort();
              }
          }
      }
  ```
  Nota: `EGL_CONTEXT_LOST` es *sticky*: una vez perdido, todo `eglMakeCurrent`/`eglGetError` posterior lo reporta hasta recrear el contexto, así que el `abort` diagnóstico salta una sola vez y no enmascara otros `EGL_BAD_*` (esos siguen el camino actual). Riesgo Android: un `abort` donde hoy habría corrupción silenciosa — intencionado (fail-fast diagnosticado). Riesgo macOS: **0 por construcción** (solo `renderer_gles.cpp`, archivo que macOS no compila; `renderer_metal.mm`, `d3d9.cpp`, `ff.*`, manifests y tests intactos).

### H-04 (menor, higiene del mismo eje). `current()` ignora TODO error de `eglMakeCurrent`, no solo `CONTEXT_LOST` (confianza hueco: MEDIA; causa actual: NULA)

- **Metal:** N/A (sin `eglMakeCurrent`).
- **Android hoy:** `gles:956-957` ignora el booleano; si falla con `EGL_BAD_NATIVE_WINDOW`/`EGL_BAD_SURFACE` (ventana muerta entre `acquire` y `MakeCurrent`), las GL siguientes van a la superficie equivocada o a ningún contexto, sin una sola línea de log. `eglCreateWindowSurface failed` (`gles:1495`) y `eglSwapBuffers failed` (`gles:1569`) sí loguean; este es el tercer sitio sin log.
- **Síntoma:** 1 frame negro/congelado indistinguible de P-02 a simple vista, pero con causa distinta (MakeCurrent fallido, no swap fallido).
- **Falsificador:** inspección (este punto) + el protocolo del §4: si hay flash de frame completo SIN `eglSwapBuffers failed` y SIN cambio de generación, mirar aquí (futura instrumentación: loguear `eglGetError()` tras `eglMakeCurrent` en `current()` y en `window_surface()` `gles:1500`/`release` `gles:1517`).
- **Diff mínimo (solo `renderer_gles.cpp`, en `current()` y `window_surface()`):** tras cada `eglMakeCurrent`, si retorna `EGL_FALSE`, `fprintf(stderr, "[GLES] eglMakeCurrent failed (0x%x)\n", eglGetError())` y reconverger vía `release_window_surface()` + `surface_generation_=~0ull` (el mismo autocure de `gles:1570-1571`). No toca macOS.

## 4. Falsificador unificado en UNA sola corrida: flash de superficie vs glitch de sombra

Objetivo del encargo: «un falsificador por logcat (`[WINDOW]`, `[GLES] presenting to`) que distinga un flash de superficie de un glitch de sombra». Sin `adb` en este rol; el protocolo es para quien tenga el vivo V2244. Cero rebuild, cero código, mods ya en `CLASSIC_DEFAULTS` (72 entradas `[MANIFEST] … [off]` en `GameActivity.java:60-86`, parches del manifest HORNEADOS en `libgta_sa_native.so` — no tocar).

**Corrida única (5 min, juego continuo, SIN background/rotación/swipe/fold a propósito):**

```sh
adb logcat -c
# jugar 5 min en escena con sombras dinámicas (tráfico/peds/sol bajo); no bloquear ni rotar
adb logcat -v time | grep -E 'WINDOW|GLES.*(presenting to|eglSwapBuffers failed|first image|hidden|fps|GL error|framebuffer incomplete|stream ring fence|dsy shader|did not release)|DRAW.*st=1|MA_BLOCKER' > run.log
```

**Regla de decisión (tabla; `Δt` = distancia temporal a la línea de superficie más cercana):**

| Firma en `run.log` | Veredicto |
|---|---|
| Flash/frame negro/congelado/repetido de FRAME COMPLETO con `Δt ≤ 1 s` a `[WINDOW] surface attached/detached` o `[GLES] presenting to … (generation N)` o `[GLES] eglSwapBuffers failed`, y/o salto de `hidden` en el reporte `gles:1650-1654` | **Flash de superficie (H-01/H-02/H-04).** Mirar §§3 H-01/H-02. Contenido-agnóstico por construcción (letterbox+`eglSwapBuffers` en `gles:1528-1577` no miran el contenido). |
| Sombras que parpadean / formas incorrectas / «cosas sueltas» con `Δt > 5 s` a CUALQUIER línea `WINDOW`/`presenting to`/`eglSwapBuffers failed`, `hidden==0` estable, `fps` sin escalón correlacionado, 0 `GL error` / 0 `framebuffer incomplete` | **NO es superficie (H-01/H-02/H-04/S-05 falsificados para esa racha).** Es aguas arriba: ver §5. Es exactamente la firma de `round2-gameplay.log` (§1). |
| Todo mal a la vez de forma PERSISTENTE tras background/resume/apagado, con posterior ráfaga de `framebuffer incomplete` / `GL error` / `shader failed` | **Pérdida de contexto (H-03).** Solo entonces. Sin background previo, H-03 descartado. |
| Parpadeo que afecta SOLO a sombras con el resto del frame estable (tráfico, agua, HUD fijos; capturas 1785–1787 vs 2085–2087 difieren solo en la sombra) | **Nunca es presentación** (advertencia honesta heredada de `docs/audit/06-present-window.md:377-382` y `docs/audit/01-state-cache.md:297-316`): la capa de presentación es agnóstica al contenido. Buscar en estado por draw / texturas / pools, no aquí. |

Por qué este falsificador es barato y suficiente: los tres eventos de superficie dejan huellas disjuntas y ruidosas (`[WINDOW] surface …` en `win:192`, `[GLES] presenting to …` en `gles:1503`, `eglSwapBuffers failed` en `gles:1569`, `hidden` en `gles:1650-1654`, `first image …` una sola vez en `gles:1574`) mientras que un glitch de sombra aguas arriba deja `[DRAW] … st=1 … cull=…` idéntico con píxeles distintos y NINGUNA de esas líneas. La ausencia correlacionada es evidencia (no «ausencia de evidencia»): en 8763 líneas de partida real la superficie no se movió ni una vez.

## 5. Cierre: las 3 causas más probables de los glitches RESTANTES y cómo distinguirlas en esa misma corrida

Ordenadas por ajuste al síntoma que queda («sombras que parpadean / con formas incorrectas y cosas sueltas», con stream `INCR`/`DECR` balanceado —246/249—, 0 `shader failed` / 0 `framebuffer incomplete`, G-01 a 0, centinela negativo, superficie inmóvil según §1):

1. **R-1 — Contenido de anillo sobrescrito / UBO rancia en geometría UP de volúmenes stencil (heredado de S-03 en `docs/audit/01-state-cache.md:130-178`, hoy MITIGADO por R-01/R-02/R-03 pero no eliminado como mecanismo).** Los volúmenes de sombra stencil son `DrawPrimitiveUP` por `vertex_ring_` (`gles:694-695` + `d3d9.cpp` UP) y constantes por `uniform_ring_` (`gles:1152-1161`): el único camino que corrompe *vértices de sombra* sin tocar ningún estado lógico — el `[DRAW]` sale idéntico y no hay `framebuffer incomplete`, exactamente lo observado. R-01 drena todos los fences del lap anterior (`gles:1090-1105`), R-02 ensancha a 32 MB y R-03 hace `glFinish()` al expirar (`gles:1072-1078`): si el timeout ya no aparece en logcat, el hueco está inactivo pero el mecanismo sigue siendo el nº1 por anatomía. *Distinguir en la corrida única:* `grep -c 'stream ring fence wait' run.log` — si aparece pegado a rachas de sombras deformadas, confirmado; si sigue a 0 como en `round2-gameplay.log`, R-1 inactivo en esa ventana y pasar a R-2.
2. **R-2 — Estado depth/stencil por draw o clear parcial aguas arriba (no superficie).** Firmas: draws `st=1` con `cull=2/3`, `INCR`/`DECR`, `func/fail/zfail/pass`, `ref/máscaras` (`[DRAW]` en `gles:1595-1614` + `clear` en `gles:606-659`); H-A/H-B/H-C ya falsificaron stream desbalanceado y FBO incompleto, pero una transición no reemitida por la caché o un `clear` con máscaras a medio abrir deja formas incorrectas estables-por-cámara que parpadean al moverse. *Distinguir:* correlacionar capturas consecutivas (1785–1787, 2085–2087) con los `[DRAW] st=1` intermedios: si el glitch cambia con la cámara sin líneas de superficie cercanas y sin `stream ring fence wait`, es estado/textura, no anillo ni superficie.
3. **R-3 — Contenido de textura/LOD/alpha-test en quads de sombra (D-02 hoy cubierto en Adreno 619 por `clear_tex_image_!=nullptr`, pero el fallback silencioso S-04 sigue latente como explicación portátil).** En ESTE dispositivo el `grep GL_EXT_clear_texture → available` (`gles:410`) lo descarta como activo; queda como nº3 porque cualquier regresión (driver sin la extensión, nivel no subido + sampler con mipmap en `gles:703-722`) reproduce exactamente «formas incorrectas + shimmer dependiente de cámara». *Distinguir:* `grep GL_EXT_clear_texture run.log` (una línea al arranque, `gles:410`); si dice `available` y el glitch persiste sin `WINDOW`/`swap failed`, R-3 inactivo aquí y el foco vuelve a R-1/R-2. En la misma corrida, un glitch de sombra PURO (resto del frame estable) descarta además H-01/H-02/H-04/S-05 por construcción (§4).

Lo que NO vuelve a proponerse (cerrado con evidencia): H-A/H-B/H-C, G-01, centinela magenta, fallback `glBufferSubData`, `no vertex buffer bound`, D-18/D-21/D-22/D-02/H-1/R-01/R-02/R-03/`debug_callback`, `guarded_pow`, D32F revertido, P-03/P-04/P-05 (documentados en `06` sin ser causa de sombra pura).

Riesgo macOS de los 4 diffs (H-01 en `window_android.cpp`, H-02/H-03/H-04 en `renderer_gles.cpp`): **≈ 0 por construcción** — ambos archivos son exclusivos de Android y macOS no los compila; `renderer_metal.mm`, `d3d9.cpp`, `ff.*`, `GameActivity.java`, manifests, mods, tests y `PROGRESS.md` intactos. Red de seguridad tras cada cambio: misma línea `[GLES] fps` antes/después + 0 `framebuffer incomplete` + `hidden==0` en sesión estable + el protocolo del §4 como puerta de aceptación.
