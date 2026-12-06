# Revisión fresca del diff RECIENTE (guarda pow, clear de depth, Ring, debug, dsy)

Fecha: 2026-12-05. Rol: subagente de investigación, revisión independiente y fresca.
Repo: `/home/jesus/.src/MacAndreas` (port a Android ARM64; todo el trabajo SIN COMMIT).
Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, GLES 3.2.
Backend conocido-bueno: `host/src/gfx/renderer_metal.mm` (macOS/Metal).
Backend Android: `host/src/gfx/renderer_gles.cpp` (nuevo, sin seguimiento).
Capa compartida: `host/src/gfx/d3d9.cpp`, `ff.cpp`/`ff.hpp`, `sm_msl.cpp`, `sm.hpp`, `formats.cpp`, `bc_decode.cpp`.
Idioma: español.

Restricciones respetadas: NO se ha editado ningún archivo existente. NO se ejecutó
`adb`, NO se reinició la app, NO se reconstruyó el APK, NO se instaló nada, NO se tocó
hardware. NO se delegó a otros agentes. Solo lectura con timeout
(`git status/diff`, `grep/sed`, `ctest -N`, compilación local de `test_shadergen`
con `g++`, sin dejar procesos colgados). Solo se crea este archivo nuevo.
No se repite `docs/audit/20-diff-review.md` (F1–F9) ni `docs/shadow-glitch.md`
(H1–H5) ni `docs/d3d9-shared-audit.md` (H-A/H-B/H-C): aquí solo se evalúan los
cambios RECIENTES — guarda `pow`, clear de depth, `Ring::wait_for`,
`debug_callback` y contador `dsy` — más su corrección, regresiones, rendimiento
y riesgos.

## 0. Base verificada y evidencia usada

- `git status --short`: 37 archivos modificados + ~70 nuevos sin seguimiento
  (`android/`, `host/src/gfx/renderer_gles.cpp`, `docs/audit/`, `tests/gfx/`,
  `host/src/gfx/bc_decode.*`, `host/src/platform/*android*`, tests nuevos).
  Nada del port está en commit (verificado por lectura).
- `git diff -- host/src/gfx/ff.cpp host/src/gfx/ff.hpp host/src/gfx/sm_msl.cpp host/src/gfx/sm.hpp host/src/gfx/renderer_metal.mm host/src/gfx/d3d9.cpp tests/CMakeLists.txt`:
  la capa compartida añade `sm::Lang {msl, glsl}` (`sm.hpp:207`), parámetros con
  defecto `Lang::msl` (`ff.cpp:709,857`, `sm_msl.cpp:710,717`, `sm.hpp:208-209`),
  `GlslSources generate_glsl` (`ff.hpp:267-272`, `ff.cpp:1074-1157`),
  `create_platform` (`d3d9.cpp:2935`, `renderer_metal.mm:1471`,
  `renderer.hpp:155`). `renderer_gles.cpp` es archivo nuevo (1734 líneas):
  no sale en `git diff`, se leyó directamente.
- Logs reales permitidos: `/tmp/opencode/round2-gameplay.log` (8763 líneas,
  partida real: 74 programas, 264 draws con `st=1`, 12–25 fps, capturas en
  frames 1785–1787 y 2085–2087), `/tmp/opencode/round2-verify.log` (menú,
  60 fps, 4 programas), `fixes-verify.log`, `final-verify.log`.
- Verificación propia ejecutada en Linux (solo lectura + compilación temporal
  en `/tmp/opencode/`, sin tocar el repo):
  `g++ -std=c++23` compila `ff.cpp`, `sm.cpp`, `sm_msl.cpp` y enlaza
  `tests/gfx/test_shadergen.cpp` sin errores;
  `--check-pow-guard` → `pow(0,0) guard in 4 GLSL expressions; MSL unchanged`
  (exit 0); `--dump-msl` → 66 keys, 0 vacías; `grep "== 0.0 ? 1.0"`
  sobre las 66 MSL → 0 apariciones (MSL sin guarda: byte-idéntica en ese eje);
  `--check-glsl` con `/usr/bin/glslangValidator` → `66 keys, 0 GLSL failures`
  (exit 0). `ctest -N` en este entorno da 0 tests (sin preset `linux-dev`);
  no se ejecutó ninguna suite del proyecto.

## 1. R1 (confianza ALTA, CORRECTO con cobertura limitada): `guarded_pow` solo-FF

- Original Metal/macOS: `ff_vertex` emitía `pow(max(dot(N,H),0.0), u.mat_power.x)`
  y `pow(max((rho-L.p1.z)/max(L.p1.y-L.p1.z,1e-6),0.0), L.p0.y)` para especular
  FF y spot (`ff.cpp:795-805` hoy en rama MSL). MSL define `pow(0,0)==1.0`.
- Android hoy: `ff.cpp:765-772` introduce `guarded_pow(base,exp)` que en
  `Lang::glsl` genera `((exp) == 0.0 ? 1.0 : pow(base, exp))` y en `Lang::msl`
  genera el `pow` plano. `generate_msl` (`ff.cpp:927-968`) llama
  `ff_vertex(k)`/`ff_fragment(k)` sin argumento → defecto `Lang::msl` → MSL
  intacta. `generate_glsl` (`ff.cpp:1086-1091`) pasa `Lang::glsl` explícito.
  Verificado: 0 guardas en las 66 MSL volcadas; `gfx.pow_guard`
  (`tests/gfx/test_shadergen.cpp:333-366`, registrado en
  `tests/CMakeLists.txt:113`) afirma ambas direcciones (falla si falta la
  guarda en GLSL o si aparece en MSL) y pasa con 4 expresiones; el corpus
  (`test_shadergen.cpp:167-296`) incluye clave con direccional+punto+spot,
  `specularenable=1`, `localviewer=1` (`:217-246`), que es la que aporta los
  4 `pow` (2 exprs × ¿2 keys? con/sin cubo). En partida real `light=1` en
  4522/6242 draws (`round2-gameplay.log`), luego la guarda SÍ se ejecuta en
  escena, no es solo corpus.
- Correcto: el ternario está parentizado (`((exp)==0.0 ? ...)`), respeta
  precedencia en `att *= spot` y `ls += att * ... * L.specular.rgb`; `base`
  ya es `max(...,0.0)` así que `pow(0,y>0)==0` sigue definido y solo se
  cortocircuita el caso indefinido `pow(0,0)`. Comparar el exponente con
  `== 0.0` exacto es lo pedido (el uniforme `u.mat_power.x` / `L.p0.y` es
  0.0 exacto cuando el juego lo pone a 0; no hay epsilon que inventar).
- Síntoma esperado si faltara: especular/spot NaN dispersos (píxeles blancos o
  negros de un frame, "cosas sueltas" brillantes) solo cuando potencia o
  falloff son exactamente 0 y la base también es 0. Con la guarda: desaparece
  esa familia; sin regresión visual en el resto.
- Límite real (no es defecto introducido, es cobertura): la guarda cubre SOLO
  FF. La ruta programable `sm_msl.cpp:543` (`case op::pow`) emite
  `pow(abs(x), y)` sin guarda de exponente cero → `pow(0,0)` programable sigue
  NaN en Adreno y 1.0 en Metal. `op::lit` (`sm_msl.cpp:527-531`) sí está a
  salvo por su ternario (`x>0 && y>0 ? pow : 0`), como documenta el propio
  test (`test_shadergen.cpp:336-337`); `op::pow` no tiene ese ternario.
  El corpus no incluye ningún `pow` programable, así que `gfx.pow_guard` no
  lo vigila. Hoy es latente (0 `shader failed` en la partida), pero el primer
  `vs/ps` con `pow r0, r1` y ambos cero divergirá entre backends.
- Falsificador barato (sin dispositivo, ya ejecutable): el aquí ejecutado —
  `test_shadergen --check-pow-guard && test_shadergen --check-glsl`
  (cubre lo FF). Para `sm::pow`: `grep -rn "op::pow" host/src/gfx/` +
  añadir un `pow_vs` mínimo al corpus (dos tokens `pow`) y extender
  `--check-pow-guard` a `generate_glsl` de esa key.
- Diff mínimo exacto (SOLO si se decide cubrir `sm::pow`; toca archivo
  compartido pero rama solo-GLSL, macOS debe evitarse → condicionar a
  `glsl_` como ya hace el resto):
  archivo `host/src/gfx/sm_msl.cpp`, función `Translator::...` zona
  `case op::pow` (`:543`). Antes:
  ```cpp
  case op::pow: write(s, in, std::format("pow(abs({}), {})", src(a), src(in.src[1]))); break;
  ```
  Después:
  ```cpp
  case op::pow: write(s, in, (glsl_ ? std::format("(({1}) == 0.0 ? 1.0 : pow(abs({0}), {1}))", src(a), src(in.src[1])) : std::format("pow(abs({}), {})", src(a), src(in.src[1])))); break;
  ```
  Riesgo macOS: **ninguno por construcción** (rama `glsl_` inalcanzable con
  `Lang::msl` por defecto); exigir `test_shadergen --check-glsl` antes de
  mergear por tocar archivo compartido. Si no se quiere tocar `sm_msl.cpp`
  ahora: documentar como conocido y no bloquear.

## 2. R2 (confianza ALTA): cero-init de depth correcta en formato, muda ante fallo

- Original Metal/macOS: texturas frescas a cero en la práctica
  (`MTLStorageModeShared`; D-02 de `gles-vs-metal.md`).
- Android hoy: `GlesRenderer::create_texture`
  (`renderer_gles.cpp:435-484`). Rama color (`:463-474`): `glTexStorage2D`
  + bucle `clear_tex_image_` por nivel (`:469-473`) con `GL_RGBA` /
  `GL_UNSIGNED_BYTE` — válido para `GL_RGBA8`. Rama depth (`:451-462`):
  `glTexStorage2D(..., GL_DEPTH24_STENCIL8, ...)` (`:452`) + clear del nivel 0
  con `GL_DEPTH_STENCIL` / `GL_UNSIGNED_INT_24_8` (`:459-461`, H-1/17).
  El par formato/tipo es el único válido para `DEPTH24_STENCIL8` según
  GLES 3.2, y el nivel único es correcto (depth se crea con `1` nivel en
  `:452`). Para cubos, `glClearTexImage` sobre el nombre de textura limpia
  todas las caras (correcto, sin bucle por cara).
- Defecto: la llamada es muda. `clear_tex_image_` es `void`; si el driver
  rechaza el clear de depth-stencil (`INVALID_OPERATION` en algunos Adreno
  para depth vía EXT) o si la extensión falta (`clear_tex_image_==nullptr`
  en `:409`, log `:410`), la textura queda indefinida y NADIE lo grita:
  ni `glGetError`, ni `fprintf`, ni contador. La rama color tiene el mismo
  `if (clear_tex_image_)` sin `else` (F3 de `20-diff-review.md` sigue
  vigente), y la rama depth ni siquiera tiene el `else` documental.
  En el V2244 la extensión existe (`round2-gameplay.log`: `GL_EXT_clear_texture
  available`), así que el fix actúa en este teléfono; en otro Adreno sin la
  extensión vuelve el D-02/depth-basura sin diagnóstico.
- Síntoma esperado: si el clear de depth falla en silencio, stencil/depth
  ruidoso en los PRIMEROS frames tras crear el raster de sombra (luego los
  clears periódicos `flags=6` lo estabilizan: "parpadea al cargar y se
  calma"). Con la extensión presente: ningún síntoma (caso actual).
- Falsificador barato (una sola corrida, sin rebuild): `logcat | grep -E
  "GL_EXT_clear_texture|GL error|framebuffer incomplete"` — la primera línea
  la emite el ctor (`:410`); la segunda la emite SIEMPRE ahora el
  `debug_callback` (`:254-262`, ver R4). En `round2-gameplay.log`: extensión
  `available`, 0 `GL error`, 0 `framebuffer incomplete` → R2 actúa y no falla
  en ESTE dispositivo/escena. Si en otro teléfono sale `absent` o un
  `GL error` tras crear depth, R2 es la causa residual.
- Diff mínimo exacto (solo `renderer_gles.cpp`, `create_texture` zona
  `:459-462`; macOS intacto — archivo no compilado allí):
  Antes:
  ```cpp
  if (clear_tex_image_) {
      static const uint8_t zero[4] = {0, 0, 0, 0};
      clear_tex_image_(t->tex, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, zero);
  }
  ```
  Después:
  ```cpp
  if (clear_tex_image_) {
      static const uint8_t zero[4] = {0, 0, 0, 0};
      clear_tex_image_(t->tex, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, zero);
      if (GLenum e = glGetError(); e != GL_NO_ERROR) {
          std::fprintf(stderr, "[GLES] depth clear failed (0x%x)\n", e);
      }
  } else {
      std::fprintf(stderr, "[GLES] depth texture without GL_EXT_clear_texture\n");
  }
  ```
  Riesgo macOS: **ninguno**. Coste Android: un `glGetError` por textura de
  profundidad creada (raras: backbuffer-depth + rasters de shadow/mirror);
  despreciable frente a `glTexStorage2D`.

## 3. R3 (confianza MEDIA-ALTA): `Ring::wait_for` drena de más + `glFinish` convierte corrupción en hitch

- Original Metal/macOS: renombra buffers (orphan) ante presión; nunca
  sobrescribe datos en vuelo.
- Android hoy: `Ring` (`renderer_gles.cpp:1045-1141`), tres anillos de
  32 MB (`:395-397`, R-02) con `EXT_buffer_storage` persistente en el V2244
  (`round2-gameplay.log`: `persistent mapping`). `Ring::wait`
  (`:1072-1078`, R-03): `glClientWaitSync(..., 2s)`; si expira o falla,
  `fprintf` + `glFinish()` ("nunca sobrescribir datos en vuelo").
  `Ring::wait_for` (`:1089-1105`, R-01): drena TODOS los fences del lap
  anterior (`:1097-1102` hace `pop()` incondicional para `f.lap+1==lap`,
  ignorando `end`), y `close_frame` (`:1132-1140`) limita a 8 fences por
  anillo (el `pop()` de purga también espera).
- Evaluación: la dirección es correcta (seguridad antes que rendimiento) y
  en la partida NO se dispara (1 sola línea `stream ring` es el anuncio de
  32 MB del arranque; 0 `fence wait` en `round2-gameplay.log`). Pero el
  drenado ignora `end` a propósito ("el high-water no es el rango tocado",
  `:1097-1098`): ante un wrap espera hasta 8 fences × 2 s en el hilo de
  juego. Con anillos de 32 MB los wraps son raros (bien), pero cuando ocurren
  bajo streaming intenso (paginación TXD + volúmenes UP por `vertex_ring_` en
  `:694` y `:801`) el hilo puede pararse segundos: convierte una corrupción
  de un frame ("cosas sueltas" un instante) en un hitch de segundos
  (fácil de confundir con "parpadeo" si el pacing cae a 30 con
  `frame_limit=30`). El `glFinish()` tras 2 s agrava el stall (drena TODO el
  pipeline en vez de orfanar el anillo).
- Síntoma esperado: NADA en carga normal (caso actual); bajo pico de
  streaming, hitch esporádico no reproducible por escena, distinto del
  parpadeo rítmico de stencil.
- Falsificador barato: `logcat | grep "stream ring fence wait"` (línea
  `:1075`). Hoy 0 → R3 descartado para la sesión actual. Si aparece, R3 es
  la causa del hitch de esa sesión.
- Diff mínimo exacto (solo `renderer_gles.cpp`, `Ring::wait`/`write`;
  macOS intacto):
  Antes (`:1072-1078` + sobrescritura tras timeout):
  ```cpp
  static void wait(GLsync sync) {
      GLenum r = glClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, 2'000'000'000ull);
      if (r == GL_TIMEOUT_EXPIRED || r == GL_WAIT_FAILED) {
          std::fprintf(stderr, "[GLES] stream ring fence wait %s\n", r == GL_TIMEOUT_EXPIRED ? "timed out" : "failed");
          glFinish();  // never overwrite ring data the GPU may still read
      }
  }
  ```
  Después (orphan del anillo en vez de `glFinish` global; esqueleto, solo
  Android):
  ```cpp
  // wait() devuelve bool; en timeout write() orfana ESTE anillo
  // (glBufferData(SIZE,nullptr,STREAM_DRAW)+rebase de used/lap) en vez de
  // glFinish(), y cuenta el evento. El draw actual se salta o se reintenta
  // en el anillo fresco: un stall menor frente a 2 s + Finish global.
  ```
  Riesgo macOS: **ninguno**. Nota: con 32 MB el orphan es raro y barato;
  no tocar `d3d9.cpp`/Metal.

## 4. R4 (confianza MEDIA, CORRECTO): `debug_callback` ya no silencia errores

- Original: `debug_callback` (`renderer_gles.cpp:254-269`) con tope de 64
  tragaba errores reales tras las docenas de `Namespace collision`/`Packing
  allocations` de Adreno.
- Hoy: `if (type == GL_DEBUG_TYPE_ERROR) { fprintf(...); return; }` (`:260-263`)
  SIEMPRE registra errores sin consumir el presupuesto de 64, y omite
  `NOTIFICATION` (`:264`). Verificado en `round2-gameplay.log`: 0 `GL error`,
  0 `shader failed`, 0 `framebuffer incomplete`, con ~20 `debug message`
  de Adreno (colisión/packing) correctamente acotados. El fix es el pedido
  (D-18/D-21/D-22/D-02/H-1/R-01/R-02/R-03 + este) y no introduce regresión:
  0 `fprintf` extra en sesión limpia.
- Residual (F9 de `20-diff-review.md` sigue vigente, no es nuevo): el callback
  sigue incondicional (`glEnable(GL_DEBUG_OUTPUT)` + `glDebugMessageCallback`
  en `:371-372` sin gate de env). En sesión limpia cuesta ~0; con driver
  parlanchín son `fprintf` en el hilo de juego. No explica sombras.
- Falsificador barato: el ya hecho — `grep -c "GL error"` en cada corrida.
  Hoy 0 en partida, 0 en `round2-verify/fixes-verify/final-verify`.
- Diff mínimo exacto (solo `renderer_gles.cpp:371-372`, ctor; macOS intacto):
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
  Riesgo macOS: **ninguno**. Mantener SIEMPRE el registro de errores cuando
  el callback está activo (el fix actual), solo gating del enable.

## 5. R5 (confianza MEDIA): contador `dsy` falsifica G-01 solo para la escena corrida

- Original/motivación: G-01 (signo de `dFdy` invertido por el espejo Y).
- Hoy: `program_lookup` (`renderer_gles.cpp:1182-1189`) busca `"dfdy("` en
  ambas etapas y `fprintf("[GLES] dsy shader #%d")`. El generador `sm`
  emite minúsculas `dfdx(`/`dfdy(` (`sm_msl.cpp:565-566`) con preámbulo
  `#define dfdy dFdy` (`ff.cpp:984`), así que la subcadena es exacta y el
  preámbulo (`#define dfdy dFdy`, sin paréntesis) no da falso positivo.
  En `round2-gameplay.log`: 0 `dsy shader` con 74 programas → ningún shader
  con `dsy` en ESA partida → G-01 falsificada para esa escena (correcto).
- Límites (no invalidan el falsificador, acotan su alcance):
  1. Solo mira `dfdy(`, no `dfdx(`: un `dsx` no se cuenta (para G-01, que es
     solo `dsy`, es lo pedido; documentarlo).
  2. Cuenta compilaciones de programas nuevos (`program_lookup`), no draws;
     con caché de disco (`MA_SHADER_CACHE`, `GameActivity.java:218`) el
     programa cacheado SÍ se cuenta (el check va antes de `load_cached`),
     pero una key ya vista en el proceso no (early-return en `:1164-1171`).
     En la práctica: 74 programas contados una vez → correcto por proceso.
  3. Solo cubre la escena corrida (partida vs menú: 74 vs 4 programas). Un
     `dsy` en agua/espejos de otra zona no queda falsificado.
- Falsificador barato: el ya hecho (`grep -c "dsy shader"` por corrida).
  Para cerrar G-01 global: repetir la misma búsqueda en una corrida que pase
  por agua/reflectores (los usuarios de `dsx/dsy` típicos) o `grep -rn
  "op::dsy" host/src/gfx/` + corpus `math_vs` (hoy `math_vs` en
  `test_shadergen.cpp:146-165` cubre `slt/sge/expp/logp/lit/frc` pero NO
  `dsx/dsy`; añadirlos al corpus haría el falsificador estático).
- Diff mínimo exacto (solo `renderer_gles.cpp:1186-1189` + opcional corpus;
  macOS intacto):
  ```cpp
  // Opción mínima: documentar que el contador es solo-dfdy y por-programa,
  // o ampliar a dfdx( si se quiere falsificar dsx también:
  if (src.vertex.find("dfdy(") != npos || src.fragment.find("dfdy(") != npos ||
      src.vertex.find("dfdx(") != npos || src.fragment.find("dfdx(") != npos)
  ```
  Riesgo macOS: **ninguno**.

## 6. R6 (confianza MEDIA-BAJA): costes aceptados — 32 MB, zero-init por nivel, `State` reset

- R-02 (`:395-397` anillos 32/32/32 MB + anuncio `:398-399`): con mapeo
  persistente (`EXT_buffer_storage` en el V2244) el wrap es raro; memoria
  +80 MB virtuales aprox. frente a 8 MB (bien en un 619 con 6–8 GB).
  Sin mapeo (fallback `glBufferSubData`, inviable 1.8–2.0 fps y retirado)
  el coste sería distinto, pero en este teléfono no aplica.
- D-02/H-1 (`:469-473` bucle por nivel + `:459-461` depth): stall de subida
  en creación masiva de texturas (niveles × `glClearTexImage`). En la
  partida el fps cae de 59.6 (menú, 4 programas) a 11–25 (partida, 74
  programas) — la caída correlaciona con programas/draws (50→74) más que
  con clears, pero re-medir tras igualar defaults (F1 de `20-diff-review.md`)
  sigue pendiente. No es causa de forma incorrecta.
- D-18 (`draw_light_pools :806-814` + `show() :1543-1559`): el `glColorMask(ALL)`
  antes del `state_=State{...}` es correcto (invariante caché==GL); el reset
  total re-emite binds de más (F2 ya lo tasa como jank nocturno, no glitch).
  Sin cambios desde la revisión anterior; no se re-abre.

## 7. R7 (confianza BAJA, cosmético): `usage` no lista `--check-pow-guard`

- `tests/gfx/test_shadergen.cpp:414` imprime
  `usage: test_shadergen --dump-msl DIR | --check-glsl` pero el binario
  acepta `--check-pow-guard` (`:333`) y `--dump-msl` (`:321`). Solo
  confunde CI/manual. Falsificador: ejecutar sin args.
- Diff mínimo (solo `tests/gfx/test_shadergen.cpp:414`, herramienta Linux;
  sin efecto en runtime macOS/Android):
  Antes: `usage: test_shadergen --dump-msl DIR | --check-glsl`
  Después: `usage: test_shadergen --dump-msl DIR | --check-glsl | --check-pow-guard`
  Riesgo macOS: **ninguno** (test desktop).

## 8. Evidencia de hardware que sostiene esta revisión (lectura, sin re-análisis)

- `round2-gameplay.log`: 74 programas (todos desde caché salvo el primero),
  6242 `[DRAW]`, 264 con `st=1` = 129 `F(1,7,1,f8)/B(1,7,1,f8)/cull=3`
  (INCR_WRAP, CCW) + 129 `F(1,8,1,f8)/B(1,8,1,f8)/cull=2` (DECR_WRAP, CW) +
  6 `F(1,1,1,f4)/B(1,1,1,f4)/cull=1` (stencil no-op, depth LESSEQUAL).
  El par INCR/DECR con cull opuesto es el two-pass de volúmenes stencil
  (246/249 históricos ≈ 258 actuales; coherente con `CLASSIC_DEFAULTS`
  recortado). `z=1/0/f4` en volúmenes (test ON, escritura OFF, LESSEQUAL),
  `ref=0`, `rm=ff wm=ff`. `blend=1 1/2 op1` en volúmenes.
  `[CLEAR]`: solo `flags=1` (target 128×128, `depth=0`) y `flags=6`
  (depth+stencil 1920×1080, `depth=1`): NINGÚN clear de stencil con
  `depth=0` en los frames capturados → H-C/H-3 falsificadas para esos
  frames (coherente con "falsificado con evidencia real" del encargo).
  0 `GL error` / 0 `shader failed` / 0 `framebuffer incomplete` /
  0 `dsy shader` / 0 `no vertex buffer bound`.
- `pre=1` (262) y `light=1` (4522) confirman que la guarda `pow` FF se ejerce
  en partida; `at=5/7` (alpha test) confirma quads con recorte.
- fps: 59.6 menú → 35.2/25.5/11.3/18.1/12.3/19.8 partida. Caída con mundo
  recortado (F1): la medida NO es comparable con macOS hasta igualar
  `shadow_distance/draw/detail/view`.

## 9. Cierre: las 3 causas más probables de los glitches RESTANTES y cómo distinguirlas con UNA sola corrida

Ordenadas por confianza tras ESTA revisión (después de dar por buenos
guarded_pow-FF, debug-eRRT y cero-init en este teléfono):

1. **Rango/precisión de depth con `shadow_distance` recortado + D24
   (H1/F4 + F1).** Los volúmenes se dibujan (`129+129` INCR/DECR con
   `z=1/0/f4`, depth LESSEQUAL) y el clear es correcto en los frames vistos,
   pero el formato sigue `D24S8` (`renderer_gles.cpp:452`) frente a
   `Depth32Float_Stencil8` de Metal (`renderer_metal.mm:135`), con
   `shadow_distance=1` (F1) enmascarando el rango. Parpadeo de sombras
   lejanas que se calma de cerca = esta causa.
2. **Contenido inicial de depth/stencil o mip no subido en el PRIMER uso
   (R2 residual).** En el V2244 la extensión existe y el clear actúa, pero
   sin comprobación de error un rechazo silencioso del driver deja basura
   hasta el primer `flags=6`. Shimmer/estencil ruidoso SOLO en los primeros
   frames tras crear el raster ("parpadea al cargar y se calma") = esta causa.
3. **Corrupción de un frame por presión del anillo bajo pico de streaming
   (R3 residual).** Sin `fence wait` hoy, pero si aparece bajo carga el
   mecanismo es geometría corrupta UN frame no reproducible por escena
   ("cosas sueltas" un instante, formas incorrectas aleatorias), distinta del
   parpadeo rítmico de (1) y del shimmer inicial de (2).

**UNA sola corrida para distinguirlas** (coordinador, sin rebuild, con la
app actual): misma escena con glitch, defaults igualados por `--es args`
(`--set project2dfx.shadow_distance=4.0 --set project2dfx.draw_distance=1.5
--set project2dfx.detail_distance=1.5 --set project2dfx.view_distance=500`),
`MA_TRACE_TRIGGER` provocando 3 frames con `[DRAW]`+`[CLEAR]`+`[CAPTURE]` en
los frames con glitch, y `logcat | grep -E "dsy shader|GL error|framebuffer
incomplete|stream ring fence wait|GL_EXT_clear_texture|fps,"`:
- Si el parpadeo crece a 4.0 y se calma a 1.0 con `[DRAW]` de volúmenes
  estables (`F/B` y `cull` idénticos entre frames) y sin líneas de error →
  causa (1); el diff dirimente es D32F (`renderer_gles.cpp:452`) medido en
  esa misma escena.
- Si el glitch solo sale en los primeros frames tras cargar y luego se
  estabiliza con los mismos `[DRAW]`, con o sin `depth clear failed` (tras
  aplicar el `glGetError` de R2) → causa (2).
- Si hay `stream ring fence wait` coincidiendo con el frame corrupto (forma
  incorrecta un instante, `[DRAW]` correcto) → causa (3); si no hay esa
  línea en ninguna corrida con glitch, (3) queda falsificada como hoy.
- Si en esa corrida aparece `dsy shader` o `GL error`/`framebuffer incomplete`
  (hoy 0/0/0), la causa es la nueva línea y no (1)–(3).
