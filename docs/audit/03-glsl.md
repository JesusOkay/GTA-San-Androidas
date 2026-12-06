# Auditoría de generación de shaders GLSL vs MSL (03-glsl)

Fecha: 2026-12-05. Rol: subagente de investigación (tema: generación de shaders).
Repo: `/home/jesus/.src/MacAndreas` (port a Android ARM64; TODO el trabajo sin commit).
Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2.
Backend conocido-bueno: `host/src/gfx/renderer_metal.mm` (macOS/Metal).
Backend nuevo: `host/src/gfx/renderer_gles.cpp` (Android/GLES).
Capa compartida: `host/src/gfx/ff.cpp` / `ff.hpp`, `sm.hpp` / `sm_msl.cpp`, `formats.cpp`, `d3d9.cpp`.

Responde en ESPAÑOL. Restricciones respetadas: **ningún archivo existente editado**,
sin `adb`, sin rebuild, sin delegar. Solo lectura + este archivo nuevo.
No se repiten `docs/shadow-glitch.md` (H1–H5), `docs/d3d9-shared-audit.md`
(H-A/H-B/H-C, ya falsificadas con logs reales: 249 draws `DECR/cull=2` y
246 `INCR/cull=3`, 0 `shader failed` / `framebuffer incomplete`) ni
`docs/gles-vs-metal.md` (D-01..D-23; D-02, D-18, D-21, D-22 ya integrados:
cero-init con `GL_EXT_clear_texture`, fix de `write_mask` tras pools,
`GL_DITHER` off, `MIRRORONCE`→`CLAMP`, depth revertido a `GL_DEPTH24_STENCIL8`).

Alcance: `generate_glsl` (`ff.cpp:1065-1148`) vs `generate_msl` (`ff.cpp:918-959`),
`kGlslPrelude`/`kGlslLight`/`kGlslVsu`/`kGlslFsu` (`ff.cpp:964-997`),
`glsl_fixups` (`ff.cpp:1013-1039`), `glsl_input_type` (`ff.cpp:1001-1008`),
`sm::Program`→GLSL (`sm_msl.cpp`, `Lang::glsl`, `sm.hpp:207-209`),
bloques de uniformes (bindings 0..3), alpha test, fog, varying slots.
Criterio: construcciones GLSL **válidas** (compilan, pasan `--check-glsl` de
`tests/gfx/test_shadergen.cpp:333-379`, 0 fallos en logcat) pero con
**semántica distinta** a MSL.

---

## G-01. `dsy` con signo invertido por el espejo Y (alta confianza en el mecanismo, media-baja como causa actual)

- Qué hace Metal/macOS: `sm::Translator::body`, `sm_msl.cpp:565-566`, emite
  `dfdy(src)` tanto en MSL como en GLSL (cadena compartida, sin rama `glsl_`).
  En MSL no hay espejo vertical (el VS escribe `o.pos` directo,
  `sm_msl.cpp:81`, y el ajuste de medio píxel `ff.cpp:754` conserva la
  orientación), luego `dfdy` MSL == `dsy` D3D.
- Qué hace Android: el epílogo GLSL espeja Y,
  `ff.cpp:1117-1118` (`gl_Position = float4(o.pos.x, -o.pos.y, 2*z-w, w)`),
  verificado equivalente para winding/cull en D-12. Pero el espejo **niega
  todas las derivadas respecto a Y**: `dFdy(GL) == -dsy(D3D)`. El `dsy` de un
  pixel-shader (`sm.hpp:91-92`, opcodes `dsx=91`/`dsy=92`) llega invertido al
  shader sin que ningún log grite (GLSL válido, link OK).
- Síntoma esperado: superficies dibujadas con shaders custom que usen `dsy`
  (perturbación de normales, detalle procedural) con respuesta invertida en
  Y; como las derivadas son screen-space, el artefacto **depende de cámara y
  puede parpadear** al moverse. Encaja con "cosas sueltas", NO con los
  volúmenes stencil (claves FF: no usan `dsy`; su GLSL es trivialmente
  equivalente — ver § verificado).
- Falsificador barato: registrar el disassembly de los `sm::Program`
  efectivamente usados en la escena con glitch y buscar opcodes 91/92. Si
  ningún programa los contiene, G-01 queda descartado sin tocar código
  (requiere una pasada de instrumentación por el coordinador; sin hardware
  nuevo).
- Diff mínimo exacto:
  - Archivo: `host/src/gfx/sm_msl.cpp` (solo la rama `glsl_`; macOS usa
    `Lang::msl` y genera bytecode idéntico — verificable con
    `test_shadergen --dump-msl` antes/después: diff vacío).
  - Función: `ma::gfx::sm::Translator::body`, zona `sm_msl.cpp:565-566`.
  - Antes: `case op::dsy: write(s, in, "dfdy(" + src(a) + ")"); break;`
  - Después: `case op::dsy: write(s, in, (glsl_ ? "(-dfdy(" + src(a) + "))" : "dfdy(" + src(a) + ")")); break;`
    (`dsx` no se toca: X no se espeja).
  - Riesgo macOS: ≈ 0 por construcción (rama `glsl_` inalcanzable desde
    `generate_msl`); aun así el archivo es compartido: alternativa 100 %
    GLES sería un post-proceso de texto en `generate_glsl`, más frágil; se
    propone la rama por ser local y testeable en Linux.

## G-02. Alpha-test `round(cur.a*255)` contra `u.fog.w` amplifica el ±1 LSB del decode BC por CPU (media-alta)

- Qué hace Metal/macOS: el descarte alfa es código compartido,
  `msl_fog_and_alpha` (`ff.cpp:664-666`):
  `if (!(round(cur.a*255.0) <op> u.fog.w)) discard_fragment();`,
  con `alpharef` en `fs.fog[3]` (`ff.cpp:528`) y `alpha_func` en la key
  (`ff.cpp:361-363`). El texel viene del **decode HW** (BC1/2/3 nativo).
- Qué hace Android: la misma comparación GLSL (vía `glsl_fixups`,
  `ff.cpp:1026-1029`, válida), pero el texel viene del **decode por CPU**
  (`renderer_gles.cpp:499-504` → `bc_decode.cpp:25-80`, truncamiento entero
  `(wa*a+wb*b)/div`). D-06 ya estableció ±1 LSB estático, pero lo descartó
  como "cosmético" **sin conectarlo con el alpha-test**: con
  `round(cur.a*255)` contra un `alpharef` entero, un texel a ±1 LSB del
  umbral **cambia discard/no-discard**. Con los mods desactivados por
  defecto, `sp_render_shadows_alpha_always` está OFF y las sombras
  estáticas/almacenadas vuelven al alpha-test del juego (H4): el borde del
  cutout difiere de macOS de forma **estable** → "formas incorrectas" en
  quads de sombra (no parpadeo; el parpadeo viene de otro lado).
- Síntoma esperado: agujeros/bordes distintos en sombras estáticas
  alpha-testeadas respecto a macOS; estable entre frames (no flicker).
- Falsificador barato (sin hardware): en Linux, test unitario que
  decodifique bloques BC1/BC2 límite y compare `round(a*255)` CPU frente al
  valor HW documentado; en dispositivo: capturas con `alpharef±1` — si el
  borde del cutout salta, hay texels en el umbral y G-02 contribuye.
- Diff mínimo exacto: **no hay diff limpio solo-GLES**. El umbral vive en
  uniformes compartidos (`ff.cpp:528`) y el decode en `bc_decode.cpp`
  (compartido; Metal ni lo llama, pero la regla prohíbe tocarlo). Opciones:
  (a) aceptar (≤1 LSB, cosmético); (b) sesgo de `alpharef` solo-GLES (sin
  hook limpio en `renderer_gles.cpp`: NO recomendado). Se propone solo
  validación; sin cambio de código hasta confirmar.
  - Riesgo macOS de cualquier alternativa en compartido: ALTO/prohibido.

## G-03. Stencil sin inicializar en texturas depth + rasters de cámara que nunca limpian stencil (media; adyacente al tema)

- Qué hace Metal/macOS: páginas frescas a cero en la práctica; el aspecto
  stencil de un depth-stencil recién creado empieza en 0.
- Qué hace Android: la rama depth de `create_texture`
  (`renderer_gles.cpp:444-447`, `GL_DEPTH24_STENCIL8` actual tras revertir
  D32F) **no** pasa por el cero-init de `clear_tex_image_`, a diferencia de
  la rama color (`renderer_gles.cpp:454-459`, D-02 ya integrado). El driver
  Adreno recicla memoria: el stencil inicial es basura. Además la shadow
  camera limpia con `RwCameraClear(camera, colour, 3u)` (color+Z, **sin bit
  de stencil**; `host/src/native/silentpatch.cpp:3077`, citado en
  `d3d9-shared-audit.md` §5): el stencil del raster de cámara nunca se pone
  a cero. H-C (shadow-glitch) cubrió clears con `depth==NULL`
  (backend-independiente); esto es distinto: superficie **con** depth cuyo
  stencil arranca con basura **solo en Adreno**. Cualquier draw con test de
  stencil sobre esos rasters (blobs de cámara) lee residuos que **varían con
  el reciclaje entre frames** → formas incorrectas + parpadeo, con estados
  y shaders perfectos (coherente con 0 `shader failed` / `framebuffer
  incomplete` y pasadas INCR/DECR balanceadas).
- Síntoma esperado: sombras de cámara/blobs con formas incorrectas y
  parpadeo; independiente del depth de 24/32 bits (explica por qué D32F no
  bastó).
- Falsificador barato: traza `[CLEAR]` (`renderer_gles.cpp:585-588`) sobre
  los rasters de cámara buscando `flags` sin bit 4 (stencil) + draws `st=1`
  sobre esos targets; si ningún draw con stencil toca superficies sin
  limpiar, G-03 descartado.
- Diff mínimo exacto:
  - Archivo: `host/src/gfx/renderer_gles.cpp` (solo Android).
  - Función: `GlesRenderer::create_texture`, zona `renderer_gles.cpp:444-447`.
  - Antes: `glTexStorage2D(t->target, 1, GL_DEPTH24_STENCIL8, w, h);` (seguido
    de los `glTexParameteri` NEAREST).
  - Después: tras el `glTexStorage2D`, añadir (guardado por `clear_tex_image_`,
    logueado en `renderer_gles.cpp:403`):
    `if (clear_tex_image_) { static const uint32_t z = 0; clear_tex_image_(t->tex, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, &z); }`
    (nivel único: el depth se crea con `levels=1`).
  - Riesgo macOS: 0 (`renderer_gles.cpp` no se compila en macOS).

## G-04. Samplers `layout(binding=i)` sin `glUniform1i` (confianza baja; falsificador decisivo en minutos)

- Qué hace Metal/macOS: texturas/samplers como argumentos explícitos
  (`tex{i} [[texture(i)]]`, `smp{i} [[sampler(i)]]`, `ff.cpp:861-870`,
  `sm_msl.cpp:122-134`); imposible desvincular.
- Qué hace Android: el fragmento declara
  `layout(binding = i) uniform highp sampler2D/Cube tex{i}`
  (`ff.cpp:852-856`, `sm_msl.cpp:111-119`) y el renderer **nunca** llama a
  `glUniform1i` (verificado por búsqueda: solo hay `glGetUniformLocation`
  para `u_dst/u_src/u_inverse/u_fog`, `renderer_gles.cpp:409-410,785-786`).
  Por spec ES 3.20 el `binding` de layout fija la unidad y el código fija
  `glActiveTexture(GL_TEXTURE0+i)` + `glBindSampler(i, …)`
  (`renderer_gles.cpp:698-707`): correcto en teoría, aceptado por glslang y
  por Adreno (0 `shader failed`). El riesgo residual es específico de
  driver (binding de layout ignorado tras `glProgramBinary` cacheado en
  `renderer_gles.cpp:1191-1246`, o unidad distinta de la esperada).
- Síntoma esperado si se confirma: **todos** los samplers muestrean la
  unidad 0 → draws multietapa (modulate/lightmap/detalle, quads con
  `stage_count>1`) con texturas cruzadas; draws de una sola textura
  intactos. Encaja con "cosas sueltas" y con cutouts raros, no con stencil.
- Falsificador barato (decisivo): parche diagnóstico de 5 líneas en
  `program_lookup` (`renderer_gles.cpp:1154-1181`), tras `link()` OK:
  `glUseProgram(p); for cada etapa con textura: glUniform1i(glGetUniformLocation(p, ("tex"+i).c_str()), i);`
  Si la escena no cambia → G-04 descartado y se revierte. (Requiere rebuild
  del coordinador; sin hardware nuevo.)
- Diff mínimo exacto: el propio parche diagnóstico anterior, en
  `host/src/gfx/renderer_gles.cpp::program_lookup`. Riesgo macOS: 0.

---

## Verificado-equivalente o muerto (consta para no re-auditar)

- `glsl_fixups` (`ff.cpp:1013-1039`): `in.`→`vi.` con frontera izquierda +
  literales exactos; `in_t` no colisiona (`_`≠`.`); `discard_fragment()`→
  `discard` y `as_type<float>(`→`uintBitsToFloat(` sin prefijos generados
  que colisionen. Vertex nunca emite `discard`.
- `slt/sge` (`sm_msl.cpp:502-507`): `float4(lessThan/greaterThan)` GLSL ≡
  `select(0,1,a</>=b)` MSL (comparación vectorial por componentes en
  ambos; `any()` en `texkill` lo confirma).
- `cnd/cmp` (`sm_msl.cpp:555-561`): `mix(z,y,greaterThan*)` GLSL ≡
  `select(z,y,cond)` MSL. `saturate` sobrecargado (`ff.cpp:978-981`) ≡
  builtin MSL. `rsqrt`→`inversesqrt`, `dfdx/dFdy`→`dFdx/dFdy`, `NAN/INFINITY`
  vía `uintBitsToFloat`: mismos valores.
- UBOs std140 (`ff.cpp:986-997`) vs `VertexUniforms/FragmentUniforms`
  (`ff.hpp:189-209`) y `VertexConstants/PixelConstants`
  (`renderer.hpp:67-77`): tamaños/orden idénticos; `b[16]` C++ ↔
  `uint4 b[4]` GLSL mapean 1:1 (`(n/4)*4+(n%4)==n`, `sm_msl.cpp:307-312`).
  Índices dinámicos `C.c[i]` permitidos en ES 3.20; mismo fallback
  `uint(i)<N ? C.c[i] : 0` (`sm_msl.cpp:241`).
- `float4x4`/`mat4` column-major con bytes D3D row-major: `u.wvp*P` ==
  transpuesta×columna == mismas componentes que fila×matriz D3D; idéntico
  en MSL. Sin divergencia.
- Varyings `v_diffuse/v_specular/v_fogz/v_t{3+i}` (`ff.cpp:1051-1061`):
  siempre declarados cuando `writes_slot`, siempre escritos en `main`
  (`ff.cpp:1120-1125`), ≤11 localizaciones; `ma_frag` en `location 0`
  (`ff.cpp:1137`) no colisiona (namespaces in/out separados).
- `vi.pos = gl_FragCoord` (`ff.cpp:1139`): muerto (ningún fragmento FF o
  `sm` lee `pos`); `gl_PointSize=1.0` irrelevante (sin point sprites).
- Cube seamless: ES 3.x filtra cubos **siempre** seamless por spec
  (ES 3.2 §8.13.1; App. F.2 de ES 3.0), igual que Metal; la ausencia de
  `glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS)` en `renderer_gles.cpp` es
  correcta. (Hipótesis de costuras descartada por especificación.)
- Subida de constantes: GLES sube structs completos (`renderer_gles.cpp:682-689`,
  `sizeof`), Metal copia prefijo `vs_const_bytes` + cola basura de staging
  (`renderer_metal.mm:544-551`, con `d3d9.cpp:1110-1118` siempre présents
  cuando hay programa). Favorece a Android (ceros deterministas); no causa
  glitch Android.
- Atributos: `glsl_input_type` (`ff.cpp:1001-1008`) ×
  `vertex_format` (`renderer_gles.cpp:163-184`) ≡
  `vertex_format` Metal (`renderer_metal.mm:140-162`); `d3dcolor` RGBA vía
  `.zyxw` (`ff.cpp:1113`) ≡ `UChar4Normalized_BGRA`; `udec3` ×1023 en
  ambos (`ff.cpp:560`).
- Claves FF de volúmenes stencil (`tex0=0x0`, `light=0`, `fog=0/0`,
  `at=7/ref=0`): shader trivial (cur=diffuse, sin discard efectivo),
  idéntico en ambas plataformas — coherente con H-A/H-B falsificadas.

---

## Las 3 causas más probables (no cubiertas por docs previos)

1. **G-03 — stencil inicial basura en texturas depth + rasters de cámara sin
   clear de stencil.** Único mecanismo nuevo que **varía entre frames sin
   cambiar estados ni shaders** (reciclaje Adreno vs páginas cero de
   macOS); explica parpadeo + formas en sombras de cámara tras el revert a
   D24S8. Falsificador: `[CLEAR]` sin bit stencil en rasters de cámara +
   draws `st=1` sobre ellos. Fix de 2 líneas solo-GLES.
2. **G-02 — umbral de alpha-test a ±1 LSB del decode BC por CPU en quads
   estáticos/almacenados (mods OFF).** Explica "formas incorrectas"
   estables vs macOS. Falsificador sin hardware (test de bloques límite).
   Sin fix solo-GLES limpio: documentar y aceptar salvo confirmación.
3. **G-01 — signo de `dsy` invertido (o G-04 — binding de samplers si hay
   multitexture afectada).** Explica "cosas sueltas" en superficies con
   shaders custom / multietapa. Decidir por falsificadores: opcodes 91/92
   en programas registrados (G-01) y parche `glUniform1i` de 5 líneas
   (G-04); ambos baratos y con diffs que no tocan macOS
   (rama `glsl_` / `renderer_gles.cpp`).

Riesgo macOS del conjunto: G-01 toca archivo compartido pero solo la rama
`glsl_` (bytecode MSL idéntico, comprobable con `--dump-msl`); G-03 y G-04
tocan solo `renderer_gles.cpp`. `renderer_metal.mm`, `d3d9.cpp`, `ff.*`
(excepto la rama citada), manifests y tests quedan intactos.
