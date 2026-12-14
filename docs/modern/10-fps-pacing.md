# 10 — High-framerate correctness & frame pacing audit

Status: audit only, no repo files touched. Scope questions answered at ponytail-ultra level
(see §8 for what was deliberately **not** proposed).

Evidence labels: MEASURED = someone ran it; VERIFIED-IN-CODE = read the exact lines;
INFERRED = reasoned, needs a run. All file paths are repo-relative unless stated.
External licences reported in §1.5.

## 1. Current state (with evidence)

### 1.1 The port's frame limiter is native, host-clock pacing — and it fixes zero physics

- Hook: `manifest/native.yaml:57-63` — `mid_hook` at `0x00748d1f` (the main loop's
  limiter test), `target: sp_frame_pacing`, `resume: 0x00748d98, 0x00748da3`
  (VERIFIED-IN-CODE). It **replaces** SilentPatch's limiter
  (`mods/silentpatch/triage.yaml:553-560`, group "(Hopefully) more precise frame limiter",
  decision `replace`, VERIFIED-IN-CODE).
- Implementation: `host/src/native/silentpatch.cpp:1108-1170` (VERIFIED-IN-CODE):
  - `configured_frame_limit()` (`:1117-1126`) maps the setting to `30 → 30`,
    `60 → 60`, `uncapped → 0`, anything else → `30`.
  - `frame_pacing()` (`:1128-1170`): returns `kSkipFrame (0x00748da3)` before
    `kRwInitialised`; `limited = prefs (0x00ba6794) || forced (0x00a43088) || audio-check
    (0x005071d0)`; when limited, `fps = configured_frame_limit()`, then
    `sleep_until(next − 1 ms)` + 1 ms spin, `next += period`; when unlimited,
    `next = now` and it **always returns `kRenderFrame (0x00748d98)`** — i.e. uncapped
    never skips, it just removes the wait. Log line `:1151-1152`
    `[SP] frame limiter: %d fps (...)`.
  - Known wart (from audit2, confirmed in code): when the menu limiter is off the
    log prints `0 fps (... = 30, menu limiter off)` — the pacer is idle, not broken
    (`docs/audit2/11-settings-parity.md:79-80`).
- Setting schema: `mods/settings.yaml:85-91` — `silentpatch.frame_limit`,
  `choice [30, 60, uncapped]`, `default: 30` (VERIFIED-IN-CODE).
- Android effective value is 30, via a duplicated `--set`:
  `GameActivity.java:230-231` adds `frame_limit=60`, then `CLASSIC_DEFAULTS`
  (`:68-94`, `:79` = `frame_limit=30`) is appended after; last `--set` wins
  (`mod_settings.cpp:39-47`, precedence). So the phone runs 30 today; the `60` in
  `startGame()` is dead code with a stale comment (VERIFIED-IN-CODE,
  previously reported in `docs/audit2/11-settings-parity.md:77-97`).
- The game's 14 ms `Idle` busy-wait is removed by SilentPatch byte patches
  (`manifest/silentpatch.yaml:219-239`, group `no-frame-delay`), so 30 fps pacing
  actually reaches 30 instead of ~25 (VERIFIED-IN-CODE; SilentPatch changelog
  item "The 14ms frame delay has been removed").

### 1.2 The only two high-fps-adjacent fixes ported are the timers

| Fix | Port location | What it does | Covers |
|---|---|---|---|
| `timers-fraction` | `manifest/silentpatch.yaml:157-163`, `sp_timer_ftol` `silentpatch.cpp:279-295` | each of the 4 `_ftol` sites (`CTimer::Update` + SCM delta) carries its fractional ms to the next frame | game clock no longer stalls >1000 fps, no ~4 % slow at 60 fps. MEASURED: `tests/fixes/silentpatch/timers-fraction.md:16-18` — game/wall 1.0001 @30, 0.9992 @60, 0.9998 uncapped |
| `audio-utility-timers` | `manifest/silentpatch.yaml:482-488`, `sp_audio_utility_time_ms` `silentpatch.cpp:868-872` | `CAEAudioUtility::GetCurrentTimeInMs` on the host monotonic clock (u64 ms), not a float division of the perf counter | dancing-minigame timing no longer drifts with uptime (per the yaml note). VERIFIED-IN-CODE; high-fps validation pending |

### 1.3 No swim / car-physics / siren / climb / stunt-camera fix exists in this repo

Grep over `manifest/*.yaml` + `host/src/native/*.cpp` for
`swim|buoyancy|friction|burnout|siren|climb|drown|parachute-flight|wheel-spin|boat-handling`
returns **only** unrelated hits: rotor *alpha* rendering (`silentpatch.yaml:1806`),
stunt-jump IPL reload (`:1939-1960`), parachute render pipeline (`:2109`),
parachute bone copy (`silentpatch.cpp:2985-3009`) (VERIFIED-IN-CODE, greps run
2026-12-05). Conclusion: **0 of the ~12 FramerateVigilante physics fixes and 0 of
the ~90 sa-high-fps-fixes switches are ported.** The script fixes that *are*
ported (`script_fixes`: basketball, Sweet's Girl, Mountain Cloud Boys, school cones,
Air Raid, Supply Lines, gym glitch — `silentpatch.yaml:195-217`) fix mission *logic*
at all frame rates, not frame-rate dependence (VERIFIED-IN-CODE).

### 1.4 Presentation today: vsync-on, single flight, no pacing APIs

- `host/src/gfx/renderer_gles.cpp:1785` — `eglSwapInterval(display_, 1)` after every
  window-surface (re)create; present is `dev_present` (`host/src/gfx/d3d9.cpp:1631`)
  → `show()` → `eglSwapBuffers` (`renderer_gles.cpp:1852`) (VERIFIED-IN-CODE).
- Grep for `Swappy|Choreographer|setFrameRate|PresentationTime|GOOGLE_display_timing|
  preferredDisplayMode|matchContentFrameRate` in `host/src` + `android/`: **no hits**
  (VERIFIED-IN-CODE; the one repo mention of `eglPresentationTime` is a hypothesis
  in `docs/audit3/05-perf.md:43`, correctly noting it is absent).
- So today: FIFO vsync, implicitly 1 frame in flight (single game thread does all GL —
  BRIEF §facts), host-clock pacer beating against display vsync. The 30-on-60 Hz case
  is a benign 2:1 cadence; any non-divisor target (40/45) would judder (INFERRED,
  standard beat-frequency argument; measure in §6).

### 1.5 External sources used + licences

- **SilentPatch** (Silent, https://silentsblog.com/mods/gta-sa/): closed-source
  freeware, no public licence/source — port is clean-room via manifest.
  Scope finding: SilentPatch fixes the limiter *mechanism* (precision, no-frame-delay,
  timer fractions) but **not** high-fps physics; GTAForums p203 documents
  "the game works correctly only with frame limiter on", and the 1.0 manual warns
  unlocking makes the experience "more variable" (PCGamingWiki §Video/Notes, citing
  the manual). Treat any "SilentPatch fixes 60 fps physics" claim as false.
- **FramerateVigilante** (ThirteenAG, GTAForums topic 927971 + MixMods page):
  licence **MIT** (VERIFIED — fetched `LICENSE` from
  `github.com/ThirteenAG/FramerateVigilante`, "Copyright (c) 2023 GTA modding").
- **sa-high-fps-fixes** (sonochiwa, github): licence **MIT** (README §License,
  VERIFIED — fetched full README 2026-12-05). Used as the reference taxonomy.
- **PCGamingWiki GTA:SA page** (wiki text, CC licence family): used for the
  symptom list, cross-checked against the two mods above; wiki-only claims kept
  out of the verdict table.

## 2. Known GTA SA (PC 1.0) high-fps bug catalogue

Every row is a real report in at least one of [SP]=SilentPatch docs/forums,
[FV]=FramerateVigilante (ThirteenAG/Junior_Djjr changelogs), [H]=HighFpsFixes README,
[W]=PCGamingWiki. "In this repo" = §1.3 result (only the two timer rows say Fixed).

### 2.1 Vehicles & bikes (the 60 fps deal-breakers)

| # | Symptom | Sources | In this repo |
|---|---|---|---|
| V1 | Cars/bikes brake and coast as if brakes are always on; inertia dies the moment throttle is released | [FV] "Car Slow Down Speed Fix", Dominik_ report; [H] `wheelFriction`; [W] "handle like brakes are always on, decelerate almost immediately" | NOT fixed |
| V2 | Steering/turning heavily damped at high fps; burnout turning broken (driving-school blocker) | [FV] "Fixed cars and bikes not turning properly while doing burnout" 09/11/24; [H] `turnAirResistance`, `burnout`, `steerInputRate` | NOT fixed |
| V3 | Standing bike rocks side to side; excessive backward pitch at takeoff | [H] `bikeLeanTarget`, `bikePitchExperiment` | NOT fixed |
| V4 | Suspension stiffens, body lean/dive and tyre grip change with fps | [H] `suspensionDampingLimit`, `suspensionLoadLean`, `wheelSlipRate` | NOT fixed |
| V5 | Engine inertia / gear-change smoothing runs fast; upshift kick + engine note jump early | [H] `gearChangeInertia`, `gearChangeKick`, `engineRevs` | NOT fixed |
| V6 | Heli rotor spin-up/down too fast; plane prop/rotor visuals wrong; damaged plane barely answers stick | [FV] "Heli rotor rotation speed increasing/decreasing very rapidly"; [H] `heliRotorSpeed`, `damagedPlaneControl`, `aircraftTurnResistance` | NOT fixed (only rotor *alpha rendering* is ported) |
| V7 | Skimmer can't gain speed on water / take off; boats plough, slam wrong, sink wrong | [FV] Skimmer threads + Junior_Djjr 20/10/19; [H] `skimmerResistance`, `boatHandling`, `boatWaves`, `vehicleSinking` | NOT fixed |
| V8 | Siren/horn toggle timing too short at high fps (incl. 2nd player) | [FV] "Difficulty turning the siren on/off"; [H] `sirenTap` | NOT fixed |
| V9 | Vehicle doors/chassis/ladder swing or shake rapidly; hydraulics stance drops at once | [FV] 16/08/26 "component swing" fix; [H] `doorSwing`, `hydraulicStance`, `movingParts`, `waterCannon` | NOT fixed |
| V10 | Burn/flip/park/alarm/explode and upside-down timers run fast | [H] `vehicleTimers`, `burnTimers`, `upsideDownTimer` | NOT fixed |
| V11 | NPC fake-physics cars: wrong wheel spin, slower than they should be | [FV] Junior_Djjr 07/09/19 + 20/10/19; [H] `wheelSpin`, `railWheelSpin` | NOT fixed |
| V12 | Parked/wrecked cars come to rest / sleep at the wrong rate; peds shove empty cars | [FV] "Cars too lightweight when pushing"; [H] `restThreshold`, `physicsSleepRate`, `pedPushVehicle` | NOT fixed |

### 2.2 Player on foot & in water

| # | Symptom | Sources | In this repo |
|---|---|---|---|
| P1 | Surface swimming / diving / underwater speed far too slow; can't resurface; sprint splashes wrong | [FV] "Swim speed fix / Buoyancy fix / Dive Fix" + follow-ups; [H] `swimmingMovement`, `swimPitchRate`, `waterBuoyancy`; [W], [r/GTA] | NOT fixed |
| P2 | Climbing speed wrong; reports of deaths off walls | [H] `climbSpeed`; [W] "Climbing walls results in sudden deaths" | NOT fixed |
| P3 | Can't walk while aiming 2-handed/rifle; aim-walk step silly | [FV] item 1; [H] `aimingRifleWalk`; [W] | NOT fixed |
| P4 | Spraycan/extinguisher/flamethrower: particles vanish, ammo/damage/paint/fire rates wrong; lethal at high fps | [H] `continuousWeaponParticles/Ammo/Shots`; [W] "become lethal" | NOT fixed |
| P5 | Drowning damage, drunk steering delay, fat/muscle counters, skill/stunt counters, task timers run at wrong rate | [H] `drowningDamage`, `drunkSteerDelay`, `fatCounter`, `skillProgress`, `stuntCounters`, `taskTimers` | NOT fixed |
| P6 | Parachute/freefall steering response fps-dependent | [H] `parachuteFlight`/`parachuteResponseFps` | NOT fixed |
| P7 | Picking up objects throws the player; bloody footprints fade wrong | [H] `objectPickUp`, `bloodyFootprints` | NOT fixed |

### 2.3 Timers, missions, minigames, cutscenes (progress blockers)

| # | Symptom | Sources | In this repo |
|---|---|---|---|
| M1 | Game timers freeze on fade-outs >1000 fps; game clock ~4 % slow at 60 fps | [SP] "Game timers now tick more accurately"; [H] `missionTimers` | **Fixed** (`timers-fraction`, MEASURED §1.2) |
| M2 | Dancing-minigame timing drifts with uptime (float precision) | [SP] audio-utility-timers note (`silentpatch.yaml:487`) | **Fixed in code** (needs validation, §6 T10-6) |
| M3 | Gang-war + mission countdowns, burglary noise, fire spread, explosions, lightning run fast | [H] `gangWarTimer`, `missionTimers`, `burglaryNoise`, `fireSpread`, `explosions`, `lightning` | NOT fixed |
| M4 | Mission-specific breakage: Amphibious Assault, driving/boat/bike schools, Tanker Commander, Zeroing In, Catalyst throw meter, Interdiction helis, Just Business Big Smoke softlock, Small Town Bank hostages | [W]; [H] `missionScripts`, `forMissions=200`, `forSchools` | NOT fixed (only non-fps script logic is fixed) |
| M5 | Rhythm/skill minigames (dance, lowrider, pool, intimacy) off or broken; auto-limit needed | [W] "dancing/lowrider" timers; [H] `forMinigames=30` | NOT fixed (except M2 mechanism) |
| M6 | Stunt-jump camera can lock permanently; aim/follow/idle/drunk camera rates wrong | [FV] stunt-jump threads; [H] `stuntJumpCamera`, `aimCameraShake`, `followCameraRate`, `idleCameraTimer`, `drunkCameraShake`; [W] | NOT fixed |
| M7 | Cutscene black screens (Cleaning The Hood, Cesar Vialpando, betting-shop robbery, Vertical Bird crash); scripted objects slide/rotate at wrong speed | [W]; [H] `scriptObjectSlide/Rotate`, `forCutscenes/forScriptedCutscenes=200` | NOT fixed |
| M8 | HUD flashes (health/armor/breath/stars/radar), plane radar runway light strobe; pause-map zoom-by-wheel broken at high fps | [H] `hudTiming`, `mapZoomWheel`; [FV] "Traffic cars horning way too fast" (audio timer) | NOT fixed |

Net: of ~30 catalogued high-fps defects, **2 mechanisms fixed, ~28 open**. Any
framerate above 30 in this build is *input/output pacing only* — the simulation
still integrates per-frame.

## 3. Feasibility verdicts

| Proposal | Verdict | Why |
|---|---|---|
| Limiter `Original` (vanilla 25 fps behaviour) | **Not viable / don't ship.** Requires restoring the 14 ms busy-wait the port deliberately removed (`no-frame-delay`). Nobody wants 25 fps; keep it as a historical note only. |
| `30` | **Viable, the safe fallback.** Reference tuning for all physics, scripts, audio. Selectable in MODERN; the auto-clamp still drops to it in schools/missions/minigames/cutscenes. |
| `60` | **Shipped default (user decision 2026-12-07).** Schema and Android first-boot default; matches the energy Balanced 60 cap. Simulation caveats V1–V12/P1–P7/M3–M8 (§2) still apply outside the auto-clamp; `highfps.wheel_friction`/`swimming` ship on. |
| `40 / 45` | **Not recommended (ponytail-ultra cut).** Still has *all* >30 physics bugs *plus* judder against 60/90/120 Hz panels (non-integer cadence). No upside over 60 on this phone. Do not add UI for these. |
| `90 / 120` | **Experimental only.** Bug severity grows with fps (V/P tables); nothing in the catalogue is validated past ~85 fps even *with* fixes ([FV] "relatively stable up to ~85"). Gate behind `--set` debug, never menu-promoted. |
| `Unlimited` | **Shipped as MODERN `uncapped` (user decision 2026-12-07).** Disables host pacing (display vsync is the only limit) except the 30 fps safety floor: mission/school/minigame/cutscene auto-clamp, thermal derate and battery-saver. Required for M1-class timer validation and perf triage (m9 uses it: `tools/route/m9_silentpatch.py:241`); still the most broken way to *play* above 85 fps. |
| `Custom (arbitrary N)` | **Cut.** Same as 40/45: unjustified flexibility, each value a new untested configuration. The schema stays `[30, 60, uncapped]` until per-site fixes land. |
| Fixed-timestep simulation (decouple sim dt from render) | **Not viable in this program.** The sim step *is* the recompiled x86 `CGame::Process`/`CTimer::Update` chain; mission scripts count *frames*; vehicle sleep, audio and streaming all assume 1 step = 1 frame. Retiming dt globally breaks script timing even where physics is fixed. No render thread exists to interpolate against (BRIEF: all GL on the single game thread). |
| Render interpolation (sim at 30, present at 60/120) | **Not viable before NN-08 (render thread).** Interpolation needs state snapshots + a split render path; the D3D9→GLES bridge presents the backbuffer the game just drew (`d3d9.cpp:1631`, `renderer_gles.cpp:1812-1861`). Revisit only after a render thread + command queue exist. |
| Per-site frame-time rescaling (HighFpsFixes approach) | **Viable, the actual path to safe 60.** Each calculation that assumes 33.3 ms is rescaled by real dt; behaviour at 30 unchanged by construction; each fix is independently testable with the §6 harness. Cost is linear in the number of sites (~tens of patches), not architectural. |
| Phase-lock pacer to vsync (Choreographer) + `setFrameRate` hint | **Viable, small.** NDK `AChoreographer` (API 24+, app targets 34) gives vsync timestamps to align `next_frame`; `ANativeWindow_setFrameRate` (API 30+) lets a 30 fps game hint the panel down to 60 Hz instead of 120 Hz, saving power. No new dependencies. |
| Swappy / `eglPresentationTimeANDROID` | **Viable but deferred.** Swappy (gamesdk, extra NDK module + APK packaging) or manual `eglPresentationTimeANDROID` both need ANGLE pass-through verification on the V2244 first; benefit is small while the game is CPU-bound at 20–25 fps (BRIEF). Measure-then-decide in §6. |
| `VK_GOOGLE_display_timing` | **Not compatible (this backend).** Vulkan-only; the GLES/ANGLE path cannot use it. Only relevant if NN-02 lands a native Vulkan backend. |
| Present-mode / frames-in-flight tuning | **Nothing to tune.** Android/SurfaceFlinger is FIFO composited vsync; `eglSwapInterval(_,1)` is the only correct setting. Interval 0 (immediate) tears and fights the pacer. In-flight depth is 1 by construction (blocking `eglSwapBuffers` on the game thread); adding a queue without a render thread only adds latency. |

## 4. Proposed architecture (adapted to THIS codebase)

Keep the current hook point; grow *sideways* (new setting values + new patch groups),
never by replacing the limiter core:

- **Limiter core stays**: `native.yaml:57-63` + `silentpatch.cpp:1128-1170`.
  T10-1 only extends `configured_frame_limit()` (`:1117-1126`) with explicit,
  documented values and extends the `[SP] frame limiter` log with the *effective*
  cadence vs display rate. No change to the sleep/spin shape (it already avoids
  oversleep: `sleep_until(next − 1 ms)` + spin, `:1160-1165`).
- **Physics fixes go in a NEW manifest + native file, not silentpatch**:
  `manifest/highfps.yaml` + `host/src/native/highfps.cpp` (new `HighFpsFixes`-style
  group per site, each with its own `setting: highfps.*`, default off except where
  proven neutral). Rationale: file ownership — NN-10 owns these two files, nobody
  else touches `silentpatch.*`; each fix is a `mid_hook`/`byte_patch`/`operand_slot`
  at one verified 1.0 US address, byte-verified at apply time like HighFpsFixes does.
  Priority order for porting (severity × testability): V1 `wheelFriction` →
  P1 `swimmingMovement`+`waterBuoyancy` → V8 `sirenTap` → V2 turn/burnout →
  V6 rotor → V7 skimmer/boat → M3 mission/gang-war timers → camera (M6) → HUD/audio.
- **Auto-limiter** (mirrors `[H] forMissions/forMinigames/forSchools/forCutscenes`):
  a small state check in `frame_pacing()` (`silentpatch.cpp:1128-1170`) that reads
  already-exposed game state (mission index as in `start_mission_script_fixes`
  `:550-589`, interior/cutscene flags) and clamps `fps` to 30 for the M4/M5 blocklist,
  restoring afterwards. Lives in `silentpatch.cpp`, owned by NN-10, ~30 lines.
- **Android pacing (Java + one NDK call, no new deps)**:
  - `GameActivity.java` (NN-10 owns pacing bits only): after `surfaceChanged`,
    call `Surface.setFrameRate(60 or 30, COMPATIBILITY_FIXED_SOURCE)` per current
    limit (API 30+, guarded by `Build.VERSION`), and set
    `WindowManager.LayoutParams.preferredDisplayModeId` only if §6 shows the panel
    actually switches (V2244 60/90/120). Remove the dead `frame_limit=60` in
    `startGame()` (`:230-231`) as part of T10-1 — it contradicts `CLASSIC_DEFAULTS`.
  - `host/src/platform/window_android.cpp` + `renderer_gles.cpp` (read-only for NN-10
    unless orchestrator grants): optionally seed the pacer's `next_frame` from
    `AChoreographer` vsync timestamps. If risky, defer — the win is judder polish,
    not correctness.
- **What is explicitly NOT built** (ponytail-ultra): no `Custom` fps UI, no 40/45
  options, no fixed-timestep, no interpolation, no Swappy integration, no Vulkan
  timing ext, no present-mode plumbing, no render-thread work (that's NN-08).

## 5. Ordered implementation tasks

| ID | Task (owner files) | Deps | Acceptance (Linux ctest and/or exact on-device check) | Risk / Size |
|---|---|---|---|---|
| T10-1 | Honest limiter: keep schema `[30, 60, uncapped]`; delete dead `frame_limit=60` (`GameActivity.java:230-231`); extend `[SP]` log with effective cadence; document 60 as "known bugs (§2)" in `settings.yaml:85-91` note | none | Linux: `ctest -R settings-schema` passes. Phone: `adb shell am start ... --es args "--set silentpatch.frame_limit=60"` → logcat shows `[SP] frame limiter: 60 fps (silentpatch.frame_limit = 60, menu limiter on)`; default run shows `30` (no duplicate in `MA_GAME status=STARTING args=`) | Low / S (1 Java hunk, 1 C++ log hunk, 1 yaml note) |
| T10-2 | `tools/route/m10_fps.py` harness: deterministic `--keys` swim + drive + siren scripts at 30 vs 60, comparing positions/times (§6 protocol) | T10-1 | Linux (dev build): `python3 tools/route/m10_fps.py --host build/dev/host/sa-host --native .../libgta_sa_native.dylib --game <1.0US>` exits 0 at 30-vs-30 control (self-comparison <2 %) and reports deltas at 60 | Low / M (new file under `tools/route/`, reuses m9 primitives) |
| T10-3 | Auto-limiter blocklist (missions/schools/pool/cutscenes → clamp 30) in `frame_pacing` (`silentpatch.cpp:1128-1170`), driven by mission index (`:550-589` pattern) | T10-2 | Phone: enter driving school at limit 60 → logcat shows clamp line + `--frame-times` CSV holds ~33.3 ms inside, 16.7 ms outside | Med (game-state reads must be null-checked) / M |
| T10-4 | Port `wheelFriction` (V1) → `manifest/highfps.yaml` + `host/src/native/highfps.cpp`, `setting: highfps.wheel_friction` default off | T10-2 | `m10_fps.py` brake/coast scenario: coast distance 60 fps within 5 % of 30 fps with fix on; unchanged-without-fix reproduces the bug (documents the test works) | Med (needs 1.0 US addr verification + byte-check) / M |
| T10-5 | Port `swimmingMovement` + `waterBuoyancy` (P1) same pattern, `highfps.swimming` | T10-2, T10-4 pattern | Swim scenario: 60 fps traversal time within 5 % of 30 fps; resurface succeeds 5/5 runs | Med / M |
| T10-6 | Validate M2 (dancing timing) with audio-clock check at 30 vs 60 | T10-2 | `m9`-style audio-clock delta vs wall within 1 % at both rates (extends `m9_silentpatch.py:338-349` pattern to 60) | Low / S |
| T10-7 | Android pacing polish: `Surface.setFrameRate` hint + optional Choreographer phase seed (`GameActivity.java`, `window_android.cpp`) | §6 measurements show panel stays at 120 Hz during 30 fps play | Phone: `adb shell dumpsys display` shows requested mode/rate while game runs; `--frame-times` p95 spread shrinks vs baseline, no new judder peaks | Low / S (Java only if Choreographer deferred) |
| T10-8 | Expand T10-4 pattern down the §2 priority list (V8 siren → V2 → V6 → V7 → M3 → M6 → HUD/audio), one group per change | T10-4 | Each: its `m10_fps.py` scenario green at 60 within stated tolerance; full `m9` + `m10` green at 30 (no regressions) | Med each / S–M each |

File-ownership note for the orchestrator: NN-10 owns `manifest/highfps.yaml`,
`host/src/native/highfps.cpp`, `tools/route/m10_fps.py`, and the pacing hunks in
`GameActivity.java` + `silentpatch.cpp:1117-1170`. It does not touch renderer,
recompiler, or other manifests.

## 6. Measurements the orchestrator must take on the phone

All runs use the `--es args` hook (`GameActivity.java:251-256`; `@files` expands to
the app files dir). Base args for every run below:

```sh
ARGS="--set silentpatch.frame_limit=XX --ignore-focus-loss --ignore-user-input \
  --no-audio --exit-after-frames N --frame-times @files/FT.csv \
  --watch 0xb7cb84 --keys SCRIPT --capture-frames LIST"
adb shell am start -n org.macandreas.android/.GameActivity --es args "$ARGS"
adb logcat -T 1 | grep -E "MA_GAME|\[SP\]|\[WATCH\]|\[D3D9\]|\[CRASH\]"
adb shell run-as org.macandreas.android cat files/FT.csv  # pull frame times
```

`--keys` syntax (`host/src/input/keys.cpp:246-321`): comma-separated
`FRAME:KEY`, `+`/`-` suffix pins the state (`30:w+` = hold W from frame 30,
`200:w-` = release), bare = tap, `lbutton/rbutton`, `move@X:Y`, `pad.*`,
`Nm` = movie frame, `Ns` = wall-ms timed. Delivery per Present
(`host/src/gfx/d3d9.cpp:1657` game frames; timed via `user32.cpp:97` poll).

- **M-A (display baseline, once)**: `adb shell dumpsys display | grep -i -A2 refresh`
  + `adb shell getprop persist.sys.locale` — record panel modes (expect 60/90/120)
  and which mode the game actually gets at limit 30 vs 60. Decides T10-7.
- **M-B (pacer-vs-vsync judder)**: new-game idle 600 frames at 30 and at 60,
  `--frame-times` CSV → histogram of frame ms. Look for 16.7/50 ms bimodality at 30
  (pacer beating vsync) and p50/p95/p99. Expected healthy: 30 → tight at 33.3 ms;
  60 → tight at 16.7 ms *only if the device holds it*, else record achieved fps
  (BRIEF baseline says 20–25 fps in gameplay — do NOT expect 16.7 ms sustained yet).
- **M-C (swim, P1)**: script `0:w+,0:shift+,...` sprint-swim straight line 900 frames
  at 30 vs 60; `--watch 0xb7cb84` (game clock `m_snTimeInMilliseconds`,
  `m9_silentpatch.py:12,170`) + `--dump-memory F:PLAYER:SIZE:file` around the ped
  (`PLAYER_PED 0xb7cd98`, `m9:11`) at start/end; compare displacement and game-ms
  elapsed. Bug signature: 60 fps covers far less distance / can't resurface.
  T10-5 passes when within 5 %.
- **M-D (brake/coast, V1)**: `--call` vehicle cheat (`0x43a0b0`, `m9:19,145`) +
  keys `HOLD w to 100 km/h, release, coast`; dump speed/pos via `--watch-chain`
  (see `main.cpp:287-290` usage line) at 30 vs 60. Bug signature: 60 fps stops
  ~2× shorter. T10-4 passes when within 5 %.
- **M-E (siren, V8)**: tap script `100:horn,103:horn-` style (horn key per bindings)
  at 30 vs 60 ×10 trials; count toggles in log/game state. Bug signature: taps
  missed at 60.
- **M-F (dancing/audio, M2)**: reuse `m9` audio-clock pattern
  (`m9_silentpatch.py:338-349`: two `0x4d9e80` calls vs wall) at 60; passes within 1 %.
- **M-G (school clamp, T10-3)**: enter driving school (mission 71) at limit 60;
  expect clamp log + CSV at 33.3 ms inside, 16.7 ms outside.
- **M-H (sanity after every change)**: full `m9_silentpatch.py` at 30 green
  (timers 1 % bound `m9:273-277`, zones, script fixes, photo, credits) — proves the
  new `highfps.*` defaults-off change regresses nothing.

Practical notes: keep runs short (`--exit-after-frames` 600–1200) — thermal
throttle on the V2244 corrupts long A/B (see NN-13 thermal audit). Always record
`MA_GAME status=STARTING args=` (verifies which `--set` won) and the
`[SP] frame limiter:` line. Never claim Fold5 numbers (BRIEF).

## 7. Cross-links (don't redo)

- Limiter-vs-vsync judder hypothesis + `sleep_until(next−1ms)` shape:
  `docs/audit3/05-perf.md:43`, `docs/audit2/10-judder-timing.md` (whole file —
  includes the `frame_limit=60`-vs-`30` duplication analysis now confirmed above).
- Deterministic-route primitives (`--keys/--watch/--call/--dump-memory/--pin-camera/
  --frame-times/--capture-frames`): `tools/route/m9_silentpatch.py:130-179`
  (route construction) and `host/src/main.cpp:287-301`.
- Timer validation numbers: `tests/fixes/silentpatch/timers-fraction.md`.
- Render-thread / present-path context: NN-08 (owns `renderer_gles.cpp`,
  `d3d9.cpp:1631-1660`); NN-02 owns any Vulkan timing future; NN-13 owns thermals;
  NN-14 owns benchmark infra (coordinate CSV formats with it).

## 8. Five-line verdict

1. Above 30 fps this port has ~28 open defects (§2: cars, swim, siren, missions,
   cameras, HUD) and fixes only the two timer mechanisms — 60 fps is pacing, not correctness.
2. Ship `[30, 60, uncapped]` only: 30 safe default, 60 opt-in with warnings +
   auto-clamp for schools/missions/minigames/cutscenes, uncapped for benchmarks.
3. Do not ship 40/45/custom, fixed-timestep, interpolation, or Swappy — cut at
   ponytail-ultra as unneeded now, architecturally premature, or dependency-heavy.
4. The path to honest 60 is per-site dt rescaling in new `manifest/highfps.yaml` +
   `host/src/native/highfps.cpp` (V1 → P1 → V8 → …), each proven by `m10_fps.py`
   30-vs-60 key-script A/B on the V2244.
5. Cheapest near-term wins: T10-1 (delete dead `frame_limit=60`, honest labels),
   T10-2 harness, T10-7 `setFrameRate` hint; everything else follows the measurements.

---
Skipped / not checked: per-address verification of HighFpsFixes/FramerateVigilante
patch sites against 1.0 US (left to T10-4+ implementation); ANGLE pass-through of
`eglPresentationTime` (needs a device probe, §6). Risk: any fps >30 today can softlock
mission progress (M4/M7) — keep 60 fps away from schools/missions until T10-3 lands.
