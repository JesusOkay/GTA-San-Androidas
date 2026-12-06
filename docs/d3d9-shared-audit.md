# Auditoría de la ruta de sombras y la capa D3D9 compartida (GLES vs Metal)

Fecha: 2026-12-05. Rol: subagente de investigación (Agente B). Repo:
`/home/jesus/.src/MacAndreas` (port MacAndreas → Android ARM64; todo el
trabajo del port está SIN COMMIT).

Dispositivo: vivo V2244, Android 15, Adreno 619, OpenGL ES 3.2.
Backend conocido-bueno: macOS/Metal (`host/src/gfx/renderer_metal.mm`).
Backend nuevo: Android (`host/src/gfx/renderer_gles.cpp`).
Capa compartida: `host/src/gfx/d3d9.cpp`.

Síntoma: con los efectos de mods desactivados desapareció el artefacto
cian/negro, pero SIGUEN glitcheando las SOMBRAS (parpadeo / formas
incorrectas) y "algunas cosas sueltas". El cambio D24S8→D32FS8 ya está
aplicado (`renderer_gles.cpp:442`, `GL_DEPTH32F_STENCIL8`) y NO bastó.

Restricciones respetadas: **no se ha editado ningún archivo existente**,
no se ha ejecutado `adb`, no se ha reiniciado la app, no se ha
reconstruido el APK ni instalado nada. Solo se crea este archivo.
Comandos de solo lectura ejecutados: `ctest --preset linux-dev -N`
(24 tests listados), `git status/log` (lectura). No se delegó a otros
agentes.

Predecesor directo: `docs/shadow-glitch.md` (2026-12-05). Ya demostró que
los mapeos de enums (`compare`, `stencil_op`) son idénticos y correctos
en ambos backends, y propuso H1 (precisión D24 → cambio a D32FS8, ya
aplicado sin éxito). **Esta auditoría no repite ese trabajo**: se centra
en lo que aquel informe no analizó — la estructura de una/dos pasadas de
los volúmenes stencil (el patrón `F(1,7,1,f8) B(1,7,1,f8) cull=3`), el
orden `clear`/`reset`/`present`, `build_pipeline_key`/`build_uniforms`,
frame pacing / mirrors / DRM, y la comparación two-sided con Metal.

---

## 1. `prepare_draw()` (`d3d9.cpp:1126-1148`): veredicto CORRECTO

Lectura directa de `host/src/gfx/d3d9.cpp:1126-1148` (`prepare_draw`) y
`host/src/gfx/renderer.hpp:41-58` (`StencilFace`, `DepthStencilDesc`).

| Estado D3D | Campo `DrawCall` | Correcto |
|---|---|---|
| `D3DRS_ZENABLE` | `depth_stencil.depth_test` (`:1126`) | Sí |
| `D3DRS_ZWRITEENABLE` | `depth_stencil.depth_write` (`:1127`) | Sí |
| `D3DRS_ZFUNC` | `depth_stencil.depth_func` (`:1128`) | Sí |
| `D3DRS_STENCILENABLE` | `depth_stencil.stencil` (`:1129-1130`) | Sí |
| `STENCILFAIL/ZFAIL/PASS/FUNC` | `depth_stencil.front` (`:1131-1134`) | Sí |
| `TWOSIDEDSTENCILMODE` + `CCW_*` | `depth_stencil.back` (`:1135-1140`); si off, `back = front` | Sí, réplica front→back fiel |
| `STENCILMASK/WRITEMASK` | `read_mask/write_mask` (`:1141-1142`, una sola máscara como D3D9) | Sí |
| `D3DRS_CULLMODE` | `call.cull` (`:1144`, sin traducir) | Sí |
| `DEPTHBIAS/SLOPESCALE` | `depth_bias` (×2²⁴, `:1146`), `slope_bias` (`:1147`) | Sí |
| `D3DRS_STENCILREF` | `call.stencil_ref` (`:1148`, siempre, incluso con stencil off — inocuo) | Sí |

Detalles de borde verificados:

- **Defaults `CCW_* = 0` (`reset_state`, `ff.cpp:184-247` no los
  inicializa; quedan a 0 por el `= FixedFunctionState{}`): benigno en
  AMBOS backends. `stencil_op(0)` → `KEEP` (GLES `:229`, Metal `:210`) y
  `compare(0)` → `ALWAYS` (GLES `:217`, Metal `:194-199`), que coincide
  con el comportamiento D3D9 por defecto (`KEEP/ALWAYS`). Además
  `prepare_draw` solo lee `CCW_*` cuando `twosidedstencilmode != 0`, y el
  juego los fija explícitamente en ese caso (D3D9 lo exige).
- **`begin_call` (`d3d9.cpp:1221-1240`)** resetea `depth_stencil` a
  `DepthStencilDesc{}` (defaults `read/write_mask = 0xff`,
  caras `{1,1,1,8}` = KEEP/KEEP/KEEP/ALWAYS) y `prepare_draw` rellena
  `stencil_ref/cull/bias/viewport/scissor/blend_color` en cada draw: no
  hay estado rancio entre draws a este nivel.
- **No hay filtrado por valor en `dev_set_render_state`
  (`d3d9.cpp:2180-2192`)**: almacén puro en `d->st.rs`. El host no puede
  "perder" una pasada por su valor de estado; todo lo que el invitado
  emite llega a `prepare_draw`. Esto es clave para §2.

**Conclusión §1:** no hay estado D3D de stencil que Metal aplique por
cara y GLES pierda. `glStencilFunc/OpSeparate(FRONT/BACK)`
(`renderer_gles.cpp:1400-1405`) y
`frontFaceStencil/backFaceStencil` (`renderer_metal.mm:1341-1342`)
reciben exactamente los mismos `front/back`.

---

## 2. El patrón de los ~507 draws: media pasada de Carmack (z-fail)

Línea de traza (formato en `renderer_gles.cpp:1552-1571`):

```text
prim=4 n=2046 idx=1 tex0=0x0 blend=1 1/2 op1 z=1/0/f4 st=1 ref=0 rm=ff wm=ff
F(1,7,1,f8) B(1,7,1,f8) cull=3 bias=0/0 pre=0 light=0 fog=0/0 at=7
```

Decodificación (enums en `d3d9_defs.hpp:188-275,271-275`):

- `prim=4` = trianglelist, indexado (`idx=1`), 2046 índices: geometría de
  volumen extruido por CPU (coherente con §1a del informe previo:
  `DrawIndexedPrimitiveUP` por el `vertex_ring_`).
- `tex0=0x0`: sin textura. `blend=1 1/2 op1`: blending on,
  `SRCBLEND=ZERO(1)`, `DESTBLEND=ONE(2)`, `BLENDOP=ADD(1)` → salida =
  framebuffer (no-op de color; el volumen solo marca stencil).
- `z=1/0/f4`: depth test ON, write OFF, func `LESSEQUAL(4)`.
- `st=1 ref=0 rm=ff wm=ff`: stencil ON, ref 0, máscaras completas.
- `F(1,7,1,f8)`: `FAIL=KEEP(1)`, **`ZFAIL=INCR(7)`** (wrap, no saturado),
  `PASS=KEEP(1)`, `FUNC=ALWAYS(8)`. `B(...)` idéntico.
- `cull=3` = `D3DCULL_CCW`: se descartan las caras CCW (traseras en
  convención D3D), se rasterizan las frontales (horarias).
- `pre=0 light=0 fog=0/0 at=7`: vértices proyectados, sin luces, sin
  niebla, alpha test `GREATEREQUAL(7)` (pasa siempre con `alpharef=0`;
  ver §4).

Esto es **exactamente la mitad de un par z-fail (Carmack's reverse)**:
pasada frontal con `INCR` en fallo de profundidad. La mitad que falta
debería verse en la traza de una de estas dos formas:

- (a) Dos pasadas single-sided: `cull=2` (CW) + `ZFAIL=DECR(8)` en la
  otra mitad (o `INCRSAT/DECRSAT = 4/5` si el juego usara saturación).
- (b) Una pasada two-sided: `cull=1` (NONE) +
  `TWOSIDEDSTENCILMODE=1` con `F=(1,7,1)` / `B=(1,8,1)`.

**Búsqueda en `d3d9.cpp` y el manifiesto:** el host conserva ambas
variantes sin pérdida (§1: pass-through total; `apply_depth_stencil` y
`depth_state` aplican las dos caras en ambos backends). En
`manifest/silentpatch.yaml` no hay ningún hook sobre los estados del
volumen: solo pads (`0x00711dd5/0x00711e0d/0x00711e5f`,
`stencil-shadow-pads`), cámara (`shadow-camera-update`,
`0x0070665c/0x00706662`) y alpha (`static-shadow-alpha`,
`stored-shadow-alpha`). La emisión de 1 o 2 pasadas es **código
invitado puro**; el host no la filtra.

**Por qué `INCR`-only produce sombras acumuladas/parpadeantes:**
con solo incrementos, el stencil de un píxel es
`(nº de volúmenes frontales que fallan en Z) mod 256`, sin los
decrementos que lo devuelven a 0 fuera de sombra. Consecuencias:

1. Todo píxel tocado por ≥1 volumen queda `stencil != 0` → el quad de
   oscurecido posterior (`stencil != 0`) sombrea de más: **formas
   incorrectas** (sombras que "crecen" / se fusionan).
2. Con wrap a 256 y conteo variable por frame (streaming, pads
   reutilizados, oclusores entrando/saliendo), el valor oscila → parte
   de la imagen parpadea entre "en sombra / no" según el `mod 256`:
   **parpadeo**.
3. Si además el clear de stencil de algún frame se omite (ver H-C §7),
   el residuo se suma al frame siguiente y el parpadeo se amplifica.

Nota: los ops son `7/8` (wrap) y no `4/5` (saturados); con saturación el
fallo sería estable (se queda en 255), con wrap es oscilante. El juego
emitió wrap, y ambos backends lo aplican como wrap — el wrap en sí no
es el bug, es el síntoma que delata la pasada única.

---

## 3. `dev_clear` / `dev_set_render_state` / `reset_state` / `dev_present`

- **`dev_set_render_state` (`d3d9.cpp:2180-2192`)**: almacén + un
  `log_once` para `CLIPPLANEENABLE`. Sin validación ni normalización:
  correcto y neutral para ambas plataformas.
- **`dev_clear` (`d3d9.cpp:2012-2029`)**: `set_targets` con los
  RT/DS actuales + `clear(flags, rects, viewport, ...)`. Gating
  idéntico en ambos backends: stencil solo se limpia si hay depth
  enlazado (GLES `:582`, Metal `:450`). Sin divergencia GLES/Metal.
- **`dev_set_render_target` (`d3d9.cpp:1953-1971`)** llama a
  `full_viewport()` (`:1563-1570`): resetea viewport+scissor al RT
  completo. En D3D9 real `SetRenderTarget` **no** toca el viewport; si
  RenderWare contara con viewport persistente entre cambios de target,
  el host lo rompería — **pero lo rompe igual en Metal y en GLES**
  (código compartido), luego no explica una divergencia entre
  plataformas. Se cita como riesgo compartido, no como causa.
- **`reset_state` (`ff.cpp:184-247`)**, llamado desde
  `setup_swap_chain` (`d3d9.cpp:1611`, i.e. en `CreateDevice`/`Reset`):
  coherente con los defaults D3D9 salvo un detalle menor —
  `AMBIENTMATERIALSOURCE = 1 (COLOR1)` (`ff.cpp:210`) cuando el default
  D3D9 es `MATERIAL (0)`. Efecto: con iluminación FF y color ambiente
  por vértice, el ambiente se toma del vértice en vez del material.
  **Afecta a macOS y Android por igual** (misma `ff.cpp`); no es causa
  GLES-específica, pero es la única desviación de defaults encontrada y
  puede explicar parte de "cosas sueltas" de iluminación si algún día
  divergen de PC. Los draws de sombra llevan `light=0`: no les afecta.
- **`dev_present` (`d3d9.cpp:1631-1669`)**: presenta el backbuffer, anota
  frame, `pump_events`, frame pacing del invitado. No restaura render
  targets ni estados — correcto (en D3D9 persisten). `draw_light_pools`
  (`d3d9.cpp:3002-3014`) exige `render_target == backbuffer &&
  depth_stencil == auto_depth`; y cada draw de `prepare_draw` re-fija
  sus targets, así que el `bind_targets(color_, nullptr)` temporal de
  los pools (`renderer_gles.cpp:769`) no contamina draws posteriores.

**Conclusión §3:** orden y persistencia correctos; sin divergencia
GLES/Metal en esta capa.

---

## 4. `build_pipeline_key` / `build_uniforms` (`ff.cpp`) y GLSL vs MSL

- `alpha_func` entra en la key solo si `alphatestenable &&
  alphafunc != ALWAYS` (`ff.cpp:361-363`); `alpharef` viaja en
  `fs.fog[3]` (`ff.cpp:528`); el descarte
  `round(cur.a*255) <op> u.fog.w` (`msl_fog_and_alpha`, `ff.cpp:664-666`)
  es **código compartido** por `generate_msl` y `generate_glsl`. Los
  draws de volumen (`at=7`, `alpharef=0`, `cur.a=1` sin textura) pasan
  siempre en ambas plataformas. Sin divergencia (coherente con H4 del
  informe previo).
- `texturefactor` → `fs.texture_factor` (`:523`), `fogcolor/fogstart/
  fogend/fogdensity` → `fs.fog_color/fog` (`:524-527`),
  `tss[].constant` → `fs.stage_constant[]` (`:529-531`): todo cubierto,
  ambas plataformas.
- Stage states `D3DTOP_*/D3DTA_*` → `StageKey` (`:406-430`) y
  `op_expr/arg_expr` (`:599-635, :578-597`): generador único; el GLSL
  solo cambia el spelling (`glsl_fixups`, `ff.cpp:1013-1039`: `in.`→
  `vi.`, `discard_fragment()`→`discard` por el bug del preprocesador de
  Adreno, `as_type<float>`→`uintBitsToFloat`). Sin divergencia
  semántica para sombras.
- `ff_vertex` pretransformado (`:744-751`) y `gl_Position.y = -y /
  z = 2z-w` (`generate_glsl`, `ff.cpp:1117-1118`): el flip de Y es
  autoconsistente con `glFrontFace(GL_CCW)` (`renderer_gles.cpp:397`) y
  el viewport/scissor sin flip (todo el framebuffer vive "boca abajo"
  en memoria y el blit final lo voltea, `show()` `:1519-1523`). Ver §6.
- Vértices de sombra: `pre=0` (proyectados, con `wvp`), `light=0`. Si el
  juego usara shaders `vs/ps_3_0` para los volúmenes, irían por
  `sm::*` (rechaza `vs_3_0/ps_3_0/writes_depth` según
  `docs/android-renderer.md:76`); con `light=0/pre=0` y `tex0=0x0` la
  key es FF y el programa es el mismo en ambas plataformas.

**Conclusión §4:** la key y los uniforms cubren todo lo que las
sombras necesitan (alpha, fog, texturefactor, stages); GLSL y MSL
salens del mismo generador. No hay aquí una causa GLES-específica.

---

## 5. Otros subsistemas ("cosas sueltas")

- **Frame pacing (`sp_frame_pacing`, `silentpatch.cpp:1128-1170`)**:
  solo temporización (sleep hasta el próximo periodo de 30/60 fps o
  uncapped). No toca GPU ni estados. Como mucho convierte un bug
  visual en judder; **no produce glitch de sombras**. Descartado como
  causa; útil como variable de control (con `uncapped` el parpadeo por
  conteo debería cambiar de ritmo si depende del frame).
- **Mirror buffers (`sp_create_mirror_buffers`,
  `silentpatch.cpp:810-823`, `silentpatch.yaml:433-435`)**: raster de
  espejo con z-raster propio, tamaño por calidad FX. Si el par
  (color, depth) difiere en tamaño, `fbo()` GLES falla y **descarta el
  draw en silencio** (`renderer_gles.cpp:969-978`; en Metal el encoder
  valida y grita). Eso parpadea el **espejo**, no las sombras del
  mundo. Falsificador: `framebuffer incomplete` en logcat.
- **Shadow camera (`sp_shadow_camera_update`, `:3066-3098`)**:
  `RwCameraClear(camera, colour, 3u)` — flags `3` = color+Z, **sin bit
  de stencil (4)**. Si el raster de sombra comparte depth+stencil y su
  stencil nunca se limpia, arrastra valores entre usos. Es lógica
  invitada idéntica en ambas plataformas; solo sería visible si el
  backend tratara distinto el stencil no inicializado (contenido
  indefinido tras `glTexStorage2D` vs `MTLTexture` — ambos indefinidos
  por spec). Candidato débil; se cita por exhaustividad.
- **Región DRM / intérprete (`0x0156xxxx`)**: ejecuta lógica invitada
  (incl. `collision-data-init`, timers, streaming). Es independiente
  del backend gráfico: un bug aquí se vería igual en Metal. Solo sería
  relevante si la segunda pasada del stencil se emitiera desde región
  DRM y el intérprete la truncara — pero entonces Metal fallaría igual.
  No es causa GLES-específica.
- **Pads de 24 KB (`stencil_shadow_pads`, `:844-854`)**: un volumen de
  >1024 vértices (24 B/v) se recortaría → **forma incorrecta estable**,
  no parpadeo. Coherente con "algunas cosas sueltas" si algún oclusor
  grande se deforma de forma determinista.
- **Static/stored shadows sin mods**: vuelve el alpha test del juego
  (H4 del informe previo, `sp_render_shadows_alpha_always` guarda y
  restaura con get/set del motor, `:963-978` — implementación
  correcta). Con mods desactivados, sombras estáticas con `func`
  esquinado darían formas estables incorrectas, no parpadeo. Separar
  ambos síntomas al verificar.

---

## 6. Metal two-sided vs GLES (comparación directa)

| Concepto | GLES | Metal | ¿Divergencia con F==B? |
|---|---|---|---|
| Winding base | `glFrontFace(GL_CCW)` + `y=-y` en shader (`:397`, `ff.cpp:1118`) | `setFrontFacingWinding:Clockwise` (`:627`) | No: el flip de Y invierte el winding y el `CCW` lo compensa; verificado `cull 2→FRONT / 3→BACK` (`:1417-1425`) ≡ `CW→Front / CCW→Back` (`:622-624`) |
| Determinación front/back para stencil two-sided | `glFrontFace` + winding post-flip | winding nativo | No afecta: con `F==B` ambas caras operan igual; el cull ya se verificó consistente |
| `readMask/writeMask` | única `glStencilMask` + máscara por cara en `FuncSeparate` (`:1400-1406`) | `readMask/writeMask` por cara, iguales (`:1337-1338`) | No (D3D9 tiene una sola máscara) |
| Caché de estado | `memcmp` sobre `DepthStencilDesc` (`:1387`) | `KeyMap<DepthStencilDesc>` (`:1319`) | No: el pad (`pad[2]`) siempre va a cero (`begin_call` + value-init) |
| Clear | `glClearBufferfi/fv/iv` + máscaras abiertas (`:603-606, :615-622`) | triángulo fullscreen + `clear_depth_state` (`:1300-1312`) | Equivalente funcional |
| `wireframe` | ignorado (`:1427-1439` solo cull+offset) | aplicado (`:625-636`) | No afecta a sombras (el juego no las dibuja en wireframe) |

**Conclusión §6:** el backend GLES aplica correctamente todo lo que
la capa compartida le entrega. La causa no está en la traducción del
estado, sino en el **contenido del stream** (§2) o en descartes
silenciosos (§7 H-B/H-C).

---

## 7. Hipótesis (2-4 candidatos, falsables, más barata primero)

### H-A — Falta la pasada complementaria DECR en el stream (propuesta como causa raíz)

- Mecanismo: el invitado emite solo la media pasada `INCR` (§2). El
  stencil solo crece (wrap 256) → sombras acumuladas + parpadeo por
  variación de conteo. En Metal se vería igual… salvo que Metal no sea
  realmente "bueno" en esta escena concreta o que allí la segunda
  pasada sí exista (ver falsificador).
- Qué la falsifica: en una traza con `MA_TRACE_TRIGGER`, contar draws
  `st=1` por frame y buscar la compañera: `grep -E 'B\(1,8|F\(1,8'
  | grep 'st=1'` (DECR wrap=8 / DECRSAT=5) o `cull=2` con `st=1`.
  **Si en N frames con glitch no hay ni una, H-A queda confirmada en
  cuanto a ausencia.** Coste ~0 (solo leer logs; sin hardware nuevo,
  sin rebuild).
- Qué la mataría: encontrar pares `INCR/DECR` balanceados en la misma
  escena → pasar a H-B.

### H-B — La pasada DECR se emite pero GLES la descarta en silencio

- Mecanismo: `draw()` retorna antes de `trace_draw()` si
  `program_for()==0` (fallo de compilación/link GLSL, `program_lookup`
  `:1138-1165`, grita `[GLES] shader failed`) o si `bind_targets()`
  falla por FBO incompleto (`:970-978`, grita `framebuffer
  incomplete`). Ambas ramas son **anteriores** a `trace_draw()` (`:734`),
  luego la pasada perdida **no aparecería** en el `[DRAW]` y los "507
  idénticos" serían un espejismo de conteo.
- Qué la falsifica: `grep 'shader failed\|framebuffer incomplete'` en
  la misma ejecución + comparar nº de draws `st=1`/frame entre Metal
  (si allí hay ~2×) y GLES. Coste ~0 (logs).
- Nota: el resumen del coordinador dice "estado idéntico", lo que
  apunta contra keys distintas… pero el formato `[DRAW]` incluye
  `vs/ps/stages/mask/rt/depth` que el resumen no cita. Verificar la
  línea completa antes de descartar H-B.

### H-C — Stencil rancio entre frames (clear omitido)

- Mecanismo: `clear()` solo limpia stencil con depth enlazado (ambos
  backends). Si RW limpia el stencil de la shadow camera o del
  backbuffer con `depth_stencil == NULL` (ventana entre
  `SetDepthStencilSurface`), el clear se omite y el residuo alterna
  entre frames → parpadeo aunque las pasadas estén balanceadas.
- Qué la falsifica: traza `[CLEAR]`
  (`renderer_gles.cpp:585-588`): buscar `flags` con bit 4 (stencil) y
  `depth=0`. Si todo clear de stencil lleva `depth=1`, H-C descartada.
  Es backend-independiente: si se confirma, habría que reevaluar el
  "Metal bueno". Coste ~0 (logs).

### H-D — "Cosas sueltas" ≠ volúmenes (candidatos independientes)

- D1 espejo: mismatch de tamaño color/depth por calidad FX
  (`sp_create_mirror_buffers`) → skip silencioso solo en GLES.
  Falsificador: `framebuffer incomplete` + glitch solo visible en el
  espejo.
- D2 volumen mayor que el pad de 24 KB → recorte determinista.
  Falsificador: la deformidad es estable (no parpadea) y afecta a un
  oclusor grande concreto.
- D3 judder del frame pacing confundido con parpadeo.
  Falsificador: con `silentpatch.frame_limit=uncapped` el ritmo del
  parpadeo no cambia si es conteo de stencil (H-A) y sí si es timing.

Orden por probabilidad y coste: **H-A > H-B > H-C > H-D**
(H-A y H-B se deciden con los mismos logs; hacer ambas a la vez).

---

## 8. Causa raíz propuesta y DIFF MÍNIMO (solo-Android, macOS intacto)

**Causa raíz propuesta (H-A):** el stream contiene la media pasada
z-fail `INCR` sin su complementaria `DECR`; el stencil solo acumula
(con wrap) y el quad de oscurecido sombrea de más, con parpadeo por
variación de conteo entre frames.

**Paso previo obligatorio y más barato que cualquier código:**
confirmar H-A/H-B con los greps de §7 sobre una traza existente
(`MA_TRACE_TRIGGER`). Si aparece la pasada `DECR`, la causa raíz pasa
a ser H-B y el diff de abajo NO debe aplicarse.

**Diff mínimo propuesto (NO aplicado — este rol no edita):**
auto-completar la pasada que falta en el backend GLES, donde la
geometría ya está enlazada y el coste es un segundo `glDraw*` sin
subida extra. Archivo único: `host/src/gfx/renderer_gles.cpp`
(compilado **solo** en Android; `renderer_metal.mm`, `d3d9.cpp`,
`ff.cpp/ff.hpp`, manifests y tests quedan intactos → **riesgo macOS
0 por construcción**).

- Punto de anclaje: `GlesRenderer::draw()` (`:633-738`), tras el
  `draw` real y antes de `trace_draw()` (`:734-736`).
- Firma exacta a detectar (todos deben cumplirse; es la del §2):
  `d.stencil==1`, `front.func==ALWAYS(8)`, `front.fail==KEEP(1)`,
  `front.pass==KEEP(1)`, `front==back` (single-sided efectivo),
  `front.depth_fail ∈ {INCR_WRAP(7), INCRSAT(4)}`,
  `depth_test==1 && depth_write==0`, `cull != NONE(1)`,
  `key.write_mask==0` (la pasada no escribe color).
- Acción: `d2 = d` con
  `d2.front.depth_fail = d2.back.depth_fail =
  (d.front.depth_fail == 7 ? DECR_WRAP(8) : DECRSAT(5))`;
  `cull2 = (c.cull == CW(2) ? CCW(3) : CW(2))`;
  `apply_depth_stencil({d2, ref})`, `apply_raster({cull2, bias})`,
  re-emitir el mismo `glDrawElementsBaseVertex` / `glDrawArrays` con
  los bindings ya hechos. Esqueleto:

```cpp
// En GlesRenderer, helper puro (testeable sin GL, ver §9):
struct ShadowComplement { DepthStencilDesc depth; uint8_t cull; };
static std::optional<ShadowComplement> shadow_volume_complement(const DrawCall& c) {
    const DepthStencilDesc& d = c.depth_stencil;
    if (!d.stencil || d.depth_test != 1 || d.depth_write != 0) {
        return std::nullopt;
    }
    if (d.front.func != d3d::cmp::always || d.front.fail != 1 || d.front.pass != 1) {
        return std::nullopt;
    }
    if (std::memcmp(&d.front, &d.back, sizeof d.front) != 0) {
        return std::nullopt;  // two-sided real: el invitado ya controla ambas caras
    }
    uint8_t decr = 0;
    if (d.front.depth_fail == 7) {
        decr = 8;  // INCR_WRAP -> DECR_WRAP
    } else if (d.front.depth_fail == 4) {
        decr = 5;  // INCRSAT -> DECRSAT
    } else {
        return std::nullopt;
    }
    if (c.cull != d3d::cull::cw && c.cull != d3d::cull::ccw) {
        return std::nullopt;
    }
    if (c.key.write_mask != 0) {
        return std::nullopt;  // la pasada de volumen no escribe color
    }
    ShadowComplement out;
    out.depth = d;
    out.depth.front.depth_fail = decr;
    out.depth.back.depth_fail = decr;
    out.cull = (c.cull == d3d::cull::cw) ? d3d::cull::ccw : d3d::cull::cw;
    return out;
}
```

y en `draw()`, tras el draw principal:

```cpp
if (auto comp = shadow_volume_complement(c)) {
    DepthStencilDesc saved_d = c.depth_stencil;  // (solo para la traza)
    apply_depth_stencil({comp->depth, c.stencil_ref});  // adaptar a la firma real
    apply_raster({comp->cull, c.depth_bias, c.slope_bias});
    // re-emitir el mismo glDraw* con los bindings actuales
    ...
}
```

(adaptar a las firmas reales `apply_depth_stencil(const DrawCall&)` /
`apply_raster(const DrawCall&)` — p. ej. construyendo una `DrawCall`
copia con `depth_stencil`/`cull` sustituidos; el detalle de edición lo
cierra el coordinador).

- Riesgos Android a vigilar: 2× draws solo en la firma (unos cientos
  por frame, sin subidas extra — geometría y programas ya enlazados);
  si alguna pasada `INCR`-only fuera intencionada (conteo, no
  sombra), la puerta `write_mask==0 && depth_write==0 &&
  func==ALWAYS && fail==pass==KEEP` la excluye en la práctica; ante
  duda, revertir es un `git checkout` de un archivo.
- Alternativa explícitamente NO recomendada: tocar `d3d9.cpp`
  (`prepare_draw`) para expandir a two-sided — cambiaría el stream
  también en macOS (prohibido por el encargo y por riesgo).

---

## 9. Test de regresión (sin tocar `tests/CMakeLists.txt`)

Extender `tests/gfx/test_gfx.cpp` (ya incluye `ff.hpp`/`renderer.hpp`
y enlaza esa cobertura; añadir caso nuevo no requiere tocar CMake):

1. `test_prepare_draw_shadow_volume()`: construye un
   `FixedFunctionState` con la secuencia del §2 (stencil on,
   `FAIL/ PASS=KEEP`, `ZFAIL=INCR`, `FUNC=ALWAYS`, `ref=0`,
   máscaras `0xff`, `cull=CCW`, con y sin `twosidedstencilmode`) y
   afirma el `DepthStencilDesc` resultante (front/back/máscaras/ref).
   Falla si `prepare_draw` cruza caras o máscaras. (Fija §1.)
2. `test_shadow_volume_complement()`: tabla sobre el helper de §8 —
   la firma del §2 devuelve complemento `{DECR, cull opuesto}`; y
   nega
...[truncated 2058 chars]
