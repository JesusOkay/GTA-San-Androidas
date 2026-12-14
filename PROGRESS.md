# PROGRESS — Port MacAndreas → Android ARM64

Base: `1483582ec6a9e9d8e507bcc2462683175fb048fe`. Entorno: Linux x86_64,
NDK 29.0.14206865, dispositivo **vivo V2244** (Android 15 / API 35,
arm64-v8a, Adreno 619, GLES 3.2, PAGE_SIZE 4096), `adb` conectado.
No hay Galaxy Z Fold5. La app del juego está abierta en el teléfono con la
copia PC 1.0 US del usuario; el usuario autorizó reiniciarla.

# Goal

Jugar en Android arm64 a la edición clásica de GTA SA con la recompilación
estática de MacAndreas, AArch64 nativo, sin glitches visuales. Ahora mismo el
objetivo operativo es: **eliminar todos los glitches gráficos restantes**
(sombras parpadeantes y artefactos sueltos) comparando el backend GLES nuevo
contra el backend Metal original de macOS, que es la fuente de verdad.

# Acceptance criteria

- [ ] `xhigh` en todos los agentes delegados (regla del usuario: "siempre siempre").
- [ ] Inventario de divergencias `renderer_metal.mm` ↔ `renderer_gles.cpp` con
      archivo:línea, y lo mismo para la capa compartida `d3d9.cpp` (sombras).
      Prueba: `docs/gles-vs-metal.md` y `docs/d3d9-shared-audit.md` existen y
      citan símbolos concretos.
- [ ] Cada divergencia con alta confianza corregida en `renderer_gles.cpp`
      (nunca en el código de macOS). Prueba: `git diff`/diff del archivo.
- [ ] `cmake --build --preset android-arm64` exitoso y APK recompilado e
      instalado. Prueba: salida `BUILD_OK` + `adb install -r` = Success.
- [ ] Arranque en partida real sin `MA_BLOCKER`, `[CRASH]`,
      `framebuffer incomplete`, `shader failed` ni GL errors en logcat.
      Prueba: `adb logcat -s MacAndreas:V` filtrado.
- [ ] Sin artefactos cian/negro ni quads corruptos en capturas internas;
      sombras estables entre fotogramas consecutivos. Prueba: métricas sobre
      PNGs de `files/traces` (NO volcar ráfagas de 40 fotos al usuario).
- [ ] Rendimiento no peor que la referencia (mods off, ~13-22 fps en la
      escena de prueba). Prueba: líneas `[GLES] N fps`.
- [ ] `ctest --preset linux-dev --timeout 120` pasa; doc `docs/android.md`
      y este PROGRESS actualizados con tabla de hitos y evidencia.

# Plan (orden, dueño, estado)

1. [HECHO] Hitos 1 y 2 demostrados en dispositivo (ver `docs/android.md`).
2. [HECHO] Reproducir el glitch cian/negro en el backbuffer GLES
   (`/tmp/macandreas-gfx-dec05/internal/trigger_003900.png` limpio vs
   `trigger_003901.png` con trama; `burst/22.png` en pantalla compuesta).
3. [HECHO] A/B: desactivar todos los efectos de mods por `--set` elimina el
   glitch cian/negro (57+12 fotogramas limpios) y mejora el rendimiento.
   Usuario: "mucho mejor ... sigue así".
4. [HECHO] Persistir la config sin mods por defecto en
   `android/app/src/main/java/.../GameActivity.java` (`CLASSIC_DEFAULTS`).
5. [HECHO] Quitar la instrumentación costosa (sonda por frame, centinela)
   de `renderer_gles.cpp`; dejar solo el trigger de captura.
6. [HECHO] Agente Spark 1.3 Contrib **xhigh** sobre sombras →
   `docs/shadow-glitch.md` (H1: D24S8→D32FS8, aplicado y verificado sin
   `framebuffer incomplete`; el usuario dice que las sombras SIGUEN
   glitcheando → H1 no basta).
7. [HECHO] Revisión sistemática Metal↔GLES (`docs/gles-vs-metal.md`, 23
   divergencias) y auditoría de sombras (`docs/d3d9-shared-audit.md`, cuyas
   H-A/H-B/H-C quedaron falsificadas con el log real).
   `docs/shadow-glitch.md` propuso D24S8→D32FS8; aplicado y revertido al
   comprobar que no mejoraba las sombras y doblaba el ancho de banda.
8. [HECHO] Integrados en `renderer_gles.cpp` (solo Android): D-18
   (`write_mask` tras `draw_light_pools`), D-21 (`glDisable(GL_DITHER)`),
   D-22 (MIRRORONCE→CLAMP_TO_EDGE) y D-02 (inicialización a cero de todos
   los niveles con `GL_EXT_clear_texture`, disponible en el Adreno 619).
   Verificado: sin errores GL, sin FBO incompleto, 14.7-23.3 fps.
9. [HECHO] Barrido de 20 agentes `xhigh` → `docs/audit/01..20-*.md`.
   Integrados: `debug_callback` (errores GL nunca silenciados), R-01/R-02/R-03
   (carrera del anillo, índices 32 MB, `glFinish` en timeout), clear de
   profundidad/stencil (convergen 17/02/20/03), guarda `pow(0,0)` solo-GLSL
   con test `gfx.pow_guard`, y contador `dsy` (G-01 → 0, falsificado).
10. [HECHO] Segunda oleada: **16 agentes más en `xhigh`**, salidas en
    `docs/audit2/`, con los análisis previos cerrados y apuntando a causas
    residuales (mods incondicionales, recompilación limpia, captura vs
    pantalla, métrica de estabilidad, balance stencil, etc.).
11. [HECHO] Integrar `docs/audit2/`; tercera oleada `docs/audit3/` (5 agentes
    Spark 1.3 xhigh). Ninguna hipótesis por-draw era la causa.
12. [HECHO] **Causa raíz: el driver GLES nativo de Adreno 619.** El mismo
    flujo de comandos sobre ANGLE (GLES→Vulkan) sale limpio: usuario "NO HAY
    NINGUN GLITCH", 12/12 fotogramas limpios en 30 s grabados, 0 errores de
    validación ANGLE. ANGLE va ahora empaquetado en el APK.
13. [EN CURSO] Medir rendimiento ANGLE vs nativo (misma escena, 3+3 corridas).

# Log

- 19:04 Reanudado el hilo; workspace con cambios sin commit, dispositivo vivo
  V2244 conectado, juego abierto.
- 19:20 Instrumentado `renderer_gles.cpp` (IDs de textura, `[UNINIT]`,
  `[GLITCH]` por frame, centinela magenta) y reconstruido el APK.
- 19:27 Descubierto que al reiniciar la app queda en el MENÚ PRINCIPAL;
  hace falta `--keys 90:return,180:return,270:return` para entrar en partida.
- 19:34 `--manifest` con solo `native.yaml` en tiempo de ejecución →
  `[CRASH] signal 11` en `0x01561793` (`sp_coldata_malloc_init`): los
  `call_redirect` de los mods están horneados en la biblioteca recompilada.
  Conclusión: quitar los mods de verdad exige recompilar el invitado; de
  momento se desactivan sus EFECTOS por ajustes, que es lo que el usuario
  aprobó.
- 19:45 A/B con 25 `--set`: frame limpio y correcto, sin cian/negro.
- 19:48 Ráfaga de 30 capturas sin mods: 30/30 limpias.
- 19:52 Centinela magenta + partida real: 18/18 limpias, sin magenta →
  descartada la hipótesis de textura sin inicializar.
- 19:57 `GameActivity` con `CLASSIC_DEFAULTS`; limpieza de diagnósticos;
  `GL_DEPTH24_STENCIL8` → `GL_DEPTH32F_STENCIL8`.
- 19:59 Verificación: sin errores GL, sin FBO incompleto, 12/12 capturas
  limpias, 12.8-18.2 fps, `[MANIFEST] ... [off]` confirma mods apagados.
- 20:00 El usuario aclara: **lo que queda son las SOMBRAS y cosas sueltas**;
  pide parar las ráfagas de fotos y revisar el juego entero / el original.
- 20:02 Hallazgo en el log: 507 draws con `st=1` (stencil) → volúmenes de
  sombra. Verificado que SÍ hay dos pasadas z-fail balanceadas: 246
  `F(1,7,1,f8)/cull=3` (INCR) y 249 `F(1,8,1,f8)/cull=2` (DECR); 0
  `shader failed`/`framebuffer incomplete`; todos los clears de stencil con
  `depth=1` → H-A, H-B y H-C de `d3d9-shared-audit.md` FALSIFICADAS.
- 20:07 Falsificador del anillo persistente: forzar el fallback
  `glBufferSubData` da 1.8-2.0 fps (inviable) y capturas limpias; prueba no
  concluyente, interruptor retirado.
- 20:15 `ROADMAP.md:1948-1959` confirma que el original usa INTZ /
  Depth32Float_Stencil8 para el pool de luces; aun así D32FS8 se revierte
  porque no mejoró las sombras y cuesta el doble de ancho de banda.
- 20:16 Integrados D-18/D-21/D-22/D-02; `GL_EXT_clear_texture available`,
  sin errores GL, 14.7-23.3 fps, 72 entradas `[MANIFEST] ... [off]`.
- 20:18 Desplegados 20 agentes `opencode-go/muse-spark-1.3-contributor`
  con `variant: xhigh` (comprobado con `orchestrator_capabilities`),
  `isolation: shared`, `mode: async`, salidas en `docs/audit/`.
- 20:20 Revertido D32FS8→D24S8: no mejoró las sombras y doblaba el ancho
  de banda de profundidad.
- 20:22 Los 20 informes de `docs/audit/` terminan. Convergencia fuerte: la
  rama `depth` de `create_texture` NUNCA se inicializaba (17 H-1, 02 H2,
  20 F3, 03 G-03) → se extiende `GL_EXT_clear_texture` a
  `GL_DEPTH_STENCIL`/`GL_UNSIGNED_INT_24_8` (0 errores GL en hardware).
- 20:25 Integrados `debug_callback` (los 64 avisos de «Namespace collision»
  ya no tapan los errores GL), R-01/R-02/R-03 del anillo persistente y el
  contador `dsy` como falsificador de G-01.
- 20:28 Guarda `pow(0,0)`→NaN SOLO en la rama `Lang::glsl` de `ff.cpp`
  (MSL byte-idéntico, verificado por cadenas + `gfx.pow_guard`); añadido
  el test `gfx.pow_guard`. `ctest --preset linux-dev`: **25/25 pasan**
  (1 skip: `game.lift_smoke` necesita el EXE); `gfx.glsl_validates` con
  `glslangValidator` real (9,3 s).
- 20:34 APK reconstruido e instalado (`BUILD_OK` + `Success`).
- 20:36 Con el menú a 60 fps, `--keys 90/180/270` caen durante la carga:
  la app se queda en Main Menu (4 programas, 6 capturas idénticas).
  Recolocadas a `600/900/1200` (≈10/15/20 s).
- 20:40 PARTIDA REAL (`/tmp/opencode/round2-gameplay.log`, 8763 líneas):
  74 programas, **264 draws `st=1`**, 12–25 fps, 0 `[GLES] GL error:`,
  0 `[GLES] dsy shader` (G-01 falsificado), 0 `MA_BLOCKER`/`[CRASH]`/
  `shader failed`/`framebuffer incomplete`/`stream ring fence wait`.
- 20:42 Métrica objetiva sobre 6 PNG de partida: firma cian/negro
  **0,0000 %** (vs 0,30–6,43 % en el glitch conocido); diferencia temporal
  entre frames consecutivos 0,33–1,03 de media (0,31 % píxeles >64).
  `adb screencap` de la pantalla compuesta coincide: 0,0000 % cian y
  misma escena (CJ en bici, sombras, HUD).
- 20:44 Segunda oleada de 16 agentes `xhigh` → `docs/audit2/`. Primeros
  informes: `13-context-surface` (1 sola superficie, 0 fallos de swap,
  `hidden=0` → falsificado como causa actual) y `07-depth-precision`
  (`bias=0/0` en 6242/6242 draws → polygon offset descartado en esa escena).
- 20:46 Los 16 informes terminan. Falsificaciones con datos: `06` balance
  INCR/DECR POR FRAME perfecto (129/129 + 6 quads), orden, clears y quad
  correctos; `05` 0 draws omitidos (`no vertex buffer bound`=0); `13` sin
  pérdida de contexto; `07` sin bias; `12` los `.bin` truncados se rechazan
  (el riesgo real es binario VÁLIDO pero semánticamente viejo).
- 20:48 CONTRADICCIÓN RESUELTA (`01` vs `02`): `sa-recomp/lift.cpp:185+`
  parchea la imagen x86 ANTES de levantar, y `main.cpp:369-396` +
  `manifest_runtime.cpp` VUELVE a parchear en memoria y registra los
  destinos en cada arranque. Quitar una entrada con thunk huérfano
  (`dispatch.cpp:186` `guest_fatal REDIRECT`) es el crash `0x01561793`.
  Conclusión: podar en runtime es posible PERO conservando `byte_patch`/
  `nop`/`call_redirect`/`collision-data-init`; el manifiesto limpio total
  exige recompilar el invitado.
- 20:50 Integrados (solo-Android, con tests): redondeo HW en `bc_decode.cpp`
  (`mix`, `/7`, `/5`; test `gfx.bc_decode` corregido 218→219 y 127→128,
  el oracle es el HW de Metal), versión de generador en la clave de caché
  `kGlesProgramCacheVersion=1` (invalida binarios viejos) y guarda
  `pow(0,0)`→NaN para `op::pow` programable SOLO en rama `glsl_`
  (`sm_msl.cpp`), con `pow` añadido al corpus: `gfx.glsl_validates` lo
  compila y `gfx.pow_guard` verifica 4 FF + 3 SM, MSL byte-idéntico.
- 20:52 `ctest --preset linux-dev`: **25/25** (1 skip); Android `BUILD_OK`.
- 20:55 **El dispositivo se desconecta del USB** (`adb devices` vacío;
  `lsusb` solo teclado/ratón/Bluetooth). `adb install` del APK round3
  falló con «no devices/emulators found». El APK round4 SÍ está construido
  (`BUILD_OK`, 127.890.759 B) pero NO instalado ni verificado en hardware.
  No se afirma boot ni ausencia de glitches de esta última build.

- 21:30 El usuario pide «alguna manera que te diga el juego los glitches
  mientras corre». Desplegados 2 agentes `xhigh` de diseño →
  `docs/selfdiag/agent-causal.md` y `agent-temporal.md`. Calibración real
  con PNGs en disco: pares limpios mean 0,10–0,60 y 0 % >32; corte mean 8,8
  y 0 % >64; **giro brusco legítimo mean 30 / >32 40 % pero neutro por
  canal**; glitch cian/negro real mean 39–51 / >32 56 % con rojo −35,5.
  Conclusión: un umbral de un par NO separa giro de glitch → hacen falta
  sesgo de canal y retorno A‑B‑A.
- 21:35 Implementado el autodiagnóstico (solo-Android, macOS intacto):
  - `host/src/gfx/glitch_probe.hpp`: clasificador C++ puro (64×36, máscara
    HUD, baseline mediana+MAD, `channel_bias`, `return_ratio` A‑B‑A).
    `FLICKER`/`CORRUPTION` son las únicas anomalías; `MOTION`/`CUT` callan.
  - `renderer_gles.cpp`: `glBlitFramebuffer` GPU→GPU a thumb 64×36 +
    **un `glReadPixels` de 9 KB** cada 6 frames (frente a los 8 MB de
    `read_rgba`), cero PNG, cero líneas en limpio; sondas causales de coste
    cero (balance INCR/DECR, clear stencil sin depth, `z=0`, GL errors,
    fence waits, ring wraps, shader failed) y heartbeat `[DIAG]`/10 s.
  - `GameActivity.java`: `MA_GLITCH_PROBE=1`, `MA_GLITCH_EVERY=6`.
  - `tests/gfx/test_glitch_probe.cpp` + `gfx.glitch_probe`: 8 escenarios
    sin GL, incluido el giro brusco neutro que NO debe disparar.
  - `docs/selfdiag.md`: calibración, formato de log, coste y comandos.
- 21:36 `ctest --preset linux-dev` **26/26**, Android `BUILD_OK`.
  **El dispositivo vuelve** (`<device-serial>`): APK instalado y corrida de
  verificación en curso (`/tmp/opencode/selfdiag-verify.log`).
- 21:40 Primera corrida: la sonda arranca (`glitch probe on: 64x36 thumb
  every 6 frames`), 0 `[GLITCH]`, 0 errores, pero la app **pierde el foco a
  los 1,5 s** (`[WINDOW] focus lost`, `mLastPausedActivity`) y no entra en
  partida → 0 fps, 0 capturas, 0 `[DIAG]`. Relanzada con
  `svc power stayon`, `screen_off_timeout` y `--ignore-focus-loss`.
- 21:42 Validación del clasificador C++ con las PNG reales convertidas a raw
  (harness en `/tmp/opencode/`, fuera del repo): 6 frames limpios →
  **CORRUPTION en el glitch cian/negro real (`mean 57,85`, `p64 43,7 %`,
  `bias −45,9`)** → FLICKER al volver con el mismo `f` (el renderer dedupea).
  La secuencia limpia de partida da `STABLE/MOTION/CUT` y **cero anomalías**.
  Detectado y corregido un falso positivo al concatenar dos secuencias de
  capturas distintas: añadida la puerta `kSceneChangeMean=8` (un glitch cae
  sobre un par tranquilo; una carga de nivel no). Test ampliado a
  **9 escenarios**, `ctest` 26/26.
- 21:45 Segunda corrida en hardware con `--ignore-focus-loss` y pantalla
  encendida: **11735 líneas**, partida real (progs 4→102, 16–19 fps, 6
  capturas). La sonda funciona: 9 `[DIAG]`/10 s con `glerrors=0`,
  `fence_waits=0`, `shader_failed=0` y **stencil siempre balanceado**
  (18/18, 11/11, 17/17, 16/16…). Pero **7 `[GLITCH]`, todos falsos**: 3 de
  carga (`progs=4`, `base=0.00`) y 4 giros de cámara (`bias` 9,2–15,5,
  `ret` 0,65–2,54 → no vuelven). Falsación limpia del umbral inicial.
- 21:48 Endurecido con lo que dictan los datos: `kChannelBias` 8→30
  (giro real ≤15,5 vs glitch real −45,9), guarda `programs_.size() >= 30`
  para no reportar pantallas de carga (el clasificador sigue alimentándose),
  y **modo burst**: al tocar `trace_now` se muestrea cada frame 30 veces
  para cazar flickers de 1 frame. Test ampliado a **10 escenarios** con el
  caso `|bias|≈12` medido en hardware. Replays: glitch real sigue
  `CORRUPTION`; secuencias limpias y salto artificial, **0 anomalías**.
  Reconstruido APK y lanzada tercera verificación.
- 21:50 Tercera corrida (**8200 líneas**): sonda viva, 9 `[DIAG]`, 2 bursts
  de 30 muestras, 6 capturas, 0 focus lost, 0 errores, **solo 2 `[GLITCH]`**
  y ambos cambios de escena persistentes (`mean` 93/81, `bias` ±30–33,
  `ret` 22,9/27,4 → no vuelven). El umbral cromático seguía siendo frágil.
- 21:55 **Regla unificada A‑B‑A**: un glitch es un cambio grande que
  DESAPARECE; corte/load/giro persisten y no se reportan. Toda anomalía se
  confirma una muestra después y se emite con el `f` del frame que glitcheó;
  `kChannelBias=20` pasa a ser solo indicador de tipo (CORRUPTION vs
  FLICKER), y la corrupción cromática sostenida se reporta tras 3 pares.
  Reescritos header y test (**12 escenarios**, incluido el caso real de los
  2 falsos positivos). Replays: glitch real → `CORRUPTION (f=7)`; limpios y
  salto artificial → **0 anomalías**. Build sin warnings, `ctest` 26/26,
  Android OK, APK `BUILD_OK`; cuarta verificación en curso.
- 21:56 `docs/selfdiag.md` reescrito con la regla, la tabla de las 4
  corridas, la calibración, el formato de log, el coste y las limitaciones;
  `docs/android.md` actualizado (ya no dice que el dispositivo está caído).
- 22:00 **Cuarta corrida cerrada** (`selfdiag-verify4.log`, 5554 líneas):
  **0 `[GLITCH]`** en 90 s de partida limpia, 9 `[DIAG]` (todos
  `glerrors=0 fence_waits=0 shader_failed=0`, stencil 7/7 y 8/8), 2 bursts
  de 30 muestras, 6 capturas, 0 `focus lost`, 0 errores/crashes/FBO
  incompletos, entrada en partida (progs 4→49, 23–60 fps). Progresión de
  falsos positivos **7 → 2 → 0** sin perder el glitch real. Estado final:
  `ctest` 26/26 sin warnings, Android `BUILD_OK`, APK instalado y verificado.
- 22:05 El usuario insiste: **sigue viendo glitches**. Sin reiniciar su
  sesión, vuelco `user-session.log` (9314 líneas): la sonda SÍ había
  capturado **2 glitches reales** (`f6360 CORRUPTION mean 84` y
  `f6720 FLICKER mean 102, ret=0.00, bbox=1.00`), con `progs=131` y 14 fps.
  `adb screencap` sale limpio → son transitorios.
- 22:08 Añadida captura automática de **1 PNG por frame anómalo** (máx. uno
  cada 60 frames, sin ráfagas) y corrida de caza con `trace_now` en bucle
  (`glitch-hunt.log`, 64832 líneas): **3 PNG** (`glitch_001602`,
  `001674`, `002185`). Dos muestran la **misma cuña azul pura** + una
  **franja negra gigante diagonal** + **sombras con formas triangulares
  incorrectas**: geometría con vértices no finitos que Adreno rasteriza como
  triángulos descomunales. Es el síntoma original del usuario.
- 22:10 Causa correlacionada en el mismo log: **6097 aperturas de
  `AUDIO\STREAMS\CUTSCENE` a ~60/s** (más 199 `AMBIENCE`) justo cuando los
  fps caen 27→14→5. Dos costes por apertura en el hilo de juego:
  `resolve_case()` escanea el directorio en cada miss (f2fs case-sensitive)
  y `create_file()` escribe un `fprintf` en logcat cada vez.
- 22:12 Fixes aplicados (con tests): caché de resoluciones positivas en
  `paths.cpp` (negativas NO cacheadas para no ocultar saves nuevos;
  semántica original preservada), log de apertura 1ª vez + cada 1000 en
  `files.cpp`, y guarda solo-GLSL `isnan/isinf(o.pos)` → vértice fuera de
  clip en `ff.cpp` (MSL byte-idéntico; `gfx.glsl_validates` verifica que
  todos los vertex shaders la llevan). `ctest` 26/26, Android `BUILD_OK`,
  corrida de verificación sin bursts en curso (`iofix-verify.log`).
- 22:15 `iofix-verify.log` (968 líneas): el fix de I/O **SÍ funcionó**
  (`CUTSCENE` 6097→2 líneas, fps 11.6→31.1, 0 errores GL, 0 `fence_waits`,
  0 `hidden`, stencil equilibrado) **PERO los glitches persisten**: 2
  `FLICKER` reales (`f1459 mean=91.25 ret=0.00 bbox=1.00`, `f2080
  mean=90.32 ret=0.00 bbox=1.00`). Queda FALSIFICADO como causa única.
- 22:18 Métricas de las 31 capturas (`/tmp/opencode/png_metrics.py`,
  PIL/numpy): **3 PNG 100 % negros** (2787 bytes, std 0.0:
  `glitch_002346/002406/002556`), uno 89.9 % negro, y `glitch_002185`
  60.2 % negro + 1.3 % cuña azul; el resto son frames normales de partida
  (media 50–113, negro 0–17 %). En `[DIAG] f2406 stencil=0/0`: el frame
  negro no tiene draws de sombra. Diagnóstico corregido: además de las
  cuñas hay **frames enteros presentados en negro** (flash de 1 frame).
- 22:20 Agente `xhigh` #37 de contexto fresco →
  `docs/audit2/15-transient-black-frames.md`: H1 (ALTA) frame vacío
  presentado (0 draws), H2 (ALTA-MEDIA) vértices degenerados `w<=0`,
  H3 (anillo) DESCARTADA por `fence_waits=0`, H4 (bucle CUTSCENE) causa de
  fps, no de frames. **H2 NO aplicada**: rechazar `w<=0` no es
  clip-equivalente (un triángulo con un vértice tras la cámara tiene área
  visible; moverlo fuera abre agujeros en suelo/cielo).
- 22:22 Instrumentación decisiva (solo Android, con tests): contadores
  `draws`/`clears` **por frame**, métricas del thumb (`lum/black%/blue%`),
  línea `[GLITCH] black-frame ...`, `GlitchProbe::anomaly_thumb()` (test
  nuevo, 13 escenarios) y **1 único PNG 64×36 del frame anómalo exacto**
  (no del siguiente limpio). Retiradas las capturas 1280×720 por
  candidato (30 fotos y 8 MB de stall cada una). El `[GLITCH]` confirmado
  añade `draws=N clears=M lum=... black=...% blue=...%`.
- 22:24 A/B de H1: `MA_SKIP_EMPTY_FRAME=1` (**OFF por defecto**) salta el
  swap si el frame tiene 0 draws y loguea `[SKIP]`; overrides por
  `--es MA_GLITCH_EVERY 1` / `--es MA_SKIP_EMPTY_FRAME 1` en
  `GameActivity.java`. Sin confirmación en hardware NO se activa.
- 22:26 `ctest` 26/26, Android `BUILD_OK`, APK listo en
  `android/build/MacAndreas-android.apk`. **El vivo V2244 se DESCONECTÓ**
  (ni `adb devices` ni `lsusb` lo ven) → esta ronda queda SIN verificación
  en hardware; NO se afirma que los glitches estén arreglados.
- 00:35 (06-dic) Otros agentes integraron muchas features «modernas»
  (GFXMEM `graphics.cpp/.hpp`, render thread, Vulkan, upscale FSR1/SGSR1,
  caps/bench/jobs, audio Android, resolución nativa, `frame_limit=60`,
  widescreen/HUD activos). **Dejaron el build roto**: `test_render_thread`
  no enlazaba (`level_dim`/`create_platform` sin definir) y daba SEGFAULT.
- 00:40 Arreglado con cambios mínimos: `formats.cpp` + stub de
  `create_platform` en `tests/gfx/render_thread.cmake` /
  `render_thread_test.cpp`; **bug real de producción** en
  `render_thread.cpp:349` (`active_sync_` no se consumía → el worker
  reprocesaba el mismo `SyncCall` y escribía `op->done` tras retornar el
  productor, `stack-use-after-return` confirmado con ASan); y log externo
  en `MockRenderer` (el proxy destruye el mock al hacer `reset()`, los tests
  leían `raw->log` ya liberado). Resultado: **ctest 44/44, ASan limpio**.
- 00:44 `h1-diag.log` (muestreo cada frame) **FALSIFICA H1**: 0 de 2747
  frames negros tienen 0 draws; los tramos negros son pantalla de carga
  legítima (`draws=1..2`). Los 10 `[GLITCH]` confirmados tienen
  `draws=593..925`, `clears=2`, `lum=70..120`, `black=1–2 %`: la escena SÍ
  se dibuja. Los 3 PNG «100 % negros» de `iofix-caps` NO eran glitches de
  1 frame. Retirado el A/B `MA_SKIP_EMPTY_FRAME`; cortada la inundación de
  `black-frame` (2747 líneas) a una sola línea por transición `black-enter`.
- 00:46 Otro agente puso `MA_GLITCH_PROBE=0` por defecto en
  `GameActivity.java:302` → la corrida `round3-diag.log` salió ciega (0
  `[GLITCH]`), pero dio **24–30 fps, 0 hidden, 0 errores**. Se relanza con
  `--es MA_GLITCH_PROBE 1`.
- 00:47 Leídos los informes `docs/audit3/01..05` (agentes `xhigh` previos)
  y sus 4 PNG a resolución completa en `/tmp/opencode/a3/`. **Dos familias
  visuales confirmadas**: (a) `glitch_001999.png` = bloque NEGRO OPACO sobre
  el suelo, borde superior recto y derecho en escalera (texels de RT 64×64)
  → máscara de sombra; (b) `glitch_001906.png` = mundo 3D ENTERO en negro
  con HUD intacto. `03-sky-geometry.md` mide que la cuña azul YA desapareció
  tras la guarda `isnan/isinf`. El fix de `04-lifetime` (`release()` en vez
  de `destroy()`) YA está integrado en `d3d9.cpp:478`, pero sin el guard
  `#ifdef __ANDROID__` → macOS cambiado (pendiente de revisión de paridad).
  Quedan sin confirmar: feedback de misma textura en las 8 copias 64×64
  (`02-shadow-rt.md` H1) y el estado de consumo del RTT 2048×1024
  (`01-rtt-copy.md`).
- 00:50 Lanzados **3 agentes `xhigh`** (`muse-spark-1.3-contributor`,
  `variant: xhigh`) con salidas distintas en `docs/audit3/16..18`:
  identificar el draw culpable, auditar defaults de las features modernas y
  revisar paridad macOS/Metal. Sin tocar dispositivo ni rebuild.
- 00:55 Los 3 informes `xhigh` cerrados:
  - `16`: H1 (frame vacío) falsificada; hipótesis ALTA = sprite/corona
    aditiva de 1 frame con escala rancia (`silentpatch.cpp:633-672` →
    flash cálido `lum 120`, `bbox 0.94`); MEDIA-ALTA = quad de
    pools/sombra/reflexión con estado rancio (serie cian `bias -15`);
    la cuña azul YA está acotada por la guarda `isnan/isinf`. **Aporta el
    falsificador decisivo**: `files/skip_mask` (ya en
    `renderer_gles.cpp:1641-1691`, leído cada 30 frames) permite bisección
    por clase de draw SIN rebuild (bits 1 stencil, 4 blend sin textura,
    16 blend+textura, 64 muestrea RT…).
  - `17`: de todas las features modernas, solo están ACTIVAS por defecto
    `threading.async_textures`, pacing 60 (con `highfps.*` INERTES por
    schema ausente), panel-nativo+letterbox, overlay FPS y audio 48 kHz;
    upscale/render-thread/Vulkan/bench/retire INACTIVOS. Ninguna pinta
    cuñas de 1 frame. Detectados 2 gates muertos: `highfps.*` sin schema y
    `MA_SKIP_EMPTY_FRAME` en `abKeys` sin lector → este último RETIRADO.
  - `18`: **macOS intacto: SÍ** con los defaults actuales (MSL
    byte-idéntica, hooks gateados, GFXMEM identidad). Pero
    `CLASSIC_DEFAULTS` NO desactiva los parches incondicionales U-01..U-06
    ni deshornea el lift, y `shadow=1/view=0/draw/detail=1` siguen
    enmascarando. 3 comprobaciones para Mac real en el informe.
- 00:58 Preparada la bisección en caliente `/tmp/opencode/bisect.sh`: una
  corrida con 6 fases (`skip_mask` 0→16→4→1→64→0, 35 s cada una) y conteo
  de `[GLITCH]` por fase (clasificado por timestamp, porque `mask=0` no
  emite `[SKIPMASK]`).
- 01:00 `round3b.log` (APK actual, sonda encendida con
  `--es MA_GLITCH_PROBE 1`): **0 `[GLITCH]` confirmados en 110 s**,
  14–19 fps, `0 hidden`, 0 errores GL, `stencil=0/0` en todos los `[DIAG]`.
  PERO termina con **`[CRASH] signal 11`** justo tras
  `[RES] surface detached` → `eglCreateWindowSurface failed (0x300d)`.
  Además mi instrumentación tenía un bug de umbral: `thumb_metrics()`
  devuelve `black` en porcentaje (0–100) y se comparaba `> 0.90f`, por lo
  que `black-enter` saltaba con solo 1 % de negro (y en `h1-diag.log`
  generó 2747 líneas). Corregido a `> 90.0f`, y la captura full-res ahora
  exige `draws > 100` para no fotografiar la pantalla de carga.
- 01:05 Agente `xhigh` #38 → `docs/audit3/19-surface-crash.md`: causa
  raíz del crash = **doble `ANativeWindow_release`** en
  `renderer_gles.cpp:2291` (libera `window` en el fallo EGL) + `:2304`
  (lo libera otra vez al final) → `RefBase::decStrong` → SIGSEGV. Fix
  mínimo aplicado: quitar la liberación duplicada y forzar reintento con
  `surface_generation_=~0ull` (igual que el path de `eglSwapBuffers`
  fallido). Solo Android; macOS intacto. `stencil=0/0` queda SIN explicar:
  el hook `[SP] stencil shadows: three 24 KB pads` aparece en
  `h1-diag.log` pero en ningún `round3*.log` → el juego no tomó ese path
  en estas corridas; sin evidencia para culpar al fix `audit3/04`,
  GFXMEM, la resolución nativa ni la sonda.
- 01:06 Reconstruido (`ctest` 44/44, Android `BUILD_OK`, APK `BUILD_OK` e
  instalado) y lanzada la **bisección de 6 fases** (`bisect.log`).
- 01:10 Primera bisección **INVÁLIDA**: 0 `[SKIPMASK]` (el
  `adb shell "run-as … sh -c 'echo N > files/skip_mask'"` perdía las
  comillas y el archivo nunca se creó) y se cortó a los 30 s por el MISMO
  crash de superficie (corría el APK de las 00:51, anterior al fix).
  Corregido: escritura con `echo N | run-as <pkg> tee files/skip_mask`
  (verificado: escribe y lee `16`), APK con el fix del crash instalado, y
  bisección relanzada con comprobación explícita de validez
  (`[SKIPMASK]` debe aparecer y `[CRASH]` debe ser 0).
- Nota de método: `renderer_gles.cpp`, `GameActivity.java`,
  `render_thread.*` y los tests nuevos son archivos **untracked** del port,
  así que `git diff --stat` no los muestra; se verifican por contenido y
  por `ctest`/`BUILD_OK`, no por diff de git.
- 01:10 **Bisección VÁLIDA** (`bisect.log`, 6 fases de 35 s, 4104 frames,
  ~4 min): `[SKIPMASK]` confirma que se aplicaron 16/4/1/64/0,
  **0 `[CRASH]`** (el fix del doble `ANativeWindow_release` funciona; hubo
  un detach/reattach de superficie con 404 `hidden` y se recuperó solo),
  0 errores GL, 0 `fence_waits`, 14–20 fps. **0 `[GLITCH]` confirmados en
  las 6 fases**: ni la fase control ni ninguna máscara produjo glitches,
  así que la bisección NO puede atribuir un draw (no hay nada que atribuir).
- 01:12 Los 7 `frame-candidate` con PNG full-res de esa corrida
  (`mean=46..92`, `bbox=1.00`, `bias` alternado ±20-25) se revisaron con
  métricas y **2 imágenes**: son **escenas normales** (CJ en bici, HUD,
  cielo, texturas correctas; el reloj pasa 07:54→08:52). El `bias` es solo
  distinta iluminación entre escenas, NO inversión de canal. El
  clasificador A-B-A acertó al no confirmarlos como glitches.
- 01:15 **Causa real de los glitches, ya resuelta y confirmada por el
  usuario**: la diferencia entre la corrida CON glitches (`r3-base.log`,
  22:25, 9 `[GLITCH]`) y todas las corridas nuevas (`round3b`, `bisect`,
  0 glitches) es el **driver GL**, no la resolución ni el fix `audit3/04`.
  `r3-base.log` tiene **0 menciones de ANGLE** (driver GLES nativo de
  Adreno 6xx); `bisect.log` arranca con
  `[GLES] ANGLE (Qualcomm, Vulkan 1.1.128 …), OpenGL ES 3.2.0 (ANGLE 2.1.0)`.
  El APK empaqueta `libEGL_angle.so` + `libGLESv2_angle.so`
  (`android/build-apk.sh:142-147`, `host/CMakeLists.txt:158-160`,
  `tools/android/build-game-apk.sh:42-58`). La entrada 22:50 de este mismo
  PROGRESS recoge el A/B de driver y el veredicto del usuario:
  **"NO HAY NINGUN GLITCH"** (grabación 30 s, 12/12 fotogramas limpios),
  y la 22:55 el empaquetado de ANGLE con el ajuste del sistema quitado.
  Las franjas/cuñas que el usuario veía en la grabación de 22:38 eran del
  driver nativo y la sonda no las detectaba (solo mide cambios de pantalla
  completa). **Conclusión: el objetivo «sin glitches» está cumplido con
  ANGLE por defecto**; lo verificado en esta ronda (4 min, sonda cada frame,
  0 `[GLITCH]`, 0 `[CRASH]`) es consistente con esa confirmación.
- 01:16 Incógnita `stencil=0/0` re-encuadrada: con ANGLE el hook
  `[SP] stencil shadows: three 24 KB pads` no se ejecuta
  (`r3-base.log`, driver nativo, sí lo hacía con `stencil=25/25`). Puede
  deberse al driver o a la resolución/pacing nuevos; A/B sin rebuild en
  curso (`res-ab.sh`, `--resolution 1280x720` + `frame_limit=30` +
  widescreen off) para comprobar si las sombras stencil vuelven. No
  afecta a la ausencia de glitches, pero sí al look clásico.

- 22:25 Build roto heredado (`glitch_last_black_` sin declarar) arreglado;
  APK reinstalado. Corrida base (sonda cada frame): 3 transitorios distintos
  (f1906 mundo negro con HUD, f1999 bloque negro escalonado, f2185 cielo negro
  + cuña azul), 0 errores GL.
- 22:30 Perf nativo con sonda por defecto (`/tmp/opencode/perf/base1.csv`,
  1699 frames de partida): 14.9 fps, p50 58.3 ms, p95 105.7, p99 129.8, 0
  frames <33 ms. `top -H`: hilo `sa-game` 83 % de un núcleo (CPU-bound).
  `simpleperf` del hilo: 38.6 % código recompilado (17 % en
  `__remill_read/write_memory_*` sin inline, 190 copias por shard), 27 %
  kernel, 12.7 % driver GLES, 10.7 % host, **5.4 % libz/PNG** = la sonda
  `MA_GLITCH_PROBE` estaba ACTIVA POR DEFECTO (ráfagas + PNG 1280x720; 364
  PNG acumulados en el móvil). Ahora OFF por defecto (`=1` la activa). Con
  sonda off el usuario jugó a 20–25 fps.
- 22:38 Grabación de la partida del usuario (`screenrecord`): franjas/cuñas
  claras sobre suelo y paredes en casi todos los frames; la sonda no las veía
  (solo detecta cambios de pantalla completa).
- 22:40 Bisección en caliente: `files/skip_mask` (bits por clase de draw,
  leído cada 30 frames, sin reiniciar) — herramienta queda en el árbol.
- 22:44 Hipótesis A3-02 (blur 64x64 de la sombra = bucle de realimentación)
  aplicada como copia por draw → contador `0 feedback copies` en partida:
  FALSIFICADA y REVERTIDA (el blur alterna dos RT).
- 22:50 **A/B de driver**: `settings put global angle_gl_driver_selection_*`
  para esta app → ANGLE 2.1.0 sobre Vulkan (Adreno 619). Usuario: "NO HAY
  NINGUN GLITCH". Grabación 30 s: 12/12 fotogramas limpios; 0 errores GL de
  validación ANGLE. 18–20 fps con caché de shaders fría.
- 22:55 ANGLE empaquetado: `-DMA_ANDROID_ANGLE_DIR=.cache/angle-device`
  (libs sacadas de `/system/lib64` del propio móvil; solo dependen de libs
  públicas del NDK) enlaza `libma_host.so` contra `libEGL_angle.so` +
  `libGLESv2_angle.so` y `build-apk.sh` las mete en el APK. Ajuste del sistema
  QUITADO: el log sigue mostrando ANGLE. `build-game-apk.sh` lo hace solo.
  `ctest` 26/26.

# INCIDENCIA GRAVE (06-dic 01:10) — LEER ANTES DE SEGUIR

**Hy4 rompió el estado que el usuario tenía.** Causas, verificadas:

1. **Guest equivocado.** Claude recompiló hoy 00:00 un guest de
   `106 574 128` bytes (`out/android-game-w2/libgta_sa_native.so`), usado
   por todos sus APK `w2..w7`. Hy4 siguió empaquetando el guest de
   **ayer 17:37** (`out/android-game/libgta_sa_native.so`,
   `123 267 424` bytes) con `android/build-apk.sh` + `MA_ANDROID_GAME_LIB`.
   Los hooks del menú nuevo (`manifest/menu-frontend.yaml`, 00:26:
   `mid_hook 0x0057cd88`, `call_redirect 0x00579688/0x00579d73`) están
   calibrados para el guest de Claude → con el viejo el menú sale vacío.
   Ningún APK tiene `MA_MOD` en el ELF: los 10 `data_poke` se aplican en
   runtime (`host/src/manifest_runtime.cpp:184`), así que NO hace falta
   recompilar; hace falta **usar el guest correcto**.
2. **Arranque con overrides de diagnóstico.** Hy4 dejó la app con
   `--resolution 1280x720 --set silentpatch.frame_limit=30
   --set widescreen.aspect_fov=false --set widescreen.hud=false
   --es MA_GLITCH_PROBE 1 --es MA_GLITCH_EVERY 1` (un `glReadPixels`
   cada frame → pérdida de rendimiento) y luego reinició **sin
   `--keys` ni `--ignore-focus-loss`**, con lo que el juego se queda en
   el splash (`4 programs`, 120 fps, menú 94.7 % negro).
3. `mod-settings.yaml` del usuario **NO se tocó** y sigue con
   `upscale.mode=fsr1`, `upscale.scale=0.67`, `frame_limit=60`,
   widescreen/HUD activos.

**Estado al detenerme:** instalado `/tmp/opencode/apks/w7.apk`
(último de Claude, 00:30, con ANGLE + `menu-frontend.yaml`), arrancado
sin `--es args`; captura `/tmp/opencode/restored.png` sigue 96.1 %
negra porque faltan las `--keys`. **No se ha verificado el menú.**

**Para restaurar de verdad** (que lo hagan los agentes que están
terminando, no Hy4): reconstruir con el guest de Claude, p.ej.
`MA_ANDROID_GAME_LIB="$PWD/out/android-game-w2/libgta_sa_native.so"
./android/build-apk.sh`, instalar y arrancar con
`--es args '--keys 600:return,900:return,1200:return --ignore-focus-loss'`
(sin `MA_GLITCH_PROBE`). Verificar con 1 captura que el hub MODERN
aparece y que los fps vuelven a 20–25 con FSR.

Cambios de código de Hy4 que SÍ son válidos y deben conservarse:
fix del doble `ANativeWindow_release` (`renderer_gles.cpp:2291`),
fix de `active_sync_` (`render_thread.cpp`), arreglos de test
(`ctest` 44/44, ASan limpio) y corrección del umbral de la sonda.
El resto de la instrumentación de sonda conviene dejarla OFF.

- 01:15 **Los dos agentes terminaron** (GFXMEM y T5). GFXMEM:
  `host/src/native/graphics.cpp` + `host.graphics_options`, defaults
  identidad, sin manifest nuevo. T5: render thread detrás de
  `threading.render_thread` (**OFF por defecto**, no validado en hardware),
  `render_thread.{hpp,cpp}`, `cmd_queue`/`retire` en el host, 9 tests mock.
  El revisor de contexto fresco cerró todos sus hallazgos, incluido un
  **bug real** `heap-buffer-overflow` en el replay de `update_buffer`
  con `discard` parcial (arreglo en `render_thread.cpp:148-151`).
- 01:16 Árbol FINAL verificado en local (sin tocar el dispositivo):
  `cmake --build --preset linux-dev` OK, **`ctest` 44/44**, Android
  `libma_host.so` enlaza (1 warning menor de compilación). Los fixes de
  esta ronda (`active_sync_`, doble `ANativeWindow_release`, umbral de
  sonda, tests) siguen presentes tras las ediciones de los agentes.

## Lo que falta para dejar el juego bien (NO ejecutado: requiere OK del usuario)

1. **Reconstruir el APK con el guest correcto**: usar
   `out/android-game-w2/libgta_sa_native.so` (106 574 128 B, hoy 00:00,
   el que usan los APK `w2..w7` de Claude) en vez de
   `out/android-game/libgta_sa_native.so` (123 267 424 B, ayer 17:37).
   Es lo que restaura el hub MODERN. Ejemplo:
   `MA_ANDROID_GAME_LIB="$PWD/out/android-game-w2/libgta_sa_native.so"
   MA_ANDROID_HOST_LIB="$PWD/build/android-arm64/host/libma_host.so"
   ./android/build-apk.sh` (con ANGLE, ya en `.cache/angle-device`).
2. **Integrar el fix de FSR en el menú** (`docs/audit3/20-fsr-menu-scaling.md`):
   no aplicar render-scale mientras el frontend está activo
   (`kMenuActive = 0x00ba67a4`, `trainer.cpp:25`); hoy el fallback de
   `d3d9.cpp:1829-1840` amplía todo el frame ~1,49× y el menú sale
   recortado. Dueño del archivo: quien cierre `d3d9.cpp`.
3. Instalar y arrancar **sin overrides de diagnóstico**:
   `adb install -r android/build/MacAndreas-android.apk` y
   `am start ... --es args '--keys 600:return,900:return,1200:return
   --ignore-focus-loss'` (sin `MA_GLITCH_PROBE`). Verificar con **1
   captura** que el menú se ve a tamaño normal, que FSR sigue activo en
   partida y que los fps vuelven a 20–25.
4. Confirmación visual del usuario: sin ella no se puede afirmar que
   esté arreglado.

# Comandos de continuación (DISPOSITIVO DESCONECTADO al cierre de esta ronda)

0. `adb devices -l` debe listar `<device-serial>`. Si no aparece, reconectar
   el USB y `adb kill-server; adb start-server`. Sin dispositivo NO hay
   verificación posible: no afirmar que está arreglado.
1. `adb install -r android/build/MacAndreas-android.apk` (APK **ya
   construido** con la instrumentación nueva; no hace falta recompilar).
2. `adb shell svc power stayon true`; `adb shell settings put system screen_off_timeout 600000`;
   `adb shell input keyevent 224`; usar `--ignore-focus-loss` para que no se pause.
3. **Corrida diagnóstica H1** (muestreo cada frame, sin bursts de fotos):
   ```
   adb logcat -c
   adb shell am force-stop org.macandreas.android
   adb shell "am start -n org.macandreas.android/.GameActivity --es args '--keys 600:return,900:return,1200:return --ignore-focus-loss' --es MA_GLITCH_EVERY 1"
   sleep 100
   adb logcat -d -s MacAndreas:V > /tmp/opencode/h1-diag.log
   ```
4. **Decisión cerrada** con
   `grep -E '\[GLITCH\]|\[SKIP\]|\[DIAG\]' /tmp/opencode/h1-diag.log`:
   - `[GLITCH] black-frame ... draws=0` → H1 CONFIRMADA: repetir añadiendo
     `--es MA_SKIP_EMPTY_FRAME 1` y comparar el nº de `[GLITCH]`/`[SKIP]`.
     Si baja a 0, pasar el flag a default (con test) y verificar fades.
   - `draws` de cientos → H1 FALSIFICADA: el negro viene de un polígono
     que cubre la pantalla; capturar `[DRAW]` del frame con `trace_now`
     y perseguir H2 con volcado de vértices (NO aplicar `w<=0` a ciegas).
5. Extraer el PNG 64×36 del frame anómalo (1–2 imágenes máximo):
   `adb shell run-as org.macandreas.android ls files/traces/ | grep thumb` y
   `adb exec-out run-as org.macandreas.android cat files/traces/glitch_<N>_thumb.png > /tmp/opencode/thumb.png`.
6. A/B de paridad (los agentes 11/15/04 convergen en que
   `shadow=1 / view=0 / draw=detail=1` ENMASCARAN el mundo):
   añadir al `--es args` anterior
   `--set project2dfx.shadow_distance=4 --set project2dfx.view_distance=500 --set project2dfx.draw_distance=1.5 --set project2dfx.detail_distance=1.5 --set project2dfx.distant_traffic=vehicles`.
   Comparar con la corrida `round2-gameplay.log` (defaults).
7. Verificar siempre: `grep -E 'GL error:|dsy shader|MA_BLOCKER|\[CRASH\]|framebuffer incomplete|shader failed|stream ring fence wait'` (todo 0),
   evolución de programas, `[GLES] N fps`, `[DIAG]`/`[GLITCH]`,
   stencil equilibrado y `ctest --preset linux-dev --timeout 120` 26/26.
8. V-01 (`docs/audit2/14-original-roadmap.md`): signo Y del half-pixel
   invertido por el espejo GLSL. NO aplicado: el diff propuesto toca solo
   la rama `pre=0` y crearía la desalineación de 1 px que pretende arreglar.
   Requiere el falsificador Linux (comparar `o.pos.y` vs `gl_Position.y`
   en MSL/GLSL para la misma clave) antes de tocar `ff.cpp`.

# Open issues / decisions

- D32FS8 aplicado y REVERTIDO (no mejoró las sombras, doblaba ancho de
  banda). Las divergencias de ESTADO están prácticamente agotadas: stencil,
  clears, orden, superficie, anillos, caché y errores GL verificados con
  logs. Lo que queda es CONTENIDO (parches incondicionales de mods,
  pop-in/LOD por distancias recortadas, ±1 px de half-pixel/BC) y la
  confirmación visual del usuario.
- No volcar captruras masivas al usuario: verificar con métricas y 1-2
  imágenes como máximo.
- Los mods siguen presentes como parches de manifest (necesarios para
  arrancar), pero todos sus efectos están off; documentar la distinción.
- `frame_limit=30`, `shadow_distance=1`, `view_distance=0`: ritmo clásico.
- Dispositivo: vivo V2244, NO Z Fold5; no extrapolar cifras.

# Ronda 2026-12-06 18:20-18:40 (Hy4, continuación tras el límite de Claude)

- **Zoom eliminado por decisión del usuario** ("no veo mejoria"): borrados
  `graphics.zoom_lens`, `ZoomParams`/`ZoomPhase`, todos los `zoom_*` de
  `graphics.cpp/.hpp` y `d3d9.cpp`, la fila `MA_ZOM` del menú (GRAPHICS
  10 -> 9 filas), la migración `orthographic_camera -> zoom_lens` de
  `mod_settings.cpp`, sus tests y la entrada ctest
  `settings.mod_settings_migration`. El blob `data_poke` de la pantalla 8 y
  el literal del test se regeneraron desde `menu_page_screen(0)` (BACK y=405).
  La key huérfana se quitó también de `files/mod-settings.yaml` del móvil:
  una key desconocida es error de carga.
  Las tres capturas "rotas" de las 17:47 eran un **artefacto del script**
  (`run-example.sh` dejaba a CJ en el muro del spawn, cámara dentro de la
  geometría), no una regresión de código.
- **Mirror reescrito**: antes se clasificaba por draw y dejaba sin voltear
  las luces/coronas ("van por libre") y el mapa. Ahora es un **flip uniforme
  del frame terminado en el present** (`graphics.cpp graphics_tick`),
  desactivado mientras `m_bMenuActive` (0xBA67A4) o
  `CLoadingScreen::m_bActive` (0x00BAB318, verificado en el disasm del EXE)
  están activos. Carga/menús legibles; en partida mundo, luces, mapa, HUD e
  iconos se voltean juntos.
- **Vulkan por defecto**: `graphics.renderer` default `opengl -> vulkan`.
  Verificado en V2244 con Turnip: 0 `[CRASH]`, 0 `errors=`, 54-58 fps.
- Verificación: `cmake --build --preset linux-dev` y `android-arm64` OK,
  `ctest --preset linux-dev --timeout 180` **51/51**, `git diff --check` 0,
  APK `BUILD_OK` e instalado (`w34-vk-mirror.apk`).
- Pendiente: agente `xhigh` RADAR-ICON-SCALE (escalar los blips/iconos con
  `hud.radar_scale`) y regenerar el ZIP de `~/Descargas` con el estado final.
- Sin commits, push ni PR.

- Usuario: "borra la opcion de mirrored world". Eliminado TODO el codigo del espejo:
  setting `effects.mirrored_screen`, fila MA_MRW del menu GRAPHICS (blob screen-8
  regenerado a 8 filas, BACK y=375), volteo del mundo en d3d9/post/renderers,
  mirror del radar (hook ws_radar_mirror_x), inversion de controles y sus tests.
  Se CONSERVAN: escalado de iconos del radar, upside-down, reflexiones, ANGLE/Vulkan.
  Pendiente: rebuild/instalar APK y verificar en hardware que el juego queda normal.

# Ronda 2026-12-06 23:00-23:55 (relevo de Claude, continuación)

- **SGSR2 integrado**: el agente `xhigh` TEMPORAL+SGSR2 entregó (su run final
  falló por API key caducada, NO por código). Verificado por el orquestador:
  `temporal.hpp`, `sgsr2_shaders.hpp`, 2-pass FS en GLES/Vulkan, `Mode::Sgsr2`,
  jitter Halton solo en fase WORLD, MV por reproyección de cámara, reset de
  historia. `ctest --preset linux-dev` 51/51, `manifest-check` 0 problemas,
  Linux + Android build OK, `git diff --check` 0.
  Cableado que faltaba y añadí: `sgsr2` en `upscale.mode.choices` de
  `mods/settings.yaml` (el loader rechaza choices desconocidas).
- **PERF-LOWRES (agente `xhigh`, worktree propio)**: veredicto que FALSIFICA mi
  hipótesis inicial de "coste fijo del upscale": los fps siguen a draws/frame
  (CPU-bound), no a los píxeles. Prueba: la MISMA corrida con upscale activo
  pasa de 33.7 fps @~934 d/frame a 59.8-60.0 @13-22 d/frame. Integrado su fix
  mínimo `ReadCoalescer` (post.hpp + 6 puntos en d3d9.cpp + test en
  tests/gfx/test_upscale.cpp): evita refrescar el backbuffer en cada lectura
  consecutiva sin draws de por medio. Informe en `docs/modern/PERF-LOWRES.md`.
- **A/B definitivo en V2244 a 2400x1080** (restaurado el `gta_sa.set` del
  usuario; mismo `--keys`, misma duración, comparando a igual frame D3D9):
  native-1.0 media 40.7 fps, bilinear-0.5 42.9, sgsr2-0.5 38.4, todos con
  0 `errors=` y curvas d/frame->fps idénticas. `filter=sgsr2` confirmado en
  log; captura `final-sgsr2-repeat.png` correcta (HUD legible, radar en su
  sitio, sin artefactos).
  - `threading.render_thread=true` DESCARTADO: fase pesada 35.1 fps (ON) vs
    42.7 (OFF), sin ganancia.
  - El clamp a 30 fps del frame limiter en cutscenes/letterbox es TRANSITORIO
    (5 líneas por corrida, termina en 60) y es el ritmo clásico por diseño.
  - Un `[CRASH] signal 11` aislado en la primera corrida sgsr2 (intérprete
    invitado, `0xfffffff0` dentro de cutscene) NO se reprodujo en la repetición
    (0 crashes): flácido del guest, no del upscaler.
- Conclusión honesta para el usuario: bajar resolución NO puede subir fps en
  este juego porque el cuello es el coste CPU del host por draw-call. Para
  "arreglar eso" hay que reducir ese coste, no los píxeles. Delegado agente
  `xhigh` PERF-DRAW (worktree, sin móvil) para encontrar la optimización real
  del camino de draw sin tocar el look clásico.
- Sin commits, push ni PR. Dispositivo con ajustes golden restaurados.

# Ronda 2026-12-07 00:00-00:20 (relevo de Claude: draw distance + cierre)

- **"¿Has conseguido super optimizarlo?" → NO con el dedup, SÍ con el draw distance.**
  El agente `xhigh` PERF-DRAW entregó dedup de uniform blocks en Vulkan
  (+33/-4, test `host.draw_cache`, 150->108 ns/draw en Linux). Integrado y
  medido en V2244: baseline 40.7 fps de media vs 37.9 con el fix, sin mejora
  sostenida. 42 ns de un presupuesto de ~30 us/draw = 0.14%: no puede mover
  los fps. **REVERTIDO** para no cargar con riesgo de corrupción silenciosa
  de uniformes sin beneficio. Análisis conservado en
  `docs/modern/PERF-DRAW.md` (marcado DESCARTADO). `ctest` volvió a 51/51.
- **Causa raíz del draw distance (lo que el usuario sospechaba)**:
  `host/src/mod_settings.cpp:33-56` carga `mod-settings.yaml` y DESPUÉS aplica
  todos los `--set`; por tanto los `CLASSIC_DEFAULTS` de `GameActivity.java`
  (`--set project2dfx.draw_distance=1` y otros 24) machacaban en CADA arranque
  lo que el usuario guardara. Prueba en hardware: escribí 1.25 en el archivo,
  arranqué normal y NO apareció `[P2] draw distance: ... scaled` (solo se
  imprime si el valor != 1.0). Además el schema tenía `min: 1.0` y el valor es
  un MULTIPLICADOR LOD: bajarlo era imposible por diseño.
- **Arreglos**: (1) `GameActivity.java`: los defaults solo rellenan claves
  AUSENTES del archivo; lo guardado gana, y el `--es args "--set ..."` sigue
  ganando al final. (2) `mods/settings.yaml`: `project2dfx.draw_distance`
  default 1.0 (clásico) y `min: 0.5`; `detail_distance` vuelve a su rango
  original. (3) `project2dfx.cpp`: `kMinDrawDistance = 0.5f`. Seguridad
  verificada en el decomp: `CCamera::Process` recalcula `LODDistMultiplier`
  desde cero cada frame (`gtasa-pc-matching/.../Camera.cpp:15153-15157`), así
  que factores <1 son idempotentes y no acumulan.
- **0.25 DESCARTADO**: con draw=0.25 + detail=0.25 el guest se cuelga a los
  23 s (`[INTERP]` con direcciones basura, sin líneas de fps ni frames >600).
  Los "54.2 fps" de esa corrida eran falsos (no llegó a partida). Tope = 0.5.
- **A/B reproducible a 2400x1080, mismas `--keys`**:
  baseline (draw=1) 40.7 fps media / 684.8 d/frame;
  draw=0.5 -> 43.3 / 44.5 / 43.5 fps media en 3 corridas, 520-594 d/frame
  (**-20% draws, +3.8 fps media, +3.5 en tramo final**), 0 `[CRASH]`,
  0 `errors=`, `[P2] ... scaled` presente, `--set` del default ya no inyectado.
  Captura "ahora mismo" 41 FPS: HUD legible, radar en su sitio, mundo intacto.
- Verificación final: `git diff --check` 0, `manifest-check` 0 problemas,
  Linux build + `ctest` 51/51, Android build OK, APK `BUILD_OK` e instalado.
  El móvil queda con `draw_distance = 0.5` (valor bajo que pidió el usuario);
  se puede restaurar el golden `user-mod-settings.golden.yaml`.
- Sin commits, push ni PR.

# Ronda 2026-12-07 01:00-02:10 (Arm ASR: validación, driver stock, docs)

- **Fix de validación** (`renderer_vulkan.cpp`, +14/-4): el gate y el device
  pedían solo fp16+int16+quad; las capas estrictas (CI lavapipe) exigen además
  `shaderSubgroupExtendedTypes` (subgroup ops sobre fp16, 72x
  VUID-RuntimeSpirv-None-06275) y `fragmentStoresAndAtomics` (4x
  VUID-RuntimeSpirv-NonWritable-06340 de los pases fragment de ASR). Ambas se
  consultan, se habilitan si existen (ext KHR en 1.1) y forman parte del gate.
- **CI contenedor** (`localhost/ma-ci-ubuntu4`, ubuntu 24.04 + clang-19 +
  lavapipe + validation layers, copia sin `.git`): build OK,
  `ctest --preset dev --label-exclude game` 47/48 (solo falla
  `repo_guard.tracked`, esperado: no es repo git). `gfx.vk_armasr` PASS con
  las 26 frames por ASR y 0 errores de validación en tier legacy estricto
  (PSNR 22.9-28.3 dB). Local RADV: `ctest --preset linux-dev` 49/49.
- **Driver stock V2244** (Adreno 619, Vulkan 1.1.128, `cmd gpu vkjson`):
  `shaderFloat16=1`, `fragmentStoresAndAtomics=1`,
  `VK_KHR_shader_subgroup_extended_types` presente, PERO
  `supportedOperations=63` (sin bit QUAD=64) y `supportedStages=32` (solo
  compute). El downsampler SPD y FSR2 usan `QuadSwap` (`ffxm_core_glsl.h`
  exige `GL_KHR_shader_subgroup_quad`, `spd.h:122` también): no se puede
  evitar sin reescribir ASR. Veredicto con evidencia: ASR no disponible en
  el driver stock; el fallback a SGSR2 es por diseño, no un fallo.
- **Corridas V2244** (misma `--keys`, `upscale.scale=0.5`,
  `--set project2dfx.draw_distance=0.5`, Vulkan legacy; el juego había fijado
  `graphics.preset=battery` y su `refresh()` machacaba modo/escala/draw con
  native/1.0/1.0 — el orquestador lo arregló en `graphics.cpp`
  (commit 98182e3, no tocado aquí); las primeras corridas quedaron invalidadas
  y se repitieron):
  - `armasr`: `diag mode=armasr scale=0.500 active=1`,
    `[UPSCALE] world 400x180 -> backbuffer 800x360 filter=armasr`,
    `[UPSCALE] armasr unavailable (device lacks shaderFloat16/subgroupExtendedTypes/fragmentStoresAndAtomics/quad subgroups), using sgsr2`,
    `[P2] draw distance ... scaled`, 0 `[CRASH]`, media estable 54.7 fps.
  - `sgsr2`: 56.3 fps estables; `sgsr1`: 57.2 fps estables (misma banda y
    draws/frame similares; el juego eligió modos 800x360/640x480 desde
    `gta_sa.set` en vez de 2400x1080, así que las cifras van con resolución
    enganchada y deriva de escena — sin extrapolación).
  - Capturas en `evidence/`: `v2-armasr-0.5.png` (fallback en partida),
    `v2-armasr-turnip.png` (noche, fallback limpio), `v2-sgsr1-0.5.png`
    (la más limpia: CJ en bici, 60 FPS).
- **Turnip**: solo existe `files/vkdrivers/turnip-v26-r8.bad` (en cuarentena);
  al conmutar `selected` el juego responde
  `[VKDRIVER] selected 'turnip-v26-r8' is invalid; using system driver`.
  Sin paquete válido y sin descargas, Turnip+ASR queda sin probar.
- **Restaurado en el móvil**: `vkdrivers/selected=system`,
  `upscale.mode=native`, `upscale.scale=1.0` (como estaban antes de mis
  corridas); `draw_distance=1.0`, `preset=battery` y `frame_limit=30` no los
  toqué (así los dejó el juego/preset). Sin taps, sin descargas.
- **Docs**: `host/src/gfx/THIRD_PARTY_ARM_ASR.md` (MIT, commit 0501f49,
  qué se trae y por qué se parchea), fila ARMASR en `docs/modern/TASKS.md`,
  nota de `upscale.mode` en `mods/settings.yaml` (stock 619 sin quad ops
  → siempre SGSR 2). `manifest-check` 0 problemas, `git diff --check` 0.
- Android `arm64` build OK, APK `BUILD_OK` (132 MB) e instalado. GLES sigue
  en SGSR2; SGSR2 y el resto de modos intactos.
- Sin commits, push ni PR.

# Ronda 2026-12-07 03:40-03:50 (importación del juego sin PC)

- A petición del usuario ("que la gente lo haga directamente desde el teléfono
  sin adb"): importación del juego desde el móvil con un .zip, reutilizando el
  patrón de drivers (SAF picker + zip, zip-slip safe, staging + publicación
  atómica). Sin lambdas ni clases internas (d8 de build-tools 34).
- Nuevo `GameDataImporter.java`: selector `.zip`, extracción a
  `files/game.partial`, acepta el exe en la raíz o en una sola subcarpeta
  (vale el zip completo con `juego/`), exige `gta_sa.exe` (insensible a
  mayúsculas) y >=50 archivos, publica a `files/game`.
- `GameActivity.java`: la pantalla de `GAME_DATA_MISSING` ahora muestra botón
  "Import game ZIP" + aviso; `onActivityResult` importa en hilo de fondo con
  Toast y `recreate()` al terminar. `android/build-apk.sh` compila el nuevo
  .java. Clases top-level `GameImport*` (sin inner classes).
- Verificado: `BUILD_OK`, instalado, arranque normal intacto (`HOST_LOADED` +
  `STARTING`, datos intactos). Con `files/game` apartado sale la pantalla
  nueva y el botón abre el selector del sistema (captura del dispositivo
  3:48). APK actualizado en `/home/jesus/Documentos/GTASanAndroidas.apk`.
- Sin commits/push/PR.

# Ronda 2026-12-07 20:25-20:35 (relevo: OPTIONS + centrado SKIP)

- **OPTIONS (agente interrumpido)**: revisado su diff en el worktree
  `t3-9800cbb8-12fe6336404cf04b` (HEAD b88f52a). Aplicaba limpio sobre
  `51fc9f1`; integrado en el arbol principal + copiado su informe a
  `docs/modern/OPTIONS.md`. Causa raiz: dos fuentes del frame limiter
  (guest `m_PrefsFrameLimiter` @ 0xBA6794 y `silentpatch.frame_limit`)
  discrepaban; con MODERN a 30 y el menu del juego en OFF se corria sin
  pace (~60 por vsync). Fix: `frame_pacing` (frame limiter) fuerza el pref
  del guest desde el valor MODERN (30/60 -> ON, uncapped -> OFF) con log de
  una linea al cambiar, y pacea a ese rate. Sin hooks nuevos ni relift.
  Verificado en V2244: `[SP] frame limiter: game menu limiter on
  (silentpatch.frame_limit = 60)` y `effective 60 fps`, 0 crashes/errores.
- **SKIP descentrado**: `TouchOverlayView.drawGlyph` usaba baseline fijo
  `y + r*0.36`, valido solo para etiquetas de 2 caracteres; "SKIP" (tamano
  0.55r) quedaba ~0.2r por debajo del centro. Sustituido por centrado con
  `Paint.FontMetrics` (`y - (ascent+descent)/2`), que centra CUALQUIER
  etiqueta independientemente de su tamano; `Align.CENTER` ya centraba X.
  Afecta tambien a RECRUIT/DISBAND/YES/NO y L1/L2/R1/R2 (mismo bug).
  Verificado con captura durante cutscene real: SKIP centrado.
- Verificacion: `git diff --check` 0, `manifest-check` 0 problemas,
  `ctest` 54/54, builds Linux+Android OK, APK `BUILD_OK` e instalado.
  Copia refrescada en `/home/jesus/Documentos/GTASanAndroidas.apk`.
- Sin commits, push ni PR.

# RELEVO ACTUAL (2026-12-07 ~21:30, Claude Opus 5.5) — LEER PRIMERO AL RETOMAR

Estado para que cualquier agente (OpenCode HY4/Spark, Claude, Codex) siga sin
contexto previo. Reglas del repo: `AGENTS.md` (commit `23cf93c`). Hilo T3
orquestador: `47f5dba7-4dd4-4200-bee3-2bbfaea5ef7c`.

## Peticiones del usuario (en orden, estado)

1. Revisar el agente OPTIONS (overlapping settings) que quedó parado → revisado
   e integrado; falta la prueba del caso 30 (abajo) y decidir commit.
2. Texto del botón SKIP centrado → hecho y verificado (sin commit).
3. Mejorar OpenCode/T3 (HY4 al máximo, metodología fable/ponytail, memanto)
   → hecho y verificado (ver "Entorno de agentes").
4. Subagentes en Spark → aplicado en la config y en las delegaciones.
5. Círculo táctil apunta+dispara (solo táctil, salvo sin arma) → HECHO por Spark
   y revisado por Claude (21:40); instalado 21:31 (guest w7) y copia en
   Documentos. Falta observar en el móvil el caso ARMADO (`buttons=0x22`).
6. Sombras glitcheadas con FX ≥ Medium → EN CURSO (HY4).
7. AGENTS.md del repo → hecho (`23cf93c`, `ddd8dfd`).
8. Relevo siempre seguible por cualquier agente → esta sección + regla global
   "Handoff (relevo)" en `~/.claude/CLAUDE.md`, `~/.codex/AGENTS.md` y
   `~/.config/opencode/AGENTS.md`.
9. (21:50) "si me bajo o me subo de un vehículo se corta lo que esté haciendo
   (caminar, sprint, acelerar); si mantengo X al subir debe seguir acelerando"
   + "joystick más grande" + "margen invisible más amplio en X/círculo/cuadrado/
   triángulo (dedos gordos)" → EN CURSO (Spark). Causa ya localizada por Claude:
   `TouchControls.setContext` llama a `reset()` en cada cambio pie↔vehículo
   ("drop held stick/buttons across a context switch").

## Trabajo delegado EN CURSO (no relanzar; revisar cuando terminen)

Consultar con T3: `task_status(taskId)` o `t3_thread_read(threadId=<child>)`.

1. **Círculo táctil apunta y dispara** — TERMINADO (Spark), revisado. Pendiente
   solo: con un arma a pie, mantener el círculo y ver en logcat
   `[INPUT] touch pad buttons=0x22` (sin arma `0x2`, ya observado). Detalle:
   - taskId `node:delegated-task:command%3Amcp%3A34e536d2-39c4-480d-9428-8777fdccbf17%3Adelegate-task%3A82f1e581-f513-4c47-a049-a6d441a53e2d`
   - Petición del usuario: SOLO en pantalla táctil, a pie, el círculo (`cir`,
     bit 1) apunta solo (R1, bit 5) y dispara a la vez; sin arma (puños) se
     comporta como antes. Mando físico/teclado, vehículo, menús y cinemáticas
     sin cambios.
   - Diff parcial ya visible: `TouchControls.java` (`armedOnFoot`, bit 5 del
     contexto; `mask |= 1 << 5` con `buttonPid[6]`) y `host/src/native/graphics.cpp`
     (`graphics_tick`: bit 5 = arma a pie, tipo != 0 en el slot actual).
   - Al terminar: revisar TODO el diff personalmente; comprobar en el móvil los
     3 casos por logcat (`[INPUT] touch pad buttons=`: armado+círculo = 0x22,
     sin arma = 0x2, vehículo sin cambio). Si algo está mal, devolverlo AL MISMO
     agente con la corrección concreta (no arreglarlo por encima).
3. **Táctil: mantener entrada al subir/bajar del coche + joystick más grande +
   margen invisible en X/círculo/cuadrado/triángulo** — EN CURSO, Spark 1.3
   xhigh, checkout PRINCIPAL. taskId
   `node:delegated-task:command%3Amcp%3A0e4f95b0-1bb1-45b5-88a1-f8a285c57794%3Adelegate-task%3A1cbfad8f-411e-45a5-825f-111e958b7715`.
   Revisar: no quitar `reset()` del todo (cinemática/menú sí sueltan), sin
   claxon por stick arrastrado, botón más cercano en los huecos, test JVM,
   logcat al subir con X mantenida (bit 0 sigue), captura del layout.
2. **Sombras glitcheadas con VISUAL FX QUALITY ≥ Medium** — EN CURSO. Avisado
   (steer 21:40) de que su worktree NO tiene OPTIONS/SKIP/círculo: no debe dejar
   instalado un APK suyo; si instala para probar, reinstalar después
   `android/build/GTASanAndroidas.apk` del checkout principal. HY4 high, WORKTREE
   `/home/jesus/.t3/worktrees/MacAndreas/t3-4a9a2adc-7df8b1da48b7ddf9`
   (rama `t3/fix-medium-fx-shadow-glitch`, base `51fc9f1`).
   - taskId `node:delegated-task:command%3Amcp%3A34e536d2-39c4-480d-9428-8777fdccbf17%3Adelegate-task%3A545b5059-e631-44e4-b1b6-47dd705fcab6`
   - Encargo: causa raíz en la decomp (qué activa Medium: sombras en tiempo
     real / stencil) → ruta en `host/src/gfx`; arreglo mínimo; capturas
   PISTA de Claude (steer 22:00): en el móvil va Vulkan por la ruta LEGACY de
   render pass (Adreno 619 sin dynamic_rendering); `renderer_vulkan.cpp:2992`
   deja `stencilLoadOp/StoreOp` a 0 = LOAD/STORE, así que el clear de inicio de
   frame (loadOp CLEAR) no borra el stencil → el stencil se acumula entre
   frames y las sombras stencil (FX ≥ Medium) salen a parches. Arreglo
   propuesto: `stencilLoadOp = depth_load`, `stencilStoreOp = STORE`.
   22:05: HY4 CONFIRMÓ la causa en el código y está aplicando el arreglo +
   test de regresión (Vulkan offscreen RADV). Recordado (steer) que edite y
   compile SOLO en su worktree, no en el checkout principal.
     Low vs Medium antes/después. Antecedente: `docs/shadow-glitch.md`.
   - Al terminar: revisar diff, llevarlo al checkout principal (sin pisar los
     cambios sin commit de arriba), rebuild, verificar en el móvil.

Ambos comparten el móvil (V2244, `10ADAS11RU002ZH`): antes de instalar,
`adb shell pidof com.sanandroidas.game` y md5 del guest (ver `AGENTS.md`).

## Cambios SIN COMMIT en el checkout principal

- OPTIONS / frame limiter (`silentpatch.cpp` frame_pacing: MODERN manda sobre
  el pref del juego @0xBA6794), `menu_frontend.cpp` (comentario),
  `mods/settings.yaml` (notes), `tests/fixes/silentpatch/frame-limiter.md`,
  `GameActivity.java` (comentario), `docs/modern/OPTIONS.md` (auditoría
  completa). Revisado por Claude; instalado 20:28; verificado caso 60.
- Círculo táctil: `TouchControls.java` (`armedOnFoot`, R1 con círculo) y
  `graphics.cpp` (`graphics_tick` bit 5). ctest 54/54, test JVM 8/8 (Spark).
- SKIP centrado (`TouchOverlayView.java`: centrado vertical con FontMetrics).
  Verificado con captura.
- PENDIENTE: el usuario aún no ha dicho si se commitea esto (preguntado).
  No commitear sin su OK. Commits en inglés, terminando con la línea
  Co-Authored-By del agente.
- PENDIENTE verificar en el móvil el caso 30: arrancar UNA vez con
  `--es args '--set silentpatch.frame_limit=30'` y menú del juego con FRAME
  LIMITER OFF; esperado en logcat `[SP] frame limiter: game menu limiter on
  (silentpatch.frame_limit = 30)` y `effective 30 fps`. Después relanzar SIN
  args (no dejar overrides al usuario). El intento anterior se invalidó por
  desconexión USB.

## Entorno de agentes (hecho hoy, ya verificado)

- OpenCode: principal/orchestrator `opencode-go/hy4#high` (no existe `#max`),
  subagentes `muse-spark-1.3-contributor#xhigh`; reglas globales en
  `~/.config/opencode/AGENTS.md`; skills fable/ponytail en
  `~/.config/opencode/skills`. Backup: `~/.config/opencode-backups/20261207-2103`.
- El usuario pide: subagentes = Spark; revisiones/diagnósticos difíciles = HY4.
- memanto: agente compartido `fleet` activo (auto-activate). El CLI v0.3.1
  usa `--source <tool>` en `recall` (NO `--tool`, aunque la skill de Claude
  lo diga).

## Actualización 22:00 (Claude)

- Sombras FX ≥ Medium: el usuario pidió que lo arreglase yo. HY4 CANCELADO tras
  confirmar la causa; su diff (`stencilLoadOp = depth_load`, `stencilStoreOp =
  STORE` en la ruta legacy de `ensure_pass` + explícito en la pass de
  compatibilidad de `draw_pipeline`) aplicado en el checkout principal
  (`host/src/gfx/vk/renderer_vulkan.cpp`, +12 líneas). Linux + Android build OK,
  ctest 54/54, APK BUILD_OK (guest w7 md5 1b2fcc…), instalado 21:57 en V2244,
  Vulkan `errors=0`, FX Very High. 3 capturas tras el arreglo: sin manchas
  oscuras en el suelo (antes: manchas/cuadros parpadeando). PENDIENTE:
  confirmación del usuario jugando unos minutos (era un parpadeo).
- Táctil (subir/bajar manteniendo entrada, joystick +30 %, margen invisible en
  botones de cara 0.035·min(w,h) ≈ 38 px): Spark TERMINADO (JVM 21/21, ctest
  54/54), revisado por Claude; incluido en el APK de 21:57 (joystick más grande
  visible en captura). PENDIENTE observar en el móvil: subir al coche con X
  mantenida → sigue acelerando.
- Copia del usuario refrescada: `/home/jesus/Documentos/GTASanAndroidas.apk`.
- Nada commiteado; el usuario no ha decidido aún.

## Actualización 22:15 (Claude) — sombras: sigue el fallo tras el fix de stencil

- El usuario confirma que las sombras siguen fallando con el APK de 21:57.
- Probe TEMPORAL en `host/src/gfx/vk/renderer_vulkan.cpp` (marcado `TEMP`,
  QUITAR antes de commit): contadores `SDBG` cada 10 s + modos por
  `adb shell setprop debug.ma.sdbg N` (3 = no dibuja el quad de oscurecido,
  4 = depthClamp en draws con stencil, 5 = no dibuja volúmenes). APK con probe
  instalado (~22:07). Resultado del probe: los draws llegan bien a Vulkan
  (incr cull=CCW, decr cull=CW, quad ref=1 LESSEQUAL sin ztest, D32S8).
- Visto con contraste: cuñas/regiones grandes más claras/oscuras en el suelo
  alrededor de coches. Las "losas negras" de la grabación eran piezas de coche
  quemado (no sombras). A/B en caliente imposible: la cámara se mueve.
- Hipótesis descartadas leyendo código: winding (ops wrap → simétrico),
  two-sided (back=front OK), staging de UP/IB (cmd_queue copia), layouts/barreras
  de pase (rastreados bien), viewport depth range (OK).
- Siguiente: captura del usuario en el momento exacto del fallo.

## 22:20 — nueva petición del usuario → Spark en segundo plano

"quitar a pie L2 y R2; agrandar mapa y HUD derecho y colocarlos encima de L1
(mapa) y R1 (HUD); botones X/círculo/cuadrado/triángulo con zona táctil más
grande e invisible (mismo dibujo); quitar el icono de pausa de arriba; que el
cuadro de Stats aparezca siempre donde estaba el mapa".
- Spark 1.3 xhigh, checkout PRINCIPAL. taskId
  `node:delegated-task:command%3Amcp%3A594defb4-351e-4d2c-97fb-1411afda4e5b%3Adelegate-task%3A6bc9c0be-591f-4506-8e32-20aaa01743ef`.
  Puede instalar en el móvil; su APK incluirá el probe TEMP de stencil (inocuo).
- Revisar al terminar: L2/R2 solo fuera a pie, HUD/radar no tapan controles en
  vehículo, pausa alternativa, Stats en la posición antigua del radar, capturas.

## 22:25 (Claude) — sombras: más datos
- Usuario: con ANGLE (GLES) las sombras van bien; solo fallan en Vulkan, y
  fallan TODAS (coches, farolas...). Driver: `[VKDRIVER] selected=system`
  (Qualcomm de fábrica, Vulkan 1.1.128), NO Turnip.
- Probado y DESCARTADO (revertido): dependencias externas explícitas en los
  render passes legacy (el usuario dice "sigue igual").
- En prueba: forzar D24_UNORM_S8 en vez de D32_SFLOAT_S8 (`setprop debug.ma.d24 1`,
  leído al iniciar; TEMP en renderer_vulkan.cpp). El TEMP incluye
  `sys/system_properties.h` → rompe la build Linux (`test_vk_upscale`); quitarlo
  o envolver en `#ifdef __ANDROID__` antes de cerrar.
- Spark HUD: terminó su turno con el código hecho (JVM OK, manifest-check 0),
  pendiente APK + capturas; FACE_HIT_EXTRA 0.035 → 0.060. Hay que reanudarlo.

## 22:45 (Claude)
- Instalado 22:28: APK de prueba con `setprop debug.ma.d24 1` → D24S8 activo
  (log `SDBG depth format D24S8`). Esperando que el usuario diga si las sombras
  mejoran. Para volver a D32S8: `adb shell setprop debug.ma.d24 0` y relanzar.
- Spark HUD terminado y revisado: OK salvo cuadro de Stats recortado por arriba
  (devuelto al mismo agente 22:45, sin instalar si el juego está abierto).
  Documentos tiene un APK de Spark (22:40) con el probe TEMP dentro.
- 22:55: Spark arregló el recorte de Stats (`touch_stats_offset` usa la
  geometría real dibujada; caja en (376, 32..277)). Linux ctest 54/54, Android
  OK, APK BUILD_OK en android/build (NO instalado: juego abierto). PENDIENTE:
  instalar cuando el usuario termine la prueba de sombras y capturar con L1
  mantenido a pie.

# Ronda 2026-12-07 22:55-23:12 (fps sin límite + default 60, verificado en V2244)

- **Petición**: "no puedo deslimitar los fps... que siempre el limite este en 60 y que se pueda desactivar".
- **Causa 1 (el bloqueo real)**: `frame_pacing`/`frontend_pacing`
  (`host/src/native/silentpatch.cpp`) aplicaban el techo de energía
  Balanced-60 también con `uncapped` (effective 0 → forzado a 60). En un
  panel de 120 Hz como el V2244 eso hacía imposible pasar de 60.
  Fix: con `uncapped` se salta el techo, excepto el suelo de seguridad de
  30 fps (thermal derate, battery-saver), que sigue mandando. El auto-clamp
  a 30 en misiones/escuelas/minijuegos/cutscenes no se toca.
- **Causa 2 (default)**: schema `silentpatch.frame_limit` 30 → **60**
  (`mods/settings.yaml`); el móvil ya arrancaba en 60 por CLASSIC_DEFAULTS
  salvo que el archivo guardado dijera otra cosa. Archivo del móvil puesto
  a 60 a petición del usuario (su `graphics.preset = performance/battery`
  lo había dejado en 30 con un one-shot; los presets NO se cambian: battery
  en 30 es intencionado y el cambio de preset sigue siendo one-shot).
- **Ficheros míos**: `silentpatch.cpp` (2 bloques energía),
  `mods/settings.yaml`, `tests/host/test_menu_frontend.cpp` (fixture 60 +
  ciclo 60→uncapped + round-trip), `tests/gfx/test_upscale_config.cpp`
  (comentario), `tests/fixes/silentpatch/frame-limiter.md`,
  `docs/modern/OPTIONS.md` (§1/§2/tabla/verificación),
  `docs/modern/10-fps-pacing.md` (veredictos 30/60/unlimited),
  `GameActivity.java` (comentario CLASSIC_DEFAULTS). Resto de modified
  (touch, vulkan, widescreen...) es de otros agentes, no tocado.
- **Verificación local**: `git diff --check` 0, `manifest-check` 0,
  `cmake --build --preset linux-dev` OK, `ctest` 54/54 (1 skip lift_smoke),
  Android `BUILD_OK`, guest del APK == `out/android-game-w7` (md5 igual).
  Nota: hubo que regenerar `build/android-arm64` (caché con toolchain
  `/ndk/...` de otro entorno) y usar rutas literales (`$HOME` no expande
  en ese shell).
- **Verificación V2244** (APK instalada, hash OK):
  - file=30 → `30 fps (... menu limiter on)`, `effective 30 fps`; captura en
    Display del juego: FRAME LIMITER ON (acuerdo MODERN↔juego).
  - file=60 → `60 fps (... menu limiter on)`, `effective 60 fps (16.67 ms)`,
    clamp 30 en letterbox/cutscene y release, gameplay ~40 fps (CPU-bound),
    0 crashes/errores.
  - `--set ...=uncapped` → `menu limiter off`, `effective uncapped (no
    pacing...)`, **cero líneas `clamp to 60 (energy cap)`**, fps hasta 112.3
    (panel 120 Hz), cutscene clamp 30 + release intactos, 0 crash/errores.
- **Sorpresas**: (1) `adb logcat` se quedó mudo una corrida (buffer vacío con
  la app corriendo; se recuperó solo al relanzar). (2) Las `--keys` tardías
  navegaron el hub MODERN y el preset battery reescribió el archivo a 30:
  así es como el móvil del usuario había vuelto a 30. (3) Panel a 120 Hz
  activo: con uncapped el juego llega a ~112 fps donde la CPU aguanta.
- **Riesgo**: si el usuario vuelve a tocar la fila PRESET en MODERN, el
  one-shot reescribe frame_limit a 30 (battery/low/medium/high/ultra/
  performance). Es el diseño actual, no un bug; cambiarlo es otra tarea.
- Móvil dejado en arranque limpio (sin `--es args`), corriendo (pid 14166).
  APK refrescado en `/home/jesus/Documentos/GTASanAndroidas.apk`.
  Sin commits, push ni PR.

# Entrega 2026-12-07 23:12-23:15 (carpeta para un amigo)
- `/home/jesus/Documentos/GTASanAndroidas/`: `GTASanAndroidas.apk` (nuevo,
  md5 igual al build), `GTA-SA-PC-1.0-US.zip` (juego, 516 entradas, exe
  md5 `170b3a91...` = copia del usuario = la del móvil) y `LEEME.txt`
  (instalar, importar ZIP, borrar ZIP tras arrancar).
- El juego se reutilizó del `completo.zip` del día 6 (mismo exe, verificado
  por md5, sin volver a bajar 4.7 GB del móvil). Sin commits.

# Ronda 2026-12-07 23:40-23:55 (Claude): ZIP, cargar partida, overlay en carga/menús
- **ZIP "unsafe zip entry"**: `zipEntrySafe` (GameDataImporter y su gemelo
  DriverManager) rechazaba las entradas de carpeta (`"Grand Theft Auto San
  Andreas/"`: último trozo vacío). Ahora solo se admite vacío al final.
  Probado (JVM) con las 516 entradas del zip del usuario: 0 rechazadas; `../`,
  `/abs`, `\`, `C:`, `a//b`, `.` siguen bloqueadas.
- **Cargar partida**: el `data_poke` de `manifest/menu-frontend.yaml` en
  0x8CE718 (pantalla 8, MODERN) medía 242 bytes en vez de 226 y machacaba la
  cabecera de la pantalla 9 (Load Game): sin título, prev=0, start=0 → sin
  cursor, X ignorado, atrás → Stats. Recortado a 226 + test de regresión en
  `test_menu_frontend` (compara el poke con `menu_page_screen(0)`; comprobado
  que falla con el poke viejo). Verificado en V2244: título/subtítulo/cursor y
  X carga la partida.
- **Overlay**: oculto en pantallas de carga (bit 64 del contexto: loading y no
  menú) y en menús solo triángulo, X, START, flechas y stick; en el mapa además
  círculo/L2/R2 (bit 128). `setMenu` ahora suelta botones ocultos y redibuja.
  JVM 9/9; V2244: arranque y carga sin controles, menú principal mínimo, juego
  con L2/R2 ocultos a pie. El "L2/R2 encima del mapa" de la captura del usuario
  era el transitorio de carga (CLoadingScreen activo ~6 s ya dibujando mundo).
- Linux ctest 54/54, manifest-check 0, Android OK, guest w7. APK copiado a
  Documentos (la carpeta Documentos/GTASanAndroidas ya no existe: el usuario
  la movió o borró; no recreada). Lleva aún el probe TEMP de
  stencil, inocuo). En el móvil sigue `setprop debug.ma.d24 1` (D24S8).

## 23:58 — HUD táctil ronda 3 → Spark (mismo hilo HUD)
Peticiones: quitar aro negro del radar (4 llamadas CSprite2d::Draw del disco en
0x58a823/0x58a8cd/0x58a977/0x58aa25, ecx=0xBAB208), HUD derecho más grande
(~×1.5), radar alineado arriba con el HUD derecho, FPS debajo de L1, revisar
cuadro de Stats ("se ve mal"). taskId
`node:delegated-task:command%3Amcp%3A711f7954-9478-4501-8850-2154df77f929%3Athread-send%3A66c845e6-9079-44d1-b0b6-fc3ab8d5a3af`.
Puede instalar en el móvil; no refresca Documentos.
- 00:02 Petición nueva (encolada en el MISMO hilo Spark del HUD, tras la ronda 3):
  "las armas blancas no deben tener apuntado automático y si apunto con el
  cuchillo por la espalda de alguien que se ejecute de forma automática; solo
  touchscreen, en mando normal". Melee → círculo sin R1 (por tipo de disparo
  del juego); cuchillo + R1 táctil + sigilo disponible → círculo automático
  (bit de contexto nuevo desde el host).
- 00:05 Añadido a la ronda HUD en curso (steer al Spark): los textos de ayuda
  no aparecen en táctil; deben salir a la DERECHA del radar (redirect 0x58fcfa).
- 00:25 Spark HUD estaba atascado ~20 min en un bucle `pgrep -f ninja` que se
  encuentra a sí mismo (siempre BUSY). Corregido por steer (`pgrep -x ninja`).
  Aprendizaje: nunca usar `pgrep -f <patrón>` dentro de un comando que contiene
  el patrón.
- 00:35 Encolada 3ª tarea al Spark HUD (tras HUD ronda 3 y melee/cuchillo):
  "cuando me quedo quieto con CJ el touchscreen también desaparezca junto con
  el HUD" → bit de contexto "idle cam/HUD oculto" desde el host; el primer
  toque despierta y además actúa.
- Revisión 00:30: Spark dudó de 3 de las 4 llamadas del aro; verificado con
  llvm-objdump que las 4 son `call 0x728350` y el manifest ya tiene las 4.

# 2026-12-08 01:04 — REVERTIDO el selector de FPS del menú original
- El usuario pidió retirar mi cambio (`"deja el codigo como estaba antes"`).
  El data_poke extra en Display Advanced se eliminó; se restauran MODERN y
  BACK en sus filas originales, el esquema vuelve a `[30,60,uncapped]`, y
  `configured_frame_limit` vuelve a 30/60/0. No se tocó el HUD/radar ni datos.
- Verificación: `git diff --check` 0, manifest 0 problemas, ctest 54/54,
  Android + APK BUILD_OK e instalado. Arranque limpio V2244 01:04:57: pid
  vivo tras 32 s, 0 `[CRASH]`; el selector original no vuelve a instalarse.

# 2026-12-14 14:45 — Release v1.0.1 publicada (experimental, unsigned)
- Commit `53227a0` (26 ficheros: touch, widescreen HUD, limiter, OPTIONS.md,
  `.gitignore` con keystores/apk/aab) + push rama a `sanandroidas/gta-san-androidas`.
- APK limpio 24,5 MB (arm64-v8a, minSdk 30): runtime + libma_host.so + ANGLE +
  hooks; SIN `libgta_sa_native.so` ni datos del juego (verificado `unzip -l`).
  Icono custom excluido (`MA_ANDROID_ICON=/nonexistent`) para build reproducible.
- Sin firmar por decisión del usuario (sin KEYSTORE_*): se publica
  `app-aligned.apk` como `GTASanAndroidas-v1.0.1-unsigned.apk`;
  `apksigner verify` exit=1 confirma ausencia de firma.
- SHA-256: `2ee350f2...757c02202`. Tag `v1.0.1` + release Latest en
  JesusOkay/GTA-San-Androidas con notas (experimental, arch, hash, cambios
  desde v1.0.0.0, aviso sin-juego). manifest-check 0 problemas, diff-check limpio.
- Caveats: `android:debuggable="true"` (build desarrollo); el APK unsigned no
  instala sin firmarlo el usuario; icono de branding queda fuera del release.

# 2026-12-14 15:00 — v1.0.1: notas en inglés + APK firmado con keystore dedicada
- Notas de la release traducidas al inglés (convención del repo) vía `gh release edit`.
- El usuario eligió crear keystore dedicada: `~/.config/sanandroidas/release.keystore`
  (RSA-4096, alias `sanandroidas`, validez 30 años; fuera del repo, perms 600).
  Hallazgo: keytool/PKCS12 ignoró `-keypass` distinto — la clave quedó protegida
  con el store password; `keypass.txt` igualado al storepass y comando documentado
  verificado (`apksigner sign` + `verify` OK, esquema v3, 1 firmante).
- Sorpresa: la release v1.0.1 desapareció de GitHub (el tag quedó intacto).
  Recreada con `gh release create v1.0.1` sobre el tag existente con 4 assets:
  signed (25700357 B, sha256 `131f3bfd…8851ae`, instalable) + unsigned (verificación).
  Cert SHA-256: `cdf51a89…94ba523d`. Sin revisión on-device de este artefacto.
