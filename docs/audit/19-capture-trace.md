# Mecanismo de captura y traza: por qué los PNG pueden salir limpios mientras la pantalla muestra glitches

Fecha: 2026-12-05. Rol: subagente de investigación. Repo: `/home/jesus/.src/MacAndreas`
(port MacAndreas → Android ARM64; todo el trabajo del port está SIN COMMIT).

Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2.
Backend conocido-bueno: `host/src/gfx/renderer_metal.mm` (macOS/Metal).
Backend nuevo: `host/src/gfx/renderer_gles.cpp` (Android/GLES).
Capa compartida: `host/src/gfx/d3d9.cpp`, `ff.cpp`/`ff.hpp`, `formats.cpp`, `sm.hpp`/`sm_msl.cpp`.

Restricciones respetadas: **NO se ha editado ningún archivo existente** (este rol
tampoco edita), no se ha ejecutado `adb`, no se ha reiniciado la app, no se ha
reconstruido el APK ni instalado nada, no se ha delegado a otros agentes.
Solo se crea este archivo: `docs/audit/19-capture-trace.md`.
Lecturas de verificación: `git status/log` (solo lectura).

## Qué NO repite este informe (ya cubierto y falsificado en otro sitio)

- `docs/shadow-glitch.md` (H1–H5) y `docs/d3d9-shared-audit.md` (H-A/H-B/H-C,
  falsificadas con logs reales: 249 draws DECR/`cull=2` y 246 INCR/`cull=3`,
  0 `shader failed` / `framebuffer incomplete`).
- `docs/gles-vs-metal.md` D-01…D-23; en particular D-09 (`read_back` idéntico),
  D-10 (`stretch` equivalente), D-17 (rebind tras `show()`/`read_back()`),
  D-18 (`write_mask` tras pools — ya integrado), D-20 (`present`/`show`
  equivalentes Metal↔GLES), D-21 (dither — ya integrado), D-22 (MIRRORONCE —
  ya integrado), D-02 (niveles sin inicializar — ya integrado).
- La dimensión que esos documentos **no** analizan es intra-Android:
  **captura-PNG vs lo que el usuario ve en la pantalla del vivo V2244**,
  y **traza `[DRAW]` vs frame comparado**. Todos los hallazgos de abajo son
  de esa dimensión.

## Convención de citas

`gles:<línea>` = `host/src/gfx/renderer_gles.cpp`,
`metal:<línea>` = `host/src/gfx/renderer_metal.mm`,
`d3d9:<línea>` = `host/src/gfx/d3d9.cpp`,
`ff:<línea>` = `host/src/gfx/ff.cpp`.
Los DIFFs son SOLO propuestos (este rol no edita); todos tocan únicamente
`host/src/gfx/renderer_gles.cpp` (solo compila en Android) salvo nota
explícita de documentación. Riesgo macOS de cada diff: 0 por construcción.

---

## H1 (confianza alta): la captura lee el backbuffer offscreen, nunca la imagen presentada

### Qué hace Metal/macOS

`MetalRenderer::present()` (`metal:848-858`): `show(bb)` codifica el quad de
letterbox + `presentDrawable` **en el mismo command buffer**, y `capture(bb)`
(`metal:922-954`) codifica un blit `copyFromTexture` **del mismo `MTLTexture`**
en ese mismo buffer antes de `submit()`. El PNG (`metal:949`,
`write_png(path, pixels.data(), w, h, w * 4)`) contiene el backbuffer crudo
(`w = t->info.width`, `h = t->info.height`, `metal:926-927`), sin barras de
letterbox, sin escalado, sin compositor.

### Qué hace Android

`GlesRenderer::present()` (`gles:861-876`):

```cpp
++frame_;                                    // gles:863
poll_trigger();                              // gles:864
tracing_ = should_capture(frame_ + 1) || trigger_frames_ > 0;  // gles:865
show(bb);                                    // gles:866: quad + eglSwapBuffers
close_ring_frame();                          // gles:867
if (should_capture(frame_))                  // gles:868
    capture(bb, ... "frame_{:05}.png", frame_);  // gles:869
```

y `capture()` → `read_rgba(RenderTarget{t, 0, 0}, w, h)` (`gles:1594-1600`)
hace `glReadPixels` del FBO offscreen. El pase de ventana `show()`
(`gles:1501-1550`) — `eglQuerySurface` (`gles:1509-1512`), clear negro
(`gles:1515-1518`), escala `scale=min(sw/w,sh/h)` con truncamiento a
`GLsizei` (`gles:1520-1522`), centrado con división entera
(`gles:1523-1524`), quad con `linear_sampler()` (`gles:1539`),
`eglSwapBuffers` + `eglSwapInterval(1)` (`gles:1541`, `gles:1474`) —
**no deja ningún rastro en el PNG**. La config EGL de la ventana
(`EGL_RED/GREEN/BLUE/ALPHA_SIZE 8`, `gles:344-346`, sin sRGB ni multisample)
y el compositor/vsync/rotación del teléfono tampoco.

### Síntoma visual esperado

Cualquier defecto exclusivo del pase de ventana sale "limpio" en
`frame_NNNNN.png`: barras/jitter de letterbox por el truncamiento
`vw/vh/vx/vy`, blur bilineal que funde o duplica shimmer (las sombras se ven
distintas a resolución de ventana que a resolución de backbuffer), tearing o
judder de vsync, y el caso extremo: si `quad_program_` falló al enlazar
(`gles:405-408` registra `[GLES] present program failed` pero continúa),
`show()` dibuja con programa 0 → **pantalla negra cada frame mientras los
PNG siguen perfectos**.

### Falsificador barato (sin hardware nuevo)

1. Comparar dimensiones: el PNG mide `t->info.width/height` (p. ej. 640×448
   del backbuffer) mientras la ventana mide `sw/sh` del `eglQuerySurface`
   (`gles:1509-1512`). Si el glitch (bandas, blur, bordes) solo existe a
   escala de ventana, es H1.
2. `adb logcat | grep -E 'present program failed|first image on screen|presenting to'`
   (`gles:407`, `gles:1547`, `gles:1476`): un `quad_program_ == 0` confirma
   pantalla-negra-con-PNG-limpio.
3. Screenshot del SO (compositor) vs `frame_NNNNN.png` del mismo instante:
   divergen solo si el defecto está después del backbuffer.

### DIFF MÍNIMO exacto (instrumentación, sin cambiar imagen)

- Archivo: `host/src/gfx/renderer_gles.cpp`. Función: `GlesRenderer::show()`.
- Antes (`gles:1509-1512`):
  ```cpp
  EGLint sw = 0;
  EGLint sh = 0;
  eglQuerySurface(display_, window_surface_, EGL_WIDTH, &sw);
  eglQuerySurface(display_, window_surface_, EGL_HEIGHT, &sh);
  ```
- Después: añadir tras el cálculo de `vw/vh/vx/vy` (`gles:1521-1524`), solo
  cuando el frame se va a capturar:
  ```cpp
  if (should_capture(frame_) || should_capture(frame_ + 1))
      std::fprintf(stderr, "[SHOW] f%llu bb=%ux%u win=%dx%d vw=%d vh=%d vx=%d vy=%d quad=%u\n",
                   (unsigned long long)frame_, t->info.width, t->info.height,
                   sw, sh, vw, vh, vx, vy, quad_program_);
  ```
- macOS: no se toca (`renderer_metal.mm` intacto; D-20 ya demostró la
  equivalencia matemática quad↔quad, lo que aquí se instrumenta es la
  ventana Android, inexistente en macOS).

---

## H2 (confianza alta): superficie ausente/congelada → pantalla vieja, PNG nuevos

### Qué hace Metal/macOS

`show()` (`metal:889-920`): si no hay `layer_` o no hay drawable, no presenta
nada; la captura (`metal:922-954`) sigue leyendo el `MTLTexture` del
backbuffer. Mismo desacople, pero en macOS la capa vive o no vive con la
ventana y es visible de inmediato.

### Qué hace Android

`show()` (`gles:1501-1550`): si `!window_surface()` → `++hidden_frames_`
y retorno temprano (`gles:1505-1507`), **sin swap**. Pero `present()` captura
después (`gles:868-874`) leyendo el FBO offscreen, que sí avanza. La
superficie se recrea al cambiar `generation` (`gles:1459-1486`,
`ma_host_android_acquire_surface`, generación que cambia en cada
attach/detach) y se libera en `eglSwapBuffers` fallido (`gles:1541-1544`).
Cada recreación registra `presenting to %dx%d window (generation %llu)`
(`gles:1476-1478`); el contador `hidden_frames_` solo aparece agregado en la
línea decenal `[GLES] %.1f fps, %llu frames, ..., %llu hidden`
(`gles:1622-1627`).

### Síntoma visual esperado

Pantalla congelada (o negra tras rotación/background) con glitches
"persistentes" que en realidad son un frame viejo, mientras
`frame_NNNNN.png` avanza limpio frame a frame. En el vivo V2244 esto se
dispara con gestos de sistema, barras/pantalla dividida o
`surfaceChanged/surfaceDestroyed` (`GameActivity.java:244-251`).

### Falsificador barato

`adb logcat | grep -E 'presenting to|eglSwapBuffers failed|hidden'`:
cualquier `presenting to` o `hidden > 0` durante la sesión con glitch
confirma H2 sin tocar código.

### DIFF MÍNIMO exacto (marcar capturas no presentadas)

- Archivo: `host/src/gfx/renderer_gles.cpp`. Función: `GlesRenderer::present()`.
- Antes (`gles:866-870`):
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
  ```
- macOS: no se toca.

---

## H3 (confianza alta): el trigger muestrea cada 15 frames y solo captura 3

### Qué hace Metal/macOS

Nada equivalente: Metal no tiene `MA_TRACE_TRIGGER` ni `poll_trigger()`;
`tracing_` no existe allí. Toda la maquinaria de trigger es solo-Android.

### Qué hace Android

```cpp
void poll_trigger() {                                       // gles:881-891
    if (trigger_.empty() || frame_ % 15 != 0) { return; }   // gles:882
    ...
    if (std::filesystem::exists(trigger_, ec)) {           // gles:886
        std::filesystem::remove(trigger_, ec);              // gles:887
        trigger_frames_ = 3;                                // gles:888
        std::fprintf(stderr, "[TRACE] trigger at frame %llu\n", ...); // gles:889
    }
}
```

El comentario (`gles:878-880`) dice "the next two frames are captured", pero
el código arma **tres** (`trigger_frames_ = 3`, consumidos en
`gles:871-874` con `capture(bb, trigger_dir_ / "trigger_{:06}.png")`).
`MA_TRACE_TRIGGER` se fija en `GameActivity.java:220` a
`files/trace_now` (se crea con `touch` vía `run-as`). Entre el `touch` del
usuario (que vio el glitch) y el siguiente múltiplo de 15 pueden pasar
**hasta 14 frames**: los `trigger_*.png` muestran el después — a menudo ya
limpio — mientras el ojo recuerda el antes.

### Síntoma visual esperado

"Toqué `trace_now` durante el parpadeo y los tres PNG salieron limpios":
esperable si el parpadeo es intermitente (conteo de volúmenes, streaming) y
el glitch ya rotó cuando empezó la captura.

### Falsificador barato

Comparar `mtime` de `files/trace_now` con `[TRACE] trigger at frame N`
(`gles:889`): `N - frame_del_glitch` ∈ [0,14] confirma la deriva. Si los
tres `trigger_*.png` corresponden a frames posteriores al reportado, H3
explica la "limpieza".

### DIFF MÍNIMO exacto (eliminar la latencia)

- Archivo: `host/src/gfx/renderer_gles.cpp`. Función:
  `GlesRenderer::poll_trigger()`.
- Antes (`gles:882`):
  ```cpp
  if (trigger_.empty() || frame_ % 15 != 0) {
  ```
- Después:
  ```cpp
  if (trigger_.empty()) {
  ```
  (y corregir el comentario de `gles:878-880` de "two frames" a "three
  frames"). Coste: un `std::filesystem::exists` por frame en vez de uno cada
  15; despreciable frente a un frame de GTA.
- macOS: no se toca (no existe ese código en Metal).

---

## H4 (confianza media-alta): `[DRAW]` omite dimensiones que sí cambian la imagen

### Qué hace Metal/macOS

Metal no emite traza por draw; la comparación histórica se hizo sobre la
traza GLES contra el resumen del coordinador.

### Qué hace Android

`trace_draw()` (`gles:1568-1587`) registra: `prim/n/idx`, tamaño del RT,
`depth`, `vs/ps/stages`, `tex0` (¡solo tamaño de la textura 0!),
blend/src/dst/op/máscaras, `z/st/ref/rm/wm`, caras F/B, `cull/bias`,
`pre/light/fog/at`. Se emite solo si `tracing_` (`gles:747-749`), que
`present()` arma para el frame siguiente (`gles:865`). `[CLEAR]` (`gles:596-602`)
sí registra `flags/vp/rt/depth`, pero tampoco rects detallados.
**Ausentes en ambas líneas**: `Viewport` del draw (`gles:713-715`,
`set_viewport`), `scissor` + `scissor_enable` (`gles:716-726`), samplers
(`gles:703-707`), texturas 1–7, `face/level` del RT, identidad del RT (solo
`w/h + depth 0/1`: dos targets del mismo tamaño son indistinguibles),
`blend_color`, y el camino `draw_light_pools` (no pasa por `trace_draw`).

### Síntoma visual esperado

Dos frames con streams `[DRAW]` idénticos (los conteos 249/246 que
falsificaron H-A/H-B) pueden verse distinto por viewport/scissor erróneos,
sampler distinto con textura del mismo tamaño, o RT equivocado del mismo
tamaño. Declarar "estado idéntico" sobre `[DRAW]` es declarar equivalencia
sobre una proyección incompleta del estado.

### Falsificador barato

Re-correr la escena del glitch con la traza ampliada (ver diff) y buscar
diferencias en `vp/sc/rt` entre un frame con glitch y uno sin él. Si
aparecen, H4 es la causa raíz de la falsa equivalencia.

### DIFF MÍNIMO exacto (ampliar la traza, solo logs)

- Archivo: `host/src/gfx/renderer_gles.cpp`. Función:
  `GlesRenderer::trace_draw()`.
- Antes (`gles:1571-1574`, selección):
  ```cpp
  "[DRAW] f%llu #%llu prim=%u n=%u idx=%u rt=%ux%u depth=%d vs=%llx ps=%llx ..."
  ```
- Después: añadir al formato (los datos ya están en `c`: `c.viewport`,
  `c.scissor`, `c.scissor_enable`, `color_`/`depth_` como punteros, caras y
  niveles) p. ej.:
  ```cpp
  " vp=%d,%d,%u,%u sc=%d,%d,%d,%d,scen=%u rt=%p/%u/%u"
  , c.viewport.x, c.viewport.y, c.viewport.width, c.viewport.height
  , c.scissor.left, c.scissor.top, c.scissor.right, c.scissor.bottom
  , c.scissor_enable, (void*)color_.texture, color_.face, color_.level
  ```
  (adaptar nombres a los campos reales de `DrawCall`/`RenderTarget` en
  `renderer.hpp`; cambio solo de `fprintf`, sin efecto en imagen).
- macOS: no se toca.

---

## H5 (confianza media): `frame_` vs `image_frame_` — los `movie_*.png` no tienen traza

### Qué hace Metal/macOS

Idéntico esquema dual (`metal:848-858` vs `metal:860-878`): `frame_%05.png`
con `frame_` y `movie_%05.png` con `image_frame_`, ambos filtrados por el
mismo `should_capture()` (`metal:884-887`). Documentado en
`ROADMAP.md:612` ("Movie frames are captured as `movie_NNNNN.png` with the
same `--capture-frames` numbers") y `README.md:182`.

### Qué hace Android

`present(bb)` numera con `frame_` (`gles:863,869`); `present_image(bgra,...)`
numera con `image_frame_` (`gles:904,908`) y comparte la misma
`capture_frames` (`gles:1589-1592`, alimentada por `--capture-frames` en
`main.cpp:223-234`, en Android vía `--es args` según
`GameActivity.java:208-215`). La ruta movie **nunca** activa `tracing_` ni
llama a `trace_draw` (no hay `DrawCall`s: es `upload` + `show`, `gles:893-911`).

### Síntoma visual esperado

Comparar `movie_00100.png` (frame de vídeo 100) con las líneas `[DRAW] f100`
(frame de juego 100) y concluir "la captura está limpia pero la traza dice
X": se comparan dos relojes distintos; la traza de ese instante no existe.

### Falsificador barato

Prefijo del fichero: `frame_` ↔ `[DRAW] fN` (`gles:1575` imprime
`frame_ + 1`, coherente con `gles:865/869`); `movie_` ↔ sin traza posible.
Si el PNG problemático es `movie_*`, H5 descarta de un plumazo cualquier
conclusión sacada de `[DRAW]`.

### DIFF MÍNIMO exacto (hacer la confusión imposible)

- Archivo: `host/src/gfx/renderer_gles.cpp`. Función:
  `GlesRenderer::present_image()`.
- Antes (`gles:907-908`):
  ```cpp
  if (should_capture(image_frame_)) {
      capture(image_, options_.capture_dir / std::format("movie_{:05}.png", image_frame_));
  }
  ```
- Después (log que ancle el reloj):
  ```cpp
  if (should_capture(image_frame_)) {
      std::fprintf(stderr, "[CAPTURE] movie frame %llu (game frame %llu, untraced)\n",
                   (unsigned long long)image_frame_, (unsigned long long)frame_);
      capture(image_, options_.capture_dir / std::format("movie_{:05}.png", image_frame_));
  }
  ```
- macOS: no se toca (allí el esquema es el mismo y correcto; el diff solo
  añade un log en Android).

---

## H6 (confianza media-baja): el alfa se borra a propósito en el PNG

### Qué hace Metal/macOS

`capture()` fuerza `pixels[i] = 255` en cada alfa (`metal:946-948`) y
`write_png` declara `kCGImageAlphaNoneSkipFirst` (`metal:245`).

### Qué hace Android

`capture()` intercambia R/B si `bgra_storage` y fuerza `scratch_[i+3] = 255`
(`gles:1603-1608`); `write_png` declara
`ANDROID_BITMAP_FLAGS_ALPHA_OPAQUE` + `ADATASPACE_SRGB` (`gles:317-323`,
`AndroidBitmap_compress`). Para el backbuffer (X8 → `info.opaque`, `d3d9:1557`;
swizzle `A→ONE` en `gles:464-466`) la pantalla también ve alfa 1, así que
aquí no hay divergencia pantalla↔PNG. Pero los RT intermedios A8
(`opaque=false`) **sí** propagan su alfa al color final vía blending
(`SRC_ALPHA_SATURATE`, `ff.cpp:300-308`) y alpha-test de quads
(`ff.cpp:361-363,664-666`), y **ninguno de ellos se captura jamás**
(solo `bb`/`image_` pasan por `capture()`, `gles:869,908`).

### Síntoma visual esperado

Un bug de alfa intermedio (p. ej. alfa rancia tras pools — D-18, ya
arreglado — o en rasters de shadow camera) deja el color final corrupto de
forma que el PNG reproduce el color pero **destruye la prueba** (el alfa que
lo causó). El PNG sirve para ver el daño, no la causa.

### Falsificador barato

`read_back()` (`gles:837-859`, usado por `LockRect` en `d3d9:752-754`)
**conserva** el alfa (copia `s[3]`→`d[3]` sin forzar, `gles:847-856`):
volcar `read_back` del backbuffer del frame con glitch y comparar su alfa
con el PNG (todo 255). Si el alfa real varía donde el PNG es opaco, la
causa vive en el canal que la captura borra.

### DIFF MÍNIMO exacto (PNG diagnóstico con alfa, opt-in)

- Archivo: `host/src/gfx/renderer_gles.cpp`. Funciones: `capture()` /
  `write_png()`.
- Antes (`gles:1603-1608`):
  ```cpp
  for (size_t i = 0; i < scratch_.size(); i += 4) {
      if (t->bgra_storage) {
          std::swap(scratch_[i], scratch_[i + 2]);
      }
      scratch_[i + 3] = 255;
  }
  ```
- Después:
  ```cpp
  bool keep_alpha = std::getenv("MA_CAPTURE_KEEP_ALPHA") != nullptr;
  for (size_t i = 0; i < scratch_.size(); i += 4) {
      if (t->bgra_storage) {
          std::swap(scratch_[i], scratch_[i + 2]);
      }
      if (!keep_alpha) {
          scratch_[i + 3] = 255;
      }
  }
  ```
  (con `info.flags = keep_alpha ? 0 : ANDROID_BITMAP_FLAGS_ALPHA_OPAQUE` en
  `gles:322`). Solo diagnóstico; por defecto el comportamiento no cambia.
- macOS: no se toca.

---

## H7 (confianza baja, higiene): los fallos de captura son silenciosos

### Qué hace Metal/macOS

`capture()` registra `[CAPTURE]` solo en éxito (`metal:949-951`); en fallo
de `write_png`/`blit` tampoco hay log. Misma higiene laxa en ambos.

### Qué hace Android

`write_png()` (`gles:312-329`) devuelve `false` si `fopen` falla o
`AndroidBitmap_compress` devuelve error, y `capture()` (`gles:1594-1612`)
solo registra en éxito (`gles:1609-1611`). `read_rgba()` (`gles:1552-1564`)
devuelve `true` siempre que el FBO exista (nunca comprueba `glGetError`).
Un PNG ausente (disco lleno, ruta `@files` mal expandida en
`GameActivity.java:213`, compresor sin memoria) se confunde con "ese frame
no se pidió".

### Síntoma visual esperado

Huecos en la secuencia `frame_*.png` interpretados como "el glitch no se
capturó" cuando en realidad la captura falló.

### Falsificador barato

Contar PNGs frente a frames pedidos; cualquier hueco con `capture_all` o
frame listado es H7 hasta demostrar lo contrario.

### DIFF MÍNIMO exacto (log de error)

- Archivo: `host/src/gfx/renderer_gles.cpp`. Función: `GlesRenderer::capture()`.
- Antes (`gles:1609-1611`):
  ```cpp
  if (write_png(path, scratch_.data(), w, h)) {
      std::fprintf(stderr, "[CAPTURE] %s\n", path.c_str());
  }
  ```
- Después:
  ```cpp
  if (write_png(path, scratch_.data(), w, h)) {
      std::fprintf(stderr, "[CAPTURE] %s\n", path.c_str());
  } else {
      std::fprintf(stderr, "[CAPTURE] FAILED %s\n", path.c_str());
  }
  ```
- macOS: no se toca.

---

## Veredicto explícito: la orientación de filas es CORRECTA (no perseguir)

Se deja constancia para evitar trabajo duplicado: los PNG **no** salen
invertidos. Cadena de evidencia: el VS generado espeja Y
(`ff.cpp:1117-1118`, `gl_Position = float4(o.pos.x, -o.pos.y, ...)`),
convención documentada en la cabecera (`gles:11-15`: "viewports, scissors,
blits and glReadPixels use D3D rows directly"), uploads sin flip
(`gles:501-538`, fila r → fila r), `read_back` fila→fila en ambos backends
(D-09, `gles:837-859` vs `metal:817-846`), y el único flip del sistema en
`show()` (`gles:1535-1539`, quads idénticos al Metal `metal:52-57,908`).
`glReadPixels` devuelve bottom-up lo que el espejo almacenó como D3D
top-down: el PNG (origen arriba-izquierda en `AndroidBitmap_compress`)
queda top-first, igual que en Metal. Falsificador ya disponible: el texto
del HUD se lee correctamente en los PNG existentes. **No se propone diff.**

---

## Las 3 causas más probables NO cubiertas por los documentos previos

1. **Defecto exclusivo del pase de ventana (H1 + H2).** D-20 demostró que el
   quad GLES equivale al de Metal, pero nadie comparó el PNG contra la
   pantalla del vivo: letterbox/escala bilineal con truncamiento entero
   (`gles:1520-1524`), config EGL de ventana (`gles:344-346`), vsync
   (`gles:1474`), compositor/rotación, superficie congelada con
   `hidden_frames_` (`gles:1505-1507,1622-1627`) y pantalla negra por
   `quad_program_ == 0` (`gles:405-408`) son todos invisibles en
   `frame_*.png` por construcción (`gles:866-869` captura el FBO, no la
   ventana). Primer paso: `[SHOW]` + `hidden` en logcat (diffs H1/H2).
2. **Comparación temporal o dimensionalmente incorrecta (H3 + H4).** El
   trigger llega hasta 14 frames tarde (`gles:882`) y captura 3 frames
   (no 2 como dice `gles:878-880`), así que los `trigger_*.png` pueden ser
   el "después limpio"; y la equivalencia de streams que falsificó H-A/H-B
   se declaró sobre un `[DRAW]` (`gles:1568-1587`) que omite
   viewport/scissor/samplers/identidad del RT — dos frames "idénticos" en
   traza pueden diferir en pantalla. Primer paso: quitar el `% 15` y ampliar
   la traza (diffs H3/H4).
3. **Reloj equivocado o canal borrado (H5 + H6).** `movie_NNNNN.png`
   comparte numeración de `--capture-frames` pero usa `image_frame_`
   (`gles:893-911`) y no tiene traza posible; cotejarlo con `[DRAW] fN` es
   comparar dos relojes. Y cuando el PNG sí es del frame correcto, su alfa
   es 255 por construcción (`gles:1607,322`), de modo que una causa que
   viva en el alfa intermedio (el único canal que `read_back`, `gles:837-859`,
   conserva) no puede confirmarse ni descartarse con PNGs. Primer paso:
   anclar el reloj en el log y volcar alfa vía `read_back` (diffs H5/H6).
