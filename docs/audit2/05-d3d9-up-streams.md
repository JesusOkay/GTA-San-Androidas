# Tercer ángulo: `reset_stream_zero` en cada `Draw*UP` — veredicto empírico con `round2-gameplay.log`

Fecha: 2026-12-05. Rol: subagente de investigación (tercer ángulo de `d3d9.cpp:1400-1405`).
Repo: `/home/jesus/.src/MacAndreas` (port MacAndreas → Android ARM64, todo sin commit).

Restricciones respetadas: NO se ha editado ningún archivo existente, no se ha usado `adb`,
no se ha reconstruido nada, no se ha instalado nada. Solo lectura (`read`, `grep` con timeout,
`git log -S`, `wc`) más `mkdir -p docs/audit2/` y este archivo NUEVO. No se ha delegado nada.

Lecturas previas obligatorias (no se repiten): `docs/shadow-glitch.md` (§1a: volúmenes stencil
viajan por `DrawPrimitiveUP`/`DrawIndexedPrimitiveUP` al `vertex_ring_`),
`docs/audit/04-d3d9-layer.md` §F1 (mecanismo del clobber, confianza ALTA), `docs/gles-vs-metal.md`,
`docs/d3d9-shared-audit.md`, `docs/audit/05-rings.md`, `docs/audit/17-depth-stencil.md`.

Posición de este informe respecto a F1: F1 describe el MECANISMO y propone el falsificador por
`grep` (§F1 "Falsificador barato"). Este informe EJECUTA ese falsificador sobre la evidencia
real más reciente (`/tmp/opencode/round2-gameplay.log`, 8763 líneas, partida real) y cuantifica
con `[DRAW] fN` si hay draws UP seguidos de draws residentes sin re-enlazar, qué mensaje
emitiría el renderer (o su ausencia), y el diff mínimo que NO rompa macOS. Conclusión
anticipada: **peligro LATENTE pero NO disparado en esta corrida — no es la causa de los
glitches restantes; el `[DRAW]` actual ni siquiera puede ver un UP**.

---

## 1. Mecánica exacta (citas, sin re-análisis)

- `reset_stream_zero`: `host/src/gfx/d3d9.cpp:1400-1405` — `rebind(streams[0].buffer, 0)`
  (`rebind` en `:409-417`: `add_ref(new)` + `release(old)`), `offset=stride=0`,
  `rebind(indices, 0)`. El binding del invitado se pierde para siempre.
- Llamadas incondicionales: `:1412` (en `dev_draw_primitive_up`, `:1407-1433`) y `:1442`
  (en `dev_draw_indexed_primitive_up`, `:1435-1474`).
- El path UP **nunca consulta** `d.streams[0]`/`d.indices`: construye `strides` local
  (`:1419-1420`, `:1457-1458`, solo `[0]=stride`) y `call.streams[0]` con el puntero del
  invitado (`:1425-1428`, `:1462-1466`). El reset, por tanto, solo puede dañar al draw
  residente SIGUIENTE, nunca al UP en curso.
- D3D9 real (PC 1.0 US / vanilla y macOS): `Draw*UP` usa memoria de usuario y **NO altera**
  `SetStreamSource`/`SetIndices`. El juego puede hacer
  `SetStreamSource(VB) → Draw → DrawUP(volúmenes) → Draw` esperando el VB aún enlazado.
  El reset diverge de la semántica real en la CAPA COMPARTIDA (afecta a Metal idénticamente).
- Superficie de skip silencioso si el juego NO re-enlaza tras un UP:
  - `gather_streams` (`d3d9.cpp:1172-1196`): `:1178-1181`
    `log_once("draw skipped: no vertex buffer bound to a used stream")` + `return false` →
    draw omitido. `log_once` (`:260-266`, `std::set`): **suena UNA sola vez por proceso**.
  - `dev_draw_indexed_primitive` sin IB (`:1338-1342`):
    `log_once("DrawIndexedPrimitive without an index buffer")` + `kInvalidCall`.
  - `resident_streams` (`:1265-1296`) devuelve `false` si `pretransformed` (`:1266-1267`) o si
    `!b` (`:1275-1279`); el draw cae al path staged y de ahí al mismo `gather_streams`.
  - Backend GLES (`host/src/gfx/renderer_gles.cpp:661-766`): segunda capa de silencio —
    `draw()` retorna sin emitir y **sin loguear nada** si `!sd.buffer->buffer` (`:685-687`)
    o si `!sd.data || sd.size == 0` (`:691-693`). Solo `trace_draw` (`:1595-1614`,
    invocado en `:762-764` cuando `tracing_`) delataría el draw por su presencia; un draw
    omitido en `d3d9.cpp` no deja NINGUNA huella en `[DRAW]`, solo su AUSENCIA.
  - Backend Metal (`host/src/gfx/renderer_metal.mm:518-541`): misma omisión, pero avisa
    hasta 8 veces (`warned++ < 8`, `:532-536`, `"[METAL] draw skipped: stream %u has no data"`).
    En Android el tope efectivo es 1 (`log_once`) y vive en la capa compartida.

## 2. Lo que la evidencia real dice (cuantificado)

Archivo: `/tmp/opencode/round2-gameplay.log` — 8763 líneas, partida real (74 programas,
12-25 fps según brief; verificado: 6 frames con traza).

### 2a. Cobertura de `[DRAW]`

`trace_draw` solo emite si `tracing_` (`renderer_gles.cpp:762`, flag en `:880` armado por
`should_capture(frame_+1) || trigger_frames_ > 0` en `:880-883`). Frames con traza real:

| frame | líneas `[DRAW]` (brutas) | con `st=1` | nota |
|---|---|---|---|
| f1785 | 0 | 0 | captura armada, sin draws trazados |
| f1786 | 1051 | 47 | bloque stencil + quad + escena |
| f1787 | 1053 | 47 | idéntico patrón |
| f1788 | 1036 | 47 | idéntico patrón |
| f2085 | 0 | 0 | captura armada, sin draws trazados |
| f2086 | 1034 | 41 | bloque stencil + quad + escena |
| f2087 | 1034 | 41 | idéntico patrón |
| f2088 | 1034 | 41 | idéntico patrón |
| **total** | **6242** | **264** | cuadra con el brief (264 draws con `st=1`) |

OJO al contar: cada `[DRAW]` aparece **2× duplicado** (eco de logcat, mismo `660 1635` /
`31991 938`); draws únicos ≈ 3121, stencil únicos ≈ 132. Todos los conteos de arriba son
líneas brutas; la conclusión no cambia en únicos.

### 2b. Secuencia stencil en los 6 frames (idéntica en ambas ráfagas)

Ejemplo f1786 (`sort -u` para colapsar el duplicado):

1. `#451004–#451026`: `prim=4 n=2046 idx=1 … st=1 … F(1,7,1,f8) … cull=3` — ~23 volúmenes
   Z-fail INCR cara 3 (el `7` = `D3DSTENCILOP_INCR`, `stencil_op()` en
   `renderer_gles.cpp:220-231`; coincide con los "246 INCR/cull=3" ya falsificados como
   H-A/H-B/H-C: estados balanceados, no el bug).
2. `#451027–#451049`: mismo, `F(1,8,1,f8) … cull=2` — pasada DECR (`8` = `DECR`).
3. `#451050`: `prim=6 n=4 idx=0 … st=1 ref=1 … F(1,1,1,f4) … cull=1 … pre=1 … blend=1 5/6` —
   **el quad de oscurecido**: abanico de 4 vértices pretransformados, con test de stencil,
   justo después de los volúmenes. f2086 repite el mismo eslabón (`#768481`, idénticos campos).
4. Después: draws regulares de escena (`prim=6 n=4 pre=1` con texturas 128×128,
   `prim=4`, etc., todos `st=0`).

El eslabón crítico **está presente en la traza en los 6 frames**: el quad posterior a los
volúmenes NO fue omitido donde hay captura.

### 2c. Los mensajes que delatarían el clobber: AUSENCIA TOTAL en 8763 líneas

| patrón (`grep`, toda la corrida, no solo frames con traza) | ocurrencias | mensaje real que emitiría |
|---|---|---|
| `no vertex buffer bound` (`d3d9.cpp:1180`) | **0** | `draw skipped: no vertex buffer bound to a used stream` |
| `without an index buffer` (`d3d9.cpp:1340`) | **0** | `DrawIndexedPrimitive without an index buffer` |
| `index buffer` (cualquier variante/caja) | **0** | — |
| `draw clamped` (`d3d9.cpp:1186`, familia silenciosa vecina) | **0** | `draw clamped: vertex range exceeds the bound buffer` |
| `unparsed` (`d3d9.cpp:1083/1091`, otro skip silencioso) | **0** | `draw with an unparsed vertex/pixel shader skipped` |
| `framebuffer incomplete` (`renderer_gles.cpp:971-973`) | **0** | FBO incompleto (H2 de shadow-glitch, ya descartada) |

Los 13 hits de `UP` (case-insensitive) son falsos positivos (`setup`, `group`, `lookup`,
`blown-up-cars`, `Visual FX set up`…), ninguno es `Draw*UP`. **El log no contiene ninguna
línea que identifique un draw UP como tal**: ni `[D3D9]` ni `[DRAW]` distinguen
UP (puntero invitado → `vertex_ring_`) de residente (GPU buffer) o staged
(`gather_streams`). `trace_draw` (`:1595-1614`) no vuelca `strides`, ni punteros, ni
`index_buffer==nullptr vs ring`.

### 2d. Veredicto del tercer ángulo

1. **El kill-chain UP→residente-sin-reenlazar NO se disparó en esta corrida.**
   Con `log_once`, UN SOLO disparo en 2000+ frames habría dejado su línea; hay cero en
   8763 líneas. Y en los 6 frames trazados el draw más sospechoso de ser víctima (el quad
   de oscurecido post-volúmenes, `#451050`/`#768481`) está presente y renderizado.
2. **Pero la pregunta "¿hay draws UP seguidos de residentes sin re-enlazar?" es
   INDECIDIBLE con la instrumentación actual**: `[DRAW]` no marca UP; `SetStreamSource` /
   `SetIndices` / `Draw*UP` no se loguean; y fuera de los 6 frames con traza no hay
   visibilidad draw-a-draw en absoluto. El juego (RenderWare) parece re-enlazar streams
   por draw en los caminos ejercidos — coherente con que Metal/macOS tampoco lo manifieste
   (`04-d3d9-layer.md:77-82`) — pero no está probado para caminos no ejercidos (cutscenes,
   lluvia, espejos, interiores con shadow camera).
3. Alcance del síntoma si algún día se dispara: explica **"cosas sueltas"** (malla/quad
   ausente un frame) y **parpadeo de la sombra completa** (si la víctima es el quad de
   oscurecido), pero **NO explica "sombras con formas incorrectas"**: el reset solo puede
   *omitir* un draw posterior, jamás deformar los volúmenes UP en curso (que ignoran
   `d.streams`). Las formas incorrectas restantes necesitan otra causa.

Confianza del veredicto: **ALTA** para "no disparado en esta corrida" (ausencia de
`log_once` en 8763 líneas + quad presente en 6/6 frames); **MEDIA** para "el juego siempre
re-enlaza" (solo 6/2000+ frames tienen traza draw-a-draw).

## 3. Falsificador barato (UNA sola corrida, sin rebuild pesado)

El problema actual es de visibilidad, no de hipótesis. Propuesta en dos niveles; basta el
nivel 1 para decidir:

**Nivel 1 — contadores en la capa compartida (una corrida gameplay como la actual):**
en `d3d9.cpp`, junto a `d.draws`/`d.staged_draws` (`Device`, `:387-389`), añadir:

- `up_draws`: ++ en `dev_draw_primitive_up` (`:1407`) y `dev_draw_indexed_primitive_up` (`:1435`).
- `up_armed`: set a 1 en cada UP; clear en cada `dev_set_stream_source(self,0,…)` (`:2535`)
  y `dev_set_indices` (`:2579`).
- `post_up_resident`: ++ en `dev_draw_primitive` (`:1298`) / `dev_draw_indexed_primitive`
  (`:1332`) cuando `up_armed==1` (draw residente tras UP sin re-enlazar stream0/índices).
- `post_up_skipped`: ++ cuando ese caso termina en `!gather_streams` o `!ib`.

Emitir los 4 en la línea existente `[D3D9] frame %llu` de `dev_present` (`:1640-1651`,
cada 600 frames + frames 1/10). Criterio:

- `post_up_skipped > 0` → el hazard es REAL y toca arreglarlo (§4). Además `grep` mostraría
  el `log_once` correspondiente, confirmando cruzada.
- `post_up_resident > 0, post_up_skipped == 0` → el juego deja pasar residentes tras UP
  pero re-enlaza o usa otras streams: latente, benigno hoy.
- `post_up_resident == 0` → el juego siempre re-enlaza stream0/índices tras cada UP:
  el reset es un no-op caro (refcount churn) y puede eliminarse sin riesgo conductual.
- Test Linux ya existente como alternativa sin dispositivo: `tests/gfx/test_gfx.cpp`
  (estilo `check.hpp`, enlaza `d3d9` sin GL): secuencia simulada
  `SetStreamSource(0,VB) → DrawPrimitive → DrawPrimitiveUP → DrawPrimitive` (invocando
  `dev_set_stream_source`/`dev_draw_*` a nivel host con `Device` falso) y afirmar que el
  2.º `DrawPrimitive` emite draw. Hoy FALLA (skip por buffer 0); tras el fix PASA.
  Cubre regresión sin hardware.

**Nivel 2 — discriminador UP en `[DRAW]` (misma corrida):** añadir un campo `up=%u`
a `trace_draw` (`renderer_gles.cpp:1595-1614`) propagando un `bool from_up` en `DrawCall`
(`renderer.hpp:79-109`, puesto en `:1418-1430`/`:1456-1471` vs `:1298-1330`/`:1332-1397`).
Permite ver directamente "UP seguido de residente sin re-enlazar" en `fN` con glitch.
Coste: +1 campo en traza; cero efecto en render.

## 4. Diff mínimo exacto (propuesto, NO aplicado)

Archivo: `host/src/gfx/d3d9.cpp`. Funciones: `dev_draw_primitive_up` (`:1407`) y
`dev_draw_indexed_primitive_up` (`:1435`).

Opción A (recomendada, semántica D3D9 real; **TOCA macOS — justificado**):
eliminar las dos llamadas (`:1412`, `:1442`):

```cpp
// ANTES (d3d9.cpp:1412 y :1442, en ambas funciones UP):
    reset_stream_zero(*d);
    uint32_t n = primitive_vertices(...);
// DESPUÉS:
    uint32_t n = primitive_vertices(...);
```

Y opcionalmente eliminar `reset_stream_zero` (`:1400-1405`, quedaría sin usos) o
conservarla documentada como `[[maybe_unused]]`. Justificación de que NO rompe macOS:
el path UP nunca lee `d.streams[0]`/`d.indices` (§1); en D3D9 real esos bindings
sobreviven al UP, luego quitar el reset ACERCA ambas plataformas al original en vez de
alejarlas; Metal valida igual o mejor (`renderer_metal.mm:518-541` seguiría sin ver draws
huérfanos porque dejarían de existir). Riesgo residual: si algún camino del invitado
*dependiera* del reset (imposible en PC/vanilla: allí no existe), fallaría en ambas
plataformas a la vez y se detectaría en el primer arranque (`log_once` + conteo §3).

Opción B (si se exige riesgo macOS == 0 por construcción): envolver las llamadas:

```cpp
// ANTES:
    reset_stream_zero(*d);
// DESPUÉS:
#ifdef __ANDROID__
    reset_stream_zero(*d);
#endif
```

pero esto MANTIENE el bug donde duele (Android) y congela la divergencia con D3D9 real;
solo tendría sentido como parche temporal de diagnóstico A/B (una corrida con reset vs
sin reset decidiendo por `post_up_skipped`). No se recomienda como fix final.

Qué NO hay que tocar: `renderer_gles.cpp` (el estado vive en `Device`; no existe fix
solo-GLES), `renderer_metal.mm`, `ff.cpp`, manifests, `GameActivity.java`, tests ni docs
existentes.

## 5. Las 3 causas más probables de los glitches RESTANTES (con este ángulo cerrado)

1. **Contenido del stencil erróneo aunque los estados estén balanceados (parpadeo).**
   Los 264 draws `st=1` muestran estados INCR/DECR/cull coherentes (f1786/f2086 §2b) y el
   quad de oscurecido está presente: si la sombra parpadea igual, lo que varía por frame
   es el *contenido* del stencil (profundidad de los volúmenes = precisión D24S8 a ~160 m
   por `shadow_distance` 4.0 — H1 de `shadow-glitch.md` §3 —, ya revertido el salto a
   32F por inviable) o el quad muestrea un stencil rancio. Cuantificado aquí: 47/47/47 y
   41/41/41 `st=1` por frame en cada ráfaga, siempre cerrados por el mismo quad
   `F(1,1,1,f4) pre=1`.
2. **Geometría de volúmenes mal interpretada en el path UP (formas incorrectas).**
   Los volúmenes (`prim=4 n=2046 idx=1`) viajan por puntero invitado + rebase de índices
   (`d3d9.cpp:1450-1454`, `rebase_indices` `:1198-1219`, `data + lo*stride` `:1465`):
   un `stride`/desplazamiento erróneo deforma la extrusión sin omitir ningún draw
   (invisible para este ángulo). El reset no puede producirlo (§2d.3).
3. **El hazard UP→residente en frames NO trazados (latente, "cosas sueltas" esporádicas).**
   Solo 6/2000+ frames tienen `[DRAW]`; el `log_once==0` cubre toda la corrida para el
   caso *skip-con-mensaje*, pero un draw omitido por la capa GLES (`:685-693`, sin ningún
   log) o enmascarado por reintento no dejaría huella. Los contadores del §3 lo convierten
   en decidible.

**Cómo distinguirlas con UNA sola corrida** (la del §3-nivel-1 + traza en frames con
glitch visible, `MA_TRACE_TRIGGER` + capturas como las de 1785-1787/2085-2087):

- Si `post_up_skipped > 0` en frames con "cosas sueltas" → causa 3 (aplicar §4-A).
- Si `post_up_skipped == 0` pero el quad `prim=6 n=4 st=1 F(1,1,1,f4) pre=1` está presente
  en frames donde la sombra parpadea → causa 1 (estados bien, contenido mal: mirar
  precisión/profundidad de volúmenes, no bindings).
- Si volúmenes `prim=4 n=2046 idx=1` presentes con stencil estable pero la forma es
  incorrecta de manera determinista (no parpadea) → causa 2 (stride/rebase del path UP
  indexado, `d3d9.cpp:1435-1474`).

## 6. Notas de alcance y no-repetición

- No se re-abre H-A/H-B/H-C (clears con `depth=0`), G-01 (`dFdy`), centinela magenta,
  `glBufferSubData`, ni el debate D24S8↔D32F: todos falsificados según el brief y
  coherentes con lo medido (`framebuffer incomplete` 0, `depth=1` en los 264 `st=1`).
- Este archivo es el tercer ángulo del tema `reset_stream_zero`: los dos primeros
  (mecanismo + propuesta F1 en `04-d3d9-layer.md:50-113`, y contexto de volúmenes UP en
  `shadow-glitch.md:46-52`) se citan, no se repiten. Aportación propia: ejecución del
  falsificador sobre 8763 líneas reales, tabla por frame, secuencia post-volumen
  (`#451050`/`#768481`), inventario de mensajes ausentes y discriminador UP propuesto.
- Riesgo macOS del diff: declarado y justificado en §4 (opción A lo toca para bien;
  opción B lo evita a costa de no arreglar nada).
