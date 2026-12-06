# 10 — Nativos y mods SIEMPRE activos (aunque GameActivity ponga todo en `false`)

TEMA: `host/src/native/natives.cpp`, `silentpatch.cpp`, `project2dfx.cpp`, `manifest/*.yaml`.
Pregunta: con todos los ajustes de mods en `false` por `GameActivity.java`,
¿qué parches siguen aplicándose (entradas sin `setting:`), cuáles pueden producir
glitches visuales en GLES aunque sus efectos estén "off", y cómo desactivarlos
sin recompilar el invitado?

Método (solo lectura, sin adb/rebuild/reinicio): lectura de
`android/app/src/main/java/org/macandreas/android/GameActivity.java:60-86`,
`host/src/manifest_runtime.cpp:17-29,55-209`,
`manifest/native.yaml`, `manifest/silentpatch.yaml` (2193 líneas),
`manifest/project2dfx.yaml` (473 líneas), `manifest/widescreen*.yaml`,
`mods/settings.yaml`, `host/src/native/natives.cpp`,
`host/src/native/silentpatch.cpp`, `host/src/native/project2dfx.cpp`,
`host/src/native/project2dfx_traffic.cpp`, `host/src/native/trainer.cpp`.
No se repiten `docs/shadow-glitch.md` (H-A/H-B/H-C falsificadas con 249 draws
DECR/cull=2 y 246 INCR/cull=3), `docs/d3d9-shared-audit.md` ni `docs/gles-vs-metal.md`
(D-02/D-18/D-21/D-22 ya integrados). Todo lo de abajo es NUEVO.

## 1. Mecanismo: por qué `false` NO apaga casi nada

### 1.1 Solo las entradas CON `setting:` se pueden apagar

`host/src/manifest_runtime.cpp:17-29` (`enabled()`): si `e.setting` está vacío,
devuelve `true` siempre. Solo si hay `setting:` busca el bool en el esquema y
devuelve `mod_settings().flag(...)`.

Recuento (grep, solo lectura):

- `manifest/project2dfx.yaml`: **0** entradas con `setting:` (de 473 líneas).
  TODO Project2DFX se instala siempre.
- `manifest/silentpatch.yaml`: **11** entradas con `setting:` de ~2190 líneas
  (`silentpatch.yaml:56,200,208,216,2013,2023,2060,2070,2078,2086,2094`).
  Todo lo demás (~99 %) se instala siempre.
- `manifest/native.yaml`: **1** entrada con `setting:`
  (`native.yaml:160`, `native.skip_logos` → `ma_skip_logo_splash`). El resto
  (display-mode, pool-limits, streaming-memory, alpha-entity-list,
  stencil-shadow-edges, frame-limiter, crt-math, joypad, trainer) siempre activo.
- `manifest/widescreen*.yaml`: **todas** las entradas tienen `setting:`
  (`widescreen.aspect_fov`, `widescreen.hud`, `widescreen.fullscreen_map`).
  Con `false` el runtime las salta (`manifest_runtime.cpp:68-139`: ramas
  `if (!*on) { ++stats.disabled; break; }`).

### 1.2 Lo que `GameActivity` pone en `false` (y lo que NO cubre)

`GameActivity.java:60-86` (`CLASSIC_DEFAULTS`) pasa `--set` con:

- `silentpatch.*=false`: jetpack_hover, script_fixes, rotor_fix, sun_size_hack,
  coloured_zone_names, directional_from_sun, true_invincibility, minimal_hud,
  sliding_*; `frame_limit=30` (luego `startGame()` lo sube a 60,
  `GameActivity.java:189-190`).
- `widescreen.*=false/off`, `trainer.enabled=false`.
- `project2dfx.distant_lights=false`, `distant_light_shadows=false`,
  `searchlights=false`, `shadow_distance=1`, `view_distance=0`,
  `draw_distance=1`, `detail_distance=1`, `distant_traffic=off`.

Esto SOLO tiene efecto donde (a) la entrada del manifiesto tiene `setting:` y el
runtime la salta, o (b) el código nativo lee el flag/número en cada llamada.
Todo lo demás sigue instalado y ejecutándose. En particular:

- Project2DFX: como ninguna entrada tiene `setting:`, **todos los hooks se
  instalan**. Solo se salvan los que chequean `state()` por dentro
  (`project2dfx.cpp:293-307` `read_settings()` + early-outs, ver §2).
- SilentPatch: los ~cientos de parches sin `setting:` se instalan. Solo unos
  pocos chequean el flag por dentro (`sp_zone_name_colour` lee
  `silentpatch.coloured_zone_names` en `silentpatch.cpp:3456`;
  `set_rotor_alphas` lee `silentpatch.rotor_fix` en `silentpatch.cpp:3105-3110`;
  el resto NO chequea nada).
- Nativos: pools, streaming, stencil-hash, display-mode: sin chequeo, siempre.

### 1.3 Trampa latente: `byte_patch`/`nop` ignoran el `setting`

`host/src/manifest_runtime.cpp:192-202`: las ramas `byte_patch`/`nop` hacen
`memcpy` **sin mirar `*on`**, a diferencia de `func_replace`/`call_redirect`/
`mid_hook`/`operand_slot`/`data_slot`/`vtable_redirect`/`data_poke`, que sí
honran `disabled`. Hoy ningún `byte_patch`/`nop` gateado existe en widescreen
(todas sus entradas son func/mid_hook/call/operand/data_slot), así que no es la
causa actual; pero si alguien añade `setting:` a un `byte_patch` esperando
apagarlo con `false`, seguirá aplicándose. (También `call_redirect` reescribe el
`E8` al thunk aunque esté off — `manifest_runtime.cpp:96-106` — y delega al
original vía `nullptr`; funcionalmente neutro pero cambia I-caché/timing.)

## 2. Controles negativos (lo que SÍ se apaga con `false`, no perseguir)

Ordenados por confianza (alta = verificado en código):

1. **Widescreen entero**: todas las entradas tienen `setting:` y el runtime las
   cuenta como `disabled` sin instalarlas. Con `aspect_fov/hud/fullscreen_map=false`
   no hay `ws_*` instalado. NO es la causa. (Verificación barata: en logcat no
   debe aparecer `[MANIFEST] ... -> ws_...`; solo `disabled`.)
2. **Trainer**: el manifiesto no tiene `setting:` (`native.yaml:135-148`,
   `tr_process`/`tr_draw`), pero `trainer.cpp:211` (`enabled()`) lee
   `trainer.enabled`, y `trainer_process` (`trainer.cpp:≈470`) solo hace
   `update_input()/apply_pending()` si `enabled()`. Con `false` es un call
   que retorna. NO es la causa visual.
3. **Project2DFX parcialmente apagado por dentro** (`project2dfx.cpp:293-307`):
   - `moving_things_update` (`:911`): solo registra LOD si `st.render`
     (`distant_lights=false` → no registra). Tráfico solo si `!= off`.
   - `moving_things_render` (`:1316`): solo dibuja si `st.render && !used.empty()`;
     searchlights solo si `st.searchlights`.
   - `render_pools` (`:1377`): `if (!st.render || !st.pools ...) return pc;` →
     con ambos en `false` no hay `draw_light_pools`. (Por eso D-21/D-22 no son.)
   - `static_shadow_intensity` (`:1483`): `st.pools ? kDistantPoolIntensity : original`
     → con `false` devuelve el original. Benigno.
   - `view_apply`/`update_timecycle` (`:1505-1545`): `view_distance==0` → retorno
     temprano, no toca far/fog. Benigno.
   - `process_camera` (`:1546`): `draw_distance==1.0` → no escala LOD. Benigno.
   - `shadow_distance_push` (`:1476`): multiplica por `shadow_distance==1` → idéntico.
     Benigno aritméticamente (pero el hook sigue instalado).
   - `sun_scale` (`:1558`): multiplica por `far_clip_multiplier==1` (view off) →
     idéntico. Benigno.
   - `rotor_fix` (`silentpatch.cpp:3105`): `set_rotor_alphas` respeta el flag →
     con `false` pone alfas 255/0 (estático). Benigno.

   Lo PELIGROSO es todo lo de §3-§4, que NO tiene este early-out.

## 3. Hallazgos (ordenados por confianza, mayor primero)

Convención por hallazgo: original Metal/macOS → Android GLES → síntoma esperado →
falsificador barato → DIFF MÍNIMO (archivo, función, antes/después; ¿toca macOS?).

### H-01 (alta): `sp_extra_directionals` — hasta 6 direccionales SIEMPRE

- **Manifiesto**: `silentpatch.yaml:1976-1983`, grupo `extra-directionals`,
  `mid_hook` en `0x735881`, **sin `setting:`**. Siempre instalado.
- **Código**: `silentpatch.cpp:3441-3449` (`extra_directionals`):
  `more = eax!=0 || FxQuality>=1; ebx = more ? 6 : 4`. En Medium o más (el
  default en Android), **cada entidad pasa de 4 a 6 luces extra**.
- **Original Metal/macOS**: el mismo código corre, pero Metal (forward+tiles y
  más registros/uniformes) lo absorbe; el costo extra se ve como FPS, no como
  glitch.
- **Android GLES**: cada luz direccional extra es más uniforms/variantes y más
  ALU por fragmento en el forward de `renderer_gles.cpp`. En Adreno 619 con
  shaders ya recompilados (caché `MA_SHADER_CACHE`), el cambio 4→6 puede
  empujar a otra variante/programa, a spill o a un camino de fallback; el
  síntoma es **glitches por todas partes + parpadeo de iluminación**, peor en
  escenas con muchos peds/vehículos (más entidades con 6 luces).
- **Falsificador barato** (sin rebuild, sin adb): en logcat ya emitido buscar
  `lights: up to 6 extra directionals on Medium and higher Visual FX`; comparar
  con Visual FX en Low (fuerza `ebx=4`) vía `--es args` del intent
  (`GameActivity.java:208-215` permite añadir args sin rebuild) o vía el menú
  del juego; si los glitches bajan en Low, H-01 confirmado.
- **DIFF MÍNIMO (propuesta, no aplicada)**:
  - Opción A (host compartido — TOCA macOS, evitar): en
    `host/src/native/silentpatch.cpp`, `extra_directionals`, early-out con un
    nuevo bool `silentpatch.extra_directionals` (default true en
    `mods/settings.yaml`):
    antes: `bool more = ...; ebx(s) = more ? 6 : 4;`
    después: `if (!mod_settings().flag("silentpatch.extra_directionals")) { ebx(s)=4; return 0x0073588f; }`
  - Opción B (preferida, **solo Android, sin tocar macOS ni invitado**): no
    instalar el hook en Android podando el manifiesto que se entrega al host:
    copiar el `manifest/` extraído a una dir Android-only sin las 1 entrada
    `extra-directionals` y pasarla con `--manifest` (el mismo mecanismo que
    `GameActivity.java:196-200` ya usa). Sin recompilar el invitado
    (`libgta_sa_native.so` intacto); macOS sigue con su manifiesto.

### H-02 (alta): bloque stencil-shadow SIEMPRE activo (sombras que parpadean / formas mal)

Cuatro piezas sin `setting:`, todas instaladas aunque todo esté en `false`:

1. `sp_shadow_camera_update` (`silentpatch.yaml:1787-1800`, `0x70665c/0x706662`;
   `silentpatch.cpp:≈2990-3025` `shadow_camera_update`): pasa **la entidad en
   vez del clump** a `CShadowCamera::Update`, dibuja el **arma del ped y el
   jetpack dentro de su sombra** y renderiza instanciado con flags recortados.
   En Metal el target de sombra tolera esos draws extra; en GLES (depth-only,
   distinto cull/bias) cada draw extra es una silueta distinta → **formas de
   sombra incorrectas y parpadeo** (coherente con "sombras que parpadean").
2. `ma_toggle_shadow_edge` (`native.yaml:149-154`, `0x70fa70`;
   `natives.cpp:146-189`): mismo array/orden/count que el juego pero con índice
   hash (`rebuild_edges`, `natives.cpp:111-119`). La condición de rebuild
   (`natives.cpp:157`: `edges/count_addr/slots.size()!=count`) asume que todo
   cambio de `count` pasa por el toggle; si el juego toca el count por otro
   camino con el mismo tamaño, el mapa queda **stale** y el toggle mueve la
   entrada equivocada → silueta corrupta intermitente. En x86/Metal el scan
   lineal nunca se desincroniza; el hash sí puede.
3. `sp_render_shadows_alpha_always` ×2 (`silentpatch.yaml:561-573`,
   `0x53e0c3/0x53e0c8`; `silentpatch.cpp:963-978`): fuerza
   `AlphaTestFunction=ALWAYS` alrededor de static/stored shadows. Si el backend
   GLES emula el alpha-test en shader (D-02) y algún camino no restaura igual,
   sombras de fuego/pickups aparecen donde vanilla descarta → **sombras
   parpadeantes/fantasmas**.
4. `sp_stencil_shadow_pads` (`silentpatch.yaml:445-466`, `0x711dd5/0x711e0d/0x711e5f`;
   `silentpatch.cpp:844-...`): aloja los 3 pads de 24 KB **una vez** y nunca
   los libera. Vanilla los alojaba por frame (basura no inicializada distinta
   cada vez); ahora son estables-pero-stale. En Metal el contenido stale cae en
   bandas no leídas; en GLES con distinto layout de stencil/depth puede leerse
   una banda vieja → flicker de volumen. (Confianza media-baja aislado, alta
   como parte del bloque.)
   Más `sp_shadow_point_transform` (`silentpatch.yaml:1167-1181`, `0x709821`;
   `silentpatch.cpp:2018-...`): transforma por la matriz completa en X-rotados.
   Cambia siluetas respecto a vanilla en ambas plataformas; en GLES con distinta
   precisión de depth el acne/peter-panning difiere → contribuye al parpadeo.

- **Falsificador barato**: buscar en logcat `shadows: ...` (`shadow_camera_update`,
  `static and stored shadows`, `CastShadowEntityXY...`); ya existen los conteos
  249 DECR/246 INCR del doc previo — repetir la captura con
  `project2dfx.shadow_distance=1` fijo y comparar nº de draws de sombra por
  frame entre Low/Medium FX. Si el nº de draws de sombra cambia con FX pero el
  glitch no, el bloque stencil (no el nº de luces) es el culpable.
- **DIFF MÍNIMO**: igual patrón que H-01. Preferido **solo Android**: podar del
  manifiesto Android-only los grupos `shadow-camera-update`,
  `static-shadow-alpha`, `stored-shadow-alpha` (6 entradas) y, si se confirma,
  `stencil-shadow-pads` + `shadow-rotated-objects`. Alternativa host compartido
  (TOCA macOS): gatear cada `sp_*` con `if (!flag) { eip=original; return; }`.
  Para `ma_toggle_shadow_edge` el fix de raíz (TOCA macOS si se toca
  `natives.cpp`) sería validar el mapa por contenido, no por tamaño, o volver al
  scan lineal tras N toggles; pero como primer paso basta con medir (falsificador)
  antes de tocarlo.

### H-03 (alta): Project2DFX deja coronas/pools de juego a 300 m y captura lampposts aunque `distant_lights=false`

- **Manifiesto**: todo sin `setting:`.
  - `game-corona-distances`: `project2dfx.yaml:1-7` (`0x49dcf3` push 550.0 en
    `CTrafficLights::DisplayActualLight`) y `:41-46` (`0x6fc051` cmp
    `0x46500` en `CEntity::ProcessLightsForEntity`), más `p2_lamppost_corona_far_clip`
    (`project2dfx.yaml:56-63`, `0x6fcfba`, `project2dfx.cpp:1702-1706`):
    `eax&=1; [esi+0x14]=300.0` **incondicional**.
  - `lod-lights`: `p2_load_object_instance` (`project2dfx.yaml:9-33`),
    `p2_load_level_dat` (`:34-39`), `p2_process_lights_for_entity` (`:48-53`),
    `p2_moving_things_{init,update,shutdown}` (`:73-95`).
- **Código**: `load_object_instance` (`project2dfx.cpp:472-...`) captura
  lampposts si `st.catching` — **sin mirar `st.render`**; `load_dat` lee
  `SALodLights.dat` siempre; `moving_things_init` (`:573-...`) reserva
  **50 000 coronas** (`kNumCoronas=50000`, `:80`), registra `lamps/traffic_lamps`
  y calcula ejes de pools aunque luego no se dibujen. `process_lights_for_entity`
  (`:612`) marca entidades aunque `render=false`, rompiendo el handover
  juego↔distante (el juego cree que ya se dibujó, el distante no dibuja).
- **Original Metal/macOS**: 300 m de coronas del juego + 50 k slots son memoria
  y overdraw que macOS absorbe; el handover roto apenas se nota porque el juego
  dibuja igual.
- **Android GLES**: coronas del juego a 300 m = **muchos más sprites aditivos
  por frame** en el peor momento (conducción rápida, la queja es "por todas
  partes"); el handover roto deja coronas que aparecen/desaparecen → parpadeo.
  Los 50 k slots + `lamps` siempre residentes presionan memoria/ancho de banda
  del Adreno.
- **Falsificador barato**: logcat `[P2] LOD lights: ...` (`moving_things_init`)
  aparece aunque `distant_lights=false` (prueba de que el trabajo se hace
  igual); comparar con una sesión `--set project2dfx.distant_lights=false`
  (ya) vs podado (propuesta): el log debe desaparecer solo podando.
- **DIFF MÍNIMO (preferido, solo Android)**: podar del manifiesto Android-only
  los grupos `game-corona-distances` (3 entradas), `lod-lights` completo
  (load×3, level_dat, process_lights, moving_things×4, render_pools ya es
  no-op por flag pero el resto no). Sin tocar `renderer_gles.cpp`, sin tocar
  macOS, sin recompilar invitado. Alternativa host (TOCA macOS): en
  `load_object_instance`/`load_dat`/`lamppost_corona_far_clip`, early-out si
  `!st.render`.

### H-04 (media-alta): visibilidad/alpha de objetos y procedural SIEMPRE reescritos

- **Manifiesto** (sin `setting:`): `object-distance`
  (`project2dfx.yaml:307-449`: `0x5455e2` jmp que salta el ajuste vanilla
  `+= cameraScaledModelDistance - 300`, `p2_normal_object_visibility`,
  `p2_normal_object_cap` ×16 slots, `p2_object_alpha`),
  `procedural-objects` (`:451-466`: `p2_procedural_visibility`,
  `p2_add_procedural_objects`), `detail-distance` (`:289-306`,
  `p2_object_draw_distance`, `p2_timed_object_draw_distance`), `view-distance`
  (`:257-288`, benignos con 0/1 según §2).
- **Código**: `normal_object_visibility` (`project2dfx.cpp:1667-...`) y
  `object_alpha` (`:1644-...`) **siempre** sustituyen el cálculo vanilla de
  rango/alpha por `normal_object_range()` (cap 300×1=300 pero distinto `width`
  y distinto fade); `add_procedural_objects` (`:1688-...`) pone
  `MINDIST=0` **siempre** (más hierba/procobj que vanilla).
  Incluso con `detail=1/draw=1`, el camino de código NO es el vanilla.
- **Original Metal/macOS**: el mismo camino; en Metal el alpha-fade distinto
  converge al mismo píxel final por blend de alta precisión.
- **Android GLES**: el fade recalculado + MINDIST=0 = más objetos procedurales
  y fades en distancias límite → **"cosas sueltas" que aparecen/desaparecen**,
  pop de vegetación yLOD, los "glitches por todas partes" al moverse.
- **Falsificador barato**: mirar de frente a vegetación/procobj lejanos y
  avanzar despacio: si hay pop a distancia fija (~300 m, el cap), es este bloque;
  en logcat `detail distance: ...` solo sale si `detail!=1`, pero el hook corre
  igual (el log calla, el código no).
- **DIFF MÍNIMO (preferido, solo Android)**: podar `object-distance`,
  `procedural-objects`, `detail-distance`, `object-distance` slots del manifiesto
  Android-only. (TOCA macOS si se gatea `p2_*` por dentro.)

### H-05 (media): estados de render que SilentPatch deja "como PS2" y GLES emula distinto

Grupo de parches sin `setting:`, cada uno pequeño, juntos exponen cualquier gap
del backend GLES (todos verificados en `silentpatch.cpp`):

- `moon-phases-mask` (`silentpatch.yaml:2097-2103`, `0x713c4c`;
  `silentpatch.cpp:3686-3705` `moon_phases_mask`): pone
  `ColorWriteEnable=alpha-only` (`kD3DRSColorWriteEnable=168`,
  `silentpatch.cpp:3581,3701-3703`), dibuja la máscara lunar y restaura. Si
  `renderer_gles.cpp` no emula color-mask por canal idéntico a Metal, los draws
  siguientes pierden canales → glitch global intermitente (luna ⇒ noche ⇒
  farolas ⇒ H-03; encaja con "sombras/luces de noche").
- `lightbeam` (14 hooks `0x6e0f60-0x6e1428`, `silentpatch.yaml:1510-1643`;
  `silentpatch.cpp:2746-2762` push/pop): guarda y restaura z-write/z-test/
  blend/shade/cull/alpha-func+ref alrededor del halo. En vanilla el juego los
  dejaba sucios; el backend Metal ya los tolera. En GLES cada restore es una
  escritura que el backend debe reflejar; un estado no modelado (shade mode,
  alpha ref) se queda pegado → **ventanas/luces que se apagan tras un coche
  con faros**.
- `script-sprites-linear` (`0x58c092`, `silentpatch.cpp:778-...`), `road-reflection`
  (`0x6fb99e`, `:2679-...` depth 1.0 directo), `shooting-stars-untextured`
  (`0x714610`, `:1064-...` raster=NULL), `racing-checkpoints-modulate`
  (`0x721520`, `:3785-...` OR de `kGeometryModulateMaterialColor`),
  `building-pipeline-skip-skinned` (`0x5d7f1e`, `:3710-...`),
  `corona-rotation`/`corona-ztest-nop`/`lens-flare`×5/`corona-flare-scaling`×3/
  `timecyc-*`/`underwater-ripple`/`crosshair-scaling`: todos cambian filtro,
  depth, raster o flags de geometría sin flag. Aislados son benignos; en GLES
  cada uno es un estado más que el backend debe clavar.
- **Falsificador barato**: correlacionar glitch con hora/luna (moon mask),
  con faros de coche de frente (lightbeam), con estrellas fugaces/checkpoints
  (raro ⇒ confirma bloque). Logs: `moon phases`, `light beam`, `script sprites`.
- **DIFF MÍNIMO**: aquí SÍ cabe fix **solo en `renderer_gles.cpp`** (no toca
  macOS): auditar/clavar `ColorWriteEnable` por canal, `ShadeMode`,
  `AlphaTestFunction/Ref`, `TextureFilter` y cull alrededor de esos draws; pero
  el primer paso recomendado sigue siendo podar el manifiesto Android-only por
  grupos para aislar (moon, lightbeam, script-sprites) antes de tocar el backend.

### H-06 (media): geometría/material extra por frame (placas, piezas, rotores, armas, fixes)

Sin `setting:`, verificados en código:

- `number-plates` (7 entradas `0x4c9660-0x6fdfe0`; `silentpatch.cpp:2633-...`
  `plate_before/after_render`): crea **una textura por vehículo** y la
  intercambia **por render** (`RpMaterialSetTexture` + restore). En GLES cada
  swap es un bind + posible re-validación de programa; si el restore falla un
  frame, el coche de al lado hereda la placa → "cosas sueltas".
- `detached-part-render` (`0x59f1ea`, `silentpatch.cpp:2407-...`): apaga
  **backface culling** alrededor de `CEntity::Render` de piezas sueltas.
  Doble de fragmentos + orden distinto → flicker de piezas.
- `lit-flying-component` (`0x6a8bbe`, `silentpatch.cpp:≈2615`): setea
  `bLightObject` en componentes voladores (más luces aquí también).
- `automobile-fix`/`plane-fix`/`fuck-car-panels`/`double-rwheels`/`hierarchy-typos`/
  `tug/artict3/firela/engine-off/hunter-door/jet-thrusters`
  (`silentpatch.yaml:1737-1894`; `silentpatch.cpp:2824-...`, `jet_matrix_flags`,
  etc.): resetean frames 8-24, resucitan paneles, muestran partes antes ocultas
  (DFT-30, Dumper, Uranus, boat_moving...). **Piezas que en vanilla no se veían
  ahora se ven** → "cosas sueltas" literales.
- `rotors` (12 entradas `0x6c4523-0x4c9294`; `silentpatch.cpp:3141-3235`):
  alfas de rotor/hélice + callbacks `heli_rotor_alpha_render`/
  `plane_prop_alpha_render` (alpha-ref 0 + vertex-alpha on). Con `rotor_fix=false`
  el alpha se neutraliza (§2), pero **los callbacks siguen instalados** y tocan
  estados por cada rotor.
- `weapon-rendering` (`0x5e7859/0x732f30`, `silentpatch.cpp:3027-3070`):
  arma pegada al ped + muzzle flashes con Zwrites off; `extra-vehicle-animations`
  (Phoenix/scoops, Beagle/Stuntplane flaps): draws extra por frame.
- **Falsificador barato**: mirar tráfico denso: si los glitches rodean a
  coches (placas, ruedas, piezas, helicópteros) y no al suelo, es este bloque.
  Logs: `number plates`, `detached parts`, `rotors:`, `weapons:`.
- **DIFF MÍNIMO (preferido, solo Android)**: podar `number-plates`,
  `detached-part`, `rotors`, `weapon-rendering`, `automobile/plane-fix`,
  `double-rwheels`, `hierarchy-typos`, `extra-vehicle-animations` del manifiesto
  Android-only. (TOCA macOS si se gatea por dentro.)

### H-07 (media-baja): espejos + coronas a lo lejos (costo, no forma)

- `mirror-buffers` (`silentpatch.yaml:431-435`, `0x72701d`;
  `silentpatch.cpp:810-828` `create_mirror_buffers`): z-buffer propio + sin MSAA,
  hasta **2048×1024 en Very High**. Siempre. En Adreno es un RT grande + una
  pasada de escena extra; en Metal el costo se esconde. No cambia formas, pero
  roba ancho de banda y puede confundirse con "todo va mal".
- `lens-flare`/`corona-flare-scaling`/`map-screen-seams`/`post-effects-scaling`/
  `credits/sliding-text/line-wrap` (decenas de entradas, todas sin `setting:`):
  cambian tamaños/posiciones 2D. En GLES con viewport/orientación de Android
  (video mode list nativa, `native.yaml:8-34`) un redondeo distinto desplaza 1 px
  (seams del mapa, créditos). Cosmético; citar por exhaustividad, no perseguir
  primero.
- **Falsificador**: bajar Visual FX (espejo 2048→512) y mirar retrovisores;
  comparar `Map screen` con AA on/off.
- **DIFF MÍNIMO**: bajar FX en el menú (sin código) o podar `mirror-buffers`
  del manifiesto Android-only.

### H-08 (baja, documentar y no tocar): nativos de la plataforma

- `pool-limits`/`streaming-memory`/`alpha-entity-list`/`streamed-entity-lists`
  (`native.yaml:79-126`, `silentpatch.yaml:1716-1729`): 12800/8000/140k/20000
  nodos, 512 MB streaming, 1000 links alfa, 15000 entidades. Necesarios para
  boot con las distancias de P2 (el comentario de `native.yaml:91` cita el
  crash de Og Loc). En Android suben la población visible y el churn de LOD →
  amplifican H-03/H-04 pero **no los causan**; y son iguales en macOS.
  No tocar (riesgo de crash `CFileLoader::LoadObjectInstance` null).
- `display-mode` pokes, `crt-math`/`ftol` (`natives.cpp:35-36,191-212`),
  `cdstream-tso` markers, `frame-limiter` (`sp_frame_pacing`,
  `silentpatch.cpp:1128-...`), `joypad-defaults`: sin efecto visual directo.
- `stencil-shadow-pads` ya tratado en H-02; `no-frame-delay`/`timers-fraction`/
  `mouse-*`: lógica, no píxeles.

## 4. Cómo desactivarlos SIN recompilar el invitado

El invitado (`libgta_sa_native.so`, el `gta_sa.exe` del usuario) no se toca en
ninguna opción. Solo cambia el host o sus datos:

1. **Recomendado (solo Android, sin tocar macOS, sin rebuild): manifiesto
   podado vía `--manifest`.**
   `GameActivity.java:196-200` ya pasa `--manifest <files/macandreas/manifest>`.
   Para aislar: copiar esa dir a `files/macandreas/manifest-android-nosamp/`
   (o añadir un `--es args "--manifest @files/..."` usando el hook de
   `GameActivity.java:208-215`, que concatena args extra del intent sin
   rebuild), quitar las entradas de los grupos sospechosos (H-01 → 1 entrada;
   H-02 → ~10; H-03 → ~15; H-04 → ~25; H-06 → ~40) y relanzar. El esquema
   `mods/settings.yaml` y el invitado quedan intactos. macOS sigue con su
   manifiesto completo.
   Orden de poda sugerido (bisección, 3 relanzamientos): (a) H-01 solo;
   (b) H-02; (c) H-03+H-04. Cada paso se falsifica por logcat
   (`[MANIFEST] ...`, `[P2] ...`, `[SP] ...`).
2. **Sin rebuild, sin podar: `--set` solo sirve donde hay chequeo interno.**
   Ya están todos en `false`; no hay más ganancia salvo añadir claves nuevas,
   lo que exige cambiar `mods/settings.yaml` + código host (rebuild del host,
   pero NO del invitado). Si se hace, añadir p. ej.
   `silentpatch.extra_directionals` (bool, default true) y early-out en
   `extra_directionals`; pero **eso TOCA macOS** (código host compartido) salvo
   que el default sea true y Android lo ponga en false — el riesgo macOS es
   nulo por default, pero el diff ya no es "solo GLES".
3. **Fix en `renderer_gles.cpp` (solo Android, no toca macOS)**: solo para H-05
   (estados: color-mask por canal, shade/alpha-ref, filtros). Para H-01–H-04 y
   H-06 el fix correcto NO está en el renderer sino en no instalar el hook;
   tocar GLES para compensar un hook de invitado es deuda (se documenta como
   tal si se hace).
4. **NO recomendado**: `data_poke`/`byte_patch` a mano sobre el invitado en
   memoria, ni editar `files/game/*`. Rompe la garantía "datos del usuario
   intactos" y no sobrevive a `extractAssets`.

## 5. Las 3 causas más probables NO cubiertas por los documentos previos

1. **`sp_extra_directionals` incondicional (H-01).** Es el único cambio que sube
   el nº de luces por entidad de 4 a 6 en función de la calidad FX, sin flag y
   sin early-out (`silentpatch.cpp:3441-3449`, manifiesto
   `silentpatch.yaml:1976-1983`). En GLES/Adreno eso cambia variantes de shader,
   uniforms y ALU por fragmento en cada frame con tráfico — encaja con
   "glitches por todas partes" y con que en Metal/macOS (mismo hook) no se note.
   Falsificador en §H-01; fix podando 1 entrada del manifiesto Android-only.
2. **Bloque stencil-shadow incondicional (H-02).** `shadow_camera_update`
   (entidad vs clump + arma/jetpack en la sombra) + `ma_toggle_shadow_edge`
   (hash que puede quedar stale, `natives.cpp:146-189`) +
   `static/stored-shadow-alpha-always` + `shadow_point_transform` explican a la
   vez **parpadeo** (estado/restauración) y **formas incorrectas** (silueta
   distinta a vanilla). Ninguno tiene `setting:` ni chequeo interno; los
   documentos previos contaron draws (249/246) pero no este cambio de *contenido*
   de la sombra. Falsificador en §H-02; fix podando ~10 entradas.
3. **Far-clip/visibilidad incondicional de Project2DFX + amplificador de estados
   (H-03+H-04, con H-05 como cómplice).** `lamppost_corona_far_clip` (300 m
   siempre, `project2dfx.cpp:1702-1706`), `game-corona-distances` (550 m/0x46500),
   captura de lampposts y 50 k slots aunque `distant_lights=false`, más
   `normal_object_visibility`/`object_alpha`/`procedural MINDIST=0` aunque
   `detail/draw=1`, meten más sprites/objetos/fades que vanilla en cada frame;
   `moon_phases_mask` (color-write solo-alfa) y `lightbeam` push/pop convierten
   ese overdraw en estados pegados en GLES. Encaja con "cosas sueltas" al
   moverse y con que todo empeore de noche o con faros. Falsificadores en
   §H-03–H-05; fix podando esos grupos del manifiesto Android-only.

## 6. Inventario rápido (para el que pode el manifiesto)

Sin `setting:` (siempre instalados) y con riesgo visual GLES:

- `native.yaml`: `display-mode` (5), `pool-limits` (4), `streaming-memory` (1),
  `alpha-entity-list` (2), `stencil-shadow-edges` (1), `frame-limiter` (1),
  `crt-math` (2), `joypad-defaults` (2), `trainer` (2, pero con early-out en
  `trainer.cpp:211`), `cdstream-tso` (3 markers, lift-time).
- `silentpatch.yaml`: todo excepto las 11 de §1.1. Focos: `extra-directionals`,
  `shadow-camera-update`, `static/stored-shadow-alpha`, `shadow-rotated-objects`,
  `stencil-shadow-pads`, `mirror-buffers`, `corona-*`, `lens-flare`,
  `script-sprites-linear`, `road-reflections`, `moon-phases`, `lightbeam` (14),
  `lights-on-vehicles`, `vehicle-extra-light`, `blown-up-cars` (4),
  `dirty-cars` (3), `number-plates` (7), `plate-filtering`, `detached-part`,
  `lit-flying-component`, `automobile/plane-fix`, `double-rwheels`,
  `hierarchy-typos`, `rotors` (12), `weapon-rendering` (2),
  `racing-checkpoints`, `building-pipeline-skip-skinned`, `shooting-stars`,
  `timecyc-*`, `detached-part-colours`, `extra-vehicle-animations` (5),
  `post-effects-scaling`, `crosshair-scaling`, `underwater-ripple`.
- `project2dfx.yaml`: TODO (ver §H-03/H-04). Focos: `game-corona-distances`,
  `lod-lights`, `light-pools` (no-op por flag, pero el resto del grupo no),
  `shadow-distances` (push ×8, intensity slot ×10), `view-distance`,
  `detail/object/procedural/distant-cars`.
- Con `setting:` (respetan `false` de GameActivity, no tocar): las 11 de SP
  (§1.1), `native.skip_logos`, todo `widescreen*`.
