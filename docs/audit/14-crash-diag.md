# 14 — Diagnóstico y errores: crash, logcat, debug_callback, MA_BLOCKER, `__remill_missing_block`

TEMA: `host/src/crash.cpp`, `host/src/platform/android_entry.cpp`, `host/src/platform/android_jni.cpp`
(stdout/stderr→logcat), `debug_callback` de GL, `MA_BLOCKER`, y `__remill_missing_block` / intérprete.
Busca **errores que se registran como éxito o fallos silenciosos que oculten la causa real de un glitch**
(sombras que parpadean / formas incorrectas / "cosas sueltas").

Restricciones del encargo: no se edita nada existente; todo va en este archivo nuevo.
NO se repiten `docs/shadow-glitch.md`, `docs/d3d9-shared-audit.md` (H-A/H-B/H-C ya falsificadas con
249 draws DECR/cull=2 y 246 INCR/cull=3, 0 shader-failed / 0 framebuffer-incomplete en esos logs) ni
`docs/gles-vs-metal.md` (D-01..D-23, D-18/D-21/D-22/D-02 ya integrados). Lo de abajo son problemas
NUEVOS, todos en la capa de **observabilidad**: el glitch existe, pero el diagnóstico dice "todo bien".

Convención: `Metal` = `host/src/gfx/renderer_metal.mm` (backend bueno en macOS);
`GLES` = `host/src/gfx/renderer_gles.cpp` (backend Android nuevo, Adreno 619 / GLES 3.2 / API 35);
`compartido` = `host/src/gfx/d3d9.cpp`, `ff.cpp`, `dispatch.cpp`, `thunks.cpp`, `win32/com.cpp`.

---

## H-01 (confianza alta) — `debug_callback` de GLES tira el 99% del diagnóstico a la basura

Símbolos: `ma::gfx::debug_callback` (`host/src/gfx/renderer_gles.cpp:254-262`),
`glEnable(GL_DEBUG_OUTPUT)` + `glDebugMessageCallback` (`renderer_gles.cpp:364-365`).

Qué hace Metal/macOS:
`renderer_metal.mm:966-969` (`ensure_cmd`, `addCompletedHandler`) reporta **cada** `command buffer failed`
con `done.error.localizedDescription`, sin tope. `renderer_metal.mm:1155,1231,1256,1279,1294`
reporta cada `shader/pipeline failed` con `NSError` completo. En macOS stderr va directo a la consola
de Xcode: líneas completas, sin filtro por severidad, sin tope.

Qué hace Android:
```cpp
// renderer_gles.cpp:254-262
void GL_APIENTRY debug_callback(GLenum, GLenum type, GLuint, GLenum severity, GLsizei, const GLchar* message,
                                const void*) {
    static int reported = 0;
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION || reported >= 64) {
        return;
    }
    ++reported;
    std::fprintf(stderr, "[GLES] debug %s: %s\n", type == GL_DEBUG_TYPE_ERROR ? "error" : "message", message);
}
```
Tres pérdidas a la vez: (a) ignora `NOTIFICATION` (donde Adreno avisa "namespace collision slow path",
"shader recompiled", "UBO fallback"); (b) tope global `reported >= 64` para **toda la sesión** — los
primeros 64 mensajes suelen ser del arranque (compilaciones iniciales), justo lo que ya midieron los
logs previos ("0 shader failed"); después, silencio total aunque el glitch de sombras ocurra en el
frame 5000; (c) no distingue `GL_DEBUG_TYPE_PERFORMANCE` / `PORTABILITY` / `OTHER`, y no llama a
`glGetError` en ningún `draw()`/`bind_targets()`/`fbo()`: un `GL_INVALID_OPERATION` silencioso en el
draw de sombra N deja el FBO con el contenido del frame anterior = sombra parpadeante / quad con forma
incorrecta, sin ni una línea.

Síntoma visual esperado: sombras que parpadean o desaparecen a ratos, quads "sueltos" una vez cada
muchos frames, sin ningún `[GLES] debug error` en logcat aunque el driver sí lo generó (ya cayó fuera
del tope de 64).

Falsificador barato (sin rebuild, sin adb reiniciando nada — solo leer el log existente + `--es args`):
1. `logcat -s MacAndreas` y contar líneas `\[GLES\] debug`: si hay exactamente ≤64 y luego cero aunque
   el glitch siga, H-01 es compatible. 2. Lanzar con `--es args "--capture-frames ..."` no sirve; lo que
   sirve es `MA_TRACE_TRIGGER` (`renderer_gles.cpp:369-374,881-891`): tocar `files/trace_now` produce
   `[TRACE] trigger at frame N` (`renderer_gles.cpp:889`) + `[DRAW]` por draw; si `[DRAW]` muestra el draw
   de sombra pero no hay ningún `[GLES] debug` alrededor, el callback ya está ciego (tope alcanzado).

DIFF MÍNIMO exacto (solo `renderer_gles.cpp`, NO toca macOS):
archivo `host/src/gfx/renderer_gles.cpp`, función `debug_callback` + sitio de llamada `GlesRenderer::GlesRenderer`.
```diff
 void GL_APIENTRY debug_callback(GLenum, GLenum type, GLuint, GLenum severity, GLsizei, const GLchar* message,
                                 const void*) {
-    static int reported = 0;
-    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION || reported >= 64) {
+    static int reported = 0, dropped = 0, notifications = 0;
+    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION) {
+        if (++notifications <= 8) {
+            std::fprintf(stderr, "[GLES] debug note: %s\n", message);
+        }
         return;
     }
     ++reported;
+    if (reported > 64 && type != GL_DEBUG_TYPE_ERROR) {
+        ++dropped;
+        if (dropped == 1 || dropped % 1000 == 0) {
+            std::fprintf(stderr, "[GLES] debug dropped=%d (non-error past 64)\n", dropped);
+        }
+        return;
+    }
+    if (reported == 64) {
+        std::fprintf(stderr, "[GLES] debug cap=64 reached, errors still logged, non-errors dropped (dropped counter follows)\n");
+    }
     std::fprintf(stderr, "[GLES] debug %s: %s\n", type == GL_DEBUG_TYPE_ERROR ? "error" : "message", message);
 }
```
Y en el constructor, tras `renderer_gles.cpp:364-365`, pedir también performance/portability si KHR lo soporta
(solo GLES, macOS intacto). Toca macOS: **no**.

---

## H-02 (confianza alta) — `pump_to_logcat` trunca y desprioriza justo las líneas que importan

Símbolos: `pump_to_logcat` (`host/src/platform/android_entry.cpp:18-45`),
`redirect_stdio` (`android_entry.cpp:47-61`), `ma_host_android_run` (`android_entry.cpp:65-73`).

Qué hace Metal/macOS: `std::fprintf(stderr, ...)` va al fd 2 del proceso, íntegro, con orden total.
`[METAL]`, `[D3D9]`, `[CRASH]`, `[INTERP]` llegan tal cual.

Qué hace Android:
- Buffer de línea de 4096 (`android_entry.cpp:19,22`): `read(fd, buffer+used, sizeof-1-used)`, split por
  `\n` (`android_entry.cpp:29-34`). Una línea >4095 bytes (típico: `[GLES] shader failed: ... --- vertex\n<shader
  de 10KB>`) entra en la rama `android_entry.cpp:36-39`: **un solo `__android_log_write` truncado a 4095** y
  `used=0` — se pierde la cola, que es donde el driver Adreno pone el número de línea del error.
- Prioridad: `android_entry.cpp:31` solo `strncmp(buffer+start,"MA_BLOCKER",10)==0 → ERROR`, todo lo demás
  (`[GLES]`, `[CRASH]`, `[COM]`, `[INTERP]`, `[ABI]`, `[RET]`, `[SEH]`) va como `INFO`. Quien filtre logcat
  por errores, o quien busque "0 shader failed" contando solo ERROR, no los ve. Los documentos previos
  cuentan "0 shader failed / framebuffer incomplete": si el conteo se hizo sobre líneas ERROR o sobre un
  logcat recortado por el propio `logcat -s MacAndreas:V` con buffer circular pequeño, el "0" puede ser un
  artefacto del pump, no del juego.
- Orden y pérdida al morir: `ma_host_android_run` hace `fflush` + `HOST_EXIT ... rc=` solo al retorno normal
  (`android_entry.cpp:69-71`). Pero `crash.cpp:53` (`std::_Exit`), `dispatch.cpp:241` (`guest_fatal`→`_Exit(4)`),
  `thunks.cpp:108` (`_Exit(3)`), `renderer_gles.cpp:359` (`std::abort`) **no hacen flush ni esperan al hilo
  pump** (`std::thread(pump_to_logcat,...).detach()` en `android_entry.cpp:59`): las últimas líneas
  (`[CRASH]`, `[GLES] framebuffer incomplete`, `[GLES] shader failed`) pueden quedarse en el pipe o en el
  buffer de stdio y no llegar nunca a logcat. En macOS sí quedan en stderr del proceso padre.

Síntoma visual esperado: "no hay errores en logcat, pero hay glitches" — la conclusión "el driver está
limpio" es falsa; el error se generó pero se truncó / bajó a INFO / se perdió al abortar.

Falsificador barato: buscar en logcat la línea `HOST_EXIT rc=` (`android_entry.cpp:71`): si falta tras un
glitch fuerte / freeze, el proceso murió por `_Exit/abort` y el tail se perdió. Buscar líneas `[GLES]`
cortadas a mitad de shader (terminan abruptamente sin `--- fragment` o sin cierre): confirma truncado 4096.
Contar con `grep -c "^\[GLES"` vs `grep -c "MA_BLOCKER"`: si el primero es 0 y el segundo también, pero hay
glitch, sospechar filtro por prio.

DIFF MÍNIMO exacto (solo `android_entry.cpp`, Android-only, NO toca macOS):
archivo `host/src/platform/android_entry.cpp`, función `pump_to_logcat`.
```diff
-                int prio = std::strncmp(buffer + start, "MA_BLOCKER", 10) == 0 ? ANDROID_LOG_ERROR : ANDROID_LOG_INFO;
+                int prio = ANDROID_LOG_INFO;
+                if (std::strncmp(buffer + start, "MA_BLOCKER", 10) == 0 ||
+                    std::strncmp(buffer + start, "[CRASH]", 7) == 0 ||
+                    std::strncmp(buffer + start, "[GLES]", 6) == 0 ||
+                    std::strncmp(buffer + start, "[INTERP]", 8) == 0) {
+                    prio = ANDROID_LOG_ERROR;
+                }
                 __android_log_write(prio, "MacAndreas", buffer + start);
```
más subir `char buffer[4096]` a `65536` y, en `ma_host_android_run`, `fflush` antes de cada `_Exit` remoto
(no se puede desde aquí; documentar como segunda fase). Toca macOS: **no** (`android_entry.cpp` solo se
compila en `host/CMakeLists.txt:140` para `android-arm64`).

---

## H-03 (confianza alta) — `program_lookup` y `fbo` envenenan la caché con el fallo (`0`)

Símbolos: `GlesRenderer::program_lookup` (`host/src/gfx/renderer_gles.cpp:1154-1180`),
`GlesRenderer::fbo` (`renderer_gles.cpp:955-984`), `GlesRenderer::draw` early-returns
(`renderer_gles.cpp:646-751`).

Qué hace Metal/macOS: `renderer_metal.mm:1145-1146,1179-1180` también cachea `nil` en `libraries_/pipelines_`
en fallo — mismo defecto latente. Pero en macOS el fallo es determinista (mismo compilador Metal siempre):
si compila una vez, compila siempre; el envenenamiento no se nota. En Android el fallo puede ser
**transitorio**: `load_cached_program` (`renderer_gles.cpp:1191-1221`) lee un binario de
`MA_SHADER_CACHE` (`GameActivity.java:218`, `renderer_gles.cpp:375-380`); tras una actualización del
driver Adreno el binario es stale → `glProgramBinary` falla una vez (`renderer_gles.cpp:1215-1217` hace
`delete` y `return 0`, bien) pero luego `link()` recompila y debería recuperarse. El problema es el
camino contrario: si `link()` falla **una vez** por presión de memoria / compilador en segundo plano,
`programs_[k] = p` con `p == 0` (`renderer_gles.cpp:1179`) deja el programa a cero **para toda la sesión**:
cada `draw()` posterior hace `program_for → 0 → return` (`renderer_gles.cpp:650-653`) sin ni un log más
(el `shader failed` solo se imprimió la primera vez, `renderer_gles.cpp:1172-1173`). Igual para FBO:
`fbo()` deja `fbos_[key] = 0` en `incomplete` (`renderer_gles.cpp:974-982`) y `bind_targets` devuelve
`false` para siempre (`renderer_gles.cpp:992-995`); `draw`/`clear` retornan en silencio. En Metal el
`ensure_encoder` (`renderer_metal.mm:1114`) reintenta cada frame (no hay caché de `0` persistente a nivel
de encoder), así que un incompleto transitorio se recupera al frame siguiente.

Síntoma visual esperado: sombras / post-efectos que desaparecen **para siempre tras un hipo** (un frame con
presión de memoria) y no vuelven hasta reiniciar la app; "formas incorrectas" permanentes en una partida
pero no en la siguiente. Exactamente "parpadean / cosas sueltas" si el draw afectado es el de stencil-shadow
(DECR/INCR que sí existen según el log: 249/246 draws).

Falsificador barato: en una sesión con glitch permanente, tocar `files/trace_now` (trigger `renderer_gles.cpp:881-891`)
y mirar `[DRAW]`: si los draws de sombra **desaparecen del todo** del trace (ni siquiera con `program=0`),
es `program_for==0 → return` antes de `trace_draw` (`trace_draw` está al final de `draw`, `renderer_gles.cpp:747-749`).
Si aparecen con `rt=... depth=1` pero nunca se ven, mirar si hubo **una sola** línea `[GLES] shader failed` o
`framebuffer incomplete` al inicio y luego silencio: envenenamiento confirmado. Contar `fbos_.size()` requeriría
build, no hacerlo; basta el patrón "un error al inicio + silencio + ausencia permanente".

DIFF MÍNIMO exacto (solo `renderer_gles.cpp`, NO toca macOS):
archivo `host/src/gfx/renderer_gles.cpp`, funciones `program_lookup` y `fbo`.
```diff
-        programs_[k] = p;
+        if (p != 0) {
+            programs_[k] = p;
+        } else {
+            static int failed = 0;
+            if (++failed <= 8 || failed % 100 == 0) {
+                std::fprintf(stderr, "[GLES] program still failing (%d)\n", failed);
+            }
+        }
         return p;
```
```diff
         if (status != GL_FRAMEBUFFER_COMPLETE) {
             std::fprintf(stderr, "[GLES] framebuffer incomplete (0x%x): color %ux%u depth %ux%u\n", status,
                          color ? color->info.width : 0, color ? color->info.height : 0, depth ? depth->info.width : 0,
                          depth ? depth->info.height : 0);
             glDeleteFramebuffers(1, &f);
             f = 0;
         }
-        fbos_[key] = f;
+        if (f != 0) {
+            fbos_[key] = f;
+        }
         bound_fbo_ = ~0u;
         return f;
```
Toca macOS: **no**.

---

## H-04 (confianza media-alta) — `draw()` falla en silencio por diseño (7 `return` sin log)

Símbolos: `GlesRenderer::draw` (`host/src/gfx/renderer_gles.cpp:646-751`).

Qué hace Metal/macOS: `renderer_metal.mm:523-536` loguea al menos 8 veces `draw skipped: stream %u has no data`
antes de callar. El resto de `return` son idénticos en silencio en ambas plataformas, pero en macOS el
juego de test corre con `--trace-imports/--trace-interp` y capture de Xcode, así que el silencio no importa.

Qué hace Android: siete salidas mudas en el camino caliente:
`!bind_targets → return` (`:648`), `!program → return` (`:651`), `!sd.buffer->buffer → return` (`:671`),
`!sd.data → return` (`:677`), `!t->tex → return` (`:696`), `scissor vacío → return` (`:723`),
más `bind_vertex_layout` que nunca valida `glGetError`. Cada una produce **un draw menos** sin línea alguna.
Si el draw perdido es uno de los 249 DECR o 246 INCR de sombra, el stencil queda a medias ese frame =
sombra parpadeante / forma incorrecta. Como `[DRAW]` solo se imprime si `tracing_` (`:747`) y el trace solo
cubre 3 frames tras `trace_now` (`:889-890`), la pérdida es invisible en el resto de la sesión. Los logs
previos que dicen "hay 249/246 draws, luego el stencil está bien" solo prueban los draws que **llegaron** a
`trace_draw`, no los que retornaron antes.

Síntoma visual esperado: parpadeo intermitente de sombras (un draw de cada N se pierde por `buffer==0` o
`tex==0` durante streaming), "cosas sueltas" (un mesh sin su stream bound).

Falsificador barato: activar trigger (`files/trace_now`) durante un glitch visible y comparar el conteo
`[DRAW]` DECR vs INCR en esos 3 frames contra el conteo "sano" (249/246). Si en frames con glitch falta
exactamente una pareja DECR/INCR y no hay línea de error, es un `return` mudo. Alternativa sin rebuild:
`--es args "--pool-stats"` ya existe (`main.cpp:144-146`, `settings().pool_stats`): si el glitch coincide
con picos de `renames/renamed_bytes` (`renderer_gles.cpp:573-576`), el anillo reutilizó el buffer bajo los
pies del draw.

DIFF MÍNIMO exacto (solo `renderer_gles.cpp`, NO toca macOS):
archivo `host/src/gfx/renderer_gles.cpp`, función `draw`.
```diff
         if (program != state_.program) {
             glUseProgram(program);
             state_.program = program;
         }
+        auto drop = [&](const char* why) {
+            static std::unordered_map<std::string, int> n;
+            if (++n[why] <= 4) {
+                std::fprintf(stderr, "[GLES] draw dropped: %s\n", why);
+            }
+        };
```
y cambiar cada `return;` mudo por `{ drop("bind_targets"); return; }`, etc. (7 sitios). Toca macOS: **no**.

---

## H-05 (confianza media-alta) — el handler de crash no cubre `abort()` y ciega el tombstone

Símbolos: `install_crash_handler` (`host/src/crash.cpp:85-98`), `on_fault` (`crash.cpp:37-54`),
`report_frame` (`crash.cpp:23-35`), `print_host_backtrace` (`crash.cpp:58-83`), llamada en
`host/src/main.cpp:331`.

Qué hace Metal/macOS: el proceso corre bajo lldb/Xcode o `crashpad`: `abort()`, `SIGABRT`, `SIGSYS`
dejan tombstone con símbolos del `.dSYM`. `backtrace()` (`crash.cpp:77`) + `dladdr(dli_sname)`
(`crash.cpp:24`) resuelven `sub_XXXXXXXX` del guest porque el `.dylib` local conserva símbolos.

Qué hace Android:
- Solo `SIGSEGV/SIGBUS/SIGILL/SIGFPE` (`crash.cpp:94-97`). **Falta `SIGABRT`**: justo la señal de
  `std::abort()` en `renderer_gles.cpp:359` (`MA_BLOCKER subsystem=renderer`), `win32/com.cpp:163`
  (`more than N live COM objects`), y de cualquier `CHECK` de bionic/EGL. Si el glitch termina en abort
  (p.ej. `eglCreateWindowSurface failed` → `show()` lo tolera en `renderer_gles.cpp:1541-1544`, pero el
  arranque no), no hay `[CRASH]` ni backtrace: solo `MA_GAME status=...` congelado y pantalla negra que el
  usuario describe como "glitch".
- `report_frame` (`crash.cpp:23-35`) imprime `guest %s / host %s / %p`: el APK release lleva
  `libma_host.so` con debug info *stripped* (`android/README.md:92`, `GameActivity.java:99-107` cargan el
  `.so` ya strippeado). `dladdr` devuelve NULL → todo son líneas `? 0x...` inútiles para localizar el draw
  culpable.
- `alt_stack 64KB` (`crash.cpp:87-90`) compartido + `sa_flags = SA_SIGINFO|SA_ONSTACK` sin `SA_RESETHAND`:
  un segundo fault dentro de `on_fault` (p.ej. `current_thread()` es NULL en un hilo no-juego como AAudio,
  `crash.cpp:46` lo maneja, pero `mem::read` en `dispatch.cpp:238` dentro de `guest_fatal` puede volver a
  fallar) = recursión en la pila alternativa = tombstone truncado.
- En API 35 (`__ANDROID_API__ >= 33`) usa `execinfo.h backtrace()` (`crash.cpp:7-11,77`): en bionic el
  `backtrace` necesita tablas de unwind que el lift (`tools/recomp/sa-recomp/compile.cpp:108-127`,
  `lift.cpp:157`) no garantiza para trazas generadas; el backtrace del guest es ruido.

Síntoma visual esperado: freeze / pantalla negra / "sombras rotas y luego muerte" sin `[CRASH]` previo;
tombstone del sistema sin símbolos útiles aunque `install_crash_handler` "está instalado".

Falsificador barato: forzar (en una build de test, no en la del usuario) `MA_BLOCKER` de renderer es
destructivo; en su lugar: `logcat -b crash` del vivo V2244 tras el glitch — si hay `SIGABRT` de
`libma_host.so` sin línea `[CRASH]` previa de nuestro handler, H-05 confirmado. Sin tocar el dispositivo:
revisar que `install_crash_handler` no menciona `SIGABRT` (`crash.cpp:94-97`) — basta leer el archivo.

DIFF MÍNIMO exacto (evitar `crash.cpp` compartido; hacerlo Android-only):
archivo `host/src/platform/android_entry.cpp`, función `redirect_stdio` o nueva `install_android_crash_extra`
llamada desde `ma_host_android_run` (`android_entry.cpp:65`).
```diff
 extern "C" __attribute__((visibility("default"))) int ma_host_android_run(int argc, char** argv) {
     redirect_stdio();
+    // Android-only: cubrir lo que crash.cpp (compartido con macOS) no cubre.
+    signal(SIGABRT, [](int sig) {
+        const char msg[] = "[CRASH] SIGABRT (abort/CHECK); see system tombstone for backtrace\n";
+        (void)write(STDERR_FILENO, msg, sizeof(msg) - 1);
+        _exit(128 + sig);
+    });
     __android_log_print(ANDROID_LOG_INFO, "MacAndreas", "HOST_START argc=%d", argc);
```
Toca macOS: **no** (solo `android_entry.cpp`). Cambiar `crash.cpp` directamente **sí tocaría macOS: evitar**.

---

## H-06 (confianza media) — `nativeRun` JNI traga OOM y excepciones pendientes en silencio

Símbolos: `Java_org_macandreas_android_GameActivity_nativeRun` (`host/src/platform/android_jni.cpp:46-64`),
`GameRunner.run` (`android/.../GameActivity.java:390-395`).

Qué hace Metal/macOS: `main(argc,argv)` (`host/src/main.cpp:283`) recibe argv del shell; sin capa JNI, sin
`GetStringUTFChars`, sin local refs.

Qué hace Android:
```cpp
// android_jni.cpp:51-56
auto s = static_cast<jstring>(env->GetObjectArrayElement(args, i));
const char* utf = env->GetStringUTFChars(s, nullptr);
storage.emplace_back(utf ? utf : "");
env->ReleaseStringUTFChars(s, utf);
env->DeleteLocalRef(s);
```
Si `GetObjectArrayElement` devuelve NULL (OOM) o `GetStringUTFChars` devuelve NULL (OOM con excepción
pendiente), el código mete `""` y sigue; `ReleaseStringUTFChars(s, NULL)` y `DeleteLocalRef` con excepción
pendiente son no-ops inseguros según spec JNI. El resultado: un `--set clave=valor` de `CLASSIC_DEFAULTS`
(`GameActivity.java:60-86`, p.ej. `project2dfx.distant_light_shadows=false`) puede convertirse en `""` =
opción desconocida = `parse()` (`main.cpp:53-262`) devuelve `false` → `return 64` (`main.cpp:291`) →
`HOST_EXITED rc=64` (`GameActivity.java:393`) → `ActivityFinisher.finish()` (`GameActivity.java:407`) cierra
la Activity. En el mejor caso el mod que debía estar desactivado queda activado = glitches de Project2DFX
(sombras distantes, searchlights) aunque "los mods están desactivados por defecto". Además `nativeRun` corre
en `sGameThread` con stack de 64MB (`GameActivity.java:36,230`); un stack-overflow del intérprete no deja JNI
exception sino `SIGSEGV` en hilo juego (ver H-05).

Síntoma visual esperado: glitches de mods (sombras dobles, luces distantes corruptas) aunque el usuario
jura que "están desactivados"; o salida inmediata `rc=64` confundida con crash gráfico.

Falsificador barato: mirar la línea `MA_GAME status=STARTING args=...` (`GameActivity.java:225`): si contiene
un argumento vacío (doble espacio) o falta un `--set` de `CLASSIC_DEFAULTS`, el JNI tragó un NULL. En logcat:
`HOST_EXITED rc=64` sin `[CRASH]` = parse fallido, no glitch GL.

DIFF MÍNIMO exacto (solo `android_jni.cpp`, NO toca macOS):
archivo `host/src/platform/android_jni.cpp`, función `nativeRun`.
```diff
     for (jsize i = 0; i < n; ++i) {
         auto s = static_cast<jstring>(env->GetObjectArrayElement(args, i));
+        if (env->ExceptionCheck() || !s) {
+            env->ExceptionClear();
+            std::fprintf(stderr, "[JNI] arg %d missing (OOM), aborting\n", (int)i);
+            return 64;
+        }
         const char* utf = env->GetStringUTFChars(s, nullptr);
+        if (!utf) {
+            env->ExceptionClear();
+            std::fprintf(stderr, "[JNI] arg %d UTF failed, aborting\n", (int)i);
+            env->DeleteLocalRef(s);
+            return 64;
+        }
         storage.emplace_back(utf ? utf : "");
         env->ReleaseStringUTFChars(s, utf);
         env->DeleteLocalRef(s);
     }
```
Toca macOS: **no**.

---

## H-07 (confianza media) — `__remill_missing_block` / intérprete: lo mal-emulado sigue como si nada

Símbolos: `__remill_missing_block` (`host/src/dispatch.cpp:447-450`), `__remill_error`
(`dispatch.cpp:452-460`), `interpret` (`dispatch.cpp:281-295`), `interp_has_native`
(`dispatch.cpp:272-277`), `finish_call_slow` (`dispatch.cpp:328-342`), `guest_fatal`
(`dispatch.cpp:236-242`), `call_guest` ABI checks (`dispatch.cpp:395-409`).

Qué hace Metal/macOS: el mismo `dispatch.cpp` compartido, pero en macOS el flujo de diagnóstico es
`--trace-interp`, `--interpret`, `--trace-pc`, `--trap-nan` (`main.cpp:69-73,191-198`),
`shadow::install` (`main.cpp:409`), `difftest` (`main.cpp:406`): cualquier divergencia se caza en el acto.

Qué hace Android: `GameActivity.java:188-215` no pasa ninguno de esos flags salvo que el usuario añada
`--es args "..."` manualmente. El intérprete (`dispatch.cpp:281-295`) solo loguea `[INTERP] pc caller`
**la primera vez por pc** (`g_interp_seen`, `dispatch.cpp:285`) o si `g_interp_trace`; un bloque que se
emula *mal pero sin llegar a `unsupported`* (x87 redondeo, `CPUID` en `dispatch.cpp:469-471`, `RDTSC` en
`dispatch.cpp:472-476` con `monotonic_ns()*2` en `dispatch.cpp:124`, `segment` en `dispatch.cpp:303-326`)
no deja rastro tras la primera línea: sigue con `eip/esp/eax` ligeramente mal = matriz de sombra / plano de
stencil con un bit mal = sombra con forma incorrecta un frame de cada N. `finish_call_slow`
(`dispatch.cpp:330-341`) encima **deduplica** el aviso `[RET]` (`reported` set): la segunda vez que el guest
vuelve a sitio inesperado (típico en callbacks de sombra), silencio. `[ABI]` (`dispatch.cpp:396-407`) avisa
pero **corrige** (`esp/eip restaurados`, `dispatch.cpp:407-408`) y sigue: el frame sale con la sombra mal
pero sin crash. Y si sí llega a `unsupported`, `guest_fatal → _Exit(4)` (`dispatch.cpp:236-242`) pierde el
tail por H-02.

Síntoma visual esperado: sombras con forma incorrecta esporádica (una matriz mal emulada cada N frames),
"cosas sueltas" (un `call_guest` que deja `ebx/esi/edi/ebp` cambiados — solo logueado en `dispatch.cpp:402-405`
pero no corregido — corrompe el siguiente draw del mismo hilo).

Falsificador barato (sin rebuild): relanzar con `--es args "--trace-interp --interpret-range <sombra>"`
los rangos salen de `shadow::install` / `--shadow` (`main.cpp:87-99`); si el glitch desaparece al forzar
`force_interpret` (`dispatch.cpp:226-228`) o al revés aparece, es divergencia lift-vs-interp, no GL. Contar
`[INTERP]` únicos vs `[RET]` únicos en logcat: muchos `[INTERP]` + cero `[RET]`/`[ABI]` = emulación silenciosa.

DIFF MÍNIMO exacto (compartido `dispatch.cpp`: **SÍ tocaría macOS — evitar como cambio por defecto**;
alternativa sin tocar macOS: solo documentación + flags):
```diff
 // dispatch.cpp:330-342 — NO APLICAR sin revisión macOS; se cita como referencia.
-                if (reported.insert(...).second) {
+                if (reported.insert(...).second || (reported.size() % 100 == 0)) {
                     std::fprintf(stderr, "[RET] return to 0x%08x while 0x%08x was expected, continuing there\n", ...);
```
Preferencia: **no cambiar `dispatch.cpp`**; en Android basta con exponer `--trace-interp` vía `--es args`
(ya existe, `GameActivity.java:210-215`) y subir `[RET]/[ABI]` a ERROR en `android_entry.cpp` (H-02). Toca
macOS: **sí si se edita `dispatch.cpp` → no hacerlo; hacerlo en `android_entry.cpp` no toca macOS**.

---

## H-08 (confianza media) — `com_unimplemented` / `com_noop` devuelven éxito de algo no hecho

Símbolos: `com_unimplemented` (`host/src/win32/com.cpp:97-112`), `com_noop` (`com.cpp:114`),
`ComInterface::vtable` fallback `m.fallback` (`com.cpp:76-77`).

Qué hace Metal/macOS: mismo código compartido; en macOS la ruta de juego con mods desactivados puede no
llamar a esos métodos (p.ej. queries de oclusión de Project2DFX), así que el "éxito falso" no se manifiesta.

Qué hace Android: `com_unimplemented` loguea **una sola vez por método** (`g_unimplemented_seen`,
`com.cpp:103-110`) con prio INFO (H-02) y devuelve `def->value` (normalmente `S_OK`/`0`):
```cpp
// com.cpp:97-112
void com_unimplemented(ApiCall& c) {
    ...
    std::fprintf(stderr, "[COM] %.*s!%.*s not implemented (caller 0x%08x), returning 0x%08x\n", ...);
    c.ret(def->value);
}
```
El guest cree que la query / `GetRenderState` / `QueryInterface` (`win32/dsound.cpp:632`,
`win32/dshow.cpp:354` mismo patrón `refused` pero con log) funcionó y **omite el fallback**: p.ej. una
occlusion-query no implementada que devuelve "0 píxeles visibles" hace que el juego salte el draw de sombra
= sombra que parpadea (un frame sí, un frame no según el valor residual). Como el log es *once* e INFO, los
logs previos ("0 errores") son compatibles con cientos de llamadas posteriores invisibles.

Síntoma visual esperado: sombras intermitentes ligadas a queries/estados (no a geometría): desaparecen cuando
la cámara mira a cierto lado (oclusión), formas "sueltas" (un objeto que debía ocultarse no se oculta).

Falsificador barato: `logcat | grep -c "not implemented.*returning"`: si hay ≥1 línea `[COM] ... not
implemented`, el juego ya tomó al menos una decisión con un valor ficticio. Repetir la escena: si el glitch
es determinista por cámara (no por tiempo), apunta a query, no a race GL. `--es args "--trace-imports"`
(`main.cpp:69`, `thunks.cpp:110-112` `[API]`) muestra la tasa real (el `[COM]` once la oculta).

DIFF MÍNIMO exacto (compartido `com.cpp`: **tocaría macOS — evitar**; versión Android-only):
en `android_entry.cpp` subir `[COM]` a ERROR (H-02) + en `GameActivity --es args` usar `--trace-imports`.
Si aun así se quiere contar sin tocar macOS, añadir contador solo en el lado GLES donde se consume el
resultado (p.ej. contar draws saltados por query en `d3d9.cpp` requeriría tocar compartido → no). Toca
macOS: **sí si se edita `com.cpp` → preferir solo el cambio de prio en `android_entry.cpp` (no toca macOS)**.

---

## H-09 (confianza media-baja) — `GuestAllocator` devuelve `0` en silencio bajo presión

Símbolos: `GuestAllocator::reserve` (`host/src/guest_memory.cpp:95-105`), `alloc` (`guest_memory.cpp:107-139`),
`free` unknown (`guest_memory.cpp:141-151`), `reserve_guest_space` (`guest_memory.cpp:57-70`).

Qué hace Metal/macOS: Mac con 16GB+: `reserve`/`alloc` casi nunca devuelven `0`; si lo hacen, el `SIGSEGV`
posterior lo caza lldb con símbolos.

Qué hace Android: vivo V2244 con juego de 123MB + 77.980 trazas + texturas BC decodificadas en CPU
(`renderer_gles.cpp:512-516` `decode_bc` + `scratch_`): `reserve` (`guest_memory.cpp:99-101`) y `alloc`
(`guest_memory.cpp:119-131`) devuelven `0` sin log. Llamadores como `com_create` (`com.cpp:40-46`),
`ComInterface::vtable` (`com.cpp:81-84`), `upload_level` (`d3d9.cpp:510-529`, `lv.storage==0 → return`) o
`thunk_for` (sin check) siguen con `0` = `mem::ptr(0)` = *null guard* (`mprotect` en
`guest_memory.cpp:64-66` deja `kNullGuardEnd` sin acceso → SIGSEGV) o, peor, `upload_level` retorna sin
subir el nivel (`d3d9.cpp:515-517`): la textura de sombra queda con el nivel 0 viejo / cero = cutout con
forma incorrecta, sin error. En macOS este camino no se pisa.

Síntoma visual esperado: tras jugar un rato (streaming), sombras/texturas que se degradan a negro o a
cutout con forma rara, sin crash ni log.

Falsificador barato: `logcat | grep "\[HEAP\]"` (`guest_memory.cpp:149` es el único log del allocador):
si aparece `free of unknown block`, el heap ya está bajo estrés. Si el glitch crece con el tiempo de
sesión y se cura reiniciando, apunta a H-09/H-03, no a estado GL.

DIFF MÍNIMO exacto (compartido `guest_memory.cpp`: **tocaría macOS**; hacerlo Android-visible sin tocar
macOS es imposible desde GLES — documentar como "si se toca, con `#ifdef __ANDROID__`"):
```diff
 // guest_memory.cpp:99-101 — REFERENCIA, no aplicar sin revisión macOS.
     if (end > kAllocEnd) {
+        std::fprintf(stderr, "[HEAP] reserve %u bytes failed (OOM guest)\n", size);
         return 0;
     }
```
Toca macOS: **sí → evitar; preferir monitorizar vía `[HEAP]` + `pool-stats` existentes**.

---

## H-10 (confianza media-baja) — el anillo `Ring::wait` avisa pero sigue y pisa datos en vuelo

Símbolos: `Ring::wait` (`host/src/gfx/renderer_gles.cpp:1057-1063`), `pop` (`:1064-1069`),
`wait_for` (`:1073-1085`), `write` (`:1087-1110`), `close_frame` (`:1112-1120`).

Qué hace Metal/macOS: `renderer_metal.mm:956-992` (`ensure_cmd` + `submit` + `retire` + `frame_sem_`) hace
*stall correcto* por semáforo (3 frames en vuelo); si el frame anterior no terminó, el siguiente espera.
`stage()` (`renderer_metal.mm:1053-1063`) recicla por serial completado, nunca pisa.

Qué hace Android: `Ring::wait` hace `glClientWaitSync(..., 2s)` y si da `TIMEOUT/FAIL` solo imprime
(`renderer_gles.cpp:1058-1061`) y **sigue**: `pop()` destruye el fence igualmente (`:1065-1066`) y `write`
hace `memcpy(ptr+at)` (`:1103`) sobre memoria que la GPU aún lee = uniformes/vertices del draw de sombra
corruptos **un frame**. Además `close_frame` solo guarda fence si `ptr` (mapeo persistente,
`renderer_gles.cpp:1113-1116`): en fallback `glBufferSubData` (`:1104-1106`, Adreno sin
`EXT_buffer_storage`) no hay fences: `wait_for` es no-op y el `glBufferData` huérfano de `update_buffer`
(`renderer_gles.cpp:570-577`) + `write` compiten. El log previo `[GLES] stream rings ... persistent mapping
/ glBufferSubData fallback` (`renderer_gles.cpp:391-392`) dice qué camino tomó este Vivo, pero nadie lo
cruzó con el glitch.

Síntoma visual esperado: corrupción de **un frame** (sombra con vértices/uniformes a medias), más probable
con muchos draws por frame (sombras DECR/INCR + pools) y con `persistent mapping` bajo presión térmica
(Adreno baja relojes → fences tardan >2s solo en casos extremos; en la práctica el `TIMEOUT` es raro pero
el `wait_for` con `lap` (`:1073-1085`) tiene un off-by-one sospechoso: `f.lap+1 < lap` vs `== lap` — un frame
puede no esperar al fence que cierra sus propios datos).

Falsificador barato: `logcat | grep "stream ring fence wait"`: si aparece aunque sea una vez coincidiendo
con glitch, H-10 confirmado. Si el log de arranque dice `glBufferSubData fallback` en este Vivo, la
probabilidad sube (sin fences). Forzar menos presión con `--es args "--set project2dfx.draw_distance=1 ..."`
(ya en `CLASSIC_DEFAULTS`, `GameActivity.java:77-84`) y ver si el parpadeo baja: compatible con race de anillo.

DIFF MÍNIMO exacto (solo `renderer_gles.cpp`, NO toca macOS):
archivo `host/src/gfx/renderer_gles.cpp`, función `Ring::wait` + `pop`.
```diff
         static void wait(GLsync sync) {
             GLenum r = glClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, 2'000'000'000ull);
             if (r == GL_TIMEOUT_EXPIRED || r == GL_WAIT_FAILED) {
                 std::fprintf(stderr, "[GLES] stream ring fence wait %s\n", r == GL_TIMEOUT_EXPIRED ? "timed out" : "failed");
             }
         }
```
→
```cpp
        // Devuelve false si no se puede garantizar que la GPU terminó: el llamante debe hacer orphan+retry,
        // no pisar.
        static bool wait(GLsync sync) {
            GLenum r = glClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, 2'000'000'000ull);
            if (r == GL_TIMEOUT_EXPIRED || r == GL_WAIT_FAILED) {
                static int n = 0;
                if (++n <= 8 || n % 50 == 0) {
                    std::fprintf(stderr, "[GLES] stream ring fence wait %s (n=%d)\n",
                                 r == GL_TIMEOUT_EXPIRED ? "timed out" : "failed", n);
                }
                return false;
            }
            return true;
        }
```
y en `pop`/`wait_for` no destruir el fence si `wait` devuelve false (reintentarlo al siguiente `write`).
Toca macOS: **no**.

---

## Las 3 causas más probables NO cubiertas por los documentos previos

1. **H-02 + H-01: el "cero errores" es un artefacto del diagnóstico, no una prueba.** El pump trunca a 4096,
   baja `[GLES]/[CRASH]/[COM]/[INTERP]` a INFO y pierde el tail en `_Exit/abort`; el `debug_callback` calla
   tras 64 líneas. Que los logs digan "0 shader failed / framebuffer incomplete" no excluye un fallo GL/GLSL
   transitorio como causa del parpadeo de sombras. Primer paso: subir prio de `[GLES]/[CRASH]` a ERROR y
   quitar el tope mudo (H-01+H-02, ambos solo-Android, sin tocar macOS) y repetir la captura.
2. **H-03: envenenamiento de caché con el primer fallo (programa/FBO `0` guardado para siempre).** Un solo
   hipo (binario stale tras update Adreno, presión de memoria al compilar, FBO incompleto un frame durante
   streaming) deja el draw de sombra muerto hasta reiniciar: encaja con "sombras que parpadean / formas
   incorrectas / cosas sueltas" permanentes-en-sesión y con los 249/246 draws que *sí* llegan (los muertos no
   salen en `[DRAW]` porque `trace_draw` está tras los early-return). No está en D-01..D-23 ni en H-A/B/C.
3. **H-07: divergencia lift-vs-intérprete que sigue como si nada (`__remill_missing_block`).** Lo mal-emulado
   pero "soportado" (x87/CPUID/RDTSC/segmentos, `[RET]/[ABI]` deduplicados y autocorregidos) corrompe una
   matriz/uniforme de sombra un frame de cada N sin dejar rastro tras la primera línea `[INTERP]`. En macOS
   se caza con `--trace-interp/difftest/shadow`; en Android esos flags no se pasan (`GameActivity` no los
   pone, solo `--es args` manual). Falsificador sin rebuild: `--es args "--trace-interp ..."` y ver si el
   glitch cambia/desaparece.

---

## Nota sobre `MA_BLOCKER`

`MA_BLOCKER subsystem=...` solo se emite en arranque/fallo fatal (`renderer_gles.cpp:356-357` sin contexto
GL3.2, `renderer_gles.cpp:1698` "Metal is not available on Android", más el histórico `CreateDevice` citado
en `docs/android.md:33`). No hay ningún `MA_BLOCKER` en el camino de draws por frame: **la ausencia de
`MA_BLOCKER` en logcat no prueba que el frame esté sano**. Los fallos por frame usan `[GLES]` (INFO, con
tope) o silencio total (H-04). No confundir ambos canales al leer logs.
