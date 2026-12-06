# Auditoría de la caché de estado GL (`renderer_gles.cpp`)

Fecha: 2026-12-05. Rol: subagente de investigación (caché de estado GL).
Repo: `/home/jesus/.src/MacAndreas` (port a Android ARM64, todo sin commit).
Responde en español.

Comparado: `host/src/gfx/renderer_gles.cpp` (backend nuevo, 1707 líneas) contra
`host/src/gfx/renderer_metal.mm` (referencia, 1473 líneas).
Capa compartida consultada solo como entrada de la caché:
`host/src/gfx/d3d9.cpp` (`prepare_draw`, `begin_call`, `sampler_desc`,
destructores), `host/src/gfx/ff.hpp` (`kMaxStages`, asserts de representación),
`host/src/gfx/renderer.hpp` (`DepthStencilDesc`, `SamplerDesc`).
Leídos y NO repetidos: `docs/shadow-glitch.md` (H1–H5),
`docs/d3d9-shared-audit.md` (H-A/H-B/H-C + falsificación con logs:
249 draws DECR + 246 INCR, 0 `shader failed` / `framebuffer incomplete`),
`docs/gles-vs-metal.md` (D-01…D-23; D-02, D-18, D-21, D-22 ya integrados).

Restricciones respetadas: ningún archivo existente editado, sin `adb`,
sin rebuild, sin delegar. Solo se crea este archivo.
Líneas citadas como `gles:<n>` = `renderer_gles.cpp`,
`metal:<n>` = `renderer_metal.mm`, `d3d9:<n>` = `d3d9.cpp`.

## 0. Línea base verificada antes de empezar (no son hallazgos)

- D-18 integrado: `draw_light_pools` restaura
  `glColorMask(ALL)` (`gles:796-798`, con comentario) antes de
  `state_ = State{...}` (`gles:799`). La caché ya no miente sobre `write_mask`.
- D-21 integrado: `glDisable(GL_DITHER)` en `gles:400`.
- D-22 integrado: fallback `MIRRORONCE → CLAMP_TO_EDGE` en `gles:1321`.
- D-02 integrado: cero-inicialización de todos los niveles vía
  `GL_EXT_clear_texture` en `gles:454-459` (gated por `clear_tex_image_`).
- Formato depth actual: `GL_DEPTH24_STENCIL8` en `gles:445`
  (D32F revertido por decisión del coordinador; Metal sigue en
  `Depth32Float_Stencil8`, `metal:135,1226`).
- Nota de alcance sobre la falsificación H-A/H-B/H-C: los greps cuentan
  **estado lógico invitado** (`[DRAW]` se emite desde `DrawCall`,
  `gles:747-750`, después del draw real). Una caché que **no reemite**
  una transición deja el mismo `[DRAW]` y el mismo conteo INCR/DECR.
  La falsificación descarta stream desbalanceado y FBOs incompletos,
  pero **no descarta mentiras caché-vs-GL**. Ese y solo ese es el hueco
  que audita este documento.

## 1. Método: cada estado GL frente a su caché

Se revisaron las 1 llamadas `glEnable/glDisable` y todo cambio de
estado GL del archivo contra el campo de `State` (`gles:917-937`) o la
caché dedicada que lo cubre. Resultado por componente:

| Estado GL | Quién lo toca | Caché | Veredicto |
|---|---|---|---|
| `GL_BLEND` + func/eq/color | `apply_blend` `gles:1372-1398`; pools `gles:788-790`; show `gles:1525` | `blend_valid/blend/blend_func/blend_color` (`-1` fuerza 1.ª emisión) | Sano: pools/show resetean `valid=false` y reemiten |
| `write_mask` | `apply_blend` `gles:1394-1397`; `clear` `gles:607,610`; pools `gles:791,798`; show `gles:1516` | `write_mask=0xff` = default GL | Sano post-fix D-18 |
| `DEPTH_TEST/func/mask`, `STENCIL_TEST/func/op/mask/ref` | `apply_depth_stencil` `gles:1400-1429`; `clear` `gles:608-609,611`; pools `gles:792-793`; show `gles:1526-1527` | `depth_valid/depth/stencil_ref(~0u` fuerza 1.ª) | Sano: `clear` invalida (`depth_valid=false`); pools/show también |
| `CULL_FACE/mode`, `POLYGON_OFFSET_FILL/values` | `apply_raster` `gles:1431-1455`; pools `gles:794-795`; show `gles:1528-1529` | `raster_valid/cull/bias/slope` | Sano: mismo patrón invalidar→reemitir |
| `FRONT_FACE` | ctor `gles:397` (una vez) | ninguna (inmutable) | Sano; Metal lo fija por encoder (`metal:626-628`), mismo valor neto vía espejo-Y del VS |
| `SCISSOR_TEST` | ctor on `gles:401`; `stretch` off/on `gles:820,823`; show off/on `gles:1515,1519` | ninguna (siempre ON fuera de esos pares) | Sano: los dos pares están balanceados en el mismo hilo |
| viewport + `DEPTH_RANGE` | `set_viewport` `gles:1005-1016` | `viewport{-1…}/depth_range{-1,-1}` fuerzan 1.ª emisión | Sano; `clear` no toca viewport y ningún draw lo asume |
| scissor box | `set_scissor` `gles:1018-1024` (draw, clear, pools, show) | `scissor{-1…}` | Sano; `stretch` cambia solo el test, no la caja |
| programa | `draw` `gles:654-657`; pools `gles:776-777`; show `gles:1530` | `program` (preservado en los resets) | Sano |
| VAO | `bind_vertex_layout` `gles:1250-1305`; pools `gles:764-771,780-783`; show `gles:1531` | `vao` + `last_layout_/last_vao_` | Sano: pools/show actualizan `state_.vao`; el fast-path re-enlaza si difiere (`gles:1265,1297`) |
| texturas por unidad | `draw` `gles:698-702`; `bind_unit0` `gles:1364-1370` | `textures[]` | Sano salvo S-01/S-02 (sobre-invalidación, solo perf) |
| samplers por unidad | `draw` `gles:703-707`; `bind_unit0` | `samplers[]` | Sano salvo S-01/S-02; los objetos sampler no se destruyen nunca |
| UBO bindings 0–3 | `uniform` `gles:1132-1141` | `bound_uniforms_` (contenido + `lap` del ring) | Sano: pools/show usan `glUniform*` (default block, sin UBO) y el reset de `State` no toca `bound_uniforms_`; `lap` impide usar un rango sobrescrito |
| `GL_ACTIVE_TEXTURE` | scratch=15 (`gles:442,509,832`); draw fija antes de cada bind con cambio (`gles:699`); pools/show la dejan en 0 | ninguna | Sano: nada de lo que omite el `glActiveTexture` en un hit de caché depende de la unidad activa (`glBindSampler`/UBO/draw son por índice); `kScratchUnit=15 < 16` (mínimo ES 3.0) y `kMaxStages=8` (`ff.hpp:16`) |
| `UNPACK_*` / `PACK_*` | `upload` fija `ALIGNMENT=1` siempre (`gles:511`) y `ROW_LENGTH` antes/después (`gles:515,520,522`); `read_rgba` fija `PACK_ALIGNMENT=1` (`gles:1559`) | ninguna (fijar-antes-de-usar) | Sano: ningún otro consumidor de pixel-store |
| FBO READ+DRAW | `fbo`/`bind_targets` `gles:955-1003`; `stretch` `gles:818-824`; `read_rgba` `gles:1552-1564`; show `gles:1513-1514` | `bound_fbo_` (`~0u`/`0` fuerzan rebind), `bound_color_/bound_depth_` (solo comparados/asignados, nunca desreferenciados) | Sano: `stretch` y la ruta de creación en `read_rgba` dejan `~0u` y el próximo `bind_targets` repara READ+DRAW de golpe (el `GL_FRAMEBUFFER` cubre ambos) |
| `GL_DRAW_BUFFER GL_NONE` (solo-depth) | `fbo` `gles:968` | estado por-FBO, no de contexto | Sano: al cambiar de FBO el driver restaura el draw buffer de ese FBO |
| `glClearBuffer*` vs máscaras | `clear` abre las tres máscaras (`gles:607-609`) porque el clear las respeta | `write_mask=0xff`, `depth_valid=false` | Sano |
| vertex/index bindings | `draw` reemite **siempre** `glBindVertexBuffer` por stream usado (`gles:663-681`) y `ELEMENT_ARRAY_BUFFER` por draw indexado (`gles:734,741`) | ninguna (sin caché = sin mentira) | Sano por construcción; ver §3, punto 4 |
| `GL_DEBUG_OUTPUT`, `FRONT_FACE`, DITHER | ctor `gles:364,397,400` | inmutables tras ctor | Sano |

## 2. Hallazgos ordenados por confianza

### S-01. `draw_light_pools`: `bind_unit0` antes del reset pierde su propio tracking (alta)

- Metal (`metal:719-758`): encoder local; no toca `bound_`; el siguiente
  encoder reemite todo (`bound_ = {}` en `metal:1112-1114`).
- GLES (`gles:787` → `gles:799`): `bind_unit0(depth…)` escribe
  `state_.textures[0]/samplers[0]` (`gles:1368-1369`) y **después**
  `state_ = State{…}` los pone a 0 mientras GL conserva el depth enlazado.
  El próximo `draw` con la misma textura en la unidad 0 re-enlaza de más.
- Síntoma: solo perf (1–2 binds redundantes por frame con pools activos).
  Ningún píxel incorrecto: la sobre-invalidación siempre reemite.
- Falsificador: traza con pools + contar binds redundantes unidad 0
  (instrumentación temporal de `bind_unit0` vs hits de `state_.textures[0]`).
- Diff mínimo (`renderer_gles.cpp`, `draw_light_pools`): mover la llamada
  después del reset, preservando el resto:
```cpp
// Antes (gles:787 + gles:799):
        bind_unit0(depth_->tex, GL_TEXTURE_2D, nearest_sampler());
        ...
        state_ = State{.program = state_.program, .vao = state_.vao};
// Después:
        // (quitar el bind_unit0 de gles:787)
        ...
        state_ = State{.program = state_.program, .vao = state_.vao};
        bind_unit0(depth_->tex, GL_TEXTURE_2D, nearest_sampler());
```
  (GL no cambia haga lo uno o lo otro; solo la caché queda coherente.)
- macOS: no se toca (`renderer_metal.mm` intacto; solo `renderer_gles.cpp`).

### S-02. `show()`: el reset cero `textures[1..7]/samplers[1..7]` con GL intacto (alta)

- Metal: `end_encoder` resetea `bound_` y el próximo encoder re-enlaza lo
  necesario (`metal:1117-1124`); el rebind es por-encoder, no por-frame.
- GLES (`gles:1532` → `gles:1539`): `state_ = State{program=quad, vao=empty}`
  cero los arrays, luego `bind_unit0` solo repara `[0]`; las unidades 1–7
  conservan sus bindings GL pero la caché dice 0 → el primer draw del frame
  siguiente re-enlaza hasta 7 texturas+samplers de más. Mismo caso que S-01.
- Síntoma: solo perf (picos de binds redundantes por `present`, visibles en
  trazaSystrace, sin efecto visual).
- Falsificador: contar `glBindTexture/Sampler` en el primer draw tras cada
  `present` con escena estática (deberían ser 0 con caché perfecta).
- Diff mínimo (solo `renderer_gles.cpp`, en `show()`):
```cpp
// Antes (gles:1532):
                state_ = State{.program = quad_program_, .vao = empty_vao_};
// Después:
                auto keep_tex = state_.textures;
                auto keep_smp = state_.samplers;
                state_ = State{.program = quad_program_, .vao = empty_vao_};
                state_.textures = keep_tex;
                state_.samplers = keep_smp;
```
  (viewport/scissor/program/vao ya se reparan después del reset en
  `gles:1533-1539`; `blend/depth/raster_valid=false` siguen forzando
  reemisión, que es lo correcto porque `show` sí cambió ese estado.)
- macOS: no se toca.

### S-03. `Ring::wait` registra el timeout y SOBRESCRIBE igual el rango en vuelo (media)

- Metal (`metal:369-397,960-972,1007-1020`): semáforo de 3 frames en vuelo +
  `pooled_buffer`/renombre; jamás sobrescribe un chunk en uso (si está
  ocupado, renombra).
- GLES (`gles:1057-1062` → `gles:1101-1107`): en `Ring::write`, si
  `wait_for` agota 2 s, `wait()` solo hace `fprintf` y el `memcpy`/`SubData`
  **sobrescribe de todos modos** el rango que la GPU aún puede estar
  leyendo. Afecta a `vertex_ring_`/`index_ring_` (toda la geometría UP:
  ¡incluidos los **volúmenes de sombra stencil**, que según
  `docs/shadow-glitch.md §1a` son `DrawPrimitiveUP` vía `gles:675-676,679`!)
  y a `uniform_ring_` (constantes). El comentario de `gles:1026-1029`
  documenta que este anillo ya fue patológico en Adreno (de 1 fps por
  flushes a fenceo por frame).
- Síntoma esperado: corrupción **transitoria de un frame**: vértices o
  constantes a medio actualizar → sombras deformadas/parpadeantes y "cosas
  sueltas" que aparecen y desaparecen sin cambiar ningún estado lógico
  (`[DRAW]` idéntico, ningún `framebuffer incomplete`). Encaja con el
  reporte mejor que cualquier otro hallazgo de este documento.
- Falsificador barato (cero código, cero rebuild): `logcat | grep
  "stream ring fence wait"` durante una sesión con glitches. Si aparece
  `timed out/failed`, confirmado el mecanismo; si no aparece en N sesiones,
  S-03 queda descartado como causa del caso actual (el hueco seguiría
  existiendo, pero inactivo).
- Diff mínimo (solo `renderer_gles.cpp`, `Ring` + `report_progress`):
```cpp
// Antes (gles:1057-1062):
        static void wait(GLsync sync) {
            GLenum r = glClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, 2'000'000'ull);
            if (r == GL_TIMEOUT_EXPIRED || r == GL_WAIT_FAILED) {
                std::fprintf(stderr, "[GLES] stream ring fence wait %s\n", r == GL_TIMEOUT_EXPIRED ? "timed out" : "failed");
            }
        }
// Después:
        static void wait(GLsync sync, uint64_t& timeouts) {
            GLenum r = glClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, 2'000'000'ull);
            if (r == GL_TIMEOUT_EXPIRED || r == GL_WAIT_FAILED) {
                ++timeouts;
                std::fprintf(stderr, "[GLES] stream ring fence wait %s\n", r == GL_TIMEOUT_EXPIRED ? "timed out" : "failed");
                glFinish();  // la GPU ya no lee el rango: sobrescribir es seguro (hitch puntual, no corrupción)
            }
        }
```
  (propagar un `uint64_t timeouts_` por `Ring` y mostrarlo en
  `report_progress` `gles:1614-1631` como red de regresión).
  Alternativa sin stall (más código, no propuesta): orfanar el anillo en
  el timeout en vez de `glFinish`.
- macOS: no se toca. Riesgo Android del diff: un hitch en vez de un frame
  corrupto, solo en el camino que hoy ya está degradado.

### S-04. Sin fallback si falta `GL_EXT_texture_mirror…/clear_texture`: el fix D-02 se degrada en silencio (media-baja)

- Metal: texturas recién creadas utilizables sin basura práctica en la ruta
  del juego (D-02 verificado).
- GLES: la cero-inicialización (`gles:454-459`) depende de
  `clear_tex_image_ != nullptr` (`gles:402`); si el Adreno concreto no
  expone `GL_EXT_clear_texture`, **ningún nivel se inicializa** y se vuelve
  exactamente al comportamiento D-02-original (basura en niveles no
  subidos + muestreo mipmap → shimmer y recortes alfa arbitrarios en quads
  de sombra). El código solo lo registra una vez (`gles:403`) y nadie lo
  vuelve a mirar.
- Síntoma esperado si la extensión falta: el de D-02 (parpadeo dependiente
  de cámara, formas alfa incorrectas), permanente.
- Falsificador barato: `logcat | grep "GL_EXT_clear_texture"` en el
  vivo V2244. Si dice `available`, S-04 descartado en este dispositivo
  (el hueco portátil queda, pero inactivo aquí).
- Diff mínimo (solo `renderer_gles.cpp`, `create_texture`):
```cpp
// Antes (gles:454-459): solo la rama clear_tex_image_.
// Después: añadir rama else que suba ceros con TexSubImage2D por nivel
// (lento, pero solo en creación y solo sin la extensión):
            } else {
                std::vector<uint8_t> zero(static_cast<size_t>(w) * h * 4);
                for (GLsizei l = 0; l < levels; ++l) {
                    glTexSubImage2D(t->target, l, 0, 0, std::max<GLsizei>(w >> l, 1),
                                    std::max<GLsizei>(h >> l, 1), GL_RGBA, GL_UNSIGNED_BYTE, zero.data());
                }
            }
```
  (cubos: el juego no usa cubos con mips a medio subir; si hiciera falta,
  iterar caras).
- macOS: no se toca.

### S-05. Pérdida de contexto EGL: el evento que miente TODAS las cachés y nadie maneja (baja-media como causa, alta como hueco)

- Metal: sin concepto equivalente (mismo `device_`, `CAMetalLayer` efímera).
- GLES: `current()` (`gles:939-944`) re-hace `eglMakeCurrent` si el contexto
  cambió, pero nada comprueba `EGL_CONTEXT_LOST`; `programs_`, `vaos_`,
  `fbos_`, `samplers_`, los tres anillos, `bound_uniforms_`, `last_*`,
  `state_` y `bound_fbo_` seguirían afirmando validez con todos los
  nombres GL muertos → corrupción persistente "por todas partes" hasta
  reiniciar. El cambio de superficie del Activity (`window_surface`,
  `gles:1459-1486`) conserva el contexto y es sano; el caso es la
  reclamación del driver en background.
- Síntoma esperado si ocurre: todo mal a la vez y de forma estable
  (no parpadeo de un sistema), solo tras mandar la app a background o
  rotar/apagar pantalla.
- Falsificador barato: correlacionar inicio del glitch con
  background/foreground (y buscar `[GLES] presenting to … generation`
  en logcat). Si los glitches aparecen en juego continuo sin pausas,
  S-05 no es la causa.
- Diff mínimo honesto (solo `renderer_gles.cpp`): la recuperación total
  (recrear todos los objetos) NO es mínima; lo mínimo es no corromper en
  silencio — detectar y fallar con diagnóstico:
```cpp
// En current() (gles:939-944), tras eglMakeCurrent:
            if (eglGetError() == EGL_CONTEXT_LOST) {
                std::fprintf(stderr, "MA_BLOCKER subsystem=renderer detail=\"EGL context lost\"\n");
                std::fflush(stderr);
                std::abort();
            }
```
  (convierte corrupción silenciosa persistente en reinicio diagnosticado;
  la recreación completa queda como trabajo futuro explícito).
- macOS: no se toca.

### S-06. `bound_color_/bound_depth_` cuelgan tras `destroy_texture` (alta de que existe, nula visual — higiene)

- `gles:483-485` invalida `bound_fbo_` si coincide, pero los punteros
  `bound_color_/bound_depth_` (`gles:1672-1673`) siguen apuntando al
  `GpuTexture` liberado (`delete t`, `gles:496`). Hoy solo se comparan
  (`gles:483`) y se asignan (`gles:999-1000`), nunca se desreferencian:
  un match espurio (dirección reciclada por `new`) solo fuerza un rebind
  conservador. Sin síntoma posible hoy; es una trampa para el próximo
  lector que desreferencie.
- Falsificador: inspección (este punto).
- Diff mínimo: `bound_color_ = bound_depth_ = nullptr;` junto a `gles:484`.
- macOS: no se toca.

## 3. Verificado sano en esta auditoría (no repetir; solo constancia con líneas)

1. `depth_` nulo descarta el estado igual en ambos (`gles:1401`,
   `metal:1314-1318`).
2. Transiciones enable/disable de blend/cull/offset reemiten por
   desigualdad con lo almacenado (`gles:1375-1377,1432,1444`); estando
   deshabilitado, la func no se emite y tampoco se necesita.
3. `clear()` repara exactamente lo que toca (máscaras + `depth_valid`,
   `gles:607-611`) y `set_scissor` queda consistente (`gles:624`).
4. Vertex/index se reemiten por draw sin caché (`gles:663-681,734,741`):
   un buffer destruido (`Buffer::~Buffer`, `d3d9:433-438`) no deja
   fetch rancio — el VAO se sobrescribe antes de cada uso y los slots no
   usados tienen sus atributos deshabilitados por la key de layout.
5. `uniform()` parcial-vs-completo inofensivo: GLES sube
   `sizeof(VertexConstants)` (`gles:684-689`) y Metal
   `min(bytes, sizeof)` (`metal:545,552`); `d.vs_consts` es persistente y
   determinista, y el compare de contenido solo decide binds redundantes.
6. `begin_call` no resetea viewport/scissor/cull/bias/ref/blend
   (`d3d9:1221-1240`), pero `prepare_draw` los fija todos cada draw
   (`d3d9:1122-1148` + `blend_color` en `1149`); `samplers[]`/`textures[]`
   se resetean y solo se leen stages con textura enlazada (`gles:690-697`).
7. `SamplerDesc` sin basura de pad: `sampler_desc` parte de `d{}`
   (`d3d9:1059`); `ShaderKey`/`PipelineKey` tienen
   `has_unique_object_representations` (`ff.hpp:158,175`) → `KeyMap`/`memcmp`
   sanos. `sampler()` normaliza `mip` cuando `!mipmapped` en ambos
   (`gles:1307-1312`, `metal:1349-1354`), incluido el gate
   `levels>1` (`gles:703`, `metal:572`).
8. `read_rgba`/`capture`/`read_back` y `stretch` dejan READ/DRAW reparados
   vía `~0u` + rebind (`gles:824,982,1562`); `PACK/UNPACK` con
   fijar-antes-de-usar; `GL_NONE` solo en FBOs depth-only con gating
   idéntico al Metal.
9. `wireframe` ignorado en GLES (`gles:1431-1455` vs `metal:625-636`) y
   `stride==0` → 16 (`gles:655`) siguen como los dejó D-13/D-14: huecos
   reales sin caso en sombras; sin diff propuesto.
10. Nombres GL reciclados tras `destroy_texture` no aliasan: purga de
    `fbos_` + `bound_fbo_=~0u` + purga de `state_.textures`
    (`gles:476-494`) cubre FBO, draw y sampler (GL des-enlaza al borrar).

## 4. Las 3 causas residuales más probables (no cubiertas por los docs previos)

Ordenadas por ajuste al síntoma (sombras que parpadean / formas mal +
"cosas sueltas", con stream INCR/DECR balanceado y sin FBOs incompletos):

1. **R-1 — Sobrescritura del stream-ring tras timeout de fence (S-03).**
   Único mecanismo nuevo que corrompe *vértices de volúmenes stencil*
   (ruta UP por `vertex_ring_`) sin tocar ningún estado lógico: el
   `[DRAW]` sale idéntico y no hay `framebuffer incomplete`, exactamente
   lo observado en la falsificación. Falsificador en logcat, diff de
   3 líneas (`glFinish` al timeout + contador), solo `renderer_gles.cpp`.
2. **R-2 — Niveles de textura sin inicializar por ausencia de
   `GL_EXT_clear_texture` (S-04).** Degradación silenciosa del fix D-02:
   un `grep` en logcat la confirma o la descarta en un minuto; fallback
   de creación con `TexSubImage2D` cero, solo `renderer_gles.cpp`.
3. **R-3 — Pérdida de contexto EGL no manejada (S-05).** Explica
   "glitches por todas partes" persistentes; solo encaja si hay
   background/resume de por medio. Detección + `MA_BLOCKER` (fail-fast
   diagnosticado), solo `renderer_gles.cpp`.

Riesgo macOS de los 5 diffs: **≈ 0 por construcción** (todos tocan solo
`host/src/gfx/renderer_gles.cpp`, archivo que macOS no compila;
`renderer_metal.mm`, `d3d9.cpp`, `ff.*`, manifests y tests intactos).
Red de seguridad tras cada cambio: ausencia de `framebuffer incomplete`
en logcat + misma línea `[GLES] fps` antes/después.
