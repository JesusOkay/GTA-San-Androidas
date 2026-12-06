# 12 — Caché de binarios de shaders en disco: ¿puede un `.bin` truncado/parcial o un programa 0 producir glitches sin ningún error GL?

> Sub-agente de investigación (solo lectura). Sin adb, sin rebuild, sin tocar
> hardware, sin editar ningún archivo existente. Todo el port Android está SIN
> COMMIT (`git status` muestra `renderer_gles.cpp` como `??` sin trackear y
> `ff.cpp` con 244 líneas cambiadas). Este documento es NUEVO en
> `docs/audit2/` y no repite `docs/shadow-glitch.md`,
> `docs/d3d9-shared-audit.md`, `docs/gles-vs-metal.md` ni los `docs/audit/*.md`
> existentes: los cita por nombre y solo añade el matiz NUEVO donde corresponde.
> Tema asignado: P-07 de `docs/audit/12-tests-perf.md` + H-02 de
> `docs/audit/14-crash-diag.md` → `renderer_gles.cpp:1177-1246` (en la
> numeración actual del fichero sin commit: `program_lookup` en
> `host/src/gfx/renderer_gles.cpp:1174-1208`, `cache_file` en `:1214-1216`,
> `load_cached_program` en `:1218-1248`, `store_cached_program` en
> `:1250-1273`; la deriva de ±10 líneas respecto a la cita `1177-1246` del
> encargo es solo desplazamiento por los fixes D-18/D-21/D-02 ya aplicados).

Lecturas de verificación (todas de solo lectura, con `timeout`):
`git status --porcelain=v1`, `git diff --stat`, `git diff -- host/src/gfx/ff.cpp
host/src/gfx/ff.hpp host/src/gfx/renderer.hpp`, `grep` sobre
`host/src/gfx/renderer_gles.cpp` / `renderer_metal.mm` / `ff.cpp` / `ff.hpp` /
`tests/`, y `/tmp/opencode/round2-gameplay.log` (8763 líneas, partida real:
74 programas, 264 draws con `st=1`, 12–25 fps).

Respuesta corta a la pregunta del encargo, antes del detalle:

- **Un `.bin` truncado o parcial, NO**: `load_cached_program`
  (`renderer_gles.cpp:1218-1248`) rechaza ficheros de ≤4 B (`:1233-1235`),
  comprueba `LINK_STATUS` tras `glProgramBinary` (`:1241-1245`) y, si falla,
  borra el programa y devuelve 0 → `program_lookup` recompila desde GLSL y
  **sobrescribe** el `.bin` corrupto (`:1195-1203`). Autocura en la misma
  sesión. No hay camino disco→píxeles-mal sin error.
- **Un programa 0, SÍ pero solo en la caché EN MEMORIA, nunca en disco**:
  `programs_[k] = p` es incondicional (`renderer_gles.cpp:1206`) y también se
  cachea en `last_program_` (`:1163-1171`); el disco nunca guarda un 0 porque
  `store_cached_program` solo se llama en la rama `p != 0` (`:1201-1203`).
  El envenenamiento con `0` ya está archivado como H-03 en
  `docs/audit/14-crash-diag.md:151-214` (no se repite; aquí solo se añade la
  distinción disco/memoria, que es nueva).
- **El peligro real de "glitches por todas partes SIN ningún error GL" es el
  tercer caso: un `.bin` VÁLIDO pero SEMÁNTICAMENTE VIEJO** que enlaza bien y
  dibuja mal. La clave de disco es `driver_ + vs + fs` (`:1192`) con hash
  FNV-1a (`ff.cpp:534-542`); no lleva versión del generador (P-07 ya lo dijo
  en `docs/audit/12-tests-perf.md:218-254`) **y, matiz NUEVO de este informe,
  tampoco cubre nada que no esté dentro del texto GLSL**: layouts UBO
  (`VSUB/VSCB/FSUB/PSCB` en `ff.cpp:151-159`, espejo de `VertexUniforms` /
  `FragmentUniforms`), el relleno de uniformes `build_uniforms`
  (`ff.cpp:515-532`), el mapeo de samplers/wrap (`renderer_gles.cpp:1334-1375`)
  ni la versión del driver-binario más allá de `renderer|version`
  (`renderer_gles.cpp:374-375`). Un cambio en cualquiera de esas capas con el
  mismo GLSL byte a byte reutiliza binarios viejos que enlazan OK y calculan
  mal (sombras incluidas), sin una sola línea de error. El log real lo hace
  indistinguible del caso sano: ver §1.

---

## 1. (confianza alta) La clave no versiona el generador… y ni siquiera cubre toda la semántica del programa

**Símbolos:** `GlesRenderer::program_lookup` (`host/src/gfx/renderer_gles.cpp:1174-1208`),
`GlesRenderer::cache_file` (`:1214-1216`), `hash_bytes` (`host/src/gfx/ff.cpp:534-542`),
`generate_glsl` (`host/src/gfx/ff.cpp:1074-1123`), `driver_` (`renderer_gles.cpp:374-375`),
`MA_SHADER_CACHE` (`android/.../GameActivity.java:218`, `renderer_gles.cpp:382-388`).

**Original Metal/macOS/vanilla:** `renderer_metal.mm:1135-1160` (`library()`) y
`:1173-1235` (`find_or_create_pipeline`) cachean **en memoria y por proceso**
(`libraries_`, `pipelines_`, `clear_pipelines_`); no hay ningún `.bin`
persistente que sobreviva a un cambio del generador. En macOS cada arranque
recompila MSL desde la fuente actual: un cambio en `ff.cpp`/`sm_msl.cpp` nunca
reutiliza código viejo. Vanilla PC (D3D9 + driver) no tiene caché propia del
port en absoluto.

**Android hoy:**

```cpp
// renderer_gles.cpp:1190-1206
GLuint p = 0;
if (!src.vertex.empty()) {
    std::string id = driver_ + src.vertex + src.fragment;   // ← SIN versión
    uint64_t h = hash_bytes(id.data(), id.size());
    p = load_cached_program(h);
    if (!p) {
        std::string log;
        p = link(src.vertex, src.fragment, log);
        ...
        } else {
            store_cached_program(h, p);
        }
    }
}
programs_[k] = p;
```

con `driver_ = renderer|version` (`:374-375`) y persistencia en
`files/shadercache` (`GameActivity.java:218`, `renderer_gles.cpp:382-388`,
`cache_file` en `:1214-1216` → `{shader_cache_}/{:016x}.bin`).

Dos sub-casos, en orden de peligrosidad:

- **(a) Cambio de generador CON cambio de texto GLSL** (p.ej. `guarded_pow`,
  `ff.cpp` rama `Lang::glsl`): el propio texto cambia → el hash FNV-1a cambia
  → el `.bin` viejo queda huérfano (basura en disco, inofensivo) y se compila
  uno nuevo. Este sub-caso se autocura; su único coste es CPU/disco (§5).
- **(b) Cambio de semántica SIN cambio de texto GLSL: reutilización
  silenciosa.** La clave no incluye: los layouts std140 (`kGlslVsu/kGlslVsc`,
  `ff.cpp:151-159`, espejo de `VertexUniforms`/`FragmentUniforms` que
  `uniform()` sube por `binding` en `renderer_gles.cpp:1152-1161`); el relleno
  `build_uniforms` (`ff.cpp:515-532`, p.ej. `alpharef` en `fs.fog[3]`);
  el mapeo `sampler()`/wrap (`renderer_gles.cpp:1334-1375`, incluido el
  fallback MIRRORONCE→CLAMP de D-22); ni la normalización `e.offset = 0`
  (`:1176-1178`). Si cualquiera de esas capas cambia (todo el port está sin
  commit: `ff.cpp` 244 líneas, `sm_msl.cpp` 84, `d3d9.cpp` tocado) manteniendo
  el GLSL byte-idéntico para una key, el `.bin` viejo **enlaza OK y ejecuta
  mal**: matrices/variantes de sombra leídas con layout distinto, `alpharef`
  desplazado, cutouts con forma incorrecta, pools muestreadas con otro filtro.
  Cero errores GL, cero `shader failed`, `LINK_STATUS == OK`.

**Síntoma esperado:** glitches "fijos" y deterministas por escena (no
parpadeo aleatorio): mismos objetos mal en cada frame, que **desaparecen al
borrar `files/shadercache` y vuelven al rejugar con caché caliente**; tasa de
aciertos `programs (N from cache)` ≈ 100 % con 0 errores. Exactamente el
fenotipo restante ("ya casi lo tienes, quedan los últimos", sombras con forma
incorrecta + artefactos dispersos estables).

**Evidencia de hardware (partida real, `/tmp/opencode/round2-gameplay.log`):**

- `grep -c "shader failed"` → `0`; `grep -c "framebuffer incomplete"` → `0`;
  `grep -c "GL error"` → `0`; `grep -c "dsy shader"` → `0`. El canal de error
  está limpio (el `debug_callback` actual ya registra siempre
  `GL_DEBUG_TYPE_ERROR`, `renderer_gles.cpp:254-269`).
- Pero la caché lo sirve casi todo:
  `20:40:39 … 69 programs (69 from cache)`, `20:40:59 … 73 programs (73 from
  cache)`, `20:41:09 … 74 programs (74 from cache)`, `20:41:19 … 74 programs
  (74 from cache)` (líneas 1797/5248/8484/8684 del log). Un 100 % de aciertos
  con 0 errores es compatible con **caché sana Y con caché stale-válida**:
  el log no distingue ambos mundos. Esa indistinguibilidad es el hallazgo.
- La primera línea del fichero (`20:39:57`, PID distinto 31991, sesión
  anterior: `113 programs (109 from cache)`) muestra además que los `.bin`
  sobreviven entre sesiones y entre APKs: `files/shadercache` persiste al
  update (ver también `docs/audit/15-packaging.md:306-317`).

**Falsificador barato (UNA sola corrida, sin rebuild, lo ejecuta el dueño):**

```bash
# 1. Limpia solo la caché de binarios (el juego y sus settings no se tocan):
adb shell run-as org.macandreas.android rm -rf files/shadercache files/shadercache.tmp
# 2. Arranca, juega LA MISMA ruta, provoca el glitch, toca files/trace_now en el glitch.
# 3. Lee el log:
grep -n "programs (" logcat.txt        # 1ª corrida limpia debe empezar BAJO (4-22) y crecer
grep -c "shader failed\|GL error" logcat.txt   # debe seguir en 0
# 4. Compara las capturas trigger_*.png contra las 6 de frames 1785-1787/2085-2087.
```

Tabla de decisión (una corrida basta):

| `programs (N from cache)` en la corrida limpia | glitch en capturas | conclusión |
|---|---|---|
| empieza bajo, glitch **desaparece** | no | **caché stale-válida (este §1)**: el `.bin` viejo era el culpable |
| empieza bajo, glitch **persiste igual** | sí | no es la caché de disco: mirar §3 (programa 0 en memoria) y luego anillos/estado (P-11/H-10, ya archivados) |
| `shader failed` aparece ≥1 vez y luego draws ausentes | sí | envenenamiento con 0 en memoria (§3 / H-03 de `14-crash-diag.md`) |
| `from cache` alto desde el primer reporte aunque se borró | — | el borrado no llegó (ruta equivocada o `setenv` falló, ver `GameActivity.java:221-223`): repetir |

Coste de la corrida limpia: ver §5 (jank una sola vez, ~1–4 s repartidos).

**DIFF MÍNIMO exacto (solo `renderer_gles.cpp` + `tests/`, NO toca macOS):**

Archivo `host/src/gfx/renderer_gles.cpp`, función `program_lookup`
(`:1174-1208`) + zona de `driver_` (`:374-375`):

```cpp
// Junto a driver_, una sola vez (p.ej. tras renderer_gles.cpp:375):
// Bump en CADA cambio de generate_glsl, build_uniforms, layouts UBO,
// sampler()/wrap() o normalización de ShaderKey. Solo invalida GLES.
static constexpr uint32_t kGlesProgramCacheVersion = 1;
```

```diff
         if (!src.vertex.empty()) {
-            std::string id = driver_ + src.vertex + src.fragment;
+            std::string id = driver_ + '\x1f' + std::to_string(kGlesProgramCacheVersion) + '\x1f' + src.vertex +
+                             '\x1f' + src.fragment;
             uint64_t h = hash_bytes(id.data(), id.size());
```

(El `\x1f` separador evita ambigüedades de concatenación; el coste de
invalidación es total pero ocurre solo al hacer bump: ver §5.)
Toca macOS: **no** (`renderer_gles.cpp` solo compila en Android;
`generate_msl`/`renderer_metal.mm` intactos).

Test Linux asociado (headless, sin GL, sin EGL): ver §6.

---

## 2. (confianza alta) Un `.bin` truncado o parcial NO puede producir glitches silenciosos: la carga ya se autovalida

**Símbolos:** `GlesRenderer::load_cached_program` (`renderer_gles.cpp:1218-1248`),
`GlesRenderer::store_cached_program` (`:1250-1273`).

**Original Metal/macOS:** no existe este camino (sin `.bin` en disco); el
equivalente es `newLibraryWithSource` + `NSError` (`renderer_metal.mm:1148-1158`):
fallo siempre logueado, nunca silencioso.

**Android hoy** (lectura literal del código):

- Carga (`:1222-1248`): abre con `fopen(rb)`, lee a `vector<uint8_t>`, **si
  `data.size() <= 4` devuelve 0** (`:1233-1235`: sin cabecera de formato no hay
  nada que probar); `memcpy` del `GLenum format` (`:1236-1237`),
  `glProgramBinary` (`:1239`), y **exige `LINK_STATUS == OK** (`:1241-1245`):
  si no enlaza, `glDeleteProgram` + `return 0`. Un `.bin` truncado (cabecera +
  payload corto/basura) muere aquí y `program_lookup` recompila desde GLSL y
  **sobrescribe** el fichero (`:1195-1203`). No hay píxeles-mal sin error.
- Guardado (`:1254-1273`): si `GL_PROGRAM_BINARY_LENGTH <= 0` no guarda
  (`:1256-1258`); escribe a `<hash>.bin.tmp` y solo hace `rename` al `.bin`
  final **si `fwrite` completo + `fclose == 0`** (`:1265-1270`). `rename(2)` en
  el mismo directorio es atómico en ext4/f2fs: nunca existe un `.bin` "a
  medias" visible para otra carga; como muy tarde queda el `.bin` viejo
  (stale-válido del §1, no corrupto). Un corte de luz entre `fwrite` y `rename`
  deja como peor caso un `.bin` de longitud 0 → rechazado por `:1233-1235`.
- Sin `fsync` antes del `rename`: aceptable para una caché (el peor caso es
  recompilar, no glitch). No se propone añadirlo (coste de batería/latencia en
  cada programa nuevo sin beneficio visual).

**Síntoma esperado si este hallazgo fuera falso (no observado):** `shader
failed` o `GL error` justo después de un corte/llenado de disco, una sola vez,
autocurado al siguiente arranque. En `round2-gameplay.log` hay **0** de ambos:
coherente con "los `.bin` rotos no son la causa".

**Falsificador barato (solo lectura, sin adb):**

```bash
timeout 20 grep -n "load_cached_program\|store_cached_program\|GL_PROGRAM_BINARY_LENGTH\|LINK_STATUS" \
  host/src/gfx/renderer_gles.cpp   # 1194,1202,1241,1255: la cadena validar→recompilar→sobrescribir existe
timeout 20 grep -rn "NUM_PROGRAM_BINARY_FORMATS" host/src/gfx/   # 0: mejora pendiente, ver diff
```

En el dispositivo (una sola mirada, sin corrida especial): si algún día
aparece `df files/` lleno, los `.bin.tmp` huérfanos de escrituras
interrumpidas (`:1265`, nunca limpiados) son los sospechosos, no los `.bin`.

**DIFF MÍNIMO exacto (solo `renderer_gles.cpp`, NO toca macOS):** endurecer lo
que ya existe sin cambiar el protocolo. En `load_cached_program` (`:1218-1248`):

```diff
         std::fclose(f);
         if (data.size() <= 4) {
             return 0;
         }
+        if (data.size() - 4 > static_cast<size_t>(std::numeric_limits<GLsizei>::max())) {
+            return 0;  // ni siquiera representable para glProgramBinary
+        }
         GLenum format = 0;
         std::memcpy(&format, data.data(), 4);
+        // Formato anunciado por ESTE driver, no por el que escribió el .bin
+        // (tras update de Adreno el formato viejo debe caer aquí, no en el link).
+        GLint formats = 0;
+        glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &formats);
+        bool supported = false;
+        if (formats > 0) {
+            std::vector<GLint> list(static_cast<size_t>(formats));
+            glGetIntegerv(GL_PROGRAM_BINARY_FORMATS, list.data());
+            supported = std::any_of(list.begin(), list.end(),
+                                    [&](GLint x) { return static_cast<GLenum>(x) == format; });
+        }
+        if (!supported && formats > 0) {
+            std::fprintf(stderr, "[GLES] cached program format 0x%x not supported by this driver, recompiling\n",
+                         format);
+            std::error_code ec;
+            std::filesystem::remove(cache_file(h), ec);  // no reintentar cada arranque
+            return 0;
+        }
         GLuint p = glCreateProgram();
```

y en la rama de fallo de link (`:1242-1244`), que hoy es **totalmente muda**,
una línea (es la única carga que puede fallar sin dejar rastro):

```diff
         if (!ok) {
+            std::fprintf(stderr, "[GLES] cached program %016llx rejected (driver changed?), recompiling\n",
+                         static_cast<unsigned long long>(h));
             glDeleteProgram(p);  // stale after a driver update: recompile
             return 0;
         }
```

Toca macOS: **no**. Nota: el `fprintf` nuevo va por `android_entry.cpp`
`pump_to_logcat` como INFO (ver H-02 de `14-crash-diag.md`); no cambia prios.

---

## 3. (confianza alta) El programa 0 envenena la caché EN MEMORIA, no el disco — matiz nuevo sobre H-03

**Símbolos:** `programs_` (`renderer_gles.cpp:1703`), `last_program_valid_`
(`:1680-1682`), `draw()` early-return (`:665-668`).

**Lo ya archivado (no se repite):** H-03 en `docs/audit/14-crash-diag.md:151-214`
demostró que `programs_[k] = p` con `p == 0` (`renderer_gles.cpp:1206`) y el
`fbo()` con `f = 0` (`:996`) dejan el draw muerto **toda la sesión**, con una
sola línea inicial y silencio después, y dio el diff (no cachear el 0).

**Matiz NUEVO de este informe (verificación pedida por el encargo):**

- El disco es inmune al 0: `store_cached_program(h, p)` solo se alcanza con
  `p != 0` (`:1201-1203`); el `.bin` nunca contiene "programa 0". Un reinicio
  **limpia siempre** el envenenamiento con 0 (a diferencia del stale-válido
  del §1, que sobrevive al reinicio). Criterio diferencial barato: *glitch que
  se cura reiniciando la app pero NO borrando `files/shadercache`* → fue un 0
  en memoria (H-03), no disco.
- Además del `programs_` que cita H-03, el 0 también queda en el fast-path
  `last_program_`/`last_program_key_` (`:1163-1171`): el siguiente draw con la
  misma key ni siquiera mira el mapa.
- El fallo de carga de disco (`load` devuelve 0 por binario stale tras update
  de driver, `:1242-1244`) confluye en el mismo `link()` de emergencia; si
  ESE link falla una vez (presión de memoria al recompilar 74 programas de
  golpe tras invalidación), el 0 resultante sí envenena la sesión. Por eso el
  diff del §1 (versión) debe ir junto al de H-03 (no cachear el 0): una
  invalidación masiva sin H-03 multiplica la ventana del 0.

**Falsificador barato:** el de H-03 (`14-crash-diag.md:178-183`: trigger
`files/trace_now` durante el glitch; si los draws de sombra **desaparecen del
`[DRAW]`** en vez de salir mal, es `program_for == 0 → return` en `:665-668`,
antes de `trace_draw` en `:762-764`). Sin rebuild.

**DIFF MÍNIMO:** el de H-03 (`14-crash-diag.md:185-214`), sin cambios. Solo se
añade: aplicar el log del §2 para distinguir "load-0 → link-OK" (normal tras
update) de "link-0 → sesión envenenada" (H-03). Toca macOS: **no**.

---

## 4. (confianza media) Basura acumulativa: `.bin` huérfanos y `.tmp` sin dueño — coste, no glitch

**Símbolos:** `cache_file` (`:1214-1216`), `store_cached_program` (`:1250-1273`),
`report_progress` (`renderer_gles.cpp:1641-1658`).

**Original Metal/macOS:** sin disco, sin residuo entre versiones.

**Android hoy:** cada cambio del generador que altere el GLSL (caso (a) del
§1; `ff.cpp` entero es nuevo y sin commit) rota los 74 hashes → los `.bin`
viejos **nunca se reutilizan ni se borran**; cada escritura interrumpida deja
un `<hash>.bin.tmp` (`:1263-1265`) que nada limpia (`load` solo abre `.bin`,
`:1222`). Crecimiento monótono de `files/shadercache` entre builds.

**Síntoma esperado:** ninguno visual (los huérfanos no se leen); solo disco
lleno a largo plazo y `ls | wc -l` creciente. Se cita para que el falsificador
del §1 no confunda "muchos ficheros" con "caché corrupta".

**Falsificador barato:** `adb shell run-as org.macandreas.android ls files/shadercache |
wc -l` entre dos builds (crece aunque el juego sea el mismo) + `ls *.tmp`
(huérfanos). Sin adb: `grep -n "remove\|unlink" host/src/gfx/renderer_gles.cpp`
→ 0 resultados: no existe ninguna limpieza.

**DIFF MÍNIMO exacto (solo `renderer_gles.cpp`, NO toca macOS):** al fijar
`MA_SHADER_CACHE` (`:382-388`), limpieza best-effort UNA vez por proceso de
`*.tmp` (y, opcional y documentado, nada más: borrar `.bin` viejos sin versión
sería equivalente a invalidar, ver §5):

```diff
         if (const char* dir = std::getenv("MA_SHADER_CACHE"); dir && *dir) {
             std::error_code ec;
             std::filesystem::create_directories(dir, ec);
             if (!ec) {
                 shader_cache_ = dir;
+                for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
+                    if (e.path().extension() == ".tmp") {
+                        std::filesystem::remove(e.path(), ec);
+                    }
+                }
             }
         }
```

Toca macOS: **no**.

---

## 5. Coste exacto de invalidar la caché (limpieza o bump de versión)

Sin conjeturas: el propio código y el log lo acotan.

- **Qué pasa:** con la caché vacía (o versión bumped), cada programa nuevo va
  por `link()` dentro de `draw()` (`:1195-1203`); el comentario del código lo
  cuantifica: *"the Adreno compiler takes tens of ms per program, which
  stalled the first frames of every new scene"* (`renderer_gles.cpp:1210-1213`).
- **Cuántos:** partida real = **74 programas** (línea 8684 del log:
  `74 programs (74 from cache)`); menú = 4 (`round2-verify.log`, 60 fps).
- **Cuánto jank:** 74 × 10–50 ms ≈ **0,7–3,7 s de compilación distribuidos en
  los primeros frames de cada escena nueva**, una sola vez hasta repoblar.
  El log lo muestra en vivo: la misma build pasa de `59.6 fps (4 prog.)` a
  `11.3–12.3 fps (73–74 prog.)` según escena (líneas 593/5066/8484). No es
  regresión: es compilación bajo demanda + `report_progress` cada 10 s que lo
  promedia (P-08 ya archivado, no se repite).
- **Segunda sesión:** `74 programs (74 from cache)` con cargas "well under a
  millisecond" (`:1211-1213`): el coste se paga una vez.
- **Disco:** ~74 `.bin` (tamaño típico Adreno: decenas–cientos de KB por
  binario) + huérfanos del §4. Sin cuota: vigilar, no alarmar.

Conclusión operativa: invalidar (borrado o bump) es **barato y de pago único**;
NO invalidar ante la duda es caro (glitches del §1 por tiempo indefinido).

---

## 6. Test Linux ya existente: qué añadir sin EGL ni driver

**Estado (P-01/P-02 ya archivados):** `ma_shadergen` compila `ff.cpp` en Linux
(`tests/CMakeLists.txt:103-110`); `gfx.glsl_validates` (`:111-112`) y
`gfx.pow_guard` (`:113`) corren headless (`test_shadergen.cpp:333-366,
367-...`); `ctest -N` lista 24 tests sin `host.gfx`. No se repite el
diagnóstico; solo el hueco que deja respecto a ESTE tema: **ningún test cubre
la clave de caché** (`grep generate_glsl tests/` → solo `test_shadergen.cpp:344,
376`; `grep cache tests/` → 0).

**DIFF MÍNIMO exacto (solo `tests/`, NO toca macOS ni `renderer_gles.cpp`
productivo salvo extracción pura):**

1. Extraer la/normalización de la clave a función pura testeable (mover, no
   cambiar lógica): `cache_id_string(driver, version, vs, fs)` — el cuerpo es
   hoy `renderer_gles.cpp:1192` + `ff.cpp:534-542` (`hash_bytes`, ya usado por
   `tests/gfx/test_gfx.cpp:299` y `test_shadergen.cpp:72`, luego enlazarlo es
   trivial).
2. Nuevo `tests/gfx/test_cache_key.cpp` (estilo `test_shadergen`, enlaza
   `ma_shadergen`), 3 asserts:
   - `id(v=1) != id(v=2)` para el mismo GLSL (el bump invalida: fija el §1);
   - `id` estable para la misma entrada (determinismo FNV-1a, sin `rand`);
   - `GLSL' != GLSL → hash distinto` sobre 2 keys del corpus
     (`test_shadergen.cpp:167-296`) que difieran en un `alpha_func` (cubre que
     el caso (a) del §1 rota solo).
3. Registrarlo en `tests/CMakeLists.txt` junto a `gfx.pow_guard` (`:113`):
   `add_test(NAME gfx.cache_key COMMAND test_cache_key)` (sin `SKIP_RETURN_CODE
   77`: no depende de `glslangValidator`; debe fallar, no saltarse, si
   desaparece la versión de la clave — lección de P-02).

Toca macOS: **no** (solo `tests/` + mover una expresión pura dentro del
`.cpp` GLES).

---

## Las 3 causas más probables de los glitches RESTANTES y cómo distinguirlas con UNA sola corrida

Ordenadas por confianza **para el fenotipo que queda** (sombras que
parpadean/con forma incorrecta + artefactos dispersos; con D-18/D-21/D-22/D-02,
H-1/17, R-01/R-02/R-03, `guarded_pow` y 0 errores GL ya asentados):

1. **Binario stale-válido en `files/shadercache` (§1, caso b).** Programa que
   enlaza OK pero calcula mal porque la clave no cubre versión del generador,
   layouts UBO, `build_uniforms` ni mapeo de samplers. Determinista por
   escena, `from cache` ≈ 100 %, 0 errores, 0 `shader failed`, sobrevive al
   reinicio, se cura borrando la caché.
2. **Programa/FBO 0 en memoria (§3 = H-03/H-04 de `14-crash-diag.md`).**
   Un hipo transitorio (recompilación masiva, presión de memoria) deja el draw
   muerto TODA la sesión: una sola línea `shader failed`/`framebuffer
   incomplete` al inicio y luego silencio + draws ausentes del `[DRAW]`.
   Se cura reiniciando (el disco es inmune al 0), NO requiere borrar caché.
3. **No-caché (anillos/estado, P-10/P-11/H-10 ya archivados).** Si el glitch
   persiste con caché limpia, `from cache` ≈ 0 y draws presentes pero mal
   (formas incorrectas EN el `[DRAW]`, no ausentes), la causa está fuera de
   este informe: seguir por `Ring::wait_for`/fences y `apply_*`.

**Protocolo de UNA sola corrida** (lo ejecuta el dueño; este informe no toca
nada):

```bash
adb shell run-as org.macandreas.android rm -rf files/shadercache   # invalida (coste §5, pago único)
# jugar la MISMA ruta; al ver el glitch: touch files/trace_now (3 frames [DRAW]+capturas)
```

Decisión con una tabla y tres greps (líneas `[GLES] programs (N from cache)`,
`shader failed|framebuffer incomplete|GL error`, `[DRAW] st=1` con baseline
264 en partida sana, capturas `trigger_*.png` vs frames 1785-1787/2085-2087):

- glitch curado + `from cache` creciendo desde bajo + 0 errores → **causa 1**,
  aplicar diff del §1 (bump `kGlesProgramCacheVersion`) y test del §6.
- glitch igual + 1 error temprano + draws de sombra ausentes del trace →
  **causa 2**, aplicar diff de H-03 (no cachear 0) + log del §2.
- glitch igual + 0 errores + draws presentes pero deformados →
  **causa 3** (fuera de este informe; no invalidar más cachés).

Riesgo macOS de los tres diffs propuestos aquí (§1 versión, §2 validación+log,
§4 limpieza `.tmp`, §6 test): **cero por construcción** — tocan solo
`renderer_gles.cpp` (compilado únicamente en Android) y `tests/`;
`renderer_metal.mm`, `d3d9.cpp`, `ff.cpp`, `GameActivity.java`, manifests,
mods y docs existentes quedan intactos.
