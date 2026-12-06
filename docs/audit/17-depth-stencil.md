# Tercer ángulo depth/stencil: z-fail que parpadea CON las dos pasadas presentes

Fecha: 2026-12-05. Rol: subagente de investigación. Repo: `/home/jesus/.src/MacAndreas`
(port MacAndreas → Android ARM64; todo el trabajo del port está SIN COMMIT).
Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2.

Restricciones respetadas: NO se ha editado ningún archivo existente, NO se ha
ejecutado `adb`, NO se ha reiniciado la app, NO se ha reconstruido el APK, NO se
ha instalado nada, NO se ha tocado hardware. NO se ha delegado. Solo comandos
de SOLO LECTURA con timeout (`git log/status`, lecturas directas; ninguna
colgada). TODO el resultado va en este archivo NUEVO.

## Punto de partida (no se repite)

- Backend conocido-bueno: `host/src/gfx/renderer_metal.mm` (macOS/Metal).
- Backend nuevo: `host/src/gfx/renderer_gles.cpp` (Android/GLES, untracked).
- Capa compartida intacta: `host/src/gfx/d3d9.cpp`, `ff.cpp`/`ff.hpp`.
- Estado heredado del coordinador: D24S8→D32FS8 se PROBÓ y se REVERTIÓ
  (hoy `renderer_gles.cpp:445` vuelve a ser `GL_DEPTH24_STENCIL8`); ya están
  integrados el arreglo `write_mask` tras `draw_light_pools`
  (`renderer_gles.cpp:798`, D-18), `glDisable(GL_DITHER)`
  (`renderer_gles.cpp:400`, D-21), cero-inicialización de niveles de textura
  color con `GL_EXT_clear_texture` (`renderer_gles.cpp:454-459`, D-02) y el
  fallback `MIRRORONCE→CLAMP_TO_EDGE` (`renderer_gles.cpp:1321`, D-22).
- `docs/d3d9-shared-audit.md` H-A/H-B/H-C quedaron FALSIFICADAS con logs
  reales: hay 249 draws `DECR/cull=2` y 246 `INCR/cull=3` (las dos pasadas
  existen), 0 `shader failed` y 0 `framebuffer incomplete`. `docs/shadow-glitch.md`
  H1 (precisión de ALMACENAMIENTO 24 vs 32 bits) quedó descartada por el ensayo
  D32F. `docs/gles-vs-metal.md` D-01..D-23 no se re-argumenta.
- Pregunta de ESTE informe: ¿qué mecanismos del path
  profundidad/stencil pueden hacer parpadear sombras z-fail AUNQUE las pasadas
  `INCR`/`DECR` existan, estén balanceadas y el estado traducido sea correcto?

## H-1 (confianza alta-media): la textura depth/stencil NUNCA se inicializa — la rama depth quedó fuera del arreglo D-02

- Qué hace Metal/macOS: `GlesRenderer` no existe allí; la referencia es
  `renderer_metal.mm:308-317` (`newTextureWithDescriptor`,
  `MTLStorageModeShared`): páginas frescas del SO, en la práctica a cero en
  el primer uso. Contenido inicial determinista.
- Qué hace Android: `GlesRenderer::create_texture`
  (`renderer_gles.cpp:428-469`). Rama color (`:448-467`): tras
  `glTexStorage2D` pone a cero TODOS los niveles con `clear_tex_image_`
  (`:454-459`, arreglo D-02). Rama depth (`:444-447`): solo
  `glTexStorage2D(t->target, 1, GL_DEPTH24_STENCIL8, w, h)` + filtros
  `NEAREST` (`:446-447`). **Ningún clear, ningún `glClearTexImage`, ningún
  `glClearBuffer*` en creación.** El contenido inicial de la textura
  `DEPTH24_STENCIL8` es memoria reciclada de Adreno: depth y stencil basura.
  El puntero `clear_tex_image_` ya existe (`:402`, `PFNGLCLEARTEXIMAGEEXTPROC`,
  log `:403`) pero solo se usa en la rama color.
- Por qué parpadea AUN con pasadas balanceadas: el stencil basura hace que el
  quad de oscurecido (test `stencil != 0`-equivalente) oscurezca píxeles que
  ningún volumen tocó → formas incorrectas. La basura depende del reciclaje
  del driver (qué textura ocupaba esas páginas: varía entre arranques,
  `Reset`/rotación, cambios de calidad que recrean `sp_create_mirror_buffers`
  y rasters de shadow-camera) → el defecto aparece/desaparece y "parpadea"
  sin que ningún estado D3D cambie. H-C (falsificada) cubría clears OMITIDOS
  por `depth_ == NULL` en el backbuffer principal; esto es DISTINTO: es el
  contenido ANTES del primer clear con stencil, más todas las superficies
  cuyo stencil NO SE LIMPIA NUNCA (el clear de shadow-camera es
  `RwCameraClear(camera, colour, 3u)` = color+Z sin bit de stencil,
  `silentpatch.cpp:3077`; cualquier raster secundario reutilizado como depth
  arrastra su stencil). También cubre reasignaciones: `destroy_texture`
  (`:471-497`) borra los FBO, pero la NUEVA textura depth vuelve a nacer con
  basura.
- Falsificador barato (sin rebuild, sin adb por mi parte; lo ejecuta el dueño):
  con cámara TOTALMENTE estática, capturar N frames consecutivos del arranque
  (o tras un `Reset`/rotación): si los píxeles con glitch DIFIEREN entre los
  primeros frames y convergen después del primer clear completo de stencil,
  es contenido inicial, no estado. Complemento: traza `[CLEAR]`
  (`renderer_gles.cpp:596-602`) buscando el PRIMER clear con bit stencil (4)
  sobre cada superficie depth distinta; toda superficie depth usada por un
  volumen ANTES de su primer clear-con-stencil confirma H-1.
- DIFF MÍNIMO exacto (solo `host/src/gfx/renderer_gles.cpp`, macOS intacto):
  - Archivo: `host/src/gfx/renderer_gles.cpp`.
  - Función: `GlesRenderer::create_texture` (`:444-447`).
  - Antes:
    ```cpp
            if (info.format == GpuFormat::depth) {
                glTexStorage2D(t->target, 1, GL_DEPTH24_STENCIL8, w, h);
                glTexParameteri(t->target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                glTexParameteri(t->target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    ```
  - Después:
    ```cpp
            if (info.format == GpuFormat::depth) {
                glTexStorage2D(t->target, 1, GL_DEPTH24_STENCIL8, w, h);
                glTexParameteri(t->target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                glTexParameteri(t->target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                if (clear_tex_image_) {
                    static const GLuint zero[1] = {0};
                    clear_tex_image_(t->tex, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, zero);
                }
    ```
  - Si `GL_EXT_clear_texture` no aceptara el formato depth en algún Adreno
    (probar: el log `:403` dice si existe la EXT, y `fbo()` gritaría
    `framebuffer incomplete` en `:975-977` si algo va mal), alternativa del
    mismo tamaño y mismo archivo: tras crear el FBO en `fbo()` (`:959-984`),
    un `glClearBufferfi(GL_DEPTH_STENCIL, 0, 1.0f, 0)` único la primera vez
    que se crea cada FBO con depth (guardar un `std::set<GLuint>` o flag en
    el `FboKey`). En ambos casos: toca SOLO `renderer_gles.cpp` → riesgo
    macOS = 0 por construcción.

## H-2 (confianza media): precisión de CÓMPUTO `2z-w` fp32 + `glDepthRangef` float vs viewport Metal en double (NO es H1)

- Qué hace Metal/macOS: el vértice sale de `vs_main()` (`ff.cpp:733-763`) y
  `o.pos` va directo a `[[position]]` (`ff.cpp:699-700`:
  `float4 pos [[position]]`); el mapeo z lo hace el HW con `MTLViewport`
  `znear/zfar` en DOUBLE (`renderer_metal.mm:596-599`, seteado en `:600-604`).
- Qué hace Android: el MISMO `vs_main()` compartido, pero el epílogo GLSL
  remapea (`renderer_gles.cpp` vía `ff.cpp:1117-1118`):
  `gl_Position = float4(o.pos.x, -o.pos.y, 2.0 * o.pos.z - o.pos.w, o.pos.w);`
  en `highp` (= fp32, `ff.cpp:964-965`), y el HW mapea con
  `glDepthRangef(zn, zf)` en FLOAT (`renderer_gles.cpp:1005-1016`,
  `set_viewport`, cacheado en `state_.depth_range` `:935`).
  Es UNA operación fp32 extra (`2z-w`) + un mapeo de viewport en float,
  frente a cero operaciones extra + mapeo en double en Metal.
  Esto es precisión de CÓMPUTO, no de almacenamiento: el ensayo D32F (H1)
  no la toca, por eso H1 pudo fallar y H-2 seguir en pie.
- Por qué parpadea AUN con pasadas balanceadas: z-fail decide INCR/DECR por
  `depth_func = LESSEQUAL(4)` en el borde exacto volumen-vs-escena
  (`d3d9.cpp:1126-1128`, `apply_depth_stencil` `:1406-1409`). A ~150 m
  (`shadow_distance` ×4, `project2dfx.cpp:203,299`) 1 ulp de fp32 en el
  borde cambia fail→pass en píxeles de silueta. Con cámara ESTÁTICA el error
  es determinista (forma estable, quizá 1 px desplazada); con cámara EN
  MOVIMIENTO el conjunto de píxeles-borde cambia por frame → parpadeo de
  silueta aunque `INCR`/`DECR`/`cull`/`ref`/`masks` sean perfectos.
- Falsificador barato: (1) cámara estática 60 frames: si los frames son
  bit-idénticos entre sí pero el glitch aparece/muta AL MOVER la cámara
  (sobre todo en siluetas de sombra a >50 m), apunta a H-2 y no a H-1/H-4
  (que varían también en estático). (2) Diagnóstico sin tocar semántica:
  fijar `project2dfx.shadow_distance = 1.0` (rango 40 m, vainilla): si el
  parpadeo de silueta se reduce ~4× con la distancia, es borde de precisión
  de cómputo/proyección, no estado.
- DIFF MÍNIMO exacto — diagnóstico primero (mismo archivo, reversible,
  macOS intacto):
  - Archivo: `host/src/gfx/renderer_gles.cpp`.
  - Función: `GlesRenderer::trace_draw` (`:1568-1587`, solo traza) o
    `set_viewport` (`:1005-1016`).
  - Opción diagnóstico (antes/después en `trace_draw`, sin cambiar render):
    ```cpp
    // Antes (línea ~1574): la línea [DRAW] no muestra min_z/max_z.
    // Después: añadir al fprintf " vpz=%g/%g", c.viewport.min_z, c.viewport.max_z
    ```
    para correlacionar frames con glitch contra rangos estrechos/invertidos.
  - No se propone diff de producción para H-2 en este informe: invertir el
    mapeo (reversed-Z) exigiría voltear `compare()` (`:217`) y el epílogo
    (`ff.cpp:1118`, COMPARTIDO con Metal) → prohibido por riesgo macOS.
    Si el diagnóstico confirma, el arreglo real pertenecerá a pasar los
    volúmenes a two-sided (una sola pasada, sin borde INCR/DECR) y eso es
    decisión del coordinador, no de este informe.

## H-3 (confianza media-baja): `glPolygonOffset` + bias ×2²⁴ sobre depth-TEXTURA Adreno vs `setDepthBias` sobre 32F Metal

- Qué hace Metal/macOS: `setDepthBias:c.depth_bias slopeScale:c.slope_bias`
  (`renderer_metal.mm:637-641`) sobre `Depth32Float_Stencil8`
  (`renderer_metal.mm:135,1225-1226`); la escala la define el driver para
  depth flotante.
- Qué hace Android: `glPolygonOffset(c.slope_bias, c.depth_bias)`
  (`renderer_gles.cpp:1445-1447`, con `glEnable/glDisable(GL_POLYGON_OFFSET_FILL)`
  en `:1446-1449`, cacheado en `state_.depth_bias/slope_bias` `:943-944`)
  con `c.depth_bias = bitsf(rs[depthbias]) * 16777216.0f`
  (`d3d9.cpp:1146`, escala ×2²⁴ correcta para 24 bits FIJOS). Tras el revert,
  el GLES vuelve a ser D24S8, así que la escala nominal es la suya; PERO el
  `r` de `glPolygonOffset` (mínima diferencia resoluble) lo implementa el
  driver Adreno para una textura `GL_DEPTH24_STENCIL8` con su layout de
  tiles, mientras Metal lo implementa para 32F: el MISMO número produce un
  desplazamiento EFECTIVO distinto. Los volúmenes traen `bias=0/0` (no les
  afecta), pero los receptores coplanares SÍ usan bias (decals, marcas
  viales, quads de blob/sombra con offset): z-fight intermitente =
  "cosas sueltas" y bordes de sombra que tiemblan sobre el suelo.
- Falsificador barato: escena con coplanares (carretera con marcas, pista)
  + cámara estática: si SOLO esas superficies parpadean mientras los
  volúmenes/siluetas están estables, es H-3 y no H-1/H-2. Diagnóstico de 1
  línea (reversible): forzar offset off y observar si el temblor coplanar
  cesa (a cambio de acne en otro lado).
- DIFF MÍNIMO exacto — diagnóstico (solo `host/src/gfx/renderer_gles.cpp`,
  función `GlesRenderer::apply_raster`, `:1431-1455`, macOS intacto):
  ```cpp
  // Antes (:1444-1450):
          if (!state_.raster_valid || c.depth_bias != state_.depth_bias || c.slope_bias != state_.slope_bias) {
              if (c.depth_bias != 0 || c.slope_bias != 0) {
                  glEnable(GL_POLYGON_OFFSET_FILL);
                  glPolygonOffset(c.slope_bias, c.depth_bias);  // d3d9.cpp already scales DEPTHBIAS by 2^24
  // Después (SOLO diagnóstico, revertir tras medir):
          if (!state_.raster_valid || c.depth_bias != state_.depth_bias || c.slope_bias != state_.slope_bias) {
              if (false) {  // diagnóstico H-3: offset forzado a off
                  glEnable(GL_POLYGON_OFFSET_FILL);
                  glPolygonOffset(c.slope_bias, c.depth_bias);  // d3d9.cpp already scales DEPTHBIAS by 2^24
  ```
  Si se confirma, el arreglo de producción (no aplicado aquí) sería una
  escala Adreno-específica en ese mismo punto (p. ej. factor configurable),
  sin tocar `d3d9.cpp:1146` (compartido) ni Metal.

## H-4 (confianza baja, se cita por ser barata de descartar): `glClearBufferfi` combinado bajo scissor en D24S8-TEXTURA vs clear por triángulo de Metal

- Qué hace Metal/macOS: el clear es UN triángulo fullscreen con
  `clear_depth_state` (`renderer_metal.mm:1300-1312`: depth `Always`+write,
  stencil `REPLACE/ALWAYS`, `write_mask 0xff`) + `setStencilReferenceValue`
  (`:464`), recortado por scissor por rect (`:486-489`). Un solo draw fija
  color+depth+stencil a la vez.
- Qué hace Android: `GlesRenderer::clear` (`renderer_gles.cpp:591-644`) abre
  máscaras (`glColorMask/glDepthMask TRUE`, `glStencilMask(0xff)`, `:607-610`),
  fija scissor por rect (`set_scissor`, `:624`) y emite HASTA DOS clears por
  rect: color (`glClearBufferfv`, `:626`) y depth/stencil
  (`glClearBufferfi` combinado si ambos `:629`, o `fv`/`iv` separados
  `:631-634`). Sobre `DEPTH24_STENCIL8` como TEXTURA (no renderbuffer) en
  Adreno tiled, el plano stencil del `fi` combinado bajo scissor es el punto
  de riesgo: si el driver resolviera un plano y no el otro fuera del scissor,
  quedarían REGIONES con stencil rancio → el quad oscurece por regiones
  (formas incorrectas por bloques) aunque los clears "pasen".
- Falsificador barato: forzar el clear de depth/stencil a target COMPLETO
  (ignorar `rects` solo para `want_depth||want_stencil`) una build de prueba;
  si los bloques incorrectos desaparecen, es H-4. Traza `[CLEAR]` ya emite
  `flags/rects/vp/rt/depth` (`:596-602`): buscar frames con glitch donde el
  clear de stencil venga con `rects>0` (scissored) frente a `rects=0`.
- DIFF MÍNIMO exacto — diagnóstico (solo `host/src/gfx/renderer_gles.cpp`,
  función `GlesRenderer::clear`, `:616-643`, macOS intacto):
  ```cpp
  // Antes (:616):  auto clear_rect = [&](Rect r) {
  // Después (SOLO diagnóstico): si want_depth || want_stencil, no recortar
  // contra los rects del invitado sino contra el área completa:
  // dentro de clear_rect, anteponer: if (want_depth || want_stencil) r = area;
  ```
  (una línea efectiva; revertir tras medir; si confirma, la versión de
  producción separaría `fi` en `fv+iv` o expandiría solo el plano stencil,
  siempre dentro de `clear()`).

## Verificado-idéntico en este ángulo (sin acción; constancia de cobertura)

- `compare()` 1..8 (`renderer_gles.cpp:217` ≡ `renderer_metal.mm:194-199`) y
  `stencil_op()` 1..8 (`:219-230` ≡ `:201-212`, con `INCR/DECR` saturados vs
  `WRAP` 7/8 correctos).
- `glStencilFunc/OpSeparate(FRONT/BACK)` (`:1414-1422`) ≡
  `front/backFaceStencil` (`:1330-1342`); réplica front→back sin
  `twosidedstencilmode` en `d3d9.cpp:1135-1140` (compartido).
- `glStencilMask(write_mask)` única + `read_mask` por cara (`:1416-1422`) ≡
  `readMask/writeMask` por cara iguales (`:1337-1338`); D3D9 tiene una sola
  máscara: correcto.
- `ref & 0xff` en ambos (`:1402` ≡ `:584`); depth-off
  (`glDisable+glDepthMask(FALSE)` `:1410-1412` ≡ `Always+writeEnabled=NO`
  `:1326-1329`); sin depth, descriptor a cero en ambos (`:1401` ≡ `:1314-1318`).
- Gating de clear por `depth_` (`:594-595` ≡ `:449-450`); orden
  blend→depth/stencil→raster irrelevante en GL; caché `State` (`:917-937`)
  coherente tras `clear` (`depth_valid=false`), pools (con fix `:798`) y
  `show()` (`:1532`).
- `glDepthRangef(zn,zf)` (`:1011-1015`) ≡ viewport `min_z/max_z` Metal
  (`:596-599`); `FboKey`/attach nivel-0 (`:955-984`) y `GL_DEPTH_STENCIL_ATTACHMENT`
  (`:971`) sin divergencia funcional conocida (0 `incomplete` en logs reales).

## Las 3 causas más probables NO cubiertas por documentos previos

1. **Contenido inicial basura de la textura depth/stencil (H-1):** es el único
   mecanismo restante que altera el test del quad SIN tocar ningún estado y
   que el arreglo D-02 NO cubrió (solo tocó color). Encaja con parpadeo
   ligado a arranque/`Reset`/reciclaje Adreno y con superficies secundarias
   (shadow-camera `flags=3` sin bit stencil) que nunca se limpian.
2. **Borde LESSEQUAL volumen-vs-escena por precisión de CÓMPUTO fp32+float
   (H-2):** sobrevive al ensayo D32F porque no es almacenamiento; mueve
   píxeles de silueta al mover la cámara a ~150 m. Se distingue de H-1 con el
   test de cámara estática (idéntico → H-2 posible; distinto → H-1/H-4).
3. **Offset de polígono efectivo distinto en Adreno-D24S8-textura vs
   Metal-32F (H-3):** no afecta a los volúmenes (`bias=0`) sino a coplanares
   y bordes apoyados en suelo ("cosas sueltas"), el resto del síntoma
   reportado. Un barrido on/off de 1 línea lo confirma o lo mata en una
   sola sesión.
