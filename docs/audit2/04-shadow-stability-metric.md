# Métrica objetiva de parpadeo de sombras: pin + 3 frames, 2–3 PNG

Fecha: 2026-12-05. Rol: subagente de investigación (métrica, no fix).
Repo: `/home/jesus/.src/MacAndreas` (port a Android ARM64, todo SIN COMMIT).
Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, GLES 3.2.
Backend bueno: `host/src/gfx/renderer_metal.mm`. Backend nuevo: `host/src/gfx/renderer_gles.cpp`.
Responde en español. **No se editó ningún archivo existente**; solo se crea este.
Lecturas (solo lectura, con `timeout`): `host/src/camera_pin.cpp`,
`host/src/camera_pin.hpp`, `host/src/settings.hpp`, `host/src/main.cpp`,
`host/src/gfx/d3d9.cpp:1640-1669,2932-2934`, `host/src/gfx/renderer_gles.cpp`
(zonas `876-924`, `1501-1564`, `1605-1635`, `1715-1717`, `376-380`),
`android/.../GameActivity.java:177-231,244-251`,
`tools/route/m10_project2dfx.py`, `tools/route/m8_widescreen.py`,
`tools/verify/image_diff.py`, `/tmp/opencode/round2-gameplay.log` (8763 líneas),
`/tmp/opencode/round2-game/trigger_*.png` (6 PNG).

## 0. Lo que este informe NO repite (cerrado con evidencia real)

H-A/H-B/H-C (246 INCR/`cull=3` y 249 DECR/`cull=2`, 0 `shader failed` /
`framebuffer incomplete`, sin clear con `depth=0`); G-01 (`dFdy`, 0 programas
`dsy`); centinela magenta negativo; `glBufferSubData` inviable; `vertex buffer`
0 apariciones; 0 errores GL / 0 MA_BLOCKER; D-18 (`glColorMask` ALL),
D-21 (`GL_DITHER` off), D-22 (MIRRORONCE→CLAMP), D-02 + H-1/17 (cero-init con
`GL_EXT_clear_texture`), R-01/R-02/R-03 (anillo/fences), `guarded_pow`
(`ff.cpp`, rama `Lang::glsl`); revert D32F→D24 (`renderer_gles.cpp:445`);
`docs/shadow-glitch.md` (H1–H5), `docs/d3d9-shared-audit.md`,
`docs/gles-vs-metal.md` (D-01…D-23), `docs/audit/01-20-*.md` y en particular
`docs/audit/19-capture-trace.md` (H1–H7: PNG≠pantalla, trigger tardío,
`[DRAW]` parcial, relojes `frame_`/`movie_`, alfa 255) y
`docs/audit/20-diff-review.md` (F1–F9). Este documento solo diseña la
**métrica temporal** que faltaba; cita esos informes en vez de reabrirlos.

## 1. Evidencia base que calibra los umbrales (medida hoy, sin hardware nuevo)

La corrida real `/tmp/opencode/round2-gameplay.log` dejó dos tripletas con
trigger (`trigger_frames_ = 3`, `renderer_gles.cpp:903`, consumidos en
`:886-889`):

- `[TRACE] trigger at frame 1785` (línea 1879) → `trigger_001785/86/87.png`
  (líneas 1880, 2935, 3992); `[TRACE] trigger at frame 2085` (línea 5333) →
  `trigger_002085/86/87.png`. Los 6 PNG son **1920×1080 RGB** (IHDR
  `0760×0438`, color 2), ~2.7–2.9 MB.
- Ritmo 12–25 fps en partida (líneas 1797, 5066, 5248: `25.5/11.3/18.1 fps`,
  69–73 programas), 60 fps en menú: el número absoluto de frame **deriva con
  los fps**; no se puede reutilizar `1785/2085` tal cual (§2).
- Sombras stencil activas en ambas ventanas: `f1786` tiene 1051 draws, 64 con
  `at=7`, cola `prim=4 n=2046 … st=1 ref=0 … F(1,7,1,f8) B(1,7,1,f8) cull=3`
  (líneas 2863+; INCR) seguida de `F(1,8,1,f8) … cull=2` (líneas 2886+; DECR):
  el patrón INCR/`cull=3` → DECR/`cull=2` ya falsificado como conteo, aquí
  reutilizado como **testigo de que la escena SÍ tiene sombras**.
  `f2086` repite la estructura (`#767487…`, líneas 5337+).

Medí los 4 pares con `tools/verify/image_diff.py:read_png` (stdlib,
submuestreo paso 4, `d = max(|ΔR|,|ΔG|,|ΔB|)`; `f12/f30` = fracción con
`d>12/30`):

| par | FULL mean/p99/f12 | LOWER (suelo) | UPPER (cielo) | CENTER |
|---|---|---|---|---|
| 1785-86 | 0.71 / 10 / 0.0086 | 0.10 / f12 **0.0002** | f12 0.0171 | f12 0.0315 |
| 1786-87 | 1.03 / 10 / 0.0088 | 0.42 / f12 **0.0002** | f12 0.0173 | f12 0.0315 |
| 2085-86 | 0.33 / 2 / 0.0022 | 0.24 / f12 **0.0000** | f12 0.0043 | f12 0.0001 |
| 2086-87 | **11.92** / 59 / **0.3336** (p50=5, p95=45) | 15.16 / f12 **0.4643** | f12 0.2029 | 22.24 / f12 0.6401 |

Lectura: `1785→86→87` y `2085→86` son **estables con cámara quasi-fija**
(LOWER f12 ≤ 0.02 %); el movimiento legítimo vive en UPPER/CENTER
(tráfico/nubes/HUD, `mx` 150–255). `2086→87` es un **corte**
(teleport/cambio de plano o pop de streaming): cambia el 33–46 % de los
píxeles en **ambas mitades a la vez**, p50=5. Un parpadeo de sombra real
caería en medio: cambio difuso de luma media (p95 8–60) confinado al suelo
con el cielo quieto — firma que ningún par actual muestra, luego la escena
`1785` **hoy es estable en PNG** (si el ojo ve flicker ahí, es post-backbuffer:
ver M2 y §6).

## 2. Diseño del test: qué pinear, cuándo capturar, comandos exactos

### 2.1 Qué frame pinear y por qué (no reutilizar 1785/2085)

**Pinear temprano y capturar tarde, con números relativos a la ruta, no
absolutos.** Motivos:

1. `camera::apply_pins(frame)` corre cada frame en `d3d9.cpp:1653`
   (`BeginScene`-equivalente, antes de `apply_calls`, `input::run_key_script`
   y `exit_after_frames` en `:1653-1659`); el pin necesita ≥1 frame para que
   `SetCamPositionForFixedMode` + `TakeControlNoEntity` (`camera_pin.cpp:91-92`,
   `kJumpCut/kScriptControl`, `camera_pin.hpp:11-16`) agarren, y la práctica
   de `m10_project2dfx.py:31-39` añade `SETTLE = 240` (`:28`) para estabilizar
   streaming TXD/LOD. El corte `2086→87` (§1) demuestra que capturar sin
   settle incluye cortes de misión/teleport que contaminan la métrica.
2. Sintaxis (`main.cpp:167-173`, parse en `camera_pin.cpp:42-64`):
   `--pin-camera FRAME:X,Y,Z:TX,TY,TZ` o `FRAME:restore`. Sin `:` tras el
   frame, o con `up ≠ {0,0,0}` (`camera_pin.cpp:89`), el pin se ignora en
   silencio (solo `fprintf` a stderr).
3. Vista recomendada lista para correr: `downtown` de
   `m10_project2dfx.py:24-27` — ojo `(2495,-1680,140)`, objetivo
   `(1500,-1150,40)` — a mediodía (`--call …0x52d150…12,0,0`, como en
   `:35,52-53`): vista alta urbana con mucho suelo (región de sombra grande),
   sombras stencil nítidas de día, tráfico confinable al centro; la ruta
   `m10:run()` (`:42-59`) ya combina `--keys + --pin-camera + --capture-frames
   + --watch`, luego es el patrón probado. Alternativa `m8` (`m8_widescreen.py:11`:
   `VIEW=(2234.2,-1262.1,25.4)→(2239.7,-1261.9,24.4)`) si se quiere plano a
   pie de calle. En ambos casos el pin se pone en `P = t+20` (`t` = frame de
   `new_game()` de la ruta) y se capturan **3 consecutivos**
   `C,C+1,C+2` con `C = P+240`; el `+240` es el que convierte "cámara fija" en
   "escena estable" (streaming asentado).

### 2.2 Comando host (referencia Linux, determinista)

```bash
T=300            # lo devuelve r.new_game() en la ruta; ejemplo
P=$((T+20))      # 320: pin en cuanto la cámara existe
C=$((P+240))     # 560: captura tras SETTLE
build/dev/host/sa-host --game "$GAME" --native build/dev/native/libgta_sa_native.dylib \
  --manifest manifest --skip-intro --ignore-focus-loss --ignore-user-input --no-audio \
  --resolution 1920x1080 --keys "$(python3 tools/route/m4_route.py --print-keys)" \
  --call "$((T+10)):0x52d150:cdecl:12,0,0" \
  --pin-camera "$P:2495,-1680,140:1500,-1150,40" \
  --capture-dir out/shadowstab --capture-frames "$C,$((C+1)),$((C+2))" \
  --exit-after-frames $((C+3))
# → out/shadowstab/frame_00560.png, frame_00561.png, frame_00562.png (renderer_gles.cpp:883-884)
# + traza [DRAW]/[CLEAR] de C y C+1 gratis (tracing_=should_capture(frame_+1), :880)
```

### 2.3 Comando Android (UNA sola corrida, 3 PNG + traza + log)

```bash
# @files se expande a getFilesDir() (GameActivity.java:211-214);
# MA_TRACE_TRIGGER=files/trace_now ya está seteado (:217-220).
adb shell am start -n org.macandreas.android/.GameActivity \
  --es args "--pin-camera 320:2495,-1680,140:1500,-1150,40 --call 310:0x52d150:cdecl:12,0,0 --capture-dir @files/traces --capture-frames 560,561,562 --exit-after-frames 565"
# (ajustar 320/560 a T+20 / T+20+240 de la ruta usada; el ejemplo vale si T=300)
adb logcat | grep -E 'CAMERA|TRACE|CAPTURE|DRAW|CLEAR|GLES.*fps|hidden|presenting to|eglSwapBuffers failed|framebuffer incomplete|shader failed|stream ring fence wait'
adb shell "run-as org.macandreas.android ls -la files/traces"   # frame_0056{0,1,2}.png
adb pull ...   # solo 3 PNG, NUNCA 40
```

Respaldo sin predecir frames (manual, acepta deriva ≤14 por
`frame_ % 15` en `renderer_gles.cpp:897`, ver M1): arrancar sin
`--capture-frames`, y en el glitch
`adb shell run-as org.macandreas.android touch files/trace_now` →
`files/traces/trigger_NNNNNN.png` ×3 (`:886-889`) + `[DRAW]` de esos frames.
La métrica (§3) acepta tanto `frame_*.png` como `trigger_*.png`, pero los
números del trigger **no** son consecutivos garantizados (nota `[TRACE]`,
`:904`); preferir `--capture-frames`.

Cerrar con screenshot del SO en el mismo instante (botón + volumen): si el
PNG es estable y el screenshot parpadea, es M2/post-backbuffer por
construcción (`capture()` lee el FBO offscreen, `read_rgba :1621-1628`;
`show()` `:1501-1550` nunca toca el PNG — audit-19 H1).

## 3. Script de métrica (Python stdlib, 3 PNG → veredicto)

Guárdese como `tools/shadow_stability.py` (nuevo; reusa
`tools/verify/image_diff.py:read_png/compare/crop`). Uso con 2 PNG (1 par) o
3 PNG (2 pares, recomendado):

```bash
python3 tools/shadow_stability.py frame_00560.png frame_00561.png frame_00562.png \
  --diff diff_560_561.png --ignore 30,750,280,280 --ignore 1620,0,300,120
# exit 0 ESTABLE · 1 SOSPECHA-PARPADEO · 2 CORTE/global · 3 error
```

```python
#!/usr/bin/env python3
"""Estabilidad temporal de sombras con 2-3 PNG pineados (solo stdlib + image_diff)."""
import argparse, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "verify"))
from image_diff import read_png, write_png, Image  # tools/verify/image_diff.py
STEP = 4  # submuestreo: 129600 px a 1920x1080, igual que la calibración del §1
def stats(a, b, rect=None, ignore=()):
    x0, y0, w, h = rect or (0, 0, a.width, a.height)
    ds, n = [], 0; g12 = g30 = 0
    for yy in range(y0, y0 + h, STEP):
        for xx in range(x0, x0 + w, STEP):
            if any(rx <= xx < rx+rw and ry <= yy < ry+rh for rx, ry, rw, rh in ignore):
                continue
            i = (yy * a.width + xx) * 3
            d = max(abs(a.rgb[i]-b.rgb[i]), abs(a.rgb[i+1]-b.rgb[i+1]), abs(a.rgb[i+2]-b.rgb[i+2]))
            ds.append(d); n += 1
            g12 += d > 12; g30 += d > 30
    ds.sort()
    q = lambda p: ds[min(n-1, int(p*n))]
    return dict(n=n, mean=sum(ds)/n, p50=q(.5), p95=q(.95), p99=q(.99), mx=ds[-1],
                f12=g12/n, f30=g30/n)
def regions(W, H):
    return {"FULL": (0, 0, W, H), "LOWER": (0, H//2, W, H-H//2),
            "UPPER": (0, 0, W, H//2), "CENTER": (W//4, H//4, W//2, H//2)}
def classify(s):  # s: dict región->stats de UN par; umbrales calibrados en §1
    L, U, C, F = s["LOWER"], s["UPPER"], s["CENTER"], s["FULL"]
    if F["mean"] > 5.0 or (L["f12"] > 0.20 and U["f12"] > 0.10):
        return "CORTE"          # como 2086-87: 11.92 / 0.46 / 0.20
    if L["f12"] < 0.002 and L["f30"] < 0.001 and F["mean"] < 2.0:
        return "ESTABLE"        # como 2085-86: 0.33 / 0.0 / 0.0
    if 0.005 <= L["f12"] < 0.20 and U["f12"] < 0.02 and 8 <= L["p95"] <= 60:
        return "SOSPECHA-PARPADEO"  # suelo difuso cambia, cielo quieto
    return "MOVIMIENTO"         # blobs compactos (tráfico/CJ/HUD residual)
def main():
    p = argparse.ArgumentParser(description="parpadeo de sombras con 2-3 PNG pineados")
    p.add_argument("pngs", nargs="+", help="2 o 3 PNG consecutivos (frame_*.png o trigger_*.png)")
    p.add_argument("--diff", type=Path, help="PNG magenta de diferencias (primer par)")
    p.add_argument("--ignore", action="append", default=[], metavar="X,Y,W,H",
                   help="rect a excluir: minimapa, reloj, FPS (defecto 1920x1080: 30,750,280,280)")
    a = p.parse_args()
    if len(a.pngs) not in (2, 3): return 3
    ig = [tuple(map(int, s.split(","))) for s in a.ignore]
    im = [read_png(Path(f)) for f in a.pngs]
    if any((x.width, x.height) != (im[0].width, im[0].height) for x in im): return 3
    W, H = im[0].width, im[0].height
    verdicts = []
    for k in range(len(im)-1):
        s = {name: stats(im[k], im[k+1], r, ig) for name, r in regions(W, H).items()}
        v = classify(s); verdicts.append(v)
        print(f"par {k}: {v} FULL mean={s['FULL']['mean']:.2f} p99={s['FULL']['p99']} "
              f"LOWER f12={s['LOWER']['f12']:.4f} p95={s['LOWER']['p95']} "
              f"UPPER f12={s['UPPER']['f12']:.4f} CENTER f30={s['CENTER']['f30']:.4f}")
        if k == 0 and a.diff:  # reutiliza compare(): magenta=difiere (image_diff.py:133-156)
            from image_diff import compare
            d = Image(W, H, bytearray(W*H*3)); compare(im[k], im[k+1], 12, ig, d); write_png(a.diff, d)
    if any(v == "CORTE" for v in verdicts): print("veredicto: CORTE (repetir; ver M1/M3)"); return 2
    if any(v == "SOSPECHA-PARPADEO" for v in verdicts) and not any(v == "MOVIMIENTO" for v in verdicts):
        print("veredicto: SOSPECHA-PARPADEO (sombra; ver §6 causa 2)"); return 1
    if all(v == "ESTABLE" for v in verdicts): print("veredicto: ESTABLE (si el ojo ve flicker: M2/post-backbuffer)"); return 0
    print("veredicto: MOVIMIENTO legitimo (trafico/CJ; estrechar ROI)"); return 0
if __name__ == "__main__": sys.exit(main())
```

Notas de uso: (i) con 2 PNG hay 1 par: sirve pero no distingue corte aislado
de flicker (exigir 3 PNG: estable = ambos pares ESTABLE); (ii) `--ignore`
cubre minimapa/HUD dinámicos (`compare()` ya soporta `--ignore/--region`,
`image_diff.py:164-168`); a 1920×1080 excluir al menos el minimapa
abajo-izquierda; (iii) el `--diff` magenta reutiliza `compare()` con
tolerancia 12: flicker = velo magenta difuso en LOWER; tráfico = manchas
compactas saturadas en CENTER (ver §4).

## 4. Distinguir parpadeo de sombra de movimiento legítimo (regla, sin ML)

| firma (por par) | LOWER f12 | UPPER f12 | CENTER f30 | FULL p50/mean | mx | lectura |
|---|---|---|---|---|---|---|
| ESTABLE | < 0.002 | — | — | p99 ≤ 10, mean < 2 | ≤ 165 aislado | cámara fija, sombras quietas (2085-86) |
| SOSPECHA | 0.005–0.20 | < 0.02 | < 0.05 | p95 8–60, mean 1–6 | < 120 típico | velo difuso en suelo, cielo quieto = sombra |
| MOVIMIENTO | < 0.02 | < 0.03 | > 0.01 | mean < 2 fuera del blob | ≥ 150 | manchas compactas CENTER = tráfico/CJ/peds |
| CORTE | > 0.20 | > 0.10 | alto | p50 ≥ 3, mean > 5 | — | ambas mitades a la vez = corte/streaming (2086-87) |

Regla compacta (desempata SOSPECHA vs MOVIMIENTO cuando LOWER f12 cae en
`0.005–0.02`): `f30/f12` del LOWER < 0.5 + bbox del `--diff` cubriendo > 15 %
del LOWER ⇒ difuso = sombra; `f30/f12` > 0.6 + bbox < 5 % del LOWER ⇒
compacto = tráfico/CJ. El tráfico nocturno/diurno como modelos ya está
caracterizado en `m10:220-231` (`[P2] distant traffic … drawn as models`,
FOV 30–120): aparece y desaparece por frames (pop), no oscila en luma media;
si el bbox salta de sitio entre los dos pares, es tráfico, no flicker.

## 5. Hallazgos sobre la métrica (ordenados por confianza)

### M1 (alta): el trigger llega hasta 14 frames tarde — los 3 PNG pueden ser el "después limpio"

- Original/Metal: no existe `MA_TRACE_TRIGGER` ni `poll_trigger()` en
  `renderer_metal.mm`; la maquinaria es solo-Android.
- Android hoy: `poll_trigger()` (`renderer_gles.cpp:896-906`) retorna si
  `frame_ % 15 != 0` (`:897`); el comentario (`:893-895`) dice "next two
  frames" pero el código arma **tres** (`trigger_frames_ = 3`, `:903`).
- Síntoma: `touch trace_now` durante el parpadeo captura el después —
  exactamente lo observado en audit-19 H3.
- Falsificador barato: `adb logcat | grep '\[TRACE\] trigger at frame'`
  (`:904`) y restar el frame del glitch reportado; deriva ∈ [0,14] confirma M1.
- Diff mínimo (solo Android; macOS intacto por construcción):
  archivo `host/src/gfx/renderer_gles.cpp`, función `poll_trigger()`:
  antes `if (trigger_.empty() || frame_ % 15 != 0) {` (`:897`) →
  después `if (trigger_.empty()) {` (+ corregir el comentario a "three
  frames"). Coste: un `exists()` por frame, despreciable.

### M2 (alta): lo que parpadea puede vivir después del backbuffer — la métrica dará ESTABLE igual

- Metal: `present()` (`renderer_metal.mm:848-858`) + `capture()` (`:922-954`)
  leen el mismo `MTLTexture`; ventana y PNG comparten fuente.
- Android: `present()` (`renderer_gles.cpp:876-891`) captura el FBO
  (`:883-884` vía `read_rgba :1621-1628`) pero presenta por `show()`
  (`:1501-1550`: `eglQuerySurface :1509-1512`, escala `scale=min(sw/w,sh/h)`
  con truncamiento `:1520-1522`, quad bilineal `:1539`, `eglSwapBuffers`
  `:1541`, `eglSwapInterval(1)` `:1474`) + superficie con `generation`
  (`:1459-1486`, `GameActivity.java:244-251`) y `hidden_frames_` (`:1505-1507`).
  Nada de eso deja rastro en el PNG (audit-19 H1/H2).
- Síntoma: métrica ESTABLE en los 3 PNG mientras el ojo (y el screenshot del
  SO) parpadea; o PNG perfectos con pantalla negra (`quad_program_ == 0`,
  `:405-408`, sin retorno).
- Falsificador barato: screenshot del SO vs `frame_*.png` del mismo frame +
  `adb logcat | grep -E 'presenting to|eglSwapBuffers failed|hidden|present program failed'`
  (`:1476-1478,1541-1547,1622-1627,407`).
- Diff mínimo (solo log, sin cambiar imagen): en `show()`, tras `:1521-1524`,
  `if (should_capture(frame_) || should_capture(frame_+1)) fprintf(stderr,
  "[SHOW] f%llu bb=%ux%u win=%dx%d vw=%d vh=%d vx=%d vy=%d quad=%u\n", …)`; y en
  `present()` marcar `NOT PRESENTED` si `hidden_frames_` avanzó (propuesto en
  audit-19 H2). macOS: no se toca.

### M3 (media-alta): off-by-one de traza — el último PNG capturado no tiene `[DRAW]`

- Metal: `tracing_` no existe; la comparativa histórica se hizo contra traza GLES.
- Android: `tracing_ = should_capture(frame_ + 1) || trigger_frames_ > 0`
  (`renderer_gles.cpp:880`); `trace_draw()` (`:1605-1613`) solo emite si
  `tracing_`. Con `--capture-frames C,C+1,C+2`, los draws de C+2 **no** se
  trazan (nada pide C+3) salvo que el trigger los cubra.
- Síntoma: la métrica dice SOSPECHA en el par (C+1,C+2) pero no hay `[DRAW]`
  de C+2 con que culpar a INCR/DECR, viewport o sampler (la traza además omite
  viewport/scissor/samplers/RT-id — audit-19 H4).
- Falsificador barato: `grep -c '\[DRAW\] f'$C logcat` para C, C+1, C+2; si
  falta C+2, es M3, no física.
- Diff mínimo: `tracing_ = should_capture(frame_) || should_capture(frame_+1)
  || trigger_frames_ > 0;` (un frame más de log, cero efecto en imagen).
  macOS: no se toca.

### M4 (media): confundir `movie_*.png` con `frame_*.png` invalida la métrica

- Metal y Android comparten el esquema dual (`renderer_metal.mm:854,874`;
  `renderer_gles.cpp:883-884,922-923`), pero son **relojes distintos**:
  `frame_` (`:878`) vs `image_frame_` (`:919`); la ruta movie (`upload+show`,
  `:908-926`) nunca activa `tracing_` ni emite `[DRAW]`.
- Síntoma: par (movie_100, movie_101) comparado contra `[DRAW] f100` — dos
  relojes; veredicto basura (audit-19 H5).
- Falsificador barato: prefijo del fichero; `movie_*` ⇒ sin traza posible.
- Diff mínimo: log de anclaje en `present_image()` (`[CAPTURE] movie … (game
  frame …, untraced)`, audit-19 H5). macOS: no se toca.

### M5 (media-baja): la métrica RGB es ciega al canal alfa

- Ambos: `capture()` fuerza alfa 255 (`renderer_metal.mm:946-948`;
  `renderer_gles.cpp:1630-1634` + `ANDROID_BITMAP_FLAGS_ALPHA_OPAQUE :322`),
  mientras `read_back()` (`:837-859`) conserva el alfa y los RT intermedios
  A8 sí alimentan blending/alpha-test (`ff.cpp:300-308,361-363,664-666`).
- Síntoma: flicker con origen en alfa intermedio da PNG "estables" en RGB
  (audit-19 H6); la métrica lo declara ESTABLE erróneamente.
- Falsificador barato: volcar `read_back` del backbuffer del frame con glitch
  y comparar su alfa contra el PNG (todo 255); divergencia ⇒ causa en alfa.
- Diff mínimo (opt-in diagnóstico): `MA_CAPTURE_KEEP_ALPHA` en `capture()`
  (audit-19 H6). macOS: no se toca.

## 6. Las 3 causas restantes más probables y cómo separarlas con UNA corrida

Correr **una vez** el §2.3 (pin downtown mediodía + `560,561,562` + logcat
completo + screenshot del SO en 561). El árbol decide sin segunda corrida:

1. **Defecto post-backbuffer (ventana/compositor/vsync/superficie)** — M2.
   Firma: métrica ESTABLE en ambos pares (FULL mean < 2, LOWER f12 < 0.002,
   como 2085-86) **pero** el screenshot del SO difiere del PNG y/o logcat
   muestra `presenting to` / `hidden > 0` / `eglSwapBuffers failed` durante
   560-562. Entonces el renderer entrega bien y lo que el usuario llama
   "sombras que parpadean" se genera en `show()`/EGL/compositor. Cierra M2
   sin tocar D24/32F ni anillos.
2. **Z-fighting de volúmenes stencil (precisión D24S8 × rango)** — H1/F4 de
   `shadow-glitch.md` + `20-diff-review.md:F4`, hoy enmascarado por
   `CLASSIC_DEFAULTS` (`shadow_distance=1`, `GameActivity.java:60-86`, F1).
   Firma: al menos un par SOSPECHA-PARPADEO (LOWER f12 0.005–0.20, UPPER
   f12 < 0.02, p95 8–60) con `[DRAW]` mostrando la cola INCR `cull=3` /
   DECR `cull=2` (`st=1 … F(1,7/8,1,f8)`, como `f1786 #451004…`) y
   `[CLEAR] f… flags=6 … depth=1` (`:1900,2955`). Desempate dentro de la
   misma ventana: los `--es args` van últimos (`GameActivity.java:211-215`),
   luego basta repetir la corrida añadiendo
   `--set project2dfx.shadow_distance=4.0` (y `draw/detail 1.5`,
   `view 500` del esquema): si SOSPECHA aparece a 4.0 y no a 1.0, es H1
   (el revert a `GL_DEPTH24_STENCIL8`, `:445`, es load-bearing).
3. **Corte/streaming-pop o sobreescritura del anillo tras fence-timeout** —
   2086→87 + `20-diff-review.md:F8` (`Ring::wait` expira → `memcpy` sobre
   datos en vuelo, `renderer_gles.cpp:1057-1069,1087-1110`).
   Firma: un par CORTE global (FULL mean > 5, LOWER y UPPER f12 altos a la
   vez, como 2086-87: 11.92/0.46/0.20) o corrupción de **un solo** frame con
   pares vecinos estables; logcat decide: `stream ring fence wait` ⇒ F8;
   ausencia + `[DRAW]` idénticos entre pares estables ⇒ corte de
   misión/streaming (repetir con más SETTLE o `FRAME:restore`,
   `camera_pin.cpp:81-83`, para devolver la cámara).

Si (1) da ESTABLE+iguales, (2) no da SOSPECHA a 4.0 y (3) no da CORTE: lo que
queda no es sombra sino "cosas sueltas" de alfa/textura inicial (F3/F7:
`clear_tex_image_` ausente o `MAXMIPLEVEL`), que esta misma métrica excluye
por construcción (RGB estable + `[GLES] … GL_EXT_clear_texture absent/…
(`:402-403`) en el arranque).
