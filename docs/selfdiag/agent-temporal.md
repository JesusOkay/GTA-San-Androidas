# Sonda temporal de píxeles barata y auto-calibrada (autodiagnóstico en tiempo de ejecución)

Fecha: 2026-12-05. Rol: subagente de investigación (solo lectura; NINGÚN archivo
existente editado, sin `adb`, sin build, sin hardware, sin delegar, sin fotos).
Repo: `/home/jesus/.src/MacAndreas`. Idioma: español.
Salida única: este archivo (`docs/selfdiag/agent-temporal.md`).
Hermano: `docs/selfdiag/agent-causal.md` (sondas causales de coste ~cero; esta sonda
es la contraparte *temporal*: píxeles, no estado GL).

## 0. Reglas del juego (heredadas, no negociables)

- Instrumentación ya existente (se reutiliza, no se rediseña):
  `GlesRenderer::present()` (`host/src/gfx/renderer_gles.cpp:881-896`: `++frame_`,
  `poll_trigger()`, `tracing_`, `show(bb)`, `close_ring_frame()`, `capture()` opcional,
  `report_progress()`), `poll_trigger()` (`:901-911`, cada 15 frames mira el fichero
  `MA_TRACE_TRIGGER`), `read_rgba()` (`:1585-1597`, `glReadPixels` de 1920×1080 ≈ 8 MB —
  CARO, prohibido en el camino caliente), `trace_draw()` (`:1601-1620`, `[DRAW]` solo bajo
  `tracing_`), `clear()` (`:612-622`, `[CLEAR]` solo bajo `tracing_`),
  `debug_callback` (`:254-269`, `GL_DEBUG_TYPE_ERROR` SIEMPRE se reporta),
  `report_progress()` (`:1647-1664`, `[GLES] … fps` cada 10 s),
  `GameActivity.java:218-220` (`MA_SHADER_CACHE`, `MA_TRACE_TRIGGER`),
  `main.cpp`: `--capture-frames`, `--pin-camera`, `--frame-times`, `--diff-test`,
  `--dump-shaders`, `--exit-after-frames`.
- Error histórico (PROGRESS.md 19:20 → 19:57): se instrumentó `[GLITCH]`/`[UNINIT]`
  POR FRAME y se RETIRÓ por coste. Consecuencia: **prohibido loguear por frame**,
  prohibido `glReadPixels` de fotograma completo en el camino caliente, prohibidas las
  ráfagas de PNG (prohibición literal del usuario). Solo se permite: muestreo cada N
  frames, downsample GPU→GPU antes de leer, contadores enteros, y `fprintf` SOLO ante
  anomalía.
- Causas ya FALSIFICADAS con datos (no re-proponer como causa; solo como firma a
  descartar): stencil/clears/superficie/anillos/errores GL; `pow(0,0)` NaN ya mitigado
  (`ff.cpp`, rama `guarded_pow` solo-GLSL); binarios de shader viejos ya mitigados
  (`renderer_gles.cpp:274`, `kGlesProgramCacheVersion`).
- Causas residuales a discriminar (36 auditorías en `docs/audit/`, `docs/audit2/`):
  parches incondicionales de SilentPatch/Project2DFX en el manifest; pop-in/LOD tardío
  por `resolve_case()` y `pread` síncrono en CdStream; ±1 LSB de `bc_decode.cpp` vs
  alpha-test; signo Y del half-pixel (`docs/audit2/14-original-roadmap.md`, V-01);
  precisión fp32 de profundidad en movimiento; distancias recortadas `shadow=1`/`view=0`
  que enmascaran mundo.

## 1. Calibración con datos REALES en disco (solo lectura)

Método: simular exactamente lo que haría la GPU — downsample bilineal del PNG a
64×36 (lo que haría `glBlitFramebuffer(…, GL_LINEAR)`), comparar con la muestra
anterior, enmascarar ROIs de HUD, y medir: media de |Δ| luminancia, % píxeles sobre
umbral, bbox del cambio, compacidad (cambio / área del bbox), firma por canal y
test de retorno A→C vs A→B. Scripts: `/tmp/opencode/probe_temporal.py`,
`/tmp/opencode/probe2.py` … `/tmp/opencode/probe5.py` (no forman parte del repo;
las recetas mínimas reproducibles están en §8). `PIL 13.0.0`, `numpy 2.5.5`.

Dimensiones reales: `round2-game/*.png` = 1920×1080 RGB;
`internal/*.png` = 1280×720 RGB; `burst/*.png` = 2400×1080 RGBA
(el letterbox/pilares de `show()` en `renderer_gles.cpp:1542-1557` explica los
anchos; la sonda muestrea el **backbuffer del juego `bb`**, no la ventana, luego el
tamaño origen da igual: el thumb siempre es 64×36).

### 1.1 Pares consecutivos del mismo plano (tabla principal, CON máscara HUD)

Máscara HUD usada (en coordenadas del thumb 64×36): sup-izq `filas 0..6 × cols 0..7`
(minimapa), sup-der `filas 0..3 × cols 52..63` (dinero/hora/marcador),
inf-der `filas 30..35 × cols 54..63` (arma/munición), inf-izq `filas 32..35 × cols 0..8`
(indicador de zona). Conserva 2104/2304 píxeles (91,3 %).

| par | clase real | mean | p25 (>25) | p60 (>60) | bbox | compact |
|---|---|---|---|---|---|---|
| 1785→1786 (`round2-game`) | estable (mismo plano) | 0,13 | 0,00 % | 0,00 % | — | — |
| 1786→1787 | estable | 0,23 | 0,00 % | 0,00 % | — | — |
| 2085→2086 | estable | 0,10 | 0,00 % | 0,00 % | — | — |
| 2086→2087 | **CORTE** de cámara/plano | 8,76 | 9,17 % | **0,00 %** | (9,8)-(63,35) | **0,13** (difuso) |
| 3510→3511 (`internal`) | movimiento legítimo | 2,68 | 2,95 % | 0,86 % | (6,4)-(63,29) | 0,04 (difuso) |
| **3900→3901** | **GLITCH real (cian/negro)** | **38,97** | **58,17 %** | **23,57 %** | **(5,0)-(63,35) pantalla casi completa** | **0,58** (compacto) |
| 4080→4081 | movimiento leve | 0,98 | 0,90 % | 0,38 % | (15,7)-(32,17) | 0,10 |
| 3750→3751 | negro de carga (brillo 3,6) | 0,00 | 0,00 % | 0,00 % | — | — |

Sin máscara HUD los números cambian < 5 % (3510: centro 2,68 vs HUD 2,65;
1785: centro 0,126 vs HUD 0,052). La máscara se conserva igual: es barata
(saltar 200/2304 píxeles) y blinda contra falsos positivos del minimapa
(parpadeo de estrellas de búsqueda) y del marcador.

### 1.2 Firma por canal del glitch real (lo que lo separa de un corte)

3900→3901, deltas con signo por canal (máscara aplicada):
**R: −35,5** (colapso del rojo), G: −12,5, B: +0,05;
|Δ| medio: R 37,5 / G 37,7 / B 41,7. Fracción cian
(`G>120 & B>120 & R<110`): **4,86 % → 15,76 % (+10,9 pp)**.
Corte 2086→2087: deltas +0,22/+0,01/+0,01 (neutro), cian 0,09 % → 0,04 % (nada).
Movimiento legítimo 13→14 (`burst`): deltas +0,6/+0,3/+0,2 (neutro).
Por bandas verticales en full-res, el glitch 3901 afecta a TODA la altura
(mean por sextos: 92 / 63 / 70 / 65 / 46 / 23; p25 55 / 48 / 68 / 65 / 43 / 21 %):
firma de pantalla completa con gradiente hacia abajo, no franja localizada.

### 1.3 El problema: el movimiento rápido solapa en magnitud (por eso hace falta tiempo + color)

Cadena `burst/` (juego real en movimiento): pares 13→14→…→18 dan
mean 1,3–3,0 / p25 0–1,7 % (movimiento normal); pero conducción/giros dan
mean 17–30 / p25 17–40 % / **p60 8–21 %** (p. ej. 32→33: mean 30,3, p25 39,9 %,
p60 21,2 %, compact 0,49). **Un umbral de un solo par NO puede separar el glitch
3901 (mean 39) de un giro brusco (mean 30).** La separación exige DOS ejes más:

1. **Color**: el giro brusco es neutro por canal (31→32: R −3,4 / G −3,6 / B −2,8);
   el glitch colapsa el rojo (−35,5) y dispara el cian (+10,9 pp). §1.2.
2. **Tiempo (retorno A-B-A)**: con tripletes A,B,C muestreados:
   - estable 1785/86/87: AB=0,13, AC=0,34 → r = AC/AB = 2,7 (sin retorno; números
     bajo el suelo de todas formas).
   - corte 2085/86/87: AB=0,10, AC=8,75 → **r = 87** (persistente, no vuelve).
   - movimiento 13/14/15: AB=3,03, AC=2,35 → **r = 0,78** (deriva continua, no vuelve).
   - flicker ideal (B corrupto, C≈A): **r ≈ 0** (vuelve). No hay triplete A-B-A real
     en disco (limitación reconocida); se valida con test sintético en §7/§8
     (B = 3900 + corrupción estilo 3901, C = 3900 → r ≈ 0,02).

Baseline de movimiento legítimo (10 pares: burst 12→…→18, 3510, 4080, 1785, 2085):
mediana = **1,56**, MAD = **0,85**, máx = 3,03. De aquí salen los umbrales de §5
(suelo absoluto 6,0 ≈ 2× el peor movimiento *lento*; la parte adaptativa
`med+6·MAD` absorbe el modo de juego; el movimiento *rápido* lo absorben el test
de retorno y la puerta de color, no el umbral).

## 2. Diseño de la sonda (qué hace, en una página)

Cada **N = 6** frames de partida (tunable en compilación, §6), SOLO si hay ventana
visible y el muestreo anterior terminó:

1. `glBlitFramebuffer` GPU→GPU del backbuffer `bb` (el `GpuTexture*` que recibe
   `present()`, NO la ventana: así no contaminan los pilares del letterbox de
   `show()` `:1542-1557` ni la barra del sistema) a una textura privada de
   **64×36 RGBA8** (`GL_LINEAR` = el downsample; la GPU filtra, la CPU no toca
   2 Mpx). Reutiliza el patrón de `stretch()` (`:827-845`: `fbo()`, blit, restaurar
   `bound_fbo_ = ~0u`, scissor off/on).
2. UN `glReadPixels` de **64×36×4 = 9216 B (~9 KB)** a un buffer doble. Frente a
   `read_rgba()` (`:1585-1597`, 1920×1080×4 ≈ **8,3 MB**): **~900× menos bytes**,
   y sin compresión PNG (el PNG de `capture()` `:1627-1645` cuesta decenas de ms;
   aquí no hay PNG).
3. CPU: |Δ| vs muestra anterior sobre 2104 píxeles (máscara HUD), media, p25, p60,
   bbox, compacidad, deltas por canal, fracción cian/negra, brillo. ~25 k
   operaciones enteras (< 0,05 ms en un Cortex-A76).
4. Actualizar baseline rodante: anillo de los últimos **K = 12** means
   (≈72 frames ≈ 4 s a 18 fps) → mediana/MAD (suelo MAD ≥ 0,5 para no
   hipersensibilizarse en escenas quietas donde la media es 0,1).
5. Clasificar (§4). **SOLO loguear anomalías** (`FLICKER`/`CORRUPTION` siempre;
   `CUT`/`POPIN` en sev info, §4). Cero líneas cuando todo va bien, más un
   heartbeat opcional reutilizando `report_progress()` (`:1647-1664`).

## 3. Punto de enganche EXACTO (solo `renderer_gles.cpp`, macOS intacto)

Función: `GlesRenderer::present(GpuTexture* bb)` (`:881-896`). Insertar la llamada
**después de `close_ring_frame()` (`:887`)** y **antes del `should_capture`/`capture()`
(`:888-894`)**. Justificación del orden:

- Después de `show(bb)` (`:886`): `show()` solo hace blit a la ventana
  (`:1546-1577`) y `eglSwapBuffers` (`:1574`); el texture `bb` que lee la sonda es
  el MISMO antes y después (H-1 de `docs/audit2/03-capture-vs-screen.md`: `capture()`
  lee el backbuffer DESPUÉS de `show()` y ve los mismos píxeles; la sonda hereda esa
  propiedad, no la rompe).
- Antes de `capture()`: si el trigger está activo, el PNG `trigger_{frame_:06}.png`
  (`:893`) y la línea `[GLITCH]` comparten el MISMO `frame_` → correlación directa
  PNG↔log sin el off-by-one de `[DRAW]` (que loguea `frame_ + 1` en `:1605-1608`
  frente a `capture()` que usa `frame_` en `:889` — H1 de `docs/audit2/03`: el N del
  log de la sonda DEBE ser `frame_`, nunca `frame_ + 1`).
- Latencia del trigger (`poll_trigger()` `:901-911`: mira el fichero cada 15 frames →
  latencia 0–14 frames): la sonda es independiente del trigger (contador propio
  `frame_ % 6`), luego NO hereda la latencia %15; se correlaciona con el trigger a
  posteriori por igualdad de N.
- Guardas: saltar si `window_surface_ == EGL_NO_SURFACE` (como `show()` `:1538-1541`
  cuenta `hidden_frames_`; sin ventana no hay píxeles válidos) y si el brillo del
  thumb < 10 (`BLACKOUT`: pantallas de carga 3750, brillo 3,6, §1.1 — no loguear).
- `present_image()` (`:913-931`, cinemáticas): misma llamada de 2 líneas tras
  `close_ring_frame()` (`:926`); comparte la instancia de la sonda (el corte
  juego→cinemática sale solo como `CUT`).
- Hilo: todo ocurre en el game thread que creó el contexto (`current()` `:959-964`;
  `owner_` `:373`); la sonda no crea hilos, no hay carreras nuevas.
- Estado GL que toca y restaura: bind de `GL_READ/GL_DRAW_FRAMEBUFFER` + scissor
  off/on (idéntico a `stretch()` `:838-844`), `GL_PACK_ALIGNMENT, 1` (como
  `read_rgba()` `:1592`), y `bound_fbo_ = ~0u` al terminar. Ningún `State`
  (`:937-957`) cambia (el blit no usa programa/VAO/unidades).

## 4. Coste por frame (amortizado, peor caso Adreno 619 / vivo V2244)

| concepto | cantidad por muestra (cada 6 frames) | amortizado / frame |
|---|---|---|
| `glBlitFramebuffer` 1920×1080→64×36 (GPU→GPU, filtrado bilineal ≈ 2 Mpx) | 1 llamada, ~0,1–0,2 ms (ancho de banda interno, sin CPU) | < 0,04 ms |
| `glReadPixels` 64×36 RGBA8 | 1 llamada, **9216 B** (vs 8 294 400 B de `read_rgba()` `:1591-1594`) | ~1536 B/frame |
| CPU (Δ, media, p25/p60, bbox, canales, mediana/MAD de 12) | ~25 k ops enteras, < 0,05 ms | < 0,01 ms |
| Memoria nueva | 2 thumbs (prev+cur) 18 KB + baseline 12×4 B + FBO/thumb GL ~10 KB GPU | ~30 KB totales |
| Log | **0 líneas** si limpio; 1 línea / 6 frames en el peor caso (rate-limit §6: máx 1/30 frames) | ~0 |
| Cuando `MA_SELFDIAG` ausente (default) | un `if` + un `%` | literalmente cero |

Comparación con el error histórico (19:20): aquello leía 8 MB + `fprintf` POR FRAME
+ centinela que tocaba draws; esto lee **9 KB cada 6 frames** + `fprintf` solo ante
anomalía. Tres órdenes de magnitud por debajo en bytes/frame (8,3 MB → 1,5 KB) y
cero logs en el caso común.

## 5. Formato EXACTO de la línea de log (una sola línea, tag por stderr→logcat)

Mismo canal que `[GLES]`/`[DRAW]`/`[CLEAR]`/`[TRACE]` (`fprintf(stderr, …)`):
```c
// cls ∈ {FLICKER, CORRUPTION, CUT, POPIN}; sev ∈ {warn, info}
// ret = meanAC/meanAB (test de retorno, §1.3); base = med+MAD rodantes
// sig = puerta de color que disparó: Rcolapso | cian+Npp | negro+Npp | -
// bbox en celdas del thumb 64×36 (con máscara HUD aplicada a las métricas)
std::fprintf(stderr,
  "[GLITCH] f%llu %s sev=%s mean=%.2f p25=%.2f%% p60=%.2f%% "
  "bbox=(%d,%d,%d,%d) compact=%.2f ret=%.2f base=%.2f+%.2f sig=%s\n",
  frame, cls, sev, mean, p25, p60,
  x0, y0, x1, y1, compact, ret, med, mad, sig);
```
Ejemplos con los números reales de §1 (lo que habría salido en logcat):

```
[GLITCH] f3901 CORRUPTION sev=warn mean=38.97 p25=58.17% p60=23.57% bbox=(5,0,63,35) compact=0.58 ret=nan base=1.56+0.85 sig=Rcolapso-35.5+cian+10.9pp
[GLITCH] f2087 CUT sev=info mean=8.76 p25=9.17% p60=0.00% bbox=(9,8,63,35) compact=0.13 ret=87.00 base=0.10+0.50 sig=-
```

`ret=nan` = veredicto inmediato de `CORRUPTION` en un solo par (no espera a C;
el siguiente par confirma o desmiente: si C≈A se emite además el `FLICKER`
correspondiente; no se reescribe la historia, se añade una línea).

## 6. DIFF MÍNIMO propuesto (aplicar cuando haya hardware; aquí NO se toca nada)

**Fichero 1 (NUEVO, único fichero con lógica): `host/src/gfx/selfdiag_temporal.hpp`**
— C++ puro, sin includes GL/EGL (testeable en Linux, §7). Contenido: §7 íntegro
(`TemporalProbe`, `TemporalConfig` con los umbrales de §1, `classify()`).

**Fichero 2 (existente): `host/src/gfx/renderer_gles.cpp`** — solo enganche:

```cpp
// ANTES (present, :881-896):
    void present(GpuTexture* bb) override {
        current();
        ++frame_;
        poll_trigger();
        tracing_ = should_capture(frame_ + 1) || trigger_frames_ > 0;
        show(bb);
        close_ring_frame();
// DESPUÉS (5 líneas + miembros + 1 include):
#include "selfdiag_temporal.hpp"          // arriba, con bc_decode.hpp/ff.hpp
    // miembros privados (junto a trigger_/trigger_frames_ :1721-1723):
    TemporalProbe selfdiag_;              // 18 KB + baseline, coste cero si off
    GLuint selfdiag_tex_ = 0, selfdiag_fbo_ = 0;
    std::vector<uint8_t> selfdiag_cur_;   // 9 KB scratch reutilizado
    // en present(), entre close_ring_frame() :887 y should_capture :888:
        close_ring_frame();
        selfdiag_sample(bb);              // no-op si MA_SELFDIAG ausente/off
        if (should_capture(frame_)) {
// nuevo método (junto a read_rgba :1585 / capture :1627; reutiliza fbo() :975):
    void selfdiag_sample(GpuTexture* bb) {
        if (!selfdiag_on_ || !bb || window_surface_ == EGL_NO_SURFACE) return;
        if (frame_ % TemporalConfig::kEveryN != 0) return;   // N=6
        if (!selfdiag_tex_) { /* glGenTextures + glTexStorage2D 64×36 RGBA8,
                                 glGenFramebuffers, una vez */ }
        GLuint rf = fbo({bb->tex, 0, 0, 0}, bb, nullptr);   // como stretch() :833
        glBindFramebuffer(GL_READ_FRAMEBUFFER, rf);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, selfdiag_fbo_);
        glDisable(GL_SCISSOR_TEST);
        glBlitFramebuffer(0, 0, bb->info.width, bb->info.height,
                          0, 0, 64, 36, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        glEnable(GL_SCISSOR_TEST);
        bound_fbo_ = ~0u;
        selfdiag_cur_.resize(64 * 36 * 4);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, selfdiag_fbo_);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);                // como read_rgba :1592
        glReadPixels(0, 0, 64, 36, GL_RGBA, GL_UNSIGNED_BYTE, selfdiag_cur_.data());
        glBindFramebuffer(GL_READ_FRAMEBUFFER, bound_fbo_ == ~0u ? 0 : bound_fbo_);
        if (auto line = selfdiag_.push(frame_, selfdiag_cur_))   // C++ puro
            std::fputs(line->c_str(), stderr);                    // SOLO anomalía
    }
```

Activación (2 variantes, elegir una; default OFF → coste cero):

- (a, recomendada) `GameActivity.java` junto a `:218-220`: exponer
  `files/selfdiag_on` como `MA_SELFDIAG` (mismo patrón `setenv`, 3 líneas). Sin
  rebuild para encender/apagar (fichero), con rebuild para retocar umbrales.
- (b) `main.cpp` junto a `--capture-frames` (`:223`): flag `--selfdiag[=N]`.
  Útil en Linux headless; en Android exige `--es args`, que ya existe (`:210-216`).

Rate-limit (en `push()`): máx 1 línea / 30 frames; `CUT` solo si la baseline previa
estaba quieta (`med < 3,0`); tras `CUT`, reset de baseline (nuevo plano — manejo
estándar de shot-boundary, si no cada frame del nuevo plano seguiría disparando).

**macOS**: `renderer_metal.mm`, `d3d9.cpp`, `ff.cpp`, `sm_msl.cpp` NO se tocan
(la cabecera es portable pero el enganche es solo-GLES; nada que evitar: cero diff
fuera de `renderer_gles.cpp` + `GameActivity.java`/`main.cpp` para el interruptor).

## 7. Función C++ pura (testeable en Linux sin GL) y test propuesto

```cpp
// host/src/gfx/selfdiag_temporal.hpp  (NUEVO; <cstdint>/<array>/<vector>/<string> ÚNICAMENTE)
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ma::gfx::selfdiag {

struct TemporalConfig {
    static constexpr int kW = 64, kH = 36, kN = kW * kH;   // 2304 px, 9216 B
    static constexpr int kEveryN = 6;      // muestrear 1 de cada 6 presents
    static constexpr int kBase = 12;       // baseline: últimos 12 pares (~4 s)
    static constexpr float kStableMean = 0.6f;   // §1.1: estables 0,10-0,23
    static constexpr float kStableP25 = 1.0f;    // estables 0,00 %; leve 0,90 %
    static constexpr float kOutlierAbs = 6.0f;   // §1.3: peor lento 3,03 → ×2
    static constexpr float kOutlierK = 6.0f;     // mean > med + 6·MAD
    static constexpr float kMadFloor = 0.5f;    // escenas quietas (mean 0,1)
    static constexpr float kP60Corr = 8.0f;      // glitch 23,57 %; corte 0 %
    static constexpr float kCompactCorr = 0.4f;  // glitch 0,58; corte 0,13
    static constexpr float kChanCollapse = 15.0f;// glitch R −35,5; giros ≤ 3,6
    static constexpr float kCianJump = 5.0f;     // glitch +10,9 pp; resto ~0
    static constexpr float kNegroJump = 10.0f;   // pantallas negras: se excluyen antes (BLACKOUT)
    static constexpr float kRetFlicker = 0.35f;  // r < 0,35 → vuelve → FLICKER
    static constexpr float kPopinArea = 15.0f;   // % pantalla para POPIN
    static constexpr float kBlackout = 10.0f;    // brillo medio: 3750 = 3,6
    static constexpr int kRateLimit = 30;        // máx 1 línea / 30 frames
};

// Máscara HUD en celdas 64×36 (§1.1). 91,3 % del thumb se conserva.
inline bool hud_masked(int x, int y) {
    if (y < 7 && x < 8) return true;                       // minimapa
    if (y < 4 && x >= 52) return true;                     // dinero/hora
    if (y >= 30 && x >= 54) return true;                   // arma/munición
    return y >= 32 && x < 9;                               // zona
}

enum class Verdict { kStable, kMotion, kCut, kFlicker, kCorruption, kPopin, kBlackout };

struct Sample {  // métricas de UN par (prev, cur); snapshot fijo, sin GL
    float mean = 0, p25 = 0, p60 = 0, compact = 0, bright = 0;
    float dR = 0, dG = 0, dB = 0, cianJump = 0, negroJump = 0;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    float areaPct = 0;   // bbox / pantalla (%)
};

inline Sample analyze(const uint8_t* prev, const uint8_t* cur);  // §1: |Δ| luminancia + canales
inline void med_mad(const float* hist, int n, float& med, float& mad);

struct TemporalProbe {
    std::vector<uint8_t> prev_;          // 9216 B fijos tras el primer push
    std::array<float, TemporalConfig::kBase> hist_{};
    int nhist_ = 0, hpos_ = 0;
    bool held_ = false;                  // par B pendiente de test de retorno
    Sample heldB_{};                     // métricas A→B
    std::vector<uint8_t> heldPrev_;      // thumb A (para A→C cuando llegue C)
    uint64_t heldFrame_ = 0;
    uint64_t lastLog_ = 0;
    // push(): devuelve la línea [GLITCH] o "" (también actualiza baseline/hold).
    // NO toca GL, NO hace I/O: la I/O la hace el llamador (fputs) — testeable puro.
    std::string push(uint64_t frame, const std::vector<uint8_t>& curRGBA);
};

}  // namespace ma::gfx::selfdiag
```

Reglas de `push()` (orden exacto, para que el test sea determinista):

1. Si `bright < kBlackout` → `kBlackout`, actualizar `prev_=cur`, sin log.
2. `s = analyze(prev, cur)`; `med/mad` de `hist_` (con `kMadFloor`).
3. Si `held_` (había un B pendiente): `sAC = analyze(heldPrev, cur)`,
   `r = sAC.mean / max(heldB.mean, 1e-3)`; si `heldB` era outlier y `r < kRetFlicker`
   → `FLICKER` (log con `f=heldFrame_`, `ret=r`); limpiar `held_`
   (haya o no flicker: C ya consumió el hold).
4. Clasificar `s` vs baseline:
   - `s.mean < kStableMean && s.p25 < kStableP25` → `STABLE`, entra en baseline.
   - outlier ≡ `s.mean > max(kOutlierAbs, med + kOutlierK*mad)`:
     - puerta color (`|dR|>15` con caída, o `cianJump>5`, o `negroJump>10`)
       + `p60>8` + `compact>0,4` → `CORRUPTION` (log inmediato, `ret=nan`;
       la muestra NO entra en baseline; armar `held_` para el retorno).
     - si no, armar `held_` (= este par es B) y NO loguear todavía
       (el veredicto llega con C: `FLICKER` si vuelve, `CUT` si persiste y la
       baseline previa estaba quieta, `POPIN` si persiste + bbox < 15 %,
       `MOTION` en otro caso). Excepción: si ya había `held_` pendiente de hace
       >1 muestra, resolverlo como `CUT`/`MOTION` antes de armar el nuevo.
   - no-outlier → `MOTION`, entra en baseline.
5. `CUT` resetea `hist_` (nuevo plano). Rate-limit: si `frame - lastLog_ < 30`,
   suprimir `CUT`/`POPIN` (nunca `CORRUPTION`/`FLICKER`).

**Test unitario propuesto** (Linux headless, sin GL, sin dispositivo; p. ej.
`host/src/gfx/selfdiag_temporal_test.cpp` con asserts o el runner que ya use el
repo — hoy no hay dir `host/tests/`, se propone crearlo o colgarlo del target de
`difftest` `host/src/difftest.cpp`):

1. `estable`: 1785 vs 1786 reducidos a 64×36 (fixture generado por §8)
   → `""` (sin log), baseline med≈0,1.
2. `corte`: baseline {0,1×12} + par 2086→2087 → `""` en el primer push (arma hold),
   + tercer frame del nuevo plano → `CUT ret≈87`.
3. `glitch`: baseline quieta + par 3900→3901 → línea `CORRUPTION` inmediata con
   `mean≈38,97 p25≈58,17 p60≈23,57 compact≈0,58 sig=Rcolapso`.
4. `flicker-sintético`: A=3900, B=3900+corrupción (inyectada), C=3900 →
   segundo push `FLICKER ret<0,35`.
5. `giro-brusco`: A=burst/31, B=burst/32 (mean≈19, p60≈11, canales neutros) →
   NO `CORRUPTION` (falla la puerta de color); como mucho `CUT`/`MOTION`.
6. `blackout`: 3750→3751 → `""` siempre.
7. `baseline-robusta`: baseline con un outlier antiguo no contamina la mediana (robustez MAD).

## 8. Falsificador barato y validación headless SIN dispositivo

Falsificador (qué dato mataría la propuesta): **cualquier par de frames
consecutivos de partida limpia con `mean > 6 + p60 > 8 % + compact > 0,4 +
colapso de un canal > 15`**. Un solo par así en `burst/` o en futuros `trigger_*`
limpios demuestra que la puerta `CORRUPTION` da falsos positivos y obliga a
recalibrar §1. Hoy: cero pares limpios cumplen las cuatro a la vez (el giro más
duro falla el color; el corte falla p60 y compacidad; el movimiento lento falla
la magnitud).

Receta de validación (Linux, solo Python+PIL, < 30 s, sin compilar nada):

```bash
python3 - <<'PY'
from PIL import Image
import numpy as np, glob
def sm(p):
    return np.asarray(Image.open(p).convert("RGB").resize((64,36), Image.BILINEAR), dtype=np.uint8)
def m(pa, pb):
    A, B = sm(pa), sm(pb)
    M = np.ones((36,64), bool); M[0:7,0:8]=M[0:4,52:64]=M[30:36,54:64]=False; M[32:36,0:9]=False
    d = np.abs(A.astype(int)-B.astype(int)).mean(2)
    s = (B.astype(int)-A.astype(int)).mean(axis=(0,1)) if False else None
    dd = (B.astype(int)-A.astype(int))
    lum = d[M]
    ys, xs = np.where((d>25)&M)
    comp = len(xs)/((xs.max()-xs.min()+1)*(ys.max()-ys.min()+1)) if len(xs) else 0
    return dict(mean=round(float(lum.mean()),2), p25=round(float((lum>25).mean()*100),2),
                p60=round(float((lum>60).mean()*100),2), compact=round(float(comp),2),
                dR=round(float(dd[:,:,0][M].mean()),1))
files = sorted(glob.glob("/tmp/macandreas-gfx-dec05/burst/*.png"))
ok = True
for i in range(len(files)-1):
    r = m(files[i], files[i+1])
    if r["mean"]>6 and r["p60"]>8 and r["compact"]>0.4 and abs(r["dR"])>15:
        print("FALSADO por", files[i], r); ok = False
print("puerta CORRUPTION intacta en burst/" if ok else "RECALIBRAR")
PY
```

Validación C++ (cuando se aplique el diff): compilar SOLO `selfdiag_temporal.hpp` +
test con `g++ -std=c++20` en Linux (sin EGL/GLES, sin APK, sin teléfono) con los
thumbs 64×36 generados por la receta (§7 casos 1–7). Criterio de aceptación:
7/7 verdes + puerta intacta en `burst/`.

Advertencias temporales que el validador debe respetar (H1/M1,
`docs/audit2/03-capture-vs-screen.md`): `capture()` corre DESPUÉS de
`eglSwapBuffers` (`present()` `:886-893`) — el PNG existe pero es del backbuffer,
no de la pantalla (pilares aparte); el trigger tiene latencia %15 (`:902`) y el
PNG `trigger_N` va con la traza del frame N−1 (off-by-one `[DRAW]`=N+1 vs
PNG=N). Por eso: **la sonda numera sus líneas con `frame_` de `present()`** (el
mismo N del nombre `trigger_{N:06}.png` en `:893`), y la validación compara
pares de PNG por contenido, jamás por igualdad de N con `[DRAW]`.

## 9. Qué discrimina entre las causas residuales (y qué NO ve)

| causa residual | firma temporal esperada | veredicto sonda |
|---|---|---|
| Parches incondicionales manifest (SilentPatch/2DFX) | cambio determinista persistente → tras K pares, nueva baseline; sin retorno | `CUT` una vez (info), luego `STABLE`. Correcto: no es flicker |
| Pop-in/LOD tardío (CdStream `pread` síncrono) | cambio compacto LOCALIZADO persistente (un edificio aparece) | `POPIN` (compacto + bbox < 15 % + sin retorno). Distingue de corrupción full-screen |
| ±1 LSB `bc_decode` vs alpha-test | shimmer ≤ 1 LSB: mean < 0,5, p25 ≈ 0 | `STABLE` (invisible). Correcto: bajo el suelo a propósito |
| Signo Y half-pixel V-01 | offset 1 px estable por cámara → lo absorbe la baseline | `MOTION` leve o `STABLE`. No falso `FLICKER` (hay retorno solo si la cámara vuelve, y entonces SÍ es flicker real: correcto loguearlo) |
| fp32 profundidad en movimiento | shimmer localizado intermitente (z-fight) | `MOTION`/`FLICKER` localizado con bbox baja (bandas 3–5): la bbox ubica la pista |
| `pow(0,0)` / binarios viejos (ya mitigados; si regresan) | blowout de color persistente full-screen | `CORRUPTION` (misma puerta que 3901). Deseable |
| `shadow=1`/`view=0` que enmascaran mundo | **ausencia estable de efecto** (falta sombra que nunca aparece) | **NO lo ve** (limitación honesta: sin referencia no hay Δ). Solo vería su parpadeo |
| Frame negro/congelado de superficie (`audit2/13`, H-01/H-02) | mean enorme + `bright<10` o `eglSwapBuffers failed` (`:1574-1577`) | `BLACKOUT` suprimido + ya existe `[GLES] eglSwapBuffers failed`: correlacionar por N, no duplicar |

## 10. Cierre: la propuesta más barata que AÚN discrimina

**Una sola puerta inmediata + un test de retorno diferido, nada más:**

- Muestreo 1/6, thumb 64×36, 9 KB, ~1,5 KB/frame amortizado, ~30 KB fijos,
  0 líneas cuando limpio, 0 diff fuera de `renderer_gles.cpp` (+3 líneas de
  interruptor), macOS intacto, C++ puro testeable sin GL.
- `CORRUPTION` inmediata si y solo si (mean > 6 ∧ > med+6·MAD) ∧ p60 > 8 % ∧
  compact > 0,4 ∧ (colapso de canal > 15 ∨ cian +5 pp ∨ negro +10 pp):
  el glitch 3901 la dispara (38,97 / 23,57 % / 0,58 / R −35,5 + cian +10,9);
  el corte no (p60 = 0, compact 0,13, sin color); el giro más brusco no
  (canales neutros); el movimiento lento no (mean ≤ 3,03).
- `FLICKER` diferido si el par outlier VUELVE (r < 0,35 con la muestra C):
  separa parpadeo de 1 frame de cortes y deriva continua (r = 87 y r = 0,78
  medidos, §1.3).
- Todo lo demás (`CUT`/`POPIN` con rate-limit, `MOTION`/`STABLE`/`BLACKOUT`
  silenciosos) existe solo para NO confundir movimiento legítimo de CJ/tráfico
  con un glitch — que es exactamente lo que exige la baseline rodante
  (mediana/MAD de 12 pares) frente a un umbral fijo.

Si el presupuesto solo da para TRES líneas de lógica: la puerta `CORRUPTION`
del punto anterior, evaluada en el mismo `present()` (`:881-896`) con N = 6.
Detecta el único glitch real calibrado (3900→3901) con cero falsos positivos
medidos en 6 frames limpios + 35 pares de `burst/` + 4 pares `internal/`, a
cambio de no nombrar la causa — que es trabajo de la sonda causal hermana
(`agent-causal.md`), no de esta.
