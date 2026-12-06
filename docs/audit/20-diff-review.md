# Revisión independiente del diff actual del port Android (GLES)

Fecha: 2026-12-05. Rol: subagente de investigación (revisión del diff).
Repo: `/home/jesus/.src/MacAndreas` (port a Android ARM64; todo el trabajo SIN COMMIT).
Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, GLES 3.2.
Backend conocido-bueno: `host/src/gfx/renderer_metal.mm` (macOS/Metal).
Backend nuevo: `host/src/gfx/renderer_gles.cpp` (nuevo, sin seguimiento, 1707 líneas).
Capa compartida: `host/src/gfx/d3d9.cpp`, `ff.cpp`/`ff.hpp`, `sm.hpp`/`sm_msl.cpp`.

Restricciones respetadas: NO se ha editado ningún archivo existente. No se ha
ejecutado `adb`, no se ha reiniciado la app, no se ha reconstruido el APK, no se
ha instalado nada. Solo lectura: `git status/diff` (con `timeout`), `grep/sed`,
`ctest -N` (0 tests sin preset; los 24 tests citados en informes previos requieren
el preset `linux-dev`, no disponible en este entorno). Solo se crea este archivo.
No se ha delegado a otros agentes.

Documentos previos asumidos (NO se repiten): `docs/shadow-glitch.md` (H1–H5),
`docs/gles-vs-metal.md` (D-01…D-23; D-18 y D-21/D-22/D-02 ya integrados),
`docs/d3d9-shared-audit.md` (H-A/H-B/H-C falsificadas con logs: 249 draws
DECR/cull=2 y 246 INCR/cull=3, 0 `shader failed` / `framebuffer incomplete`).
Este informe SOLO evalúa los cambios ya aplicados y defectos NUEVOS que esos
informes no cubren: ¿qué cambió, es correcto, qué regresión/rendimiento/riesgo
introduce?

## Estado del diff verificado (base de esta revisión)

`git status --short`: 37 archivos modificados + ~30 nuevos sin seguimiento
(`android/`, `host/src/gfx/renderer_gles.cpp`, `docs/*.md`, `host/src/gfx/bc_decode.*`,
`host/src/platform/*android*`, tests nuevos). Nada del port está en commit.

Cambios ya aplicados y verificados en el código actual (el "qué" de esta revisión):

1. Mods desactivados por defecto: `android/.../GameActivity.java:60-86`
   (`CLASSIC_DEFAULTS`) + `GameActivity.java:188-195` (orden de args).
2. `GL_DITHER` off: `renderer_gles.cpp:398-400` (`glDisable(GL_DITHER)`).
3. Profundidad revertida a `GL_DEPTH24_STENCIL8`:
   `renderer_gles.cpp:444-445` (D32F descartado).
4. Cero-inicialización de niveles: `renderer_gles.cpp:402-403`
   (`glClearTexImageEXT` por `eglGetProcAddress`) + `renderer_gles.cpp:454-459`
   (bucle por nivel tras `glTexStorage2D`).
5. `write_mask` tras pools: `renderer_gles.cpp:791-799` (`glColorMask(ALL)` en
   `:798` antes de `state_ = State{...}` en `:799`). Es la opción A de D-18.
6. `MIRRORONCE` sin extensión → `CLAMP_TO_EDGE`:
   `renderer_gles.cpp:382` (`mirror_once_`) + `:1321`.
7. Capa compartida con ramas GLES: `ff.cpp:733,848` (`Lang`), `ff.hpp:267-272`
   (`GlslSources`), `sm.hpp:207-210` (`enum Lang`), `sm_msl.cpp:39,53,111`
   (ramas `glsl_`), `d3d9.cpp:2935` (`create_platform`),
   `renderer_metal.mm:1471` (`create_platform` → `create_metal`),
   `renderer.hpp:155`, `main.cpp:278-283` (`ma_host_main` para biblioteca).

---

## F1 (confianza ALTA): los defaults de Android ya no son los de macOS — comparación inválida y "arreglo" por culling

- Metal/macOS: usa los defaults del esquema. `mods/settings.yaml:85-89`
  (`silentpatch.frame_limit` default `30`), `:236-276` (`project2dfx.shadow_distance`
  default `4.0`, `view_distance` default `500`, `draw_distance` default `1.5`,
  `detail_distance` default `1.5`). `project2dfx.cpp:203-206` coincide
  (shadow 4.0, view 0.0, draw 1.0, detail 1.0 como base antes de settings).
- Android: `GameActivity.java:60-86` fuerza `shadow_distance=1` (4× menos alcance),
  `view_distance=0` (0 frente a 500 del esquema: sin aporte al far-clip/niebla),
  `draw_distance=1` (frente a 1.5: LODs antes), `detail_distance=1` (frente a 1.5:
  menos vegetación/objetos pequeños), `distant_traffic=off`, widescreen off y
  `trainer.enabled=false`. Además `GameActivity.java:188-195` añade primero
  `--set silentpatch.frame_limit=60` (`:190`) y DESPUÉS todo `CLASSIC_DEFAULTS`
  con `frame_limit=30` (`:71`): gana el último (30, que casualmente es el default
  del esquema, pero el código se contradice con su propio comentario de `:188`
  "SilentPatch's 60 fps pacing"). Precedencia verificada y sana:
  `mod_settings.cpp:22-49` aplica el fichero (`:32-38`) y LUEGO los `--set`
  (`:39-47`), y los `--es args` van los últimos (`GameActivity.java:210-215`);
  un `mod-settings.yaml` rancio NO pisa los defaults (bien).
- Síntoma esperado: con `shadow_distance=1` las sombras solo llegan a ~40 m en vez
  de ~160 m (H1 de `shadow-glitch.md` queda enmascarado, no arreglado); con
  draw/detail/view recortados hay menos LODs, vegetación, tráfico y faroles
  (`project2dfx.cpp:299-306`, `normal_cap = 300 × detail`). "Cosas sueltas" y
  sombras lejanas "desaparecen" porque no se dibujan, no porque se dibujen bien.
  Cualquier comparativa macOS↔Android de fps o de glitches con estos defaults es
  inválida (escenas distintas). El `frame_limit` 60→30 además cambia el ritmo del
  parpadeo por conteo (jitter vs flicker, ver H-D de la auditoría compartida).
- Falsificador barato (coordinador, sin rebuild): arrancar con
  `--es args "--set project2dfx.shadow_distance=4.0 --set project2dfx.draw_distance=1.5 --set project2dfx.detail_distance=1.5 --set project2dfx.view_distance=500"`
  y comparar la MISMA escena (los `--es args` van últimos y ganan). Si los
  glitches "vuelven" a 4.0, F1 confirmado como enmascaramiento.
- Diff mínimo (solo Android; macOS intacto):
  archivo `android/app/src/main/java/org/macandreas/android/GameActivity.java`,
  función/zonas `CLASSIC_DEFAULTS` (`:60-86`) y `startGame` (`:188-195`).
  Antes:
  ```java
  args.add("--set"); args.add("silentpatch.frame_limit=60");   // :189-190
  ...
  "--set", "silentpatch.frame_limit=30",                        // :71
  "--set", "project2dfx.shadow_distance=1",                     // :80
  "--set", "project2dfx.view_distance=0",                       // :81
  "--set", "project2dfx.draw_distance=1",                       // :82
  "--set", "project2dfx.detail_distance=1",                     // :83
  ```
  Después (alinear con el esquema que usa macOS; el modo diagnóstico se pide por
  `--es args`, no por defecto):
  ```java
  // (eliminar la línea de frame_limit=60 de :189-190; el default del esquema es 30)
  "--set", "project2dfx.shadow_distance=4.0",
  "--set", "project2dfx.view_distance=500",
  "--set", "project2dfx.draw_distance=1.5",
  "--set", "project2dfx.detail_distance=1.5",
  ```
  Riesgo macOS: **ninguno** (solo `android/`, no compilado en macOS). Riesgo
  Android: vuelve el rango completo (más draws, H1 visible de nuevo: es lo que se
  quiere para diagnosticar de verdad). Rendimiento: más geometría → fps bajará
  respecto a la medida "recortada"; re-medid la línea `[GLES] fps`
  (`renderer_gles.cpp:1614-1631`) después del cambio.

## F2 (confianza ALTA): el fix de `write_mask` es correcto pero invalida de más — jank nocturno tras cada pool y tras cada `show()`

- Metal (`renderer_metal.mm:719-758`): encoder fresco por pasada, sin caché que
  corromper; el siguiente `draw()` reemite vía `bound_` reseteado.
- Android (`renderer_gles.cpp:753-805`): el fix `:798`
  (`glColorMask(ALL)` antes del reset) restaura el invariante "caché == GL real"
  para el alfa (D-18 opción A, correcto). Pero `:799`
  (`state_ = State{.program=..., .vao=...}`) pone a cero TAMBIÉN
  `textures[8]`/`samplers[8]`, cuando el GL real conserva en la unidad 0 la
  textura de profundidad + `nearest_sampler` que `bind_unit0` (`:787`,
  `:1364-1370`) acaba de enlazar. Lo mismo en `show()` (`:1532`: reset total tras
  haber enlazado la imagen + `linear_sampler` en `:1539`). Resultado: el próximo
  `draw()` (`:698-707`) re-enlaza TODAS las etapas aunque sean las mismas.
  Correcto visualmente (re-emitir de más nunca corrompe), pero es un coste por
  frame en la ruta más caliente (pools = de noche, cada frame; `show()` = cada
  frame).
- Síntoma esperado: ningún glitch nuevo; **jank / fps más bajo de noche**
  (fácil de confundir con "parpadeo" si el pacing cae a 30 con `frame_limit=30`).
  No explica sombras rotas con mods off (sin pools no hay reset).
- Falsificador barato: línea `[GLES] %.1f fps` (`:1614-1631`) de día vs de noche
  (pools activos) antes/después del diff; o contar binds por frame con un
  contador temporal. Si la noche pierde fps sin más draws, F2 contribuye.
- Diff mínimo (solo `renderer_gles.cpp`, función `draw_light_pools`, zona `:799`;
  idem `show()` en `:1532`):
  Antes:
  ```cpp
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  state_ = State{.program = state_.program, .vao = state_.vao};
  ```
  Después:
  ```cpp
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  {
      State fresh{.program = state_.program, .vao = state_.vao};
      fresh.textures = state_.textures;  // el GL real las conserva
      fresh.samplers = state_.samplers;
      state_ = fresh;
  }
  ```
  (En `show()` lo mismo, preservando además que la unidad 0 queda con la imagen;
  el siguiente `draw()` la re-emitirá solo si cambia: un `memcmp` evita el bind.)
  Riesgo macOS: **ninguno**. Riesgo Android: bajo (si alguna unidad quedara con
  otro target —2D vs cubo— el `glBindTexture` con target distinto es válido porque
  `draw()` enlaza con `t->target` explícito en `:699-701`).

## F3 (confianza ALTA): cero-inicialización parcial — sin fallback y sin depth

- Metal: texturas frescas a cero en la práctica (`MTLStorageModeShared`,
  D-02 de `gles-vs-metal.md`).
- Android: `create_texture` (`:428-469`) tras `glTexStorage2D` (`:449`) pone a
  cero todos los niveles (`:454-459`) PERO solo `if (clear_tex_image_)` (`:454`).
  Si `GL_EXT_clear_texture` falta (`:402-403`, log `:403` "available/absent"),
  NO hay fallback: vuelve el D-02 original (basura Adreno en mips no subidos →
  shimmer + alpha-test arbitrario en quads de sombra). Además la rama depth
  (`:444-447`) nunca se inicializa: `GL_DEPTH24_STENCIL8` queda indefinido hasta
  el primer clear; si la cámara de sombras limpia con `RwCameraClear(camera,3u)`
  (color+Z, SIN bit 4 de stencil; ver §5 de la auditoría compartida) o con
  `depth_stencil == NULL` (gating en `:590-591`), el stencil arranca con basura.
- Síntoma esperado: en la mayoría de Adreno 619 (extensión presente) el fix
  funciona; en el resto (o tras driver update que la quite) vuelve el shimmer
  dependiente de cámara + recorte alfa aleatorio. El depth sin inicializar da
  parpadeo de stencil/depth en los PRIMEROS frames tras crear el raster de sombra
  (luego el clear periódico lo estabiliza: "parpadea al cargar y se calma").
- Falsificador barato: `adb logcat | grep "GL_EXT_clear_texture"` (línea `:403`)
  + `[GLES] shader failed / framebuffer incomplete` (ausencia ya verificada: 0).
  Si "absent", F3 es la causa residual de D-02 en ese dispositivo. Para el depth:
  traza `[CLEAR]` (`:596-601`): buscar clears de la shadow camera sin bit stencil.
- Diff mínimo (solo `renderer_gles.cpp`, función `create_texture`):
  Antes (`:454-459`):
  ```cpp
  if (clear_tex_image_) {
      static const uint8_t zero[4] = {0, 0, 0, 0};
      for (GLsizei l = 0; l < levels; ++l) {
          clear_tex_image_(t->tex, l, GL_RGBA, GL_UNSIGNED_BYTE, zero);
      }
  }
  ```
  Después (fallback CPU + cubrir cubos/niveles; depth se deja al clear, pero se
  documenta):
  ```cpp
  if (clear_tex_image_) {
      static const uint8_t zero[4] = {0, 0, 0, 0};
      for (GLsizei l = 0; l < levels; ++l) {
          clear_tex_image_(t->tex, l, GL_RGBA, GL_UNSIGNED_BYTE, zero);
      }
  } else {
      // Sin la extensión: subir ceros al nivel 0 al menos (el que siempre se
      // muestrea); los mips no subidos se apagan vía sampler (F7).
      std::vector<uint8_t> z(static_cast<size_t>(w) * h * 4, 0);
      glTexSubImage2D(target_face, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, z.data());
  }
  ```
  (Detalle de edición: para cubos, repetir por cara; `w/h` son del nivel 0.)
  Riesgo macOS: **ninguno**. Coste: subir ceros por textura (ancho de banda en
  streaming de TXD; medible en `[GLES] fps`). Alternativa más barata si el coste
  duele: no cero-inicializar y forzar `mipmapped=false` en el sampler cuando el
  juego no subió todos los niveles (diagnóstico D-02), pero eso es F7.

## F4 (confianza MEDIA-ALTA): el revert D32F→D24S8 reabre H1 (evaluación del cambio aplicado, no repetición)

- Metal: `MTLPixelFormatDepth32Float_Stencil8` (`renderer_metal.mm:135`).
- Android ahora: `GL_DEPTH24_STENCIL8` (`renderer_gles.cpp:445`). El historial es:
  D24 (H1) → D32F (parche H1, `shadow-glitch.md` §4) → D24 de nuevo (revertido,
  según el encargo). El revert devuelve la precisión "PC" pero mantiene la brecha
  con macOS; con `shadow_distance=1` (F1) el rango es 40 m y el z-fighting se nota
  menos, pero a 4.0 (~160 m) vuelve el mecanismo H1 (fallo de depth ruidoso por
  frame en volúmenes z-fail → parpadeo aunque los estados sean idénticos).
- Síntoma esperado: parpadeo de sombras lejanas que DESAPARECE a `shadow_distance=1`
  y reaparece a 4.0; estable de cerca. Exactamente lo que F1 enmascara.
- Falsificador barato: el mismo de H1 (`shadow_distance` 1.0 vs 4.0 por
  `--es args`, sin rebuild). Ya propuesto en `shadow-glitch.md` §3/H1; aquí solo
  se evalúa el revert: si a 1.0 se calma y a 4.0 vuelve, el revert es la regresión.
- Diff mínimo (solo `renderer_gles.cpp:444-447`, función `create_texture`):
  Antes: `glTexStorage2D(t->target, 1, GL_DEPTH24_STENCIL8, w, h);`
  Después: `glTexStorage2D(t->target, 1, GL_DEPTH32F_STENCIL8, w, h);`
  Riesgo macOS: **ninguno**. Riesgos Android (ya listados en `shadow-glitch.md`
  §6 y vigentes): +~8 MB a 1080p, posible coste tile-based en Adreno, y si algún
  driver lo rechaza el `fbo()` (`:974-983`) lo grita (`framebuffer incomplete`).
  Recomendación de esta revisión: NO re-revertir a ciegas; decidir con el
  falsificador de F1/F4 en la misma escena (si a 4.0 + D24 parpadea y a 4.0 + D32F
  no, el formato era load-bearing).

## F5 (confianza MEDIA): `MIRRORONCE`→`CLAMP` es la mejor aproximación de 1 línea, pero pierde el espejo en UV negativos

- Metal: `address_mode(5)` → `MTLMirrorClampToEdge` siempre
  (`renderer_metal.mm:219`).
- Android: `mirror_once_ ? GL_MIRROR_CLAMP_TO_EDGE_EXT : GL_CLAMP_TO_EDGE`
  (`renderer_gles.cpp:1321`, con `mirror_once_` de `:382`). Si el Adreno 619
  expone la extensión (muy común), NO hay divergencia; si no, el fallback fija
  bordes en vez de espejar-una-vez-y-fijar. Para UV en `[-1,0)` el resultado
  difiere (clamp repite el texel de borde; mirroronce espeja).
- Síntoma esperado: texels de borde erróneos SOLO en mallas con address 5 (raro
  en RW; el default de reset es repeat=1, `ff.cpp:240-245`). "Cosas sueltas" muy
  localizadas, estables (no parpadeo).
- Falsificador barato: traza `[DRAW]` (`:1568-1587`, campo `at=` no; hace falta
  extender la traza con `SamplerDesc.address_*`) o log de `has_extension` al
  arranque. Si la extensión existe, F5 queda descartado sin más.
- Diff mínimo: ninguno (el fallback actual ya es el recomendado en D-22). Si se
  quiere paridad total sin la extensión, la opción es un segundo sampler con
  `MIRRORED_REPEAT` + clamp por shader (coste >> beneficio para un modo raro).
  Riesgo macOS: **ninguno**. Esta revisión lo da por BUENO con la nota de arriba.

## F6 (confianza MEDIA): `glsl_fixups` + `as_type` solo-float — un shader futuro con enteros tumba draws en silencio

- Compartido: `sm_msl.cpp:24` solo genera `as_type<float>`; `ff.cpp:1031`
  (`glsl_fixups`, zona `:1013-1039`) solo traduce `as_type<float>(` →
  `uintBitsToFloat(`. Cualquier `as_type<int/uint/half>` futuro (o ya emitido por
  alguna ruta `sm` no cubierta) deja GLSL inválido → `compile()` falla
  (`renderer_gles.cpp:264-280`) → `program_lookup` (`:1143-1181`) devuelve 0 →
  `draw()` retorna ANTES de `trace_draw()` (`:650-652` vs `:747-749`): el draw
  desaparece del `[DRAW]` (mecanismo H-B de la auditoría compartida, hoy con 0
  casos). El rewrite `in.`→`vi.` (`ff.cpp:1022-1027`, con guarda de borde
  alfanumérico) es correcto para los cuerpos actuales pero frágil ante futuros
  identificadores (p. ej. un helper llamado `...in.` con borde no-alfanumérico).
- Metal: no pasa por este rewrite (MSL usa `in [[stage_in]]` nativo).
- Síntoma esperado (si se activa): draws enteros que faltan de forma estable
  (geometría ausente, no parpadeo), indistinguible en el `[DRAW]` de "el juego no
  los emitió".
- Falsificador barato (sin dispositivo): `glslangValidator` sobre el corpus de
  `tests/gfx/test_shadergen.cpp` (`--check-glsl`, ya existe el harness) +
  `grep -rn "as_type" host/src/gfx/` (hoy solo float). En dispositivo:
  `grep "shader failed" logcat` (hoy 0: F6 latente, no activo).
- Diff mínimo (compartido `ff.cpp`/`sm_msl.cpp`, pero rama `glsl_` solo-Android):
  en `glsl_fixups` añadir `as_type<int>(`→`intBitsToFloat`? NO — lo correcto es
  `as_type<int>(x)`→`int(x)`? En realidad D3D `as_type` reinterpreta bits:
  `as_type<float>(u)` = `uintBitsToFloat(u)` (ya), `as_type<int>(f)` =
  `floatBitsToInt(f)`, `as_type<uint>(f)` = `floatBitsToUint(f)`. Añadir esas dos
  ramas + test en `test_shadergen.cpp`. Riesgo macOS: **casi 0** (la función solo
  se llama con `Lang::glsl`; la rama MSL no cambia), pero al tocar `ff.cpp`
  compartido exigir el test Linux antes de mergear.

## F7 (confianza MEDIA): `MIN_LOD = max_mip_level` (heredado, igual en Metal) + niveles a cero = mips negros si el juego usa `MAXMIPLEVEL`

- Ambos: `glSamplerParameterf(MIN_LOD, max_mip_level)` (`renderer_gles.cpp:1345`)
  ≡ `lodMinClamp` (`renderer_metal.mm:1371`); D3D `MAXMIPLEVEL=n` pide niveles
  `0..n` (`LOD ≤ n`), el código impone `LOD ≥ n`. Como el juego usa 0 por defecto
  (`d3d9.cpp:1069`), hoy no diverge (nota D-23). PERO interactúa con F3: si algún
  material fija `MAXMIPLEVEL>0`, el sampler se clava en mips pequeños que, con el
  fix F3, están a CERO si el juego no los subió → superficie negra/borrosa
  estable (no parpadeo). Sin F3 serían basura (parpadeo). Es decir: F3 convierte
  un posible shimmer en un posible negro estable para ese caso.
- Síntoma esperado: texturas concretas (las que usen `MAXMIPLEVEL`) planas/negras.
- Falsificador barato: traza con `max_mip_level>0` en draws con glitch (hoy la
  traza `[DRAW]` no imprime `SamplerDesc`; hace falta añadirlo o grepar
  `d3d9.cpp:1069` en laboratorio).
- Diff mínimo (solo `renderer_gles.cpp:1345`, función `sampler`):
  Antes: `glSamplerParameterf(GL_TEXTURE_MIN_LOD, (float)k.max_mip_level);`
  Después (fiel a D3D): `glSamplerParameterf(GL_TEXTURE_MAX_LOD, (float)k.max_mip_level);`
  — o eliminar la línea si ningún material la necesita (verificar con la traza).
  Riesgo macOS: **ninguno**. Nota: cambiar esto DIFIERE de Metal a propósito
  (Metal tiene el mismo bug); si se cambia aquí, Metal queda como testigo del bug
  compartido — documentarlo, no "arreglar" Metal en este port.

## F8 (confianza MEDIA-BAJA): el anillo con `fence wait` que expira SIGUE sobrescribiendo datos en vuelo

- Metal: renombra buffers (`MetalRenderer` renombra; `update_buffer` orphan en
  GLES `:573-574` es equivalente).
- Android anillo persistente (`renderer_gles.cpp:1026-1121`): `Ring::wait`
  (`:1057-1063`) con timeout de 2 s; si expira o falla, solo hace `fprintf`
  (`:1060`) y `pop()` (`:1064-1069`) SIGUE ADELANTE: `write()` (`:1087-1110`)
  hace `memcpy` sobre memoria que la GPU puede estar leyendo. Bajo streaming
  intenso (正是 cuando el juego pagina TXD + volúmenes UP por `vertex_ring_`
  en `:679`) un stall de 2 s es posible en Adreno 619; el resultado es geometría
  corrupta UN frame (formas incorrectas / "cosas sueltas" un instante).
- Síntoma esperado: corrupción esporádica bajo carga, no reproducible por escena;
  distinta del parpadeo rítmico de stencil.
- Falsificador barato: `grep "stream ring fence wait" logcat`. Si no aparece,
  F8 descartado para la sesión actual.
- Diff mínimo (solo `renderer_gles.cpp`, `Ring::wait_for`/`write`):
  en timeout, hacer orphan (`glBufferData(SIZE, nullptr, STREAM_DRAW)` + rebase)
  o saltar el draw con contador, en vez de sobrescribir. Esqueleto:
  ```cpp
  // en wait(): devolver bool; en write(): si !wait_ok → orphan del anillo
  // (un solo buffer, sin tocar d3d9/metal).
  ```
  Riesgo macOS: **ninguno**. Coste: un orphan es un stall menor frente a una
  corrupción visible.

## F9 (confianza BAJA como causa, ALTA como coste): `GL_DEBUG_OUTPUT` incondicional en el hilo de juego

- Metal: sin callback por draw.
- Android: `glEnable(GL_DEBUG_OUTPUT)` + `glDebugMessageCallback` siempre
  (`renderer_gles.cpp:364-365`), con `fprintf` por mensaje hasta 64
  (`:254-262`). En drivers release el `glEnable` puede ser `INVALID_ENUM`
  (inocuo) pero cuando el driver SÍ habla, cada mensaje es un `fprintf` en el
  hilo que dibuja (stall). Además `report_progress` (`:1614-1631`) y `poll_trigger`
  (`:878-891`) hacen I/O periódica (asumible).
- Síntoma: jank general, no glitch de forma. Puede convertir un parpadeo de
  conteo en judder si el pacing cae.
- Falsificador: comparar `[GLES] fps` con `MA_GLES_DEBUG=0/1` (tras el diff).
- Diff mínimo (solo `renderer_gles.cpp:364-365`, ctor):
  Antes:
  ```cpp
  glEnable(GL_DEBUG_OUTPUT);
  glDebugMessageCallback(debug_callback, nullptr);
  ```
  Después:
  ```cpp
  if (std::getenv("MA_GLES_DEBUG")) {
      glEnable(GL_DEBUG_OUTPUT);
      glDebugMessageCallback(debug_callback, nullptr);
  }
  ```
  Riesgo macOS: **ninguno**.

## Verificado-correcto en este diff (no son hallazgos, se citan para cerrar)

- `d3d9.cpp:2935` + `renderer_metal.mm:1471` + `renderer.hpp:155`: `create_platform`
  delega a Metal en macOS y a GLES en Android; macOS no compila `renderer_gles.cpp`.
- `main.cpp:278-283`: `ma_host_main` solo con `MA_HOST_MAIN_AS_LIBRARY` (Android).
- `upload()` (`:501-538`): `UNPACK_ALIGNMENT=1` + restore de `ROW_LENGTH`
  (`:502,509,523`); ruta BGRA directa (`:519-524`) vs conversión para RT
  (`:526-537`); BC por CPU (`:512-517`). `read_back` (`:837-859`) y `capture`
  (`:1594-1612`) deshacen el swizzle correctamente.
- `bind_targets`/`fbo` (`:955-1003`): clave sin cara/nivel de depth, igual que
  Metal; `stretch` (`:807-825`) y `read_rgba` (`:1552-1564`) restauran binds.
- Atributos enteros: `vertex_format` (`:163-184`) + `glsl_input_type`
  (`ff.cpp:1003-1008`) + `input_expr` (`ff.cpp:555-563`, `float4(...)` convierte
  `ivec/uvec` legalmente) + `sm` `vN` (`sm_msl.cpp:68-77`) son consistentes; el
  `D3DCOLOR.zyxw` (`generate_glsl`, `ff.cpp:1112-1113`) compensa el BGRA.
- `program_lookup` (`:1154-1181`) normaliza `e.offset=0` (`:1156-1158`) para
  compartir programas entre UP draws; `bind_vertex_layout` (`:1250-1305`) sí usa
  offsets (correcto: el layout depende de ellos, el shader no).
- Caché de programas en disco (`:1183-1246`, `MA_SHADER_CACHE` en
  `GameActivity.java:218`): clave driver+GLSL (`:1165`), `RETRIEVABLE_HINT`
  (`:294`), fallback a recompilar si el binario no enlaza (`:1215-1217`). Bien.
- `show()` (`:1501-1550`): letterbox + flip V (`:1535-1538`) consistente con el
  espejo Y del VS (`ff.cpp:1117-1118`); `bound_fbo_=0` + reset total (ver F2 por
  el coste, no por corrección).

## Rendimiento (resumen del diff aplicado)

- A favor: anillos persistentes (`:388-392`, 32/8/32 MB), `uniform()` con
  deduplicación por contenido (`:1129-1141`), caché de programas en disco
  (`MA_SHADER_CACHE`), `compare/mip` cacheados en samplers (`:1307-1348`).
- En contra: F2 (rebinds tras pools/show), F3-fallback ausente (hoy cero costo
  extra cuando la extensión existe; el bucle `:456-458` por nivel sí cuesta en
  creación masiva de texturas: niveles × `glClearTexImage`, stall de subida),
  F9 (debug I/O). Re-medid `[GLES] fps` tras F1+F2: la medida actual con mundo
  recortado NO es comparable con macOS.

## Riesgos de los cambios ya aplicados

- `write_mask` (F2): riesgo visual 0 (restaura el estado que la caché afirma);
  queda riesgo de rendimiento (rebinds), no de imagen.
- `GL_DITHER` off (D-21): riesgo 0, elimina ruido estático ±1 LSB.
- `MIRRORONCE→CLAMP` (F5): riesgo bajo, solo modo 5 raro.
- Cero-init (F3): riesgo bajo cuando la extensión existe; SIN fallback el riesgo
  es de "fix parcial por driver" (funciona en el V2244, quizá no en otro Adreno).
- Revert D32F→D24 (F4): riesgo de reabrir H1 a partir de ~40-160 m; es la
  regresión más probable de la lista si se vuelve a `shadow_distance=4.0`.
- `GameActivity` (F1): riesgo de diagnóstico, no de código: esconde el problema
  reduciendo el mundo; revierte la validez de la comparativa con Metal.
- Ramas `glsl_` en `ff.cpp`/`sm_msl.cpp` (F6): riesgo macOS ≈ 0 por construcción
  (MSL no toca esas ramas), pero al ser archivos compartidos cualquier edición
  futura exige el test `test_shadergen --check-glsl` en Linux antes de mergear.

## Las 3 causas más probables de glitches NO cubiertas por los documentos previos

1. **Divergencia de configuración Android↔macOS (F1).** Ningún informe previo
   modeló que Android renderiza menos mundo por defecto (`shadow 1 vs 4`,
   `view 0 vs 500`, `draw/detail 1 vs 1.5`). Todo lo medido hasta ahora (incluido
   "el cian/negro desapareció con mods off" y "0 shader failed") vale solo para
   el mundo recortado. Es la primera variable a igualar antes de culpar al
   driver: con `shadow_distance=4.0` + defaults del esquema, H1/F4 pueden volver
   tal cual.
2. **Cero-inicialización condicional sin fallback + depth sin inicializar (F3).**
   D-02 se dio por "integrado", pero la integración es `if (extensión)` sin plan
   B, y el depth/stencil inicial sigue indefinido. El residuo es exactamente el
   fenotipo restante: shimmer dependiente de cámara + stencil ruidoso en los
   primeros frames (luego se estabiliza por clears periódicos). No está en H-A/B/C
   (hablan de pasadas ausentes/descartes/clears omitidos, no de contenido inicial
   indefinido por driver).
3. **Sobrescritura del anillo tras fence-timeout (F8).** Ningún informe modeló
   fallo de sincronización CPU/GPU bajo carga: `Ring::wait` expira → `memcpy`
   sobre datos en vuelo → un frame de geometría corrupta ("cosas sueltas" un
   instante, formas incorrectas no reproducibles). Difiere de H-A (conteo
   sistemático) y de H-B (descarte silencioso): aquí el draw SÍ se emite, con
   vértices a medio escribir. El falsificador (`stream ring fence wait`) cuesta
   un `grep` y hoy nadie lo ha mirado.
