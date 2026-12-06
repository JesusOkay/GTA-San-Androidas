# 20 — FSR amplía el menú ~1,5× (bug confirmado con captura del usuario)

- Fecha: 2026-12-06 01:12. Rol: diagnóstico de Hy4 a partir de la captura
  `/tmp/opencode/fsr-game2.png` que pidió el usuario. **Solo este archivo
  nuevo; NO se editó código** (los agentes están terminando y acaban de
  tocar `d3d9.cpp` / GFXMEM).

## Síntoma (MEDIDO)

El usuario activó FSR desde el hub MODERN:
`upscale.mode = fsr1`, `upscale.scale = 0.67`, `upscale.sharpness = 1.0`
(`files/mod-settings.yaml`, no tocado).

Captura `/tmp/opencode/fsr-game2.png` (2400×1080, juego en primer plano
tras `cmd statusbar collapse` + `am start`): se ve el menú principal
(logo *Game*, `NEW GAME` / `LOAD GAME` / `DELETE GAME`, cursor) pero
**ampliado ≈1,49× = 1/0.67**, recortado y con el fondo 3D en negro.
Overlay `60 FPS` arriba-izquierda. Es exactamente el factor de escala
inverso: el menú 2D se dibujó en el target de baja resolución y luego
se reescaló a pantalla.

El contrato lo prohíbe explícitamente en `mods/settings.yaml:289`:
> "Renders the 3D world at the render scale below and upscales it to the
> screen; **HUD, text, radar and menus stay at full resolution**."

## Causa raíz (archivo:línea)

1. `host/src/gfx/post.cpp:96-127` — `SplitDetector`. El mundo empieza con
   `note_clear(target_is_backbuffer, full_frame_clear)` → `world_=true`.
   El **HUD** se detecta solo como «primer draw `pretransformed &&
   !depth_test` después de >=2 copy-quads de post-efecto»
   (`tex0=2048x1024`, `prim=4 n=6`, `blend 5/2`). Ver contrato en
   `post.hpp:64-88`.
2. En el **menú principal / frontend no existen esos copy-quads ni HUD**:
   `hud_` nunca pasa a true y `world_` sigue true todo el frame.
3. `host/src/gfx/d3d9.cpp:1829-1840` — fallback de `dev_present`:
   > "UPSCALE fallback: HUD start never detected this frame (menu/loading
   > frames) -> **upscale everything at present** so the frame stays correct."
   Llama a `upscale_host::finish_world(*d)`, que amplía TODO el frame,
   incluido el frontend 2D.
4. Antes, `upscale_host::ensure_low()` (`d3d9.cpp:2322-2354`, invocado en
   `:2456`) ya había rebindeado `d.render_target` al surface low-res
   (`1608×724` para 2400×1080 × 0.67). El juego dibuja el menú con
   coordenadas pensadas para **2400×1080** → se sale del target y se
   recorta; después el upscale lo amplía de vuelta → «súper de cerca».
   `d3d9.cpp:1289-1299` solo compensa viewport/scissor mientras el target
   low-res está bound, y `post.cpp:107-111` dice que los RTT auxiliares
   pasan sin escalar: ninguno cubre el frontend.

`should_finish()` (`post.hpp:87`) confirma que `world()` solo también
dispara el finish: en un frame de menú nunca hay transición a HUD.

## Fix mínimo propuesto (para el dueño de `d3d9.cpp`, NO aplicado aquí)

**No aplicar render-scale mientras el frontend está activo.** Hay un flag
de menú ya usado en el repo:

- `host/src/native/trainer.cpp:25` → `constexpr uint32_t kMenuActive = 0x00ba67a4;`
  (`trainer.cpp:284`: `mem::read<uint8_t>(kMenuActive) != 0`).
- `host/src/native/widescreen_hud.cpp:47` → `menu + 0x5c` (equivalente,
  con base del `CMenuManager`).

En el punto donde `upscale_host` decide si el frame usa el target low-res
(`d3d9.cpp:2456`, `ensure_low`) y en el fallback de `dev_present`
(`:1833`), tratar `cfg.active()` como **false** cuando el menú está
activo: todo el frame (mundo detrás del menú de pausa + frontend) se
dibuja a resolución nativa y `finish_world` no se llama. Coste: solo en
menús, donde el rendimiento no importa. FSR sigue activo en partida.

Alternativa más fina (más invasiva, no recomendada ahora): mantener el
low-res para el mundo y hacer el split **antes** del primer draw 2D del
frontend, rebindeando al backbuffer nativo; requiere distinguir frontend
de HUD en `note_draw` y tocar el orden de `finish_world`.

**No** usar `upscale.scale=1.0` ni `upscale.mode=native` como arreglo:
son workarounds que desactivan FSR, y además el menú roto es justo donde
se cambia esa opción.

## Verificación propuesta (1 corrida, 1 captura)

1. Con el fix, arrancar con `upscale.mode=fsr1`, `upscale.scale=0.67`.
2. `adb shell screencap -p` en el menú principal: el menú debe ocupar el
   mismo tamaño que con `mode=native` (comparar con
   `/tmp/opencode/fsr-game2.png` ampliado), fondo VINEWOOD visible.
3. Entrar en partida y confirmar que `[UPSCALE] world 1608x724 ->
   backbuffer 2400x1080 filter=fsr1` sigue apareciendo y que los fps se
   mantienen.

## Lo que aún no se puede afirmar

- Que `0x00ba67a4` sea el flag correcto también en el guest que usan los
  agentes (se verificó en `trainer.cpp`, no en este diagnóstico de menú).
- Que el menú de pausa (con mundo 3D detrás) deba ir todo a nativo o solo
  el frontend: decidirlo con una captura de pausa.
- Que el fondo negro del menú sea consecuencia del escalado y no del
  `skip_logos`/guest viejo señalado en `PROGRESS.md` (incidencia 01:10).
