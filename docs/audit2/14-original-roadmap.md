# 14 — Invariantes del MacAndreas ORIGINAL (ROADMAP/README M0–M12) violados HOY por Android

- Fecha (UTC): 2026-12-05. Rol: subagente de investigación (solo lectura).
- Repo: `/home/jesus/.src/MacAndreas` (port a Android ARM64; todo el trabajo del port SIN COMMIT).
- Dispositivo real: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2.
- Backend conocido-bueno: `host/src/gfx/renderer_metal.mm` (macOS/Metal).
- Backend nuevo: `host/src/gfx/renderer_gles.cpp` (Android/GLES).
- Capa compartida: `host/src/gfx/d3d9.cpp`, `host/src/gfx/ff.cpp`/`ff.hpp`, `host/src/gfx/sm_msl.cpp`, `host/src/gfx/formats.cpp`, `host/src/gfx/bc_decode.cpp`.
- Idioma: ESPAÑOL.

## Restricciones respetadas

NO se ha editado NINGÚN archivo existente. NO se ha ejecutado `adb`, NO se ha reiniciado la app,
NO se ha reconstruido el APK, NO se ha instalado nada, NO se ha tocado hardware.
NO se ha modificado `renderer_gles.cpp`, `renderer_metal.mm`, `d3d9.cpp`, `ff.cpp`,
`GameActivity.java`, `manifests/`, `mods/`, `tests/`, `PROGRESS.md` ni `docs/*.md` existentes.
NO se ha delegado a otros agentes.
Comandos de SOLO LECTURA con timeout (`read`, `grep`, `python3` sobre `/tmp/opencode/*.log`,
`ls`, `mkdir -p`): ninguno colgado. TODO el resultado va en ESTE archivo NUEVO:
`/home/jesus/.src/MacAndreas/docs/audit2/14-original-roadmap.md`.

## Punto de partida (NO se re-analiza)

Aplicados y respetados (se citan para no repetirlos):
D-18 (`renderer_gles.cpp:806-814` `glColorMask(ALL)` antes de `state_={...}` tras `draw_light_pools`),
D-21 (`renderer_gles.cpp:407` `glDisable(GL_DITHER)`),
D-22 (`renderer_gles.cpp:1348` `MIRRORONCE→GL_CLAMP_TO_EDGE`),
D-02 + H-1/17 (`renderer_gles.cpp:459-462` cero-init depth con `GL_DEPTH_STENCIL`/`GL_UNSIGNED_INT_24_8`
y `renderer_gles.cpp:469-474` cero-init color por nivel con `GL_EXT_clear_texture`),
R-01 (`renderer_gles.cpp:1089-1105` `wait_for` drena TODOS los fences del lap anterior),
R-02 (`renderer_gles.cpp:395-396` anillo de índices 8→32 MB),
R-03 (`renderer_gles.cpp:1072-1078` `glFinish()` si expira el fence),
`debug_callback` (`renderer_gles.cpp:254-263`) que SIEMPRE registra `GL_DEBUG_TYPE_ERROR`,
`guarded_pow` solo rama GLSL (`ff.cpp:765-771`) y contador `[GLES] dsy shader`
(`renderer_gles.cpp:1188`).
Revertido `GL_DEPTH32F_STENCIL8→GL_DEPTH24_STENCIL8` (`renderer_gles.cpp:452` hoy `GL_DEPTH24_STENCIL8`;
Metal sigue `MTLPixelFormatDepth32Float_Stencil8` en `renderer_metal.mm:135,1225-1226,1250-1251`).
Mods desactivados por defecto en `GameActivity.java:60-86` (`CLASSIC_DEFAULTS`);
parches del manifest siguen HORNEADOS en `libgta_sa_native.so`.

## Falsificado con evidencia REAL (NO se re-propone)

- H-A/H-B/H-C (`docs/d3d9-shared-audit.md` §7): FALSIFICADAS con logs reales.
  `round2-gameplay.log` (8763 líneas, partida real) tiene 264 draws con `st=1`:
  129 `F(1,7,1,f8) B(1,7,1,f8) cull=3` (INCR) + 129 `F(1,8,1,f8) B(1,8,1,f8) cull=2` (DECR)
  + 6 quads `F(1,1,1,f4) cull=1` (ver §1). Las dos pasadas existen y están balanceadas.
  0 `shader failed`, 0 `framebuffer incomplete` en `round2-gameplay.log`,
  `round2-verify.log` (567 líneas, menú 60 fps, 4 programas),
  `fixes-verify.log`, `final-verify.log`.
- G-01 (`docs/audit/03-glsl.md`): FALSIFICADO. Contador `dsy` dio 0 programas con `dfdy`
  en partida real (`round2-gameplay.log`: `dsy shader: 0`). No hay `dsy` en esta escena.
- Centinela magenta en partida real: negativo. Fallback `glBufferSubData` 1.8-2.0 fps:
  inviable y retirado. `no vertex buffer bound`: 0 apariciones.
  0 `GL error`, 0 `crash`, 0 `MA_BLOCKER` en la última corrida.
- D-01..D-23 (`docs/gles-vs-metal.md`), S-01..S-06 (`docs/audit/01-state-cache.md`),
  R-01..R-04 (`docs/audit/05-rings.md`), F1..F5 (`docs/audit/04-d3d9-layer.md`),
  H1..H5 (`docs/shadow-glitch.md`), G-02..G-04 (`docs/audit/03-glsl.md`),
  H-1..H-4 (`docs/audit/17-depth-stencil.md`), H-1/H-2 (`docs/audit/18-lighting-ff.md`),
  I-01..I-06 (`docs/audit/16-roadmap-original.md`), H-01..H-08 (`docs/audit/10-natives-mods.md`),
  P-01..P-05 (`docs/audit/06-present-window.md`): LEÍDOS y NO repetidos.
  Todo lo de abajo es NUEVO y es del dominio "qué garantiza el original y Android hoy no lo cumple".

## Evidencia de hardware usada (solo lectura)

- `/tmp/opencode/round2-gameplay.log` (8763 líneas): partida real, 74 programas
  (todos desde caché salvo el arranque), 264 draws `st=1`, 12-25 fps en juego
  (`[GLES] 23.2 fps … 113 programs`, luego `25.5/11.3/18.1/12.3/19.8 fps`),
  6 capturas en frames 1785-1787 y 2085-2087, 6 `CLEAR` (`flags=1` para `rt=128x128 depth=0`
  + `flags=6` para `rt=1920x1080 depth=1`), `[WINDOW] surface attached 2313x1080`
  vs `[D3D9] swap chain 1920x1080`, `[GLES] presenting to 2313x1080 window (generation 1)`,
  `[GLES] GL_EXT_clear_texture available`.
- `/tmp/opencode/round2-verify.log` (567 líneas): menú, 60 fps, 4 programas.
  `fixes-verify.log` / `final-verify.log`: menú, 0 errores.

---

## 1. Pipeline EXACTO de sombras/luces del original (reconstruido desde ROADMAP/README)

Fuentes primarias: `ROADMAP.md:1946-1967` (M10 batch 2, pools), `ROADMAP.md:550-551` (M2 half-pixel),
`ROADMAP.md:775-785` (M4 traductor SM1.1-2.0, fog/alpha tras ps), `ROADMAP.md:1771-1779` (M9 16 luces),
`ROADMAP.md:184-247` (`reset_state`), `README.md:227,220-242` (`--pin-camera`, `--call`, `--settings`).

### 1a. Volúmenes stencil extruidos por CPU (z-fail de dos pasadas, Carmack invertido)

- El juego extruye siluetas en CPU cada frame (pads de 24 KB vía
  `manifest/silentpatch.yaml:448-465`, `host/src/native/silentpatch.cpp:844-854`;
  sin mod hace `malloc`/`free` por frame). Con `shadow-rotated-objects`
  (`silentpatch.yaml:1170-1180`, `silentpatch.cpp:2018-2034`) usa la matriz completa en X.
- Estados D3D llegan por `dev_set_render_state` (`d3d9.cpp:2180-2192`, almacén puro) y se traducen
  en `prepare_draw` (`d3d9.cpp:1126-1148`) a `DepthStencilDesc` (`renderer.hpp:41-58`).
  En GLES se aplican en `apply_depth_stencil` (`renderer_gles.cpp:1427-...`) vía `compare()`
  (`renderer_gles.cpp:217`) y `stencil_op()` (`renderer_gles.cpp:220-230`).
- Traza real (`renderer_gles.cpp:1598-1613`, formato `[DRAW]`):
  `prim=4 n=2046 idx=1` (trianglelist indexado, geometría UP por `vertex_ring_`
  `renderer_gles.cpp:694-695,755-758`), `tex0=0x0`, `blend=1 1/2 op1` (ZERO/ONE = no-op de color,
  solo marca stencil), `z=1/0/f4` (depth test ON, write OFF, `LESSEQUAL=4`),
  `st=1 ref=0 rm=ff wm=ff`, `F(1,7,1,f8) B(1,7,1,f8) cull=3` (INCR_WRAP) y su gemela
  `F(1,8,1,f8) B(1,8,1,f8) cull=2` (DECR_WRAP). 129+129 en la partida real: **las dos pasadas existen**.
- El quad de oscurecido posterior es distinto y único por frame (6 apariciones en 6 frames capturados):
  `prim=6 n=4 idx=0` (trianglefan, quad), `blend=1 5/6 op1` (SRCALPHA/INVSRCALPHA),
  `mask=f`, `z=0/0/f8` (depth OFF), `st=1 ref=1 rm=ff wm=ff`,
  `F(1,1,1,f4) B(1,1,1,f4) cull=1` (NONE), `pre=1 light=0 fog=0/0 at=7`.
  `FUNC=4 (LESSEQUAL)` con `ref=1` significa `1 <= stencil` → oscurece donde `stencil>=1`.
  Es `pretransformado` (`pre=1`), mientras los volúmenes son `pre=0` (proyectados con `wvp`).
  Esta asimetría `pre=0` vs `pre=1` es la que V-01 explota.

### 1b. Sombras de cámara / blobs (peds, coches, armas, jetpack)

- `CRealTimeShadow::Update` pasa la entidad en vez del clump
  (`silentpatch.yaml:1787-1792`, `0x0070665c`) y redirige a `sp_shadow_camera_update`
  (`silentpatch.yaml:1794-1799`, `0x00706662`; `silentpatch.cpp:3066-3098`):
  `RwCameraClear(camera,colour,3u)` (`:3077`, flags `3`=color+Z, **sin bit 4 de stencil**),
  `RwCameraBeginUpdate` (`:3078`), dibujo de la entidad (`shadow_render_object`, `:3081/:3092`),
  arma del ped (`:3085`) y jetpack, `ShadowInvertRaster` (`:3095`), `RwCameraEndUpdate` (`:3096`).
- En el host es cambio de targets: `dev_set_render_target` (`d3d9.cpp:1953-1971`) y
  `dev_set_depth_stencil_surface` (`d3d9.cpp:1987-1994`), resueltos en `bind_targets()`/`fbo()`
  (`renderer_gles.cpp:951-980` / `982-999`). `dev_clear` (`d3d9.cpp:2012-2029`) → `GlesRenderer::clear`
  (`renderer_gles.cpp:606-659`). La cámara limpia color+Z pero nunca stencil: invariante original
  que el backend debe tolerar (páginas frescas a cero en Metal `renderer_metal.mm:308-317`,
  cero-init en creación en GLES `renderer_gles.cpp:459-462`).

### 1c. Sombras estáticas / almacenadas (quads con alpha-test)

- Vanilla: quads oscuros recortados por alpha-test. Con SilentPatch siempre se fuerzan a
  `ALPHAFUNC=ALWAYS` y se restaura después: `sp_render_shadows_alpha_always`
  (`silentpatch.cpp:963-978`), invocado desde `0x0053e0c3` (estáticas) y `0x0053e0c8` (almacenadas)
  (`silentpatch.yaml:563-572`, sin `setting:`, siempre activo).
  Con `CLASSIC_DEFAULTS` (`GameActivity.java:60-86`, `script_fixes=false` pero alpha-always sin setting)
  el forzado SIGUE activo; sin mods el juego volvería a su `ALPHAFUNC/ALPHAREF`.
- El alpha-test se emula en el shader generado, idéntico en ambas plataformas en fuente:
  `build_pipeline_key` (`ff.cpp:361-363`), `build_uniforms` guarda `alpharef` en `fs.fog[3]`
  (`ff.cpp:528`), descarte `round(cur.a*255.0)` contra `u.fog.w` (`ff.cpp:664-666`).
  V-02 demuestra que "idéntico en fuente" no es "idéntico en píxel" cuando el texel viene de
  decode CPU con truncamiento (GLES) vs decode HW con redondeo (Metal/PC).

### 1d. Light pools distantes (Project2DFX, NO son sombras pero comparten depth)

Reconstrucción literal de `ROADMAP.md:1948-1959` (M10 batch 2):

- Upstream engancha el device D3D9 para trocar el depth principal por una textura `INTZ` y dibuja
  los pools con su pixel shader propio (`LightVolumes.ps`, compilado por `fxc` en build time,
  sin bytecode para el traductor). El port añade `Renderer::draw_light_pools`:
  Metal **termina su render encoder** y dibuja los rects de los pools aditivamente con un port
  Metal del shader que **lee la textura de profundidad**, que el siguiente draw reabre con depth.
  `d3d9::draw_light_pools` (`d3d9.cpp:3002-3014`, con guarda
  `render_target==backbuffer && depth_stencil==auto_depth`) y
  `d3d9::main_scene_transforms` (`d3d9.cpp:2987-3000`) le pasan view/proyección.
  El nativo hace el resto de `RenderDepth` en CPU (selección de pools, rects en pantalla,
  inversa view-proyección y constantes de fog) desde un `mid_hook` tras `CRenderer::RenderRoads`
  (`0x53dfe2`). **Los vecinos horizontales para la normal de superficie están a 2 px en vez de 1**:
  desde vistas altas, píxeles vecinos horizontales a 150-300 m difieren en ~1 ulp de profundidad
  y la tangente a 1 px convertía los pools en ruido de columnas (`ROADMAP.md:1957-1959`).
- Implementación Metal (`renderer_metal.mm:719-758`): `end_encoder()` (`:727`), `ensure_cmd()`,
  `renderPassDescriptor` con `loadAction=Load`/`storeAction=Store` (`:733-734`),
  `pool_pipeline()` (`:1262-1282`), `drawPrimitives TRIANGLE vertexStart 0` (`:755`), sin anexo depth.
  Fragmento (`renderer_metal.mm:90-117`): `depth2d<float>.read`, umbral `0.9999999` (`:94`),
  `pool_world` (`:81-85`) + `pool_neighbour` con `±2,0` en X y `±0,1` en Y (`:96-99`),
  `falloff/fog/ground/wall/surface` (`:109-116`), salida `float4(colour*falloff*fog*surface,0)`.
- Implementación GLES (`renderer_gles.cpp:768-820`): `bind_targets(color_,nullptr)` (`:788`),
  `glUseProgram(pool_program_)`, `u_inverse`/`u_fog` (`:793-794`), `vertex_ring_.write` (`:800`),
  `bind_unit0(depth_)` (`:802`), `ONE,ONE` (`:803-805`), máscara `RGB` sin alfa (`:806`),
  `Disable(DEPTH/STENCIL/CULL)` (`:807-809`), `glColorMask(ALL)` restaurada (`:813`, fix D-18),
  `state_={...}` (`:814`), `set_viewport/scissor` full (`:816-817`), `glDrawArrays TRIANGLES` (`:818`).
  Vertex (`renderer_gles.cpp:95-106`): `gl_Position=(pos_uv.x,-pos_uv.y,0,1)` (niega Y);
  fragmento (`:108-154`): `texelFetch(d,p,0).r`, mismo umbral `0.9999999` (`:130`),
  mismos `±2,0` / `±0,1` (`:132-135`), misma `falloff/fog/surface` (`:145-152`).
  Con `CLASSIC_DEFAULTS` (`distant_lights=false`, `distant_light_shadows=false`,
  `project2dfx.cpp:293-307,1377-1382` early-out `if(!st.render||!st.pools) return`) los pools
  están DORMIDOS hoy: este invariante se verifica como dormido, no como causa actual.
  Se cita para probar que el original se revisó (INTZ / 32F / 2 px / fin del encoder).

### 1e. Distancias, luces, half-pixel, BC, fog

- 8 sitios `push 40.0 × shadow_distance` (def. 4, clamp 1..8) + 10 `fmul` intensidad estática `2/256`
  (`manifest/project2dfx.yaml:108-256`, `project2dfx.cpp:1476-1481,1483`,
  `project2dfx.cpp:203,299`). Hoy `shadow_distance=1` (`GameActivity.java:80`) → rango vanilla 40 m.
- D3D9 guarda 16 luces (0-7 slots + primera libre para extras) (`ROADMAP.md:1771-1779`);
  compactación `active_light_slots` (`ff.cpp:271-290`) idéntica en ambas.
- Half-pixel offset D3D9 (M2 `ROADMAP.md:550-551`): pretransformados y transformados con offset
  de medio píxel; 8 luces, gen/transform de texcoords, todos los stage ops, specular, fog por
  vértice/tabla, alpha-test; blend/depth/stencil/sampler a objetos cacheados.
- DXT1/3/5 como BC1/2/3 (Apple Silicon BC nativo; Android decode CPU `bc_decode.cpp:25-113`).
- Fog y alpha-test aplicados tras el pixel shader (M4 `ROADMAP.md:775-785`).

---

## 2. Hallazgos NUEVOS (ordenados por confianza; ninguno es H-A/H-B/H-C ni D-01..D-23 ni S/R/F/G/I/P previos)

### V-01 (alta-media) — Signo Y del half-pixel invertido en geometría transformada: volúmenes (pre=0) vs quads (pre=1) desalineados 1 px

- **Original (Metal/macOS/vanilla):** D3D9 exige medio píxel de offset para alinear centros de texel.
  El generador FF lo aplica en clip D3D antes de presentar a la API:
  `ff.cpp:753-754` `o.pos.xy += float2(1.0/u.viewport.z, -1.0/u.viewport.w)*o.pos.w`
  (X `+1/W`, Y `-1/H`). En Metal `o.pos` va directo a `[[position]]`
  (`ff.cpp:699-700` `float4 pos [[position]]`; viewport en double
  `renderer_metal.mm:596-604`). Para pretransformados el NDC ya trae su flip:
  `ff.cpp:746-747` `ndc=(P.xy+float2(u.depth_range.z,0.0)+0.5-vp.xy)/vp.zw*float2(2,-2)+(-1,1)`
  (Y con `*-2`, medio píxel `+0.5` en ambos ejes, más `depth_range.z` = `g_offset_2d_x`
  de `d3d9.cpp:1121` / `g_offset_2d_x` `d3d9.cpp:40`).
- **Android hoy:** el MISMO `ff_vertex` compartido, pero el epílogo GLSL espeja Y y remapea Z:
  `ff.cpp:1127` `gl_Position=float4(o.pos.x,-o.pos.y,2.0*o.pos.z-o.pos.w,o.pos.w)`
  (comentario `ff.cpp:1124-1125` "y is mirrored, z [0,1]→[-1,1]").
  El offset `-1/H` de `ff.cpp:754`, calculado en clip D3D, tras el `-o.pos.y` se vuelve `+1/H`
  en clip GL. Es decir: X correcto, Y con signo invertido (error de `2/H` en NDC = 1 px).
  La rama pretransformada (`ff.cpp:746`) ya incluye su propio `*-2` en Y, por lo que su neto tras
  el espejo GLSL NO es el mismo caso que la rama transformada: **volúmenes (`pre=0`,
  `z=1/0/f4`, `F(1,7/8...)`, traza `pre=0`) y quads de oscurecido (`pre=1`,
  `prim=6 n=4`, `z=0/0/f8`, `F(1,1,1,f4)`) dejan de compartir la misma rejilla de 1 px**.
  `renderer_gles.cpp:12` documenta el espejo pero no el medio píxel; D-12 verificó
  winding/viewport/scissor pero NUNCA el signo del half-pixel.
- **Síntoma esperado:** bordes de stencil desplazados 1 px en vertical respecto al quad que los lee.
  Con `LESSEQUAL` en el borde exacto volumen-vs-escena (`d3d9.cpp:1126-1128`,
  `apply_depth_stencil`), 1 px decide `INCR/DECR` vs no-op en píxeles de silueta.
  En estático: forma incorrecta estable de 1 px. En movimiento: el conjunto de píxeles-borde
  cambia por frame → **parpadeo de silueta** aunque `INCR/DECR/cull/ref/masks` sean perfectos
  (coherente con 129/129 balanceados y 0 `incomplete`). Los 6 quads `pre=1` no parpadean solos;
  parpadea su *alineación* con los 258 volúmenes `pre=0`. Encaja con "sombras que parpadean con
  formas incorrectas" y NO con "todo mal a la vez".
- **Falsificador barato (sin adb, sin rebuild por mi parte; lo ejecuta el coordinador):**
  1. En Linux (test ya existente `tests/gfx/test_shadergen.cpp`, estilo `--check-glsl`):
     generar MSL y GLSL para la misma `ShaderKey` transformada (`lighting=0`, `pretransformed=0`,
     viewport 640x480) con `wvp=identidad`; evaluar el `o.pos.y` antes del epílogo y el
     `gl_Position.y` después: hoy difieren en `2/H` respecto a Metal. Si difieren, V-01 confirmado
     sin hardware. 2. En dispositivo: misma escena pineada (`--pin-camera`, `README.md:227`),
     zoom 2x a borde de sombra vertical: Metal/macOS vs Android difieren 1 px en vertical en
     geometría transformada pero coinciden en quads pretransformados (menú/texto).
- **DIFF MÍNIMO exacto (propuesto, NO aplicado):**
  - Archivo: `host/src/gfx/ff.cpp` (compartido, pero SOLO rama `Lang::glsl`; MSL byte-idéntico).
  - Función: `ff_vertex` (`ff.cpp:752-754`).
  - Antes:
    ```cpp
    s += "  o.pos = u.wvp * P;\n";
    s += "  o.pos.xy += float2(1.0 / u.viewport.z, -1.0 / u.viewport.w) * o.pos.w;\n";
    ```
  - Después:
    ```cpp
    s += "  o.pos = u.wvp * P;\n";
    s += lang == sm::Lang::glsl
        ? "  o.pos.xy += float2(1.0 / u.viewport.z, 1.0 / u.viewport.w) * o.pos.w;\n"  // espejo Y: Y +1/H
        : "  o.pos.xy += float2(1.0 / u.viewport.z, -1.0 / u.viewport.w) * o.pos.w;\n";
    ```
    (Alternativa equivalente: aplicar el offset DESPUÉS del espejo en `generate_glsl`
    `ff.cpp:1126-1127`, mismo gating. Elegir una, no ambas.)
  - ¿Toca macOS?: **NO en comportamiento** (rama `glsl_` inalcanzable desde `generate_msl`;
    verificar con `--dump-msl` antes/después: diff vacío). Riesgo Android: 1 px vertical en
    transformada; si el diagnóstico confirma, es corrección hacia D3D9 real.
  - Nota: la rama pretransformada (`ff.cpp:746`) NO se toca en este diff; si tras V-01 las dos
    ramas siguen a 1 px, el siguiente paso es el mismo gating allí, no aquí.

### V-02 (media-alta) — `pow(abs(a),b)` sin guarda en el traductor SM (custom pipelines): el `guarded_pow` de FF no cubre SM

- **Original (Metal/macOS/vanilla):** `pow(0.0,0.0)==1.0` en la práctica (libm Metal).
  En FF ya se guardó SOLO para GLSL (`ff.cpp:765-771` `guarded_pow`: `(exp==0?1:pow(base,exp))`
  cuando `lang==glsl`, MSL intacto). El M9/M4 usan pipelines custom (edificios día/noche,
  env-map de vehículos, skinning, post efectos, agua) por `sm::*` (`sm_msl.cpp`, `sm.hpp:207-209`;
  `ROADMAP.md:775-785`: SM1.1-2.0→MSL, SM3/predicación/MRT/depth rechazados, 0 draws saltados).
  En partida real hay 74 programas (vs 4 en menú): la mayoría son custom.
- **Android hoy:** `sm_msl.cpp:543` emite sin guarda y sin distinción de lenguaje:
  `case op::pow: write(s,in,"pow(abs("+src(a)+"), "+src(in.src[1])+")")`.
  `abs` evita base negativa pero deja `pow(0,0)` indefinido en GLSL ES 3.2
  (Adreno lo baja a `exp2(0*log2(0))=exp2(NaN)=NaN`), mientras Metal da `1.0`.
  Contraste: `log` (`sm_msl.cpp:510,524`: `log2(abs(a))`) y `exp` (`:509,515`) también son
  indefinidos en `0`/`-inf`, pero `pow` es el único con divergencia estable `1.0` vs `NaN`
  documentada en `docs/audit/18-lighting-ff.md` H-1 para FF y dejada SIN cubrir para SM.
  Los volúmenes stencil (`light=0`, `tex0=0x0`, `vs=0 ps=0`) NO usan `pow`; por eso V-02 NO explica
  sombras volumétricas, sino **"cosas sueltas"**: destellos puntuales que parpadean con la cámara
  sobre vehículos/superficies con pipelines custom (env-map, skinning con `Power=0` o `falloff=0`
  en constantes `VertexConstants`/`PixelConstants`, `d3d9.cpp:1110-1118`).
  `round2-gameplay.log` tiene 0 `shader failed` (válido pero semánticamente distinto), coherente.
- **Síntoma esperado:** sparkle de 1 px móvil con la cámara, solo en draws con `vs/ps !=0`
  en `[DRAW]` (`renderer_gles.cpp:1605`), nunca en regiones `vs=0 ps=0` (volúmenes/quads).
  Estable entre frames con cámara fija, parpadeante al mover (screen-space).
- **Falsificador barato (Linux, sin hardware):** en `tests/gfx/test_shadergen.cpp` (ya existe,
  `--check-glsl` con glslangValidator), generar GLSL para `op::pow` con `a=0,b=0` y afirmar que
  el fuente NO contiene `pow(` sin guarda (falla hoy: contiene `pow(abs(...),...)` desnudo);
  y generar MSL para el mismo programa y afirmar byte-idéntico antes/después del fix.
  En dispositivo (una corrida, ver §3): correlación `[DRAW] vs/ps!=0` + defecto puntual móvil
  vs `vs/ps==0` + defecto regional estable (V-01/V-03).
- **DIFF MÍNIMO exacto (propuesto, NO aplicado):**
  - Archivo: `host/src/gfx/sm_msl.cpp` (compartido, pero SOLO rama `glsl_`; MSL idéntico).
  - Función: `ma::gfx::sm::Translator::body`, zona `sm_msl.cpp:543`.
  - Antes: `case op::pow: write(s, in, std::format("pow(abs({}), {})", src(a), src(in.src[1]))); break;`
  - Después:
    ```cpp
    case op::pow: write(s, in, glsl_ ? std::format("(({1}) == 0.0 ? 1.0 : pow(abs({0}), {1}))", src(a), src(in.src[1]))
                                      : std::format("pow(abs({}), {})", src(a), src(in.src[1]))); break;
    ```
    (Mismo patrón que `ff.cpp:768-771`; `glsl_` ya existe como miembro del traductor,
    usado en `sm_msl.cpp:565-566` para `dsy`. Si `glsl_` no fuera accesible en ese `case`,
    alternativa 100% GLES sin tocar compartido: post-proceso de texto en `generate_glsl`
    `ff.cpp:1086-1091`, más frágil; se propone la rama por ser local y testeable.)
  - ¿Toca macOS?: **NO** (rama `glsl_` inalcanzable desde `generate_msl`; MSL byte-idéntico,
    comprobable con `test_shadergen --dump-msl` diff vacío). Riesgo Android: nulo funcional
    (solo elimina `NaN`; coste cero).

### V-03 (media) — Truncamiento entero en `bc_decode.cpp` (±1 LSB) amplificado por `round(cur.a*255)` en quads estáticos (mods con alpha-test vanilla)

- **Original (Metal/macOS/vanilla):** DXT1/3/5 suben como BC1/2/3 HW (Metal `BC1/2/3_RGBA`,
  `renderer_metal.mm:132-134`). El descarte alfa es `round(cur.a*255.0)` contra `alpharef`
  (`ff.cpp:664-666`, `alpharef→fs.fog[3]` en `ff.cpp:528`, key en `ff.cpp:361-363`).
  Con HW el texel interpolado redondea (último bit según HW).
- **Android hoy:** decode por CPU (`renderer_gles.cpp:499-504,529` → `decode_bc`,
  `bc_decode.cpp:84-113`): interpolación entera con truncamiento:
  `mix()` (`bc_decode.cpp:21`: `(wa*a+wb*b)/div` sin `+div/2`),
  alfa BC3 (`bc_decode.cpp:64`: `((7-i)*a0+i*a1)/7`, `:68`: `((5-i)*a0+i*a1)/5`).
  `expand565` (`:13-19`) replica bits igual que D3D (correcto).
  D-06 declaró "±1 LSB, estático" y G-02 lo conectó con alpha-test pero concluyó
  "sin diff limpio solo-GLES". Esa conclusión es revisable: `decode_bc` SOLO lo llama GLES
  (`grep`: `renderer_gles.cpp:529` único llamador; `renderer_metal.mm` nunca lo llama,
  usa BC nativo). Editar `bc_decode.cpp` es **efectivamente GLES-only** aunque el archivo sea
  compartido: el binario macOS no cambia de comportamiento (código muerto allí).
  Con mods desactivados (`CLASSIC_DEFAULTS`, `sp_render_shadows_alpha_always` sigue activo
  pero `script_fixes=false` y `shadow_distance=1` devuelven intensidad vanilla en parte del
  pipeline) los quads estáticos/almacenados que SÍ usan alpha-test vanilla tienen texels justo
  en el umbral `alpharef` entero: `round(a*255)` cambia `kill/no-kill` con ±1 LSB →
  **contorno de sombra 1 px distinto/estable vs macOS** ("formas incorrectas" que NO parpadean).
  No explica parpadeo por sí solo; compone con V-01 (1 px half-pixel + 1 px decode = hasta 2 px
  estables en bordes alpha-testeados).
- **Síntoma esperado:** agujeros/bordes distintos ESTABLES entre frames en quads con cutout
  (vegetación, verjas, pelo con DXT1 punch-through `bc_decode.cpp:37-43`, sombras estáticas),
  1 px, sin correlación con `st` (muchos llevan `st=0`) ni con cámara más allá de LOD.
- **Falsificador barato (Linux, sin hardware):** test unitario (estilo `tests/gfx/test_gfx.cpp`)
  que decodifique bloques BC1 límite (`c0==c1±1`, modo 3-colores+transparente) y BC3 alfa límite
  y compare `round(a*255)` CPU vs valor HW documentado (spec BC: interpolación con redondeo);
  falla hoy por 1 en los casos límite. En dispositivo: capturas con `alpharef±1`
  (vía `--call` a `SetRenderState ALPHAREF` o dos runs con `texturefactor` distinto):
  si el borde salta, hay texels en el umbral y V-03 contribuye.
- **DIFF MÍNIMO exacto (propuesto, NO aplicado):**
  - Archivo: `host/src/gfx/bc_decode.cpp` (compartido en árbol, muerto en Metal).
  - Funciones: `mix()` (`:21`), `interpolated_alpha()` (`:64,:68`), `color_block()` (`:33-34,:39`).
  - Antes: `return (wa*a+wb*b)/div;` / `((7-i)*a0+i*a1)/7` / `((5-i)*a0+i*a1)/5`.
  - Después (redondeo como HW/spec, sin cambiar firma):
    ```cpp
    uint8_t mix(uint8_t a, uint8_t b, int wa, int wb, int div) { return static_cast<uint8_t>((wa * a + wb * b + div / 2) / div); }
    // y análogo +3 en /7, +2 en /5:
    // a[i+1] = ((7-i)*a0 + i*a1 + 3) / 7;  a[i+1] = ((5-i)*a0 + i*a1 + 2) / 5;
    ```
  - ¿Toca macOS?: **NO en comportamiento** (Metal nunca llama `decode_bc`; el cambio es no-op
    allí por inalcanzabilidad; verificar por inspección + `grep decode_bc host/src/gfx/renderer_metal.mm`
    vacío). Riesgo Android: ±1 LSB hacia el valor HW/spec; coste cero en runtime (solo upload).
  - Si el coordinador exige riesgo macOS literalmente cero (ni siquiera archivo compartido),
    alternativa solo-`renderer_gles.cpp`: sesgo `+0.5/255` en `u.fog.w` (alpharef) para GLES,
    pero NO se propone (ensucia uniforms compartidos; preferir el fix de decode).

---

## 3. Verificado dormido / equivalente (para no reabrirlo)

- `INTZ→Depth32Float_Stencil8` / 2 px / fin del encoder (`ROADMAP.md:1948-1959`,
  `renderer_metal.mm:719-758`, `renderer_gles.cpp:768-820`): matemática término a término
  idéntica (`texelFetch` vs `depth.read`, umbral `0.9999999`, `±2,0`, `falloff/ground/wall/fog`);
  hoy DORMIDO (`project2dfx.cpp:1380-1382` early-out con `CLASSIC_DEFAULTS`
  `distant_lights=false`/`distant_light_shadows=false`). No es causa actual.
- `compare`/`stencil_op` 1..8, doble cara + réplica sin `twosided`, máscaras única,
  depth-off, `ref&0xff`, gating sin depth, `write_mask`, cull/winding con espejo-Y,
  bias orden/escala, viewport/scissor Y/Z, swizzle BGRA, `upload`/`generate_mipmaps`/
  `read_back`/`stretch`, FBO clave/solo-depth/rebind, `MAXMIPLEVEL→MIN_LOD`
  (`docs/gles-vs-metal.md` §9, `docs/d3d9-shared-audit.md` §1,§3,§4,§6,
  `docs/audit/01-state-cache.md` §3, `docs/audit/17-depth-stencil.md` §verificado):
  idénticos, no se tocan.
- `prepare_draw` (`d3d9.cpp:1126-1148`), `begin_call` (`d3d9.cpp:1221-1240`),
  `dev_set_render_state` (`d3d9.cpp:2180-2192`), `dev_clear` (`d3d9.cpp:2012-2029`),
  `dev_present` (`d3d9.cpp:1631-1669`), `reset_state` (`ff.cpp:184-247`),
  `build_pipeline_key`/`build_uniforms` (`ff.cpp:361-363,406-430,523-531,599-635,664-666,744-751,1117-1118`),
  corrección H-0 (`docs/audit/18-lighting-ff.md`: `diffusematerialsource=1` es default D3D9 correcto):
  sin divergencia GLES/Metal salvo V-01..V-03.
- D-18/D-21/D-22/D-02/H-1/17/R-01/R-02/R-03/`guarded_pow`/`dsy`/D32F-revert/mods-off ya aplicados;
  H-A/H-B/H-C/G-01/magenta/`glBufferSubData`/`no vertex buffer`/0 errores falsificados con
  `round2-gameplay.log` (129/129 + 6 quads, 0 `failed`/`incomplete`, 0 `dsy`, `available` EXT,
  74 programas, 12-25 fps, `2313x1080` vs `1920x1080`, `flags=1`+`flags=6`).
- Audio/reloj/suspensión, input/timing, archivos/streaming, recomp/ABI, packaging, captura/traza,
  tests/perf pertenecen a `docs/audit/07,08,09,11,12,13,14,15,19,20`; aquí no se duplican.

---

## 4. Las 3 causas más probables de los glitches RESTANTES y cómo distinguirlas con UNA sola corrida

Ordenadas por ajuste al síntoma (sombras que parpadean / formas incorrectas + "cosas sueltas",
con pasadas INCR/DECR balanceadas, 0 FBO incompletos, 0 `shader failed`, depth cero-init,
anillos drenados y pools dormidos):

1. **V-01 — Desalineación half-pixel transformada vs pretransformada (sombras).**
   Única que mueve el test del quad SIN tocar ningún estado: 1 px vertical entre los 258
   volúmenes (`pre=0`) y los 6 quads (`pre=1`, `ref=1 LESSEQUAL`). Encaja con parpadeo de silueta
   + forma 1 px estable. Falsificador §V-01 (Linux) + zoom vertical.
2. **V-03 — Umbral alpha a ±1 LSB del decode CPU (formas estables en quads estáticos).**
   Única que cambia `kill/no-kill` con estados perfectos en draws `st=0` o `st=1` alpha-testeados
   (vegetación, verjas, sombras estáticas vanilla). Estable, no parpadea. Falsificador §V-03.
3. **V-02 — `pow(0,0)` sin guarda en SM custom (destellos puntuales, "cosas sueltas").**
   Única divergencia semántica real restante en matemática luz/material para los 70 programas
   custom (`vs/ps!=0`): `1.0` estable en Metal vs `NaN` en Adreno. Puntual/móvil con cámara,
   nunca regional. Falsificador §V-02.

**UNA sola corrida para distinguir las tres (sin rebuild, sin adb por mi parte; lo ejecuta el dueño):**

- Arrancar la partida real con `MA_TRACE_TRIGGER` en los mismos 6 frames de captura
  (1785-1787 y 2085-2087) + `--pin-camera` fijo (`README.md:227`) + `--capture-dir`.
  La traza `[DRAW]` (`renderer_gles.cpp:1598-1613`) ya distingue `pre/light/vs/ps/st` y el
  `[CLEAR]` (`renderer_gles.cpp:611-616`) ya distingue `flags/depth`.
- Regla de decisión (una tabla, sin hardware nuevo):
  - Cámara ESTÁTICA 60 frames: si los frames son bit-idénticos entre sí pero el glitch
    aparece/muta AL MOVER la cámara en siluetas a >50 m → V-01 (borde LESSEQUAL + 1 px).
    Si varía TAMBIÉN en estático → V-03 o secundaria (no V-01 puro).
  - Si el defecto es PUNTUAL (1 px, sparkle) y SOLO en draws `vs/ps!=0` (`DRAW ... vs!=0 ps!=0`),
    móvil con cámara, con `[DRAW]` estable → V-02. Si es REGIONAL (quad/banda) en draws
    `vs=0 ps=0` → V-01/V-03, no V-02.
  - Si el defecto es ESTABLE (no parpadea en estático ni en movimiento, 1 px en borde de cutout
    con `tex0` DXT1/BC1 y `at!=ALWAYS`, `round(cur.a*255)` cerca de `u.fog.w`) → V-03.
    Si el borde es de stencil (`st=1`, `ref=1,f4`) sin textura (`tex0=0x0`) → V-01, no V-03.
- Red de seguridad tras cada diff: ausencia de `framebuffer incomplete` + misma línea
  `[GLES] fps` antes/después (D32F ya mostró que el ancho de banda importa); MSL byte-idéntico
  tras V-01/V-02 (comparar `--dump-msl`); `decode_bc` sin llamadores Metal tras V-03
  (`grep decode_bc renderer_metal.mm` vacío).

Riesgo macOS del conjunto: **≈0 por construcción**.
V-01/V-02 tocan archivos compartidos (`ff.cpp`, `sm_msl.cpp`) pero SOLO ramas `Lang::glsl`
(MSL byte-idéntico, verificable). V-03 toca `bc_decode.cpp`, muerto en Metal (HW BC nativo,
único llamador `renderer_gles.cpp:529`). `renderer_metal.mm`, `d3d9.cpp`, manifests y tests
quedan intactos. Ningún diff cambia la semántica D3D9 visible desde macOS.
