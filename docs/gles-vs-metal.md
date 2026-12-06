# Inventario sistemático de divergencias Metal ↔ GLES

Fecha: 2026-12-05. Rol: subagente de investigación (Agente A).
Repo: `/home/jesus/.src/MacAndreas` (port a Android ARM64; todo el trabajo sin commit).

Comparación función por función entre el backend conocido-bueno
`host/src/gfx/renderer_metal.mm` (1473 líneas) y el backend nuevo
`host/src/gfx/renderer_gles.cpp` (1697 líneas, archivo nuevo sin commit).
Código compartido consultado: `host/src/gfx/d3d9.cpp`, `ff.cpp`/`ff.hpp`,
`sm_msl.cpp`, `formats.cpp`, `bc_decode.cpp`, `d3d9_defs.hpp`.
Contexto previo: `docs/shadow-glitch.md` (sus H1–H5 se reutilizan donde aplica).

Convenciones de cita: `metal:<línea>` = `renderer_metal.mm`,
`gles:<línea>` = `renderer_gles.cpp`, `d3d9:<línea>` = `d3d9.cpp`,
`ff:<línea>` = `ff.cpp`. Los diffs propuestos son SOLO propuestos (este rol
no edita nada).

Estado de partida: el cambio D24S8→D32FS8 ya está aplicado en
`gles:439-444` (`GL_DEPTH32F_STENCIL8`, igual que
`MTLPixelFormatDepth32Float_Stencil8` en `metal:135,1225-1226`).
El gran artefacto cian/negro desapareció con los mods desactivados; quedan
parpadeo / formas incorrectas en sombras y "cosas sueltas".

---

## 1. create/destroy_texture

### D-01. Niveles de mipmap: GLES recorta, Metal no (divergencia real, impacto nulo conocido)
- (a) Metal (`metal:308-310`): `mipmapLevelCount = max(info.levels, 1)`, sin
  recorte al máximo teórico. Con `width=height=1, levels=5` pide 5 niveles de
  1×1 (el driver puede fallar → `metal:322-324` log + textura nil → draws
  posteriores se saltan).
- (b) GLES (`gles:431-435`): calcula `max_levels` y recorta con
  `clamp(levels, 1, max_levels)`. Siempre crea algo válido.
- (c) Síntoma: ninguno en el juego (`d3d9:1713-1715` siempre pide
  `levels ≤ full_mip_count`). Solo difiere el modo de fallo ante entradas
  patológicas.
- (d) Confianza: alta (el código diverge) / nula como causa visual.
- (e) Diff: ninguno (no tocar; el comportamiento GLES es el más robusto).
- (f) Prueba: inspección; sin síntoma en hardware esperado.

### D-02. Memoria de textura sin inicializar: `glTexStorage2D` no pone a cero (CANDIDATO A FLICKER)
- (a) Metal: `newTextureWithDescriptor` con `MTLStorageModeShared` para
  texturas normales (`metal:311-317`). En la práctica son páginas frescas a
  cero; además el path de muestreo con mipmaps solo se activa con
  `mipmapLevelCount > 1` (`metal:572`) y el juego sube todos los niveles que
  declara (`d3d9:510-530` + autogen en `d3d9:527-529`).
- (b) GLES (`gles:439-454`): `glTexStorage2D` reserva pero **no inicializa**.
  El driver Adreno reutiliza memoria: cualquier nivel/rango nunca subido
  contiene basura. Casos que dejan niveles sin subir: textura con
  `levels>1` donde el juego solo bloquea/desbloquea el nivel 0 sin
  `AUTOGENMIPMAP` (el `generate_mipmaps` solo se llama desde
  `d3d9:527-529` y `d3d9:598-601`); `upload()` GLES para BC (`gles:499-504`)
  y BGRA (`gles:506-524`) solo escribe el nivel que se le pide.
  En cuanto un sampler usa filtro con mipmap (`k.mip != 0`, `gles:1316-1320`)
  y el LOD cae en un nivel sin subir → color/alpha basura que **cambia con
  la distancia de cámara (parpadeo) y deforma quads con alpha-test**
  (sombras estáticas/almacenadas, `ff:361-363,664-666`: comparan
  `round(cur.a*255)` contra `u.fog.w`; con alpha basura el recorte es
  arbitrario → "formas incorrectas").
- (c) Síntoma esperado: shimmer/parpadeo en superficies mipmapeadas y en
  quads de sombra por alpha-test; "cosas sueltas" (cualquier textura con
  mips a medio subir). Varía con la cámara entre frames → parpadeo aunque
  los estados stencil/depth estén perfectos.
- (d) Confianza: **media-alta** como mecanismo; media como causa raíz de
  este caso concreto (depende de qué texturas deja el juego a medio subir;
  las de TXD suelen subir la cadena completa).
- (e) Diff mínimo propuesto (diagnóstico primero, en `renderer_gles.cpp`):
  forzar `mipmapped=false` en `GlesRenderer::sampler` para confirmar:
  ```cpp
  // Antes (gles:1291-1296):
      GLuint sampler(const SamplerDesc& desc, bool mipmapped) {
          SamplerDesc k = desc;
          if (!mipmapped) {
  // Después (SOLO diagnóstico):
      GLuint sampler(const SamplerDesc& desc, bool mipmapped) {
          SamplerDesc k = desc;
          (void)mipmapped;  // diagnóstico: desactiva todo filtrado mipmap
          {   // cae al mismo camino que !mipmapped:
  ```
  es decir, tratar siempre `k.mip = 0; k.max_mip_level = 0;`. Si el
  parpadeo de texturas/sombras desaparece (a cambio de aliasing), confirmado.
  Arreglo definitivo (si se confirma): en `create_texture`, tras
  `glTexStorage2D`, subir un nivel 0 a cero o limitar `levels` a los niveles
  realmente subidos; alternativa: `glGenerateMipmap` tras cada `upload` de
  nivel 0 cuando `info.levels > 1` y no hay autogen (cuidado: pisa niveles
  superiores que el juego sí subió después; mejor cero-inicializar en
  `create_texture`).
- (f) Prueba que la confirmaría: con `MA_TRACE_TRIGGER` + captura, comparar
  frames con/sin el parche diagnóstico; el `[DRAW]` no cambia (mismo estado)
  pero el shimmer desaparece. En laboratorio Linux (sin GL): test unitario
  que afirme que toda textura con `levels>1` y sampler mipmapeado recibe
  `upload` en todos los niveles o `generate_mipmaps` (instrumentar
  `d3d9:510-530` con un contador por nivel).

### D-03. Swizzle BGRA y `opaque` (verificado idéntico, sin acción)
- Metal: textura nativa `BGRA8Unorm` + `sample_view` con alfa→1 solo si
  `opaque` (`metal:325-333`). GLES: bytes BGRA tal cual + `GL_TEXTURE_SWIZZLE_R/B`
  cruzados (`gles:447-450`) + `GL_TEXTURE_SWIZZLE_A=GL_ONE` si `opaque`
  (`gles:451-453`). Matemáticamente equivalente.
- `d3d9:1730` marca `opaque` para `x8r8g8b8/r5g6b5/x1r5g5b5` (todos pasan por
  `convert_to_bgra8` con `a=255` de todos modos). Sin divergencia.

### D-04. Cube + depth (verificado, sin acción)
- Ambos ignoran cara/nivel de profundidad: Metal fija toda la textura depth
  (`metal:1099-1106`, sin level/slice); GLES adjunta `GL_TEXTURE_2D, level 0`
  siempre (`gles:955`). El juego nunca usa depth cúbica ni niveles >0
  (`target_of`, `d3d9:710-715`, solo color lleva cara/nivel). Sin divergencia
  práctica. Si algún día hay depth cúbica, GLES la adjuntaría mal (target
  fijo 2D).

### D-05. destroy_texture (verificado equivalente)
- Metal difiere la destrucción al completar el serial (`metal:337-343`,
  `retire`). GLES borra FBOs que referencian el nombre (`gles:463-469`),
  resetea `bound_fbo_` (`gles:470-472`) y purga la caché `state_.textures`
  contra reutilización de nombres GL (`gles:477-481`, con comentario
  explícito del modo de fallo "muestreo de textura 0 / geometría plana").
  Semántica GL (refcount implícito) cubre el vuelo. Sin divergencia.

---

## 2. upload / generate_mipmaps / read_back / stretch / conversión BC

### D-06. Decodificación BC por CPU vs nativa (verificado equivalente salvo ±1 LSB)
- Metal declara `BC1/2/3_RGBA` (`metal:132-134`) y deja el decode al hardware.
- GLES decodifica en CPU (`gles:499-504` → `decode_bc`, verificado
  `bc_decode.cpp:25-80`: modo 3-colores+transparente de BC1 cuando
  `c0<=c1`, alfa explícita BC2, alfa interpolada BC3; `expand565` con
  replicación de bits igual que D3D). DXT2/DXT4 (premultiplicados) decodifican
  igual que DXT3/DXT5, que es lo correcto (los valores almacenados ya vienen
  multiplicados).
- Nit: la interpolación entera `(wa*a+wb*b)/div` trunca igual que la fórmula
  de la spec; el HW puede redondear distinto en el último bit. Efecto máximo
  ±1 LSB, estático (no parpadea). Confianza baja como causa. Sin diff.

### D-07. `UNPACK_ALIGNMENT` queda a 1 para siempre (verificado inocuo)
- GLES fija `GL_UNPACK_ALIGNMENT=1` en cada `upload` (`gles:498`) y nunca lo
  restaura; `UNPACK_ROW_LENGTH` sí se restaura a 0 (`gles:502,509`). Como cada
  `upload` lo fija antes de usarlo y nada más consume estado UNPACK, es
  seguro. Metal no tiene pixel-store. Sin divergencia.

### D-08. `generate_mipmaps` (verificado equivalente)
- Metal: blit `generateMipmapsForTexture` (`metal:811-814`). GLES:
  `glGenerateMipmap` en `kScratchUnit` (`gles:815-819`). En texturas
  `bgra_storage` el promedio se hace sobre slots RGBA con bytes cruzados y
  el swizzle se aplica al muestrear → resultado idéntico al nativo. Cubos OK
  en ambos. Sin divergencia.

### D-09. `read_back`: orientación de filas (verificado idéntico)
- Ambos copian fila r → fila r sin voltear (`metal:841-844`,
  `gles:831-842` con des-cruce R/B según `bgra_storage`, `gles:835-840`).
  Es correcto en ambos porque el VS GLES espeja Y (`ff:1117-1118`), de modo
  que la fila D3D r vive en la fila de memoria r en los dos backends, y
  `glReadPixels` lee en orden de memoria. Capturas PNG: ambas fuerzan
  `a=255` (`metal:946-948`, `gles:1587-1592`) y deshacen el cruce GLES.
  Sin divergencia.

### D-10. `stretch`: quad-shader (Metal) vs `glBlitFramebuffer` (GLES) (verificado equivalente)
- Guardas idénticas (solo bgra8, `metal:761-764`, `gles:792-794`).
- Filtro: Metal sampler `mag/min = linear|nearest` sin mipmaps (`metal:795-798`);
  GLES `GL_LINEAR/GL_NEAREST` (`gles:805-806`). Mismo resultado.
- Coordenadas: Metal convierte filas D3D→NDC (`metal:785-792`) con viewport
  de tamaño destino; GLES pasa rects D3D como coords GL de blit. En ambos la
  convención "fila D3D r = fila de memoria r" hace que el blit copie las
  filas correctas con cualquier par de tamaños (el blit GL copia por
  coordenadas de píxel y ambas caras usan el mismo convenio).
- Estado: GLES desactiva `SCISSOR_TEST` durante el blit (`gles:804-807`) e
  invalida `bound_fbo_` (`gles:808`); Metal usa encoder fresco (scissor por
  defecto = target completo) sobre un `bound_` ya reseteado por
  `end_encoder`. Mismo resultado.
- Sin divergencia funcional. Nota diagnóstica (ya cubierta en H2 de
  `docs/shadow-glitch.md`): ante FBO incompleto GLES salta en silencio y
  Metal fallaría el encoder; mismo resultado visual (draw omitido).

---

## 3. clear()

### D-11. Gating, máscaras y rects (verificado idéntico)
- Ambos solo limpian color si hay color, y depth/stencil si hay depth
  (`metal:448-450`, `gles:580-582`).
- GLES fija `glColorMask(ALL)+glDepthMask(TRUE)+glStencilMask(0xff)` antes
  (`gles:594-596`) — necesario porque `glClearBuffer*` respeta las máscaras
  — e invalida `write_mask=0xff` + `depth_valid=false` (`gles:597-598`),
  forzando reemisión; no toca `blend_color`/`stencil_ref` porque el clear GL
  no altera ese estado. Metal reemite todo vía `bound_` reseteado
  (`metal:499`) + `setStencilReferenceValue` (`metal:464`). Equivalente.
- Recorte por `viewport` + intersección de rects idéntico (`metal:476-497`,
  `gles:601-630`). Sin divergencia.

---

## 4. draw()

### D-12. Tablas de estado (verificado idéntico — no re-arreglar)
| Concepto | Metal | GLES |
|---|---|---|
| `compare 1..8` | `metal:194-199` (`f-1`, Always si fuera de rango) | `gles:217` (`GL_NEVER+(f-1)`) |
| `stencil_op 1..8` | `metal:201-212` (Clamp/Wrap) | `gles:220-230` (`INCR/DECR/WRAP`) |
| doble cara | `front/backFaceStencil` `metal:1330-1342`, réplica si no `twosided` (`d3d9:1135-1140`) | `glStencil*Separate(FRONT/BACK)` `gles:1400-1405` |
| máscaras | `readMask/writeMask` por cara, iguales `metal:1337-1338` | `glStencilMask` única + `read_mask` por cara `gles:1400-1406` (D3D9 tiene una sola máscara: correcto) |
| depth off | `Always + writeEnabled=NO` `metal:1323-1329` | `glDisable + glDepthMask(FALSE)` `gles:1395-1396` |
| sin depth | descriptor a cero `metal:1315-1318` | desc a cero `gles:1385` |
| stencil ref | `& 0xff` `metal:584` | `& 0xff` `gles:1386,1398` |
| cull cw/ccw/none | `Front/Back/disable` `metal:622-624` | `glCullFace(FRONT/BACK)/disable` `gles:1417-1425` |
| winding | `Clockwise` una vez `metal:626-628` | `CCW` una vez `gles:397` — equivalente porque el VS GLES espeja Y (`ff:1118`), lo que invierte el winding |
| bias | `setDepthBias:bias slopeScale:slope` `metal:637-641` | `glPolygonOffset(slope, bias)` `gles:1431` (orden correcto; `d3d9:1146` ya escala `DEPTHBIAS×2^24`) |
| `write_mask` | bits→`MTLColorWriteMask` `metal:224-231`, `1213` | bits→`glColorMask` `gles:1379` |
| textura ausente en stage declarado | salta el draw `metal:564-566` | salta el draw `gles:683-684` |
| fan | expansión a triángulos `metal:652-687` | `GL_TRIANGLE_FAN` nativo `gles:232-241,715-733` (mismo orden de vértices; `baseVertex` en ambos) |
| attrs `d3dcolor`/enteros | `BGRA8Norm` HW `metal:147` + `UChar4/ShortN` sin normalizar `metal:148-150` | `RGBA8Norm` + `.zyxw` en shader (`ff:1112-1113`) + `IFormat` con `uvec/ivec` (`gles:166-175`, `ff:1001-1008`) |
| viewport z | `znear/zfar` directos `metal:596-599` | `glDepthRangef(min,max)` `gles:995-999` + VS que remapea `[0,1]→[-1,1]` (`ff:1118`): neto `[minz,maxz]` en ambos |
| viewport/scissor Y | origen arriba nativo | se pasa `y` D3D tal cual a GL (`gles:989-1008`) — correcto por el espejo del VS (fila D3D r = fila memoria r) |

### D-13. `wireframe` ignorado en GLES (hueco real, sin fix en ES)
- Metal hornea `fill` (líneas vs relleno) en el PSO (`metal:625,633-636`).
- GLES `apply_raster` (`gles:1415-1439`) solo gestiona cull y polygon offset;
  `c.wireframe` (`d3d9:1145`) no se usa. OpenGL ES no tiene `glPolygonMode`,
  así que no hay diff de 1 línea: habría que partir triángulos o usar otro
  programa. El juego casi nunca dibuja sombras en wireframe (ya citado en
  `docs/shadow-glitch.md`). Confianza alta del hueco / baja como causa.
  Prueba: forzar `fillmode=2` en el juego y comparar captura macOS vs Android.

### D-14. `stride == 0` en draws residentes (divergencia teórica, sin caso en el juego)
- Metal: stride 0 = atributo constante (`MTLVertexStepFunctionConstant`,
  `metal:1201-1204`). GLES: `stride ? : 16` al enlazar (`gles:655`).
- `d3d9` nunca emite stride 0 (`stream_strides` viene de `SetStreamSource`;
  los draws UP usan el stride real, `d3d9:1419-1420,1457-1458`). Confianza
  baja. Sin diff (solo documentar).

---

## 5. set_targets / bind_targets / FBO

### D-15. Clave de caché sin cara/nivel de depth (igual en ambos, sin acción)
- GLES: `FboKey{color, face, level, depth}` (`gles:333-337,975`) — sin cara ni
  nivel de depth; adjunta depth como `GL_TEXTURE_2D` nivel 0 (`gles:955`).
- Metal: ignora igualmente nivel/cara de depth (`metal:1099-1106`).
- El juego solo usa depth en nivel 0 (`d3d9:710-715`). Sin divergencia práctica.

### D-16. FBO solo-depth (verificado equivalente)
- GLES: `glDrawBuffers(GL_NONE)` (`gles:951-953`). Metal: fija
  `renderTargetWidth/Height` (`metal:1107-1110`). Mismo resultado.

### D-17. Rebind tras `show()`/`read_back()`/`stretch()` (verificado correcto)
- `show()` deja `bound_fbo_=0` (`gles:1498`); `stretch()` lo invalida
  (`gles:808`); `read_rgba` restaura el READ al FBO enlazado (`gles:1546`).
  El siguiente `bind_targets` reenlaza por desigualdad de clave
  (`gles:980-985`). Sin divergencia (el caso `bound_fbo_ == ~0u` en
  `read_rgba` restaura READ a 0, pero el siguiente `bind_targets` fija
  `GL_FRAMEBUFFER` completo, que cubre READ+DRAW).

---

## 6. draw_light_pools / kPoolVs / kPoolFs

### D-18. PÉRDIDA DE `write_mask` TRAS LOS POOLS — bug real de caché (EL MÁS SÓLIDO DE ESTE INFORME)
- (a) Metal (`metal:719-758`): crea un encoder fresco **sin tocar `bound_`**
  (usa `enc` local). Al terminar, el siguiente `draw()` pasa por
  `ensure_encoder`, que resetea `bound_` (`metal:1112-1114`): todo el estado
  (incluida la máscara de escritura) se reemite. Los pools mezclan
  `RGB` sin alfa (`metal:1269`) solo durante su encoder.
- (b) GLES (`gles:783`): tras fijar `glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_FALSE)`
  (`gles:778`) hace `state_ = State{...}` **cuya `write_mask` por defecto es
  `0xff`**, es decir, la caché cree que están habilitados los 4 canales
  cuando en GL el alfa sigue enmascarado. El siguiente `apply_blend` con
  `write_mask == 0xff` (`gles:1378-1381`) **no reemite `glColorMask`** y el
  alfa queda congelado hasta que aparezca un draw con `write_mask != 0xff`.
  El resto del reset sí es correcto (`blend_valid/depth_valid/raster_valid/
  viewport/scissor` se invalidan; `stencil_ref=~0u` fuerza reemisión;
  `blend_color=-1` fuerza reemisión; `bound_uniforms_` es por contenido y
  sigue válido; `bind_unit0` actualiza la unidad 0, las 1–7 no se tocaron).
- (c) Síntoma esperado: todo draw posterior con `write_mask=0xf` no escribe
  alfa en el backbuffer (difiere de Metal/macOS, que sí la escribe). Afecta a
  cualquier mezcla que lea alfa destino (`srcalphasat = D3D 11`,
  `normalize_blend` en `ff:300-308` lo conserva como `srcalpha/invsrcalpha`
  solo para los casos both*; el `GL_SRC_ALPHA_SATURATE` (`gles:201`) sí lee
  `dst.a`) y a pasadas que propaguen `dst.a` (p. ej. quads de sombra/oscuro
  que modulan por alfa). Encaja con "sombras con formas incorrectas" y
  "cosas sueltas" **mientras Project2DFX esté activo** (los pools solo se
  ejecutan vía `render_pools`, `d3d9:3002-3014`, con guarda
  `render_target == backbuffer && depth == auto_depth`).
  NO explica glitches con todos los mods desactivados (sin pools no hay
  corrupción), luego es causa parcial, no total.
- (d) Confianza: **alta** de que el bug existe (inspección directa
  GL-real vs caché); **media** de que explique los glitches actuales.
- (e) Diff mínimo propuesto en `renderer_gles.cpp`, función
  `GlesRenderer::draw_light_pools`, zona `gles:775-783`:
  ```cpp
  // Antes:
          glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
          glDisable(GL_DEPTH_TEST);
          ...
          state_ = State{.program = state_.program, .vao = state_.vao};
  // Después (opción A, 1 línea: restaurar el estado GL al valor que la caché afirma):
          glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
          glDisable(GL_DEPTH_TEST);
          ...
          glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);  // <-- añadir
          state_ = State{.program = state_.program, .vao = state_.vao};
  ```
  (Opción B equivalente: `state_` con `write_mask` imposible + reemisión
  incondicional; la A es menor y mantiene el invariante
  "caché == GL real".)
- (f) Prueba que la confirmaría: traza `[DRAW]`/`[CLEAR]` con
  `MA_TRACE_TRIGGER` en una escena con pools + draws con `mask=f` después:
  hoy el alfa del backbuffer no cambia tras los pools; con el parche, un
  `read_back` del backbuffer tras esos draws muestra alfa actualizado.
  Test de regresión en Linux: extraer la lógica de caché `State` y afirmar
  que tras simular `draw_light_pools` ningún campo de caché difiere del
  estado GL simulado.

### D-19. Matemática de pools idéntica (verificado, sin acción)
- Muestreo: `texelFetch` + sampler nearest (`gles:122-125,774`) ≡
  `depth2d<float>.read` (`metal:86-94,753`). Umbral `0.9999999` (`gles:129`,
  `metal:94`), `pool_world`/`pool_neighbour` (`gles:117-125`,
  `metal:81-89`), falloff/ground/wall/fog (`gles:139-152`,
  `metal:103-116`) iguales término a término. Las convenciones de
  coordenadas difieren por API (`gl_FragCoord` con Y hacia arriba vs
  `in.pos` con Y hacia abajo; `kPoolVs` niega Y en `gles:101` mientras
  `pool_vs` no lo hace en `metal:75`) pero cada backend es internamente
  consistente (el quad es fullscreen en ambos: la negación no cambia la
  cobertura). Mezcla `ONE,ONE` + máscara RGB (`gles:775-778`,
  `metal:1270-1275`) y ausencia de depth/stencil en la pasada
  (FBO sin depth en GLES `gles:760-762`; encoder sin anexo depth en Metal)
  equivalentes. Sin divergencia.

---

## 7. present() / show()

### D-20. Presentación (verificado equivalente)
- Letterbox `scale=min(sw/w, sh/h)` idéntico (`metal:903-906`,
  `gles:1504-1508`). Quads: `QuadU{{-1,1,1,-1},{0,0,1,1}}` (`metal:908`) ≡
  `glUniform4f(quad_dst,-1,1,1,-1)` + `(quad_src,0,0,1,1)` (`gles:1521-1522`):
  la fila 0 de memoria (fila D3D 0) arriba en ambas pantallas según la
  convención NDC de cada API. Filtro lineal + clamp en ambos (`metal:911-914`,
  `gles:1341-1346,1523`). Limpieza a negro + `eglSwapBuffers` vs
  `presentDrawable` equivalentes. Reset de estado completo tras presentar
  (`state_ = State{...}` en `gles:1516`, `bound_` vía `end_encoder` en Metal).
  Sin divergencia. (El `show()` GLES cachea viewport/scissor del letterbox
  de forma consistente con el GL real; el primer draw del frame siguiente
  los reemite por comparación.)

---

## 8. Estado GL inicial vs Metal

### D-21. `GL_DITHER` habilitado por defecto en GLES; Metal no tramita (diferencia real, efecto menor)
- (a) Metal: sin estado de dither (la API no lo tiene).
- (b) GLES: el ctor no lo desactiva (`gles:341-410`); el valor por defecto GL
  es habilitado. Tramita el color de 8 bits (cielo, niebla, degradados).
- (c) Síntoma: ruido estático de ±1 LSB en degradados; NO parpadea por sí
  solo (el patrón es fijo), pero suma "suciedad" sobre niebla/cielo y puede
  confundirse con shimmer. No explica sombras.
- (d) Confianza: alta de la diferencia / baja como causa de sombras.
- (e) Diff (1 línea en el ctor, tras `gles:398`):
  ```cpp
  // Antes:
          glEnable(GL_SCISSOR_TEST);
  // Después:
          glEnable(GL_SCISSOR_TEST);
          glDisable(GL_DITHER);
  ```
- (f) Prueba: captura de un degradado (cielo) con/sin el parche; el patrón
  de dither desaparece (comparar píxeles entre frames consecutivos: con
  dither el ruido es idéntico entre frames —estático—; sirve para
  descartarlo como fuente del parpadeo).

### D-22. `MIRRORONCE` (address 5) sin extensión (divergencia real condicionada)
- (a) Metal: `address_mode(5)` → `MTLMirrorClampToEdge` siempre
  (`metal:219`).
- (b) GLES: `mirror_once_ ? MIRROR_CLAMP : MIRRORED_REPEAT` (`gles:1305`);
  `mirror_once_ = has_extension("GL_EXT_texture_mirror_clamp_to_edge")`
  (`gles:382`). Sin la extensión, los bordes se repiten espejados en vez de
  fijarse.
- (c) Síntoma: texels de borde erróneos solo en mallas que usen address 5
  (raro en RW; valor por defecto de reset es `1` = repeat, `ff:240-245`).
- (d) Confianza: media-baja (primero hay que comprobar si el Adreno 619 la
  expone — es una extensión muy común; si existe, no hay divergencia).
- (e) Diff: ninguno hasta saber si falta la extensión; si falta, el fallback
  más fiel para el caso de un solo tile es `GL_CLAMP_TO_EDGE` (una línea en
  `gles:1305`), a validar visualmente.
- (f) Prueba: log de `has_extension` al arrancar + traza de `SamplerDesc`
  con `address_* == 5` en draws con glitch.

### D-23. Resto del estado inicial (verificado consistente)
- `glFrontFace(CCW)` + VS espejado ≡ `Winding=Clockwise` directo.
- `SCISSOR_TEST` habilitado en el ctor pero cada draw fija su scissor vía
  caché (`gles:1002-1008`); Metal lo fija por encoder. Mismo resultado.
- Sentinelas que fuerzan primera emisión: `blend_color=-1` (`gles:910`),
  `depth_valid=false`, `raster_valid=false`, viewport/scissor `{-1…}`,
  `depth_range={-1,-1}`, `program/vao=0`, `write_mask=0xff` = default GL,
  `stencil_ref=~0u`. Sin divergencia.
- `kScratchUnit=15` (`gles:69`): cambia la unidad activa fuera de `draw()`,
  pero `draw()` fija `glActiveTexture` antes de cada bind con cambio
  (`gles:686`) y `glBindSampler(i)` es por índice; `uniform()`/`glDraw*` no
  dependen de la unidad activa. Verificado seguro.
- `PACK_ALIGNMENT=1` se fija en cada `read_rgba` (`gles:1543`); el resto usa
  UNPACK ya cubierto en D-07. Sin divergencia.

---

## 9. Resumen de lo verificado-idéntico (no tocar)

`compare`, `stencil_op`, doble cara + réplica sin `twosided`, máscaras,
depth-off, stencil-ref `& 0xff`, gating sin depth, `write_mask`, cull,
winding (vía espejo Y del VS), bias (orden y escala), viewport/scissor/Y/Z,
swizzle BGRA, alfa `opaque`, `upload` (pitch, BC, RT), `generate_mipmaps`,
`read_back`/capturas, `stretch`, gating de `clear`, FBO (clave, solo-depth,
rebind), matemática de pools, `present`/`show`, stride/attrs/formatos de
vértice, triangle-fan, skip-ante-textura-ausente, `writes_depth` (ambos
descartan el shader, `sm_msl.cpp:105-107` compartido), `MAXMIPLEVEL`→`MIN_LOD`
(misma interpretación en ambos; ver nota abajo).

Nota "misma falla en ambos" (fuera del alcance —no es divergencia— pero se
deja constancia): `sampler()` traduce `D3DSAMP_MAXMIPLEVEL` a
`GL_TEXTURE_MIN_LOD` / `lodMinClamp` (`gles:1329`, `metal:1371`), es decir,
restringe `LOD ≥ n` cuando D3D pide niveles `0..n` (`LOD ≤ n`). Como ambos
backends hacen lo mismo y el juego usa `MAXMIPLEVEL=0` por defecto
(`sampler_desc`, `d3d9:1069`; `reset_state` no lo eleva), no produce
divergencia Metal↔GLES.

---

## 10. Top-5: qué arreglar primero (ordenado por confianza × relevancia para sombras/parpadeo)

1. **D-18 — `write_mask` rancia tras `draw_light_pools`** (confianza alta).
   Corrupción de estado determinista; afecta a todo draw posterior con
   `mask=0xf` (alfa congelada). Diff de 1 línea (`glColorMask(ALL)` antes
   del reset de `state_`). Cubre "sombras con formas incorrectas + cosas
   sueltas" con Project2DFX activo.
2. **D-02 — niveles de textura sin inicializar + muestreo mipmap**
   (confianza media-alta). Único mecanismo restante que produce **parpadeo
   dependiente de cámara** con estados depth/stencil perfectos; pega de lleno
   en quads con alpha-test (sombras estáticas/almacenadas) y "cosas sueltas".
   Primero el diagnóstico (forzar no-mipmaps); después cero-inicializar en
   `create_texture`.
3. **Sesgo de profundidad sobre D32F (bias ×2²⁴ heredado de D24)**
   (confianza media). Mismo código en ambos (`d3d9:1146`,
   `gles:1431`/`metal:639`), pero `r` de `glPolygonOffset` en depth
   flotante lo define el driver Adreno: el bias efectivo puede quedar débil
   → z-fight/pestañeo en superficies coplanares (decals, marcas viales,
   quads de blob). Probar variando `depthbias/slopescale` antes de tocar
   código; no hay diff propuesto aún (test-first).
4. **D-22 — `MIRRORONCE` sin `GL_EXT_texture_mirror_clamp_to_edge`**
   (confianza media-baja). Verificar la extensión en el Adreno 619; si falta,
   fallback a `CLAMP_TO_EDGE` (1 línea).
5. **D-21 — desactivar `GL_DITHER`** (confianza baja como causa, riesgo
   cero). 1 línea; elimina una fuente de ruido estático y una diferencia
   sistemática con Metal.

## 11. Pruebas de confirmación (qué debe hacer el coordinador en hardware)

- Para D-18: escena con pools (de noche, farolas Project2DFX) + draws con
  `mask=f` después; `read_back`/captura del backbuffer antes/después del
  parche de 1 línea. Sin parche: el alfa no se actualiza; con parche: sí.
- Para D-02: parche diagnóstico no-mipmap + `MA_TRACE_TRIGGER`; si el
  parpadeo de sombras/texturas cesa (con más aliasing), confirmado; revertir
  el diagnóstico y aplicar cero-inicialización.
- Para el sesgo (3): barrer `depthbias`/`slopescale` y observar coplanares.
- Para D-22/D-21: log de extensiones al arrancar + capturas de degradados.
- Red de seguridad tras cada cambio: ausencia de `framebuffer incomplete`
  en logcat y misma línea `[GLES] fps` antes/después (la D32FS8 ya dobla los
  bytes de depth: ~16 MB extra a 1080p; vigilar RSS).

Riesgo macOS de los 5 diffs: **≈ 0 por construcción** (todos tocan solo
`host/src/gfx/renderer_gles.cpp`, archivo nuevo sin commit que macOS no
compila; `renderer_metal.mm`, `d3d9.cpp`, `ff.*`, manifests y tests
intactos).
