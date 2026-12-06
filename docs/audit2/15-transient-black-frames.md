# 15 — Frames negros transitorios y triángulos gigantes de 1 frame (GLES/Adreno, no macOS)

- Fecha (UTC): 2026-12-05. Rol: subagente de INVESTIGACIÓN, contexto fresco.
- Repo: `/home/jesus/.src/MacAndreas` (port MacAndreas/GTA SA PC 1.0 US → Android ARM64; TODO el trabajo del port SIN COMMIT; se lee tal cual).
- Dispositivo: vivo V2244, Android 15/API 35, Adreno 619, OpenGL ES 3.2 (dato del encargo).
- Backend bueno-conocido: `host/src/gfx/renderer_metal.mm` (macOS/Metal). Backend nuevo: `host/src/gfx/renderer_gles.cpp`.
- Idioma: español.

## Restricciones respetadas

NO se ha editado ningún archivo existente. NO se ha reconstruido nada, NO se ha instalado nada,
NO se ha tocado el dispositivo/adb, NO se ha delegado a otros agentes. Único archivo creado: este.
Sin PR ni commit. Sin resultados de hardware inventados ni comandos T3: toda cifra de abajo sale de
los logs/PNG ya capturados, citados con ruta. No se reaplica ningún diff ya falsificado
(H-A/H-B/H-C de `docs/d3d9-shared-audit.md` §7, "re-emitir draw DECR complementario" del Agente B,
`GL_DEPTH32F_STENCIL8`, sonda de mapeo persistente a 1.8 fps, V-01 half-pixel sin falsificador Linux).

## Evidencia REAL usada (solo lectura)

- `/tmp/opencode/user-session.log` (9314 líneas, sesión del usuario, ~14 fps, `progs=131`):
  `[GLITCH] f6360 CORRUPTION mean=84.46 bbox=1.00 ret=1.49` y
  `[GLITCH] f6720 FLICKER mean=101.95 bbox=1.00 ret=0.00`.
- `/tmp/opencode/glitch-hunt.log` (64832 líneas, bursts continuos):
  `[GLITCH] f2185 CORRUPTION mean=58.15 p64=49.2% bbox=0.72 ret=0.00`.
  `hunt-caps/glitch_002185.png`: franja negra gigante de bordes diagonales (60.2 % píxeles negros)
  + cuña AZUL PURA arriba-derecha (1.3 %). `hunt-caps/glitch_001602.png`: cuña azul arriba-izquierda
  + sombras con formas triangulares incorrectas sobre el suelo.
- `/tmp/opencode/iofix-verify.log` (968 líneas, DESPUÉS del fix de I/O): fps 11.6→31.1 según ventana,
  0 errores GL, 0 `fence_waits`, `hidden=0` siempre, stencil equilibrado; persisten
  `f1459 FLICKER mean=91.25 p64=51.8% bbox=1.00 ret=0.00` y `f2080 FLICKER mean=90.32 p64=58.8% bbox=1.00 ret=0.00`.
  En `[DIAG] f2406 glerrors=0 fence_waits=0 ring_wraps=23 shader_failed=0 probe=on stencil=0/0 progs=140`.
- `/tmp/opencode/iofix-caps/` + `/tmp/opencode/png_metrics.py` (PIL/numpy, verificado por lectura):
  TRES PNG 100 % NEGROS de 2787 bytes (`glitch_002346`, `glitch_002406`, `glitch_002556`: mean 0.0, std 0.0),
  uno 89.9 % negro (`glitch_002460`), uno 60.2 % negro + cuña azul (`glitch_002185`);
  el resto son frames de juego normales (media 50–113, negro 0–17 %).
- Fix ya aplicado y FALSIFICADO como causa única: caché de resoluciones positivas en
  `resolve_case()` (`host/src/win32/paths.cpp:142-162`) + throttling del log de `create_file()`
  a 1ª vez + cada 1000 (`host/src/win32/files.cpp:150-161`). Las ~6097 líneas
  `[FILE] open "AUDIO\STREAMS\CUTSCENE"` (~60/s) bajaron a 3 líneas
  (`0xab0 (x1)` … `0x1a58 (x1000)`), los fps subieron, los glitches persisten.
  Ojo: el throttling solo deja de imprimir; las ~60 aperturas reales por segundo siguen ocurriendo
  (el contador `(x1000)` lo prueba) y los handles crecen de 4 en 4
  (`0x7ec→0x7f4→0x800` en user-session; `0xab0→0x1a58` = 0xFA8 = 1002 slots × 4 en iofix).
- Guarda `isnan/isinf(o.pos)→(2,2,2,1)` solo-GLSL en `host/src/gfx/ff.cpp:1126-1133` (MSL intacta),
  sin efecto visible sobre estos glitches.

## Hipótesis (ordenadas por confianza)

### H1 (ALTA) — El host presenta un backbuffer negro cuando el invitado hace Clear pero casi/cero draws (A)

(i) Mecanismo. `dev_clear()` (`host/src/gfx/d3d9.cpp:2012-2029`) delega en
`GlesRenderer::clear()` (`host/src/gfx/renderer_gles.cpp:646-707`); `dev_present()`
(`d3d9.cpp:1631-1669`) llama a `present()` (`renderer_gles.cpp:935-969`) que hace
`++frame_; show(bb); close_ring_frame(); run_glitch_probe(bb)` **incondicionalmente**:
no existe ningún camino que salte el swap por falta de draws. `show()`
(`renderer_gles.cpp:1668-1717`) solo retorna antes si no hay superficie (`1672-1675`,
`hidden++`); en caso contrario limpia la ventana, dibuja el quad y hace
`eglSwapBuffers` (`1683-1711`). `BeginScene/EndScene` son no-ops (`d3d9.cpp:2009-2010`),
luego nada impide un frame `Clear(negro) + 0 draws + Present`.
Metal hace EXACTAMENTE lo mismo: `present()` (`renderer_metal.mm:848-858`) siempre hace
`show(bb)` + `submit()`; `show()` (`:889-920`) solo retorna si no hay textura/drawable
(`:890-892`). Es decir, **ningún backend distingue "frame vacío" de "frame válido"**;
en macOS el invitado simplemente no genera (o no deja ver) esos frames en la misma escena/ritmo.
Un PNG sólido 100 % negro con std 0.0 (2787 bytes) es la firma exacta de "se presentó el clear":
un vértice corrupto (H2) casi nunca produce 1280×720 idénticos al bit.
Consistente con `[DIAG] f2406 stencil=0/0`: en el frame negro no hubo NI UN draw de sombra
(aunque `stencil=0/0` solo cuenta draws con stencil, ver §"NO se puede afirmar" punto 1).

(ii) Falsificador barato (hardware, 1 corrida, parte sin rebuild).
Sin rebuild: provocar `MA_TRACE_TRIGGER` (toque de `files/trace_now`; `poll_trigger()` en
`renderer_gles.cpp:1028-1042` + burst de 30 muestras en `:1036-1038`) pegado a un flash negro:
el burst deja `[DRAW]`/`[CLEAR]` de 3 frames (`trace_draw()` `:1735-1754`, `[CLEAR]` en
`clear()` `:651-656`). Criterio: si el frame del PNG negro trae ~0 líneas `[DRAW]` (o solo
clears con `flags=target`), H1 confirmada para la familia "100 % negro"; si trae cientos de
draws, H1 falsificada y el negro viene de contenido (H2). Con rebuild mínimo (1 línea):
acumular `draws_/clears` por frame en `[DIAG]` (`report_progress()` `:1781-1804`; hoy solo
agrega `stencil=incr/decr` por frame en `present()` `:951-967` y `draws_` global en
`d3d9.cpp:1640-1651` cada 600 frames). Un fade legítimo se distingue igual: los fades del juego
dibujan quads con blend (dejan `[DRAW]`), un frame vacío no.

(iii) Diff mínimo SOLO-Android (macOS intacto por construcción: solo toca `renderer_gles.cpp`).
En `present()` (`:935-969`): si `draws_ - draws_last_present_ == 0`, saltar `show(bb)`/`eglSwapBuffers`
(conservar `close_ring_frame()`, sonda y contabilidad) para re-presentar el frame anterior.
Alternativa aún más conservadora: saltar solo si además el frame anterior fue no-negro
(la sonda ya tiene el thumb 64×36). NO tocar `d3d9.cpp`/`ff.cpp`/manifest.

(iv) Riesgo ritmo clásico / fades. `dev_present()` (`d3d9.cpp:1638-1666`) hace contabilidad,
`log_watched`, `camera::apply_pins`, `run_key_script` y `pump_events` en TODA llamada:
el diff propuesto los conserva (solo omite el swap), luego el ritmo de simulación y el
limitador (`frame_pacing`, `silentpatch.cpp:1128-1170`, que duerme en el hilo invitado y
devuelve `kRenderFrame` siempre tras init) no cambian. Riesgo real: pantallas de carga que
legítimamente presenten 0 draws quedarían congeladas en el frame anterior en vez de en negro
(visualmente mejor, pero cambio de comportamiento: verificar con 1 corrida de carga).
Y si algún fade vanilla se implementara como "clear sin draws" (no hay traza de fades en los
logs: ver punto 2 del cierre), el skip lo rompería — por eso el falsificador (ii) exige
ver `[DRAW]` en un fade antes de aplicar el diff.

### H2 (ALTA-MEDIA) — Vértices finitos pero degenerados de 1 frame escapan a la guarda NaN/Inf (D)

(i) Mecanismo. La guarda cubre `any(isnan(o.pos)) || any(isinf(o.pos))` (`ff.cpp:1131-1133`),
pero NO cubre `w≈0 / w<0` ni coordenadas finitas enormes: con `w` diminuto y finito, el NDC
tras la división es finito-gigante y el clipping lo recorta por los bordes de pantalla
formando cuñas de pantalla completa; con `w` de signo mezclado dentro de un triángulo, la
arista cruza el infinito y Adreno rasteriza bandas diagonales donde Metal/D3D9 recortan de
forma determinista (esto último es el comportamiento ya documentado en `docs/selfdiag.md`:
"Metal los recorta de forma determinista"). Firma en PNG: bordes DIAGONALES rectos
(`glitch_002185`, 60.2 % negro) + cuña azul pura 1.1–1.5 % (cielo/azul del frame filtrado por
el hueco, o color de vértice; sin `[DRAW]` del mismo frame no se puede distinguir: punto 5).
Fuente del dato degenerado: streams UP (`dev_draw_primitive_up/indexed_primitive_up`,
`d3d9.cpp:1407-1474`) leen el puntero del invitado (`mem::ptr(data)`) y viajan por
`vertex_ring_.write()` (`renderer_gles.cpp:753-754,1244-1268`); si en 1 frame la matriz
vista/proyección o el buffer están a medio actualizar por streaming/carga/corte de cutscene,
todo el draw sale desplazado y vuelve al frame siguiente (`ret=0.00`).
`glitch_001602` (sombras triangulares incorrectas + cuña azul) encaja con volúmenes de sombra
(`pre=0`) alimentados por una matriz rancia de 1 frame. La guarda actual no la vería porque
nada es NaN/Inf.

(ii) Falsificador barato (hardware, 1 corrida + 1 PNG, sin rebuild). Una corrida con
`MA_TRACE_TRIGGER` pegada a un flash "triangular": si el frame anómalo concentra sus draws
en `st=1`/`pre=0` (volúmenes: `F(1,7/8…)` como en `docs/audit2/06-stencil-balance.md`) la fuente
es la ruta de sombras con matriz de 1 frame; si los draws son `st=0` con texturas, es otra
geometría. El PNG ya existente (`glitch_002185`) basta como mitad "geometría" de la prueba;
falta solo su `[DRAW]` gemelo. En Linux (sin hardware): generar GLSL/MSL de la misma
`ShaderKey` y confirmar que la guarda no toca el caso `w<=0` (inspección de
`ff.cpp:1126-1133`: hoy no hay condición sobre `w`).

(iii) Diff mínimo SOLO-Android. Extender la guarda existente con una rama solo-GLSL:
`o.pos.w <= 0` (y/o `abs(w) < epsilon`) → `float4(2,2,2,1)`, mismo patrón, MSL byte-idéntica.
Es clip-equivalente (esos vértices se recortan de todos modos), así que el riesgo visual es
mínimo; verificar con `--dump-msl` diff vacío y corpus glslang. NO tocar half-pixel (V-01
sigue vetada sin su falsificador Linux) NI `GL_DEPTH32F_STENCIL8` (revertido y falsificado).
Alternativa sin tocar shaders: conteo (solo-log) de vértices UP con `w<=0` en
`dev_draw_*_up` antes de decidir skip — más CPU en el hilo del juego, peor opción.

(iv) Riesgo. La guarda solo elimina lo ya recortable; el riesgo es texto proyectivo legítimo
que use `w<=0` de forma intencional (raro en GTA: viewport/scissor y fog no dependen de ello).
Mitigación: comparar corpus de capturas antes/después + ausencia de `framebuffer incomplete`.
Ritmo clásico: intacto (puro descarte en vértice, sin tocar pacing ni fades; los fades son
quads `pre=1` con `w=1`, nunca afectados).

### H3 (DESCARTADA para estos frames) — Carrera del anillo de vértices: memcpy tras fence expirado (C)

(i) Mecanismo histórico (F8 de `docs/audit/20-diff-review.md:305-327`): `Ring::write`
(`renderer_gles.cpp:1244-1268`) hacía `memcpy` aunque el fence hubiera expirado →
vértices a medio escribir → triángulos gigantes de 1 frame. (ii) Hoy NO sigue vivo:
R-01 drena TODOS los fences del lap anterior (`wait_for`, `:1226-1242`), R-03 hace
`glFinish()` si expira (`wait`, `:1208-1214`), y los anillos son de 32 MB
(`init(32u<<20)`, `:409-411`). Evidencia en contra: `fence_waits=0` en TODOS los `[DIAG]`
de `iofix-verify.log`, incluido el del frame negro `f2406`; `ring_wraps` crece sin errores
ni `GL error`. Si el anillo sobrescribiera, habría waits expirados justo en esos frames.
(iii) Diff histórico propuesto (orphan/skip en `write` al expirar): NO aplicarlo; añadiría
stalls y el fallback `glBufferSubData` ya demostró 1.8 fps (inviable y retirado).
(iv) Riesgo: ninguno (sin cambio). Queda como mecanismo cerrado para esta familia; si algún
día `fence_waits>0` coincide con un glitch, reabrir.

### H4 (CAUSA DE FPS, NO DE FRAMES) — Bucle de ~60 aperturas/s de `AUDIO\STREAMS\CUTSCENE` (B)

(i) Mecanismo. El invitado abre el stream de audio una vez por frame aprox. (~60/s:
6099 líneas en user-session, 1128 en hunt). El parche `cdstream-race`
(`manifest/silentpatch.yaml:178-192` → `sp_cdstream_sync`/`sp_cdstream_thread_done`,
`silentpatch.cpp:1177-1206`) solo serializa la espera bajo `cdstream_lock()` y delega en
`WaitForSingleObject`; **no emite ninguna llamada a ficheros**, luego no puede ser el autor
del bucle: el bucle es lógica del invitado (reintento de streaming). La semántica del host es
correcta: `ReadFile` usa `pread` sin mover el offset (`files.cpp:391-394`), `SetFilePointer`
usa `lseek` (`:474-498`), EOF overlapped devuelve `0xc0000011` (`:404-413`). La tabla de
handles (`host/src/win32/process.cpp:51-57`) es un `unordered_map` con contador monótono
`+=4`: **sin tamaño fijo, sin envoltura posible** → no puede corromper memoria del invitado
ni vértices. Los vértices viven en `allocator()` (memoria invitada), los `fd` en el host:
dominios separados. (ii) Falsificación como causa única: YA OCURRIÓ — con el log throttled y
`resolve_case()` cacheado los fps subieron (11.6→31.1 en ventanas de partida) y `f1459`/`f2080`
persistieron con `ret=0.00`. El throttling no elimina las aperturas (contador `(x1000)` +
handles `0xab0→0x1a58` lo prueban), luego el coste I/O residual (~60 `open`+`stat` en f2fs por
segundo en el hilo del juego) explica fps bajos, no geometría corrupta. Un stall de I/O retrasa
el frame entero; no deja "buffers a medio rellenar" porque los streams UP se copian
síncronamente en el mismo hilo (`memcpy` en `write`, `:1261`). (iii) Sin diff: no cambiar
semántica de `CreateFile/ReadFile/SetFilePointer` (es correcta) ni cerrar fds a ciegas
(rompería el streaming). (iv) Riesgo: el único riesgo vivo es de otra naturaleza —
si el invitado nunca llama a `CloseHandle` (no se loguea: punto 3), 60 fds/s agotan el límite
en sesiones largas; vigilar con conteo de fds, no con este informe.

## Cierre: lo que aún NO se puede afirmar (lista honesta)

1. Que el frame 100 % negro tenga exactamente 0 draws: `[DIAG] f2406 stencil=0/0` solo cuenta
   draws con stencil (`draw()`, `renderer_gles.cpp:709-720`); falta un contador draws/clears por
   frame (ver H1-ii).
2. Que los fades legítimos contengan siempre draws: no hay traza `[DRAW]` de ningún fade en los
   logs disponibles; el diff H1-iii exige verificarlo antes.
3. Que `CUTSCENE` fugue fds: `CloseHandle` (`host/src/win32/kernel32.cpp:367`) no se loguea y el
   crecimiento de handles es monótono por diseño (`process.cpp:51-57`); tasa de opens ≠ prueba de leak.
4. Que `sp_cdstream_sync` cause el bucle de aperturas: el parche no llama a APIs de fichero.
5. Que la cuña azul sea cielo filtrado o color de vértice: hay PNG pero no su `[DRAW]` gemelo.
6. Que `w<=0` sea EL mecanismo de los triángulos: falta el volcado de vértices del frame anómalo;
   solo consta que NaN/Inf no lo es (guarda sin efecto).
7. Que Metal nunca presente un frame vacío: ambos backends carecen de skip; en macOS no se ha
   reproducido la misma escena al mismo ritmo (a 11–31 fps cada frame dura 32–90 ms y un flash
   de 1 frame es visible; a 60 fps el mismo flash roza el umbral de percepción).
8. Comparabilidad de los fps citados (14→18–31): mezclan ventanas distintas (menú 74.6/59.3 fps
   vs partida 11.6–31.1 fps en `iofix-verify.log`); sirven como tendencia, no como medida controlada.
