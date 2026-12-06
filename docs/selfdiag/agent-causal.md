# Sondas causales de coste ~cero (autodiagnóstico en tiempo de ejecución)

Fecha: 2026-12-05. Rol: subagente de investigación (solo lectura; NINGÚN archivo
existente editado, sin `adb`, sin build, sin hardware, sin delegar).
Repo: `/home/jesus/.src/MacAndreas`.
Idioma: español. Salida única: este archivo (`docs/selfdiag/agent-causal.md`).

## 0. Reglas del juego (no negociables)

- Instrumentación ya existente (se reutiliza, no se rediseña):
  `GlesRenderer::present()` (`host/src/gfx/renderer_gles.cpp:881-896`: `++frame_`,
  `poll_trigger()`, `show()`, `close_ring_frame()`, `capture()`, `report_progress()`),
  `poll_trigger()` (`:901-911`, cada 15 frames mira `MA_TRACE_TRIGGER`),
  `read_rgba()` (`:1585-1597`, `glReadPixels` 1920×1080 ≈ 8 MB — CARO, prohibido en
  el camino caliente), `trace_draw()` (`:1601-1620`, solo bajo `tracing_`),
  `clear()` (`:612-622`, `[CLEAR]` solo bajo `tracing_`),
  `debug_callback` (`:254-269`, `GL_DEBUG_TYPE_ERROR` SIEMPRE se reporta),
  `report_progress()` (`:1647-1664`, `[GLES] … fps` cada 10 s),
  `GameActivity.java:218-220` (`MA_SHADER_CACHE`, `MA_TRACE_TRIGGER`),
  `main.cpp`: `--capture-frames`, `--pin-camera`, `--frame-times`, `--diff-test`,
  `--dump-shaders`, `--exit-after-frames`.
- Error histórico (PROGRESS.md 19:20 → 19:57): se instrumentó `[GLITCH]`/`[UNINIT]`
  POR FRAME y se RETIRÓ por coste. Consecuencia: **prohibido loguear por frame/draw
  en producción; prohibido `glReadPixels` periódico; prohibidas ráfagas de PNG**
  (el usuario las prohibió literalmente). Solo se permite:
  muestreo cada N frames, contadores enteros en el camino caliente,
  `downsample GPU→GPU` si algún día hace falta imagen (no se propone aquí),
  y `fprintf` SOLO ante anomalía + un heartbeat cada 10 s.
- Causas ya FALSIFICADAS con datos (no re-proponer como causa; solo como firma):
  desbalance INCR/DECR por frame (`docs/audit2/06-stencil-balance.md:30-49`,
  129/129 por frame), orden de pasadas (`:51-58`), clears parciales de la
  superficie principal (`:60-69`), func del quad (`:71-79`), stencil inicial
  (`renderer_gles.cpp:456-467`, H-1/17 ya aplicado), `pow(0,0)` NaN
  (`ff.cpp:765-771`, `guarded_pow` solo rama GLSL), binarios viejos de shader
  (`renderer_gles.cpp:274`, `kGlesProgramCacheVersion=1`).
- Causas residuales a discriminar (de `docs/audit/`, `docs/audit2/`):
  parches incondicionales del manifest; pop-in/LOD tardío por `resolve_case()` y
  `pread` síncrono en CdStream (`docs/audit2/08-popin-files.md:42-141`);
  ±1 LSB de `bc_decode.cpp` vs alpha-test; signo Y del half-pixel
  (`docs/audit2/14-original-roadmap.md`, V-01); precisión fp32 de profundidad en
  movimiento (`docs/audit2/06-stencil-balance.md:104-111`, B-06);
  `shadow_distance=1`/`view_distance=0` que recortan mundo y enmascaran
  (`docs/audit2/11-settings-parity.md:44-50`, S-01: 40 m vs 160 m).
- Cada sonda abajo trae: punto de enganche exacto, coste por frame
  (bytes/llamadas GL/ms estimados), formato EXACTO de línea, DIFF MÍNIMO
  (archivo/función/antes/después, NO aplicado), falsificador barato y validación
  headless Linux sin dispositivo, y si toca macOS (objetivo: NINGUNA lo toca;
  todo vive en `renderer_gles.cpp`).

## 1. Dónde viven los contadores (una sola struct, < 128 bytes)

Enganche de declaración: `host/src/gfx/renderer_gles.cpp:1666-1726`
(miembros de `GlesRenderer`, junto a `frame_:1715`, `draws_:1718`,
`last_report_:1724`, `reported_frames_:1725`).

```cpp
struct DiagCounters {
    uint64_t incr = 0, decr = 0;          // (a) draws stencil por frame
    uint64_t incr_wrap = 0, decr_wrap = 0; // variantes WRAP 7/8
    uint64_t stencil_draws = 0;            // draws con stencil=1 por frame
    uint64_t clear_stencil_ok = 0;        // (d) clears Z+stencil con depth
    uint64_t clear_stencil_dropped = 0;   // (d) clears con bit stencil y depth_=nullptr
    uint64_t depth0_stencil_req = 0;      // (d) flags&stencil con z==0.0f (sospechoso)
    uint64_t tex_uninit_sample = 0;       // (b) muestreo de nivel jamás subido
    uint64_t state_lies = 0;              // (c) divergencias caché-vs-GL (muestreo)
    uint64_t state_checks = 0;            // (c) nº de auditorías ejecutadas
    uint64_t ring_timeouts[3] = {};       // (e) vertex/index/uniform
    uint64_t ring_wraps[3] = {};          // (e) wraps por anillo
    uint64_t nan_uniforms = 0;            // (f) UBOs con NaN/Inf interceptados
    uint64_t uniform_uploads = 0;         // (f) denominador del anterior
    uint64_t shader_failed = 0;           // (g) links/compilaciones fallidas
    uint64_t programs_new = 0;            // (g) programas nuevos por frame
    uint64_t draws_frame = 0;             // draws totales del frame (denominador)
};
```

- Reset: TODO se acumula por frame y se pone a 0 al final de `present()`
  (`renderer_gles.cpp:881-896`) DESPUÉS de evaluar las firmas del §3.
  Los acumulados de 10 s para `[DIAG]` viven en una segunda copia `diag_win_`
  que solo se resetea en `report_progress()` (`:1647-1664`).
- Coste de la struct: ~22 × 8 B ≈ 176 B por renderer (un solo objeto),
  cero por draw salvo los `++` indicados en cada sonda.
- Validez headless: la struct es POD sin GL; un test Linux la incluye y simula
  secuencias (ver §5).

## 2. Las 7 sondas (evaluación con código real)

### (a) Balance INCR/DECR de draws stencil POR FRAME — SÍ, contador entero

- Enganche: `GlesRenderer::draw()` (`renderer_gles.cpp:666-771`, punto exacto
  tras `apply_depth_stencil(c)` en `:730`, o dentro de `apply_depth_stencil()`
  `:1433-1462`) + evaluación y reset en `present()` (`:881-896`).
- Qué contar: `c.depth_stencil.stencil==1` → `++stencil_draws`, `++draws_frame`.
  Si `front.pass==4||front.depth_fail==4||front.fail==4` (D3D 4=INCR,
  `stencil_op()` `:219-230`) → `++incr`; si `...==5` (DECR) → `++decr`;
  `==7` → `++incr_wrap`; `==8` → `++decr_wrap`. Back se ignora a propósito:
  en este juego `front==back` (sin two-sided, `d3d9.cpp:1135-1140`); contar
  ambos duplicaría sin informar. Los valores 4/5/7/8 son los de
  `D::rs::stencil*` (`d3d9.cpp:1131-1140`) antes de `stencil_op()`.
- Detectable con entero: SÍ, 4 `++` y 3 `==` por draw con stencil
  (~264/frame en partida, `audit2/06:36-44`); draws sin stencil: 1 branch.
- Reset: en `present()` tras evaluar firma (a).
- Firma:
  `[GLITCH] f<frame> stencil-imbalance incr=<I> decr=<D> (w:<Iw>/<Dw>) sdraws=<S> draws=<N> causa?=zfail-volumen-roto|clear-stencil-rancio|ring-corrupto`
- Coste: 0 llamadas GL, 0 bytes leídos; < 0,01 ms/frame (~300 branches).
- Falsificador barato: el ya ejecutado en `audit2/06:18-26`
  (`grep -c INCR/DECR` sobre `round2-gameplay.log`): con la sonda, basta
  `timeout 20 grep 'GLITCH.*stencil-imbalance' logcat.txt` — conjunto vacío en
  escena sana (129/129 en los 6 frames trazados).
- Headless: test C++ puro que alimenta la struct con la secuencia B-01
  (23 INCR + 23 DECR + 1 quad por frame) y con una secuencia rota (22/23);
  la primera no emite, la segunda sí. Sin EGL, sin APK.
- Toca macOS: NO (solo `renderer_gles.cpp`).
- Poder discriminante: ALTO para **sombra-parpadeo**. Si grita durante
  parpadeo → volumen stencil roto ese frame (apunta a ring §(e) o a
  clear §(d) como cómplice). Si el parpadeo persiste con `incr==decr`
  siempre → stencil exonerado por frame (apunta a B-06 fp32, a viewport
  no trazado B-05, o a pop-in fuera del renderer).

### (b) Textura/mip NUNCA subido que se muestrea (D-02) — SÍ, con 1 bitmask por textura

- Enganche: `create_texture()` (`renderer_gles.cpp:440-489`),
  `upload()` (`:521-558`), `generate_mipmaps()` (`:847-855`),
  `draw()` (`:710-728`, junto al bind de `state_.textures[i]`).
- Qué contar: añadir a `GpuTexture` (`:53-58`) un `uint32_t uploaded_mask`
  (1 bit por nivel, `levels ≤ 32` sobra; el juego usa ≤ 12) + `uint32_t gen_mask`.
  `upload()` pone el bit `level` (por cara basta OR: cara faltante de cubo =
  otro tema, no este). `generate_mipmaps()` marca todos. En `draw()`, si
  `t->info.levels > 1` y el sampler pide mipmap (`samplers[i].mip>=1`,
  `sampler()` `:1340-1381`) y el bit del nivel 0…N requerido no está:
  `++tex_uninit_sample` (una vez por draw, no por nivel, para acotar).
  El zero-fill D-02 (`:469-479`) y depth (`:456-467`) siguen existiendo: la sonda
  NO cambia comportamiento, solo delata el camino "nivel jamás subido +
  muestreo con mipmap" que D-02 enmascara a cero pero que sin
  `GL_EXT_clear_texture` sería basura (`docs/audit/02-textures.md:60-110`, H2;
  `docs/audit/01-state-cache.md:180-211`, S-04).
- Detectable con entero: SÍ (1 test de bits por textura enlazada con
  `levels>1`; la mayoría de draws usan nivel 0 de texturas sin mips → 1 branch).
- Reset: contador por frame en `present()`; el `uploaded_mask` vive mientras
  viva la textura (se limpia en `create_texture`, NO por frame).
- Firma (solo si `>0` ese frame):
  `[GLITCH] f<frame> uninit-mip samples=<k> draws=<N> causa?=mip-jamas-subido+D02-enmascara|streaming-tardio`
- Coste: 0 llamadas GL; ~1 branch + AND por textura con mips; 8 B extra por
  textura. < 0,01 ms/frame.
- Falsificador barato: `timeout 20 grep 'GLITCH.*uninit-mip' logcat.txt`
  en sesión con giros 360° (stress de streaming, `audit2/08:66-83`).
  Vacío + shimmer visible → no es mip sin subir (mirar bc ±1 LSB o aniso).
- Headless: test puro de la máscara (crear lógica, subir niveles 0 y 2 de 4,
  muestrear con mip → grita; tras `generate_mipmaps` → calla). Sin GL.
- Toca macOS: NO (campo solo leído/escrito en `renderer_gles.cpp`; Metal
  `renderer_metal.mm` intacto).
- Poder discriminante: ALTO para **cosa-suelta / shimmer** (cutouts alfa que
  aparecen/desaparecen, `docs/audit/02:72-79`). No distingue por sí sola
  "tardío" (pop-in) de "jamás subido": correlacionar con (g): si `programs_new`
  y fps estables pero `uninit-mip>0` fijo → asset ausente (F2/F4/F6 estables);
  si `uninit-mip` pica 1–2 frames al girar → streaming tardío (F1/F3).

### (c) Mentira de la caché `State{}` vs GL real — SÍ, muestreada cada N frames

- Enganche: `report_progress()` (`renderer_gles.cpp:1647-1664`, ya corre cada
  10 s) o `present()` con `frame_ % 600 == 0` (≈10 s a 60 fps). Función nueva
  `audit_state()` llamada SOLO desde ahí, nunca por draw.
- Qué comparar (10 lecturas GL por auditoría, ~1–5 µs cada una):
  `glGetBooleanv(GL_COLOR_WRITEMASK,4)` vs `state_.write_mask` (`:945`);
  `glGetBooleanv(GL_DEPTH_WRITEMASK,1)` vs `state_.depth.depth_write`;
  `glIsEnabled(GL_BLEND/GL_DEPTH_TEST/GL_STENCIL_TEST/GL_CULL_FACE/
  GL_POLYGON_OFFSET_FILL/GL_SCISSOR_TEST)` vs `blend/depth/stencil/cull/
  bias/raster_valid`. La auditoría `docs/audit/01-state-cache.md:43-70`
  demuestra que S-01/S-02 son solo sobre-invalidación (perf) y el resto es
  sano; esta sonda es la red de regresión que lo vigila sin releer el informe.
- Detectable con entero: SÍ (`++state_checks` por auditoría;
  `++state_lies` por cada campo divergente).
- Reset: `state_lies` por ventana de 10 s (se reporta y resetea en
  `report_progress`); `state_checks` acumulado en ventana.
- Firma (solo si `lies>0`):
  `[GLITCH] f<frame> state-lie field=<color|depth|cull|... > cache=<c> gl=<g> checks=<C> causa?=reset-State-sin-reemitir|S-01|S-02-regresion`
- Coste: ~10 llamadas `glGet*` cada 600 frames → amortizado ≈ 0,02 calls/frame;
  pico ≈ 20–50 µs cada 10 s (fuera del camino caliente, sin stall de pipeline
  porque no lee FBO ni sincroniza). 0 bytes de píxeles.
- Falsificador barato: forzar 1 min de pools activos + `show()` por frame y
  `timeout 20 grep 'state-lie' logcat.txt` → vacío esperado (S-01/S-02 son
  conservadoras, nunca mienten píxeles).
- Headless: NO necesita GL para el diseño; la validación es por inspección +
  en dispositivo solo se lee el `[DIAG]` (`state_checks` debe crecer ~6/hora).
  En Linux se compila el comparador con stubs `glGet*` falsos (test de tabla).
- Toca macOS: NO.
- Poder discriminante: MEDIO-BAJO para glitches visibles (la auditoría ya
  probó que la caché no miente píxeles), pero es la ÚNICA que detecta
  regresiones futuras de `State{}` (p. ej. si alguien añade un reset como el
  de `show()` `:1565` o `pools` `:819` sin preservar). No distingue familias
  sintomáticas; es red de seguridad, no diagnóstico primario.

### (d) Clear con bit stencil pero sin depth, o con `z=0` — SÍ, 1 branch por clear

- Enganche: `GlesRenderer::clear()` (`renderer_gles.cpp:611-664`, punto exacto
  en `:613-625` donde ya se computan `want_color/want_depth/want_stencil`).
- Qué contar: si `(flags & d3d::clear::stencil) && !depth_` → `++clear_stencil_dropped`
  (el clear se omite en `:623-625`, igual que en Metal `renderer_metal.mm:449-450`;
  H-C falsificada para la superficie principal en `audit2/06:60-69`, pero la
  sonda cubre rasters secundarios que nazcan fuera de los 6 frames trazados).
  Si `(flags & stencil) && depth_ && z==0.0f` → `++depth0_stencil_req`
  (limpiar stencil pidiendo depth 0 es legal pero rarísimo; el canónico es
  `z=1.0f,s=0` como en las 12 líneas `[CLEAR]` medidas).
- Detectable con entero: SÍ. Reset por frame en `present()`.
- Firmas (solo ante anomalía):
  `[GLITCH] f<frame> stencil-clear-dropped n=<k> causa?=superficie-sin-depth|raster-secundario`
  `[GLITCH] f<frame> stencil-clear-depth0 n=<k> z=0 causa?=clear-sospechoso`
- Coste: 2 branches por `clear()` (~2 clears/frame) → despreciable (< 1 µs).
  0 llamadas GL extra, 0 bytes.
- Falsificador barato: `timeout 20 grep 'CLEAR' logcat` ya mostró 6×
  `flags=1 depth=0` (solo color, legítimo) + 6× `flags=6 depth=1` (Z+stencil OK);
  la sonda automatiza ese mismo grep en vivo: debe callar en escena sana.
- Headless: test puro con matriz `flags×depth×z` (6 casos, incluidos los dos
  reales del log); sin GL.
- Toca macOS: NO.
- Poder discriminante: ALTO para **sombra con formas incorrectas estables /
  deriva entre frames** (stencil rancio por regiones, `audit/17:34-101` H-1).
  Si grita → causa stencil-rancio confirmada en campo. Si calla y hay
  parpadeo → no es clears (apunta a B-06 fp32 o a (e)).

### (e) Timeout/overwrite del Ring (ya loguea) — SÍ, 2 enteros por evento raro

- Enganche: `Ring::write()` rama wrap (`renderer_gles.cpp:1112-1135`,
  `at+bytes>size → at=0, ++lap`) y `Ring::wait()` (`:1077-1083`,
  ya emite `[GLES] stream ring fence wait …` ante `TIMEOUT_EXPIRED/WAIT_FAILED`
  + `glFinish()` R-03). Tres anillos: `vertex_ring_`/`index_ring_`/
  `uniform_ring_` (`:1692-1694`, hoy 32/32/32 MB tras R-02).
- Qué contar: en wrap → `++ring_wraps[i]`; en timeout/fallo →
  `++ring_timeouts[i]` (el `fprintf` existente se conserva; añadir el `++`
  cuesta 1 instrucción y solo salta en el camino ya degradado). R-01 ya curó
  `wait_for()` (`:1094-1110`, drena todo el lap anterior); lo que queda que
  vigilar es R-03 (pisado tras stall > 2 s, `docs/audit/05:217-265`) y la
  frecuencia de wraps del anillo de índices (amplificador R-02).
- Detectable con entero: SÍ. Reset: `wraps` por frame (picos post-wrap);
  `timeouts` acumulado en ventana de 10 s (evento rarísimo, no se resetea
  por frame para no perderlo).
- Firmas:
  `[GLITCH] f<frame> ring-wrap ring=<v/i/u> wraps=<k> causa?=ventana-corrupcion-R01-residual|stall`
  (solo si `wraps>umbral`, p. ej. ≥2 en un frame: un wrap/frame es normal)
  `[GLITCH] f<frame> ring-fence-wait ring=<v/i/u> r=<TIMEOUT|FAILED> causa?=sobrescritura-tras-stall-R03`
- Coste: 0 en el caso común (2 branches ya existentes); `++` solo en
  wrap/timeout. 0 llamadas GL nuevas, 0 bytes.
- Falsificador barato: `timeout 20 grep 'stream ring fence wait' logcat.txt`
  (coste cero, `docs/audit/05:236-238`). Si aparece en sesión con glitch →
  R-03 ocurrió en campo; si no aparece en N sesiones → descartado como causa
  activa (el hueco seguiría existiendo pero inactivo).
- Headless: test puro de `wait_for()` con fences falsos (escenario F0…F5 de
  `docs/audit/05:72-98`): con el código actual debe drenar TODOS los del lap
  anterior (el bug original drenaba 1 y retornaba); el test lo demuestra sin GL.
- Toca macOS: NO (Metal usa chunks+semáforo, `renderer_metal.mm:960-1042`).
- Poder discriminante: EL MÁS ALTO para **ráfagas transitorias / cosas sueltas
  de 1 frame** (geometría que cambia bajo la GPU, incluidos volúmenes stencil
  UP por `vertex_ring_` e índices por `index_ring_`). Patrón: glitch en el
  frame siguiente a `ring-wrap` del anillo de índices, o tras
  `ring-fence-wait` → causa ring. Sin correlación → no es ring.

### (f) Uniform block con NaN/Inf antes de subirlo — SÍ, solo en cache-miss

- Enganche: `GlesRenderer::uniform()` (`renderer_gles.cpp:1157-1166`,
  punto exacto tras el `memcmp` de `BoundUniform` `:1159`, ANTES de
  `uniform_ring_.write()` `:1162`). Solo bindings 1 y 3 (`vs_consts`,
  `ps_consts` en `draw()` `:704-709`; `VertexConstants::c[256][4]`,
  `PixelConstants::c[224][4]`, `renderer.hpp:67-77`) + `fs.fog[]`
  (`ff.hpp:204-209`, construido en `build_uniforms()` `ff.cpp:470-532` con
  `bitsf()` de `fogstart/fogend/fogdensity` y `std::cos(theta/2)` de luces
  `:518-521` — fuentes reales de Inf/NaN si el guest pasa basura).
  Nota: `guarded_pow` (`ff.cpp:765-771`) ya cierra `pow(0,0)` en GLSL
  generado; esta sonda cubre lo que `guarded_pow` NO toca: constantes que
  viajan en UBO, no en código.
- Qué contar: `++uniform_uploads` por subida real (post-miss); scan de los
  `size` bytes como `float` con `std::isnan/isinf`; si alguno → `++nan_uniforms`
  (NO se sube basura: se sube igual —cambiar el valor alteraría la escena—;
  solo se delata. Alternativa diagnóstica: subir ceros una vez y gritar;
  desaconsejada por defecto).
- Detectable con entero: SÍ. Reset por frame (`nan_uniforms`) con denominador
  por ventana (`uniform_uploads` en `[DIAG]`).
- Firma (solo si `>0`, con binding para localizar):
  `[GLITCH] f<frame> nan-uniform bind=<1|3> floats=<n> causa?=luz-rango-cos|fog-guest|wvp-corrupto`
- Coste: 0 en hit de caché (el caso dominante: `uniform()` `:1159` retorna
  antes; draws consecutivos comparten uniformes). En miss: scan de ≤ 4 KB
  (`VertexConstants` 4 KB + `PixelConstants` ~3,5 KB) ≈ 1–2 µs; con ~100
  misses/frame → peor caso ≈ 0,1–0,2 ms, medio < 0,01 ms. 0 llamadas GL, 0 bytes
  de píxeles. (Si hasta eso preocupa: muestrear 1 de cada 8 misses con un
  `static uint8_t` rotativo; sigue cazando NaN persistentes.)
- Falsificador barato: `trap-nan` ya existe en `main.cpp` para el invitado;
  esta sonda es su gemela del lado host-GL. En log sano debe callar siempre
  (0 líneas esperadas).
- Headless: test puro: UBO con `0.0f/0.0f`, `1e30f*1e30f`, `cosf(huge)` →
  debe gritar; UBO de la escena menú → calla. Sin GL (el scan es `memcpy` +
  `isnan`, compilable en Linux).
- Toca macOS: NO si el enganche queda en `renderer_gles.cpp::uniform()`
  (preferido). NO tocar `ff.cpp::build_uniforms` (compartido) salvo para un
  `fprintf` diagnóstico tras `__ANDROID__`, que se desaconseja aquí.
- Poder discriminante: MEDIO para **vértices/niebla/luces locas**
  (geometría que vuela, fog que parpadea global). Distingue de stencil:
  NaN en UBO corrompe TODO lo que use ese programa (global), no siluetas.

### (g) Nacimiento/muerte de programas y `[GLES] shader failed` — SÍ, contadores existentes + 2

- Enganche: `program_lookup()` (`renderer_gles.cpp:1179-1214`):
  `programs_[k]=p` (`:1212`) es el punto de programa nuevo; el
  `fprintf("[GLES] shader failed…")` (`:1205-1206`) y el `dsy` (`:1191-1194`)
  ya existen. `load_cached_program` (`:1224-1254`, `++cache_hits_` `:1252`) y
  `store_cached_program` (`:1256-1279`) completan el ciclo de caché
  (`MA_SHADER_CACHE`, `GameActivity.java:218`).
- Qué contar: en `:1212` si la clave no existía → `++programs_new` (por frame);
  en `:1204-1206` → `++shader_failed` (ventana). `programs_.size()` (`:1709`)
  y `cache_hits_` (`:1678`) ya existen y salen en `report_progress` (`:1655-1660`).
- Detectable con entero: SÍ (2 `++` en camino frío: compilación/linkado tarda
  decenas de ms en Adreno, el `++` es ruido).
- Reset: `programs_new` por frame; `shader_failed` por ventana.
- Firmas:
  `[GLITCH] f<frame> shader-failed n=<k> causa?=glsl-divergente|binario-rancio`
  (acompaña al `[GLES] shader failed` existente con contexto de frame)
  `[GLITCH] f<frame> program-churn new=<k> draws=<N> causa?=escena-nueva|streaming-compilando`
  (solo si `new ≥ 3` en un frame: compilar 3+ programas en un frame ≈ hitch
  que se confunde con pop-in)
- Coste: 0 medible (camino frío). 0 llamadas GL nuevas.
- Falsificador barato: `timeout 20 grep -c 'shader failed|framebuffer incomplete|dsy shader' logcat`
  (en `round2-gameplay.log` fue 0/0/0, `audit2/06:18-26`). La sonda lo automatiza
  por frame/ventana.
- Headless: contar `programs_new` simulando la secuencia de `ShaderKey` del
  log (`vs/ps/stage_count` de `[DRAW]` `:1605-1619`): picos al entrar a escena
  nueva, 0 en escena estable. Sin GL (hash de keys puro, `ff.hpp:225-248`).
- Toca macOS: NO.
- Poder discriminante: ALTO para separar **pop-in/hitch por compilación**
  (churn + fps hundido + `tex_uninit` limpio) de **glitch de estado**
  (churn 0 + alguna otra sonda gritando). Además vigila la hipótesis
  "binario semánticamente viejo" (ya mitigada con versión de caché `:274`):
  si `shader_failed` o churn explotan tras update de driver → caché rancia.

## 3. Formatos EXACTOS de línea (logcat, tag `MacAndreas`)

Reglas: `frame` = `frame_ + 1` (el que ya usan `[CLEAR]` `:618` y `[DRAW]`
`:1605`, 1-based visible). Solo anomalías emiten `[GLITCH]`; el estado sano
emite SOLO el heartbeat `[DIAG]` cada 10 s. Nada por frame, nada por draw,
nada binario, nada PNG.

```text
[GLITCH] f<frame> stencil-imbalance incr=<I> decr=<D> (w:<Iw>/<Dw>) sdraws=<S> draws=<N> causa?=<txt>
[GLITCH] f<frame> uninit-mip samples=<k> draws=<N> causa?=<txt>
[GLITCH] f<frame> state-lie field=<f> cache=<c> gl=<g> checks=<C> causa?=<txt>
[GLITCH] f<frame> stencil-clear-dropped n=<k> causa?=<txt>
[GLITCH] f<frame> stencil-clear-depth0 n=<k> z=0 causa?=<txt>
[GLITCH] f<frame> ring-wrap ring=<v|i|u> wraps=<k> causa?=<txt>
[GLITCH] f<frame> ring-fence-wait ring=<v|i|u> r=<timed-out|failed> causa?=<txt>
[GLITCH] f<frame> nan-uniform bind=<1|3> floats=<n> causa?=<txt>
[GLITCH] f<frame> shader-failed n=<k> causa?=<txt>
[GLITCH] f<frame> program-churn new=<k> draws=<N> causa?=<txt>
```

Heartbeat (UNA línea cada 10 s, en `report_progress()` `:1647-1664`, junto al
`[GLES] fps` existente —no lo reemplaza—; todos son deltas de la ventana
salvo `prog`/`cache` que son totales):

```text
[DIAG] f<frame> fps=<f> draws=<N> sdraws=<S> incr=<I> decr=<D> clr_ok=<C> clr_drop=<d> d0=<z> uninit=<u> lies=<l>/checks=<C> wraps=<v>/<i>/<u> timeouts=<v>/<i>/<u> nan=<n>/up=<U> churn=<p> prog=<P> cache=<H> fails=<F> hidden=<h>
```

Ejemplo concreto (ventana sana de 10 s a ~20 fps en partida):

```text
[DIAG] f2400 fps=19.8 draws=20113 sdraws=5280 incr=2580 decr=2580 clr_ok=120 clr_drop=0 d0=0 uninit=0 lies=0/checks=1 wraps=0/1/0 timeouts=0/0/0 nan=0/up=184422 churn=0 prog=74 cache=74 fails=0 hidden=0
```

## 4. DIFFs MÍNIMOS (propuestos, NO aplicados; todos solo `renderer_gles.cpp`)

### D-a (balance stencil): `draw()` + `present()`

Archivo `host/src/gfx/renderer_gles.cpp`, funciones `GlesRenderer::draw`
(`:666`) y `GlesRenderer::present` (`:881`).

Antes (`:729-731` + `:770`):
```cpp
        apply_depth_stencil(c);
        ...
        ++draws_;
```

Después:
```cpp
        apply_depth_stencil(c);
        if (c.depth_stencil.stencil) {
            ++diag_.stencil_draws; ++diag_.draws_frame;
            uint8_t ops[6] = {c.depth_stencil.front.fail, c.depth_stencil.front.depth_fail,
                              c.depth_stencil.front.pass, c.depth_stencil.back.fail,
                              c.depth_stencil.back.depth_fail, c.depth_stencil.back.pass};
            bool ii = false, dd = false, iw = false, dw = false;
            for (uint8_t o : ops) { ii |= (o == 4); dd |= (o == 5); iw |= (o == 7); dw |= (o == 8); }
            // Front==back en este juego (d3d9.cpp:1135-1140): cuenta lógica por draw.
            if (iw) ++diag_.incr_wrap; else if (dw) ++diag_.decr_wrap;
            else if (ii && !dd) ++diag_.incr; else if (dd && !ii) ++diag_.decr;
            else if (ii && dd) { ++diag_.incr; ++diag_.decr; }  // two-sided real futuro
        } else { ++diag_.draws_frame; }
        ...
        ++draws_;
```

Antes (`:881-896`): evaluar tras `show()`/`close_ring_frame()`, antes de
`report_progress()`:
```cpp
        close_ring_frame();
```

Después (mismo sitio):
```cpp
        close_ring_frame();
        if (diag_.incr != diag_.decr)  // I-4/5 saturados cuentan como par si ambos usan 4/5
            std::fprintf(stderr, "[GLITCH] f%llu stencil-imbalance incr=%llu decr=%llu ...\n", ...);
        diag_win_ += diag_; diag_ = {};
```

### D-d (clears): `clear()` (`:611`)

Antes (`:613-615`):
```cpp
        bool want_stencil = (flags & d3d::clear::stencil) && depth_;
```

Después (conservando el comportamiento; solo cuenta el motivo del descarte):
```cpp
        bool stencil_req = (flags & d3d::clear::stencil) != 0;
        bool want_stencil = stencil_req && depth_;
        if (stencil_req && !depth_) ++diag_.clear_stencil_dropped;
        if (stencil_req && depth_ && z == 0.0f) ++diag_.depth0_stencil_req;
        if (want_stencil) ++diag_.clear_stencil_ok;  // ventana; el por-frame sale de diag_
```

### D-e (ring): `Ring::write()` (`:1112`) + `Ring::wait()` (`:1077`)

Antes (`:1117-1120` y `:1078-1082`):
```cpp
            size_t at = (used + align - 1) & ~(align - 1);
            if (at + bytes > size) { at = 0; ++lap; ... }
```
```cpp
            if (r == GL_TIMEOUT_EXPIRED || r == GL_WAIT_FAILED) {
                std::fprintf(stderr, "[GLES] stream ring fence wait %s\n", ...);
```

Después:
```cpp
            if (at + bytes > size) { at = 0; ++lap; ++diag_ring_wraps(this); ... }
```
```cpp
            if (r == GL_TIMEOUT_EXPIRED || r == GL_WAIT_FAILED) {
                ++diag_ring_timeouts(this);
                std::fprintf(stderr, "[GLES] stream ring fence wait %s\n", ...);
```
(`diag_ring_wraps/timeouts`: comparan `this` con `&vertex_/index_/uniform_ring_`
para el índice 0/1/2; o mejor: un `uint8_t ring_id` miembro de `Ring`
inicializado en el ctor —1 línea por `init()`— y `diag_.ring_wraps[id]++`.
Riesgo macOS cero.)

### D-f (NaN): `uniform()` (`:1157`)

Antes (`:1159-1163`):
```cpp
        if (b.lap == uniform_ring_.lap && ...) return;
        GLintptr at = uniform_ring_.write(data, size, ubo_align_);
```

Después:
```cpp
        if (b.lap == uniform_ring_.lap && ...) return;
        ++diag_.uniform_uploads;
        if (binding == 1 || binding == 3) {
            const float* f = static_cast<const float*>(data);
            size_t n = size / 4;
            for (size_t i = 0; i < n; ++i)
                if (!std::isfinite(f[i])) { ++diag_.nan_uniforms; break; }
        }
        GLintptr at = uniform_ring_.write(data, size, ubo_align_);
```
(Requiere `<cmath>`; el `break` acota a 1 `++` por UBO corrupto. Muestreo
opcional 1/8 si el perfilado lo pide.)

### D-g (programas): `program_lookup()` (`:1179`)

Antes (`:1184-1186` y `:1204-1212`):
```cpp
        if (auto it = programs_.find(k); it != programs_.end()) return it->second;
        ...
            } else { store_cached_program(h, p); }
        programs_[k] = p;
```

Después:
```cpp
        if (auto it = programs_.find(k); it != programs_.end()) return it->second;
        ++diag_.programs_new;  // programa genuinamente nuevo este frame
        ...
            if (!p) { ++diag_.shader_failed; std::fprintf(...); }
            else { store_cached_program(h, p); }
        programs_[k] = p;
```

### D-c (auditoría muestreada): `report_progress()` (`:1647`)

Añadir al final del `if (10 s)` (`:1653-1663`), tras el `[GLES] fps` existente:
```cpp
            audit_state_gl();  // ~10 glGet*, ++state_checks/lies; emite [GLITCH] solo si lies>0
            std::fprintf(stderr, "[DIAG] f%llu fps=... ...\n", ...);  // formato §3
            diag_win_ = {};
```
(`audit_state_gl()` compara lo listado en §2(c); ~30 líneas nuevas, 0 en camino
caliente.)

### D-b (uninit-mip): `GpuTexture` (`:53`) + `upload()` + `draw()`

```cpp
// GpuTexture: + uint32_t uploaded_mask = 0;
```
`upload()`: tras el `glTexSubImage2D` exitoso, `t->uploaded_mask |= 1u << level;`
`generate_mipmaps()`: `t->uploaded_mask = ~0u;`
`draw()` (en el bucle de stages `:710-728`): si `t->info.levels>1 &&
samplers[i].mip>=1 && !(t->uploaded_mask & required_bits)` → `++diag_.tex_uninit_sample`
(una vez por draw). `create_texture()`: `uploaded_mask=0`.
Coste memoria: +4 B por textura.

## 5. Validación headless Linux SIN dispositivo (cada sonda)

1. `DiagCounters` es POD sin GL: compila en Linux con `g++ -std=c++20 -fsyntax-only`
   o un harness que la incluya. Tests (estilo `tests/gfx/*`, 24 tests listados
   en `ctest --preset linux-dev -N`):
   - (a): secuencia B-01 (23+23+1/frame × 6) → sin firma; quitar 1 DECR → firma.
   - (d): matriz `flags×depth×z` con los 2 casos reales del log
     (`flags=1/depth=0` OK, `flags=6/depth=1/z=1` OK) + 2 rotos → 2 firmas.
   - (e): escenario F0…F5 de `docs/audit/05:72-98` con fences falsos → el
     `wait_for()` actual drena todo el lap (el bug drenaba 1); asserts.
   - (b/f/g): máscara de niveles, scan `isnan/isinf`, churn de keys del log.
2. Validación contra logs EXISTENTES sin hardware (solo `timeout` + `grep`):
   `round2-gameplay.log` (8763 líneas, partida real) debe dar: 0 firmas (a),
   0 (d), 0 `shader failed`/`framebuffer incomplete` (g), y el heartbeat
   simulado (script Python que agregue `[DRAW]`/`[CLEAR]` por frame) debe
   reproducir 129/129 + 6 quads. Si el simulador y la sonda discrepan en esos
   logs, la sonda está mal —sin tocar el teléfono—.
3. Coste verificado sin dispositivo: el harness mide `++`/branches por draw
   simulado (objetivo: < 0,05 ms/frame a 1000 draws en x86; en Adreno 619 el
   coste relativo es menor porque el frame dura 40–90 ms a 11–25 fps).
   `glGet*` de (c) NO se mide en Linux (drivers distintos); se acota por
   diseño (10 lecturas / 600 frames).

## 6. Tabla de decisión (una sola sesión futura, con las sondas dentro)

| Lo que grita (y lo que calla) | Conclusión |
|---|---|
| `stencil-imbalance` o `stencil-clear-dropped` (+ parpadeo) | **Sombra**: volumen roto o stencil rancio ese frame. Cómplice: `ring-wrap/fence-wait` del mismo frame → ring; si no → B-06 fp32 / B-05 viewport. |
| `ring-wrap` (anillo `i`) o `ring-fence-wait` + ráfaga de 1 frame | **Cosa suelta transitoria**: sobrescritura/stall (R-03). Si `timeouts=0` siempre → R-03 inactivo. |
| `uninit-mip` fijo + `churn=0` + fps estable | **Cosa suelta estable**: nivel jamás subido (asset ausente F2/F4/F6 o D-02 degradado). Si pica 1–2 frames al girar → streaming tardío F1/F3. |
| `nan-uniform` | **Global** (luces/fog/wvp): fuera de stencil; revisar guest (trap-nan) y `build_uniforms` (`ff.cpp:470-532`). |
| `program-churn` + hitch, resto limpio | **Pop-in por compilación**, no glitch de estado (calentar caché `MA_SHADER_CACHE` o precargar escena). |
| TODO callado pero glitch visible a simple vista | **Fuera del renderer**: pop-in F1/F3 (I/O), culling por settings (`shadow=1/view=0`), o B-06/B-05 (fp32/viewport). La ausencia de firmas ES el diagnóstico (exoneración). |
| `state-lie` | Regresión de caché (S-01/S-02 reintroducido). Prioridad máxima aunque sea 1 línea: la invariante se rompió. |

## 7. Cierre: la propuesta más barata que aun discrimina las causas residuales

**Aplicar solo D-a + D-d + D-e(contadores) + heartbeat `[DIAG]` en
`report_progress()`. Diferir D-b, D-c, D-f, D-g a segunda oleada.**

- Por qué este subconjunto: (a) y (d) cubren **sombra-parpadeo** con 0 llamadas
  GL y < 0,01 ms/frame; (e) cubre **cosa-suelta transitoria** con 2 `++` en
  eventos raros (coste 0 en el caso común); el heartbeat reutiliza el
  `report_progress()` que YA corre cada 10 s (`:1647-1664`). Total estimado:
  < 10 branches/frame + 1 línea de log/10 s + líneas `[GLITCH]` solo ante
  anomalía. Respeta el veto post-19:57 (nada por frame, nada por draw, nada de
  8 MB, nada de PNG).
- Qué discrimina con solo eso:
  1. `stencil-imbalance`/`stencil-clear-dropped` gritan → causa stencil
     (volumen/clear) — familia **sombra**.
  2. `ring-wrap`/`ring-fence-wait` gritan (o correlacionan con el frame del
     glitch) → causa ring/stall — familia **cosa suelta transitoria**.
  3. Todo callado + glitch visible → **ni stencil ni ring**: por eliminación,
     pop-in/LOD tardío (F1/F3, se confirma con `[FILE]`+fps de
     `audit2/08:66-83`), enmascaramiento por settings
     (`shadow_distance=1/view_distance=0`, `audit2/11:44-50`), o precisión
     fp32 en movimiento (B-06, test de cámara estática vs movimiento
     `audit2/06:104-111`). La exoneración también es diagnóstico.
- Segunda oleada (solo si la primera deja "todo callado + glitch"):
  D-f (NaN, ~1 µs/miss) antes que D-b (uninit-mip, +4 B/textura), porque un NaN
  explica corrupción global con menos código; D-g (churn) junto con D-f;
  D-c (auditoría GL) la última, como red de regresión permanente.
- Toca macOS: NO en ningún diff (todo `host/src/gfx/renderer_gles.cpp`;
  `renderer_metal.mm`, `d3d9.cpp`, `ff.*`, manifests intactos).
- Validación sin hardware: §5 (harness POD + re-juego de `round2-gameplay.log`
  con `grep`/`timeout`); en el teléfono solo se lee logcat, nunca se pide
  interacción nueva.
