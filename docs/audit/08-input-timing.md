# Auditoría 08 — Entrada y timing (Android vs macOS)

- **Alcance asignado:** `host/src/platform/window_android.cpp` (colas de eventos,
  `pump_events`), `host/src/input/gamepad_android.cpp`, `host/src/input/keys.cpp`,
  `host/src/input/input_state.cpp`, y `sp_frame_pacing` en
  `host/src/native/silentpatch.cpp`.
- **Pregunta:** teclas/pads que se pierden, repetición, foco, y judder o ritmo de
  simulación incorrecto que se confunda con parpadeo.
- **Método:** solo lectura de código + `GameActivity.java`, `window.mm`,
  `gamepad.mm`, `user32.cpp`, `dinput8.cpp`, `d3d9.cpp` (`dev_present`),
  `renderer_gles.cpp` (`show`), `mod_settings.cpp`, `main.cpp`, `settings.hpp`.
  Sin adb, sin rebuild, sin cambios aplicados. Este documento es el único
  archivo nuevo.
- **No repetido:** `docs/gles-vs-metal.md` (D-01…D-23),
  `docs/d3d9-shared-audit.md` (H-A/H-B/H-C falsificadas con logs; D3 judder
  genérico descartado como causa de sombras), `docs/shadow-glitch.md`.
  Lo nuevo aquí son mecanismos concretos de entrada/timing no cubiertos allí.
  La diferencia con D3 se marca explícitamente en T-01.

**Conclusión anticipada:** ningún hallazgo de entrada puede corromper el
stencil ni deformar un volumen de sombra (el estado de input y el estado GL
son disjuntos; `dev_get_device_state` solo lee `input_state`,
`dinput8.cpp:153-176`). El valor de esta auditoría es triple: (a) tres
pérdidas de input reales y reproducibles por lectura de código; (b) un
mecanismo de judder con ritmo falsable que imita parpadeo en efectos animados
por frame (distinto del D3 ya descartado); (c) acotar qué parte de "cosas
sueltas" puede venir de input atascado (cámara/streaming) y qué parte no.

---

## I-01 — Ratón físico: deltas relativos muertos en Android (confianza: ALTA)

### Qué hace el original (macOS)

`window.mm:281-288` (`mouseMoved:`): cada evento aporta
`add_mouse_motion(e.deltaX * scale, e.deltaY * scale)` al acumulador de
`input_state`, además del cursor absoluto / captura. La vía rápida
`CGEvent` hace lo mismo en `window.mm:38-42`
(`add_mouse_motion(dx, -dy)` bajo `g_raw_motion_allowed`, que
`pump_events` `:751-769` mantiene con `NSApp.active && focused`).
Resultado: `write_mouse_state` (`input_state.cpp:112-126`) entrega a
DirectInput ejes relativos vivos; GTA SA lee la cámara por DInput.

### Qué hace Android

`window_android.cpp:231` (`ma_host_android_mouse_move`) encola `MoveEvent`;
`pump_events` `:369-370` lo entrega a `g_input.move` → `user32.cpp:747-753`
(`mouse_move`): solo `set_cursor(x, y)` + `WM_MOUSEMOVE`. **Nadie llama a
`add_mouse_motion` en toda la ruta Android** (grep en `host/src`: solo
`window.mm`, `process.cpp:161` — el sink de scripts — y `keys.cpp:347` —
pasos `look` de key-script). `write_mouse_state` consume `dx/dy` vía
`whole()` y como nada los alimenta, siempre entrega `(0, 0, dz)`.

### Síntoma visual esperado

Ratón USB/BT en el vivo V2244: el menú responde (vía `WM_MOUSEMOVE`),
pero la cámara / apuntado por DInput no gira. Si el usuario arrastra para
"mirar alrededor de una sombra rara", la vista queda clavada o avanza a
saltos por mensajes absolutos, y lo describe como "cosas sueltas" o cámara
rota. No altera el stencil.

### Falsificador barato (sin rebuild, sin adb)

1. Lectura: `grep -rn add_mouse_motion host/src/platform/window_android.cpp
   host/src/win32/user32.cpp` → 0 llamadas en la ruta de eventos reales.
2. Prueba funcional con el propio binario: lanzar con
   `--es args "--key-script '30:look@200:0'"` (el sink de scripts sí llama a
   `add_mouse_motion`, `keys.cpp:345-349`). Si la cámara gira con el script
   pero no con el ratón físico, I-01 queda confirmado y el DInput
   absuelto.

### Diff mínimo exacto (no toca macOS; tampoco toca `renderer_gles.cpp` porque el bug no está en el renderer)

- **Archivo:** `host/src/win32/user32.cpp`, función `mouse_move` (`:747-753`).
- **Antes:**

```cpp
void mouse_move(uint32_t hwnd, int32_t x, int32_t y) {
    if (hwnd == 0) {
        hwnd = input_window();
    }
    input::set_cursor(x, y);
    post_message(hwnd, kWmMouseMove, mouse_keys(), point_lparam(x, y));
}
```

- **Después:**

```cpp
void mouse_move(uint32_t hwnd, int32_t x, int32_t y) {
    if (hwnd == 0) {
        hwnd = input_window();
    }
    auto [ox, oy] = input::cursor();
#if defined(__ANDROID__)
    // Sin captura de puntero en Android (window_android.cpp:268-272:
    // mouse_captured()==false, warp_cursor() no-op): todo movimiento
    // llega como posición absoluta; sin este delta el estado DInput del
    // ratón es siempre (0,0) en Android (I-01).
    input::add_mouse_motion(static_cast<double>(x - ox), static_cast<double>(y - oy));
#endif
    input::set_cursor(x, y);
    post_message(hwnd, kWmMouseMove, mouse_keys(), point_lparam(x, y));
}
```

- Nota: el `#if` evita cambiar macOS (allí el delta ya lo aporta
  `mouseMoved:`/`CGEvent` y este añadido duplicaría el movimiento).
  El `process.cpp:159-163` (sink de scripts) ya hace exactamente
  `add_mouse_motion(x - ox, ...)` antes de `mouse_move`, prueba de que el
  patrón es el esperado por el diseño.

---

## I-02 — Teclas tragadas: BACK y otras sin mapeo, consumidas de todos modos (confianza: ALTA)

### Qué hace el original (macOS)

AppKit entrega todo el teclado físico; `key_for_name` cubre el set de
`kKeys` (`keys.cpp:16-117`, incluye `f13/f14/f15`, `insert/home/end…`).

### Qué hace Android

`key_name` (`window_android.cpp:90-151`) solo mapea letras, dígitos,
numpad 0-9, **F1–F12**, y una lista cerrada de especiales. Sin mapeo
→ `ma_host_android_key` `:222-229` retorna sin encolar. Sin mapeo, entre
otros: `AKEYCODE_BACK`, `AKEYCODE_DPAD_CENTER`, `AKEYCODE_F13+`,
`AKEYCODE_NUM_LOCK`, `AKEYCODE_SCROLL_LOCK`, `AKEYCODE_BREAK`,
`AKEYCODE_SYSRQ`/`PRINTSCREEN`, `AKEYCODE_MENU`, teclas multimedia.
Y `GameActivity.dispatchKeyEvent` (`GameActivity.java:305-327`) devuelve
`true` (consume) para **todas** salvo volumen — incluida BACK — después de
llamar a un `nativeKey` que el host ignora.

### Síntoma visual esperado

El botón atrás del teléfono no hace nada en ningún menú del juego (en PC
es Escape). `DPAD_CENTER` (OK de mandos/TV que no clasifican como
`SOURCE_GAMEPAD`) también muere. El usuario lo percibe como "el juego no
responde a botones". Sin relación con sombras; se cita porque el tema
asignado pide teclas que se pierden.

### Falsificador barato

Lectura + logcat: pulsar BACK/centro no produce ningún `[WINDOW]` ni cambia
nada en pantalla; `key_name` no contiene esos códigos (inspección directa
de `:90-151`). No requiere traza GPU.

### Diff mínimo exacto (solo Android; macOS intacto)

- **Archivo:** `host/src/platform/window_android.cpp`, función `key_name`.
- **Antes:** `default: return {};` (`:149`).
- **Después (añadir antes del `default`):**

```cpp
    case AKEYCODE_BACK: return "escape";       // I-02: el botón atrás del
                                               // teléfono es Escape del juego
    case AKEYCODE_DPAD_CENTER: return "return";
    case AKEYCODE_NUM_LOCK: return "numlock";
```

  más las entradas `{"numlock", …}` que falten en `kKeys` si se quiere
  estado DIK real; para BACK basta el alias a `escape`, que ya existe en
  la tabla (`keys.cpp:68`) y viaja con `was_down/repeat` por
  `user32.cpp:701-725`.
- Alternativa de una línea solo-Java (peor: duplica el mapeo):
  `GameActivity.java:325` → `if (code == KEYCODE_BACK) code =
  KEYCODE_ESCAPE;`. Preferir el mapeo del host.

---

## I-03 — El gamepad nunca se desconecta: estado atascado para siempre (confianza: MEDIA-ALTA)

### Qué hace el original (macOS)

`gamepad.mm:67-82` (`detach`): al desenchufar, `set_device_pad({})`
(desconectado, botones a cero) en la cola del pad, con reintento sobre
otros mandos. Estado transitorio, nunca pegajoso.

### Qué hace Android

`ma_host_android_pad` (`gamepad_android.cpp:32-50`) solo aplica el snapshot
que recibe; pone a cero **únicamente** si Java envía `connected=false`.
Pero `GameActivity` solo llama a `sendPad()` con `nativePad(true, …)`
(`GameActivity.java:300-302`) desde `dispatchKeyEvent` (`:313-319`) y
`dispatchGenericMotionEvent` (`:336-355`). **No hay `onInputDeviceRemoved`,
ni `onPause`/`surfaceDestroyed` que envíe `connected=false`.**
El comentario de `:1-4` promete snapshots "por cada cambio", pero la
desconexión no es un cambio que Java observe.

### Síntoma visual esperado

Mando desenchufado (o dormido por BT) a mitad de partida: el último
snapshot queda congelado — stick desviado, botón pulsado — y el juego sigue
moviendo al personaje / rotando la cámara solo. Eso genera streaming y
cambios de vista continuos ("cosas sueltas" en el mundo, popping por
streaming) sin tocar el mando. Caso borde afín: `pad_state`
(`input_state.cpp:195-208`) conserva `device_pad` aunque la app esté en
`onPause`; al volver, el juego retoma el movimiento sin que nadie toque
nada.

### Falsificador barato

1. Lectura: `grep -n "nativePad(false\|onInputDeviceRemoved\|DEVICE_REMOVED"
   android/.../GameActivity.java` → 0 resultados.
2. En el dispositivo (solo observar logcat, sin adb contra el aparato
   según restricciones — lo hace quien tenga el teléfono a mano):
   desenchufar el mando y buscar `[INPUT] controller disconnected`;
   ese `fprintf` solo existe en `gamepad_android.cpp:36` tras un
   `connected=false` que Java jamás envía. Ausencia = I-03 confirmado.
   (El `dinput8.cpp:169-173` sintetiza Escape en el flanco de `start`,
   así que un `start` atascado no repite Escape: el daño es movimiento/
   cámara, no menús.)

### Diff mínimo exacto (solo Android/Java + host Android; macOS intacto)

- **Archivo:** `android/app/src/main/java/org/macandreas/android/GameActivity.java`.
- **Antes:** sin override de remoção (tras `onPause` `:262-267` no hay nada
  que informe al host).
- **Después (añadir):**

```java
@Override
public void onInputDeviceRemoved(int deviceId) {
    padButtons = 0;
    padAxisButtons = 0;
    lx = ly = rx = ry = 0f;
    nativePad(false, 0, 0f, 0f, 0f, 0f);  // I-03: replica el detach() de gamepad.mm
}
```

  (API exacta según el `InputManager.InputDeviceListener` que use la
  Activity; si se registra listener en `onResume`, el cuerpo es el mismo:
  limpiar acumuladores y `nativePad(false, …)`.)
- Defensa en el host (una línea, `gamepad_android.cpp:32-50` ya la
  soporta: el camino `if (!now) { set_device_pad({}); return; }` existe;
  solo faltaba quien lo invocara).

---

## T-01 — Doble limitador con deriva de fase: el judder que imita parpadeo (confianza: MEDIA-ALTA)

> Relación con D3 (`d3d9-shared-audit.md:226-231,341-343`): D3 decía "el
> pacing solo convierte un bug en judder; no produce glitch de sombras" y lo
> descartaba como causa. **Este hallazgo no reabre D3**: propone un
> mecanismo distinto y falsable — el batido entre dos limitadores
> independientes más una contradicción de configuración 60-vs-30 — y limita
> su alcance a *efectos animados por frame* (halos/searchlights, tráfico
> Project2DFX), no al stencil.

### Qué hace el original (macOS)

`sp_frame_pacing` (`silentpatch.cpp:1128-1170`) duerme con
`sleep_until(next - 1 ms)` + spin hasta el período (`:1160-1165`) y
`presentDrawable:` (`renderer_metal.mm:917`) **encola** sin bloquear el
hilo del juego. Un solo reloj manda (el pacer); el hilo sigue a
`run_key_script` + `pump_events` inmediatamente.

### Qué hace Android

Dos limitadores en serie con relojes distintos:

1. El pacer duerme hasta la rejilla de 33.3 ms (`frame_limit` efectivo
   **30**: el `default: 30` del schema `mods/silentpatch.yaml:85-90`, y en
   el APK el `--set silentpatch.frame_limit=60` de
   `GameActivity.java:189-190` queda **anulado** por `CLASSIC_DEFAULTS`
   (`:71`), que se añade después (`:193-195`) y `mod_settings.cpp:39-47`
   aplica los `--set` en orden (último gana). El comentario de `:186-187`
   —"SilentPatch's 60 fps pacing"— es falso en el binario actual).
2. `eglSwapInterval(display_, 1)` (`renderer_gles.cpp:1474`) +
   `eglSwapBuffers` bloqueante (`:1541-1542`) en `show()`: el hilo del
   juego se detiene hasta el próximo vsync del panel (reloj del display,
   no `steady_clock`).

Cada frame paga `sueño-del-pacer + render + espera-al-vsync`, y la rejilla
de 33.3 ms deriva contra la rejilla del display (60/90/120 Hz del panel:
ninguna fase está enganchada). El patrón de intervalos presentados no es
33.3 ms estable sino secuencias 16.6/33.3/50 ms según dónde caiga cada
frame — judder a ~2-4 Hz. En macOS el present no bloquea, así que el mismo
pacer no genera ese batido.

### Síntoma visual esperado

Todo lo animado **por número de frame** (barrido de searchlights
`project2dfx.searchlights`, parpadeo de luces distantes, tráfico, agua)
avanza a intervalos irregulares: a ojo es un "parpadeo" o "tremble" global
superpuesto a la escena,Heartbeat que se confunde con el parpadeo de
sombras pero con ritmo de segundos, no de frames alternos. Además retrasa
`run_key_script`/`pump_events` (`d3d9.cpp:1657-1658` corren **después**
del `present` bloqueante `:1637`), sumando latencia input→fotón.

### Falsificador barato (el decisivo del tema asignado)

1. Leer el ritmo real en logcat: `[SP] frame limiter: %d fps
   (silentpatch.frame_limit = %s, …)` (`silentpatch.cpp:1151-1152`).
   Debe decir **30**, no 60 → confirma la contradicción de config.
2. Relanzar con `--es args "--set silentpatch.frame_limit=uncapped"`
   (el `--es args` se añade al final, `GameActivity.java:210-215`, luego
   gana al `30`): con un solo limitador (el vsync) el judder de batido
   debe desaparecer o cambiar de ritmo; un parpadeo de **conteo de
   stencil** (H-A) no cambiaría de ritmo. Si el ritmo no cambia → T-01
   descartado como explicación de ese parpadeo concreto. Coste ~0.

### Diff mínimo exacto

Ninguno propuesto como fix (es comportamiento, no bug de una línea); la
acción es de diagnóstico con el falsificador. Si se quisiera alinear con
macOS, el cambio sería solo-Android en `renderer_gles.cpp` (`show()`:
presentar sin bloquear no es posible con EGL; la opción real es documentar
`frame_limit=30` efectivo o fijar el pacer a múltiplo del vsync medido).
Se deja fuera a propósito: tocar el pacing ciega el mejor control
experimental que tiene el equipo.

---

## I-04 — El foco transitorio borra todo el input y nada lo re-sincroniza (confianza: MEDIA)

### Qué hace el original (macOS)

`pump_events` (`window.mm:751-769`) no sintetiza foco: deriva
`focused` de `keyWindow` en cada bombeo y solo regula
`g_raw_motion_allowed`. No hay borrado de estado salvo `KillFocus` real de
AppKit.

### Qué hace Android

`window_android.cpp:343-348` sintetiza el cambio de foco desde el booleano
pegajoso `s.focused` (lo ponen `onResume/onPause`,
`GameActivity.java:253-267`, y `android_jni.cpp:27`), y
`focus_event(hwnd, false)` (`user32.cpp:786-804`) llama a `input::reset()`
(`input_state.cpp:102-110`): teclas, vks, botones, deltas y `script_pad` a
cero. En Android las pérdidas de foco transitorias son rutinarias: shade
de notificaciones, gesto de barras (`BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE`,
`GameActivity.java:233-239`), `onPause` en cada rotación/pliegue. Al
volver, la tecla que el usuario sigue manteniendo **no se reenvía**
(Android solo reporta cambios, y `dispatchKeyEvent` no reitera): queda
lógicamente suelta hasta re-pulsar. Detalle adicional: `reset()` no limpia
`toggles` (`input_state.cpp:79-84`), así que `GetKeyState` (`user32.cpp:606-607`)
puede reportar CapsLock/etc. activado con la tecla físicamente suelta.

### Síntoma visual esperado

Teclas "que se pierden" tras cualquier interrupción: el personaje deja de
correr, la cámara deja de girar. Indirecto sobre lo visual: un botón del
ratón que `reset()` limpia a mitad de frame no corrompe nada, pero una
ráfaga de `WM_KILLFOCUS/W actual` en rotación coincide con
`release_window_surface` (`renderer_gles.cpp:1488-1499`) y frames ocultos
(`hidden_frames_`), fácil de correlacionar erróneamente con un glitch.

### Falsificador barato

Logcat: `[WINDOW] focus lost -> hwnd …` (`window_android.cpp:354`) seguido
de input muerto con la tecla aún pulsada; al re-pulsar revive. Solo
observación, sin rebuild. Además `GameActivity` no pasa
`--ignore-focus-loss` (`main.cpp:219-220`, default `false` en
`settings.hpp:24`), luego el borrado siempre está activo: lectura directa.

### Diff mínimo exacto (solo Android/Win32; macOS intacto)

- **Archivo:** `host/src/win32/user32.cpp`, `focus_event` (`:786-804`).
- **Antes:** `input::reset();` incondicional en la rama inactiva (`:800`).
- **Después:**

```cpp
    if (!active && settings().ignore_focus_loss) {
        // I-04: las pérdidas transitorias de Android (shade, barras por
        // gesto, rotación) no deben borrar el estado que nadie reenviará.
        post_message(hwnd, kWmKillFocus, 0, 0);
        post_message(hwnd, kWmActivate, 0, 0);
        post_message(hwnd, kWmActivateApp, 0, 0);
        return;
    }
    input::reset();
```

  acompañado (una línea, solo-Android) de pasar `--ignore-focus-loss` en
  `GameActivity.startGame` o de un `onWindowFocusChanged` que distinga
  pérdida transitoria de real. Sin esto, el borrado agresivo sigue siendo
  el comportamiento PC-fiel pero teléfono-hostil.

---

## I-05 — Cola sin cota y descarte pre-ventana (confianza: BAJA)

### Qué hace el original / qué hace Android

macOS no tiene cola: `nextEvent…/sendEvent` directo (`window.mm:756-761`).
Android acumula `std::deque<Event>` sin límite (`window_android.cpp:64,84-88`)
y `pump_events` `:333-352` la **intercambia y descarta entera si aún no hay
`hwnd`** (`if (hwnd == 0) return`). `post_message` (`user32.cpp:676-683`)
solo fusiona `WM_MOUSEMOVE` consecutivos; ráfagas de rueda/tacto crecen la
segunda cola también.

### Síntoma / falsificador / diff

Sin efecto visual conocido: los eventos pre-ventana ocurren durante la
carga (pantalla negra, sin sombras que parpadeen). Falsificador: inspección
(la ventana se crea en `create_window` `:274-282`; todo lo anterior se
pierde por diseño). Diff si molestara (no recomendado): retener hasta
`N` eventos o marcar `focus_delivered`/`events` por `hwnd`. Se cita por
exhaustividad del tema "colas de eventos", con confianza baja explícita.

---

## Las 3 causas más probables (input/timing) de glitches, no cubiertas por documentos previos

1. **T-01 — batido pacer-30 ↔ vsync bloqueante.** Es la única de esta
   auditoría que produce algo indistinguible de "parpadeo" a simple vista
   (efectos animados por frame con intervalos 16/33/50 ms) y viene con el
   falsificador más barato (`uncapped` vía `--es args` + ritmo en logcat).
   No explica el stencil (H-A), pero sí puede ser *todo* lo que el usuario
   describe como "glitches por todas partes" fuera de las sombras.
2. **I-03 — gamepad atascado tras desconexión/sueño BT.** Movimiento o
   cámara continuos sin manos generan streaming/popping permanente ("cosas
   sueltas" literales) y es invisible en los logs actuales porque el
   `connected=false` jamás se envía. Segunda porque requiere un mando en
   la ecuación, pero en un teléfono con mando BT es un escenario común.
3. **I-01 — ratón sin deltas DInput.** No parpadea nada, pero convierte
   cualquier sesión con ratón en "la cámara no obedece / el juego no
   responde", que en un reporte verbal se mezcla con "glitches visuales".
   Tercera porque exige ratón físico; sin él, no aplica al vivo V2244 con
   táctil (y el táctil, a su vez, no está cableado a nada: `GameActivity`
   no overridea `dispatchTouchEvent`, solo ratón en `:357-376`).

**Lo que esta auditoría descarta explícitamente:** repetición de teclas
(`repeat` viaja intacto `window_android.cpp:228` → `user32.cpp:720-722`,
bit 30 correcto), `GetKeyState`/toggles salvo el detalle CapsLock de I-04,
`write_keyboard_state`/`write_joystick_state` (lecturas puras bajo mutex),
y el orden `present → run_key_script → pump_events` (`d3d9.cpp:1637,1657-1658`,
idéntico en ambas plataformas por ser capa compartida).
