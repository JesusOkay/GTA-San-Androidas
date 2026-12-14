# OPTIONS — overlapping game options: who wins

Status: audit + minimal fix (frame limiter). Scope at ponytail-ultra: one code
change for the limiter, one stale-comment fix, one schema note; everything else
is documented, not re-coded.

Evidence labels: VERIFIED-IN-CODE = read the exact lines. All repo paths are
relative; PC-decomp paths are under `~/.src/gtasa-pc-matching` (read-only).

Boot precedence (applies to every row below, VERIFIED-IN-CODE):

- `host/src/mod_settings.cpp:24-58`: schema defaults <- `mod-settings.yaml`
  <- each `--set key=value` in order (last wins).
- `GameActivity.java:468-493`: `CLASSIC_DEFAULTS` are first-boot defaults only:
  a key already saved in `mod-settings.yaml` is NOT re-injected. Explicit
  `--es args "--set k=v"` is appended last and always wins (`:509-516`).
- `graphics.cpp:359-381`: `graphics.preset` is one-shot (fixed in `98182e3`):
  the row applies only when the value CHANGES at runtime; the value already
  loaded at boot is recorded as applied and never re-applied. Boot never lets a
  preset clobber saved keys or `--set` overrides.
- `gta_sa.set` (game's own settings) is independent storage: the game loads it
  in `CMenuManager::LoadSettings` (`Frontend_PC.cpp:271-...`) and saves it on
  every game-menu change (`SaveSettings`, `:198-...`). The host never rewrites
  that file; conflicts below are resolved in RAM, per row.

## 1. Frame limiter (the reported bug)

| Place | Value |
|---|---|
| Game Display menu | FRAME LIMITER ON/OFF -> guest pref `m_PrefsFrameLimiter` @ `0xBA6794` (`Frontend.h:432`; toggle `Frontend_PC.cpp:579-586`; save `:243`; load `:322`; label `Frontend.cpp:1060-1064`) |
| MODERN hub / schema | `silentpatch.frame_limit` `[30, 60, uncapped]`, default `60` (`mods/settings.yaml:85-91`) |
| Pacer | `frame_pacing` (`silentpatch.cpp:1172-1249`), hooked at `manifest/native.yaml:57-63` (`mid_hook 0x00748D1F`, resume `0x00748D98/0x00748DA3`); title-menu pacer `frontend_pacing` (`:1159-1170`, hook `:65-70` @ `0x00748CBF`) already paces at the MODERN value |
| Other inputs | force @ `0xA43088` (`:1115`); audio-beat check `0x5071D0` (`:1117`); `RsGlobal.maxFPS` fallback @ `0xC1704C` (`:1118`) only on the audio-beat path with uncapped; `highfps` auto-clamp to 30 (`highfps.cpp:136-144`, queried only when configured `!= 30`, `silentpatch.cpp:1204-1207`); energy 30 fps safety floor still binds uncapped (thermal derate, battery-saver; `silentpatch.cpp:1209-1221`, `energy_android.cpp:309-333`); vsync always on (`eglSwapInterval(_,1)`, `renderer_gles.cpp:2184`; VK `FIFO`, `renderer_vulkan.cpp:4598`) |
| Battery preset | row `battery` writes `frame_limit "30"` (`graphics.cpp:190-191` via `apply_preset_row :311-313`), one-shot only |
| Fresh-boot default | schema `60`, Android `CLASSIC_DEFAULTS frame_limit=60` + `highfps.*=true` (`GameActivity.java:120-126`) when the file has no such key |

Root cause (VERIFIED-IN-CODE): the pacer only slept when `prefs || forced ||
audio-beat` (`silentpatch.cpp:1191-1203` before this change). The user's phone
had MODERN `30` but the game menu OFF, so `limited` stayed false on gameplay,
`fps` stayed `0` (no pacing) and the phone ran at display vsync (~60). The two
menus disagreed and the game toggle silently won. (`docs/modern/10-fps-pacing.md
§1.1` already noted the `0 fps (... menu limiter off)` log wart.)

Fix (this change, `silentpatch.cpp:1179-1189`): MODERN is the single source.
`frame_pacing` reads the configured rate once per frame and drives the guest
pref from it (`30/60` -> ON, `uncapped` -> OFF, with a one-line `[SP]` log on
change), then paces at the configured rate. The in-game toggle and the MODERN
value always agree within a frame; setting 30 runs 30 on gameplay. Physics
stays per `docs/modern/10-fps-pacing.md`: at 30 the `highfps.*` fixes are
gated off (`highfps.cpp:202-206`, `limit_above_30`) and no auto-clamp query
runs; at 60 the wheel/swim fixes (fresh-boot default on) plus the
mission/school/minigame/cutscene auto-clamp apply.

Note: flipping the game toggle OFF while MODERN says 30/60 snaps back ON next
frame (with the log line as the explanation). Change the rate in MODERN (or
`--set silentpatch.frame_limit=...`), not in the game menu. `gta_sa.set` keeps
its stale byte until the next game-menu save converges it; RAM is authoritative
from the first paced frame.

## 2. Full overlap table

| Option | Game menu (gta_sa.set) | Mod setting(s) | Who wins today | Problem | Fix |
|---|---|---|---|---|---|
| Frame limit | FRAME LIMITER ON/OFF @ `0xBA6794` | `silentpatch.frame_limit` 30/60/uncapped; MODERN hub `FRAME LIMIT`; battery+ preset rows write `30` (one-shot) | MODERN drives pref (this change) | saved 30 + game OFF ran ~60 | code fix above + schema note |
| Resolution | RESOLUTION index `m_PrefsResolution(Disp)` into the host mode list (`Frontend_PC.cpp:616-656`; save `:244`; load `:323`) | `--resolution WxH` (panel native, `GameActivity.java:464-467`) sets ladder head + first entry; `--es args "--resolution WxH"` overrides one boot | game index wins after boot; host follows via `Reset` (`d3d9.cpp:1856-1874`, `[RES]` log) and serves the list (`:3575-3584`, `settings.cpp:89-108`) | saved `640x480` renders 4:3, `present_fit` letterboxes it (`present_fit.cpp:9-18`) -> black bars (correct, confusing) | docs only: pick the panel resolution in the game menu; ladder is pinned identical every launch so the index is stable |
| Draw distance | DRAW DISTANCE slider -> `m_PrefsLOD` (`Frontend.h:422`) -> `CRenderer::SetLodDistanceScale` (`Frontend.cpp:2572`; load `:345`) | `project2dfx.draw_distance` x0.5-1.5 (camera LOD multiplier per frame, `project2dfx.cpp:1549-1559`); `detail_distance` (<=300 m objects, `:1563-1601`); `view_distance` (far clip+fog, `:1508-1534`); `shadow_distance` (push 40.0, `:1479-1482`) | both stack (game sets base scale, host multiplies per frame); preset rows one-shot; `CLASSIC_DEFAULTS` fills `1` first boot only | none reported; two sliders, same scene | docs only: independent knobs, do not couple (coupling would change pixels) |
| Widescreen | WIDESCREEN toggle `m_PrefsUseWideScreen` (`Frontend.h:431`) | `widescreen.aspect_fov/hud/...` (`settings.yaml:93-204`); MODERN GRAPHICS `FOV` | host ignores the game toggle for aspect/FOV/borders (`manifest/widescreen.yaml:7` uses window size "instead of ... the Widescreen menu option"; borders forced every frame `:122`) | game row is vestigial for aspect, still saved | docs only |
| Visual FX Quality | VISUAL FX QUALITY Low/Med/High/V.High @ `0xA9AE54` (grass `project2dfx.cpp:1628-1630`; mirrors `silentpatch.cpp:818-829`; directionals `:3441-3448`) | preset `visual_quality` column pokes `0xA9AE54` (`graphics.cpp:159-204`, `:326-328`); `graphics.reflections/vegetation/aniso/trilinear/texture_quality` ride on top | last writer wins in RAM; at boot the game file wins (preset never re-applies) | none once one-shot holds | docs only |
| Mip mapping | MIP MAPPING toggle -> `RwTextureSetMipmapping` (`Frontend_PC.cpp:587-592`) | `graphics.trilinear` (passthrough when game mip is 0, `graphics.cpp:85-90`), `graphics.texture_quality` bias (mip-gated, `:104-123`), `graphics.aniso` (min/mag, `:94-99`) | compose: game OFF neuters host trilinear/texture | MODERN rows look dead with game mip OFF | docs only: keep game Mip Mapping ON to use MODERN trilinear/textures |
| Anti-aliasing | ANTIALIASING row -> `RwD3D9ChangeMultiSamplingLevels` (`Frontend_PC.cpp:663-697`) | `graphics.aa_mode` off/fxaa (post-AA) | MODERN: game MSAA is dead (host denies `ms>0`, `d3d9.cpp:3625-3632`; no EGL samples) | game row does nothing | docs only: use MODERN AA |
| Brightness | slider -> `m_field3c` -> gamma /512 (`Frontend.h:420`; `:223/:313/:347`) | none | game only | none | none |
| Radar mode | `m_field24` 0-2 (`Frontend.h:408`; `:776-779`) | sizes only (`radar_width/height`, `subtitles_scale`) | orthogonal | none | none |
| HUD on/off | `m_PrefsDisplayHud` (`Frontend.h:407`) | `widescreen.hud` (4:3 proportions, not on/off); `silentpatch.minimal_hud` (separate unfinished feature, default off) | orthogonal | name similarity only | docs only |
| Vibration | `m_PrefsUseVibration` (`Frontend.h:404`) | `input.touch_*` (overlay, unrelated); `trainer.enabled` (cheats, `--set`/schema only, no MODERN row) | unrelated | none | none |
| Upscale | none (no game knob) | `upscale.mode/scale/sharpness`; MODERN UPSCALING page; preset rows one-shot | mod only, composes with Resolution | none | none |
| Streaming/textures/threads | none | `memory.streaming_budget_mb` (live poke `graphics.cpp:442-507`), `threading.*`, `diagnostics.fps_counter` (MODERN hub row + Java mirror) | mod only | none | none |
| Vsync / present pacing | none (no toggle) | always `eglSwapInterval 1` / `FIFO`; energy `setFrameRate` hint only lowers | host only | none | none |

Deliberately NOT changed (ponytail-ultra cuts): fresh-boot default stays
`60` everywhere (schema `60` plus `CLASSIC_DEFAULTS frame_limit=60`, matching
the energy Balanced 60 cap, `energy_policy.hpp:27-42`, and the `GameActivity`
comment block `:113-123`); only the stale `30` comment at `startGame`
(`:452-454`) was fixed to say 60.
No `40/45/custom` rates, no game-row hiding, no `gta_sa.set` rewriting, no new
hooks (no game re-lift needed: the fix rides the existing `sp_frame_pacing`
hook).

## 4. External reference: SACore `frame_rate` (pending, NOT implemented)

Reference (orchestrator, read-only): `KeinNameVorhanden/gta-san-andreas-mods`
(MIT), mod `frame_rate` (`mods/frame_rate/{README.md,mod.toml,src/frame_rate.cpp,
src/high_fps.cpp}`, v1.1.0). Mechanism converges with this change: with the
game's Frame Limiter ON they write the chosen rate (25-60) into the game's own
`RsGlobal.frameLimit` every frame — i.e. the setting drives the game's limiter,
as MODERN now drives the guest pref here. Script breakage is handled by
lowering the limit (`mini_games_at_30`), as our auto-clamp does. Fixes follow
FramerateVigilante (MIT); nothing was copied, licence burden unchanged (our
`highfps.cpp` already credits sonochiwa + FramerateVigilante, both MIT).

Deltas missing here (pending, in priority order):

- P1. Clamp list: theirs covers `POOL2`, `GFSEX` (both covered here) plus
  `GYMLS`/`GYMSF`/`GYMLV` (gyms), `CASINO1`, and `DRUGS1` at 50 fps indoors
  (Big Smoke stops walking only above 50). Ours (`highfps.cpp:73-98`) covers
  `DSKOOL`/`BOAT`/`BSKOOL`/`POOL2`/`GFSEX` at 30 and `DRUGS1` at 30. Add the
  gym/casino names; consider 50 (not 30) for `DRUGS1` when the rate is above 50.
  Their own comment names Fender Ketchup (cannot leave the garage) but their
  `kCaps` list does not include it — neither implementation covers it; needs a
  script-level investigation, not an exe/site patch.
- P2. Rail wheel-spin fix (their `wheel_spin_fix`, FramerateVigilante shape):
  the four on-rails `fadd [esi+0x828..0x834]` sites scaled by
  `CTimer::ms_fTimeStep`. Ours has no equivalent (doc 10 §2.1 V11 covers only
  NPC-car wheel spin in words).
- P3. Next physics batch (already queued as doc 10 T10-8): doors damping,
  time-based siren tap (150 ms, tap toggles / hold honks), boats + aquaplaning,
  Skimmer take-off, burnout torque, heli rotors, ped push force, climb settle,
  turn damping, water cannon 30 Hz tick, swim particles (probabilistic emit),
  autopilot round-to-nearest. Their operand-swap/cave/call-swap shapes
  (`high_fps.cpp: Swap/Jump/CallSwap` off `CTimer::Update`) are the
  implementation hint; each site needs 1.0 US byte-verification as in
  `manifest/highfps.yaml`.
- P4. Rate floor: theirs allows 25; ours stays `[30, 60, uncapped]` per the doc
  10 §3 verdict (cut, not a gap).

## 5. How to verify on the phone

- Fresh boot log must show `MA_GAME status=STARTING args=` with a single
  `frame_limit` source, then `[SP] frame limiter: 60 fps
  (silentpatch.frame_limit = 60, menu limiter on)` and `effective 60 fps
  (period 16.67 ms)`; gameplay FPS overlay ~60.
- MODERN `FRAME LIMIT: 30` -> game Display menu shows ON, overlay ~30;
  MODERN `UNCAPPED` -> game shows OFF, no host pacing (overlay at panel rate,
  except the 30 fps safety clamp in missions/schools/cutscenes and under
  thermal derate or battery-saver).
- Screenshots of both menus agreeing; `--frame-times` CSV p50 ~33.3 ms at 30.
- Regression: `manifest-check --schema mods/settings.yaml manifest`, `ctest`;
  `tests/host/test_menu_frontend.cpp` and `tests/gfx/test_upscale_config.cpp`
  pin the MODERN rows and the `custom`-default no-clobber rule.
