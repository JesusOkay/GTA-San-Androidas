# H-2/H-3: precisión de cómputo fp32 `2z-w` + `glDepthRangef` float, y `glPolygonOffset` con bias ×2²⁴ sobre DEPTH24S8-textura

Fecha: 2026-12-05. Rol: subagente de investigación. Repo: `/home/jesus/.src/MacAndreas`
(port MacAndreas → Android ARM64, todo el trabajo del port SIN COMMIT).
Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2.

Restricciones respetadas: NO se ha editado ningún archivo existente, NO se ha
ejecutado `adb`, NO se ha reiniciado la app, NO se ha reconstruido el APK, NO se
ha instalado nada, NO se ha tocado hardware, NO se ha delegado. Solo comandos de
SOLO LECTURA con timeout (`git status/diff`, `grep`, `ctest -N`, lecturas
directas). TODO el resultado va en este archivo NUEVO:
`docs/audit2/07-depth-precision.md`. NO se re-propone D32F (revertido por
decisión del coordinador).

## Punto de partida (no se re-analiza)

- Backend conocido-bueno: `host/src/gfx/renderer_metal.mm` (macOS/Metal).
- Backend Android: `host/src/gfx/renderer_gles.cpp` (GLES).
- Capa compartida intacta: `host/src/gfx/d3d9.cpp`, `ff.cpp`/`ff.hpp`.
- Estado heredado: D-18 (colorMask ALL tras `draw_light_pools`), D-21
  `glDisable(GL_DITHER)`, D-22 MIRRORONCE→CLAMP_TO_EDGE, D-02+H-1/17
  cero-inicialización de niveles color Y de la textura
  `GL_DEPTH24_STENCIL8` con `GL_EXT_clear_texture`, R-01/R-02/R-03 anillos y
  fences, `guarded_pow` solo rama GLSL, debug `GL_DEBUG_TYPE_ERROR` sin tope.
  `GL_DEPTH32F_STENCIL8` REVERTIDO a `GL_DEPTH24_STENCIL8`.
- Falsificado con evidencia real (no se repite): H-A/H-B/H-C (246 INCR/cull=3 +
  249 DECR/cull=2 en su día; en la corrida actual 129/129 — ver §0), G-01
  (dFdy invertido, 0 programas con dsy), centinela magenta negativo, 0
  `shader failed` / `framebuffer incomplete` / `MA_BLOCKER`.
- Documentos previos leídos y no repetidos: `docs/shadow-glitch.md`,
  `docs/d3d9-shared-audit.md`, `docs/gles-vs-metal.md`, `docs/audit/17-depth-stencil.md`
  (H-1 contenido inicial, H-2 cómputo fp32, H-3 polygon offset, H-4 clear
  combinado — este informe SOLO desarrolla H-2/H-3 con falsificadores
  TEST-FIRST nuevos y diffs solo-GLES).

### §0. Evidencia de hardware usada en este informe (lectura permitida)

- `/tmp/opencode/round2-gameplay.log` (8763 líneas, PARTIDA REAL): 6242 líneas
  `[DRAW]`, 264 con `st=1`, 74→113 programas según fase, 12–25 fps en gameplay.
  Muestreo propio con `grep` (solo lectura):
  - `bias=0/0` en las 6242 líneas `[DRAW]` (histograma: `6242 bias=0/0`,
    cero casos `bias!=0/0`). El path `glPolygonOffset` NO se ejercita en esta
    corrida.
  - `st=1`: 258 con `z=1/0/f4` (depth test ON, write OFF, `LESSEQUAL(4)`),
    6 con `z=0/0/f8`; `F(1,7,1,f8) B(1,7,1,f8)` (INCR-wrap, ALWAYS);
    `cull=3:129, cull=2:129, cull=1:6`. Pasadas INCR/DECR BALANCEADAS
    (confirma H-A/H-B falsificadas, sin re-análisis).
  - Volúmenes: `pre=0 light=0` (ruta `u.wvp * P`, NO pretransformada).
  - 0 `framebuffer incomplete`, 0 `shader failed`, 0 `GL_DEBUG_TYPE_ERROR`,
    0 `MA_BLOCKER` en esta corrida.
- `/tmp/opencode/round2-verify.log` (MENU, 60 fps, 4 programas): testigo de
  que el menú no estresa el path de profundidad.
- `ctest --preset linux-dev -N`: 25 tests listados, incluidos
  `gfx.glsl_validates`, `gfx.pow_guard`, `gfx.bc_decode` (base para los
  falsificadores TEST-FIRST sin hardware).

## H-2 (confianza media): precisión de CÓMPUTO `2z-w` fp32 + `glDepthRangef` float vs viewport Metal en double — NO es almacenamiento

### Qué hace Metal/macOS/vanilla

- El vértice sale de `vs_main()` (`host/src/gfx/ff.cpp:733-763`) y `o.pos` va
  directo a `[[position]]` (`host/src/gfx/ff.cpp:853` `return o;`, declaración
  `float4 pos [[position]]` en el camino MSL). El epílogo MSL NO remapea z.
- El mapeo z lo hace el HW con `MTLViewport` en DOUBLE
  (`host/src/gfx/renderer_metal.mm:596-599`: `x/y/w/h` casteados a `double`,
  `min_z/max_z` pasados tal cual desde `Viewport{float,float}` en
  `host/src/gfx/ff.hpp:55-62`). Setter `:600-604`.
- Vanilla PC (D3D9, `D24S8`, 40 m): el mismo `o.pos` en clip `[0,1]` va al
  rasterizador fijo sin operación fp32 extra. La referencia macOS añade
  precisión (32F), no operaciones.

### Qué hace Android hoy

- El MISMO `vs_main()` compartido, pero el epílogo GLSL remapea
  (`host/src/gfx/ff.cpp:1124-1127`):
  `gl_Position = float4(o.pos.x, -o.pos.y, 2.0 * o.pos.z - o.pos.w, o.pos.w);`
  en `highp` (= fp32, `ff.cpp:964-965`). Es UNA operación fp32 extra (`2z-w`)
  por vértice respecto a Metal.
- El HW mapea con `glDepthRangef(zn, zf)` en FLOAT
  (`host/src/gfx/renderer_gles.cpp:1020-1031`, `set_viewport`, cacheado en
  `state_.depth_range` `:950`, alimentado desde `Viewport{min_z,max_z:float}`
  en `ff.hpp:60-61` vía `draw()` `:728-730`).
- Doble diferencia de CÓMPUTO (no de almacenamiento, por eso el ensayo D32F
  no la tocó): (a) redondeo fp32 de `2z-w` en el shader; (b) `depth_range` en
  float vs `MTLViewport` en double. Con `Viewport` por defecto `0..1` la (b)
  es ~0; con rangos estrechos/invertidos del invitado la (b) domina.
- Los volúmenes de esta corrida son `pre=0` (no pretransformados), luego van
  por `o.pos = u.wvp * P` (`ff.cpp:753`) + ajuste de medio píxel
  (`ff.cpp:754`), NO por la rama pretransformada
  (`ff.cpp:744-751`, que divide por `u.depth_range` también en fp32).

### Síntoma esperado

- z-fail decide INCR/DECR por `depth_func = LESSEQUAL(4)` en el borde exacto
  volumen-vs-escena (`host/src/gfx/d3d9.cpp:1126-1128`, `apply_depth_stencil`
  `renderer_gles.cpp:1400-1456`). A ~150 m (`shadow_distance` ×4,
  `project2dfx.cpp:203,299`) 1 ulp de fp32 en el borde cambia fail→pass en
  píxeles de SILUETA.
- Con cámara ESTÁTICA el error es determinista (forma estable, quizá 1 px
  desplazada vs Metal). Con cámara EN MOVIMIENTO el conjunto de píxeles-borde
  cambia por frame → parpadeo de silueta aunque `INCR/DECR/cull/ref/masks`
  sean perfectos (lo son: 129/129 en §0).
- Coplanares (decals, marcas viales) NO son H-2 (esos son H-3); H-2 mueve
  SILUETAS a >50 m, no parches de suelo.

### FALSIFICADOR BARATO 2-A (estática bit-idéntica vs movimiento; solo logcat + capturas, sin rebuild)

1. Escena con sombra a media/distancia, cámara TOTALMENTE estática, 60 frames:
   guardar capturas ya existentes (`capture_frames` 1785-1787/2085-2087 en
   round2 son el modelo) y hashear PNG. Criterio: frames bit-idénticos entre
   sí pero glitch que APARECE/MUTA AL MOVER la cámara → apunta a H-2 (borde
   de cómputo), no a H-1/H-4 (esos varían también en estático por basura o
   scissor). Si varía en estático → NO es H-2, mirar §3 (H-1 residual/H-4).
2. Test-first en Linux (sin GL, sin hardware, preset existente): test CPU puro
   que replique `2z-w` en `float` vs `double` para `z/w` típicos de 40 m y
   150 m y afirme cota de error (p. ej. `|z_float - z_double| <= 2 ulp` y que
   a 150 m el error equivale a >1 LSB de D24). Si el test muestra que el error
   fp32 a 150 m supera 1 LSB de D24 pero a 40 m no, el falsificador de campo
   (paso 3) tiene predicción cuantitativa antes de pisar hardware.
3. Barrido `project2dfx.shadow_distance = 1.0` (rango 40 m, vainilla) vs 4.0
   (~160 m): si el parpadeo de SILUETA se reduce ~4× con la distancia, es
   borde de precisión de cómputo/proyección, no estado. Es diagnóstico, no
   arreglo (cambia look vainilla).

### FALSIFICADOR BARATO 2-B (arranque vs régimen + rangos estrechos; 1 línea de traza, sin cambiar render)

- La traza `[DRAW]` actual (`renderer_gles.cpp:1595-1614`) NO emite
  `viewport.min_z/max_z`: un rango estrecho/invertido del invitado sería
  invisible. Diagnóstico: añadir `vpz=min/max` a la traza y correlacionar
  frames con glitch contra rangos no-`[0,1]`. Si todos los glitches caen en
  `vpz=0/1` → la (b) queda falsificada y solo queda la (a) (`2z-w`).
- Arranque vs régimen: si el defecto DIFIERE entre los primeros frames y el
  régimen con cámara estática, es contenido inicial (H-1 de
  `docs/audit/17-depth-stencil.md`), NO H-2 (H-2 es determinista desde el
  frame 1).

### DIFF MÍNIMO exacto (solo-GLES; macOS intacto; diagnóstico primero, sin cambio semántico)

- Archivo: `host/src/gfx/renderer_gles.cpp`.
- Función: `GlesRenderer::trace_draw` (`:1595-1614`, solo traza).
- Antes (`:1598-1601`, línea `[DRAW] ... cull=%u bias=%g/%g pre=...`):
  ```cpp
  "[DRAW] f%llu #%llu prim=%u n=%u idx=%u rt=%ux%u depth=%d vs=%llx ps=%llx stages=%u tex0=%ux%u "
  "blend=%u %u/%u op%u a:%u/%u op%u mask=%x z=%u/%u/f%u st=%u ref=%u rm=%x wm=%x F(%u,%u,%u,f%u) "
  "B(%u,%u,%u,f%u) cull=%u bias=%g/%g pre=%u light=%u fog=%u/%u at=%u\n",
  ```
- Después (SOLO añade dos `%g`, sin tocar render ni estado):
  ```cpp
  "[DRAW] f%llu #%llu prim=%u n=%u idx=%u rt=%ux%u depth=%d vs=%llx ps=%llx stages=%u tex0=%ux%u "
  "blend=%u %u/%u op%u a:%u/%u op%u mask=%x z=%u/%u/f%u st=%u ref=%u rm=%x wm=%x F(%u,%u,%u,f%u) "
  "B(%u,%u,%u,f%u) cull=%u bias=%g/%g vpz=%g/%g pre=%u light=%u fog=%u/%u at=%u\n",
  ```
  pasando `c.viewport.min_z, c.viewport.max_z` tras `c.slope_bias`.
- Riesgo macOS: 0 por construcción (solo `renderer_gles.cpp`, solo `fprintf`).
- Lo que NO se propone como producción en este informe: invertir el mapeo
  (reversed-Z) exigiría voltear `compare()` (`:217`) y el epílogo
  (`ff.cpp:1127`, COMPARTIDO con Metal vía `vs_main`) → prohibido por riesgo
  macOS y por tocar semántica compartida. Si 2-A/2-B confirman, el arreglo
  pertenece a decisión del coordinador (p. ej. `shadow_distance`, o volúmenes
  two-sided de una sola pasada), no a este informe.

## H-3 (confianza media-baja en esta corrida, alta como mecanismo): `glPolygonOffset` + bias ×2²⁴ sobre DEPTH24S8-TEXTURA Adreno vs `setDepthBias` sobre Depth32Float_Stencil8 en Metal

### Qué hace Metal/macOS/vanilla

- `setDepthBias:c.depth_bias slopeScale:c.slope_bias clamp:0`
  (`host/src/gfx/renderer_metal.mm:637-641`) sobre
  `Depth32Float_Stencil8` (`:135`, `:1225-1226`, `:1250-1251`); la escala la
  define el driver para depth FLOTANTE.
- Vanilla PC: `D24S8` fijo, `DEPTHBIAS ×2²⁴` es su escala natural.

### Qué hace Android hoy

- `glPolygonOffset(c.slope_bias, c.depth_bias)`
  (`host/src/gfx/renderer_gles.cpp:1471-1480`, con
  `glEnable/glDisable(GL_POLYGON_OFFSET_FILL)` en `:1473/:1476`, cacheado en
  `state_.depth_bias/slope_bias` y `raster_valid`), con
  `c.depth_bias = bitsf(rs[depthbias]) * 16777216.0f`
  (`host/src/gfx/d3d9.cpp:1146`, escala ×2²⁴ correcta para 24 bits FIJOS) y
  `c.slope_bias` (`d3d9.cpp:1147`). Tras el revert, GLES vuelve a ser D24S8,
  así que la escala NOMINAL es la suya.
- PERO el `r` de `glPolygonOffset` (mínima diferencia resoluble) lo implementa
  el driver Adreno para una textura `GL_DEPTH24_STENCIL8` con layout de tiles,
  mientras Metal lo implementa para 32F: el MISMO número produce un
  desplazamiento EFECTIVO distinto. Los volúmenes traen `bias=0/0` (no les
  afecta), pero los receptores coplanares SÍ usan bias (decals, marcas
  viales, quads de blob/sombra con offset): z-fight intermitente = "cosas
  sueltas" y bordes de sombra que tiemblan sobre el suelo.
- Dato de la corrida actual (§0): `bias=0/0` en 6242/6242 draws → el path
  offset estuvo FRÍO aquí. H-3 NO puede explicar los glitches DE ESTA
  corrida; solo puede explicar "cosas sueltas" coplanares en OTRAS escenas
  (carretera, pista, decals) donde `bias!=0` sí aparezca.

### Síntoma esperado (cuando aplique)

- Solo superficies COPLANARES parpadean (marcas viales, decals, parches de
  suelo) mientras volúmenes/siluetas están estables. Temblor de 1 px sobre el
  suelo con cámara estática o en movimiento lento; el quad de oscurecido
  stencil NO está implicado (esos draws llevan `bias=0/0`).

### FALSIFICADOR BARATO 3-A (coplanares vs siluetas; grep, sin rebuild)

1. `grep -o "bias=[^ ]*" round2-gameplay.log | sort | uniq -c`: hoy da
   `6242 bias=0/0` → H-3 falsificada PARA ESTA ESCENA. Repetir el grep en la
   escena donde se vean "cosas sueltas": si allí TAMPOCO hay `bias!=0`,
   H-3 queda falsificada también allí (el z-fight sería entonces H-2 o
   H-1, no offset).
2. Escena con coplanares (carretera con marcas, pista) + cámara estática:
   si SOLO esas superficies parpadean mientras volúmenes/siluetas están
   estables → H-3; si todo parpadea junto → H-2/H-1/H-4, no H-3.
3. Test-first en Linux: test CPU que afirme `bitsf(rs[depthbias])*16777216.0f`
   (`d3d9.cpp:1146`) es exactamente `×2²⁴` y que `slope/units` llegan sin
   reescala a `apply_raster` (fija la escala contra regresiones sin GL).

### DIFF MÍNIMO exacto — diagnóstico (solo `renderer_gles.cpp`, reversible, macOS intacto)

- Archivo: `host/src/gfx/renderer_gles.cpp`.
- Función: `GlesRenderer::apply_raster` (`:1458-1482`).
- Antes (`:1471-1477`):
  ```cpp
          if (!state_.raster_valid || c.depth_bias != state_.depth_bias || c.slope_bias != state_.slope_bias) {
              if (c.depth_bias != 0 || c.slope_bias != 0) {
                  glEnable(GL_POLYGON_OFFSET_FILL);
                  glPolygonOffset(c.slope_bias, c.depth_bias);  // d3d9.cpp already scales DEPTHBIAS by 2^24
  ```
- Después (SOLO diagnóstico, revertir tras medir):
  ```cpp
          if (!state_.raster_valid || c.depth_bias != state_.depth_bias || c.slope_bias != state_.slope_bias) {
              if (false) {  // diagnóstico H-3: offset forzado a off
                  glEnable(GL_POLYGON_OFFSET_FILL);
                  glPolygonOffset(c.slope_bias, c.depth_bias);  // d3d9.cpp already scales DEPTHBIAS by 2^24
  ```
  (el `else glDisable` ya existente apaga el fill; el resto de la función
  queda intacto).
- Si el temblor coplanar cesa (a cambio de posible acne en otro lado),
  confirmado. El arreglo de PRODUCCIÓN (no aplicado aquí) sería una escala
  Adreno-específica en ese mismo punto (p. ej. factor configurable),
  sin tocar `d3d9.cpp:1146` (compartido) ni Metal. Riesgo macOS: 0.
- Alternativa de diagnóstico sin código: barrer `depthbias/slopescale` del
  invitado y observar coplanares (test-first, sin rebuild).

## Verificado-idéntico en este ángulo (sin acción; constancia de cobertura)

- `compare()` 1..8 (`renderer_gles.cpp:217` ≡ `renderer_metal.mm:194-199`) y
  `stencil_op()` 1..8 (`:219-230` ≡ `:201-212`, INCR/DECR saturados vs WRAP).
- `glStencilFunc/OpSeparate(FRONT/BACK)` (`:1414-1422`) ≡
  `front/backFaceStencil` (`:1330-1342`); réplica front→back sin
  `twosidedstencilmode` en `d3d9.cpp:1135-1140` (compartido).
- `glStencilMask(write_mask)` + `read_mask` por cara ≡ `readMask/writeMask`
  por cara iguales; `ref & 0xff`; depth-off; gating de clear por `depth_`.
- `glDepthRangef(zn,zf)` (`:1026-1029`) ≡ viewport `min_z/max_z` Metal
  (`:596-599`) en el caso `0..1`; `FboKey`/attach nivel-0 sin divergencia
  funcional conocida (0 `incomplete` en logs reales).
- `prepare_draw` (`d3d9.cpp:1126-1148`): `zenable/zwriteenable/zfunc`,
  `stencilenable/fail/zfail/pass/func`, `twosided`, máscaras, `cull`,
  `DEPTHBIAS×2²⁴` (`:1146`), `SLOPESCALE` (`:1147`), `stencilref` — correcto
  y compartido (cita `docs/d3d9-shared-audit.md` §1, no se repite).
- Formato depth hoy: `GL_DEPTH24_STENCIL8` (`renderer_gles.cpp:452`) con
  cero-inicialización `GL_DEPTH_STENCIL/GL_UNSIGNED_INT_24_8` (`:459-461`)
  vs `MTLPixelFormatDepth32Float_Stencil8` (`renderer_metal.mm:135`).
  D32F NO se re-propone (revertido: doblaba ancho de banda sin mejorar
  sombras).

## Las 3 causas más probables de los glitches RESTANTES y cómo distinguirlas con UNA sola corrida

1. **Borde LESSEQUAL por precisión de CÓMPUTO fp32 (`2z-w` + `wvp` float) a ~150 m (H-2a).**
   Mueve SILUETAS al mover la cámara, con cámara estática bit-idéntico y
   pasadas 129/129 intactas. Es lo único que sobrevive a D32F + zero-init +
   H-A/H-B/H-C falsificadas en la corrida actual.
2. **Contenido inicial / plano stencil no limpiado en superficies secundarias
   (H-1 residual de `docs/audit/17-depth-stencil.md`).** Varía en ESTÁTICO
   entre arranque y régimen (primeros frames distintos, luego converge), y
   correlaciona con primer clear-con-stencil por superficie. H-2 es
   determinista desde el frame 1; H-1 no.
3. **Offset efectivo distinto en coplanares (H-3) — solo para "cosas sueltas"
   en escenas con `bias!=0`.** En la corrida actual está DESCARTADA para las
   sombras (`6242 bias=0/0`); si en la escena del glitch tampoco hay
   `bias!=0`, mirar 1–2.

**UNA sola corrida que las distingue (sin rebuild, con el binario actual):**
cámara estática 120 frames en escena con sombra lejana + coplanares, con
`MA_TRACE_TRIGGER` + capturas cada 20 frames y logcat completo:
(a) hashear capturas estáticas — si difieren entre sí en los primeros frames
y convergen → causa 2; si son bit-idénticas en estático pero mutan al mover
la cámara (últimos 20 frames en movimiento) → causa 1;
(b) `grep bias` — si hay `bias!=0` Y solo coplanares tiemblan → causa 3,
si `bias=0/0` en todo → causa 3 descartada para esa escena;
(c) `grep vpz` tras aplicar el diff de traza (único cambio) — si los frames
con glitch correlacionan con `vpz!=0/1` → H-2b, si todos son `0/1` → H-2a
pura. Tres histogramas (`hash`, `bias`, `vpz`) deciden entre las tres sin
tocar macOS.
