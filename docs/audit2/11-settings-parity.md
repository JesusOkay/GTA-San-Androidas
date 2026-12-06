# 11 — Paridad de settings Android ↔ macOS: qué es vainilla 2004 y qué enmascara glitches por culling

- Fecha (UTC): 2026-12-05. Rol: subagente de investigación (solo lectura).
- Repo: `/home/jesus/.src/MacAndreas` (port Android ARM64 SIN COMMIT; nada del port está en commit).
- Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, GLES 3.2.
- Backend bueno-conocido: `host/src/gfx/renderer_metal.mm` (macOS/Metal). Backend nuevo: `host/src/gfx/renderer_gles.cpp`.
- Tarea asignada: `docs/audit/20-diff-review.md` F1 + `docs/audit/16-roadmap-original.md` I-01 — Android renderiza menos mundo (`shadow_distance=1` vs `4`, `view_distance=0` vs `500`, `draw/detail=1` vs `1.5`) y `CLASSIC_DEFAULTS` deja 10 claves sin fijar. Decidir qué valores corresponden al aspecto clásico 2004 (vainilla) y cuáles enmascaran glitches por culling; dar la lista exacta de `--set` a corregir y el diff mínimo en `GameActivity.java`.
- Restricciones respetadas: NO se editó ningún archivo existente. No se ejecutó `adb`, no se reinició la app, no se reconstruyó el APK, no se instaló nada, no se delegó. Solo lectura (`read`, `grep`, `git status` con `timeout`, `shell` con `timeout`). Solo se crea este archivo.
- Documentos previos asumidos, NO repetidos: `docs/shadow-glitch.md` (H1–H5), `docs/d3d9-shared-audit.md` (H-A/H-B/H-C falsificadas), `docs/gles-vs-metal.md` (D-01–D-23), `docs/audit/01..20-*.md` (incl. F1 ya diagnosticado en `20-diff-review.md:53-110` e I-01 en `16-roadmap-original.md:111-122`). Este informe NO re-analiza sombras/stencil/anillos; solo cierra el sub-problema settings: inventario exacto, vainilla-vs-paridad por clave, `--set` a corregir y diff mínimo.

## Evidencia usada (lectura permitida)

- `mods/settings.yaml:1-288` (esquema: 36 claves, tipos y defaults).
- `android/app/src/main/java/org/macandreas/android/GameActivity.java:60-86` (`CLASSIC_DEFAULTS`), `:188-195` (duplicado `frame_limit`), `:196-215` (precedencia `--settings` + `--es args`).
- `/tmp/opencode/round2-gameplay.log` (partida real, 8763 líneas): línea `MA_GAME status=STARTING args=...` (cita §S-01), `72` líneas `[MANIFEST] ... [off]`, `[SP] frame limiter: 0 fps (silentpatch.frame_limit = 30, menu limiter off)`, `[P2] LOD lights: 21004 lamps registered (...)` con `distant_lights=false`, `[WINDOW] surface attached 2313x1080` vs `[D3D9] swap chain 1920x1080` vs `[GLES] presenting to 2313x1080`.
- `host/src/mod_settings.cpp:22-49` (precedencia `schema < file < --set`, en orden), `host/src/manifest_runtime.cpp:17-29` (solo `boolean` puede gatear una entrada) y `:192-197` (`byte_patch`/`nop` se aplican siempre, ignoran `setting`), `:211-215` (`refresh_operand_slots` restaura el original cuando `fn==nullptr`).
- `host/src/native/project2dfx.cpp:87,101-103` (constantes), `:203-206` (defaults internos), `:293-307` (`read_settings`), `:781` (`pool_range = 40×shadow`), `:1476-1479` (`p2_shadow_distance_push`), `:911-921` (`moving_things_update` solo registra coronas si `st.render`), `:881` (`radius_multiplier` solo en la ruta de registro).
- `host/src/native/silentpatch.cpp:1117-1126` (`configured_frame_limit`), `:1145-1152` (log del limiter), `:1260-1268` (`is_metric`, lee `silentpatch.units`), `:1230-1258` (`locale_uses_metric`: Android lee `persist.sys.locale`, macOS `CFLocale`).
- `host/src/native/widescreen.cpp:97-109` (`fov_factor`, `gameplay_fov`), `:129-138` (`border_mode`), `:338-367` (lectores `hud_width/height`, `radar_*`, `subtitles_scale`), `host/src/native/widescreen_hud.cpp:116-132` (`aspect_setting`, `hud_offset`).
- `manifest/widescreen.yaml:1-22`, `manifest/widescreen-hud.yaml:19-24` (gating por `widescreen.aspect_fov` / `widescreen.hud`), `manifest/silentpatch.yaml:43-48` (`sp_is_metric` es `func_replace` SIN `setting`: siempre activo), `manifest/project2dfx.yaml:1-80` (sin `setting:` en las entradas vistas: hooks siempre aplicados).
- `docs/audit/20-diff-review.md:53-110` (F1), `docs/audit/16-roadmap-original.md:111-122` (I-01) como punto de partida citado, no re-analizado.

## Inventario exacto: 36 claves del esquema vs 26 fijadas en Android

El esquema (`mods/settings.yaml`) tiene 36 claves. `GameActivity.java:60-86` fija 25 valores + `startGame()` (`:188-195`) añade `frame_limit=60` (duplicado, ver S-02) y `native.skip_logos=true`. Resultado: **26 claves fijadas, 10 sin fijar**. Las 10 (tipos `number`/`choice`, ninguna `boolean`) son:

| # | Clave sin fijar | Tipo / default esquema | Estado hoy en Android | ¿Viva o inerte? |
|---|---|---|---|---|
| 1 | `silentpatch.units` | `choice`, `locale` | hereda `locale` | **VIVA y no-determinista** (S-03) |
| 2 | `widescreen.fov_factor` | `number`, `1.0` | hereda `1.0` | Inerte con `aspect_fov=false` (S-04) |
| 3 | `widescreen.hud_aspect` | `choice`, `auto` | hereda `auto` | Inerte con `hud=false` (S-04) |
| 4 | `widescreen.menu_aspect` | `choice`, `16:9` | hereda `16:9` | Inerte con `hud=false` (S-04) |
| 5 | `widescreen.hud_width` | `number`, `0.8` | hereda `0.8` | Inerte con `hud=false` (S-04) |
| 6 | `widescreen.hud_height` | `number`, `0.8` | hereda `0.8` | Inerte con `hud=false` (S-04) |
| 7 | `widescreen.radar_width` | `number`, `85.5` | hereda `85.5` | Inerte con `hud=false` (S-04) |
| 8 | `widescreen.radar_height` | `number`, `78.0` | hereda `78.0` | Inerte con `hud=false` (S-04) |
| 9 | `widescreen.subtitles_scale` | `number`, `1.0` | hereda `1.0` | Inerte con `hud=false` (S-04) |
| 10 | `project2dfx.distant_light_size` | `number`, `1.0` | hereda `1.0` | Inerte con `distant_lights=false` (S-05) |

Punto clave (favorable, hay que decirlo): al NO estar fijadas, las 10 heredan el default del esquema (`mod_settings.cpp:31-37`: si el fichero `--settings` no existe o no las trae, `g_values` conserva el default del esquema; los `--set` solo pisan lo que nombran, `:39-47`). Es decir, **9 de las 10 ya están en paridad macOS por omisión** y la omisión es inofensiva mientras sus interruptores maestros sigan en `off`. El problema real no son las 10, sino las 8+4 que SÍ se fijaron a valores recortados (S-01) más `units` (S-03). Fijar las 10 explícitamente solo aporta determinismo y blindaje ante un futuro `--es args` que re-encienda un maestro (precedencia: `--es args` van últimos y ganan, `GameActivity.java:208-215`).

## S-01 (confianza ALTA): el mundo recortado no es vainilla ni es paridad — es un tercer estado que esconde H1/F4 por culling

- **Original vainilla 2004 (PC 1.0 US):** sin Project2DFX ni Widescreen ni SilentPatch. El juego empuja `40.0` sin multiplicador (equivale a `shadow_distance=1` SOLO en escala), far-clip del juego sin extensión (`view 0` equivalente), LODs sin multiplicador (`draw/detail 1.0`), sin tráfico/coronas distantes, HUD estirado 4:3, radar vainilla `94×76` (`mods/settings.yaml:182,190` lo documenta: "vanilla 94/76"), FOV 4:3 estirado.
- **macOS (referencia validada, defaults del esquema):** `shadow_distance=4.0` (`settings.yaml:236-244`), `view_distance=500` (`:246-254`, máx. sin limit adjuster, `project2dfx.cpp:101`), `draw/detail=1.5` (`:256-274`, máx. sin limit adjuster, `project2dfx.cpp:102-103`), `distant_traffic=vehicles` (`:276-282`), `distant_lights/pools/searchlights=true` (`:205-234`), `aspect_fov/hud/fullscreen_map=true` (`:93-98,:125-130,:148-153`). La mecánica: 8 `mid_hook p2_shadow_distance_push` (`manifest`, verificados en log round2: 8 líneas `-> p2_shadow_distance_push (shadow-distances)`) multiplican el `push 40.0` por `st.shadow_distance` (`project2dfx.cpp:1476-1479`), de modo que `pool_range = 40×st.shadow_distance` (`:781`): 40 m con `=1`, 160 m con `=4.0`.
- **Android hoy:** `CLASSIC_DEFAULTS` (`GameActivity.java:77-84`) fija `distant_lights=false`, `distant_light_shadows=false`, `searchlights=false`, `shadow_distance=1`, `view_distance=0`, `draw_distance=1`, `detail_distance=1`, `distant_traffic=off`, más `aspect_fov=false`, `hud=false`, `fullscreen_map=false` (`:72-76`). Evidencia en la corrida real: `STARTING args=... --set project2dfx.shadow_distance=1 --set project2dfx.view_distance=0 --set project2dfx.draw_distance=1 --set project2dfx.detail_distance=1 --set project2dfx.distant_traffic=off ...` (`round2-gameplay.log`).
- **Por qué no es vainilla:** los ganchos del manifest SIGUEN HORNEADOS. `manifest/project2dfx.yaml:1-80` no usa `setting:` (runtime incondicional); `manifest_runtime.cpp:192-197` aplica `byte_patch`/`nop` siempre (p. ej. corona de semáforo a 550 m, `project2dfx.yaml:1-7`); los `mid_hook`/`func_replace` con `setting` apagado no se registran pero tampoco se loguean (`manifest_runtime.cpp:108-122,68-82`: el `[off]` solo se imprime para `call_redirect`/`vtable_redirect`/`imm_redirect`). El conteo de `72` `[off]` del log subestima los desactivados reales. Y aunque `distant_lights=false`, el registro de lámparas en carga SIGUE ocurriendo: `[P2] LOD lights: 21004 lamps registered (9546 traffic lights, ...)` con el flag en `false` (solo el dibujado de coronas se salta, `project2dfx.cpp:918-921`). Es decir: coste CPU de carga + hooks activos, pero sin el dibujado que macOS valida. Ni vainilla (vainilla no tiene hooks) ni paridad (paridad dibuja todo).
- **Síntoma esperado:** sombras que solo llegan a ~40 m en vez de ~160 m (H1/F4 enmascarado: a 40 m el z-fighting de `D24` apenas se nota, ver `20-diff-review.md:210-233`); far-clip sin extender (`view 0` → niebla/far del juego) y LODs antes (`draw/detail 1` → `normal_cap = 300×detail`, `project2dfx.cpp:306`, y multiplicadores en `:1550-1551,:1564,:1591`). "Cosas sueltas" y sombras lejanas que "desaparecen": en buena parte NO se dibujan (culling), no es que se dibujen mal. Cualquier comparativa fps/glitches macOS↔Android con estos valores es inválida (escenas distintas).
- **Falsificador barato (sin rebuild, UNA sola corrida, ver §Cierre):** arrancar con `--es args` que restaure paridad (los `--es args` van últimos y ganan, `GameActivity.java:210-215`) y comparar la MISMA escena pineada:
  `--es args "--set project2dfx.shadow_distance=4.0 --set project2dfx.view_distance=500 --set project2dfx.draw_distance=1.5 --set project2dfx.detail_distance=1.5 --set project2dfx.distant_traffic=vehicles --set project2dfx.distant_lights=true --set project2dfx.distant_light_shadows=true --set project2dfx.searchlights=true"`.
  Si los glitches "vuelven" a `4.0` y se calman a `1`, S-01 confirmado como enmascaramiento (ya anticipado en `20-diff-review.md:80-83`, aquí se concreta el comando con las 3 flags bool que faltaban).
- **Diff mínimo (solo `android/`, macOS intacto por construcción — `android/` no se compila en macOS):**
  archivo `android/app/src/main/java/org/macandreas/android/GameActivity.java`, `CLASSIC_DEFAULTS` (`:77-84`). Antes:
  ```java
  "--set", "project2dfx.distant_lights=false",
  "--set", "project2dfx.distant_light_shadows=false",
  "--set", "project2dfx.searchlights=false",
  "--set", "project2dfx.shadow_distance=1",
  "--set", "project2dfx.view_distance=0",
  "--set", "project2dfx.draw_distance=1",
  "--set", "project2dfx.detail_distance=1",
  "--set", "project2dfx.distant_traffic=off",
  ```
  Después (paridad con el esquema que usa macOS):
  ```java
  "--set", "project2dfx.distant_lights=true",
  "--set", "project2dfx.distant_light_shadows=true",
  "--set", "project2dfx.searchlights=true",
  "--set", "project2dfx.shadow_distance=4.0",
  "--set", "project2dfx.view_distance=500",
  "--set", "project2dfx.draw_distance=1.5",
  "--set", "project2dfx.detail_distance=1.5",
  "--set", "project2dfx.distant_traffic=vehicles",
  ```
  (Alternativa si se quiere el modo diagnóstico sin tocar defaults: dejar `CLASSIC_DEFAULTS` y pedir paridad por `--es args`; el diff permanente es el de arriba.) Riesgo macOS: **ninguno**. Riesgo Android: vuelve el rango completo (más draws; H1/F4 pueden reaparecer: es lo que se quiere para diagnosticar de verdad). Re-medid `[GLES] fps` tras el cambio.

## S-02 (confianza ALTA): `frame_limit` duplicado y auto-contradictorio — gana `30`, que casualmente ES el default del esquema

- **Original/macOS:** `silentpatch.frame_limit` default `30` (`settings.yaml:85-91`); la ruta M9 valida pacing 33.33/16.67 ms (vía `16-roadmap-original.md:111`). El limiter solo pisa cuando el juego pide limitar: `frame_pacing` (`silentpatch.cpp:1128-1170`) calcula `limited = prefs_limit || forced || audio-check`; si no hay `limited`, `fps=0` (sin espera). El log lo confirma: `[SP] frame limiter: 0 fps (silentpatch.frame_limit = 30, menu limiter off)` — con `=30` configurado, el fps efectivo en ese punto es `0` (uncapped) porque el menú no pide limitar.
- **Android hoy:** `GameActivity.java:189-190` añade `--set silentpatch.frame_limit=60` con comentario "SilentPatch's 60 fps pacing", y `CLASSIC_DEFAULTS` (`:71`) añade después `--set silentpatch.frame_limit=30`. Precedencia (`mod_settings.cpp:39-47`, en orden): **gana el último = `30`**, que coincide con el default del esquema. Evidencia: la línea `STARTING args=` del log trae `... --set silentpatch.frame_limit=60 ... --set silentpatch.frame_limit=30 ...` en ese orden.
- **Síntoma esperado:** NINGÚN cambio de fps efectivo frente a macOS por este duplicado (ambos acaban en 30 cuando el limiter aplica, 0 cuando no). El daño es diagnóstico: el comentario miente (promete 60, entrega 30) y el parpadeo por conteo (jitter vs flicker según pacing) se atribuye al renderer cuando lo decide el limiter + `prefs_limit`. No enmascara geometría; contamina lecturas de pacing.
- **Falsificador barato:** `grep "frame limiter" logcat` (`silentpatch.cpp:1151-1152`): con `--es args "--set silentpatch.frame_limit=60"` vs `30` en la misma escena con limiter del menú ON; si el ritmo del parpadeo cambia pero las formas no, es pacing, no geometría.
- **Diff mínimo (solo `GameActivity.java:187-192`, función `startGame`):** borrar las dos líneas del `60` y corregir el comentario. Antes:
  ```java
  // Defaults for the Android build: straight to the game's own loading
  // screen (no logo/title movies) and SilentPatch's 60 fps pacing.
  args.add("--skip-intro");
  args.add("--set");
  args.add("silentpatch.frame_limit=60");
  args.add("--set");
  args.add("native.skip_logos=true");
  ```
  Después:
  ```java
  // Defaults for the Android build: straight to the game's own loading
  // screen (no logo/title movies). Frame pacing follows the settings
  // schema default (silentpatch.frame_limit=30, pinned in CLASSIC_DEFAULTS).
  args.add("--skip-intro");
  args.add("--set");
  args.add("native.skip_logos=true");
  ```
  Riesgo macOS: **ninguno**.

## S-03 (confianza ALTA): `silentpatch.units` sin fijar es la única de las 10 que está VIVA — y es no-determinista entre Mac y Vivo

- **Original/macOS/vainilla:** vainilla usa el idioma del menú (`manifest/silentpatch.yaml:43-48`, nota: "instead of the menu language"); SilentPatch+MacAndreas usan la región del Mac (`kCFLocaleUsesMetricSystem`), forzable con `units=metric/imperial` (`settings.yaml:8-14`, default `locale`). El nativo es `sp_is_metric`, `func_replace` **SIN `setting`** (`silentpatch.yaml:43-48` no tiene línea `setting:`) → siempre registrado (en el log aparece `func_replace 0x0056d220 -> sp_is_metric (locale-units)` SIN `[off]`); lee la choice en runtime (`silentpatch.cpp:1260-1268`, log `[SP] units: ...` en `:1265`).
- **Android hoy:** `units` no está en `CLASSIC_DEFAULTS` → hereda `locale`. Pero `locale` significa cosas distintas por plataforma: macOS `CFLocaleCopyCurrent` (`silentpatch.cpp:1245-1257`) vs Android `persist.sys.locale/ro.product.locale` con regla US/LR/MM (`:1230-1243`). Un Mac en región EE. UU. da imperial; el Vivo (según su locale) puede dar métrico. El juego muestra distancias/velocidades distintas y, peor, dos corridas "idénticas" en dispositivos distintos no son comparables.
- **Síntoma esperado:** HUD de distancias/velocidad inconsistente entre macOS y Android; cero relación con sombras/parpadeo (no es causa de glitches, es causa de comparativas inválidas). Se incluye porque el encargo pide clasificar las 10, y esta es la única con efecto observable en tiempo de ejecución.
- **Falsificador barato:** `grep "\[SP\] units" logcat` en macOS vs Vivo (`silentpatch.cpp:1265`). Si difieren (`metric` vs `imperial`), S-03 confirmado en 10 segundos.
- **Diff mínimo (solo `GameActivity.java:60-86`):** añadir UNA línea (determinismo; valor recomendado `metric`, el que usa la mayoría de probadores; `imperial` valdría igual siempre que se documente):
  ```java
  "--set", "silentpatch.units=metric",
  ```
  (posición: junto al resto de `silentpatch.*`, p. ej. antes de `frame_limit=30`). Riesgo macOS: **ninguno**. Nota: ni `metric` ni `locale` son "vainilla 2004" (vainilla = idioma del menú); si algún día se quiere vainilla exacta habría que reintroducir la rama por idioma, hoy inexistente — no se recomienda.

## S-04 (confianza MEDIA-ALTA): las 8 numéricas de widescreen están inertes con los maestros en `off` — fijarlas a schema es determinismo, fijarlas a "vainilla" sería un error

- **Original/macOS:** con `aspect_fov=true` + `hud=true`, el FOV es Hor+ (`widescreen.cpp:97-109`: `gameplay_fov = ... × fov_factor`, default `1.0` = neutro) y el HUD/menú usan `hud_aspect=auto`, `menu_aspect=16:9`, `hud 0.8/0.8`, `radar 85.5/78.0`, `subtitles 1.0` (`settings.yaml:132-203`). La referencia M8 mide Hor+ 0.39–0.42% vs 44–61% con `aspect_fov=false` (vía `16-roadmap-original.md:111-115`).
- **Vainilla 2004 real:** NO tiene ninguno de estos números. Es 4:3 estirado (equivale a `aspect_fov=false` + `hud=false`, que Android ya fija), radar `94×76` (no `85.5×78.0`), sin `fov_factor`, sin constraints de aspecto. Ojo: fijar `radar_width=94` hoy NO restauraría el radar vainilla, porque con `hud=false` los `operand_slot` de `widescreen-hud.yaml:19-45` quedan con `fn=nullptr` y `refresh_operand_slots` (`manifest_runtime.cpp:211-215`) escribe el ORIGINAL del juego en cada slot — el número del settings ni se lee (los lectores `radar_width_setting()` etc., `widescreen.cpp:344-367`, solo se llaman desde SlotFns que nunca se registran). Lo mismo para `fov_factor` (solo se lee en `gameplay_fov`, `widescreen.cpp:102-109`, llamado desde `set_fov`, que es `func_replace` gateado por `aspect_fov`, `widescreen.yaml:9-15`) y para `hud_aspect/menu_aspect` (solo vía `aspect_setting`, `widescreen_hud.cpp:116-123`, desde rutas HUD gateadas por `hud`). Y ninguna de estas 8 claves PUEDE gatear un parche aunque se quisiera: `manifest_runtime.cpp:17-29` exige `type == boolean` para `setting`, y las 8 son `number`/`choice`.
- **Android hoy:** las 8 heredan el default del esquema = paridad macOS latente. Son inofensivas HOY, pero frágiles: si alguien re-enciende `hud`/`aspect_fov` por `--es args` para diagnosticar, los números que entran en juego son los del esquema (modernos tuned, NO vainilla). Eso es correcto para comparar contra macOS, pero hay que saberlo.
- **Síntoma esperado si se tocan mal:** poner `radar_width=94` (vainilla) con `hud=false` no cambia NADA (inerte) y confunde ("puse vainilla y sigue igual"); ponerlo con `hud=true` rompe la referencia M8 (HUD 68/127 px a todo ratio). **Recomendación: NO imitar vainilla aquí; pinnear los defaults del esquema** para que el día que se re-encienda `hud` la comparativa sea válida.
- **Falsificador barato (sin rebuild):** `--es args "--set widescreen.aspect_fov=true --set widescreen.hud=true"` en vista pineada (`README --pin-camera`): si las "formas incorrectas" globales colapsan hacia macOS sin tocar stencil (predicción de I-01), la geometría divergente era S-04/maestros, no el renderer.
- **Diff mínimo (solo `GameActivity.java:60-86`, añadir 8 líneas tras `hud=false`):**
  ```java
  "--set", "widescreen.fov_factor=1.0",
  "--set", "widescreen.hud_aspect=auto",
  "--set", "widescreen.menu_aspect=16:9",
  "--set", "widescreen.hud_width=0.8",
  "--set", "widescreen.hud_height=0.8",
  "--set", "widescreen.radar_width=85.5",
  "--set", "widescreen.radar_height=78.0",
  "--set", "widescreen.subtitles_scale=1.0",
  ```
  Riesgo macOS: **ninguno** (idéntico a sus defaults; y si un futuro `mod-settings.yaml` trajera otros valores, estos `--set` los pisan igual que hoy pisan el resto).

## S-05 (confianza MEDIA): `distant_light_size` sin fijar, inerte con `distant_lights=false` — pinnear `1.0`, el coste CPU de registro persiste igual

- **Original/macOS:** `distant_light_size=1.0` (`settings.yaml:212-220`); `read_settings` (`project2dfx.cpp:300-301`) calcula `radius_multiplier = 0.5 × clamp(size, 0.25, 4.0)` y se usa en `distant_size = radius × lamp.size × st.radius_multiplier` (`:881`) dentro de la ruta de registro de coronas.
- **Android hoy:** hereda `1.0` = paridad. Inerte porque `moving_things_update` (`:911-921`) solo llama a `register_lod_lights` si `st.render` (`distant_lights=true`); con `false` el multiplicador nunca se usa. PERO el registro de lámparas en carga es incondicional (hooks `p2_load_object_instance` / `p2_load_level_dat` sin `setting`): el log con `distant_lights=false` muestra `21004 lamps registered`. El `off` ahorra draws GPU, no trabajo de carga.
- **Falsificador barato:** `grep "LOD lights" logcat` con `distant_lights=false` vs `true`: el conteo de lámparas es idéntico; solo cambia `distant coronas registered` (`project2dfx.cpp:920`) y los draws. Ya visible en `round2-gameplay.log` sin hardware nuevo.
- **Diff mínimo (solo `GameActivity.java`, 1 línea):**
  ```java
  "--set", "project2dfx.distant_light_size=1.0",
  ```
  Riesgo macOS: **ninguno**.

## S-06 (confianza MEDIA, contexto necesario): "mods off" no existe a nivel binario — `byte_patch`/`nop` ignoran `setting`

- `manifest_runtime.cpp:192-197`: `byte_patch`/`nop` se memcpy SIEMPRE (`++stats.lift_time`), sin consultar `*on`. Todo `manifest/project2dfx.yaml` (p. ej. `:1-7` corona de semáforo 550 m, `:40-46` test de reflexión) y los `byte_patch` de `silentpatch.yaml` (`:66-86` mirrors, heap, props) están horneados en `libgta_sa_native.so` aunque `CLASSIC_DEFAULTS` apague sus grupos. Además, `mid_hook`/`func_replace` apagados NO se loguean (`manifest_runtime.cpp:108-122,68-82`), así que los `72 [off]` del log son solo `call_redirect`/`vtable`/`imm` — el apagado real es mayor pero invisible. Esto es I-01 (`16-roadmap-original.md:111-114`), se cita para que el coordinador NO pida "vainilla pura por settings": es imposible sin reconstruir la libreta nativa con otro manifest. Para cazar glitches de renderer, la receta es paridad de RANGOS (S-01) + maestros ON por `--es args`, no "apagar más".

## Tabla de decisión: vainilla 2004 vs paridad macOS vs Android hoy

| Clave | Vainilla 2004 real | Paridad macOS (schema) | Android hoy | Veredicto para cazar glitches |
|---|---|---|---|---|
| `p2dfx.shadow_distance` | `1` en escala pero SIN hooks (no comparable) | `4.0` | `1` | **`4.0`** (S-01); `1` enmascara H1/F4 |
| `p2dfx.view_distance` | `0` (far del juego) | `500` | `0` | **`500`** (S-01) |
| `p2dfx.draw_distance` | `1.0` | `1.5` | `1` | **`1.5`** (S-01) |
| `p2dfx.detail_distance` | `1.0` | `1.5` | `1` | **`1.5`** (S-01) |
| `p2dfx.distant_traffic` | `off` (no existía) | `vehicles` | `off` | **`vehicles`** (S-01) |
| `p2dfx.distant_lights/pools/searchlights` | `off` | `true` | `false` | **`true`** (S-01) |
| `p2dfx.distant_light_size` | n/a | `1.0` | `(1.0)` heredado | pin **`1.0`** (S-05) |
| `widescreen.aspect_fov/hud/fullscreen_map` | `false` (stretch) | `true` | `false` | **`true`** para comparar con macOS; `false` solo si se busca stretch vainilla a propósito |
| `widescreen.fov_factor` | n/a (`1.0` neutro) | `1.0` | `(1.0)` | pin **`1.0`** (S-04) |
| `widescreen.hud_aspect/menu_aspect/hud_w/hud_h/radar_*/subtitles` | stretch / radar `94×76` (NO son estos números) | `auto/16:9/0.8/0.8/85.5/78.0/1.0` | heredados | pin **schema** (S-04); NO poner valores "vainilla" |
| `silentpatch.units` | idioma del menú (hoy imposible) | `locale` | `(locale)` | pin **`metric`** (S-03, determinismo) |
| `silentpatch.frame_limit` | limiter vainilla 30 + busy-wait (hoy imposible) | `30` | `30` efectivo (duplicado `60`) | quitar el `60` muerto (S-02) |
| Resto `silentpatch.*` (`script_fixes`, `rotor_fix`, `sun_size_hack`, ...) | ON en PC 1.0 + SilentPatch default | `true/false` según schema | `false` (apagados) | Fuera del alcance de este informe (I-01 los cubre); para geometría HUD/FOV no cambian nada |

## Lista exacta de `--set` a corregir (resumen ejecutable)

Quitar (1 bloque muerto): `silentpatch.frame_limit=60` (`GameActivity.java:189-190` + comentario).
Cambiar (8 valores, `CLASSIC_DEFAULTS`): `distant_lights false→true`, `distant_light_shadows false→true`, `searchlights false→true`, `shadow_distance 1→4.0`, `view_distance 0→500`, `draw_distance 1→1.5`, `detail_distance 1→1.5`, `distant_traffic off→vehicles`.
Añadir (10 pines de determinismo): `silentpatch.units=metric`, `widescreen.fov_factor=1.0`, `widescreen.hud_aspect=auto`, `widescreen.menu_aspect=16:9`, `widescreen.hud_width=0.8`, `widescreen.hud_height=0.8`, `widescreen.radar_width=85.5`, `widescreen.radar_height=78.0`, `widescreen.subtitles_scale=1.0`, `project2dfx.distant_light_size=1.0`.
Decisión consciente NO incluida: `aspect_fov/hud/fullscreen_map → true` (I-01 lo pide para geometría; si el coordinador quiere primero aislar sombras/pools sin cambiar geometría, que lo haga por `--es args` en vez de en el default, y viceversa).

Diff mínimo completo en `GameActivity.java` (antes `:60-86` + `:187-192`; después: el bloque `CLASSIC_DEFAULTS` con los 8 cambios + 10 pines, y `startGame` sin el `60`): ver S-01/S-02/S-03/S-04/S-05. Ningún cambio toca `macOS` (`renderer_metal.mm`, `d3d9.cpp`, `ff.*`, `manifests/`, `mods/`, `tests/`, `docs/*.md` existentes): el archivo es solo-Android.

## Cierre: las 3 causas más probables (dominio settings) y cómo distinguirlas con UNA sola corrida

1. **Enmascaramiento por `shadow_distance=1` (S-01).** El parpadeo/deformación de sombras vive en el rango 40–160 m (H1/F4, `pool_range = 40×shadow`, `project2dfx.cpp:781` + 8 `p2_shadow_distance_push`). A `1` el volumen z-fail apenas falla y "ya casi está"; a `4.0` vuelve. Es la candidata nº 1 para "sombras que parpadean".
2. **Mundo ausente por `view/draw/detail/traffic` recortados (S-01).** Las "cosas sueltas" pueden ser LODs/vegetación/tráfico/coronas que la referencia macOS dibuja y Android ni emite (`normal_cap = 300×detail`, handover de coronas a 300/550 m). Estable (no parpadea), pero se reporta en el mismo saco que los glitches.
3. **Geometría divergente por maestros `aspect_fov/hud=false` (I-01/S-04), no por el renderer.** Con depth/stencil perfectos y 0 `shader failed`, las "formas incorrectas" estables en toda la imagen son el stretch 4:3 (44–61% medido en M8) más HUD/menú sin corregir. No parpadea por sí solo; contamina cualquier A/B.

**UNA sola corrida para distinguirlas** (sin rebuild, sin `adb` más allá de `am start --es args` + `logcat -s MacAndreas`):
`--es args` = los 8 `--set` de paridad de S-01 + `--set widescreen.aspect_fov=true --set widescreen.hud=true --set silentpatch.units=metric` + vista pineada (`--pin-camera`) + `--capture-frames` en frames 1785-1787 y 2085-2087 (los de las 6 capturas de `round2-gameplay.log`, para comparar contra lo ya capturado). Leer en orden:
- (a) si a `shadow 4.0` el parpadeo vuelve y a `1` se calma → causa 1 (culling de H1/F4), el renderer sigue bajo sospecha solo en rango largo;
- (b) si con (a) en `4.0` aparecen objetos/luces nuevos pero estables donde antes había "cosas sueltas"/huecos → causa 2 (mundo ausente, no corrupción);
- (c) si al añadir `aspect_fov/hud=true` la geometría colapsa hacia las capturas macOS sin cambiar el parpadeo → causa 3 (stretch, independiente del flicker).
Si tras (a)+(b)+(c) el parpadeo de sombras PERSISTE con la misma firma a `1` y a `4.0`, settings queda exonerado y el residuo es renderer/driver (candidatos ya apuntados por otros informes: contenido inicial indefinido F3 y sobrescritura de anillo tras fence-timeout F8 en `20-diff-review.md:157-233,305-327`).

## Verificado-equivalente (no reabrir)

- Precedencia `schema < file < CLASSIC --set < --es args` (`mod_settings.cpp:22-49`, `GameActivity.java:196-215`): un `mod-settings.yaml` rancio NO pisa los defaults; los `--es args` siempre ganan (base del falsificador).
- `frame_limit=30` efectivo = default del esquema; el duplicado `60` es código muerto con comentario erróneo (S-02), no divergencia de fps.
- 9 de las 10 claves sin fijar ya están en paridad por omisión; la décima (`units`) se pinnea por determinismo (S-03).
- Superficie `2313x1080` vs swapchain `1920x1080` (I-02) visible en el mismo log: se cita como confusor conocido, fuera del alcance de este informe.
