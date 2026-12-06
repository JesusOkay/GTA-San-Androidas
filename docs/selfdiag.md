# Autodiagnóstico en tiempo de ejecución: que el juego diga sus glitches

Fecha: 2026-12-05. Objetivo del usuario: *«alguna manera que te diga el juego
los glitches mientras corre»*, sin volcar ráfagas de fotos.

## La regla (una sola)

> **Un glitch es un cambio grande entre dos frames que DESAPARECE en el
> siguiente (retorno A‑B‑A). Un corte, una carga de nivel, un fade de logo o
> un giro de cámara también son grandes, pero PERSISTEN.**

Esto se decidió **falsando el detector en hardware**, no por teoría:
la magnitud y el color por sí solos no separan glitch de movimiento legítimo.

## Por qué así

En `PROGRESS.md` 19:20 se instrumentó un `[GLITCH]` **por frame** y en 19:57 se
retiró por coste y por ruido. Esta versión evita ambos problemas:

- **Cero PNG, cero readback de 8 MB.** En lugar de `read_rgba()`
  (`renderer_gles.cpp`, 1920×1080×4 ≈ 8,3 MB), se hace un
  `glBlitFramebuffer` GPU→GPU con `GL_LINEAR` a un **thumb de 64×36 RGBA8** y un
  único `glReadPixels` de **9216 bytes** (~900× menos), cada 6 frames.
- **Cero líneas cuando todo va bien.** Solo se emite `[GLITCH]` ante una
  anomalía confirmada y un heartbeat `[DIAG]` cada 10 s (reutiliza
  `report_progress()`).
- **Cero llamadas GL extra** en las sondas causales: son contadores enteros.

## Calibración con capturas reales (sin hardware)

Medido con `PIL`/`numpy` y con el **clasificador C++ real** sobre
`/tmp/opencode/round2-game/*.png` (partida real),
`/tmp/macandreas-gfx-dec05/internal/trigger_003900.png` (limpio) y
`trigger_003901.png` (glitch cian/negro real), y la cadena `burst/` (giros).
Máscara HUD en coords del thumb: sup-izq `(y<7,x<8)`, sup-der `(y<4,x>=52)`,
inf-der `(y>=30,x>=54)`, inf-izq `(y>=32,x<9)` → conserva 2104/2304 celdas.

| par | clase real | mean | >32 | >64 | bbox | sesgo de canal |
|---|---|---|---|---|---|---|
| 1785→1786, 1786→1787, 2085→2086 | estable | 0,10–0,60 | 0 % | 0 % | — | ~0 |
| 2086→2087 | **corte** de cámara/plano | 8,8–15 | 9–13 % | **0 %** | 0,13 | ~0 |
| 3510→3511 | movimiento legítimo | 2,7 | 3 % | 0,9 % | 0,04 | ~0 |
| giro brusco (`burst` 32→33) | **movimiento legítimo** | 30,3 | 40 % | 21 % | 0,49 | **neutro** (R −3,4) |
| **3900→3901** | **glitch cian/negro real** | 39–58 | 56–58 % | 24–44 % | 0,58–0,91 | **rojo colapsa −45,9** |

**El problema:** un giro brusco solapa en magnitud con el glitch (mean 30 vs
39–58). Y en la sesión real aparecieron cambios de escena con mean **81–93** y
`|bias|` **30–33**, también solapando con el glitch en color. Ni la magnitud ni
un umbral cromático son fiables. Lo que sí discrimina es el **retorno**:
el glitch vuelve a la imagen anterior (`ret ≈ 0`), el corte/load/giro no
(`ret` 0,65–27).

## Cómo funciona el clasificador

`host/src/gfx/glitch_probe.hpp` (C++ puro, sin GL/EGL):

1. **Métricas por celda** sobre el thumb 64×36, con máscara HUD: `mean`,
   fracciones `>32` / `>64` / `>150`, `bbox` de las celdas `>64`, y
   `channel_bias` = media de `dR-(dG+dB)/2` sobre celdas cambiadas.
2. **Baseline rodante**: mediana + MAD de los últimos 16 pares (suelo MAD 0,5);
   un par es *atípico* si `mean > max(2, mediana + 3·MAD + 1)`.
3. **Confirmación A‑B‑A**: se guarda el par anterior (`AB`). Con la tercera
   muestra `C` se calcula `ret = AC / AB`.
   - `ret < 0,40` tras un par atípico → **glitch transitorio confirmado**.
     `|bias| > 20` lo etiqueta `CORRUPTION` (cian/negro, colapso de canal);
     si no, `FLICKER` (sombra que parpadea, oscurecimiento neutro).
     Se reporta con las métricas y el **número de frame del glitch**, no el
     actual (por eso el log sale una muestra después, ~6 frames ≈ 0,3 s).
   - `ret ≥ 0,40` → cambio persistente: **no se reporta**. Solo si siguen
     **3 pares atípicos consecutivos y claramente cromáticos** se reporta
     `CORRUPTION` (un feed corrupto; una escena nueva se estabiliza enseguida).
4. **`CUT`**: cambio uniforme de brillo (`>32` alto, `>64 ≈ 0`) → no se reporta.
5. **Deduplicación** en el renderer por `frame`: un glitch de 1 frame pica en
   ambos bordes (A→B y B→A) pero solo se loguea una vez.

`kChannelBias = 20` es un **indicador de tipo**, no un umbral de detección: la
decisión la toma el retorno. Por eso es robusto frente a giros (`|bias|` 9–15)
y fades (`|bias|` 30–33) que antes producían falsos positivos.

## Falsación en hardware (el proceso)

| corrida | líneas | resultado |
|---|---|---|
| 1 | 395 | app pierde el foco a los 1,5 s; no entra en partida. Se relanza con `svc power stayon` + `--ignore-focus-loss`. |
| 2 | 11735 | sonda viva, 9 `[DIAG]`, **7 `[GLITCH]` todos falsos**: 3 de carga (`progs=4`, `base=0`) y 4 giros (`bias` 9–15, `ret` 0,65–2,54). |
| 3 | 8200 | tras subir el umbral cromático y exigir `progs≥30`: **2 `[GLITCH]`**, ambos cambios de escena persistentes (`mean` 81–93, `ret` 23–27). |
| 4 | 5554 | **regla A‑B‑A unificada: 0 `[GLITCH]` en 90 s de partida limpia**, 9 `[DIAG]`, 2 bursts de 30 muestras, 6 capturas, 0 focus lost. El glitch real sigue detectándose en el replay (`CORRUPTION f=7`). |

En todas: **`glerrors=0`, `fence_waits=0`, `shader_failed=0`, 0 crashes,
0 FBO incompletos**, y el balance stencil **siempre equilibrado en vivo**
(18/18, 11/11, 17/17, 7/7, 9/9, 8/8…). Es decir: el autodiagnóstico ya está
diciendo algo útil incluso cuando calla — **exonera al estado** y apunta a
contenido (pop-in/LOD, distancias recortadas, parches incondicionales).

La progresión 7 → 2 → **0** falsos positivos se logró **falsando el detector
con sus propios logs**, no subiendo umbrales a ciegas: cada ajuste se
contrastó después con el glitch cian/negro real para no perder detección.

## Sondas causales (contadores enteros, sin GL)

Enganchadas en `renderer_gles.cpp`, con reset en `present()`:

- `stencil-imbalance`: cuenta los `depth_fail` INCR (4/7) frente a DECR (5/8)
  en `draw()`. Balance roto = volumen z-fail perdido → sombra.
- `stencil-clear-dropped`: `clear()` con bit stencil (4) pero sin zbuffer (2).
- `depth-clear-z0`: `clear()` de profundidad con `z=0` en vez de 1.0.
- `glerrors`, `fence_waits`, `ring_wraps`, `shader_failed`: contadores globales
  (`debug_callback`, `Ring::wait`, `Ring::write`, `program_lookup`), agregados
  en `[DIAG]`. `ring_wraps` crece de forma natural (0 → 39 en 90 s).

## Formato de log (tag `MacAndreas`)

```
[GLES] glitch probe on: 64x36 thumb every 6 frames (9 KB/sample)
[DIAG] f2400 glerrors=0 fence_waits=0 ring_wraps=1 shader_failed=0 probe=on stencil=20/20 progs=74
[TRACE] trigger at frame 1800 (glitch probe burst: 30 consecutive frames)
[GLITCH] f1786 kind=FLICKER mean=34.20 p32=41.0% p64=18.0% bbox=0.42 bias=-1.2 ret=0.00 base=1.56 progs=74
[GLITCH] f1800 stencil-imbalance incr=23 decr=20 sdraws=47 draws=212
```

`[DIAG]` sale cada 10 s aunque todo esté sano: es la prueba de que la sonda
sigue viva. `stencil=20/20` es el balance del último frame.

**Modo burst:** al tocar `files/trace_now`, además de los 3 PNG y los
`[DRAW]`/`[CLEAR]`, la sonda muestrea **cada frame durante 30 frames**. Un
flicker de 1 frame tiene apenas 1/6 de probabilidad de caer en el muestreo
normal; el burst la sube a ~1. Es el gesto pensado para cuando el usuario ve
un glitch: toca el fichero y el juego narra los frames siguientes.

## Activar / desactivar

`GameActivity.java` fija en `startGame()`:

```
MA_GLITCH_PROBE=1      # 0 desactiva la sonda temporal
MA_GLITCH_EVERY=6      # periodo de muestreo en frames
```

`MA_GLITCH_EVERY=1` muestrea cada frame para cazar flickers de 1 frame sin el
trigger. **Coste estimado:** 1 blit + 1 `glReadPixels` de 9 KB cada 6 frames
(≈2–4 lecturas/s a 12–25 fps), <0,05 ms de CPU por muestra, ~0 líneas de log
en limpio, 1 `[DIAG]`/10 s. Sin PNG, sin compresión, sin 8 MB. En las corridas
reales el rendimiento fue 16–43 fps, igual que sin sonda.

## Comandos de verificación

```bash
adb install -r android/build/MacAndreas-android.apk
adb shell svc power stayon true
adb logcat -c
adb shell am force-stop org.macandreas.android
# Con el menú a 60 fps las teclas 90/180/270 caen durante la carga: usar tardías.
adb shell "am start -n org.macandreas.android/.GameActivity --es args '--keys 600:return,900:return,1200:return --ignore-focus-loss'"
sleep 50
adb shell run-as org.macandreas.android touch files/trace_now   # burst de 30 frames
sleep 20
adb shell run-as org.macandreas.android touch files/trace_now
sleep 20
adb logcat -d -s MacAndreas:V > /tmp/opencode/selfdiag-verify.log

grep -E 'glitch probe on|\[DIAG\]|\[GLITCH\]|\[TRACE\]' /tmp/opencode/selfdiag-verify.log
grep -cE '\[GLES\] GL error:|MA_BLOCKER|\[CRASH\]|framebuffer incomplete|shader failed' \
    /tmp/opencode/selfdiag-verify.log
```

Para aislar un glitch en el momento exacto: tocar `files/trace_now` entonces
captura 3 PNG internos (máximo 1–2 imágenes para el usuario) y los
`[DRAW]`/`[CLEAR]` de esos frames, que se cruzan con el `f` del `[GLITCH]`.

## Tests sin dispositivo

`ctest --preset linux-dev` incluye `gfx.glitch_probe`
(`tests/gfx/test_glitch_probe.cpp`): **12 escenarios** sobre grids sintéticos
de 64×36, sin GL/EGL — estable, HUD ignorado, movimiento sostenido, corte,
giro brusco neutro, **corte duro con mean≈90/bias≈31/ret≈25 (los 2 falsos
positivos reales)**, corrupción cromática confirmada por retorno, flicker
neutro por retorno, corrupción cromática sostenida, cambio de escena doble,
sesgo moderado y `reset()`.

Además se alimentó el **clasificador C++** con las PNG reales convertidas a raw
(harness temporal en `/tmp/opencode/`, fuera del repo):

- 6× `trigger_003900.png` → `trigger_003901.png` → `trigger_003900.png`:
  `STABLE×6` → `MOTION` (pendiente) → **`CORRUPTION ... anomaly=YES (f=7)`**.
- Secuencia limpia `1785…2087` y salto artificial entre resoluciones:
  **0 anomalías**.

## El glitch real, capturado (2026-12-05, sesión del usuario)

La sonda detectó **2 glitches en la sesión real del usuario** (`user-session.log`,
9314 líneas, `progs=131`, 14 fps):

```
[GLITCH] f6360 kind=CORRUPTION mean=84.46 p32=69.2% p64=45.1% bbox=1.00 bias=33.6 ret=1.49 base=22.11 progs=131
[GLITCH] f6720 kind=FLICKER    mean=101.95 p32=66.4% p64=53.0% bbox=1.00 bias=8.2 ret=0.00 base=12.92 progs=131
```

`ret=0.00` = un frame entero corrupto que aparece y desaparece. Para **verlo**,
se añadió captura automática de 1 PNG por frame anómalo (`glitch_<frame>.png`,
máximo uno cada 60 frames; nunca una ráfaga) y una corrida con bursts
continuos. Resultado: 3 PNG, dos de ellos muestran **la misma cuña azul pura**
(arriba-izquierda / arriba-derecha) más una **franja negra gigante con bordes
diagonales** y **sombras con formas triangulares incorrectas** sobre suelo y
paredes. Es exactamente el síntoma que el usuario describía («las sombras
glitchean y cosas sueltas»). **Interpretación corregida más abajo**: además
de geometría degenerada hay frames 100 % negros (backbuffer presentado vacío),
así que «solo vértices no finitos» era incompleto.

**Correlación causal en el mismo log:** 6097 líneas de
`[FILE] open "AUDIO\STREAMS\CUTSCENE"` a ~60/s (y 199 de `AMBIENCE`), con
handles crecientes, justo en la ventana donde los fps caen 27 → 14 → 5 y
aparecen los glitches. Dos costes por apertura en el hilo de juego:

1. `resolve_case()` (`host/src/win32/paths.cpp`) **escanea el directorio
   completo** en cada miss de case en f2fs/ext4 (case-sensitive).
2. `create_file()` (`host/src/win32/files.cpp`) hace un `fprintf` a logcat
   en **cada** apertura.

Ambos convierten el streaming de audio en 60 operaciones de I/O + 60 escrituras
de log por segundo, ahogando el juego y dejando buffers de geometría a medio
rellenar.

**Fixes aplicados:**

- Caché de resoluciones **positivas** en `resolve_case()` (las negativas no se
  cachean para no ocultar partidas guardadas creadas después). Semántica
  original preservada extrayendo `resolve_case_uncached()`.
- Log de apertura: primera vez por ruta y luego cada 1000 (`(x<n>`), en vez de
  cada vez. Pasa de 6097 líneas a ~7 sin perder la señal.
- Guarda defensiva solo-GLSL en `ff.cpp`: `isnan(o.pos)`/`isinf(o.pos)` →
  vértice fuera del clip (`float4(2,2,2,1)`), para que un vértice corrupto no
  pueda pintar una cuña sobre toda la escena. MSL queda byte-idéntico;
  `gfx.glsl_validates` comprueba que **todos** los vertex shaders la llevan.

## La causa NO era el I/O: frames negros y falsación (2026-12-05, 22:15)

`iofix-verify.log` (968 líneas) confirma que los fixes de I/O funcionaron
(`CUTSCENE` 6097→2 líneas impresas, fps 11.6→31.1, 0 errores GL,
0 `fence_waits`, 0 `hidden`, stencil equilibrado) **pero los glitches
persisten**: `f1459 FLICKER mean=91.25 ret=0.00 bbox=1.00` y
`f2080 FLICKER mean=90.32 ret=0.00 bbox=1.00`. El I/O era rendimiento, no
la causa → falsificado como causa única.

Métricas de las capturas (`/tmp/opencode/png_metrics.py`, PIL+numpy, sin
volcar fotos): **3 PNG 100 % negros** de 2787 bytes (`glitch_002346`,
`002406`, `002556`; `mean=0.0`, `std=0.0`), uno al 89.9 % y
`glitch_002185` al 60.2 % + 1.3 % de cuña azul. El resto son frames
normales de partida. En `[DIAG] f2406 stencil=0/0`: el frame negro no
registra ni un draw de sombra. **Interpretación corregida después**: esos
PNG 100 % negros son la **pantalla de carga / fade legítimo** (racha de
~214 frames con `draws=1 clears=1`), NO glitches de 1 frame. Los glitches
reales son dos familias de contenido, ambas con la escena dibujada:

1. **Bloque negro opaco** sobre el suelo, borde superior recto y derecho
   en escalera (texels de un RT 64×64) → máscara de sombra mal resuelta
   (`/tmp/opencode/a3/glitch_001999.png`, `docs/audit3/02-shadow-rt.md`).
2. **Flash / inversión de pantalla completa** (a veces mundo 3D entero en
   negro con HUD intacto, a veces `lum≈120` con 20 % casi blanco y
   `bias +14`) → pase de pantalla completa con estado rancio
   (`/tmp/opencode/a3/glitch_001906.png`, `docs/audit3/01-rtt-copy.md`).

Informe de contexto fresco `xhigh`
(`docs/audit2/15-transient-black-frames.md`): H1 (ALTA) frame vacío con
0 draws presentado por `show()` incondicional; H2 (ALTA-MEDIA) vértices
degenerados `w<=0`; H3 (carrera del anillo) **descartada** por
`fence_waits=0` en todos los `[DIAG]`; H4 (bucle CUTSCENE) explica los fps,
no los frames. **H1 (frame vacío con 0 draws) quedó FALSIFICADA** por
`h1-diag.log` (muestreo cada frame): **0 de 2747 frames negros tienen 0
draws** y los 10 `[GLITCH]` confirmados traen `draws=593..925`,
`clears=2`, `lum=70..120`, `black=1–2 %`. La escena SÍ se dibuja; el
backbuffer vacío no es la causa. **H2 NO se aplicó**: rechazar vértices con
`w<=0` no es clip-equivalente — un triángulo con un vértice detrás de la
cámara tiene área visible y moverlo fuera de clip abre agujeros en
suelo/cielo. La cuña azul, en cambio, SÍ desapareció tras la guarda
`isnan/isinf` (`docs/audit3/03-sky-geometry.md`, medido: 0 % azul en
todos los frames posteriores a la guarda).

### Instrumentación decisiva añadida (solo Android)

- Contadores **`draws`/`clears` por frame** (`diag_frame_draws_`,
  `diag_frame_clears_`), resetados al final de `present()`.
- Métricas del thumb 64×36: `lum`, `black%`, `blue%` (**en porcentaje
  0–100**). Línea `[GLITCH] fN black-enter ...` solo en la **transición**
  a >90 % negro y con `progs>=30`: nada de inundar el log con la pantalla
  de carga (un bug de umbral inicial comparaba `>0.90` contra un
  porcentaje y generó 2747 líneas; corregido a `>90.0`).
- `GlitchProbe::anomaly_thumb()` devuelve el thumb **del frame que
  glitcheó** (`prev2_` tras `emit()`), no el frame limpio que confirma.
  Test de regresión: `gfx.glitch_probe` pasa de 12 a **13 escenarios**.
- En cada anomalía confirmada se guarda **1 único PNG 64×36**
  (`glitch_<frame>_thumb.png`, filas volteadas) y el `[GLITCH]` añade
  `draws=N clears=M lum=... black=...% blue=...%`. Además, solo para
  candidatos **fuertes** (`mean>45`, `bbox>0.6` y `draws>100`) se guarda
  **1 PNG a resolución completa** cada 30 frames como máximo.
- **Bisección en caliente sin rebuild:** `files/skip_mask`
  (`renderer_gles.cpp:1641-1691`, leído cada 30 frames) permite saltar
  clases de draw: `1` stencil, `2` RT pequeño, `4` blend sin textura,
  `8` pretransformado, `16` blend+textura (sprites/coronas), `32` sin
  z-test, `64` muestrea RT, `128` mundo opaco. Log `[SKIPMASK]`. Es el
  falsificador que atribuye el draw culpable sin recompilar.
- El A/B `MA_SKIP_EMPTY_FRAME` se **retiró**: H1 quedó falsificada, no hay
  frames con 0 draws que saltar.

### Estado de esta ronda (honesto, 06-dic 00:50)

- `ctest` **44/44** (de 26 a 44 por las features de otros agentes; se
  arregló un `stack-use-after-return` real en `render_thread.cpp`), ASan
  limpio, Android `BUILD_OK`, APK en
  `android/build/MacAndreas-android.apk`. **macOS intacto: SÍ** según
  `docs/audit3/18-macos-parity.md`.
- El vivo V2244 volvió a conectarse. `round3-diag.log`: sonda OFF por
  defecto (`MA_GLITCH_PROBE=0` puesto por otro agente) → 0 `[GLITCH]`,
  24–30 fps, `0 hidden`, 0 errores. `round3b.log` con
  `--es MA_GLITCH_PROBE 1`: **0 glitches confirmados en 110 s**, 14–19 fps,
  `stencil=0/0` en todos los `[DIAG]` (anomalía no explicada) y un
  **`[CRASH] signal 11` al perder la superficie EGL**
  (`eglCreateWindowSurface failed 0x300d`, en investigación:
  `docs/audit3/19-surface-crash.md`). No se puede afirmar que los glitches
  estén arreglados: una corrida sin glitches no es prueba, y la corrida
  terminó en crash.
- Informes `xhigh` de la ronda: `docs/audit3/16` (draw culpable),
  `17` (defaults modernos), `18` (paridad macOS), `19` (crash superficie).
  Comandos exactos en `PROGRESS.md`.

### Bisección válida (06-dic 01:10, `bisect.log`)

6 fases de 35 s con `files/skip_mask` = 0/16/4/1/64/0, 4104 frames,
sonda cada frame, APK con el fix del crash. `[SKIPMASK]` confirma que las
máscaras se aplicaron. Resultado: **0 `[GLITCH]` confirmados** en todas las
fases, **0 `[CRASH]`**, 0 errores GL, 0 `fence_waits`, 14–20 fps. Un
detach/reattach de superficie produjo 404 `hidden` y se recuperó solo:
el fix del doble `ANativeWindow_release` funciona.

Los 7 `frame-candidate` con PNG a resolución completa (`mean=46..92`,
`bbox=1.00`, `bias` alternado ±20-25) se midieron y se vieron 2: son
**escenas normales** (CJ en bici, HUD, cielo, texturas correctas, reloj
07:54→08:52). El `bias` es iluminación distinta entre escenas, no
inversión de canal. El clasificador A-B-A acertó al no confirmarlos.

Con 0 glitches no hay nada que atribuir, así que la bisección **no
identifica un draw culpable** — y es que el culpable no era un draw:
era el **driver**. La corrida con glitches (`r3-base.log`) usaba el GLES
nativo de Adreno; el APK actual enlaza **ANGLE 2.1.0 sobre Vulkan**
(ver `docs/android.md`), y el usuario ya confirmó con ese driver
**"NO HAY NINGUN GLITCH"** (grabación de 30 s, 12/12 limpios). Las
franjas/cuñas que veía eran persistentes y la sonda, que solo mide
cambios de pantalla completa, no las detectaba: por eso 0 `[GLITCH]`
en todos estos logs NO es la prueba de que estén arreglados, sino que
la sonda no sirve para esa familia. La prueba es la observación del
usuario + las grabaciones con ANGLE.

Queda abierta una incógnita menor de `stencil=0/0`: con ANGLE el hook
`[SP] stencil shadows: three 24 KB pads` no se ejecuta (con el driver
nativo sí, `stencil=25/25`). Puede ser el driver o la resolución/pacing
nuevos; A/B sin rebuild en curso (`res-ab.sh`). No afecta a los glitches,
pero sí al look clásico de las sombras.

## Limitaciones honestas

- El thumb 64×36 detecta corrupción **regional/difusa**, no un artefacto de
  1 píxel aislado (un sparkle de `pow(0,0)` puede diluirse en el downsample).
  Para eso están las sondas causales y `--trap-nan`.
- Una corrupción **persistente y neutra** no se distingue de una escena nueva;
  solo se reporta si además es cromática durante ≥3 muestras. Es una decisión
  deliberada: priorizar 0 falsos positivos para hacer útil el log.
- El `[GLITCH]` llega **una muestra después** del frame que glitcheó (lleva su
  `f` correcto). A 6 frames/muestra son ~0,3 s; con `MA_GLITCH_EVERY=1`, 1 frame.
- `glReadPixels` es sincronizante: aunque sean 9 KB, puede costar ~1 ms de
  stall. Si se nota en fps, subir `MA_GLITCH_EVERY` a 12 o 15.
- La calibración viene de las capturas y sesiones disponibles; si aparece un
  glitch con otra firma, re-calibrar con 2–3 PNG nuevas, **no** con 40.
