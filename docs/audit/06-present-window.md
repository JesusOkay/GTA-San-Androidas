# 06 — Presentación y superficie: `show()`, `window_surface()`, EGL y ciclo de vida

- Alcance asignado: `show()`, `window_surface()`, `release_window_surface()`,
  `eglSwapBuffers`, generación de superficie, `host/src/platform/window_android.cpp`
  (`ma_host_android_set_surface` / `acquire` / `key` / `focus`), `android_bridge.h`,
  `GameActivity.java`, `AndroidManifest.xml`. Fallos de resize/orientación/letterbox,
  superficie perdida o presentación de un frame equivocado.
- Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2.
- Método: solo lectura (`read`/`grep`), sin `adb`, sin rebuild, sin modificar ningún
  archivo existente. Este documento es el único archivo escrito.
- No repite: `docs/shadow-glitch.md` (H1–H5: stencil/z-fighting/FBO/alpha-test),
  `docs/d3d9-shared-audit.md` (H-A/H-B/H-C falsificadas: 249 draws DECR/cull=2 y
  246 INCR/cull=3 reales), `docs/gles-vs-metal.md` D-01..D-23 (D-02 cero-init,
  D-18 `write_mask` tras pools, D-21 `GL_DITHER`, D-22 MIRRORONCE ya integrados;
  D-20 declaró la presentación "equivalente" — este informe baja un nivel más y
  encuentra divergencias que D-20 no cubrió: ciclo de vida y condiciones de carrera,
  no el quad de letterbox en sí).

## Resumen ejecutivo

El quad de presentación en sí es equivalente entre backends (D-20, verificado y no
repetido aquí). Las divergencias NUEVAS están en **cuándo y sobre qué superficie se
presenta**:

1. **P-01 (alta):** el hilo UI espera hasta 2 s en CADA `set_surface` (attach y
   resize incluidos), no solo en `surfaceDestroyed`. Cada `surfaceChanged` dispara
   teardown+recreación EGL completa.
2. **P-02 (media-alta):** la generación se incrementa ANTES de intercambiar la
   superficie, así que el renderer puede crear el EGL surface sobre la ventana
   VIEJA con la generación NUEVA: el primer frame tras un cambio va a la superficie
   equivocada (autocura en ~1 frame vía fallo de swap).
3. **P-03 (media):** el backbuffer se dimensiona una vez (métricas máximas del
   display) y la superficie real es otra (insets, cutout, fold, barras
   transitorias); el juego jamás hace `Reset` porque Android nunca le notifica
   resize. Resultado: letterbox + reescalado bilineal permanente de todo el frame.

Ninguna de estas produce *solo* sombras con forma incorrecta: la capa de
presentación es agnóstica al contenido. Lo que sí explica es **parpadeo de frame
completo, frames repetidos/antiguos intercalados y tirones**, que se perciben como
"glitches por todas partes" y amplifican cualquier artefacto de sombras. Si las
sombras parpadean con el resto del frame estable, la causa está aguas arriba
(estado/stencil/texturas, otros informes), no aquí.

## Referencia rápida Metal vs Android (símbolos)

| Aspecto | macOS/Metal | Android/GLES |
|---|---|---|
| Superficie de presentación | `CAMetalLayer` persistente por vista (`window.mm:743-749` `metal_layer`, fijado una vez en `window.mm:668`) | `ANativeWindow*` efímero; se sondea en CADA `present` (`renderer_gles.cpp:1459-1486` `window_surface`) |
| Registro de capa | `set_layer` guarda layer+device+formato (`renderer_metal.mm:293-300`) | `set_layer` no-op (`renderer_gles.cpp:424-426`); lo llama `d3d9.cpp:1615` con un puntero crudo (ver P-04) |
| Resize drawable | `updateDrawableSize` por evento AppKit (`window.mm:252-266`, `453-457`) sin bloquear | `surfaceChanged` → `nativeSetSurface` → espera acotada en UI + recreación EGL (`window_android.cpp:165-193`, `renderer_gles.cpp:1462-1485`) |
| Tamaño visible | `drawable.texture.width/height` por frame (`renderer_metal.mm:901-902`) | `eglQuerySurface(EGL_WIDTH/HEIGHT)` por frame (`renderer_gles.cpp:1509-1512`) |
| Letterbox | `scale=min(dw/w,dh/h)`, viewport centrado (`renderer_metal.mm:903-906`) | idéntico (`renderer_gles.cpp:1520-1524`); filtro lineal+clamp en ambos (`renderer_metal.mm:911-914`, `renderer_gles.cpp:1357-1362,1539`) |
| Swap | `presentDrawable` (`renderer_metal.mm:917`) | `eglSwapBuffers` + `eglSwapInterval(...,1)` solo al crear (`renderer_gles.cpp:1473-1474,1541-1544`) |
| Fallo de swap | N/A (drawable nil → se salta el frame, `renderer_metal.mm:893-894`) | `release_window_surface()` + `surface_generation_=~0ull` → recrea en el próximo frame (`renderer_gles.cpp:1541-1544`) |
| Backbuffer | `setup_swap_chain` + `set_layer` (`d3d9.cpp:1605-1617`); `Reset` lo recrea | mismo código; pero en Android nada vuelve a pedir `Reset` tras un resize (sin evento resize en `pump_events`, `window_android.cpp:333-377`) |
| Entrada puntero | view→cliente vía `fit_content`+`contentRect` (`window.mm:271-274`, `viewport.hpp:16-24,31-37`) | píxeles de superficie crudos (`window_android.cpp:231`, `user32.cpp:747-753`), sin mapeo letterbox (ver P-05) |

---

## P-01 (confianza ALTA): la espera acotada del hilo UI se paga en attach y resize, no solo en detach

**Qué hace Metal/macOS:** nada parecido. La `CAMetalLayer` vive lo mismo que la
vista; un resize solo cambia `drawableSize` (`window.mm:252-266`); el hilo del juego
nunca bloquea al hilo UI y no hay recreación de nada.

**Qué hace Android:**
`ma_host_android_set_surface` (`host/src/platform/window_android.cpp:165-193`)
incrementa `surface_generation` y, si el renderer estaba en la generación vieja,
**espera hasta 2 s** (`renderer_released.wait_for`, líneas 173-182) antes de
intercambiar los punteros. Esa espera existe por un motivo legítimo — tras
`surfaceDestroyed` está prohibido dibujar en la superficie (`android_bridge.h:46-48`)
— pero el código la aplica a **cualquier** cambio, incluido attach inicial con
distinto tamaño y cada `surfaceChanged` de resize:

```cpp
// window_android.cpp:171-182
uint64_t old = s.surface_generation;
++s.surface_generation;
if (s.renderer_generation != 0 && s.renderer_generation == old) {
    bool released = s.renderer_released.wait_for(... 2 s ...);
    if (!released) {
        std::fprintf(stderr, "[WINDOW] renderer did not release surface generation %llu in 2 s\n", ...);
    }
}
```

Además, cada cambio que no filtre el dedup (ver P-02) destruye y recrea el EGL
window surface (`release_window_surface`, `renderer_gles.cpp:1488-1499` +
recreación en `1463-1480`, con `eglMakeCurrent` + `eglSwapInterval` de nuevo).

**Síntoma visual esperado:** en el caso bueno (juego a 60 fps) cada `surfaceChanged`
cuesta 1 frame de stall + churn EGL (se ve en logcat como ráfaga
`[WINDOW] surface attached WxH` + `[GLES] presenting to WxH (generation N)`). En el
caso malo (hitch del juego: compilación de shader, subida de textura, fold a mitad
de animación con N `surfaceChanged` intermedios) el hilo UI se queda clavado hasta
2 s **por callback**, encadenando stalls; tras el timeout sigue adelante de todos
modos, así que la espera ni siquiera garantiza nada. En `sensorLandscape`
(`AndroidManifest.xml:28`) el giro 0°↔180° mantiene WxH y aun así dispara el ciclo
completo. Las barras de sistema transitorias
(`GameActivity.java:233-239` `BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE`) redimensionan
la superficie al aparecer/ocultarse: un swipe = stall + recreación EGL en mitad de
la partida.

**Falsificador barato (sin rebuild, solo logcat):**
`adb logcat | grep -E 'WINDOW|GLES'` durante: desbloqueo, swipe de barras,
plegado/desplegado, picture-in-picture. P-01 se confirma si cada evento imprime
`surface attached/detached` + `presenting to ... (generation N)` y, con hitches,
`renderer did not release surface generation ... in 2 s`. Contador relacionado:
`hidden_frames_` (`renderer_gles.cpp:1505-1507,1623-1627`, reporte cada 10 s).

**Diff mínimo (solo Android, NO toca macOS):** esperar únicamente al soltar:

```cpp
// ANTES (window_android.cpp:171-173):
    uint64_t old = s.surface_generation;
    ++s.surface_generation;
    if (s.renderer_generation != 0 && s.renderer_generation == old) {
// DESPUÉS:
    uint64_t old = s.surface_generation;
    // La espera solo es exigible en detach (surfaceDestroyed): tras su retorno
    // está prohibido presentar en la superficie vieja. En attach/resize el
    // renderer converge solo en el próximo present (window_surface()).
    if (window == nullptr && s.renderer_generation != 0 && s.renderer_generation == old) {
```

Archivo: `host/src/platform/window_android.cpp`, función
`ma_host_android_set_surface`. No toca macOS (archivo exclusivo de Android; el
equivalente macOS `window.mm` no tiene este camino).

---

## P-02 (confianza MEDIA-ALTA): el primer present tras un cambio puede ir a la ventana vieja

**Qué hace Metal/macOS:** `show()` pide `nextDrawable` a la layer viva
(`renderer_metal.mm:893-894`); si es nil, salta el frame. Imposible presentar a una
superficie obsoleta: la layer es estable.

**Qué hace Android:** el protocolo de generaciones está ordenado al revés para el
caso resize. En `ma_host_android_set_surface` la generación se incrementa
(`window_android.cpp:172`) **antes** de esperar e intercambiar. Durante la espera
(el mutex se libera en `wait_for`), el renderer puede entrar en `window_surface()`
(`renderer_gles.cpp:1459-1486`), adquirir **la superficie vieja con la generación
nueva** y crear el EGL surface sobre ella (líneas 1465-1478, `surface_in_use(new)`).
De hecho la espera solo puede satisfacerse por esta vía en el caso resize: el
renderer nunca vería la superficie nueva hasta que el UI la publique, así que el
despertador (`renderer_generation != old`) lo dispara necesariamente un present
ligado a la ventana vieja. La condición de recreación además no detecta sustitución
de objeto con igual generación:

```cpp
// renderer_gles.cpp:1462
if (generation != surface_generation_ || (window && window_surface_ == EGL_NO_SURFACE && window != window_)) {
```

El segundo término solo cubre `window_surface_ == EGL_NO_SURFACE`; con un EGL
surface válido y la misma generación numérica, un `s.surface` recién intercambiado
**no** dispara recreación.

**Síntoma visual esperado:** 1 frame (a veces más, si el swap a la cola muerta no
falla de inmediato) presentado a la cola equivocada: frame congelado, frame negro o
`[GLES] eglSwapBuffers failed (0x...)` seguido de autocuración
(`release_window_surface()` + `surface_generation_ = ~0ull`, líneas 1541-1544, que
fuerza recreación en el siguiente frame). En resize sobre el **mismo** `Surface`
subyacente (lo habitual en `surfaceChanged`) es benigno porque la cola es la misma;
tras `surfaceDestroyed`+recreación (nueva cola) es un frame perdido/negro. Un frame
antiguo intercalado cada N segundos se lee como parpadeo, más visible en zonas con
sombras dinámicas en movimiento (el contenido estático enmascara el frame repetido;
el contenido en movimiento no).

**Falsificador barato:** correlación temporal en logcat —
`[WINDOW] surface attached WxH` seguido en el mismo segundo por
`[GLES] eglSwapBuffers failed` o por `presenting to ...` con tamaño de la
geometría anterior (`eglQuerySurface` en `1511-1512` vs `ANativeWindow_getWidth`
logueado en `1476-1478`). Si los fallos de swap **solo** aparecen pegados a cambios
de superficie, P-02 es el mecanismo; si aparecen en juego estable, es otra cosa
(presión de memoria del compositor, no este informe).

**Diff mínimo (solo Android, NO toca macOS):** detectar sustitución de objeto
aunque la generación coincida:

```cpp
// ANTES (renderer_gles.cpp:1462):
        if (generation != surface_generation_ || (window && window_surface_ == EGL_NO_SURFACE && window != window_)) {
// DESPUÉS:
        // La generación puede llegar ligada a la ventana vieja (el host la
        // incrementa antes de intercambiar s.surface). Si el objeto cambió,
        // recrear aunque la generación coincida; un falso positivo (mismo
        // Surface tras un wrapper JNI nuevo) solo cuesta una recreación.
        if (generation != surface_generation_ || window != window_) {
```

Archivo: `host/src/gfx/renderer_gles.cpp`, función `window_surface()`. No toca
macOS. (Variante equivalente en `window_android.cpp`: publicar generación y
puntero de forma que el renderer nunca ligue generación nueva a ventana vieja;
más invasiva — preferir la de arriba.)

---

## P-03 (confianza MEDIA): backbuffer dimensionado para el display máximo, superficie real distinta, y el juego nunca se entera

**Qué hace Metal/macOS:** la vista sigue al display (`updateDrawableSize`,
`window.mm:252-266`); si el juego pide otro tamaño de cliente, la NSWindow se
redimensiona con él (`set_client_pixels`, `window.mm:720-741`, vía
`resizes_with_game`). El drawable y el backbuffer del invitado pueden diverger, pero
ambos lados tienen un camino de actualización.

**Qué hace Android:**

- `GameActivity.onCreate` fija el display **una vez** con las métricas máximas
  (`GameActivity.java:121-123` `getMaximumWindowMetrics`), y con
  `configChanges="orientation|screenSize|...` (`AndroidManifest.xml:29`) la
  actividad **no** se recrea en fold/resize: `nativeSetDisplay` no vuelve a correr.
- El tamaño de ventana del invitado sale de `screen_size()` →
  `display_pixels(0)` (`user32.cpp:659-674`, fallback 1920x1080) para
  `CW_USEDEFAULT` (`user32.cpp:215-217`), y los modos del adaptador de
  `settings().width/height` + `display_pixels` (`settings.cpp:86-91`,
  `d3d9.cpp:1500-1505,2829-2850`).
- La superficie real (`surfaceChanged`, `GameActivity.java:243-246`) es menor o
  distinta: insets de barras (sin `setDecorFitsSystemWindows(false)` ni modo
  cutout explícito; tema `Theme.Black.NoTitleBar.Fullscreen`,
  `AndroidManifest.xml:30`), punch-hole del vivo V2244, mitad de foldable.
- El juego **jamás** rehace `Reset`: `pump_events` en Android solo entrega
  foco+entrada (`window_android.cpp:333-377`); no existe evento resize/display-change
  hacia el invitado, y `set_client_pixels` solo archiva en `WindowEntry`
  (`window_android.cpp:312-320`, nunca leído para presentación).
- `show()` absorbe la diferencia cada frame con letterbox+reescalado bilineal
  (`renderer_gles.cpp:1520-1524`, `1539-1540`).

**Síntoma visual esperado:** bandas negras permanentes (pilares si el backbuffer es
4:3 frente al ~20:9 del V2244) y **todo el frame** reescalado bilinealmente siempre:
blur global + shimmer de ±1 px en bordes duros y cutouts por alpha-test (se
confunde con "suciedad"/glitch, y amplifica artefactos reales de sombras). Tras un
fold, la resolución interna queda obsoleta (peor o mejor de lo debido) sin
recuperación.

**Falsificador barato:** en logcat, comparar `[D3D9] swap chain WxH`
(`d3d9.cpp:1616-1617`, tamaño del backbuffer del invitado) con
`[GLES] presenting to WxH` (`renderer_gles.cpp:1476-1478`, superficie real) y con
el primer `first image on screen: WxH into WxH` (`1547-1548`). P-03 se confirma si
difieren de forma estable (p. ej. backbuffer 4:3 contra superficie 20:9) y el juego
nunca reimprime `swap chain` tras un fold.

**Diff mínimo (diseño, solo Android, NO toca macOS):** no hay fix de 3 líneas
honesto — el backbuffer solo cambia con `Reset` del invitado y GTA:SA no lo pide
ante resize. La intervención mínima real sería (a) reajustar
`display_width/height` con el tamaño de superficie en `set_surface` cuando sea
menor que el máximo, para que futuros `Reset`/modos vean la realidad, y
(b) postear `WM_DISPLAYCHANGE`/`WM_SIZE` al invitado desde `pump_events` cuando
cambie el tamaño, para que el juego pueda reaccionar. Ambos cambios viven en
`window_android.cpp` + `user32.cpp` del lado host; el riesgo es cambiar la
resolución vista por el invitado (afecta a menús/escalado del juego) — validar en
hardware antes de proponerlo como fix, usarlo de momento como explicación.

---

## P-04 (confianza ALTA como latente / BAJA como causa actual): `metal_layer()` en Android devuelve un puntero crudo

**Qué hace Metal/macOS:** `metal_layer(hwnd)` devuelve la `CAMetalLayer` de la
vista viva (`window.mm:743-749`); el mapa `windows()` la retiene mientras exista.

**Qué hace Android:** `metal_layer(hwnd)` devuelve `s.surface` **sin
`ANativeWindow_acquire`** (`window_android.cpp:324-331`), mientras
`android_bridge.h:43-48` documenta disciplina acquire/release explícita para el
lado renderer (`ma_host_android_acquire_surface` sí adquiere, líneas 195-205).
Hoy es inocuo porque el único llamante es `setup_swap_chain`
(`d3d9.cpp:1615` `d.renderer->set_layer(platform::metal_layer(d.window))`) y
`GlesRenderer::set_layer` es no-op (`renderer_gles.cpp:424-426`). Pero es un UAF en
espera: cualquier uso futuro del puntero fuera del hilo del juego, o retenido a
través de un `set_surface`, cuelga de una referencia que el host puede liberar
(`window_android.cpp:186-188`).

**Síntoma visual esperado:** ninguno hoy (documentado por completitud y para que
nadie construya encima). Si algún día se usa, crash/`EGL_BAD_NATIVE_WINDOW`
aleatorio tras `surfaceDestroyed`.

**Falsificador barato:** inspección — un solo llamante (`d3d9.cpp:1615`) y callee
no-op (`renderer_gles.cpp:426`); `grep -rn metal_layer host/src` lo confirma.

**Diff mínimo (solo Android, NO toca macOS):** o bien adquirir al devolver y
liberar en `set_layer`, o bien no llamar a `set_layer` en el camino Android
(guardar por `renderer->create_platform` / `#ifdef`). Archivo:
`host/src/platform/window_android.cpp` (`metal_layer`) o el call-site
`d3d9.cpp:1615` — preferir el primero para no tocar código compartido.

---

## P-05 (confianza MEDIA-ALTA en el mecanismo): el puntero vive en píxeles de superficie, el juego en píxeles de cliente

**Qué hace Metal/macOS:** el movimiento se mapea de vista a cliente con el rect de
letterbox (`MAView clientPoint`, `window.mm:271-274`, vía
`view_to_client(contentRect,...)`, `viewport.hpp:31-37`): con pilares/bandas, el
clic cae donde se mira.

**Qué hace Android:** `ma_host_android_mouse_move` encola píxeles de superficie
crudos (`window_android.cpp:231`) que `user32.cpp:747-753` entrega tal cual al
cursor del invitado. Con letterbox activo (P-03: casi seguro en el V2244 si el
backbuffer no es 20:9), hay un offset sistemático igual a `(vx, vy)` del letterbox
(`renderer_gles.cpp:1523-1524`) más el factor de escala. Los campos
`s.surface_width/surface_height` (`window_android.cpp:62-63,190-191`) se guardan
pero **nada los lee**: la información para mapear existe y está sin usar.

**Síntoma visual esperado:** no es un glitch de render — es incoherencia
entrada/imagen ("clico aquí y el juego apunta al lado"). Se incluye porque el tema
asignado menciona `acquire/key/focus` y porque con pilares grandes el desplazamiento
es de cientos de píxeles.

**Falsificador barato:** con letterbox visible (pilares a los lados), tocar/clicar
un elemento del menú: el resaltado/acción ocurre desplazado exactamente el ancho
del pilar. Sin pilares (backbuffer 20:9 nativo), el mapeo es identidad y P-05 no
aplica — verificar primero la geometría del P-03.

**Diff mínimo (solo Android, NO toca macOS):** mapear en
`ma_host_android_mouse_move/_button` de superficie→cliente con `fit_content`
(`viewport.hpp:16-24`) usando `s.surface_width/height` y el tamaño de cliente de la
ventana de foco (`WindowEntry` ya lo guarda en `set_client_size`). Esbozo
(`window_android.cpp`):

```cpp
// ANTES (window_android.cpp:231):
void ma_host_android_mouse_move(int32_t x, int32_t y) { queue(MoveEvent{x, y}); }
// DESPUÉS (esbozo):
void ma_host_android_mouse_move(int32_t x, int32_t y) {
    // Restar el offset del letterbox (vx,vy) y escalar surface->cliente con
    // platform::fit_content(surface_w, surface_h, client_w, client_h).
    // Requiere leer WindowEntry del focus_hwnd bajo el mismo mutex.
    ... queue(MoveEvent{cx, cy}); ...
}
```

---

## Verificado sin divergencia (para no reabrir D-20)

- Flip vertical del quad idéntico (`quad_dst -1,1,1,-1` + `quad_src 0,0,1,1`,
  `renderer_gles.cpp:1537-1538` ≡ `renderer_metal.mm:906-909`).
- El reset `state_ = State{...}` tras `show()` (`renderer_gles.cpp:1532`) recupera
  correctamente cull/offsets en el siguiente draw vía `apply_raster`
  (`1431-1454`: `raster_valid=false` fuerza reemisión; `glDisable(CULL_FACE/
  POLYGON_OFFSET_FILL)` de `show()` queda cubierto).
- `bind_unit0` bindea Y registra en caché (`1364-1370`): el primer draw siguiente
  que reuse textura+sampler en la unidad 0 salta el bind con razón.
- Fallback a `pbuffer_` (`939-944`) comparte contexto: el render offscreen no
  depende de la superficie viva. Correcto.
- Refcounts `ANativeWindow`: `set_surface` adquiere antes de soltar
  (`183-188`), `acquire_surface` añade referencia (`201-203`), `window_surface()`
  libera o transfiere (`1482-1484`, `1471-1472`), `release_window_surface`
  suelta (`1494-1497`). Balanceado por inspección.
- Foco: `onResume/onPause` → `nativeSetFocus` (`GameActivity.java:254-267`) →
  entrega por flanco en `pump_events` (`window_android.cpp:343-348`); equivalente
  funcional a `windowDidBecomeKey/ResignKey` (`window.mm:430-441`). Sin pérdida de
  `WM_ACTIVATE` salvo arranque antes del primer `onResume` (transitorio).
- `surfaceCreated` vacío (`GameActivity.java:241`) es correcto: el trabajo ocurre
  en `surfaceChanged`, garantizado al menos una vez tras crear.

## Las 3 causas más probables NO cubiertas por los documentos previos

1. **Churn de EGL surface + espera del hilo UI en cada `surfaceChanged` (P-01,
   con P-02 como agravante).** Es el único mecanismo nuevo que produce
   *parpadeo/frames perdidos correlacionados con eventos de superficie*
   (desbloqueo, gestos de barras, fold, 0°↔180° en `sensorLandscape`): stalls de
   hasta 2 s por callback, recreaciones EGL encadenadas y 1 frame a la superficie
   vieja con autocuración. Si el usuario nota rachas de glitches "por todas partes"
   en momentos concretos en vez de glitch continuo, mirar aquí primero (falsificador
   P-01/P-02 por logcat).
2. **Backbuffer de resolución fija contra superficie viva + reescalado bilineal
   permanente (P-03).** Si el glitch es continuo y global (toda la imagen
   ligeramente suavizada, shimmer en bordes/alfas que se confunde con flicker de
   sombras), la causa es que TODO el frame pasa por un reescalado que en macOS a
   resolución nativa no existe. Comprobar `[D3D9] swap chain` vs
   `[GLES] presenting to` en logcat.
3. **Frame obsoleto intercalado tras cambios de superficie (P-02).** Un frame
   repetido/antiguo cada cierto tiempo se percibe como parpadeo de un frame,
   máximo en contenido en movimiento (sombras dinámicas, tráfico, agua). Si el
   parpadeo es de un frame aislado sobre escena por lo demás estable, correlacionar
   con `[GLES] eglSwapBuffers failed` / cambios de generación en logcat.

Advertencia honesta de alcance: estos tres mecanismos son agnósticos al contenido —
afectan al frame completo. Un parpadeo que afecte *solo* a las sombras con el resto
del frame estable no puede salir de la capa de presentación; en ese caso la causa
está aguas arriba (estado depth/stencil por draw, texturas, pools — ver
`shadow-glitch.md`, `d3d9-shared-audit.md`, `gles-vs-metal.md`) y lo de aquí solo lo
amplifica.
