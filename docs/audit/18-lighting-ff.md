# 18 — Función fija: `build_pipeline_key`, `build_uniforms`, luces/materiales y su traducción a uniform blocks GLES

Fecha: 2026-12-05. Rol: subagente de investigación (tema: iluminación FF).
Repo: `/home/jesus/.src/MacAndreas` (port MacAndreas → Android ARM64; todo el trabajo sin commit).
Idioma del informe: español.

Leído (solo lectura, sin editar nada, sin `adb`, sin rebuild):
`host/src/gfx/ff.hpp`, `host/src/gfx/ff.cpp` (completo, 1150 líneas),
`host/src/gfx/sm.hpp`, `host/src/gfx/sm_msl.cpp` (Translator, `base`, `src`,
fragmento/vertex glsl vs msl), `host/src/gfx/d3d9_defs.hpp`,
`host/src/gfx/d3d9.cpp` (`sampler_desc`, `prepare_draw`, `dev_set_material`,
`dev_set_light`, `dev_light_enable`), `host/src/gfx/renderer_gles.cpp`
(`draw`, `uniform`, `bind_vertex_layout`, `sampler`, `apply_blend`,
`trace_draw`), `host/src/gfx/renderer_metal.mm` (subida de uniforms, samplers),
`host/src/gfx/formats.cpp` (`convert_to_bgra8`), `host/src/gfx/renderer.hpp`.
Documentos previos asumidos como base y NO repetidos:
`docs/shadow-glitch.md` (H1–H5), `docs/gles-vs-metal.md` (D-01–D-23; D-02, D-18,
D-21 y D-22/D-02 ya integrados), `docs/d3d9-shared-audit.md` (H-A/H-B/H-C
falsificadas con logs reales: 249 draws DECR/cull=2 frente a 246 INCR/cull=3,
0 `shader failed`, 0 `framebuffer incomplete`; su §4 declaró la key y los
uniforms "cubiertos").

Objeto de este informe: SOLO lo que esos documentos no analizaron o dejaron
mal cerrado dentro de `build_pipeline_key` / `build_uniforms` /
`ShaderKey` / `PipelineKey`, los stages `D3DTOP_*` / `D3DTA_*`,
`texturefactor`, `fogcolor` / `fogstart` / `fogend`, `alpharef` en `fs.fog[3]`,
luces y materiales, y su traducción a uniform blocks GLES — buscando estados
que el juego usa en sombras/coronas y que `generate_glsl` trate distinto que
`generate_msl`.

Conclusión anticipada: el generador FF es ~99 % texto compartido
(`op_expr`, `arg_expr`, `cmp_expr`, `material_expr`, `msl_fog_and_alpha` son la
misma función para ambas plataformas); las divergencias reales viven en (a) dos
puntos donde el MISMO fuente significa algo distinto en GLSL ES que en MSL
(`pow`, `normalize`), (b) un punto ciego de la traza que impide diagnosticar
esta capa, y (c) una corrección a una afirmación del audit previo.

---

## H-0 [confianza ALTA — corrección a un documento previo, no es un bug]

El §3 de `docs/d3d9-shared-audit.md` afirma que `reset_state` se desvía de los
defaults D3D9 en `AMBIENTMATERIALSOURCE = 1 (COLOR1)` (citando `ff.cpp:210`) y
sugiere que eso podría explicar parte de "cosas sueltas". **Esa lectura es
errónea; no hay ninguna desviación.**

- `host/src/gfx/ff.cpp:210` fija `r[rs::diffusematerialsource] = 1`, no el
  ambient. En D3D9 `D3DMCS_COLOR1 = 1` ES el valor por defecto de
  `D3DRS_DIFFUSEMATERIALSOURCE`. Correcto.
- `D3DRS_AMBIENTMATERIALSOURCE` no se toca en `reset_state` (`ff.cpp:184-247`),
  luego queda `0` por el `s = FixedFunctionState{}` de `ff.cpp:185`.
  `D3DMCS_MATERIAL = 0` ES el default D3D9. Correcto.
- `specularmaterialsource = 2` (`ff.cpp:211`) = `D3DMCS_COLOR2`, default D3D9.
  Correcto. `emissivematerialsource` queda `0` = `D3DMCS_MATERIAL`, default.
  Correcto.
- Resto de defaults de iluminación verificados contra el SDK D3D9:
  `lighting = 1` (`:207`), `colorvertex = 1` (`:208`), `localviewer = 1`
  (`:209`), `normalizenormals` sin setear = `0` = FALSE ✓, `specularenable`
  sin setear = `0` ✓, `fogenable` sin setear = `0` ✓, `fogtablemode` /
  `fogvertexmode` sin setear = `0` = NONE ✓, `rangefogenable` unset = `0` ✓.
- Defaults por luz (`ff.hpp:29-43`): `type = directional (3)` ✓ (default D3D9),
  difusa blanca / especular y ambiente negras ✓, `direction = (0,0,1)` ✓,
  `range/falloff/attenuation/theta/phi = 0` ✓.

Efecto: se cierra una pista falsa. "Cosas sueltas" de iluminación NO vienen de
los defaults. No se propone ningún diff (no hay nada que arreglar).

---

## H-1 [confianza MEDIA — `pow()` en dominio indefinido: especular FF y falloff spot]

El único punto de la matemática de iluminación FF donde el mismo fuente MSL/GLSL
tiene semántica distinta por especificación de API.

- Metal/macOS: `pow(0.0, 0.0)` devuelve `1.0` en la práctica (libm de Metal).
- GLSL ES 3.2: `pow(x, y)` con `x = 0, y ≤ 0` es **indefinido**; el lowering
  habitual en Adreno (`exp2(y * log2(x))` → `exp2(0 * -inf)` = `exp2(NaN)` =
  `NaN`) produce `NaN`, y `saturate(NaN)` (`clamp`, prelude `ff.cpp:978-981`)
  también es indefinido.

Dos emisores, ambos en `host/src/gfx/ff.cpp`, función `ff_vertex`:

1. Especular (`ff.cpp:795-796`):
   ```cpp
   "    if (ndl > 0.0) { float3 H = normalize(dir + V); "
   "ls += att * pow(max(dot(N, H), 0.0), u.mat_power.x) * L.specular.rgb; }\n"
   ```
   El guarda `ndl > 0` NO excluye `dot(N, H) == 0` (H perpendicular a N con
   L·N > 0 es perfectamente posible en siluetas). Y el exponente
   `u.mat_power.x` es `Material.power`, cuyo **default es `0`**
   (`ff.hpp:51`; `reset_state` no toca `st.material`, `ff.cpp:184-247`): si el
   juego habilita `SPECULARENABLE` con materiales de `Power = 0` (pintura de
   vehículos en GTA SA), `pow(0.0, 0.0)` diverge entre plataformas.
2. Spot (`ff.cpp:787-788`):
   ```cpp
   "    float spot = rho > L.p1.y ? 1.0 : (rho <= L.p1.z ? 0.0 : "
   "pow(max((rho - L.p1.z) / max(L.p1.y - L.p1.z, 1e-6), 0.0), L.p0.y));\n"
   ```
   con `p1.y = cos(theta/2)`, `p1.z = cos(phi/2)` (`ff.cpp:519-520`) y
   `p0.y = falloff`, cuyo **default es `0`** (`ff.hpp:37`). Cono spot con
   `falloff == 0` y `rho` exactamente en el borde de penumbra → `pow(0,0)`.

Qué hace Metal: píxel especular `1.0 × att × L.specular` (brillo completo,
estable, D3D-plausible con Power 0). Qué hace Android: `NaN` → color
indefinido en ese píxel.

Síntoma visual esperado: **destellos puntuales que parpadean con la cámara**
(sparkle de 1 píxel, no regiones), solo sobre superficies con
`SPECULARENABLE` (vehículos, no sombras) o dentro de conos spot (farolas).
Encaja con "cosas sueltas", NO con sombras regionales. No parpadea por estado
stencil/depth: la traza `[DRAW]` es estable mientras el píxel falla.

Falsificador barato (sin rebuild, con traza existente): los draws afectados
llevan `light=1` en `[DRAW]` (`renderer_gles.cpp:1597`) y el defecto es
puntual/móvil con la cámara, no regional. Si los glitches son regiones
oscuras estables en draws `light=0`, H-1 queda descartada. Confirmación
fuerte: parche diagnóstico que fije `SPECULARENABLE = 0` (o pinzar
`power/falloff` a `1e-4`) y observar si el sparkle desaparece.

Diff mínimo exacto (NO aplicado; este rol no edita):

- Archivo: `host/src/gfx/ff.cpp` (compartido, pero el cambio vive en la rama
  exclusiva GLSL — el MSL emitido es byte-idéntico, macOS intacto).
- Función: `ff_vertex` (líneas 785-796).
- Antes (texto generado, ambas plataformas):
  `pow(max(dot(N, H), 0.0), u.mat_power.x)` y
  `pow(max((rho - L.p1.z) / max(L.p1.y - L.p1.z, 1e-6), 0.0), L.p0.y)`.
- Después (solo cuando `lang == sm::Lang::glsl`): pinzar la base,
  p. ej. `pow(max(dot(N, H), 1e-7), u.mat_power.x)` y
  `pow(max((rho - L.p1.z) / max(L.p1.y - L.p1.z, 1e-6), 1e-7), L.p0.y)`,
  o equivalentemente `(... <= 0.0 ? (L.p0.y <= 0.0 ? 1.0 : 0.0) : pow(...))`
  para replicar exactamente el `1.0` de Metal con exponente 0.
- ¿Toca macOS?: **no** (rama `glsl_` exclusiva; `generate_msl` no cambia ni un
  byte). Riesgo Android: nulo funcional (solo elimina el `NaN`); coste cero.

---

## H-2 [confianza MEDIA-BAJA — `normalize()` sin guarda: `V`, `reflect()` y `H`]

Tres normalizaciones sin guarda de longitud cero en el mismo `ff_vertex`
(`host/src/gfx/ff.cpp`), donde N sí está guardado (`:759-761`
`length(N) > 0 ? normalize(N) : N`) pero estas no:

- `V = normalize(-vpos.xyz)` con `local_viewer` (`:770`): `vpos == 0` =
  vértice exactamente en la posición de la cámara.
- `reflect(normalize(vpos.xyz), N)` para `coord_mode == 3`
  (`cameraspacereflectionvector`, `:819-820`): mismo caso degenerado.
- `H = normalize(dir + V)` (`:796`): `dir == -V` (luz direccional justo
  detrás del observador).

Qué hace Metal / qué hace Android: en ambas `normalize(0)` da `NaN`
(`0 * rsqrt(0)`), así que el artefacto (mancha especular/UV corrupta) **sería
idéntico en macOS**. Como macOS es bueno, estos inputs no ocurren en el juego
normal… salvo un caso límite propio de sombras: la **shadow-camera pegada al
oclusor** (`sp_shadow_camera_update`, cámara de blob). Un vértice a distancia
~0 de esa cámara + `local_viewer` + redondeo fp32 distinto en Adreno puede dar
`NaN` esporádico (un frame sí, otro no) → **blob corrupto intermitente**,
mientras en Metal el mismo frame redondea a distinto y sobrevive.

Síntoma visual esperado: sombra de blob (ped/vehículo) con forma incorrecta
**un frame de cada N**, no parpadeo continuo. Falsificador barato: correlación
traza `[DRAW]` (draws a shadow-raster: `rt` pequeño, p. ej. 128–256 px,
`renderer_gles.cpp:1589`) con frames de glitch del blob; en laboratorio,
unit test que evalúe el VS generado con `vpos = 0` bajo glslang/validator no
vale (es semántico, no sintáctico): el falsificador real es instrumentar
`vpos` (ver H-3) o pinzar en diagnóstico.

Diff mínimo exacto (NO aplicado):

- Archivo: `host/src/gfx/ff.cpp`, función `ff_vertex`.
- Antes (`:770`): `"  float3 V = {};\n", k.local_viewer ?
  "normalize(-vpos.xyz)" : "float3(0.0, 0.0, -1.0)"`.
- Después: `"  float3 V = {};\n", k.local_viewer ?
  "(length(-vpos.xyz) > 0.0 ? normalize(-vpos.xyz) : float3(0.0, 0.0, -1.0))" :
  "float3(0.0, 0.0, -1.0)"` (mismo patrón ya usado para `N` en `:759-761`);
  análogo para el `reflect` de `:819-820` y `H` de `:796`.
- ¿Toca macOS?: **sí, pero es no-op práctico** (solo cambia el caso degenerado
  que hoy es `NaN` en ambas). Si se exige riesgo macOS cero, gating por
  `lang == glsl` como en H-1.

---

## H-3 [confianza ALTA como carencia, valor diagnóstico — la traza `[DRAW]` es ciega a toda esta capa]

`trace_draw` (`host/src/gfx/renderer_gles.cpp:1580-1599`) vuelca por draw:
`prim/n/idx`, RT, `vs/ps`, `stage_count`, `tex0`, blend, `mask`,
depth/stencil/caras/máscaras, `cull`, `bias`, y de la key solo
`pre/light/fog_source/fog_mode/at` (`:1597-1598`). **No vuelca nada más de
esta capa**: ni `specular_enable`, ni `light_types[8]`, ni
`diffuse/ambient/specular/emissive_source`, ni `normalize_normals`,
`local_viewer`, `range_fog`, ni `texturefactor`, ni
`fog start/end/density`, ni `alpharef`, ni `mat_power`, ni los
`color_op/alpha_op/args` de los stages.

Consecuencia: los "0 `shader failed` / `framebuffer incomplete`" de los logs
reales **no descartan ningún bug de iluminación/materiales/niebla/alpha** —
un `pow-NaN` (H-1), un `material_source` inesperado o un `texturefactor`
corrupto son invisibles en la traza actual aunque el estado stencil/depth sea
perfecto. Todos los falsificadores de H-1/H-2 dependen de esta instrumentación.

Diff mínimo exacto (NO aplicado; solo `renderer_gles.cpp`, macOS intacto por
construcción):

- Archivo: `host/src/gfx/renderer_gles.cpp`, función `trace_draw`
  (`:1580-1599`).
- Después del `fprintf` actual, añadir (o extender el formato con) una línea:
  ```cpp
  std::fprintf(stderr,
      "[DRAW-FF] spec=%u norm=%u viewer=%u ds=%u/%u/%u/%u lt=%u%u%u%u%u%u%u%u "
      "tf=%08x fog=%g/%g/%g ar=%u power=%g\n",
      k.shader.specular_enable, k.shader.normalize_normals, k.shader.local_viewer,
      k.shader.diffuse_source, k.shader.ambient_source, k.shader.specular_source,
      k.shader.emissive_source,
      k.shader.light_types[0], k.shader.light_types[1], k.shader.light_types[2],
      k.shader.light_types[3], k.shader.light_types[4], k.shader.light_types[5],
      k.shader.light_types[6], k.shader.light_types[7],
      c.fs.texture_factor[0] /* +1..3 si se quiere */,
      c.fs.fog[0], c.fs.fog[1], c.fs.fog[2], static_cast<unsigned>(c.fs.fog[3]),
      c.vs.mat_power[0]);
  ```
  (Ajustar especificadores a los tipos reales: `uint8_t` con `%u`,
  `float` con `%g`.)
- ¿Toca macOS?: **no** (`trace_draw` solo existe en `renderer_gles.cpp`).
  Coste: solo log en captures (`MA_TRACE_TRIGGER`); cero en release.

---

## H-4 [confianza BAJA — micro-divergencia real pero hoy inocua: `vi.pos`]

- Metal entrega al fragmento el `in.pos` interpolado del clip-space D3D
  (con el half-pixel offset ya aplicado, `ff.cpp:753-754`).
- GLES lo sustituye por `vi.pos = gl_FragCoord` (`ff.cpp:1139`): coords de
  ventana a centros de píxel (+0.5) con Y en convención GL (arriba-abajo
  invertida respecto al clip D3D).
- Verificado inocuo hoy: **ningún fragmento generado lee `in.pos`/`vi.pos`**
  (grep en `ff.cpp`/`sm_msl.cpp`: solo aparece en el pool-shader propio de
  cada backend — `renderer_metal.mm:92` y su gemelo GLES —, no en código
  generado). Los `vPos`/`vFace` de shader model (`Reg::misctype`,
  `sm.cpp:358`) caen en `default: fail("unsupported source register type")`
  (`sm_msl.cpp:292-294`) → programa rechazado en AMBAS plataformas → draw
  omitido en ambas (mismo comportamiento, no divergencia); igual que las
  instrucciones predicadas (`sm_msl.cpp:376-377`).

No se propone diff. Se documenta para que (a) nadie "arregle" `vi.pos`
rompiendo la equivalencia actual, y (b) si algún día se soporta `vPos`, el
mapeo deba compensar el flip de Y solo en la rama GLSL.

---

## Verificado idéntico (esta capa, sin acción — no re-arreglar)

- Compactación de luces 16→8 (`active_light_slots`, `ff.cpp:271-290`): la
  **misma** función alimenta `k.light_types` (`:333-336`) y `build_uniforms`
  (`:493-522`); `type == 0` = apagada y `light::directional = 3`
  (`d3d9_defs.hpp:360-364`) nunca colisiona con "apagada". Slots inactivos
  quedan a cero por `DrawCall call{}` (`d3d9.cpp:390` + `renderer.hpp:81`) y
  el shader los salta (`if (type == 0) continue`, `ff.cpp:773`). Sin ranciedad.
- `material_source` (`ff.cpp:292-298`) incorpora `colorvertex` Y la presencia
  del elemento COLOR en el layout a `diffuse/ambient/specular/emissive_source`
  de la key: mismo RS con distinto layout = distinta key. Correcto.
- Atenuación (`ff.cpp:783-784`, uniforms `:514-518`) y cono spot (`:787-788`,
  cosenos `:519-520`) replican D3D9 (corte `d > range → 0`, `1/(a0+a1·d+a2d²)`,
  `rho > cos(theta/2) → 1`). Idéntico por construcción (fuente única).
- Niebla empaquetada (`fs.fog` = start/end/density + `alpharef` en `fog[3]`,
  `:525-528`; `texturefactor` `:523`; `stage_constant` `:529-531`): llega
  completa a ambas; la guarda `fog.y != fog.x` (`:660`) y las ramas
  exp/exp2/linear (`:658-660`) son texto único.
- Alpha-test (`:361-363`, `:664-666`, `alpharef → fog[3]` en `:528`): texto
  único; `round()` es ties-away-from-zero tanto en GLSL ES como en MSL →
  **sin divergencia de redondeo** (verificado contra ambas specs, se descarta
  la hipótesis de tie-break).
- Stages (`:406-430`, `op_expr :599-635`, `arg_expr :578-597`): el GLSL solo
  cambia spelling (`glsl_fixups`, `ff.cpp:1013-1039`: `in.`→`vi.`,
  `discard_fragment()`→`discard` por el bug del preprocesador de Adreno,
  `as_type<float>`→`uintBitsToFloat`). Sin divergencia semántica.
- Transporte a uniform blocks: `draw()` sube `sizeof(c.vs)`/`sizeof(c.fs)` por
  UBO (`renderer_gles.cpp:682-683`, `uniform()` con caché por contenido
  `:1132-1139`) frente a `setVertexBytes/setFragmentBytes` en Metal
  (`renderer_metal.mm:542-543`); layouts `VSU`/`FSU` idénticos en orden y
  tamaño a `VertexUniforms`/`FragmentUniforms` (todo múltiplos de `float4`,
  sin padding divergente entre std140 y MSL para esta composición).
- Muestreo: `border_color` cuantizado a blanco/opaco vs negro/transparente en
  AMBOS (`renderer_gles.cpp:1349-1351` vs `renderer_metal.mm:1370`); expansión
  A8→`(0,0,0,A)`, L8→`(L,L,L,255)`, A8L8 (`formats.cpp:189-199`) compartida;
  `MIPMAPLODBIAS` descartado en `sampler_desc` (`d3d9.cpp:1058-1071`) en ambas
  (idéntico, no divergencia); `MAXMIPLEVEL→MIN_LOD` igual en ambas (ya notado
  en gles-vs-metal §9).
- Setters de luces/materiales acotados a 16 (`d3d9.cpp:2118-2151`), sin OOB.
- `vi.pos`/`vPos`: ver H-4 (inocuo hoy).

---

## Las 3 causas más probables de glitches NO cubiertas por los documentos previos

1. **`pow()` en dominio indefinido en la iluminación FF (H-1).** Especular con
   `Power = 0` (default de `Material`) y spot con `falloff = 0` (default de
   `Light`) emiten `pow(0,0)` en cuanto la geometría roza el caso degenerado:
   `1.0` estable en Metal, `NaN` en Adreno 619 → destellos puntuales que
   parpadean con la cámara sobre vehículos/superficies especulares y conos de
   farolas ("cosas sueltas"). Es la única divergencia semántica real
   encontrada en la matemática luz/material, y ningún log actual puede verla
   (H-3). Diff: pinzar la base solo en la rama GLSL de `ff_vertex`.
2. **`normalize()` sin guarda con cámara degenerada (H-2).** `V`, `reflect()`
   y `H` pueden dar `NaN` si un vértice coincide con la cámara; el caso que
   importa es la shadow-camera pegada al oclusor → blob con forma incorrecta
   un frame suelto. En Metal el mismo frame redondea distinto y sobrevive.
   Diff: guardas `length > 0` como ya tiene `N` (cambio compartido, no-op
   práctico en macOS).
3. **Borde de alpha-test × decodificación BC distinta (re-encuadre de D-06 con
   síntoma nuevo).** `docs/gles-vs-metal.md` D-06 declaró la decodificación BC
   por CPU "equivalente salvo ±1 LSB, estático" y la descartó como causa de
   *parpadeo*. Correcto para parpadeo — pero NO para **forma incorrecta
   estable**: los quads de sombra estática/almacenada sin mods usan alpha-test
   (`round(cur.a*255)` vs `u.fog.w`, `ff.cpp:664-666`), y un texel
   interpolado justo en el umbral cambia kill/no-kill con ±1 LSB de
   diferencia entre el decode CPU (GLES) y el decode HW (Metal). Resultado:
   contorno de sombra 1px distinto/estable en Android ("sombras con formas
   incorrectas" que NO parpadean). Falsificador barato: captura macOS vs
   Android de la misma escena con zoom al borde del quad (difiere 1px y es
   estable entre frames); en laboratorio, corpus de `gfx.glsl_validates` con
   quads alpha-testeados ya existe como vehículo. No se propone diff (el coste
   de igualar el redondeo HW supera el beneficio de 1px).

---

## Ideas de test de regresión (sin tocar `tests/CMakeLists.txt`)

En `tests/gfx/test_gfx.cpp` (existente; casos nuevos, sin GL):

- `light_slots_compact()`: enciende luces 0..7 y 8..15, afirma que
  `active_light_slots` compacta igual para key y uniforms (fija la coherencia
  key↔uniforms de H-verificado).
- `material_source_layout()`: mismo RS con layout con/sin COLOR0/COLOR1 →
  `diffuse/ambient/specular/emissive_source` distintos en la key (fija que el
  layout entra en la key).
- `ff_specular_pow_domain()`: key con `lighting=1, specular_enable=1`,
  material `power=0`, luz spot `falloff=0`; genera GLSL y afirma que el fuente
  no contiene `pow(` con base potencialmente cero sin pinza (falla hasta
  aplicar el diff de H-1; el MSL debe permanecer byte-idéntico: generar ambos
  y comparar el MSL con su snapshot).
