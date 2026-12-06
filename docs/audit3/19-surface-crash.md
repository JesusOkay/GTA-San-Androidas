# Audit 3 / 19 — Crash al perder la superficie (EGL_BAD_SURFACE + `decStrong`)

Informe de investigación (solo lectura, sin rebuild, sin adb, sin tocar el dispositivo).
Repo `/home/jesus/.src/MacAndreas`, working tree SIN COMMIT (se lee tal cual).
Logs: `/tmp/opencode/round3b.log` (corrida V2244, 110 s, crash al final),
`/tmp/opencode/h1-diag.log` y `/tmp/opencode/round3-diag.log` (comparación).

## 0. Resumen

La secuencia del crash en `round3b.log` es, en el mismo milisegundo y mismo tid (7617):

```
12-06 00:48:45.534 ... [RES] surface detached 0x0 (generation 2)
12-06 00:48:45.534 ... [WINDOW] surface detached 0x0
12-06 00:48:45.534 ... [GLES] eglCreateWindowSurface failed (0x300d)
12-06 00:48:45.534 ... [CRASH] signal 11 at host address 0x0 (... esp=0x002ffd94 ...)
  backtrace (innermost first):
    host  _ZN2ma4host20print_host_backtraceEv
    ?     0x6d763bc50c
    host  _ZN3art11SignalChain7HandlerEiP7siginfoPv
    host  __kernel_rt_sigreturn
    ?     0x730e35c940
    host  _ZNK7android7RefBase9decStrongEPKv
    ...
    host  _ZN2ma4host12invoke_thunkER8X86Statej
```

(`round3b.log:1061-1077`). `0x300d` es el valor que el enunciado identifica como
`EGL_BAD_SURFACE`. Antes del crash: 0 errores GL, 0 `fence_waits`, 0 `hidden`,
14–19 fps, `progs=99`, `stencil=0/0` en todos los `[DIAG]`
(`round3b.log:900-1060`).

Causa raíz defendible por lectura de código: **doble `ANativeWindow_release`
en la rama de fallo de `eglCreateWindowSurface` en
`host/src/gfx/renderer_gles.cpp:2288-2306`**. El primer `release` (línea 2291)
no anula el puntero y el `release` genérico del final (líneas 2304-2306) lo
libera por segunda vez → `RefBase::decStrong` sobre un objeto ya liberado →
SIGSEGV en dirección 0x0. Eso encaja exactamente con el orden del log
(fallo EGL inmediatamente antes del `decStrong`) y con que el crash ocurra en
el hilo del juego dentro de un thunk (`invoke_thunk` en la pila).

El `EGL_BAD_SURFACE` en sí es el disparador, no la causa del SIGSEGV: con la
referencia bien gestionada, un fallo de `eglCreateWindowSurface` debería ser
un frame oculto + reintento, nunca un `decStrong` sobre memoria liberada.

## 1. Propiedad de la referencia `ANativeWindow` (rastreo completo)

Regla del bridge (documentada en el propio header):

- `host/src/platform/android_bridge.h:20-23`: `ma_host_android_set_surface`
  adquiere (`ANativeWindow_acquire`) y libera al reemplazar o con `nullptr`.
- `host/src/platform/android_bridge.h:43-51`: `ma_host_android_acquire_surface`
  devuelve la superficie **con una referencia extra** (`ANativeWindow_release`
  al terminar; `nullptr` si detached) y su `generation`; `ma_host_android_surface_in_use`
  informa qué generación respalda la EGL surface (0 = ninguna). El detach espera
  (acotado) a que el renderer suelte la generación vieja porque Android prohíbe
  renderizar tras `surfaceDestroyed`.

Implementación lado host:

- JNI: `host/src/platform/android_jni.cpp:21-27` — `ANativeWindow_fromSurface`
  + `ma_host_android_set_surface(...)` + `ANativeWindow_release(window)`.
  Comentario explícito: `the host holds its own reference`. Balanceado.
- Estado: `host/src/platform/window_android.cpp:170-203`
  (`ma_host_android_set_surface`):
  - `window_android.cpp:176-177`: `++surface_generation` en cada attach/detach.
  - `window_android.cpp:178-186`: si el renderer aún respalda la generación vieja
    (`renderer_generation == old`), espera acotada 2 s con `renderer_released`.
  - `window_android.cpp:188-194`: `acquire` del nuevo + `release` del viejo;
    `s.surface = window`. Balanceado (el `State` guarda 1 ref).
  - `window_android.cpp:199-202`: logs `[RES] surface attached/detached` y
    `[WINDOW] surface attached/detached` (los vistos en `round3b.log:1061-1062`).
- Adquisición: `window_android.cpp:205-215` — `acquire` bajo mutex + `*generation`,
  `+1` ref si `s.surface != nullptr`. El llamante debe liberar exactamente 1 vez.
- Uso: `window_android.cpp:217-224` — `surface_in_use(generation)` + `notify_all`
  (desbloquea el detach).
- Energía (descartado como implicado): `host/src/platform/energy_android.cpp:297-306`
  (`set_window` adquiere la nueva y libera la vieja, balanceado) y
  `energy_android.cpp:169-180` (adquiere temporal bajo lock para usar fuera del lock
  y libera después). No hay doble-release ahí.

Lado renderer GLES (el bug):

- `host/src/gfx/renderer_gles.cpp:2281-2308` (`window_surface()`):
  - `renderer_gles.cpp:2283`: `window = ma_host_android_acquire_surface(&generation)` (+1 ref temporal).
  - `renderer_gles.cpp:2284`: si `generation != surface_generation_` **o**
    (`window && window_surface_ == EGL_NO_SURFACE && window != window_`), recrea.
  - `renderer_gles.cpp:2285`: `release_window_surface()` (suelta EGL + `window_` + `surface_in_use(0)`).
  - `renderer_gles.cpp:2286`: `surface_generation_ = generation`.
  - `renderer_gles.cpp:2287-2301`: si `window` crea `eglCreateWindowSurface`.
    - Éxito (`renderer_gles.cpp:2292-2300`): `window_ = window; window = nullptr`
      (transfiere la referencia, correcto), `eglMakeCurrent`, `surface_in_use(generation)`.
    - **Fallo (`renderer_gles.cpp:2289-2291`): `ANativeWindow_release(window)` pero
      `window` NO se anula a `nullptr`.**
  - `renderer_gles.cpp:2304-2306`: `if (window) ANativeWindow_release(window)`.
    En la rama de fallo `window` sigue siendo no-nulo → **segundo release del mismo
    puntero**. Doble `decStrong`. Este es el `RefBase::decStrong` del backtrace.
  - Retorno `renderer_gles.cpp:2307`: `window_surface_ != EGL_NO_SURFACE`.

Comparación con el backend Vulkan (correcto en este punto):
`host/src/gfx/vk/renderer_vulkan.cpp:3625-3661` (`acquire_window()`).
En fallo de `vkCreateAndroidSurfaceKHR` libera `window_` (transferido en
`renderer_vulkan.cpp:3640-3641`) y el `if (window)` de `renderer_vulkan.cpp:3650-3652`
es código muerto inofensivo porque `window` ya es `nullptr`; el `release` final de
`renderer_vulkan.cpp:3657-3659` solo se ejecuta en la rama de no-recreación.
No hay doble-release. El GLES sí lo tiene.

Rutas vecinas (correctas, se citan para acotar):

- `renderer_gles.cpp:2310-2321` (`release_window_surface`): `eglMakeCurrent(pbuffer)`
  antes de `eglDestroySurface`, `release(window_)`, `window_ = nullptr`,
  `surface_in_use(0)`. Correcto.
- `renderer_gles.cpp:2323-2379` (`show`): `2327-2330` si `!window_surface()` cuenta
  `hidden_frames_` y retorna (frame oculto, sin swap). `2370-2373`: si
  `eglSwapBuffers` falla, `release_window_surface()` + `surface_generation_ = ~0ull`
  (fuerza reintento; contrasta con la rama de fallo de create, que deja
  `surface_generation_ = generation` y por tanto NO reintenta — segundo defecto,
  ver §3).
- `renderer_gles.cpp:799-803` (destructor): `release_window_surface()` +
  `eglMakeCurrent(NO_...)` + destroy pbuffer/context. Correcto.
- Config EGL `renderer_gles.cpp:699-708`: `RENDERABLE_TYPE ES3`,
  `SURFACE_TYPE WINDOW_BIT|PBUFFER_BIT`, RGBA8, pbuffer 1x1. Sin `DEPTH/STENCIL`
  de ventana (correcto: la profundidad/stencil del juego vive en FBOs, no en la
  ventana). No relacionado con el crash.

¿Por qué se llamó a `eglCreateWindowSurface` justo en un detach?

Si `acquire` hubiera devuelto `nullptr` (detach ya visible), la guarda
`if (window)` (`renderer_gles.cpp:2287`) habría impedido la llamada y el log de
fallo no existiría; la rama habría sido frame oculto. Como el fallo SÍ se logueó,
`window` era no-nulo en ese momento. El único escenario consistente con
`[RES] surface detached 0x0 (generation 2)` + llamada EGL fallida es **carrera**:
el hilo del juego adquirió el `ANativeWindow` viejo (gen 1, aún no-nulo) antes de
que el UI thread publicara el detach (gen 2, `nullptr`), y llamó a
`eglCreateWindowSurface` sobre una ventana cuya `BufferQueue` ya estaba
abandonada → `EGL_BAD_SURFACE`. Alternativa equivalente: reintento sobre `window_`
obsoleto. En ambos casos el objeto ya no admite surfaces y el fallo es esperable;
lo inaceptable es el doble-release posterior, que convierte un error recuperable
en SIGSEGV. No se puede precisar más el interleaving solo con el log (una línea por
evento, misma marca de ms); ver §4.

Nota sobre `--ignore-focus-loss`: solo filtra `focus_event` en
`host/src/win32/process.cpp:152-156` (flag registrado en
`host/src/main.cpp:219-220`). El detach de superficie viene de
`GameActivity.surfaceDestroyed` → `nativeSetSurface(null,0,0)`
(`GameActivity.java:348-350`) vía `surfaceChanged` (`GameActivity.java:342-345`),
independiente del foco. Con `--ignore-focus-loss` el juego **sigue renderizando**
tras perder el foco, lo que aumenta la ventana para toparse con el detach, pero
no es la causa del doble-release. En `round3b.log` no hay línea `focus lost`
antes del crash (solo `focus gained` en `round3b.log:563`); el detach llega sin
foco previo en el log.

## 2. Por qué `stencil=0/0` en todos los `[DIAG]` de round3b (y round3-diag)

Qué cuenta el contador (código):

- `host/src/gfx/renderer_gles.cpp:1051-1066` (`draw`): `++diag_frame_draws_` siempre;
  si `c.depth_stencil.stencil` (guest pidió stencil), `++diag_sdraws_` y según
  `front.depth_fail`: `4/7 → ++diag_stencil_incr_`, `5/8 → ++diag_stencil_decr_`
  (valores `D3DSTENCILOP`: 4 = INCRSAT, 7 = INCR, 5 = DECRSAT, 8 = DECR).
- `host/src/gfx/renderer_gles.cpp:1467-1470` (`present`): vuelca a
  `diag_last_incr_/decr_` y resetea por frame.
- `host/src/gfx/renderer_gles.cpp:2457-2462` (`report_progress`): imprime
  `stencil=%u/%u` = `diag_last_incr_/decr_`. 0/0 significa: **ningún draw del
  intervalo de 10 s tenía `stencil==1` con `depth_fail` en {4,5,7,8}**.
- Quién pone `stencil=1`: `host/src/gfx/d3d9.cpp:1311-1325` — solo si
  `rs[stencilenable]` del guest; `front/back` copian `stencilfail/stencilzfail/
  stencilpass/stencilfunc` del estado D3D9. Sin `stencilenable`, el contador no se
  mueve aunque haya cientos de draws (round3b tiene 574–910 draws/frame en las
  líneas `[GLITCH]`, p. ej. `round3b.log:1042-1058`, y aun así `stencil=0/0`).

Evidencia de logs (medida, no inferida):

- Los tres runs instalan el hook `sp_stencil_shadow_pads (0x00711dd5)`:
  `round3b.log:104`, `round3-diag.log:105`, `h1-diag.log:86`.
- Pero la línea de primera ejecución del path de sombras stencil del juego,
  `[SP] stencil shadows: three 24 KB pads allocated once`, aparece en
  `h1-diag.log:2281` (y en `r3-base.log`, `selfdiag-verify*.log`, `burst40.log`,
  `perf/*.log`, etc. según grep en `/tmp/opencode`) y **NO aparece ni una vez**
  en `round3b.log` ni en `round3-diag.log` (grep `stencil shadows|pads allocated`
  en `/tmp/opencode`: 0 hits en esos dos ficheros; sí hay `collision data`,
  `static and stored shadows`, `CastShadowEntityXY` en ambos, p. ej.
  `round3b.log:586,998,1012`).
- En `h1-diag.log` los `[DIAG]` son `stencil=0/0` hasta `f1465`
  (`h1-diag.log:2332`) y pasan a `12/12`, `13/13`, `16/16`, `17/17`
  (`h1-diag.log:2863,3024,3141,3233`) **después** de los pads (`h1-diag.log:2281`)
  y con `progs>=45`. En round3b los `[DIAG]` son `0/0` en `f797, f1198, f1347,
  f1519, f1712, f1901` (`round3b.log:901,1018,1040,1046,1049,1060`) con `progs`
  hasta 99; en round3-diag `0/0` en `f540..f3048` con `progs` hasta 114
  (`round3-diag.log:849-1060`) y `probe=off` (sin línea `glitch probe on`;
  contrasta `round3b.log:548` y `h1-diag.log:381` con probe on).

Conclusión honesta: **el juego no tomó el path de sombras stencil en estas dos
corridas** (no hay activación de pads), por eso el contador causal nunca sumó.
No hay evidencia en el código de que `Texture::~Texture` con `release()` en vez
de `destroy()` (`host/src/gfx/d3d9.cpp:478-496`, fix audit3/04 documentado en
`docs/audit3/04-lifetime.md:134-140`), ni GFXMEM, ni `--resolution 2400x1080`
(`round3b.log:3`, modos en `round3b.log:500-502`, `Reset 2400x1080 -> backbuffer
2400x1080` en `round3b.log:577`, `presenting to 2400x1080 (generation 1)` en
`round3b.log:578`), ni `CLASSIC_DEFAULTS` (`GameActivity.java:73-101`,
`--resolution panelW x panelH` en `GameActivity.java:264-267`, corte cutout en
`GameActivity.java:325-338`), ni el glitch probe (`renderer_gles.cpp:760-783`,
`run_glitch_probe` en `renderer_gles.cpp:1514-1606`, que solo hace `blit` +
`readback` de 9 KB y no toca `depth_stencil`), pongan `stencil=0` en
`d3d9.cpp:1311`. El contador se alimenta **antes** de `bind_targets`
(`renderer_gles.cpp:1058` vs `1067`), así que ni siquiera un FBO nulo lo pondría
a cero. Diferencias reales entre corridas que sí explican distinto estado de
juego: `frame_limit=60` + `aspect_fov=true` + `hud=true` en round3
(`round3b.log:3`) vs `frame_limit=30` + `aspect_fov=false` + `hud=false` en h1
(`h1-diag.log:4`), además de timing/posición del juego. Atribuirlo a un cambio
concreto sin traza `[DRAW]` o sin `diag_sdraws` sería inventar.

Nota sobre `1080x2400`: los logs de round3b muestran `backbuffer 2400x1080` y
`presenting/first image 2400x1080` (`round3b.log:577-579`); no hay en el log
ninguna línea con backbuffer `1080x2400` ni dimensiones del PNG
(`round3b.log:1002` solo `[CAPTURE] .../glitch_001153.png`, sin tamaño). La
afirmación del PNG de 1080x2400 **no es verificable desde los logs leídos**;
se deja como no afirmada (ver §4). Tampoco se re-aplica aquí ningún diff
falsificado (H-A/H-B/H-C, DECR complementario, `GL_DEPTH32F_STENCIL8`, mapeo
persistente, V-01, rechazo de `w<=0`).

## 3. Hipótesis falsables (ordenadas) + diff mínimo solo-Android

### H1 (primaria, confianza alta): doble-release en fallo de `eglCreateWindowSurface`

- Mecanismo: `host/src/gfx/renderer_gles.cpp:2288-2291` libera `window` en fallo
  sin anularlo; `host/src/gfx/renderer_gles.cpp:2304-2306` lo libera de nuevo.
  Segundo `decStrong` sobre `RefBase` ya liberado → signal 11 en `0x0`.
  La pila (`decStrong` → `...` → `invoke_thunk` → `dispatch`) es compatible con
  un release ejecutado en el hilo del juego dentro del present/show.
- Predicción: tras el fix, el mismo gesto (perder la superficie) produce
  `eglCreateWindowSurface failed (0x300d)` + frames `hidden` y **ningún**
  `[CRASH]/decStrong`; al reaparecer la superficie (`generation` nueva) se
  re-presenta sin reiniciar el proceso.
- Falsificador barato (1 corrida, solo log): con el APK actual o parcheado,
  mandar la app a background (o apagar/encender pantalla) una vez en juego y
  `logcat | grep -E "surface detached|eglCreateWindowSurface|hidden|CRASH|decStrong"`.
  Si con el fix de abajo el crash desaparece y sube `hidden`, H1 confirmada.
  Si persiste un `decStrong` sin `eglCreateWindowSurface failed` previo, H1
  falsificada (mirar H2/H3).
- Diff mínimo (solo Android, sin tocar sim ni Metal; `renderer_metal.mm` intacto;
  no cambia ritmo clásico porque solo toca lifecycle de superficie):

```diff
--- a/host/src/gfx/renderer_gles.cpp
+++ b/host/src/gfx/renderer_gles.cpp
@@ -2288,7 +2288,12 @@
                 window_surface_ = eglCreateWindowSurface(display_, config_, window, nullptr);
                 if (window_surface_ == EGL_NO_SURFACE) {
                     std::fprintf(stderr, "[GLES] eglCreateWindowSurface failed (0x%x)\n", eglGetError());
                     ANativeWindow_release(window);
+                    window = nullptr;  // H1: el release final no debe liberar dos veces
+                    // No dejar surface_generation_ clavada en una generación sin surface:
+                    // fuerza reintento como el path de eglSwapBuffers (show(), ~2327).
+                    surface_generation_ = ~0ull;
+                    ma_host_android_surface_in_use(0);
                 } else {
```

  Notas: (a) `window = nullptr` basta para eliminar el doble-release; (b)
  `surface_generation_ = ~0ull` evita quedarse clavado en `hidden` para siempre
  si el fallo fue transitorio con superficie válida (el código actual deja
  `surface_generation_ = generation` en `renderer_gles.cpp:2286` antes del
  intento, así que sin esta línea no reintentaría hasta el próximo attach/detach;
  el path de swap ya usa `~0ull` en `renderer_gles.cpp:2373`); (c) no se propone
  ignorar el fallo sin gestionar la referencia: la referencia queda saldada
  (1 acquire → 1 release) y el estado (`window_ == nullptr`,
  `window_surface_ == NO_SURFACE`) queda consistente para el próximo `show()`.

### H2 (media): ventana obsoleta entre `acquire` y `create` (carrera detach)

- Mecanismo: `window_android.cpp:205-215` (acquire fuera del lock de `set`) +
  `window_android.cpp:170-203` (detach con espera acotada 2 s en `181-186`) +
  `renderer_gles.cpp:2283-2288` (create sin revalidar). Si el detach publica
  `nullptr/gen+1` entre el `acquire` (ventana vieja válida como puntero pero con
  `BufferQueue` abandonada) y el `eglCreateWindowSurface`, EGL devuelve
  `EGL_BAD_SURFACE`. Con H1 aplicado esto sería solo un frame oculto; sin H1 es
  el camino al crash. El `surfaceChanged`/`surfaceDestroyed` de
  `GameActivity.java:342-350` no está sincronizado con el hilo del juego más allá
  de `surface_in_use`/`renderer_released`.
- Predicción: el fallo EGL siempre va precedido muy de cerca (mismo ms) por
  `surface detached` o por un cambio de `generation`; nunca ocurre en superficie
  estable. En superficie estable el `window_surface()` no recrea
  (`renderer_gles.cpp:2284` falso) y no hay EGL call.
- Falsificador barato (1 corrida, sin rebuild si se añade log temporal, o con el
  log actual): `grep -B5 "eglCreateWindowSurface failed"`: si siempre hay
  `surface detached/attached` en ±1 s y `generation` distinta de la última
  `presenting to ... (generation N)` (`round3b.log:578` era gen 1; el detach fue
  gen 2), H2 sostenida. Si el fallo aparece con `generation` estable y sin
  detach cercano, H2 falsificada (mirar config/driver).
- Diff mínimo (complementario a H1, mismo fichero, Android-only): en la rama de
  fallo, además de H1, no conservar `window_`/surface y volver como `hidden`
  (ya lo hace `show()` en `renderer_gles.cpp:2327-2330` al retornar `false`).
  No se propone retener la ventana vieja ni reintentar en caliente sin generation
  nueva más allá del `~0ull` de H1. Sin cambios en `window_android.cpp` ni en
  `GameActivity.java` (no mover `surfaceDestroyed`, no retener `Surface` en Java:
  eso violaría el contrato Android y el comentario de `android_bridge.h:48-50`).

### H3 (baja, de exclusión): `energy/set_window` o config EGL como cómplice

- Mecanismo candidato (a excluir): `energy_android.cpp:297-306` guarda su propia
  ref (`g_window`) vía `set_window` llamado desde `window_android.cpp:201` en cada
  attach/detach; si su `release` llegara tarde, el objeto sobreviviría pero la
  `BufferQueue` seguiría abandonada → EGL fallaría igual pero sin `decStrong`
  prematuro. O config EGL sin `WINDOW_BIT` → fallo sistemático (no es el caso:
  `renderer_gles.cpp:699-701` sí pide `WINDOW_BIT|PBUFFER_BIT`, y el éxito inicial
  `round3b.log:578-579` lo prueba).
- Predicción: si H3 fuera causa, el crash ocurriría también en el primer attach
  o en cada `Reset` (`d3d9.cpp:1790-1801`, `round3b.log:577,960`), no solo en el
  detach. Los logs muestran attach+present+`first image` correctos y dos `Reset`
  sin fallo EGL antes del detach final.
- Falsificador barato: `grep -c "presenting to.*generation"` vs
  `grep -c "eglCreateWindowSurface failed"`: 1 éxito inicial + N frames + 1 fallo
  solo en detach ⇒ H3 falsificada como causa; queda como no implicada.
- Diff: ninguno (no tocar energía ni config). Se cita para que el fix no derive
  hacia `GL_DEPTH32F_STENCIL8`, mapeo persistente ni cambios de config: prohibidos
  por el enunciado y además irrelevantes (la profundidad del juego es de FBO).

Efecto en sim/macOS: los tres diffs viven en `renderer_gles.cpp` (path Android;
compila igual en Linux para tests) y en lógica de superficie (fuera del tick de
simulación, fuera de `ff.cpp/sm*.cpp`, fuera de `process.cpp:152-156`). No tocan
`renderer_metal.mm`. El ritmo clásico (frame limiter, `--ignore-focus-loss`) no
cambia: `hidden_frames_` ya existe y `present()` ya lo reporta.

## 4. Lo que aún NO se puede afirmar (límites de esta investigación)

1. El interleaving exacto (acquire-antes-de-detach vs uso de `window_` obsoleto):
   el log tiene resolución de ms y una línea por evento; ambas variantes producen
   la misma tripleta `detached + egl failed + decStrong`. Haría falta loguear
   `generation` adquirida vs `surface_generation_` y el puntero en la rama de fallo
   (una corrida con log temporal) para distinguirlas. Lo que sí es firme es el
   doble-release posterior, visible en el código.
2. Qué thunk guest llamó al release: la pila guest
   (`sub_007f99b0 ← sub_007fb1a0 ← sub_007ee370 ← sub_00745240 ← sub_0053e920 ←
   sub_0053ecb8 ← sub_00619b60 ← sub_00748d98`, `round3b.log:1080-1096`) no tiene
   símbolos en el repo leído; no se puede mapear a `Present`/`Reset`/WndProc sin
   tabla de símbolos del `libgta_sa_native.so` de esa build (00:44). No se afirma.
3. `stencil=0/0`: no se puede atribuir a audit3/04 (`d3d9.cpp:478-496`),
   GFXMEM, resolución nativa (`GameActivity.java:264-267`,
   `round3b.log:500,577-579`), `CLASSIC_DEFAULTS` (`GameActivity.java:73-101`) ni
   al glitch probe (`renderer_gles.cpp:1514-1606`). La única evidencia es ausencia
   del path del juego (sin pads) en estas corridas. Falsificador: trazar 2 frames
   (`files/trace_now`, `should_capture` en `renderer_gles.cpp:2418-2421`,
   `[DRAW]` en `renderer_gles.cpp:2397-2416`) o exponer `diag_sdraws_` en el
   `[DIAG]`; si `sdraws>0` con `incr/decr=0`, el juego usa otras ops stencil;
   si `sdraws=0`, el juego no habilita stencil en ese estado.
4. Dimensiones `1080x2400` del PNG `glitch_001153.png`: `round3b.log:1002` solo
   registra la ruta, sin tamaño; y el backbuffer logueado es `2400x1080`
   (`round3b.log:577-579`). Sin el fichero o sin `identify`, no se afirma
   rotación ni discrepancia de orientación.
5. Si `--ignore-focus-loss` o `MA_GLITCH_EVERY=1` agravan: el primero solo filtra
   foco (`process.cpp:152-156`); el segundo aumenta costo de `ReadPixels`
   (`renderer_gles.cpp:1537`, avisos `GPU stall due to ReadPixels` en
   `round3b.log:580-584`, ausentes en `round3-diag.log` con `probe=off`) pero no
   toca referencias de ventana. Correlación de fps (14–19 vs 13–22 en corridas
   viejas, citada en el enunciado) no verificada contra logs viejos en este
   informe más allá de los `[GLES] fps` de round3b/round3-diag/h1 citados arriba.
6. iOS/macOS: `renderer_metal.mm` no se leyó en este informe salvo por la
   referencia de `04-lifetime.md:70-78`; el diff propuesto no lo toca, así que
   la paridad macOS queda preservada por construcción, no por prueba en este
   informe.
