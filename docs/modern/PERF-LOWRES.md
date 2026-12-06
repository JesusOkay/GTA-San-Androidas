# PERF-LOWRES — Por qué el upscale a baja resolución no sube los fps (V2244)

Fecha: 2026-12-06. Ámbito: host D3D9/upscale + backends Vulkan/GLES, Adreno 619
(Turnip), todos los logs con `--set silentpatch.frame_limit=60`.
Etiquetas de honestidad: **VERIFICADO-EN-CÓDIGO** = leído en file:línea del
checkout compartido `/home/jesus/.src/MacAndreas` (solo lectura);
**MEDIDO-EN-LOG** = número extraído de `/tmp/opencode/evidence/*.log`;
**INFERIDO** = razonado, pendiente de check en dispositivo.

## 0. Veredicto (causa raíz única)

**No hay un coste fijo del camino de upscale que cape los fps a 31-45.
Los fps los fija la escena (draws/frame, juego CPU-bound, ~30 µs/draw),
idénticos con y sin upscale; las ventanas tardías comparan fases de juego
distintas.** La prueba que falsifica la hipótesis del "techo del upscale":

- **MEDIDO-EN-LOG** `ups2-vulkan-bicubic-0.5.log` (contaminado: el filtro real
  es `sgsr1`, mundo 400x180 → 800x360, upscale ACTIVO todo el run) hace el arco
  completo **con upscale**: 57.0 → 60.0 → 53.8 → 46.5 → **33.7** (fase pesada,
  934 draws/frame) → 52.2 → **59.8 → 60.0** (fase ligera, 13-22 draws/frame).
  El upscale también llega a 60 cuando la escena se aligera.
- **MEDIDO-EN-LOG** Sin upscale también se cae: `res-s1a.log` (0 líneas
  `[UPSCALE]`) marca 27.8–35.6 fps a 662–1049 draws/frame; `res-x3.log` marca
  30.0 fps a 85 draws/frame; `ups-vulkan-native-1.0.log` marca 30.0 fps.
- **MEDIDO-EN-LOG** Misma escena, mismo fps: menú inicial
  nativo-1.0 60.7 fps (607 frames, 3526 draws) vs bilinear-0.5 60.0 fps
  (600 frames, 3582 draws). Sobrecoste del upscale en menú ≈ 0.
- **MEDIDO-EN-LOG** Curva draws/frame → fps idéntica en todos los runs
  (nativo, bilinear, bicubic, fsr1, sgsr1, GLES, Vulkan):

| draws/frame | fps observado | ejemplos |
|---|---|---|
| 5–50 | 44–71 (cap 60 por limiter) | native-1.0 60.7@~6; bilinear menú 60.0@~6; sgsr1-recuperado 60.0@13–22 |
| 85–190 | 30–52 | res-x3 30.0@85; sgsr1 52.2@189 |
| 350–1050 | 28–46 | native 32.8@841; bilinear 34.6@805; fsr1-0.5 35.7@889; sgsr1 32.9@1034 |

  Ningún filtro/escala se desmarca dentro de su banda de draws/frame:
  el coste del shader de upscale es ruido frente a ~30 µs/draw de CPU
  (juego + driver). Esto confirma `docs/modern/05-temporal-upscalers.md` §1.1:
  juego CPU-bound, el upscale no puede subir fps por sí solo.
- **MEDIDO-EN-LOG** La divergencia tardía es fase, no techo: a igual nº de
  presents (~3600) el nativo acumula 465k draws totales (ya en gameplay de
  9–14 draws/frame a 60 fps) mientras bilinear-0.5 acumula 1.45M (sigue en
  cutscene de 600–700 draws/frame a 40–45 fps). Mismas `--keys` en tiempo de
  pared + distinto fps medio ⇒ las teclas caen en frames distintos y los
  estados de juego divergen (precedente: la contaminación del bicubic por
  ciclado de menú). Comparar ventanas 60–90 s entre runs compara escenas
  distintas. El A/B válido es **a igual `frame N` de D3D9**, no a igual
  segundo de pared (§6).

Consecuencia para el usuario: "bajar la resolución no ayuda" porque los
píxeles no son el cuello (el nativo 2400x1080 llega a 60 en escena ligera);
el cuello es CPU por draw-call. Ningún valor de `upscale.scale` puede mover
esa curva. **INFERIDO**.

## 1. Respuestas a las 5 preguntas (con file:línea del checkout compartido)

**Q1. ¿Cuántas veces por frame se ejecuta upscale_now() / un blit a pantalla
completa? ¿Desde GetRenderTargetData en cada lectura? ¿Cuántas lecturas hace
el juego por frame?**

- **VERIFICADO-EN-CÓDIGO** `upscale_now()` corre **1 + R veces por frame de
  mundo**, donde R = nº de lecturas del backbuffer en fase mundo:
  1× en `finish_world()` (`host/src/gfx/d3d9.cpp:2464-2469`: `should_finish`
  → `upscale_now`), sea por el split HUD (`note_draw`,
  `host/src/gfx/d3d9.cpp:2493-2503`) o por el fallback de `dev_present`
  (`host/src/gfx/d3d9.cpp:1868-1886`, llama a `finish_world` en `:1879`
  solo si `split.world()` sigue abierto), **más 1× por cada
  `dev_get_render_target_data`/`dev_get_front_buffer_data` sobre el backbuffer
  en fase mundo** (`host/src/gfx/d3d9.cpp:2168-2190`, llamada en `:2182`;
  front-buffer en `:2192`). Sin guarda de "una vez por frame".
- **VERIFICADO-EN-CÓDIGO** `ensure_low()` NO recrea por frame: early-return si
  tamaño coincide (`host/src/gfx/d3d9.cpp:2402-2424`, check en `:2409`).
  Los logs lo confirman: ≤1 línea `[UPSCALE]` por run (1 con upscale
  activo, 0 en nativo/inactivo)
  (**MEDIDO-EN-LOG**, `grep -c UPSCALE` en cada ups2-*).
- R (lecturas/frame del juego): **INFERIDO, no medible en los logs actuales**
  — no existe contador ni traza de `GetRenderTargetData`/`LockRect`. El juego
  base apenas lee el backbuffer a CPU por frame (postfx van por `StretchRect`
  GPU→GPU, remapeado a low-res sin upscale en
  `host/src/gfx/d3d9.cpp:2203-2245`), pero `surf_lock_rect` hace `read_back`
  en cada lock de render-target (`host/src/gfx/d3d9.cpp:~870`) y cada
  `read_back` en Vulkan es `flush_for_transfer()` = `submit_frame(true)`
  (`host/src/gfx/vk/renderer_vulkan.cpp:1686-1694`) + submit+wait inmediato
  (`:3686-3760`, espera en `:3739` con timeout de 5 s en
  `immediate_end`, `:1625-1646`); en GLES es `glReadPixels` bloqueante
  (`host/src/gfx/renderer_gles.cpp:1307`, vía `read_rgba` en `:2277`).
  **Cada lectura redundante = 1 blit/shader fullscreen + 1–2 drenados
  CPU-GPU, coste fijo independiente de la escala.** Ese es el único mecanismo
  verificado en código con la firma del síntoma ("bajar resolución no ayuda").
  El fix del §4 lo acota a ≤1 refresh por tanda de draws.

**Q2. ¿Doble coste finish_world en split + present? ¿Recreación de targets?**

- **VERIFICADO-EN-CÓDIGO** No hay doble upscale en frames con split: tras el
  split `world()==false, hud()==true`; el fallback de present exige
  `split.world()` (`:1879`), así que no re-dispara. `should_finish =
  world||hud` (`host/src/gfx/post.hpp:118`) cubre ambas ramas sin solape.
  **Descartado como coste doble.**
- **VERIFICADO-EN-CÓDIGO** Sin recreación por frame (`:2409`). **Descartado.**

**Q3. ¿Sincronización CPU-GPU (read_back, glFinish, vkQueueWaitIdle,
transiciones por blit)?**

- **VERIFICADO-EN-CÓDIGO** Sí existen, pero solo pican si hay lecturas:
  Vulkan `read_back` `:3686` (doble espera: `:1688` + `:3739`); `stretch`
  `:3581` hace `end_pass + ensure_frame + 4 transiciones + vkCmdBlitImage`
  (barato en CPU, 1 blit GPU); `present_to_swapchain` `:4367` no espera salvo
  recreación de swapchain (`vkQueueWaitIdle` solo en resize,
  **sin líneas de espera en ningún log**). GLES `glFinish` solo en el
  slow-path del ring (`host/src/gfx/renderer_gles.cpp:1750`), no por frame.
  Sin lecturas/frame, el extra por frame del upscale en Vulkan es 1 blit +
  1 ruptura de render-pass (coste GPU proporcional a la salida, no fijo CPU).
  En la banda pesada ese extra es indistinguible del ruido (§0, tabla).

**Q4. ¿Limiter / energy / clamp de 30 cuando el upscale está activo?**

- **VERIFICADO-EN-CÓDIGO** No discrimina: `frame_pacing`
  (`host/src/native/silentpatch.cpp:1172-1248`) calcula el mismo
  `effective=60` en todos los runs (todas las líneas `[SP] frame limiter:
  effective 60 fps`); `pace_frame` (`:1135`) duerme solo si sobra tiempo —
  a 35 fps nunca duerme. Los `clamp to 30 fps (letterbox/cutscene)` aparecen
  en TODOS los ups2-* incluido el nativo (**MEDIDO-EN-LOG**), y el
  `clamp to 60 fps (energy cap)` usa `effective_fps_cap()`
  (`host/src/platform/energy_policy.cpp:101-103`: 60 salvo derate térmico a
  30) también en todos. El nativo llega a 60 porque su escena ligera cabe en
  16.7 ms; el upscale no porque su escena pesada no cabe — con o sin upscale.
  **Limiter/energy descartados como causa diferencial.**

**Q5. ¿Lado HOST o lado GPU? Ranking por impacto.**

Ver tabla §2. Resumen: (1) confound de fase + CPU-bound por draw (explica el
100 % de la brecha tardía observada); (2) refresh+sincronía por lectura
redundante (único coste fijo verificado, acotado por el fix); resto,
descartado con evidencia.

## 2. Tabla causa / evidencia / impacto / descartada

| # | Causa candidata | Evidencia (file:línea o log) | Impacto estimado | ¿Descartada? |
|---|---|---|---|---|
| A | Comparación entre fases distintas (confound): nativo en gameplay ligero vs upscale aún en cutscene | **MEDIDO-EN-LOG**: sgsr1-activo recupera 60.0@4236; sin-upscale res-s1a cae a 27.8; a ~3600 presents 465k vs 1.45M draws totales; curva draws→fps común §0 | Explica toda la brecha tardía 60 vs 31–45 | No: **causa raíz del reporte** (metodología, no código) |
| B | Cuello CPU por draw-call (juego+driver), no píxeles | **MEDIDO-EN-LOG** tabla §0 (~30 µs/draw en todas las bandas); **VERIFICADO** doc 05 §1.1 CPU-bound | Dominante en escenas pesadas; inmune a `scale` | No: física del fenómeno |
| C | `upscale_now` por cada `GetRenderTargetData` + doble sync en `read_back` | **VERIFICADO-EN-CÓDIGO** d3d9.cpp:2182, :2192; vk/renderer_vulkan.cpp:1686-1694, :3739; renderer_gles.cpp:1307 | Fijo, indep. de la escala; 0 si R=0, hasta ms si R≥1/frame | No: **acotado por el fix §4**; magnitud real pendiente de medir (§6 A/B-2) |
| D | Doble `finish_world` (split + present) | **VERIFICADO** d3d9.cpp:1879 (exige `world()`), post.hpp:118 | 0 | **Sí** |
| E | `ensure_low`/`destroy_low` por frame | **VERIFICADO** d3d9.cpp:2409; **MEDIDO** 1 línea `[UPSCALE]`/run | 0 | **Sí** |
| F | Frame limiter / energy / clamp-30 | **VERIFICADO** silentpatch.cpp:1172-1248; energy_policy.cpp:101-103; **MEDIDO** clamps idénticos en nativo y upscale | 0 diferencial | **Sí** |
| G | Present a swapchain (blit carta) | **VERIFICADO** vk:4372+ / gles show :2208; **MEDIDO** res-s0 (800x360→2400x1080 sin upscale) a 57.5–60.0 | 0 diferencial | **Sí** |
| H | `read_config()` por `dev_clear` (mod_settings lookups) | **VERIFICADO** d3d9.cpp:dev_clear re-lee config cada Clear | µs/frame, 3 órdenes bajo lo observado | **Sí** (higiene, no fix) |
| I | Pipelines extra por viewport low-res | **MEDIDO** 243 vs 182 pipelines finales, pero creciendo aún al final del run (escena aún evolucionando) | Ruido / confound de A | **Sí** como causa; es síntoma de A |

## 3. Fix mínimo (en este worktree, sin commits)

**Cambio**: coalescer de refrescos en lecturas del backbuffer durante la fase
mundo — el primer read tras abrir la fase o tras nuevos draws refresca
(`upscale_now`), los reads consecutivos sin draws intermedios reutilizan el
nativo ya refrescado. Semántica de píxeles idéntica; solo se eliminan
blits/syncs redundantes.

- `host/src/gfx/post.hpp`: nueva clase pura `ReadCoalescer`
  (`on_world_open/on_world_draw/on_world_closed/need_refresh`).
- `host/src/gfx/d3d9.cpp`: campo `ReadCoalescer reads` en
  `upscale_host::State`; `note_draw` marca dirty; `dev_clear` (apertura)
  arma; `finish_world` y `dev_present` (cierre) limpian;
  `dev_get_render_target_data` solo refresca si `need_refresh()`.
- `tests/gfx/test_upscale.cpp`: `test_read_coalescer_skips_redundant_refresh`
  (falla sin el fix — `ReadCoalescer` no existe — y pasa con él).

Evidencia: `g++ -std=c++23 -I tests -I host/src tests/gfx/test_upscale.cpp
host/src/gfx/post.cpp` → sin fix error `ReadCoalescer no declarado`;
con fix `test_upscale: all checks passed` (exit 0). El TU completo
`d3d9.cpp` no se puede compilar en Linux (requiere remill/guest); el cambio
usa solo nombres declarados en `post.hpp` (include ya existente, línea 10) y
objetos ya en ámbito — pendiente build Android en CI del orquestador.

**Alcance honesto**: si R=0 (ninguna lectura/frame en gameplay normal), este
fix no mueve el fps — y eso mismo es informativo: confirmaría que C no
contribuye y que A+B lo explican todo. Si R≥1 (postfx con LockRect,
capturas), elimina el coste fijo redundante.

## 4. Conflicto de archivos con el otro agente — AVISO DE INTEGRACIÓN

El otro agente (TEMPORAL+SGSR2) está editando en el checkout compartido
exactamente los archivos de este fix: `host/src/gfx/d3d9.cpp`,
`host/src/gfx/post.hpp`/`post.cpp`, `host/src/gfx/renderer_gles.cpp`,
`host/src/gfx/vk/renderer_vulkan.cpp` (el compartido ya contiene
`note_clear_temporal/jitter/SGSR2` que este worktree base `2479a7d` no tiene;
offsets ≈ +40 líneas en d3d9.cpp). **NO auto-mergear**: el diff de este
worktree (`git diff`, 6 inserciones + 1 modificación en d3d9.cpp, +23 en
post.hpp, +29 en test) debe integrarlo el orquestador a mano sobre el árbol
del otro agente cuando entregue (precedente FX-TELE). El parche equivalente
para el árbol compartido: añadir `ReadCoalescer reads;` a `State`
(compartido: tras `SplitDetector split;`, ~línea 1200), llamar
`on_world_draw()` en `note_draw` (~línea 2501), `on_world_open()` en
`dev_clear` tras `note_clear(true,true)` (~línea 2670),
`on_world_closed()` en `finish_world` tras `upscale_now` (~línea 2469) y en
`dev_present` junto a `reset_frame()` (~línea 1883), y guardar
`upscale_now` en `dev_get_render_target_data` (~línea 2182) tras
`need_refresh()`. La clase `ReadCoalescer` va en `post.hpp` tras
`SplitDetector` (compartido ~línea 112).

## 5. Comandos A/B para el orquestador (con móvil, sin adivinar cifras)

Precondición: mismo `--keys` y misma duración en A y B; comparar **a igual
`frame N` de D3D9** (líneas `[D3D9] frame N:`), no a igual segundo.

**A/B-1 — el fix (lecturas coalescadas).** Dos builds idénticas salvo el §3.
```bash
adb shell am force-stop com.sanandroidas.game
# A (base): upscale.mode=bilinear upscale.scale=0.5 ; B (fix): igual + parche §3
--set silentpatch.frame_limit=60 --set upscale.mode=bilinear --set upscale.scale=0.5
# esperar 90 s, pull logcat
```
Grep y métrica:
```bash
grep -E "\[vulkan\]|\[D3D9\] frame|\[UPSCALE\]|\[SP\] frame limiter" log.txt
```
- Métrica primaria: fps sostenido en la ventana de **igual frame**
  (p. ej. frames 3000–3600 en ambos logs) + draws/frame del intervalo
  `(d2-d1)/(f2-f1)` — deben coincidir entre A y B si R=0 (fix neutro,
  confirma A+B), o B ≥ A si R≥1.
- `errors=` debe seguir `0`; 1 sola línea `[UPSCALE]` (sin recreaciones).
- Capturas: 0 obligatorias; como máximo 1 por rama del mismo frame
  (pausar con la misma key y `screencap`) solo si hay diferencia visual.

**A/B-2 — decidir si C contribuye (sin cambiar código).**
```bash
MA_UPSCALE_DIAG=1 <mismo --set de A/B-1>   # una línea diag por Clear/transición
grep -c "diag" log.txt                      # nº de Clears con upscale
```
Si el juego leyera el backbuffer por frame verías el coste en fps al
comparar `upscale.mode=native` (inactivo, misma escena) vs `bilinear` **en
la misma banda de draws/frame** (p. ej. 300–500 d/f). Si ambas escalas
(0.5 vs 0.25) dan el mismo fps en la misma banda → confirma B (cuello CPU,
no píxeles). 1–2 capturas como máximo, mismo frame.

**A/B-3 — cierre de la paradoja (sin código).** Repetir el run sgsr1-0.5
(world 400x180, salida 800x360) 120 s en vez de 90 s y comprobar que, al
aligerarse la escena (draws/frame < 50), el fps vuelve a ~60 con upscale
activo — replica lo ya medido en `ups2-vulkan-bicubic-0.5.log`
(59.8–60.0 fps @3635–4236). Grep: `[vulkan]` + `[D3D9] frame 3600/4200`
(draws totales estancados ⇒ escena ligera).
