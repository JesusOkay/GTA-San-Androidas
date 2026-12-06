# Sombras con glitch en el backend GLES (Android)

Fecha: 2026-12-05. Rol: subagente de investigación. Repo: `/home/jesus/.src/MacAndreas`
(port MacAndreas → Android ARM64; todo el trabajo del port está sin commit).

Restricciones respetadas: no se ha editado ningún archivo existente, no se ha
usado `adb`, no se ha reconstruido nada, no se ha tocado el artefacto
cian/negro ni el código de captura/centinela (`[GLITCH]`, `[DRAW]`, `[UNINIT]`,
`tex_sentinel_`, `fill_sentinel`) de `renderer_gles.cpp` (propiedad de la otra
investigación; aquí solo se cita su existencia). Solo se ha creado este archivo.

Lecturas de verificación ejecutadas: `ctest --preset linux-dev -N` (24 tests
listados, sin ejecutar nada) y `git status/log` (solo lectura).

---

## 1. Recorrido invitado → host de las sombras (evidencia)

El juego dibuja cuatro familias de "sombras", cada una con una ruta host
distinta. Todas confluyen en `host/src/gfx/d3d9.cpp` y de ahí en
`host/src/gfx/renderer_gles.cpp`.

### 1a. Sombras stencil dinámicas (volúmenes extruidos por CPU)

- El juego reserva tres pads de 24 KB por frame para extruir volúmenes:
  `manifest/silentpatch.yaml:448-465` (`stencil-shadow-pads`,
  `0x00711e08`/`0x00711e0d`/`0x00711e5f`). Implementación:
  `host/src/native/silentpatch.cpp:844-854` (`stencil_shadow_pads`).
  Sin el mod, el juego hace `malloc`/`free` por frame: funciona, solo más lento.
- Los puntos de sombra de entidades rotadas en X usan la matriz completa
  gracias a `0x00709821` (`shadow-rotated-objects`,
  `manifest/silentpatch.yaml:1170-1180`): `sp_shadow_point_transform`,
  `host/src/native/silentpatch.cpp:2018-2034`. Sin el mod, el juego usa
  posición+suma y las sombras de objetos rotados se proyectan mal
  (determinista, no parpadeo).
- Los estados D3D del volumen llegan por `dev_set_render_state`
  (`host/src/gfx/d3d9.cpp:2180-2192`, simple almacén en `d->st.rs`) y se
  traducen a `DrawCall::depth_stencil` en `prepare_draw`
  (`host/src/gfx/d3d9.cpp:1126-1148`): `zenable/zwriteenable/zfunc`,
  `stencilenable`, `stencilfail/zfail/pass/func`, modo de dos caras
  (`twosidedstencilmode`, `host/src/gfx/d3d9.cpp:1135-1140`), máscaras y
  `stencilref` (`host/src/gfx/d3d9.cpp:1141-1148`). En GLES se aplican en
  `GlesRenderer::apply_depth_stencil`
  (`host/src/gfx/renderer_gles.cpp:1396-1425`) vía `compare()`
  (`renderer_gles.cpp:218`) y `stencil_op()` (`renderer_gles.cpp:220-231`).
- Estos draws son geometría dinámica (`DrawPrimitiveUP` /
  `DrawIndexedPrimitiveUP`): `dev_draw_primitive_up`
  (`host/src/gfx/d3d9.cpp:1407-1433`) y `dev_draw_indexed_primitive_up`
  (`host/src/gfx/d3d9.cpp:1435-1474`) ponen el puntero del invitado en
  `call.streams[0]` y el renderer lo sube por frame al `vertex_ring_`
  (`host/src/gfx/renderer_gles.cpp:675-676`, anillo en `1026-1117`).
  Es la única geometría "de sombras" que circula por el ring persistente.

### 1b. Sombras de cámara (blobs proyectados: peds, coches, armas)

- `CRealTimeShadow::Update` pasa la entidad en vez del clump
  (`manifest/silentpatch.yaml:1787-1792`, `0x0070665c`) y redirige a
  `sp_shadow_camera_update` (`manifest/silentpatch.yaml:1794-1799`,
  `0x00706662`). Implementación:
  `host/src/native/silentpatch.cpp:3066-3098`: `RwCameraClear(camera, colour, 3u)`
  (`:3077`), `RwCameraBeginUpdate` (`:3078`), dibujo de la entidad
  (`shadow_render_object`, `:3081/:3092`, con flags de instanciado
  recortados en `shadow_render_atomic`, `:2936-2949`), arma del ped
  (`:3085`) y jetpack, `ShadowInvertRaster` (`:3095`), `RwCameraEndUpdate`
  (`:3096`).
- En el host esto es cambio de render targets:
  `dev_set_render_target` (`host/src/gfx/d3d9.cpp:1953-1971`) y
  `dev_set_depth_stencil_surface` (`host/src/gfx/d3d9.cpp:1987-1994`),
  que en GLES se resuelven en `bind_targets()` / `fbo()`
  (`host/src/gfx/renderer_gles.cpp:982-999` / `951-980`).
  Clave: `fbo()` ante un FBO incompleto **descarta el draw en silencio**
  (`renderer_gles.cpp:969-978`, `return false` en `bind_targets` /
  `draw`). El clear de la cámara llega por `dev_clear`
  (`host/src/gfx/d3d9.cpp:2012-2029`) → `GlesRenderer::clear`
  (`host/src/gfx/renderer_gles.cpp:587-640`).

### 1c. Sombras estáticas / almacenadas (quads con alpha test)

- Vanilla: quads oscuros recortados por alpha test.
  Con SilentPatch siempre se fuerzan a `ALPHAFUNC = ALWAYS` y se restaura
  después: `sp_render_shadows_alpha_always`
  (`host/src/native/silentpatch.cpp:963-978`), invocado desde `0x0053e0c3`
  (estáticas) y `0x0053e0c8` (almacenadas)
  (`manifest/silentpatch.yaml:563-572`). Nota del propio YAML: SilentPatch
  omite este forzado solo si está presente el mod "Stencil Shadows".
- El alpha test del juego se emula en el shader generado, idéntico en ambas
  plataformas: `build_pipeline_key` (`host/src/gfx/ff.cpp:361-363`),
  `build_uniforms` guarda `alpharef` en `fs.fog[3]`
  (`host/src/gfx/ff.cpp:528`), y el fragmento descarta con
  `round(cur.a * 255.0)` contra `u.fog.w` (`host/src/gfx/ff.cpp:664-666`).

### 1d. Light pools distantes (Project2DFX, NO son sombras pero comparten depth)

- `RenderScene` → `p2_render_pools` (`manifest/project2dfx.yaml:97-103`) →
  `render_pools` (`host/src/native/project2dfx.cpp:1400-1473`) →
  `host::d3d9::draw_light_pools` (`host/src/gfx/d3d9.cpp:3002-3014`, con
  guarda: solo si `render_target == backbuffer && depth_stencil == auto_depth`) →
  `GlesRenderer::draw_light_pools` (`host/src/gfx/renderer_gles.cpp:749-798`):
  separa el depth (`bind_targets(color_, nullptr)` en `:769`), deshabilita
  depth/stencil/cull (`:788-791`), mezcla `ONE, ONE` (`:784-786`) y resetea la
  caché de estado (`:792`). No toca el stencil, pero **sí muestrea la textura
  de profundidad** (`texelFetch`, sombreadores en `:109-155`).

### 1e. Distancias de sombra (Project2DFX)

- 8 sitios que multiplican el `push 40.0` por `project2dfx.shadow_distance`
  (`manifest/project2dfx.yaml:108-157`, vía `p2_shadow_distance_push`,
  `host/src/native/project2dfx.cpp:1476-1481`), y 10 sitios que fijan la
  intensidad estática a `2/256` (`manifest/project2dfx.yaml:177-256`).
- Valor por defecto: `shadow_distance = 4.0f`
  (`host/src/native/project2dfx.cpp:203`), aplicado con clamp 1…8
  (`host/src/native/project2dfx.cpp:299`). Es decir, **por defecto el rango
  de sombras es 40 m × 4 = ~160 m**; vainilla son 40 m.

---

## 2. GLES vs Metal: comparación del estado de sombras/stencil

Mapeos de enums: **idénticos y correctos en ambos backends**.

| Concepto | GLES (`renderer_gles.cpp`) | Metal (`renderer_metal.mm`) | ¿Diverge? |
|---|---|---|---|
| `D3DCMPFUNC 1..8` → comparación | `compare()`, `:218` (`GL_NEVER+(f-1)`, `d3d9_defs.hpp:260-268`) | `compare()`, `:194-199` (`MTLCompareFunction(f-1)`) | No |
| `D3DSTENCILOP 1..8` → op | `stencil_op()`, `:220-231` (INCRSAT→`GL_INCR`, DECRSAT→`GL_DECR`, INCR→`GL_INCR_WRAP`, DECR→`GL_DECR_WRAP`) | `stencil_op()`, `:201-212` (`IncrementClamp/DecrementClamp/Wrap`) | No |
| Dos caras | `glStencilFunc/OpSeparate(FRONT/BACK)`, `:1412-1417`; `d3d9.cpp:1135-1140` replica front→back si no hay `twosidedstencilmode` | `frontFaceStencil/backFaceStencil`, `:1330-1342` | No |
| Máscaras | `glStencilMask(write_mask)` única, `:1418`; `glStencilFuncSeparate(..., read_mask)` | `readMask/writeMask` por cara, iguales, `:1337-1338` | No (D3D9 tiene una sola máscara) |
| Depth off | `glDisable + glDepthMask(FALSE)`, `:1407-1408` | `Always + depthWriteEnabled=NO`, `:1326-1329` | No |
| Stencil ref | `& 0xff` en `:1398` y `draw()` Metal `:584` | igual | No |
| Sin depth enlazado | descarta el estado (`:1397`) | zero-init del descriptor (`:1315-1318`) | No |
| `Clear` sin depth | `want_depth/want_stencil` requieren `depth_` (`:590-591`); `glClearBufferfi/fv/iv` (`:624-631`) con `glStencilMask(0xff)` + `glDepthMask(TRUE)` previos (`:603-606`) | mismo gating (`:449-450`); emula el clear con un triángulo + `clear_depth_state` (`:1300-1312`) + `setStencilReferenceValue` (`:464`) | Equivalente funcional |
| Reset tras `show()` | `state_ = State{...}` (`:1528`; invalida blend/depth/raster/viewport/scissor) | `end_encoder()` → `bound_ = BoundState{}` (`:1117-1124`) | Equivalente |
| FBO incompleto | **skip silencioso del draw** (`:969-978`) | error de validación del encoder | Divergencia de diagnóstico, no de imagen |

**Divergencias reales encontradas (ordenadas por relevancia):**

1. **Formato de profundidad: `GL_DEPTH24_STENCIL8` (GLES, `:445`) vs
   `MTLPixelFormatDepth32Float_Stencil8` (Metal, `:135`, `:1225-1226`,
   `:1250-1251`).** El `create_texture` de GLES fija 24 bits fijos;
   Metal usa 32 bits flotantes. El `auto_depth` de D3D9 es `D24S8`
   (`host/src/gfx/d3d9.cpp:1608`), así que GLES == PC, pero Metal > ambos.
2. **GLES ignora `wireframe`**: `apply_raster` (`:1427-1451`) solo gestiona
   cull y polygon offset; Metal gestiona `fill` (`:625`, `:633-636`). El juego
   no dibuja sombras en wireframe: brecha menor, se cita por exhaustividad.
3. `dev_color_fill` (`host/src/gfx/d3d9.cpp:1937-1951`) y `stretch()`
   manipulan targets/scissor al margen; ambos restauran. Sin efecto en stencil.

Conclusión parcial: **el mapeo de estados D3DRS_STENCIL\*/D3DCLEAR_STENCIL es
fiel; el bug no es un enum mal traducido.** Las hipótesis deben buscarse en
precisión/profundidad, gestión de targets y sincronización de datos dinámicos.

---

## 3. Hipótesis ordenadas (con prueba de confirmación/descarte)

### H1 (más probable): z-fighting de los volúmenes stencil por 24 bits + rango ×4

- Mecanismo: los volúmenes stencil usan el depth test (típicamente Z-fail) y
  se dibujan a distancias de hasta ~160 m por el `shadow_distance` 4.0 por
  defecto (`project2dfx.cpp:203,299,1476-1481`). Sobre `DEPTH24` fijo, la
  precisión a esa distancia es del orden de metros: el test pasa/falla de
  forma ruidosa entre frames → **parpadeo**. Metal, con 32F, lo tolera; PC
  vainilla usa 40 m, 4× menos rango.
- Encaja con "también en vainilla": si tras quitar los mods persiste a 40 m,
  Adreno 619 + `DEPTH24_STENCIL8` como textura (no renderbuffer) puede tener
  menos precisión efectiva que el D24S8 discreto de PC; el salto a 32F lo
  cubre en ambos casos.
- **Confirmar**: fijar `project2dfx.shadow_distance = 1.0` y observar si el
  parpadeo desaparece o se reduce ~4×. **Descartar**: si a 1.0 parpadea igual
  de cerca (volúmenes a <15 m), no es precisión.
- Traza disponible sin hardware nuevo: provocar el glitch con
  `MA_TRACE_TRIGGER` y comparar en `[DRAW]` (`renderer_gles.cpp:1564-1586`,
  campos `st ref rm wm F(...) B(...)`) los draws de volumen frente al quad
  de oscurecido; con H1 los estados son estables y lo que cambia es el test
  de profundidad por frame.

### H2: draw de sombra descartado por FBO incompleto (silencioso)

- Mecanismo: si algún par (color, depth) de la ruta de sombras — raster de
  shadow camera vs su z-raster, o backbuffer vs auto-depth tras un `Reset` —
  difiere en tamaño, `fbo()` falla y el draw se salta **sin más síntoma que
  un `fprintf`** (`renderer_gles.cpp:969-978`). Parpadeo si el mismatch
  aparece/desaparece (p. ej. solo con cierta calidad FX en
  `sp_create_mirror_buffers`, `silentpatch.yaml:433-435`, que dimensiona el
  z-raster del espejo por calidad).
- **Confirmar/descartar**: `adb logcat | grep "framebuffer incomplete"` (lo
  hace el dueño; yo no ejecuto `adb`). Si no hay líneas, H2 queda descartada.
  Nota: no requiere hardware especial, solo leer el log existente.

### H3: clear parcial de stencil (gating por `depth_` nulo)

- Mecanismo: tanto `clear()` GLES (`:591`) como Metal (`:450`) solo limpian
  stencil si hay depth enlazado. Si RW limpia stencil con `depth_stencil == NULL`
  (p. ej. entre `SetDepthStencilSurface` de la shadow camera y el principal),
  el clear se omite y el stencil rancio alterna entre frames.
- Es backend-independiente (afectaría igual a macOS), por eso va tercera.
- **Confirmar/descartar**: traza `[CLEAR]` (`renderer_gles.cpp:592-598`:
  `flags color z stencil rt WxH depth=0/1`). Buscar `depth=0` con bit
  `stencil` (4) en `flags` durante frames con glitch.

### H4: sin mods vuelve el alpha test del juego en estáticas/almacenadas

- Mecanismo: con mods, `sp_render_shadows_alpha_always`
  (`silentpatch.cpp:963-978`, `silentpatch.yaml:562-572`, sin `setting:`, es
  decir, siempre activo) dibuja esas sombras sin recorte alfa. Sin mods, el
  juego vuelve a su `ALPHAFUNC/ALPHAREF`; la emulación `round(cur.a*255)`
  vs `u.fog.w` (`ff.cpp:361-363,528,664-666`) es compartida con Metal, pero si
  el juego usa un `func` esquinado, las sombras "se dibujan mal" (forma
  incorrecta, estable, no parpadeo).
- **Confirmar/descartar**: comparar la misma escena con y sin SilentPatch
  (el dueño quita los mods de todos modos): si el defecto cambia de
  "parpadeo" a "forma incorrecta estable", es H4 y no H1.

### H5: objetos rotados en X sin `shadow-rotated-objects` (determinista)

- Sin el mod, `CastShadowEntityXY` no aplica la matriz completa
  (`silentpatch.yaml:1173-1180`). Produce sombras desplazadas/deformadas de
  forma estable. No parpadea; se cita para no confundirla con H1.

Orden final por probabilidad: **H1 > H2 > H3 > H4 > H5**.

---

## 4. Causa raíz propuesta y diff mínimo

**Causa raíz propuesta (H1):** el backend GLES fija el depth-stencil en
24 bits fijos (`GL_DEPTH24_STENCIL8`) mientras el backend de referencia usa
32 bits flotantes; combinado con el rango de sombras ×4 por defecto, los
volúmenes stencil sufren z-fighting intermitente en Adreno 619.

**Diff mínimo exacto** (propuesto, NO aplicado — este rol no edita):

- Archivo: `host/src/gfx/renderer_gles.cpp`
- Función: `GlesRenderer::create_texture` (línea 444-447)
- Antes:
  ```cpp
        if (info.format == GpuFormat::depth) {
            glTexStorage2D(t->target, 1, GL_DEPTH24_STENCIL8, w, h);
  ```
- Después:
  ```cpp
        if (info.format == GpuFormat::depth) {
            glTexStorage2D(t->target, 1, GL_DEPTH32F_STENCIL8, w, h);
  ```
- Sin stubs: el formato `GL_DEPTH32F_STENCIL8` es sized core de ES 3.0+ para
  `glTexStorage2D` y anexable como `GL_DEPTH_STENCIL_ATTACHMENT` (el mismo
  punto de anexo ya usado en `renderer_gles.cpp:967`); el muestreo del pool
  de luz (`texelFetch(d, p, 0).r`, `:129`) sigue devolviendo profundidad.
- Red de seguridad ya existente: si un Adreno concreto lo rechazara, `fbo()`
  lo grita en el log (`:971-973`); verificar ausencia de
  `framebuffer incomplete` tras el cambio.
- Efecto vainilla: el cambio también cubre el caso sin mods (40 m), porque da
  paridad de precisión con el backend macOS (`renderer_metal.mm:135`).

Alternativa no-código (para el dueño, sin editar nada): bajar
`project2dfx.shadow_distance` a `1.0` como prueba diagnóstica, no como arreglo.

---

## 5. Idea de test de regresión

Dos niveles, ambos ejecutables en Linux con el preset existente
(`ctest --preset linux-dev --timeout 120`; listado verificado con `-N`, 24 tests):

1. **Unitario `gfx.stencil_mapping`** (nuevo, estilo `tests/gfx/test_gfx.cpp`
   + `check.hpp`, que ya cubre `build_pipeline_key`): tabla exhaustiva
   `D3DCMPFUNC 1..8 → GL_*` y `D3DSTENCILOP 1..8 → GL_*`, ambas caras,
   con `twosidedstencilmode` on/off y máscaras `read/write` no triviales
   (`0x00`, `0xff`, `0x7f`), afirmando que `prepare_draw`
   (`d3d9.cpp:1126-1148`) + `apply_depth_stencil` producen el estado GL
   esperado. Hoy ese mapeo solo se valida por inspección; el test lo fija
   contra regresiones. Para hacerlo enlazable sin contexto GL, mover las dos
   funciones puras (`compare`, `stencil_op`) a un helper compartido
   `host/src/gfx/` con su cabecera (refactor mecánico; el test lo incluye
   directamente como `test_shadergen` incluye `ff.cpp`).
   Falla si: cualquier func/op mapea a otro enum, o front/back se cruzan.
2. **De captura**: con `MA_TRACE_TRIGGER` en el dispositivo, añadir al corpus
   de `gfx.glsl_validates` (`tests/gfx/test_shadergen.cpp`, `--check-glsl`)
   las `ShaderKey` con `alpha_func != ALWAYS` de quads de sombra
   (`ff.cpp:361`), validando el GLSL del descarte alfa con glslangValidator.
   Falla si: el `cmp_expr` del alpha test genera GLSL inválido para algún
   `func` usado por las sombras estáticas (cubre H4).

---

## 6. Riesgos: qué puede romper en macOS y cómo evitarlo

- **El diff propuesto toca solo `host/src/gfx/renderer_gles.cpp`**
  (compilado únicamente en Android). `renderer_metal.mm`, `d3d9.cpp`,
  `ff.cpp/ff.hpp`, manifests y `tests/CMakeLists.txt` quedan intactos:
  **riesgo macOS ≈ 0 por construcción**.
- Riesgos propios de Android a vigilar tras aplicar el diff:
  1. **Memoria**: D32FS8 ocupa 8 B/px frente a 4 B/px. A 1080p son ~16 MB
     extra por superficie de profundidad. Mitigación: solo existen a la vez
     backbuffer-depth + rasters de shadow/mirror; vigilar el RSS en el log.
  2. **Rendimiento tile-based**: depth de 32 bits puede costar ancho de banda
     en Adreno 619. Mitigación: comparar la línea `[GLES] %.1f fps`
     (`renderer_gles.cpp:1692`) antes/después en la misma escena.
  3. **Renderabilidad del formato**: si algún driver lo rechaza, el síntoma
     es inmediato y visible (`framebuffer incomplete` + draws omitidos),
     no corrupción silenciosa. Mitigación: comprobar el log en el primer
     arranque; fallback: revertir a `GL_DEPTH24_STENCIL8`.
  4. **Muestreo de profundidad en `draw_light_pools`**: el fetch de float
     depth devuelve `.r` igual que con 24 bits; el shader no cambia.
- No se propone ningún cambio en la ruta compartida invitado→host, luego el
  comportamiento de macOS/PC no puede divergir por este arreglo.

---

## 7. Notas de alcance

- El parpadeo se explica con el renderizado **vainilla** igualmente: H1
  persiste a 40 m si el D24S8 de Adreno es el factor; H3 y la semántica de
  `RwCameraClear` son lógica del juego, independientes de los mods; H4/H5
  describen exactamente qué cambia al quitar SilentPatch/Project2DFX
  (alpha-always off, distancia ×1, intensidad estática vanilla, pads
  malloc/free por frame).
- No se investigó el fondo cian/negro: queda fuera de este informe por
  encargo explícito.
