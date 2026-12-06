# PERF-DRAW — DESCARTADO tras A/B en V2244 (2026-12-07)

El dedup de uniform blocks se integró y se midió en el móvil: baseline 40.7 fps de media vs 37.9 fps con el fix, sin mejora sostenida (y con fases de distinto d/frame). 150 -> 108 ns/draw en Linux son ~42 ns de un presupuesto de ~30 us/draw (0.14%): no puede mover los fps. Se revertió para no cargar con un cambio sin beneficio y con riesgo de corrupción silenciosa de uniformes. El análisis de dónde está el coste sigue siendo válido y se conserva abajo.

---

# PERF-DRAW: coste CPU por draw en el host (cuello de botella 30–40 fps)

Objetivo del orquestador: el vivo V2244 (Adreno 619, Vulkan/Turnip) se queda en
30–40 fps con 600–900 draws/frame aunque se baje la resolución. La curva
draws/frame → fps es idéntica en todos los modos de upscale: el juego es
CPU-bound por draw-call del HOST, no por píxeles.

Etiquetas de evidencia: VERIFICADO-EN-CÓDIGO (leído en este worktree),
MEDIDO-EN-LOG (logs de `/tmp/opencode/evidence/`), MEDIDO-EN-LINUX (micro-bench
ejecutado en este entorno), INFERIDO (razonamiento explícito, no medido).

## 1. La curva medida (MEDIDO-EN-LOG, `final-native-1.0.log`)

D3D9 emite draws acumulados cada 600 frames; Vulkan emite fps con draws
acumulados. Ventanas comparables (mismo d/frame dentro de cada ventana):

| ventana D3D9 | draws/frame | fps Vulkan en la misma zona |
|---|---|---|
| f1–600: 3315/600 ≈ 5.6 | ≈ 5.6 | 59.2 (l.706) |
| f1200–1800: (529779−67699)/600 ≈ 770 | ≈ 770 | 32.7 → 32.3 (l.975, l.979) |
| f2400–3000: (1358940−927665)/600 ≈ 719 | ≈ 719 | 40.1 → 38.8 (l.988, l.989) |
| f3000–3600: (1749480−1358940)/600 ≈ 651 | ≈ 651 | 38.6 (l.992) |

Lectura: con <50 draws/frame el frame llega al cap de 60; con 600–900
draws/frame cuesta ~25–30 ms → 30–40 fps. Pendiente ≈ 30 µs por draw de CPU
del host. Modos bilinear-0.5 / SGSR2-0.5 repiten la misma curva
(`final-bilinear-0.5.log`, `final-sgsr2-0.5.log`): los píxeles no mandan.

## 2. Dónde se va la CPU por draw (VERIFICADO-EN-CÓDIGO)

Por cada `dev_draw_*` el host hace, en orden:

| # | causa | file:línea | coste estimado | riesgo si se toca |
|---|---|---|---|---|
| 1 | `prepare_draw`: `build_pipeline_key` + `build_uniforms` + 8–12× `com_get` + `sampler_desc`×8 + copias de `DrawCall` (~2.8 KB) | `host/src/gfx/d3d9.cpp:1232-1336`, `host/src/gfx/ff.cpp:312`, `host/src/gfx/ff.cpp:470` | MEDIDO-EN-LINUX: key 40 ns + uniforms 65 ns + hash 39 ns + map-hit 163 ns por draw (x86, §5). En el móvil, single-digit µs como mucho | Bajo (puro host), pero el estado casi siempre cambia por draw (world matrix) y no hay hit que reutilizar a este nivel |
| 2 | `write_uniforms`: copia los 4 bloques (~10160 B) al ring en CADA draw, sin dedup | `host/src/gfx/vk/renderer_vulkan.cpp:2643` (antes del fix) | MEDIDO-EN-LINUX: 14.5% de bytes tras el fix (§5); en el móvil ahorra ~8.5 KB de stores + presión del ring por draw | Mínimo tras el fix (byte-idéntico, §3) |
| 3 | `draw_pipeline`: `baked_key` + hash FNV de ~350 B + `unordered_map::find` por draw (casi siempre hit: solo 173 pipelines en toda la corrida, l.994) | `host/src/gfx/vk/renderer_vulkan.cpp:2391`, `:2409` | MEDIDO-EN-LINUX: 163 ns hit vs 4 ns memcmp (§5). Pequeño | Mínimo (memcmp + mismo handle) |
| 4 | `bind_textures` (push path, el del 619): 8× `sampler_for` (hash+find c/u) + `vkCmdPushDescriptorSetKHR` por draw, aunque las texturas no cambien | `host/src/gfx/vk/renderer_vulkan.cpp:2674`, `:2316` | INFERIDO: el mayor trozo driver por draw (varias llamadas Turnip + validación de 8 pares imagen/sampler) | Medio (vida del set, layouts aux, compatibilidad de pipeline) |
| 5 | `apply_viewport_scissor`: ~7 `vkCmdSet*` incondicionales por draw | `host/src/gfx/vk/renderer_vulkan.cpp:2719` | INFERIDO: ~1 µs-ish en little core | Bajo (comparar y saltar), pero disperso en ~20 líneas |
| 6 | `note_draw` + `SplitDetector`: 2–3 ramas cuando el upscale está inactivo | `host/src/gfx/d3d9.cpp:1278`, `host/src/gfx/post.cpp:112-135` | Despreciable (ns) | Nulo |
| 7 | `com_get` por textura/stream: `find()` sin mutex (solo atomic loads + `typeid`), `add_ref/release` sí lockean pero no van por draw | `host/src/win32/com.cpp:196-208`, `host/src/win32/com_object.hpp:33-40` | Despreciable por lookup | Nulo (no tocar) |
| 8 | Heap por draw en steady-state: NINGUNO (vectores `rebased`/`widened` reutilizados, `expanded` solo en fans, nodos de mapa solo en miss, pool overflow solo en path no-push) | `host/src/gfx/d3d9.cpp:1405-1424`, `host/src/gfx/vk/renderer_vulkan.cpp:3178` | Cero tras warmup | Nulo |

Conclusión del análisis: ningún ítem puro-CPU medido en Linux (§5) explica
los 30 µs; el resto vive en llamadas al driver Turnip por draw (ítems 4–5),
más el dispatch de cada llamada del guest (fuera del alcance host: cada draw y
cada `Set*` intermedio es una llamada guest→host; reducirlas cambiaría el
número de draws y está prohibido). Por eso la palanca host con mejor cociente
es eliminar trabajo DRIVER redundante por draw, no micro-optimizar los ns.

## 3. Optimización elegida: dedup de uniform blocks en Vulkan (único cambio)

`VulkanRenderer::write_uniforms` reescribía los 4 bloques en cada draw. El
propio código lo marcaba como deuda (`renderer_vulkan.cpp:21`, shortcut
invitando a portar el `BoundUniforms` de GLES). El GLES ya lo hace en
`host/src/gfx/renderer_gles.cpp:1617-1629` con contrato lap-guard; este cambio
lo porta al backend que usa el teléfono.

Diff (`host/src/gfx/vk/renderer_vulkan.cpp`, +33/−4):

- Miembros `BoundBlock{lap, offset, data} bound_uniforms_[4]` junto a
  `last_pipeline_` (l.461-466).
- En `write_uniforms` (l.2643): si `lap` del ring no cambió y los bytes son
  idénticos a lo ligado, se reutiliza el offset y se salta `ring_write`;
  si no, se escribe y se actualiza la caché (igual que GLES).

Por qué es la de mejor cociente (impacto/riesgo):

- Impacto: los draws de mundo fixed-function siempre aciertan en los bloques
  1/3 (ceros constantes) y casi siempre en el 2 (fragment uniforms); solo el
  bloque 0 (world matrix por objeto) se reescribe. MEDIDO-EN-LINUX: 14.5% de
  los bytes (§5). Además baja la presión del ring de 32 MB (~8 MB/frame →
  ~1.5 MB/frame), que es lo que empuja wraps y esperas de fences en
  `ring_write` (`renderer_vulkan.cpp:978-1007`).
- Riesgo ~0 para el look: solo se reutilizan bytes idénticos; el guard de lap
  cubre el wrap (el bump allocator no sobrescribe regiones vivas dentro de un
  lap, igual que en GLES); el bind del set-0 con los offsets sigue haciéndose
  cada draw (`draw`, l.3094+). Sin cambios de draws, píxeles, LOD, distancias,
  vegetación ni frame_limit.
- Coste steady-state cero en heap: los 4 vectores se dimensionan una vez.

## 4. Descartadas (con evidencia)

- **Threading render_thread=true**: A/B ya hecha por el orquestador
  (`perf-rt-on.log` 35.1 fps vs `perf-rt-off.log` 42.7 fps en la fase pesada).
  No se repropuso.
- **Bajar resolución / upscale 0.5**: misma curva d/frame→fps en
  `final-bilinear-0.5.log` y `final-sgsr2-0.5.log`; `ups2-vulkan-bicubic-0.5.log`
  pasa de 33.7 fps @~900 d/frame a 60 fps @13–22 d/frame. No es GPU.
- **ReadCoalescer** (`host/src/gfx/post.hpp:103`, `d3d9.cpp:1278`): unas ramas
  por draw cuando el upscale está inactivo; neutro, no es la palanca.
- **Pipeline fast-path** (memcmp de `PipeKey` antes del hash+find,
  `renderer_vulkan.cpp:2391-2422`): riesgo mínimo y 10 líneas, pero
  MEDIDO-EN-LINUX solo ahorra ~160 ns/draw (hit 163 ns → memcmp 4 ns).
  Segunda de la lista; no mueve la curva sola. Si el A/B del §6 muestra que el
  driver sigue dominando, es el siguiente paso junto con…
- **Descriptor-reuse en `bind_textures`** (`:2674`): probablemente el mayor
  trozo driver restante (ítem 4), pero riesgo MEDIO (vida del set tras
  `vkResetDescriptorPool` en `ensure_frame:1539`, layouts aux vs game,
  compatibilidad tras cambio de pipeline) y NO medible en Linux sin GPU.
  Se deja fuera a propósito: sin A/B en dispositivo no se puede validar que no
  rompe el look.
- **Dedup de estado dinámico** (`apply_viewport_scissor`, `:2719`): mismo
  motivo (driver-only, ~20 líneas dispersas, ganancia menor que la de
  descriptores).

## 5. Prueba Linux + números REALES (ejecutados aquí, no extrapolados)

`tests/gfx/test_draw_cache.cpp` (nuevo, registrado como `host.draw_cache` en
`tests/CMakeLists.txt`): frame sintético de 800 draws (700 mundo con solo la
world matrix cambiando + 100 HUD idénticos) con bytes REALES de
`build_uniforms()` y tamaños REALES de `renderer.hpp`. Misma imagen binaria,
dos piernas: copia-siempre (código anterior) vs memcmp-first con lap-guard
(código nuevo). Compilado y ejecutado con
`g++ -O2 -std=c++23` contra `ff.cpp`/`sm.cpp`/`sm_msl.cpp`:

```text
[draw_cache] best-of-5 baseline=~150 ns/draw dedup=~108 ns/draw (sink=1084702)
[draw_cache] baseline=2438400000 bytes dedup=352530480 bytes (14.5% of baseline)
test_draw_cache: all checks passed
```

Asserts: mismo stream de bytes en ambas piernas (hash igual), rewrite total
tras wrap simulado (lap bump → offsets avanzan), `dedup_bytes < baseline/4` y
`dedup_ns < baseline_ns`. Si la optimización se revierte o regresa, el test
falla. El TU del backend (`renderer_vulkan.cpp`) pasa `g++ -fsyntax-only`.
`ctest` completo del proyecto no se ejecutó aquí (requiere LLVM/gamefiles);
el orquestador lo corre en su entorno.

Honestidad: esto prueba mecanismo + dirección en CPU host, NO magnitud en el
móvil. Los ~30 µs/draw del V2244 viven mayormente en el driver Turnip; la
magnitud real solo la da el A/B del §6.

## 6. Comando A/B exacto para el orquestador (V2244)

Misma corrida en ambas ramas, mismos `--set` y `--keys` que
`final-native-1.0.log` (frame_limit=60, resolución 2400x1080 nativa,
`--keys 600:return,900:return,1200:return,2000:space,2100:return,2300:space,2400:return,2600:space,2700:return,2900:w+,3300:w-`).
Sin otras capturas: 1–2 screenshots como máximo.

```sh
# Rama base (este worktree con el fix revertido) y rama fix (este worktree):
--game ... --resolution 2400x1080 --set silentpatch.frame_limit=60 \
  --set ... (idénticos al final-native-1.0.log) \
  --keys 600:return,900:return,1200:return,2000:space,2100:return,2300:space,2400:return,2600:space,2700:return,2900:w+,3300:w-
```

Métrica (ventana comparable, MISMO d/frame ±10%):

```sh
grep -E "D3D9] frame (1800|2400|3000|3600)" run.log   # draws acumulados -> d/frame = diff/600
grep -E "vulkan] [0-9.]+ fps" run.log                # fps sostenido + errors=
```

Comparar el fps sostenido en la ventana f1800–f3600 (~650–770 d/frame)
exigiendo `errors=0` en ambas. Criterio de éxito: mismo d/frame, fps_fix >
fps_base de forma sostenida (no un pico), `errors=0`, y look idéntico en las
1–2 capturas (HUD, carretera, edificios). Si no hay mejora sostenida, decirlo
y pasar al siguiente candidato del §4 (pipeline fast-path + descriptor-reuse
como un solo A/B posterior, nunca juntos con este para no mezclar efectos).

## 7. Si el coste resultara estar en el GUEST

Si el A/B no mueve la aguja, el resto del coste por draw está en el dispatch
de cada llamada guest→host + `Set*` intermedios (cada draw del juego emite
varias llamadas; `dispatch.cpp:35-70` usa tabla propia, pero cada llamada
sigue costando el cruce del intérprete) y en validación Turnip por
`vkCmd*`, no en memcpy del host. La alternativa honesta sin tocar el look por
defecto: exponer el número de draws vía los settings YA existentes
(presets de distancia/detalle: `project2dfx.*`, `graphics.preset`) como opción
del usuario — el look por defecto queda intacto y quien quiera 60 fps en el
móvil baja draws a cambio de distancia, con su consentimiento. Eso sí movería
la curva (menos draws → menos CPU), pero es decisión de producto, no de este
diff.
