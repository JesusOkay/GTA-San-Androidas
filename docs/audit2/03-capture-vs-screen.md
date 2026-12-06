# 03 — Captura interna vs lo que VE el usuario (screencap): prueba definitiva

Fecha: 2026-12-05. Rol: subagente de investigación (solo lectura + este archivo nuevo).
Repo: `/home/jesus/.src/MacAndreas` (port MacAndreas → Android ARM64; TODO el trabajo del port SIN COMMIT).
Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2.
Backend conocido-bueno: `host/src/gfx/renderer_metal.mm` (macOS/Metal).
Backend nuevo: `host/src/gfx/renderer_gles.cpp` (Android/GLES).

Restricciones respetadas: NO se ha editado ningún archivo existente. NO se ha ejecutado
`adb`, NO se ha reiniciado la app, NO se ha reconstruido el APK, NO se ha instalado nada,
NO se ha tocado hardware, NO se ha delegado a otros agentes. Solo lectura con timeout
(`read`, `grep`, `git status/diff`, `grep` sobre `/tmp/opencode/*.log`). TODO el resultado
va en este archivo nuevo: `docs/audit2/03-capture-vs-screen.md`.

Documentos previos LEÍDOS y NO repetidos (se citan, no se re-analizan):
`docs/audit/19-capture-trace.md` (H1–H7 + veredicto de orientación de filas),
`docs/audit/06-present-window.md` (P-01..P-05), `docs/audit/20-diff-review.md`
(F1..F9), `docs/shadow-glitch.md`, `docs/d3d9-shared-audit.md`, `docs/gles-vs-metal.md`.
Lo NUEVO aquí respecto a 19 es: (a) verificación con evidencia REAL del
`round2-gameplay.log` de que la correlación PNG↔DRAW está desplazada 1 frame
(off-by-one, no solo latencia `% 15`); (b) protocolo DEFINITIVO de 1–2 imágenes
`screencap` vs `trigger_*.png` con criterio de decisión cerrado; (c) diff mínimo
para que la captura sea fehaciente (ventana pre-swap + correlación exacta),
todo solo en `renderer_gles.cpp` (riesgo macOS: ninguno por construcción).

## Estado actual verificado (punto de partida, con evidencia real)

- `GlesRenderer::present()` (`renderer_gles.cpp:876-891`): `++frame_` (`:878`),
  `poll_trigger()` (`:879`), `tracing_ = should_capture(frame_+1) || trigger_frames_>0`
  (`:880`), `show(bb)` (`:881`, quad + `eglSwapBuffers`), `close_ring_frame()` (`:882`),
  `capture(bb, frame_{:05}.png)` si `should_capture(frame_)` (`:883-884`),
  `capture(bb, trigger_{:06}.png)` si `trigger_frames_>0` (`:886-888`), `report_progress()` (`:890`).
- `GlesRenderer::poll_trigger()` (`renderer_gles.cpp:896-906`): solo muestrea si
  `frame_ % 15 == 0` (`:897`); si existe el fichero `trigger_`, lo borra y pone
  `trigger_frames_ = 3` (`:903`) + `[TRACE] trigger at frame N` (`:904`).
  Comentario (`:893-895`) dice "next two frames" pero el código captura tres.
- `GlesRenderer::show()` (`renderer_gles.cpp:1528-1577`): retorno temprano con
  `++hidden_frames_` si `!window_surface()` (`:1532-1534`, sin swap); si hay superficie:
  `eglQuerySurface(EGL_WIDTH/HEIGHT)` (`:1538-1539`), `glBindFramebuffer(GL_FRAMEBUFFER,0)`
  + `bound_fbo_=0` (`:1540-1541`), clear negro (`:1542-1545`), letterbox
  `scale=min(sw/w,sh/h)`, `vw/vh/vx/vy` (`:1547-1551`), quad con `quad_program_`,
  `linear_sampler()`, `glDrawArrays(TRIANGLE_STRIP,0,4)` (`:1557-1567`),
  `eglSwapBuffers` (`:1568`) con `release_window_surface()` + `surface_generation_=~0ull`
  si falla (`:1569-1571`), o `first image on screen` solo la primera vez (`:1572-1576`).
- `GlesRenderer::read_rgba()` (`renderer_gles.cpp:1579-1591`): bindea `GL_READ_FRAMEBUFFER`
  al FBO del color (`:1584`), `glReadPixels(0,0,w,h,GL_RGBA,UNSIGNED_BYTE)` (`:1587-1588`),
  restaura `GL_READ_FRAMEBUFFER` a `bound_fbo_` (`:1589`). NUNCA toca la ventana (FBO 0).
- `GlesRenderer::capture()` (`renderer_gles.cpp:1621-1639`): `read_rgba(RenderTarget{t,0,0},w,h)`
  (`:1627`), swap R/B si `bgra_storage` + `scratch_[i+3]=255` (`:1630-1635`),
  `write_png()` (`:1636`) que declara `ANDROID_BITMAP_FLAGS_ALPHA_OPAQUE` + `ADATASPACE_SRGB`
  (`renderer_gles.cpp:319-336`, `:329-330`) y solo loguea en éxito (`:1637`).
- `GlesRenderer::trace_draw()` (`renderer_gles.cpp:1595-1614`): imprime
  `[DRAW] f<frame_+1> #<draws_> ...` (`:1602`); se emite solo si `tracing_` (ver `draw()`,
  zona `:747-749` según 19; el número impreso es el frame SIGUIENTE al último `present`).
- Metal contratestigo: `MetalRenderer::present()` (`renderer_metal.mm:848-858`):
  `show(bb)` + `capture(bb, frame_)` en el MISMO command buffer antes de `submit()`;
  `show()` (`renderer_metal.mm:889-920`) pide `nextDrawable`, letterbox idéntico
  (`:901-906`), `presentDrawable` (`:917`); `capture()` (`renderer_metal.mm:922-954`)
  hace `copyFromTexture` del MISMO `MTLTexture` + `pixels[i]=255` (`:946-948`) en
  `completedHandler`. También captura el backbuffer, nunca la ventana — la limitación
  "PNG ≠ pantalla" existe en ambos; lo que cambia es la ventana (macOS estable vs
  EGL/compositor/rotación Android).
- Evidencia REAL `/tmp/opencode/round2-gameplay.log` (8763 líneas, partida real,
  74 programas, 12–25 fps, `hidden=0` en TODOS los reportes):
  - `[GLES] presenting to 2313x1080 window (generation 1)` (línea 403) y
    `[GLES] first image on screen: 1920x1080 into 2313x1080, 2 draws so far` (línea 404):
    backbuffer 1920×1080 centrado en ventana 2313×1080 → `scale=min(2313/1920,1080/1080)=1.0`,
    `vw=1920, vh=1080, vx=(2313-1920)/2=196, vy=0` (pilares negros de 196 px; a escala 1.0
    el bilineal es ≈ nearest, pero el PNG sigue sin contener los pilares).
  - `[TRACE] trigger at frame 1785` (línea 1879, `20:40:44.107`) →
    `[CAPTURE] .../traces/trigger_001785.png` (línea 1880, `20:40:45.292`, +1.18 s después) →
    inmediatamente `[CLEAR] f1786 ...` + `[DRAW] f1786 #450025 ...` (líneas 1882+).
    Es decir: el PNG `trigger_001785.png` es del frame 1785 pero la TRAZA que le sigue
    es del frame 1786. Patrón repetido: `trigger_001786.png` (2935) → `DRAW f1787`;
    `trigger_001787.png` (3992) → `DRAW f1788` (líneas 3995+); `trigger_002085.png`
    (5334) → `DRAW f2086`; `trigger_002086.png` (6372) → `DRAW f2087`;
    `trigger_002087.png` (7410) → `DRAW f2088`. Hay `[DRAW] f1788` / `f2088` SIN PNG
    correspondiente y PNG `trigger_001785/002085` SIN su `[DRAW]` propio.
  - `hidden=0` en líneas 4, 593, 1162, 1533, 1797, 5066, 5248, 8484, 8684; 0 líneas
    `eglSwapBuffers failed`; 1 sola `presenting to`; 6 `[CAPTURE] trigger_*`
    (1880, 2935, 3992, 5334, 6372, 7410) y 0 `[TRACE]` salvo 1879 (`f1785`) y 5333
    (`f2085`). Conclusión para ESTA sesión: H2 (superficie ausente) queda FALSIFICADO
    aquí (no hubo frames ocultos), pero el mecanismo sigue vivo para sesiones con
    gestos/barras/fold (ver H3 abajo).

---

## H1 (confianza ALTA): el PNG `trigger_N` NO tiene la traza del frame N — correlación desplazada 1 frame + latencia de hasta 14 frames

### Original Metal/macOS/vanilla
Metal no tiene `MA_TRACE_TRIGGER` ni `poll_trigger()` ni `trigger_frames_`; no hay
reloj dual captura/traza que desfasar. `present()` (`renderer_metal.mm:848-858`) numera
con `frame_` y `trace` no existe como concepto.

### Android hoy
`present()` (`renderer_gles.cpp:876-891`) hace, en orden: `++frame_` (`:878`) →
`poll_trigger()` (`:896-906`, solo si `frame_%15==0`) → `tracing_ = ... trigger_frames_>0`
(`:880`) → `show()` → `close_ring_frame()` → `capture(trigger_N)` (`:886-888`).
Los draws del frame N YA ocurrieron ANTES de su `present(N)`; `tracing_` calculado en
`present(N)` solo gobierna los draws del frame N+1 (que imprimen `[DRAW] fN+1` por
`trace_draw()` `:1602` = `frame_+1`). Cuando `poll_trigger()` dispara en N
(`trigger_frames_=3`), el `capture(trigger_N)` de ese mismo `present(N)` guarda el
backbuffer N SIN que N haya sido trazado, y los 3 PNGs (N,N+1,N+2) se emparejan con
trazas (N+1,N+2,N+3). Prueba real arriba: `TRACE@1785 → PNG trigger_001785 → DRAW f1786`;
`DRAW f1788` huérfano. Añádase la latencia `frame_%15` (`:897`): entre el `touch`
del usuario (que vio el glitch) y el siguiente múltiplo de 15 pasan 0–14 frames, así
que `trigger_*.png` puede ser el "después limpio" aunque el mecanismo fuera correcto.

### Síntoma esperado
"Toqué `trace_now` durante el parpadeo y los tres PNG salieron limpios, y la traza
parece idéntica": esperable aunque el glitch existiera, porque (a) los PNG son 1.2 s
tardíos a 11–25 fps (timestamps 1879→1880), (b) el PNG N se compara con la traza N+1,
(c) el frame con glitch (N−k, k∈[0,14]) ni se capturó ni se trazó.

### Falsificador barato (sin rebuild, solo log + ficheros existentes)
1. `grep -n "TRACE trigger\|CAPTURE.*trigger_\|\[DRAW\] f1786\|\[DRAW\] f1788" /tmp/opencode/round2-gameplay.log`:
   si cada `[CAPTURE] trigger_N` va seguido de `[DRAW] fN+1` y existe `[DRAW] fN+3`
   sin PNG (como en 1785→1786/1788 y 2085→2086/2088), H1 confirmado sin tocar código.
2. Comparar `mtime` de `files/trace_now` con `[TRACE] trigger at frame N`: `N − frame_del_glitch ∈ [0,14]` confirma la deriva H3 de 19.
3. Contar: 2 `[TRACE]` × 3 PNG = 6 `[CAPTURE] trigger_*` pero `6242` líneas `[DRAW]`
   con `1051` en `f1786` + `1053` en `f1787` (conteos del log): los DRAW huérfanos
   (`f1788`, `f2088`) existen sin PNG.

### Diff mínimo exacto (solo Android; macOS intacto)
- Archivo: `host/src/gfx/renderer_gles.cpp`. Función: `GlesRenderer::poll_trigger()` + `GlesRenderer::present()`.
- Antes (`:896-906` y `:886-888`):
  ```cpp
  void poll_trigger() {
      if (trigger_.empty() || frame_ % 15 != 0) {
          return;
      }
      // ...
      trigger_frames_ = 3;
  }
  // en present():
  if (trigger_frames_ > 0) {
      --trigger_frames_;
      capture(bb, trigger_dir_ / std::format("trigger_{:06}.png", frame_));
  }
  ```
- Después (eliminar latencia + alinear PNG con su traza; el frame que dispara ya no
  se puede trazar retroactivamente, así que se capturan N+1..N+3, cada uno CON su DRAW):
  ```cpp
  // poll_trigger devuelve true solo el frame que consume el fichero
  bool poll_trigger() {
      if (trigger_.empty()) {
          return false;
      }
      std::error_code ec;
      if (std::filesystem::exists(trigger_, ec)) {
          std::filesystem::remove(trigger_, ec);
          trigger_frames_ = 3;
          std::fprintf(stderr, "[TRACE] trigger at frame %llu\n", static_cast<unsigned long long>(frame_));
          return true;
      }
      return false;
  }
  // en present():
  bool just_triggered = poll_trigger();  // sustituye la llamada a :879
  tracing_ = should_capture(frame_ + 1) || trigger_frames_ > 0;
  show(bb);
  close_ring_frame();
  if (should_capture(frame_)) {
      capture(bb, options_.capture_dir / std::format("frame_{:05}.png", frame_));
  }
  if (just_triggered) {
      // El frame N ya se dibujó sin traza: no capturarlo para no emparejar
      // un PNG sin DRAW con DRAWs del frame siguiente. Quedan N+1..N+3.
      --trigger_frames_;  // 3 -> 2 sin capturar N
  } else if (trigger_frames_ > 0) {
      --trigger_frames_;
      capture(bb, trigger_dir_ / std::format("trigger_{:06}.png", frame_));
  }
  ```
  y corregir el comentario de `:893-895` ("next two frames" → "next three frames, N+1..N+3").
- macOS: NO se toca (`renderer_metal.mm` no tiene este código; `ff.cpp`/`d3d9.cpp` intactos).

---

## H2 (confianza ALTA): la captura lee el FBO offscreen DESPUÉS del swap — todo defecto exclusivo del pase de ventana sale limpio en el PNG

### Original Metal/macOS/vanilla
`capture()` (`renderer_metal.mm:922-954`) hace `copyFromTexture` del MISMO `MTLTexture`
del backbuffer; `show()` (`:889-920`) dibuja el quad de letterbox + `presentDrawable`
(`:917`) en el mismo buffer. El PNG tampoco contiene la ventana en macOS, pero la
ventana macOS es estable (layer persistente, sin EGL/compositor/rotación/insets).

### Android hoy
`show()` (`renderer_gles.cpp:1528-1577`) + `capture()` → `read_rgba()` (`:1579-1591`)
del FBO offscreen (`RenderTarget{t,0,0}`, `:1627`), con `w/h = t->info.width/height`
(`:1625-1626`), DESPUÉS de `show(bb)` (`present():881` antes de `:883-888`).
Nada del pase de ventana deja rastro en el PNG: `eglQuerySurface` (`:1538-1539`),
clear negro (`:1544-1545`), `scale/vw/vh/vx/vy` con truncamiento a `GLsizei`
(`:1547-1551`), `linear_sampler()` (`:1566`, bilineal), `eglSwapBuffers` + `eglSwapInterval(1)`
(`:1568`, `:1501`), config EGL de ventana 8/8/8/8 sin sRGB ni multisample
(`:351-353`), vsync/compositor/rotación del teléfono. Caso extremo: si `quad_program_==0`
(`compile/link` `:271-317`; `show()` usa `quad_program_` en `:1557` sin comprobar),
`show()` dibuja con programa 0 → pantalla negra cada frame mientras los PNG siguen
perfectos. En la sesión real: bb 1920×1080 en ventana 2313×1080 (`first image...`
línea 404) → pilares de 196 px + `linear_sampler`; el PNG mide 1920×1080, la pantalla
compuesta mide 2313×1080 (o la resolución del panel con cutout/insets).

### Síntoma esperado
Sombras que "parpadean / tienen formas incorrectas" + "cosas sueltas" SOLO en pantalla
mientras `trigger_*.png` se ven limpios, si la causa vive después del backbuffer:
truncamiento `vw/vh/vx/vy`, blur bilineal que funde shimmer de 1 px (sombras/alpha-test),
tearing/judder de vsync, pilares/barras, o pantalla negra por `quad_program_==0`.
D-20 (`gles-vs-metal.md`) declaró el quad "equivalente" matemáticamente, pero nadie
comparó PNG contra pantalla del vivo: la equivalencia matemática no cubre
truncamiento entero, filtro, EGL ni compositor.

### Falsificador barato (sin rebuild; 1–2 imágenes, ver protocolo abajo)
1. Dimensiones: `identify trigger_*.png` (debe ser 1920×1080 en esta escena) vs
   `adb shell screencap` (debe ser geometría de ventana/panel, p. ej. 2313×1080 o la
   nativa con cutout). Si el glitch (bandas, blur, bordes, pilares) solo existe a
   escala de ventana, es H2.
2. `adb logcat | grep -E 'present program failed|first image on screen|presenting to|eglSwapBuffers failed'`
   (`:1569`, `:1574`, `:1503`): `quad_program_==0` o `eglSwapBuffers failed` confirma
   pantalla-negra/vieja-con-PNG-limpio sin más código.
3. Comparación directa (protocolo definitivo abajo): `screencap` (compositor) vs
   `trigger_*.png` (backbuffer) del MISMO instante (corregido H1). Divergen ⟺ defecto
   post-backbuffer.

### Diff mínimo exacto (instrumentación fehaciente; no cambia la imagen presentada)
- Archivo: `host/src/gfx/renderer_gles.cpp`. Función: `GlesRenderer::show()` (+ `present()` para armar el flag).
- Antes (`:1566-1568`):
  ```cpp
  bind_unit0(t->tex, GL_TEXTURE_2D, linear_sampler());
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  if (!eglSwapBuffers(display_, window_surface_)) {
  ```
- Después (capturar la VENTANA antes del swap, solo cuando ese frame se va a trazar/capturar; no altera lo presentado):
  ```cpp
  bind_unit0(t->tex, GL_TEXTURE_2D, linear_sampler());
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  if (capture_window_armed_) {
      capture_window_armed_ = false;
      capture_window(window_surface_, sw, sh, frame_);  // ver helper abajo
  }
  if (!eglSwapBuffers(display_, window_surface_)) {
  ```
  con helper nuevo (solo-Android, al lado de `read_rgba` `:1579-1591`):
  ```cpp
  // Lee la ventana ANTES del swap: es lo más cercano a "lo que VE el usuario"
  // sin pasar por el compositor. Solo diagnóstico (gated por trigger/capture).
  void capture_window(EGLSurface surf, EGLint sw, EGLint sh, uint64_t n) {
      if (!surf || surf == EGL_NO_SURFACE || sw <= 0 || sh <= 0) return;
      glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
      scratch_win_.resize(static_cast<size_t>(sw) * sh * 4);
      glPixelStorei(GL_PACK_ALIGNMENT, 1);
      glReadPixels(0, 0, sw, sh, GL_RGBA, GL_UNSIGNED_BYTE, scratch_win_.data());
      glBindFramebuffer(GL_READ_FRAMEBUFFER, bound_fbo_ == ~0u ? 0 : bound_fbo_);
      // Ventana es bottom-up; write_png espera top-first: voltear filas aquí
      // (el backbuffer no lo necesita por el espejo Y del VS, ff.cpp:1117-1118;
      // la ventana sí, porque el quad ya hizo el flip en show() :1564).
      for (EGLint y = 0; y < sh / 2; ++y) {
          auto* a = scratch_win_.data() + static_cast<size_t>(y) * sw * 4;
          auto* b = scratch_win_.data() + static_cast<size_t>(sh - 1 - y) * sw * 4;
          for (EGLint x = 0; x < sw * 4; ++x) std::swap(a[x], b[x]);
      }
      for (size_t i = 0; i < scratch_win_.size(); i += 4) scratch_win_[i + 3] = 255;
      auto path = trigger_dir_ / std::format("window_{:06}.png", n);
      if (write_png(path, scratch_win_.data(), (uint32_t)sw, (uint32_t)sh))
          std::fprintf(stderr, "[CAPTURE] %s %dx%d\n", path.c_str(), sw, sh);
      else
          std::fprintf(stderr, "[CAPTURE] FAILED %s\n", path.c_str());
  }
  ```
  y en `present()` (`:880-881`), antes de `show(bb)`:
  ```cpp
  capture_window_armed_ = (trigger_frames_ > 0 || should_capture(frame_)) && !just_triggered;
  ```
  más miembro `bool capture_window_armed_ = false;` y `std::vector<uint8_t> scratch_win_;`
  junto a `scratch_` (zona `:1698-1717`). Notar el flip vertical: es INTENCIONADO y
  opuesto al backbuffer (veredicto de orientación de 19: el VS espeja Y para el FBO;
  la ventana ya viene flipeada por el quad `:1564`, así que `glReadPixels(0)` debe
  voltearse para quedar top-first como el PNG del compositor).
- macOS: NO se toca. Riesgo Android: un `glReadPixels(sw×sh)` extra solo en frames
  con trigger/captura (3 por toque, no por frame); no cambia la imagen (lectura
  pre-swap del default framebuffer), solo stalls esos 3 frames (asumible y, de hecho,
  deseable para correlación exacta).

---

## H3 (confianza MEDIA-ALTA como mecanismo; FALSIFICADO en la sesión round2, vivo para sesiones con gestos)

### Original Metal/macOS/vanilla
`show()` (`renderer_metal.mm:889-920`): si no hay `layer_` o drawable nil, no presenta;
`capture()` (`:922-954`) sigue leyendo el `MTLTexture`. Mismo desacople, pero la capa
macOS no aparece/desaparece con gestos del sistema.

### Android hoy
`show()` (`:1532-1535`): si `!window_surface()` → `++hidden_frames_` y retorno SIN swap.
`window_surface()` (`:1486-1513`) recrea el EGL surface cuando cambia `generation`
(`ma_host_android_acquire_surface`, cambia en cada attach/detach) y lo libera en
`eglSwapBuffers` fallido (`:1568-1571` + `release_window_surface()` `:1515-1526`).
Pero `present()` captura DESPUÉS (`:883-888`) leyendo el FBO offscreen, que SÍ avanza.
Contador agregado cada 10 s (`report_progress()` `:1641-1658`, `hidden_frames_` en `:1654`).
En round2: `hidden=0` siempre, 1 solo `presenting to`, 0 `eglSwapBuffers failed` →
H3 NO explica los PNG limpios de ESA sesión (se descarta aquí, no se persigue).
Sigue siendo el mecanismo #1 para sesiones del usuario con swipe de barras
(`GameActivity.java:233-239`), rotación 0°↔180° (`sensorLandscape`), fold o
background: pantalla congelada (frame viejo) con PNG nuevos que avanzan limpios.

### Síntoma esperado
Pantalla congelada/negra con glitches "persistentes" (en realidad un frame viejo)
mientras `frame_*.png` / `trigger_*.png` avanzan perfectos frame a frame.

### Falsificador barato
`adb logcat | grep -E 'presenting to|eglSwapBuffers failed|hidden'` durante la sesión
con glitch: cualquier `presenting to` extra, `eglSwapBuffers failed` o `hidden > 0`
confirma H3 sin rebuild. En round2 dio 0 → H3 falsificado para esa sesión.

### Diff mínimo exacto (marcar capturas no presentadas; solo logs)
- Archivo: `host/src/gfx/renderer_gles.cpp`. Función: `GlesRenderer::present()`.
- Antes (`:881-888`):
  ```cpp
  show(bb);
  close_ring_frame();
  if (should_capture(frame_)) {
      capture(bb, options_.capture_dir / std::format("frame_{:05}.png", frame_));
  }
  ```
- Después:
  ```cpp
  uint64_t hidden_before = hidden_frames_;
  show(bb);
  close_ring_frame();
  if (should_capture(frame_)) {
      if (hidden_frames_ != hidden_before)
          std::fprintf(stderr, "[CAPTURE] frame %llu was NOT presented (surface missing)\n",
                       (unsigned long long)frame_);
      capture(bb, options_.capture_dir / std::format("frame_{:05}.png", frame_));
  }
  if (trigger_frames_ > 0 /* tras el ajuste H1 */) {
      if (hidden_frames_ != hidden_before)
          std::fprintf(stderr, "[CAPTURE] trigger %llu was NOT presented (surface missing)\n",
                       (unsigned long long)frame_);
      // ... capture trigger/window ...
  }
  ```
- macOS: NO se toca.

---

## H4 (confianza MEDIA): la captura es una sonda que perturba el tiempo — puede OCULTAR races de anillo/fence + borra el alfa que causó el daño

### Original Metal/macOS/vanilla
`capture()` Metal (`:941-953`) es ASÍNCRONA (`completedHandler`, `pending_captures_`);
no stalla el encoder. El alfa también se fuerza a 255 (`:946-948`), misma destrucción
de prueba (documentado en 19-H6, no se repite el análisis).

### Android hoy
`capture()` (`:1621-1639`) es SÍNCRONA: `glReadPixels` 1920×1080×4 ≈ 8 MB + compresión
PNG vía `AndroidBitmap_compress` (`:330`) EN EL HILO DE JUEGO, después de
`close_ring_frame()` (`:882`, con R-01 drenar-fences + R-03 `glFinish()` si expira,
`:1076`). Efecto sonda doble: (a) añade ~1.2 s por PNG a 11–25 fps en round2
(1879→1880, y caída 25.5→11.3 fps en líneas 1797→5066 durante las capturas) — un
stall que SINCRONIZA CPU/GPU y puede hacer desaparecer justo la corrupción por
sobrescritura del anillo tras `fence wait` expirado (F8 de 20: `Ring::wait`
`:1057-1076` sigue adelante con `memcpy` aunque el fence expire); (b) `scratch_[i+3]=255`
(`:1634`) + `ANDROID_BITMAP_FLAGS_ALPHA_OPAQUE` (`:329`) destruyen el canal alfa:
un bug de alfa intermedio (pools D-18 ya arreglado, rasters de shadow camera) deja el
color corrupto pero la prueba del alfa desaparece (el `read_back()` de `d3d9.cpp:752-754`
vía `read_rgba` `:837-859` SÍ conserva el alfa — es el testigo que el PNG no es).

### Síntoma esperado
(a) Glitch intermitente ("casi lo tienes", formas incorrectas un instante, "cosas
sueltas") que DESAPARECE en los 3 frames con trigger pero reaparece sin trigger:
típico de race de sincronización enmascarada por la propia captura. (b) PNG con color
corrupto pero alfa 255 en todas partes: confirma el daño, oculta la causa.

### Falsificador barato
(a) `grep "stream ring fence wait" logcat` (F8 de 20; si no aparece, race no
confirmado pero tampoco descartado cuando la captura lo estabiliza) + comparar
fps con/sin trigger en round2 (25.5→11.3→18.1→12.3 fps en 1797/5066/5248/8484:
la captura cuesta ~50 % fps, sonda confirmada). (b) Volcar `read_back` del backbuffer
del frame con glitch (conserva alfa) y comparar su alfa con el PNG (todo 255):
si difieren donde el PNG está corrupto, la causa vive en el alfa.
(c) Test Linux existente sin dispositivo: `ctest -N` / `test_shadergen --check-glsl`
no aplica aquí (sonda de tiempo, no de shader); el falsificador es logcat, no Linux.

### Diff mínimo exacto (opt-in, sin cambiar el PNG por defecto)
- Archivo: `host/src/gfx/renderer_gles.cpp`. Funciones: `capture()` / `write_png()`.
- Antes (`:1630-1636` y `:329`):
  ```cpp
  for (size_t i = 0; i < scratch_.size(); i += 4) {
      if (t->bgra_storage) { std::swap(scratch_[i], scratch_[i + 2]); }
      scratch_[i + 3] = 255;
  }
  ```
- Después (diagnóstico con alfa, opt-in por env; por defecto idéntico):
  ```cpp
  bool keep_alpha = std::getenv("MA_CAPTURE_KEEP_ALPHA") != nullptr;
  for (size_t i = 0; i < scratch_.size(); i += 4) {
      if (t->bgra_storage) { std::swap(scratch_[i], scratch_[i + 2]); }
      if (!keep_alpha) { scratch_[i + 3] = 255; }
  }
  ```
  (y en `write_png()` `:329`: `info.flags = keep_alpha ? 0 : ANDROID_BITMAP_FLAGS_ALPHA_OPAQUE;`
  pasando el flag como parámetro; PLACEHOLDER de edición: añadir `bool keep_alpha=false`
  a la firma de `write_png` en `:319` y en su declaración). Más log de fallo (H7 de 19):
  ```cpp
  if (write_png(path, scratch_.data(), w, h)) {
      std::fprintf(stderr, "[CAPTURE] %s\n", path.c_str());
  } else {
      std::fprintf(stderr, "[CAPTURE] FAILED %s\n", path.c_str());
  }
  ```
- macOS: NO se toca.

---

## Prueba DEFINITIVA con 1–2 imágenes (protocolo cerrado, sin ambigüedad)

Objetivo: decidir con UNA sola corrida si `trigger_*.png` PUEDE salir limpio con la
pantalla glitcheada, y de qué lado vive el defecto. Requiere el diff H1+H2 aplicado
(una sola rebuild); si no se puede rebuildar, usar la variante B (sin código).

### Variante A (fehaciente, con el diff H1+H2+H3 aplicado; RECOMENDADA — 1 corrida, 2 imágenes)

1. Arrancar la app con captura armada (los `--es args` van últimos y ganan; el trigger
   evita reiniciar):
   `adb shell "run-as org.macandreas.android touch files/trace_now"` EN EL INSTANTE
   en que se VE el glitch (sombras parpadeantes / formas incorrectas), y CASI A LA VEZ
   (≈1 s de ventana, el orden no importa tras el fix H1 porque los PNG serán N+1..N+3):
   `adb shell screencap -p /sdcard/screen_glitch.png`.
2. Esperar 5 s (a 11–25 fps los 3 PNG + 3 window-PNG + DRAW tardan ~3–4 s; ver
   timestamps 1879→3992: ~2.6 s por tanda). Tirar del log:
   `adb logcat -d | grep -E 'TRACE trigger|CAPTURE|hidden|eglSwapBuffers failed|presenting to' > corrida.log`
   y extraer:
   `adb shell "run-as org.macandreas.android ls -l files/traces/"` →
   debe haber `trigger_00NNNN.png` + `window_00NNNN.png` con EL MISMO N (N+1..N+3 tras H1)
   más `[DRAW] fN` / `[CLEAR] fN` en logcat para cada N.
3. `adb shell "run-as org.macandreas.android cp files/traces/trigger_*.png files/traces/window_*.png /sdcard/" && adb pull /sdcard/screen_glitch.png . && adb pull /sdcard/trigger_00NNNN.png . && adb pull /sdcard/window_00NNNN.png .`
4. Comparar (misma N, p. ej. N+1):
   - Recortar `screen_glitch.png` a la ventana EGL (`2313×1080` según `presenting to`;
     ver `first image on screen` para `vx/vy/vw/vh`) y `window_N.png` (ya es `sw×sh`):
     deben coincidir salvo compresión/compositor (tolerancia: pilares negros +1 LSB por dither-off D-21).
   - Comparar `trigger_N.png` (1920×1080, backbuffer) vs zona `vw×vh` de `window_N.png`
     (reescalada con el mismo `scale` entero/truncado de `show()` `:1547-1551`):
     deben coincidir salvo filtro bilineal.
   - Leer `[DRAW] fN` / `[CLEAR] fN` de esa N (ahora SÍ corresponden tras H1).

Criterio de decisión CERRADO (una sola corrida):
| `trigger_N.png` (bb) | `window_N.png` (pre-swap) | `screencap` (compositor) | Veredicto |
|---|---|---|---|
| limpio | limpio | con glitch | defecto EN EL COMPOSITOR / rotación / superficie posterior al swap (fuera de GL; ver P-01/P-02 de 06). |
| limpio | con glitch | con glitch | defecto EXCLUSIVO del pase de ventana (H2: letterbox/truncamiento/bilineal/`quad_program_==0`). El PNG interno es inocente por construcción. |
| con glitch | con glitch | con glitch | defecto AGUAS ARRIBA del backbuffer (sombras/estado/texturas/pools; el PNG lo reproduce: usar su `[DRAW] fN` + alfa `read_back` H4). |
| con glitch | limpio | limpio | imposible salvo bug en `capture_window` (flip/stride); repetir (falsifica el propio diff). |
| limpio solo con trigger, glitch sin trigger | — | — | efecto SONDA (H4/F8): la captura sincroniza y oculta el race; causa en sincronización de anillo, no en estado. |

Respuesta a la pregunta del tema: **SÍ, las capturas internas PUEDEN salir LIMPIAS
mientras la pantalla tiene glitches**, por DOS vías ya demostradas en código (y una
probada en log): (i) todo defecto post-backbuffer es invisible al PNG por construcción
(`show()` `:1528-1577` vs `read_rgba()` `:1579-1591` del FBO); (ii) `hidden/swap-failed`
(`:1532-1535`, `:1568-1571`) deja PNG nuevos con pantalla vieja; (iii) en round2 los
PNG `trigger_1785/2085` son del frame ANTERIOR a su traza (off-by-one H1 probado con
timestamps 1879→1882 y DRAW huérfanos `f1788/f2088`), así que "PNG limpio + traza
idéntica" comparó frames distintos.

### Variante B (sin rebuild; 2 imágenes, validez parcial)
Si no se aplica el diff: tocar `trace_now` + `screencap` en el mismo segundo, y al
comparar USAR `trigger_{N+1}.png` (no `trigger_N.png`) contra la zona correspondiente
de `screencap`, y la traza `[DRAW] fN+1` (no `fN`). Regla: el PNG N nunca tiene su
DRAW; el DRAW N+1 corresponde al PNG N+1. Si `hidden>0` o `eglSwapBuffers failed`
aparecen en esa ventana, la comparación queda INVALIDADA (pantalla vieja). Esta variante
no distingue H2 de compositor (falta `window_N.png`); solo distingue
"backbuffer-limpio vs backbuffer-sucio".

Comandos exactos de verificación (variante A, una sola corrida; todos con timeout;
no dejar `adb logcat` colgado — usar `-d` o `-T`):
```bash
timeout 20 adb shell "run-as org.macandreas.android touch files/trace_now" &
sleep 0.5; timeout 20 adb shell screencap -p /sdcard/screen_glitch.png
sleep 5; timeout 20 adb logcat -d | grep -E 'TRACE trigger|CAPTURE|hidden|eglSwapBuffers failed|presenting to|first image' | tee corrida.log
timeout 20 adb shell "run-as org.macandreas.android ls -l files/traces/" | tee traces.ls
# tirar las 2 imágenes del MISMO N (elegir el N central, con DRAW completo):
timeout 30 adb shell "run-as org.macandreas.android cp files/traces/trigger_002086.png files/traces/window_002086.png /sdcard/; run-as org.macandreas.android cp /sdcard/screen_glitch.png files/screen_glitch.png" 2>/dev/null || true
timeout 20 adb pull /sdcard/screen_glitch.png ./screen_glitch.png
# comparar dimensiones primero (falsificador H2 en 5 s):
file trigger_*.png window_*.png screen_glitch.png
python3 -c "from PIL import Image; bb=Image.open('trigger_002086.png'); w=Image.open('window_002086.png'); s=Image.open('screen_glitch.png'); print('bb',bb.size,'win',w.size,'screen',s.size)"
grep -n "DRAW f2086" corrida.log | head -5; grep -c "DRAW f2086" corrida.log
```
Éxito = `window_N.png` y `screen_glitch.png` (recortada) coinciden a simple vista en
la zona del glitch Y `trigger_N.png` + `[DRAW] fN` existen para el mismo N. Entonces la
tabla de arriba decide sin segunda corrida.

---

## Las 3 causas más probables de los glitches RESTANTES y cómo distinguirlas con UNA sola corrida (la de arriba)

1. **Defecto exclusivo del pase de ventana (H2; confianza ALTA como explicación de "PNG limpio / pantalla glitch").**
   Mecanismo: letterbox con truncamiento entero (`vw/vh/vx/vy`, `show()` `:1547-1551`),
   reescalado bilineal permanente (`linear_sampler()` `:1566`; backbuffer 1920×1080 vs
   ventana 2313×1080 probados en 403–404), `quad_program_==0` → pantalla negra con PNG
   perfectos, o vsync/compositor. No toca macOS (solo `renderer_gles.cpp` + EGL).
   Se distingue en la corrida única porque `trigger_N.png` sale LIMPIO mientras
   `window_N.png` y `screencap` muestran EL MISMO glitch (fila 2 de la tabla).
   Si es esta, el fix vive en `show()` (nearest / escala exacta / validar `quad_program_`),
   no en sombras/estado — y D-20 queda acotado a "equivalencia matemática, no visual".

2. **Correlación temporal/dimensional incorrecta (H1+H4 de 19 + F2/F7 de 20; confianza ALTA como explicación de "ya casi lo tienes").**
   Mecanismo: se declaró "backbuffer limpio + traza idéntica" comparando PNG_N con
   DRAW_N+1 (off-by-one probado: `TRACE@1785→PNG1785→DRAW f1786`, DRAW `f1788` huérfano),
   con hasta 14 frames de deriva (`%15`), sobre una traza `[DRAW]` (`:1595-1614`) que
   omite viewport/scissor/samplers 1–7/identidad del RT (H4 de 19) y con alfa borrado
   (`:1634`, `:329`). El frame con el glitch real nunca se comparó.
   Se distingue en la corrida única porque, tras el fix H1, `trigger_N.png` + `window_N.png`
   + `[DRAW] fN` del MISMO N muestran el glitch JUNTOS (fila 3), o porque el glitch
   aparece en `DRAW fN+3`/PNG ausente. Si es esta, el siguiente paso es ampliar la traza
   (`vp/sc/rt`, diff H4 de 19) y volcar alfa vía `read_back` (H4 arriba), no tocar el
   formato de depth ni los samplers.

3. **Race de sincronización CPU/GPU enmascarado por la propia captura (F8 de 20 + H4 arriba; confianza MEDIA, la única que explica "formas incorrectas / cosas sueltas" de UN frame).**
   Mecanismo: `Ring::wait` (`:1057-1076`, R-01/R-03) sigue adelante con `memcpy` aunque el
   fence expire (`glFinish()` solo en expiración); el draw SÍ se emite, con vértices a
   medio escribir → geometría corrupta un frame, no reproducible por escena (difiere de
   H-A conteo sistemático y H-B descarte silencioso de `d3d9-shared-audit.md`, ambos
   falsificados con 246/249 draws). La captura síncrona de 8 MB + PNG (≈1.2 s/PNG,
   caída 25.5→11.3 fps en round2) sincroniza y lo OCULTA justo en los frames con trigger.
   No toca macOS (anillo solo-Android; Metal renombra buffers).
   Se distingue en la corrida única porque el glitch aparece en `screencap`/`window_N.png`
   de frames SIN trigger pero DESAPARECE en los 3 frames con `trigger/window_N.png` +
   `[DRAW]`, con `grep "stream ring fence wait"` positivo o fps con trigger ≪ fps sin
   trigger. Si es esta, el fix es orphan/skip en `Ring::write()` al expirar (F8 de 20),
   no más instrumentación de captura.

Nota honesta de alcance (heredada de 06-P03 y 20-F1/F4, no re-analizada): si el glitch
restante es parpadeo SOLO de sombras lejanas con el resto del frame estable, NO puede
salir de H2/H3 (agnósticos al contenido); con `shadow_distance=1` (F1) y D24 (F4) el
rango está recortado y el z-fighting enmascarado — igualar a `4.0` + D32F en la MISMA
corrida (vía `--es args`, sin rebuild) decide si H1/F4 de `shadow-glitch.md` volvieron.
