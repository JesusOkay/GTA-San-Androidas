# 01 — Parches INCONDICIONALES con mods en off: qué sigue instalado, qué puede romper sombras/GLES y manifiesto podado Android-only

TEMA: con todo en `false` (`GameActivity.java:60-86` CLASSIC_DEFAULTS), qué hooks se
instalan igual (entradas sin `setting:`), cuáles pueden producir sombras que
parpadean / formas incorrectas / artefactos sueltos en GLES, y cómo podarlos solo
en Android sin el crash conocido (`[CRASH] signal 11 en 0x01561793` /
`sp_coldata_malloc_init` al quitar todo el manifest en runtime). Determinar con
evidencia de código si basta podar en runtime o hay que recompilar el invitado.

Complementa (no repite): `docs/audit/10-natives-mods.md` (mecanismo enabled +
controles negativos), `docs/audit/15-packaging.md` (H-2 byte_patch/nop
incondicionales, H-3 CLASSIC_DEFAULTS incompleta), `docs/shadow-glitch.md`,
`docs/d3d9-shared-audit.md`, `docs/gles-vs-metal.md`. Todo lo de abajo es NUEVO o
es la lista exacta + el manifiesto podado que esos docs no daban.

Método (solo lectura, sin adb/rebuild/reinicio, con timeout): lectura de
`host/src/manifest_runtime.cpp:17-29,55-209`,
`runtime/manifest/src/manifest.cpp:446-546`,
`manifest/silentpatch.yaml` (299 `kind:`, 11 con `setting:`),
`manifest/project2dfx.yaml` (58 `kind:`, 0 con `setting:`),
`manifest/native.yaml` (1 con `setting:`),
`host/src/native/silentpatch.cpp`, `host/src/native/project2dfx.cpp`,
`host/src/native/natives.cpp:100-189`, `host/src/main.cpp:53-70,340-396`,
`android/.../GameActivity.java:60-86,146-175,177-231`, y
`/tmp/opencode/round2-gameplay.log` (partida real: 74 programas, `sa-host:
manifest: ... 545 switched off by settings`, `[MANIFEST]` líneas 19-265).

## 1. Mecanismo (recap mínimo + 1 evidencia nueva)

1. `host/src/manifest_runtime.cpp:17-29` (`enabled()`): sin `setting:` devuelve
   `true` siempre. Solo las entradas CON `setting:` consultan
   `mod_settings().flag(...)`.
2. `host/src/manifest_runtime.cpp:68-202`: `func_replace`/`call_redirect`/
   `mid_hook`/`operand_slot`/`data_slot`/`vtable_redirect`/`imm_redirect`/`data_poke`
   honran `*on` (`++stats.disabled`); **`byte_patch`/`nop` (`:192-198`) y
   `marker` (`:199-201`) hacen `memcpy`/`++lift_time` SIN mirar `*on`**.
3. **NUEVO — no se puede "gatear" un `byte_patch` con `setting:` aunque se
   quiera:** `runtime/manifest/src/manifest.cpp:532-538` (`check()`) emite error
   duro si `!e.setting.empty() && (byte_patch || nop)` ("lift-time patches cannot
   switch at run time; use data_poke, func_replace, call_redirect or mid_hook").
   Y `manifest.cpp:526-530` exige que todas las entradas de un mismo `group`
   tengan el mismo `setting` (si se mezcla, error). Conclusión: para grupos con
   `byte_patch`/`nop` la ÚNICA vía válida es **podar el fichero** (quitar las
   entradas del grupo), no añadirles `setting:`.
4. El manifest se carga **en runtime desde un directorio**:
   `host/src/main.cpp:369-376` (`load_directory(options.manifest)`),
   `:377-385` (`check()` + `is_known_setting`), `:386-396`
   (`apply_runtime_manifest` + conteo `... switched off by settings`).
   `GameActivity.java:196-200` pasa `--manifest <files/macandreas/manifest>`,
   `:156-175` (`extractAssets`) lo sobrescribe desde el APK en cada arranque,
   `:208-215` (`--es args`, con sustitución `@files` en `:214`) concatena
   opciones **después**, y `main.cpp:53-70` (`parse()`) hace `o.manifest =
   argv[++i]`, es decir **el último `--manifest` gana**. Evidencia en partida
   real: `/tmp/opencode/round2-gameplay.log:7` (argv final con `--manifest ...`),
   `:19-265` (`[MANIFEST] func_replace/call_redirect/mid_hook ...` aplicados uno
   a uno en arranque), `:345` (`sa-host: manifest: 14 ... 545 switched off by
   settings` = las widescreen gateadas, prueba de que el mecanismo `setting:`
   SÍ funciona donde existe).

## 2. Inventario exacto SIN `setting:` con riesgo visual GLES (lo que `false` NO apaga)

Convención por hallazgo: original Metal/macOS/vanilla → Android hoy → síntoma
esperado → falsificador barato → DIFF MÍNIMO (archivo, función/símbolo,
antes/después; ¿toca macOS?).

### U-01 (alta): `sp_extra_directionals` — 6 direccionales siempre (1 entrada)

- Entrada: `manifest/silentpatch.yaml:1976-1983`, `mid_hook 0x735881 → sp_extra_directionals`, **sin `setting:`**.
- Código: `host/src/native/silentpatch.cpp:3441-3449` (`extra_directionals`):
  `more = eax!=0 || FxQuality>=1; ebx = more ? 6 : 4`. Sin early-out, sin
  lectura de settings.
- Original Metal/macOS/vanilla: vanilla = 4 fuera / 6 dentro según sitio; el
  hook lo sube a 6 también fuera en Medium+. En macOS/Metal el costo es ALU y
  FPS, no glitch (mismo hook, backend con más registros/uniformes).
- Android hoy: log real `round2-gameplay.log:258` confirma instalado
  (`mid_hook 0x00735881 -> sp_extra_directionals`). En Adreno 619 cada entidad
  pasa de 4→6 luces extra = más uniforms, más variantes de programa, más ALU
  por fragmento en el forward de `renderer_gles.cpp`.
- Síntoma esperado: **glitches/iluminación por todas partes, peor con tráfico**
  (más entidades con 6 luces), parpadeo de intensidad al cambiar FX Low↔Medium.
- Falsificador barato (sin rebuild): en logcat ya emitido buscar `lights: up to
  6 extra directionals on Medium and higher Visual FX` (`silentpatch.cpp:3446`);
  repetir con Visual FX en Low (fuerza `ebx=4`) vía menú o `--es args`
  (`GameActivity.java:208-215`): si bajan los glitches, U-01 confirmado.
- DIFF MÍNIMO (preferido, **solo datos Android, no toca macOS ni invitado**):
  quitar del directorio manifest Android-only las líneas
  `silentpatch.yaml:1976-1983` (grupo `extra-directionals`, 1 entrada). Sin
  recompilar `libgta_sa_native.so`, sin tocar `renderer_metal.mm`/`d3d9.cpp`.
  Alternativa host compartido (TOCA macOS, evitar): gatear
  `extra_directionals` con un bool nuevo; además violaría `check()` si se
  intentara vía `setting:` en un `mid_hook` mezclado — no hacerlo.

### U-02 (alta): bloque stencil-shadow SIEMPRE activo (sombras que parpadean / formas mal)

Cinco piezas, todas sin `setting:`, todas confirmadas instaladas en partida real:

1. `sp_shadow_camera_update` — `silentpatch.yaml:1787-1799` (`byte_patch
   0x70665c` + `call_redirect 0x706662 → sp_shadow_camera_update`).
   Código `silentpatch.cpp:3066-3102`: pasa **la entidad en vez del clump**,
   dibuja **arma del ped y jetpack dentro de su sombra**, instanciado con flags
   recortados. Log real `:235` + `:1309` (`shadows: CShadowCamera::Update takes
   the entity`).
2. `ma_toggle_shadow_edge` — `manifest/native.yaml:149-154`
   (`func_replace 0x70fa70 → ma_toggle_shadow_edge`). Código
   `host/src/native/natives.cpp:146-189` (`toggle_shadow_edge`,
   `rebuild_edges :111-119`, `edge_key :105-107`): mismo array/orden/count que
   el juego pero con índice hash cuya condición de rebuild
   (`:157` `edges/count_addr/slots.size()!=count`) solo mira tamaño. Si el juego
   toca el count por otro camino con igual tamaño, el mapa queda stale y el
   toggle mueve la entrada equivocada → silueta corrupta intermitente. Log real
   `:19` confirma instalado.
3. `sp_render_shadows_alpha_always` ×2 — `silentpatch.yaml:560-573`
   (`0x53e0c3 static-shadow-alpha`, `0x53e0c8 stored-shadow-alpha`).
   Código `silentpatch.cpp:963-978`: fuerza `AlphaTestFunction=ALWAYS`
   alrededor de static/stored shadows. Log real `:101-102` + `:1118`
   (`shadows: static and stored shadows drawn with the alpha test set to
   always`).
4. `sp_stencil_shadow_pads` — `silentpatch.yaml:445-465` (mid_hook `0x711dd5`,
   nop `0x711e0d`, byte_patch `0x711e5f`; `silentpatch.cpp:844-854`).
   Aloja los 3 pads de 24 KB **una vez** y nunca los libera. Log real `:90` +
   `:852` (`three 24 KB pads allocated once`). Vanilla los alojaba por frame
   (basura distinta cada vez); ahora son estables-pero-stale.
5. `sp_shadow_point_transform` — `silentpatch.yaml:1167-1181` (2 entradas,
   `0x709821`; `silentpatch.cpp:2018-2036`): transforma por la matriz completa
   en X-rotados. Log real `:187` + `:1307` (`transforms points by the full
   entity matrix`).

- Original Metal/macOS: mismo contenido distinto; el target de sombra de Metal
  tolera los draws extra / el stale ocasional como forma estable.
- Android hoy: depth-only + distinto cull/bias de GLES → cada draw extra es una
  silueta distinta (**formas incorrectas**), cada restore no idéntico es
  **parpadeo**; bandas stale del pad se leen distinto según layout
  depth/stencil.
- Síntoma esperado: exactamente "sombras que parpadean / formas incorrectas";
  `docs/shadow-glitch.md` contó draws (246 INCR/cull=3, 249 DECR/cull=2) pero no
  este cambio de *contenido*.
- Falsificador barato: correlacionar en el MISMO logcat `[SP] shadows: ...`
  (`:1118`, `:1307`, `:1309`) con frames de sombra; comparar nº de draws de
  sombra por frame entre FX Low/Medium con `shadow_distance=1` fijo: si el nº de
  draws cambia con FX pero el glitch de *forma* no, el culpable es el contenido
  (este bloque), no el nº de luces.
- DIFF MÍNIMO (preferido, **solo datos Android**): podar del manifest
  Android-only los grupos `shadow-camera-update` (2),
  `static-shadow-alpha` (1), `stored-shadow-alpha` (1),
  `shadow-rotated-objects` (2, `:1170,1178`) y, en segunda bisección,
  `stencil-shadow-pads` (3). `stencil-shadow-edges` (`ma_toggle_shadow_edge`)
  NO se poda en la primera pasada (es `func_replace` sobre el builder; si se
  quita vuelve el scan lineal vanilla = válido pero lento; medir antes con el
  falsificador). No toca macOS ni invitado.

### U-03 (alta): coronas/pools del juego a 300/550 m + captura de lampposts aunque `distant_lights=false`

- Entradas (todas sin `setting:`, `manifest/project2dfx.yaml`):
  `game-corona-distances` 3× (`:1-7` push 550.0 en `0x49dcf3`,
  `:40-46` cmp `0x46500` en `0x6fc051`,
  `:56-63` mid_hook `0x6fcfba → p2_lamppost_corona_far_clip`);
  `lod-lights` 9× (`:9-33` 3× `p2_load_object_instance`,
  `:34-39` `p2_load_level_dat`, `:48-53` `p2_process_lights_for_entity`,
  `:65-95` `p2_moving_things_{init,update,shutdown,render}` — el render
  `:89-95` ya es no-op por flag, el resto no).
- Código: `project2dfx.cpp:472-484` (`load_object_instance`: captura si
  `st.catching && is_lamppost(...)` **sin mirar `st.render`**);
  `:314-386` (`load_dat` lee `SALodLights.dat` siempre);
  `:573-596` (`moving_things_init`: `corona_init()` 50 000 slots
  `kNumCoronas :80`, `st.catching=false`, registra lamps/traffic, calcula ejes
  de pools); `:911-926` (`moving_things_update`: solo `register_lod_lights`
  gateado por `st.render`, pero `traffic_update` y todo el trabajo de init/catch
  ya ocurrió); `:1702-1706` (`lamppost_corona_far_clip`: `eax&=1;
  [esi+0x14]=300.0` = `kGameCoronaRange :83` **incondicional**).
- Original macOS: 300 m de coronas + 50 k slots = overdraw/memoria que macOS
  absorbe; el handover juego↔distante roto apenas se nota.
- Android hoy: log real `:21-30` confirma los 9 hooks instalados; coronas del
  juego a 300/550 m = **muchos más sprites aditivos por frame** (peor
  conduciendo rápido); el handover roto (el juego cree que ya se dibujó, el
  distante no dibuja porque `render=false`) deja coronas que
  aparecen/desaparecen → parpadeo. 50 k slots siempre residentes presionan
  memoria/ancho de banda del Adreno.
- Síntoma esperado: "cosas sueltas" luminosas + peor de noche / con farolas;
  `[GLES] dsy shader` y pools se amplifican sin ser la causa.
- Falsificador barato: `[P2] LOD lights: ...` (`moving_things_init :593-594`)
  aparece aunque `distant_lights=false` (prueba de trabajo inútil); tras podar
  debe desaparecer del log mientras el juego sigue arrancando.
- DIFF MÍNIMO (preferido, **solo datos Android**): podar
  `game-corona-distances` (3) + `lod-lights` salvo `moving_things_render`/
  `light-pools` (estos dos ya son no-op por `read_settings`, se pueden dejar o
  quitar — quitarlos también es seguro porque sus funciones hacen early-out;
  ver §4). No toca macOS ni invitado. Alternativa host (TOCA macOS, evitar):
  early-out `if (!st.render) return pc;` en `load_object_instance`/`load_dat`/
  `lamppost_corona_far_clip`.

### U-04 (media-alta): visibilidad/alpha procedural SIEMPRE reescritos

- Entradas sin `setting:`: `object-distance` 19× (`project2dfx.yaml:307-449`:
  byte_patch `0x5545e2 :307-314`, `p2_normal_object_visibility :315-321`, 16×
  `p2_normal_object_cap :323-441`, `p2_object_alpha :443-449`);
  `procedural-objects` 2× (`:451-466`: `p2_procedural_visibility`,
  `p2_add_procedural_objects`); `detail-distance` 2× (`:289-306`).
  (`view-distance` 4× y `shadow-distances` 18× se instalan pero con
  `view=0/shadow=1` son aritméticamente identidad — ver §5 controles.)
- Código: `project2dfx.cpp:1644-1665` (`object_alpha`: sustituye fade vanilla
  por `normal_object_range()` + `kFadeWidth`), `:1667-1676`
  (`normal_object_visibility`), `:1678-1686` (`procedural_visibility`),
  `:1688-1700` (`add_procedural_objects`: `MINDIST=0` **siempre**,
  `:1696` `procobj.dat's near cutoff is ignored`).
- Original macOS: mismo camino; el fade distinto converge por blend de alta
  precisión.
- Android hoy: log real `:44-47` confirma los 4 hooks instalados; fade
  recalculado + `MINDIST=0` = más hierba/procobj y pops a distancia fija
  (~300 m, `normal_cap=300×detail :306`).
- Síntoma esperado: **"cosas sueltas" que aparecen/desaparecen al moverse**,
  pop de vegetación/LOD.
- Falsificador barato: mirar vegetación lejana avanzando despacio; pop a ~300 m
  fijos = este bloque. En logcat el hook no deja rastro cuando
  `detail/draw=1` (el log calla, el código corre) — la ausencia de log NO lo
  falsifica; solo el podado lo hace.
- DIFF MÍNIMO (preferido, **solo datos Android**): podar `object-distance`
  (19) + `procedural-objects` (2) + `detail-distance` (2). No toca macOS ni
  invitado. Nota `check()`: el `byte_patch 0x5545e2` no puede llevar `setting:`
  (`manifest.cpp:532-538`), así que podar el grupo entero es la única forma
  limpia (además `manifest.cpp:526-530` exige `setting` homogéneo por grupo).

### U-05 (media): `moon-phases-mask` deja ColorWrite en solo-alfa (1 entrada)

- Entrada: `manifest/silentpatch.yaml:2097-2102`, `call_redirect 0x713c4c →
  sp_moon_phases_mask`, sin `setting:`. Log real `:265` confirma instalado.
- Código `silentpatch.cpp:3686-3708` (`moon_phases_mask`): pone
  `kD3DRSColorWriteEnable=168 :3581` a `kColorWriteAlpha=0x8 :3582`, dibuja la
  máscara lunar (`decode_png_alpha :3600-3622` Android / `:3624-3656` macOS,
  raster 64×64 `:3658-3684`) y restaura a `kColorWriteAll=0xf :3583` + alpha-test
  previo (`:3694-3704`). Solo-alfa durante el draw.
- Original macOS: emulación de ColorWrite por canal idéntica; draws siguientes
  intactos.
- Android hoy: si `renderer_gles.cpp` no emula ColorWrite por canal bit a bit
  igual que Metal, los draws siguientes pierden canales → glitch global
  intermitente **ligado a la luna/noche** (encaja con "sombras de noche").
- Síntoma esperado: glitch que aparece con la luna en cielo (noche despejada) y
  desaparece de día; farolas H-03 lo amplifican.
- Falsificador barato: correlacionar glitch con hora/luna en la MISMA corrida
  (día vs noche); log `moon phases: ...` (`:3680`, `:3705`) marca el momento.
  De día debe ser imposible que este hook pinte (solo corre en
  `CClouds::Render` nocturno).
- DIFF MÍNIMO (preferido, **solo datos Android**): podar `moon-phases` (1
  entrada). No toca macOS ni invitado. Fix alternativo en `renderer_gles.cpp`
  (clavar ColorWrite por canal) es válido pero posterior; primero aislar podando.

### U-06 (media): `lightbeam` push/pop ×15 (siempre)

- Entradas: `manifest/silentpatch.yaml:1509-1642`, 9× `sp_lightbeam_push_state`
  (`0x6e0f60-0x6e0fd5`) + 6× `sp_lightbeam_pop_state` (`0x6e13ea-0x6e1428`),
  sin `setting:`. Log real `:216-230` confirma los 15.
- Código `silentpatch.cpp:2746-2782`: guarda/restaura z-write/z-test/blend/
  shade/cull/alpha-func+ref alrededor del halo (`lightbeam_saved_states`,
  `render_state_get/set :2740-2743`). Vanilla los dejaba sucios; el juego real
  depende del "sucio".
- Original macOS: el backend Metal ya tolera el restore; neutro.
- Android hoy: cada restore es una escritura que el backend GLES debe reflejar;
  un estado no modelado (shade mode, alpha ref) se queda pegado → **ventanas/
  luces que se apagan tras un coche con faros de frente**.
- Síntoma esperado: glitch transitorio ligado a faros de frente, no permanente.
- Falsificador barato: provocar faros de frente de noche; si el glitch aparece
  justo después del haz y se va al cambiar de cámara, es este bloque. Log
  `light beam: render states restored ...` (`:2778`) marca el restore.
- DIFF MÍNIMO (preferido, **solo datos Android**): podar `lightbeam` (15).
  Vuelve el comportamiento vanilla (estados sucios) que Metal ya toleraba y que
  el backend GLES original esperaba. No toca macOS ni invitado.

## 3. Lo que NO podar: el crash conocido y el mínimo de arranque

**`[CRASH] signal 11 en 0x01561793` al quitar todo el manifest = quitar
`collision-data-init`.** Evidencia:

- `manifest/silentpatch.yaml:87-99`: `call_redirect 0x01561793 →
  sp_coldata_malloc_init` + 2× `sp_coldata_new_init` (`0x01564a1c,0x0156debd`),
  grupo `collision-data-init`, notas: "CColModel::AllocateData ... mallocs
  CColData; the flags and the shadow mesh count and pointers are cleared, so
  stencil shadows never read stale data". Log real `:51-53` + `:413`
  (`collision data: new CColData flags and shadow mesh cleared`).
- Código `silentpatch.cpp:88-102` (`coldata_malloc_init`: pone a 0
  `col+0x07, +0x20, +0x24, +0x28, +0x2c`) y `:104-112` (`coldata_new_init`).
  Sin estos ceros, los builders de stencil shadow (`0x70fae0/0x710310`,
  servidos por `ma_toggle_shadow_edge`, `native.yaml:149-154`) leen punteros de
  shadow-mesh basura → SIGSEGV en el primer coche/ped con colisión (≈
  `0x01561793`, dentro del `call_redirect` al thunk). Por eso "quitar todo en
  runtime" crashea y "quitar solo lo visual" no: el crash es **este grupo**, no
  el podado en sí.

Mínimo de arranque a CONSERVAR (boot-critical, sin riesgo visual directo):

- `native.yaml`: `platform-probe`, `display-mode` (5), `cdstream-tso` (3
  markers), `crt-math` (2), `pool-limits` (4), `streaming-memory` (1),
  `alpha-entity-list` (2), `frame-limiter` (1), `joypad-defaults` (2),
  `skip-logos` (1, ya en true), `stencil-shadow-edges` (1, primera pasada),
  `trainer` (2, con early-out `trainer.cpp:211`).
- `silentpatch.yaml`: `collision-data-init` (3) + todo lo que no sea visual
  (crash fixes, heap, timers, audio, scm, cargen, streaming-rc, etc.). Solo se
  podan los 7 grupos visuales de §2.
- `silentpatch.yaml` con `setting:` (11 entradas `:56,200,208,216,2013,2023,
  2060,2070,2078,2086,2094`) + `native.skip_logos` + todo `widescreen*`: ya
  respetan `false` (545 `switched off` en `:345`); no tocar.
- `project2dfx.yaml`: conservar `view-distance` (4), `shadow-distances` (18),
  `detail/object/procedural` SOLO si no se confirma U-04 (segunda bisección);
  `light-pools`/`moving_things_render` son no-op por flag pero inofensivos.

## 4. Manifiesto podado Android-only: lista exacta y diff mínimo

**Respuesta a la pregunta "¿runtime o recompilar invitado?": basta podar en
runtime. NO hace falta recompilar el invitado (`libgta_sa_native.so`).**
Evidencia: el invitado es solo código levantado + imports
(`main.cpp:397-400` `register_all/init_process/resolve_imports`); todos los
parches del manifest se aplican **después, en memoria, en cada arranque**
(`main.cpp:369-396` + `[MANIFEST]` en arranque `:19-265`). "HORNEADO" significa
únicamente "copiado del APK a `files/macandreas/manifest` por `extractAssets`
en cada arranque" (`GameActivity.java:146,156-175`), no compilado dentro del
`.so`. Un directorio manifest distinto pasado con `--manifest` cambia los
parches sin tocar ni el `.so` ni macOS ni el host compilado. Además, para los
grupos con `byte_patch`/`nop` es la única vía legal (`manifest.cpp:532-538`
prohíbe `setting:` en ellos).

Construcción (solo datos, sin código, sin APK rebuild — vía `--es args`):

1. Copiar `manifest/` (6 yaml: `native.yaml`, `silentpatch.yaml`,
   `project2dfx.yaml`, `widescreen.yaml`, `widescreen-hud.yaml`,
   `widescreen-map.yaml`) a un dir Android-only, p. ej.
   `files/macandreas/manifest-android-classic/`. Como `extractAssets`
   sobrescribe `files/macandreas/` en cada arranque, el dir podado debe
   generarse **después** de `extractAssets` (p. ej. en primera corrida con
   `adb shell` + `cp -r`, o empaquetado en el APK en una entrega posterior;
   para el experimento basta `--es args "--manifest @files/macandreas/
   manifest-android-classic"` usando el hook `GameActivity.java:208-215`).
2. En la copia, **eliminar exactamente** estas entradas (39 + 23 segunda
   pasada; conteo `kind:`):
   - Pasada P1 (sombras+luces, 22 entradas): `extra-directionals` 1
     (`silentpatch.yaml:1976-1983`), `shadow-camera-update` 2 (`:1787-1799`),
     `static-shadow-alpha` 1 (`:560-565`), `stored-shadow-alpha` 1
     (`:567-572`), `shadow-rotated-objects` 2 (`:1167-1181`), `moon-phases` 1
     (`:2097-2102`), `lightbeam` 15 (`:1509-1642`), `game-corona-distances` 3
     (`project2dfx.yaml:1-7,40-46,56-63`)... total P1 = 1+2+1+1+2+1+15+3 = 26.
     (Separa `stencil-shadow-pads` 3 a P2 para no confundir stale con contenido.)
   - Pasada P2 (visibilidad, 23 entradas, solo si P1 no basta):
     `stencil-shadow-pads` 3 (`silentpatch.yaml:445-465`),
     `object-distance` 19 menos el `byte_patch 0x5545e2` si `check()` de
     solape preocupa (pero `check()` solo denuncia solape, y el grupo es
     homogéneo — quitar las 19 es válido), `procedural-objects` 2
     (`project2dfx.yaml:451-466`), `detail-distance` 2 (`:289-306`),
     `lod-lights` 9 menos `moving_things_render`/`light-pools` (podar 7:
     `load_object_instance` 3, `load_level_dat` 1,
     `process_lights_for_entity` 1, `moving_things_{update,shutdown,init}` 3 →
     en realidad 8; contar según fichero: `:9-39`=4, `:48-53`=1, `:65-88`=3 =
     8 + `game-corona` ya en P1).
   - NO tocar jamás: `collision-data-init` 3, `pool-limits` 4,
     `streaming-memory` 1, `alpha/streamed-entity-lists` 4, `display-mode` 5,
     `cdstream-tso` 3, `crt-math` 2, `frame-limiter` 1, ni ningún grupo con
     `setting:`.
3. Relanzar con `--es args "--manifest @files/macandreas/
   manifest-android-classic"` (último `--manifest` gana por
   `main.cpp:60-61`). Verificación: el conteo `sa-host: manifest:` debe bajar
   en `lift-time/hooked/redirected` y los `[MANIFEST] ... (grupo-podado)` deben
   desaparecer del logcat, mientras `[MANIFEST] ... (collision-data-init)` y
   `[SP] collision data: ...` SIGUEN (`:51-53`, `:413`) y NO hay `[CRASH]`.

Diff mínimo exacto (datos, no código):

- Antes: `GameActivity.java:196-200` pasa `--manifest
  <files/macandreas/manifest>` (6 yaml completos, 299+58+~20 kinds).
- Después (experimento, sin editar el `.java`): arranque con extra
  `--manifest @files/macandreas/manifest-android-classic` (mismos 6 ficheros
  menos las 26 entradas P1). En entrega: añadir el dir podado al APK y un
  `if (classic) manifest = ...classic` en `startGame()` (`:177-200`) —
  **solo `GameActivity.java`, no toca macOS** (`renderer_metal.mm` intacto),
  no toca `renderer_gles.cpp`, `d3d9.cpp`, `ff.cpp`, ni el invitado.
- Si el podado P1+P2 elimina los glitches, el fix definitivo es ese dir
  podado (o, a elección del dueño, añadir `setting:` bools SOLO a grupos sin
  `byte_patch`/`nop` + `enabled()` en sus natives — pero eso TOCA macOS por ser
  host compartido; el podado de datos NO).

## 5. Controles negativos (instalados pero NO perseguir primero)

- `shadow-distances` 18× (`project2dfx.yaml:105-255`,
  `p2_shadow_distance_push :1476-1479` ×`state().shadow_distance`,
  `p2_static_shadow_intensity :1483`): con `shadow_distance=1` es identidad
  aritmética; el hook corre pero no cambia el valor. Benigno salvo costo.
- `view-distance` 4× (`:257-288`, `update_timecycle/process_camera/sun_scale`):
  con `view=0/draw=1` retornan temprano (`project2dfx.cpp:1505-1558`). Benigno.
- `light-pools`/`moving_things_render` (`:89-104`, `project2dfx.cpp:1377`):
  `if (!st.render||!st.pools) return pc` — no-op con ambos en false.
- `widescreen*` entero + `trainer` + `rotor_fix` callbacks neutros: ya
  gateados o early-out (`manifest_runtime.cpp:68-202` + `trainer.cpp:211` +
  `silentpatch.cpp:3105`); los 545 `switched off` de `:345` lo prueban.
- `pool-limits`/`streaming-memory`/`alpha-lists`: necesarios para boot con las
  distancias P2 (notas `native.yaml:86-126`); quitarlos crashea igual que
  `coldata`. No tocar.

## 6. Las 3 causas más probables de los glitches RESTANTES y cómo distinguirlas con UNA sola corrida

1. **Bloque stencil-shadow U-02** (entidad-vs-clump + arma/jetpack en sombra +
   hash stale + alpha-always + full-matrix). Es el único que cambia *formas* y
   produce *parpadeo* a la vez; los draws 246/249 ya se falsificaron como
   conteo, pero el contenido nunca se podó.
2. **`sp_extra_directionals` U-01** (4→6 luces). Único cambio de nº de luces
   por entidad sin flag; en Adreno cambia variantes/uniforms/ALU por frame con
   tráfico — "ya casi lo tienes / quedan los últimos" encaja con un delta
   pequeño pero global.
3. **Far-clip/coronas U-03 (+ U-04 como amplificador)**. 300/550 m siempre +
   50 k slots + handover roto + `MINDIST=0`/fades reescritos = overdraw y
   pops que en GLES se ven como "cosas sueltas"; `moon-phases` U-05 y
   `lightbeam` U-06 convierten ese overdraw en estados pegados de noche/con
   faros.

**UNA sola corrida discriminante** (sin rebuild, sin tocar hardware, solo
`--es args` + logcat ya existente + 2 capturas en frames 1785-1787/2085-2087
como en `round2-gameplay.log`):

- Arrancar de noche despejada (luna visible), con tráfico, faros de frente
  provocados, Visual FX en Medium, `shadow_distance=1`,
  `distant_lights=false`, con el manifest P1 podado (26 entradas menos) vía
  `--manifest @files/...classic` y logcat completo.
- Árbol de decisión en el MISMO log:
  - Si desaparecen formas mal/parpadeo de sombra pero queda ruido luminoso
    global que baja al pasar FX a Low en caliente → U-02 confirmado como causa
    de sombras, U-01 como causa del resto (P1 ya quitó ambos; el Low/Medium los
    separa sin otra corrida).
  - Si de día todo limpio y de noche con luna vuelve el glitch global aunque
    las sombras ya son correctas → U-05 (`moon phases: ...` en el log marca el
    momento) con U-03 de cómplice.
  - Si el glitch solo aparece tras un coche con faros de frente y se va al
    cambiar de cámara, con `light beam: ... restored` justo antes →
    U-06; si son pops a ~300 m fijos al avanzar despacio → U-04 (pedir P2).
  - Invariante de seguridad: `[SP] collision data: ...` (`:413`) y
    `[MANIFEST] ... (collision-data-init)` (`:51-53`) DEBEN seguir; si hay
    `[CRASH] signal 11 en 0x01561793`, el podado tocó `collision-data-init` o
    `pool-limits` — revertir a la lista exacta del §4.
