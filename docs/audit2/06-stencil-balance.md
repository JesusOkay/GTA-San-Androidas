# Balance stencil INCR/DECR por frame, orden de pasadas, clears y quad de oscurecido (partida real)

Fecha: 2026-12-05. Rol: subagente de investigación (solo lectura).
Repo: `/home/jesus/.src/MacAndreas` (port MacAndreas → Android ARM64; todo el trabajo sin commit; nada se edita en este informe salvo este archivo NUEVO).
Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2.
Responde en español. No se repite análisis ya cerrado: se parte de `docs/shadow-glitch.md`, `docs/d3d9-shared-audit.md`, `docs/gles-vs-metal.md` y `docs/audit/01-20-*.md` (leídos; se citan, no se re-argumentan).

## Punto de partida (no re-analizado)

- Backend bueno: `host/src/gfx/renderer_metal.mm`. Backend Android: `host/src/gfx/renderer_gles.cpp`. Compartida: `host/src/gfx/d3d9.cpp`, `ff.cpp`/`ff.hpp`.
- Ya aplicados solo en GLES: D-18 (`glColorMask` ALL antes del reset tras `draw_light_pools`, `renderer_gles.cpp:812-814`), D-21 `glDisable(GL_DITHER)` (`:407`), D-22 MIRRORONCE→`GL_CLAMP_TO_EDGE` (`renderer_gles.cpp:1348`), D-02 cero de todos los niveles color con `GL_EXT_clear_texture` (`:469-474`), H-1/17 cero también de la textura `GL_DEPTH24_STENCIL8` (`:459-462`), R-01 `Ring::wait_for` que drena todos los fences del lap anterior (`:1089-1105`), R-02 anillo de índices 8→32 MB (`:396`), R-03 `glFinish()` si expira un fence (`:1072-1078`), debug que siempre registra `GL_DEBUG_TYPE_ERROR` (`:254-269`), `guarded_pow` solo rama GLSL (`ff.cpp`, MSL byte-idéntico).
- Revertido `GL_DEPTH32F_STENCIL8` → `GL_DEPTH24_STENCIL8` (`renderer_gles.cpp:452`); no mejoró sombras.
- Falsificado con evidencia real (no se re-propone): H-A/H-B/H-C (totales 246 INCR/cull=3 y 249 DECR/cull=2 en otra corrida), G-01 (0 programas `dsy`), centinela magenta negativo, `glBufferSubData` inviable, 0 `no vertex buffer bound`, 0 errores GL / 0 MA_BLOCKER.
- Evidencia usada aquí: `/tmp/opencode/round2-gameplay.log` (8763 líneas, partida real; solo los frames con `MA_TRACE_TRIGGER` trazan `[DRAW]`/`[CLEAR]`).

## Método (solo lectura, con timeout; sin adb/app/build)

```sh
timeout 20 grep -c '\[DRAW\]'  /tmp/opencode/round2-gameplay.log   # 6242
timeout 20 grep -c '\[CLEAR\]' /tmp/opencode/round2-gameplay.log   # 12
timeout 20 grep -c 'st=1'      /tmp/opencode/round2-gameplay.log   # 264
timeout 20 grep 'st=1' log | sed -E 's/.*(F\([^)]*\) B\([^)]*\) cull=[0-9]).*/\1/' | sort | uniq -c
timeout 20 grep '\[CLEAR\]' log   # 12 líneas: 6× flags=1 depth=0 + 6× flags=6 depth=1
timeout 20 grep 'fps,' log | head # 59.6 fps menú/4 prog; 11–25 fps partida/74 prog
timeout 20 grep -c 'shader failed|framebuffer incomplete|GL error|dsy shader' log  # 0/0/0/0
```

Trazan solo 6 frames (3+3 capturas): `f1786,f1787,f1788` y `f2086,f2087,f2088`, ~1034–1053 draws c/u.

## B-01 (confianza MUY ALTA): balance INCR/DECR por frame es perfecto — el desbalance queda FALSIFICADO también por frame

- Original Metal/macOS/vanilla: volúmenes z-fail en dos pasadas (una por cara, culls opuestos), conteos INCR==DECR por frame; el quad oscurece donde `stencil != 0`. Mapeos `compare()` (`renderer_gles.cpp:217` ≡ Metal `:194-199`) y `stencil_op()` (`:219-230` ≡ `:201-212`, 7→WRAP, 8→WRAP) idénticos.
- Android hoy: `apply_depth_stencil` (`renderer_gles.cpp:1427-1456`) emite `glStencilFunc/OpSeparate(FRONT/BACK)` con `ref & 0xff` (`:1429`), `read_mask` por cara y `glStencilMask(write_mask)` única (`:1443-1449`); réplica front→back sin `twosidedstencilmode` en `d3d9.cpp:1135-1140` (compartido, igual que Metal).
- Evidencia (por frame, no solo totales):

| frame | draws st=1 | INCR `F(1,7,1,f8)` cull=3 (=CCW, `d3d9_defs.hpp:271-274`: none=1/cw=2/ccw=3) | DECR `F(1,8,1,f8)` cull=2 (=CW) | quad `F(1,1,1,f4)` cull=1 |
|---|---|---|---|---|
| f1786 | 47 | 23 (22× n=2046 + 1× n=234) | 23 (22× n=2046 + 1× n=234) | 1 (prim=6 n=4) |
| f1787 | 47 | 23 | 23 | 1 |
| f1788 | 47 | 23 | 23 | 1 |
| f2086 | 41 | 20 (19× n=2046 + 1× n=1350) | 20 (19× n=2046 + 1× n=1350) | 1 |
| f2087 | 41 | 20 | 20 | 1 |
| f2088 | 41 | 20 | 20 | 1 |
| **total** | **264** | **129** | **129** | **6** |

Todos los volúmenes: `z=1/0/f4` (depth test ON, sin escritura, `LESSEQUAL=4`, `d3d9_defs.hpp:242-268`), `ref=0 rm=ff wm=ff`, `blend=1 1/2` (`ZERO/ONE` = no-op de color, `d3d9_defs.hpp:242-257`), `mask=f`, `F==B` (sin two-sided, correcto para este path de dos pasadas). Cada INCR tiene su gemelo DECR con idéntico `n` (el draw pequeño —234 en f1786, 1350 en f2086— existe en AMBAS pasadas).
- Síntoma esperado si fallara: deriva acumulativa del contador (sombras que crecen/encogen o parpadeo global). No se observa en la traza.
- Falsificador barato (ya ejecutado, sin hardware nuevo): el `uniq -c` de arriba sobre `/tmp/opencode/round2-gameplay.log`. Criterio: `INCR == DECR` en cada `fNNNN` y `totales 129/129`. Resultado: SE CUMPLE en los 6 frames → desbalance FALSIFICADO por frame.
- Diff mínimo: NINGUNO (no aplicar nada; hallazgo de cierre). Toca macOS: NO.

## B-02 (confianza MUY ALTA): orden de pasadas correcto en los 6 frames — inversión de pasadas FALSIFICADA

- Original: INCR (una cara) → DECR (cara opuesta) → quad de oscurecido (`docs/shadow-glitch.md §1a`, `d3d9.cpp:2180-2192` → `prepare_draw` `d3d9.cpp:1126-1148`).
- Android hoy: mismo orden emitido; `draw()` aplica blend→depth/stencil→raster (`renderer_gles.cpp:724-726`) y `trace_draw` (`:1595-1614`) lo registra.
- Evidencia: en los 6 frames, por número de draw (`#`), todo el bloque INCR precede a todo el bloque DECR y el quad es el ÚLTIMO draw st=1 del frame. Ej. f1786: INCR `#451004–#451026` → DECR `#451027–#451049` → quad `#451050`; f2086: DECR `#…480` → quad `#768481` como último st=1. Primer st=1 de cada frame siempre `cull=3`/INCR; último siempre `cull=1`/quad (verificado con script por frame en §Método).
- Síntoma esperado si fallara: cancelación invertida (sombras negativas / fullscreen). No se observa.
- Falsificador barato: `grep 'st=1' log | awk '{print f, #, F..B..cull}'` y comprobar `max(#INCR) < min(#DECR) < #quad` por frame. SE CUMPLE.
- Diff mínimo: NINGUNO. Toca macOS: NO.

## B-03 (confianza MUY ALTA): clears de cada superficie depth correctos — clear parcial/omitido FALSIFICADO en esta corrida

- Original: `RwCameraClear` y `dev_clear` (`d3d9.cpp:2012-2029`) → `GlesRenderer::clear` (`renderer_gles.cpp:606-659`): `want_depth/want_stencil` requieren `depth_` (`:609-610`), abre máscaras (`glColorMask ALL`, `glDepthMask TRUE`, `glStencilMask(0xff)`, `:622-625`), emite `glClearBufferfi/fv/iv` (`:643-650`).
- Android hoy: las 12 líneas `[CLEAR]` (`:611-617`) son, por cada uno de los 6 frames, exactamente 2 clears:
  - `flags=1 color=00ffffff rects=0 vp=0,0 128x128 rt=128x128 depth=0` (solo color, raster 128×128 sin depth — shadow-camera `RwCameraClear(camera,colour,3u)`, `silentpatch.cpp:3077`),
  - `flags=6 color=00000000 z=1 stencil=0 rects=0 vp=0,0 1920x1080 rt=1920x1080 depth=1` (Z+stencil: `flags 6 = 2|4`, depth SÍ enlazado, clear combinado `fi` a z=1.0/s=0, sin recorte).
  - Cero clears con bit stencil (4) y `depth=0`; cero clears con `rects>0` (todos `rects=0`, toda la superficie). `want_depth/want_stencil` con `depth_=nullptr` se omiten igual que en Metal (`renderer_metal.mm:449-450`).
- Síntoma esperado si fallara: stencil rancio por regiones (formas por bloques) o deriva entre frames. No aplicable: el backbuffer-depth se pone a 0 CADA frame capturado.
- Falsificador barato: `grep '\[CLEAR\]' log` (12 líneas arriba) + buscar `depth=0` con `flags=[4567]` (conjunto vacío) y `rects=[1-9]` (conjunto vacío). SE CUMPLE → H-C (gating por `depth_` nulo) y H-4 de `docs/audit/17-depth-stencil.md` (clear scissored `fi` por regiones) FALSIFICADOS para estos frames.
- Diff mínimo: NINGUNO. Toca macOS: NO. (Nota: esto no cubre rasters que se crean/usen FUERA de los 6 frames trazados; ver B-05.)

## B-04 (confianza ALTA): el quad de oscurecido usa el func correcto tras el clear a cero — "quad con func incorrecto" FALSIFICADO

- Original: el quad oscurece donde el contador es `!= 0`.
- Android hoy (las 6 líneas, ej. `f1786 #451050`): `prim=6 n=4 idx=0` (trianglefan, `d3d9_defs.hpp:332-339`, `renderer_gles.cpp:232-241`) `rt=1920x1080 depth=1` `st=1 ref=1 rm=ff wm=ff` `F(1,1,1,f4) B(1,1,1,f4)` `cull=1` (none) `z=0/0/f8` (sin depth test) `blend=1 5/6 op1 a:5/6` (`SRCALPHA/INVSRCALPHA`, `d3d9_defs.hpp:242-257`, vía `ff.cpp:442-456` + `normalize_blend`) `pre=1`.
  - `f4` = `LESSEQUAL` (`compare()`, `:217`); con `ref=1` la semántica GL (`ref OP stencil`) es `1 <= stencil`, es decir `stencil >= 1` ≡ `stencil != 0` (rango 0–255). Es la codificación D3D habitual del test "distinto de cero" con ref 1, NO un bug: el clear B-03 deja `s=0` y cualquier volumen aporta `±1` (WRAP, `stencil_op()` `:226-227`).
  - `F==B` + `cull=1` + depth off + 4 vértices pretransformados = quad fullscreen canónico; llega DESPUÉS de todos los volúmenes (B-02).
- Síntoma esperado si fallara (p. ej. `f8`/ALWAYS oscurecería todo, `EQUAL ref 0` no oscurecería nada): error global, no formas parciales. No se observa.
- Falsificador barato: `grep 'F(1,1,1,f4)' log` → exactamente 6 líneas (una por frame), todas `ref=1 rm=ff cull=1 z=0/0/f8 prim=6 n=4`. SE CUMPLE.
- Diff mínimo: NINGUNO. Toca macOS: NO.

## B-05 (confianza MEDIA-ALTA, ABIERTO): la traza no registra viewport/scissor/min_z/max_z — asimetría restante INVISIBLE al falsificador actual

- Original Metal: viewport `znear/zfar` en DOUBLE (`renderer_metal.mm:596-604`); scissor por encoder (`:486-489`).
- Android hoy: `set_viewport` (`renderer_gles.cpp:1020-1031`, `glDepthRangef(zn,zf)` float + caché `state_.viewport/depth_range` `:949-950`) y `set_scissor` (`:1033-1039`); `trace_draw` (`:1595-1614`) NO imprime `viewport.{x,y,width,height,min_z,max_z}` ni `scissor`. Un `min_z/max_z` estrecho/invertido o un scissor rancio en volúmenes o quad produciría EXACTAMENTE "sombras con forma incorrecta" con balance/order/clear/quad perfectos y 0 errores GL, y este log no podría verlo.
- Síntoma esperado: recorte geométrico estable del volumen o del quad (bordes rectos, mitades ausentes), independiente del contador.
- Falsificador barato (una sola corrida, solo traza): ampliar UNA línea de `trace_draw` y repetir `MA_TRACE_TRIGGER` en la misma escena:
  - `grep` resultante: comparar `vpz=min/max` y `sci=` entre volúmenes INCR/DECR gemelos (mismo `n`) y contra el quad; cualquier diferencia entre gemelos = causa raíz.
- Diff mínimo exacto (solo traza, riesgo cero, reversible; NO toca macOS):
  - Archivo: `host/src/gfx/renderer_gles.cpp`. Función: `GlesRenderer::trace_draw` (`:1595-1614`).
  - Antes (formato actual, extracto):
    ```cpp
    "blend=%u %u/%u op%u a:%u/%u op%u mask=%x z=%u/%u/f%u st=%u ref=%u rm=%x wm=%x F(%u,%u,%u,f%u) "
    ```
  - Después (añadir al final de la cadena y de los argumentos):
    ```cpp
    "blend=%u %u/%u op%u a:%u/%u op%u mask=%x z=%u/%u/f%u st=%u ref=%u rm=%x wm=%x F(%u,%u,%u,f%u) "
    "B(%u,%u,%u,f%u) cull=%u bias=%g/%g pre=%u light=%u fog=%u/%u at=%u vp=%u,%u,%ux%u,%g/%g sci=%u\n",
    // ... mismos args existentes ...,
    c.viewport.x, c.viewport.y, c.viewport.width, c.viewport.height,
    c.viewport.min_z, c.viewport.max_z, c.scissor_enable ? 1u : 0u
    ```
  - Toca macOS: NO (solo `renderer_gles.cpp`, y solo la rama `tracing_`).

## B-06 (confianza MEDIA, ABIERTO): borde z-fail LESSEQUAL por precisión de CÓMPUTO fp32 — sobrevive a todo lo aplicado (incluido el revert D32F)

- Original: el vértice sale de `vs_main()` (`ff.cpp:733-763`) a `[[position]]` (`ff.cpp:699-700`) y Metal mapea Z con viewport en double; el ensayo D32F (almacenamiento) ya se revirtió sin mejora (`renderer_gles.cpp:452`).
- Android hoy: el epílogo GLSL remapea `2z-w` en `highp` (= fp32, `ff.cpp:974-975`) y el HW mapea con `glDepthRangef` float (`renderer_gles.cpp:1026-1029`). Los volúmenes usan `depth_func=LESSEQUAL(4)` (`d3d9.cpp:1126-1128`, `:1427-1436`) a distancias de hasta ~160 m (`shadow_distance=4.0`, `project2dfx.cpp:203,299`). 1 ulp de fp32 en el borde volumen-vs-escena cambia fail→pass en píxeles de silueta: con cámara ESTÁTICA es determinista (forma estable, quizá 1 px desplazada); con cámara EN MOVIMIENTO el conjunto de píxeles-borde cambia por frame → parpadeo de silueta con INCR/DECR/cull/ref/máscaras perfectos. Esto es precisión de cómputo, NO de almacenamiento: el revert D32F no lo toca (ver `docs/audit/17-depth-stencil.md` H-2, no repetido aquí salvo por el veredicto de compatibilidad con la evidencia actual).
- Síntoma esperado: parpadeo SOLO en movimiento, solo en siluetas a >50 m; estático bit-idéntico.
- Falsificador barato (sin rebuild, una corrida): (1) cámara estática 60 frames con capturas: si son idénticos entre sí pero el glitch muta AL MOVER la cámara, apunta aquí y no a contenido inicial; (2) sin tocar código, `project2dfx.shadow_distance = 1.0` (rango vainilla 40 m): si el parpadeo de silueta se reduce con la distancia, confirmado borde de precisión.
- Diff mínimo exacto de diagnóstico (solo GLES, reversible; NO toca macOS): ninguno de producción en este informe (un reversed-Z exigiría voltear `compare()` `:217` y el epílogo compartido — prohibido por riesgo macOS). Si se confirma, el arreglo pertenece a otra decisión (p. ej. two-sided de una sola pasada); este informe solo lo aísla.
  - Toca macOS: NO (el diagnóstico propuesto no toca código, o toca solo `renderer_gles.cpp:1595-1614` vía B-05).

## B-07 (confianza MEDIA-BAJA, ABIERTO): offset de polígono efectivo distinto en D24S8-textura Adreno — candidato para las "cosas sueltas" coplanares

- Original: `setDepthBias:c.bias slopeScale:c.slope` sobre 32F (`renderer_metal.mm:637-641`); el juego emite `depthbias × 2^24` (`d3d9.cpp:1146`, escala nominal de 24 bits, correcta tras el revert).
- Android hoy: `glPolygonOffset(c.slope_bias, c.depth_bias)` (`renderer_gles.cpp:1472-1474`, cacheado `:947-948`); los volúmenes traen `bias=0/0` (no les afecta) pero receptores coplanares (marcas viales, decals, quads de blob) SÍ usan bias: el `r` de Adreno sobre textura `DEPTH24_STENCIL8` en tiles no es el de Metal sobre 32F → z-fight/temblor coplanar = "cosas sueltas" mientras volúmenes/siluetas están estables.
- Síntoma esperado: solo superficies coplanares tiemblan con cámara estática; escenas sin coplanares limpias.
- Falsificador barato (una corrida, reversible): forzar offset off y observar si el temblor coplanar cesa (a cambio de acné en otro lado).
- Diff mínimo exacto de diagnóstico (solo `host/src/gfx/renderer_gles.cpp`, función `GlesRenderer::apply_raster`, `1458-1482`; NO toca macOS):
  - Antes:
    ```cpp
            if (!state_.raster_valid || c.depth_bias != state_.depth_bias || c.slope_bias != state_.slope_bias) {
                if (c.depth_bias != 0 || c.slope_bias != 0) {
    ```
  - Después (SOLO diagnóstico, revertir tras medir):
    ```cpp
            if (!state_.raster_valid || c.depth_bias != state_.depth_bias || c.slope_bias != state_.slope_bias) {
                if (false) {  // diagnóstico B-07: offset forzado a off
    ```
  - Toca macOS: NO.

## Verificado-idéntico en este ángulo (constancia, sin acción)

`compare` 1..8, `stencil_op` 1..8 (saturados 4/5 vs WRAP 7/8 correctos), doble cara + réplica sin two-sided (`d3d9.cpp:1135-1140`), máscara única + `read_mask` por cara, depth-off, `ref & 0xff`, sin-depth→descriptor cero, gating de clear por `depth_`, orden blend→depth/stencil→raster irrelevante en GL, caché `State` coherente tras `clear`/`pools`/`show`, `glDepthRangef`, `FboKey`/anexo `GL_DEPTH_STENCIL_ATTACHMENT` (`:986`), 0 `shader failed` / 0 `framebuffer incomplete` / 0 `GL error` / 0 `dsy shader` en esta partida, fps 59.6 menú → 11–25 partida con 74 programas (caché caliente: 74/74 from cache).

## Las 3 causas más probables de los glitches RESTANTES (ordenadas) y cómo distinguirlas con UNA sola corrida

1. **Borde z-fail por cómputo fp32 (B-06).** La stencil-state es perfecta (B-01–B-04 lo prueban por frame); lo que queda que mueve píxeles de silueta sin tocar ningún estado es el test `LESSEQUAL` en el borde a ~150 m. Se distingue porque con cámara ESTÁTICA los frames son idénticos y el parpadeo aparece SOLO en movimiento.
2. **Viewport/scissor/min_z-max_z no trazados (B-05).** Único estado con efecto geométrico que el falsificador actual no puede ver. Se distingue porque el defecto es ESTABLE (bordes rectos, recorte fijo) y los gemelos INCR/DECR del mismo `n` difieren en `vp/sci` en la traza ampliada.
3. **Offset coplanar Adreno vs Metal-32F (B-07).** Cubre el resto del síntoma ("cosas sueltas" sobre suelo/carretera) que los volúmenes (`bias=0`) no pueden producir. Se distingue porque SOLO tiemblan coplanares con cámara estática mientras siluetas de sombra están quietas, y el forzado-off lo silencia.

**UNA sola corrida que las distingue:** escena con sombras a >50 m + coplanares, `MA_TRACE_TRIGGER` con la traza ampliada de B-05 y capturas PNG: (a) 60 frames de cámara estática seguidos de movimiento → (1) se confirma si estático-idéntico/movimiento-parpadea; (b) en la misma traza, `vp/sci` de gemelos INCR/DECR y del quad → (2) se confirma si difieren; (c) si solo coplanares tiemblan en estático, es (3). Sin rebuild adicional: el paso (a) y (c) son solo observación; el (b) requiere únicamente el diff de traza B-05 (una línea efectiva, `tracing_`-only, riesgo macOS cero).
