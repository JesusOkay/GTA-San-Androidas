# NN-14 — Integrated, reproducible benchmark design

Status labels: Implemented / Compiled / Tested / Validated-on-hardware (V2244 only) / Experimental / Not-compatible / Pending.
Every claim is tagged MEASURED (on-device data), VERIFIED-IN-CODE (file:line read),
INFERRED (reasoned, needs confirmation), or CONVENTIONAL (standard tooling usage).

Ponytail-ultra pushback is in §6: three requested-adjacent items are cut or deferred
with reasons. Everything else is the smallest change that fully works.

## 1. Current state, with evidence

### 1.1 What exists today (all VERIFIED-IN-CODE unless noted)

| Piece | Location | What it does |
|---|---|---|
| Present-delta recorder | `host/src/perf.cpp:70-105` | `frame_presented()` timestamps every `IDirect3DDevice9::Present`; `finish()` writes `--frame-times FILE.csv` (`frame,ms`) and prints `[PERF] N frames, mean, p50, p95, p99, max` to stderr. Tested on device (MEASURED: `run.sh` output `frames=… p50… p99…`). |
| Frame kill-switch | `host/src/gfx/d3d9.cpp:1659-1667` | `--exit-after-frames N` exits after N presents. |
| Menu-blind key scripts | `host/src/input/keys.cpp:246-321`, `host/src/main.cpp:293-301` | `--keys FRAME:ACTION,…` (`FRAME` = present count; `FRAMEm` = movie frame; `Ns` = wall seconds). Actions verified: keys, taps/holds, mouse, pad, `save1..8`, `focus/blur`. Documented `README.md:185-196`. |
| Guest function calls at frames | `host/src/guest_calls.cpp:133-176` | `--call FRAME:ADDR:CONV[:ARGS]` runs a game function on the guest thread, logs `[CALL] … = 0x…`. Documented `README.md:217-219`. |
| Camera pins at frames | `host/src/camera_pin.cpp:66-101` | `--pin-camera FRAME:X,Y,Z:TX,TY,TZ` / `FRAME:restore` via the same guest calls as `SET_FIXED_CAMERA_POSITION` / `POINT_CAMERA_AT_POINT` (`0x50BEC0`, `0x50C8B0`, `0x50B930` on `TheCamera 0xB6F028`). |
| Save-slot sink | `host/src/win32/process.cpp:167-183` | `save1..8` → `thiscall 0x619060` on helper `0xC17034`; refused while `OnAMissionFlag 0xA476AC` set. Round-trip validated on mac (M6 route `tools/route/m6_save.py`; `README.md:303-305`). |
| Frame limiter control | `host/src/native/silentpatch.cpp:1128-1170`, `android/.../GameActivity.java:68-94` | `silentpatch.frame_limit=30/60/uncapped`; `frame_pacing` sleeps to period or returns `kRenderFrame` immediately when uncapped. VERIFIED-IN-CODE: uncapped is a real no-sleep path, not a stub. Android default ships `frame_limit=30`. |
| Orchestrator scripts | `/tmp/opencode/perf/run.sh`, `ab.sh` (orchestrator-owned, not in repo) | `run.sh TAG`: stayon, logcat -c, force-stop, `am start … --es args '--keys … --ignore-focus-loss --frame-times … --exit-after-frames …'`, 60×5 s poll loop, mid-run screenshot, pulls `ft.csv`, prints mean/fps/p50/p95/p99/max/>33.4/>50/>100ms skipping first SKIP frames (default 2100). `ab.sh`: interleaved native-vs-ANGLE, 3 runs each, reinstalls APK per run, logs battery temp. MEASURED data exists (`base1/2.csv`, `angle1/2.csv`, `probe_angle.csv`). |
| Movie-frame key routing | `host/src/win32/dshow.cpp:382` | `run_key_script(true, frame)` for intro movies; `--skip-intro` makes `RenderFile` a no-op (`dshow.cpp:118-121`). |
| Per-600-frame draw counters | `host/src/gfx/d3d9.cpp:1640-1651` | `[D3D9] frame N: D draws …` — proves the device object already knows per-frame draw counts. |
| FPS overlay | `GameActivity.java:146-172` | On-screen FPS (presented fps, 2 Hz). Hiding via `--es MA_FPS 0` — benchmarks should pass it to avoid overlay cost/noise. |

### 1.2 The failure that motivates this design (MEASURED, reported by orchestrator)

`--keys` scripts are keyed on **absolute present counts** (`900:return,1200:return,1500:return`
in `run.sh` via `$KEYS`, SKIP=2100). When startup timing changed (logo skip via
`ma_skip_logo_splash`/`ma_skip_logo_splash_other`, `host/src/native/natives.cpp:130-163`),
menu frames shifted, keys landed in the wrong menu state, and the run measured the menu
instead of gameplay. Frame-indexed scripting is inherently coupled to startup latency,
which varies with APK, driver (native vs ANGLE), and settings. Any new benchmark must
not depend on it. (The `Ns` wall-time form has the same flaw worse: it also depends on
frame rate, which is exactly what differs between A/B variants.)

### 1.3 Game facts the design rests on (all PC 1.0 US; cite before trusting)

All addresses below are for PC 1.0 US. Cross-checked against plugin-sdk (DK22Pac,
MIT-licensed; headers fetched 2026-12-05) and GTAMods wiki "Memory Addresses (SA)"
(GTA 1.0 only). Treat as INFERRED-until-`--watch`-confirmed on device.

| Fact | Value | Source |
|---|---|---|
| Weather ids | `eWeatherType`: 0 extra-sunny LA … 1 sunny LA, 4 cloudy LA, 8 rainy SF, 9 foggy SF, 14 sunny countryside, 16 rainy countryside, 19 sandstorm desert; 21/22 extra colours | `plugin-sdk/.../CWeather.h` (VERIFIED upstream) |
| Weather globals | `ForcedWeatherType u16 @0xC81318`, `NewWeatherType @0xC8131C`, `Old/CurrentWeather @0xC81320` | `plugin-sdk/.../CWeather.cpp` (VERIFIED upstream); corroborated by gtaforums/MTA posts |
| Force weather fns | `CWeather::ForceWeather 0x72A4E0`, `ForceWeatherNow 0x72A4F0` (cdecl, 1×short) | `plugin-sdk/.../CWeather.cpp` (VERIFIED upstream) |
| Clock storage | `Hours u8 @0xB70153`, `Minutes @0xB70152`, `msPerMinute u32 @0xB7015C` | `plugin-sdk/.../CClock.cpp` (VERIFIED upstream); gtamods wiki agrees |
| Clock set fn | `CClock::SetGameClock 0x52D150` (cdecl: hours, minutes, day) | `plugin-sdk/.../meta.CClock.h` (VERIFIED upstream) |
| Player position | Player ped ptr `u32 @0xB7CD98` → matrix ptr `+0x14` → position `CVector +0x30` (3×float); ped size `0x7C4` | gtamods wiki (INFERRED for this port until `--watch-chain B7CD98>…` confirms; the `>` chain syntax already exists, `README.md:211`) |
| Wanted level | dword `@0xBAA420` | gtamods wiki (INFERRED until `--watch` confirms) |
| Ped/vehicle density | floats `@0x8D2530` / `@0x8A5B20` | gtamods wiki (INFERRED until confirmed) |
| Menu state | `FrontEndMenuManager +0x5C m_bMenuActive` (base `0xBA6748` per `widescreen_hud.cpp:42`); trainer uses `MenuActive @0xBA67A4` + `PlayerPed @0xB7CD98` as its in-game predicate (`trainer.cpp:284-289`) | VERIFIED-IN-CODE (this repo) |
| Menu pages/slots | `m_nCurrentMenuPage @+0x15D`, `m_nSelectedSaveGame @+0x15F`; page 9 = choose-load-slot, 16 = choose-save-slot | `plugin-sdk/.../CMenuManager.h` (VERIFIED upstream) |
| Pause/user-pause | byte `@0xB7CB49` (trainer also uses it, `trainer.cpp:24,241`) | VERIFIED-IN-CODE |
| Save filename | `GTASAsfN.b` (N=slot) in the user-files dir; load route via menu today (`tools/route/m6_save.py:35-47`) | VERIFIED-IN-CODE / repo tooling |
| Frame limiter | prefs byte `@0xBA6794`, force `@0xA43088`, `RsFrameLimit @0xC1704C` | `silentpatch.cpp:1109-1113` VERIFIED-IN-CODE |

## 2. Feasibility verdicts

| Requirement | Verdict |
|---|---|
| State-gated routes (no frame numbers) | **Viable now.** All gates are guest-memory predicates the host can already read (`mem::read`); `dev_present` already runs per-present host code (`d3d9.cpp:1652-1657`). Only new code is a small evaluator + actions reusing `guest_call`, existing `--call`/`--pin-camera`/save machinery. |
| Load a fixed save slot without menu timing | **Viable after one RE micro-task.** Save path exists (`0x619060`). The *load* path has no host entry point yet: either (a) identify the menu's load function (sibling of `0x619060`, string-xref "Load Unsuccessful" → `SaveLoadFileError_SetUpErrorScreen`), or (b) set `m_nSelectedSaveGame` + drive `m_bWantToLoad`/menu page programmatically. Task T1 resolves it. Fallback (no RE): keep menu navigation but gate each key on menu-page reads instead of frame counts — still robust to startup shifts. |
| Teleport / camera path via trainer-cheat machinery | **Viable now.** `--pin-camera` already teleports the *camera*; player teleport = 3 float writes via existing `--call`/poke or the new bench action. No cheat needed. |
| Deterministic traffic/peds | **Not viable — do not promise.** No seed control found; use fixed save + fixed weather/time + density multipliers + ≥3 runs and report variance. Variance *is* the metric for these scenes. |
| Forced weather/time per scene | **Viable now.** `--call …:0x72A4F0:cdecl:<id>` + `--call …:0x52D150:cdecl:<h>,<m>,<day>` or direct pokes; verify with `--watch C81320,C8131C,B70153`. |
| CPU (game-thread) frame time under cap/vsync | **Viable now** via `CLOCK_THREAD_CPUTIME_ID` deltas per present (works capped and uncapped). Wall present-delta stays the headline metric. |
| GPU frame time via `EXT_disjoint_timer_query` on ANGLE | **Deferred (see §6).** No host code exists for it (grep: none); whether the bundled ANGLE-over-Vulkan exposes disjoint-timer-query is unverified, and sampling timestamps around every draw on a tile-based GPU perturbs exactly what is measured. simpleperf + draw counts answer "where is time going" well enough for now. |
| Real vs generated frames | **Viable now, cheap.** `Device::{draws,staged_draws}` already counted per frame (`d3d9.cpp:1637-1650`); log the per-frame delta into the CSV. Frames with zero draws (limiter skip `kSkipFrame`, hidden/occluded surface `hidden_frames_`, menu fades) get flagged, not silently averaged in. |
| RSS/PSS, temperatures | **Viable now, orchestrator-side.** No host change: `dumpsys meminfo`, `/proc/pid/status`, `dumpsys battery`, `dumpsys thermalservice`. |
| Perfetto + simpleperf | **Viable now, orchestrator-side.** No host change; exact commands in §5. |
| CSV+JSON export | **Viable, tiny.** Extend the existing CSV (columns, not a new pipeline) + one `[PERF_JSON] {...}` stderr line reusing `FrameStats`. |

## 3. Proposed architecture (adapted to this codebase)

### 3.1 Core idea: state-gated bench programs, not frame scripts

New module **`host/src/bench/`** (new directory; no existing file touched except two
one-line call sites):

- `host/src/bench/bench.hpp` / `bench.cpp` — program parser + per-present evaluator.
- `host/src/bench/scene.hpp` — scene table (names → save slot, weather, time, camera/teleport, gates).

Wiring (mirrors the existing pattern in `dev_present`, `d3d9.cpp:1652-1658`):

```cpp
// d3d9.cpp dev_present, after calls::apply_calls(frame):
bench::on_present(frame);          // evaluates gates, fires actions, records row
```

```cpp
// settings: two new fields, parsed in main.cpp next to --keys/--call:
std::string bench;                 // --bench "prog.bench" or inline program
std::filesystem::path bench_csv;   // --bench-csv FILE (defaults to --frame-times)
```

CLI ( Scripts stay working; `--bench` is additive):

```
--bench FILE|TEXT        state-gated program (see §3.2)
--bench-csv FILE         extended per-frame CSV (defaults to --frame-times path)
--bench-json FILE        one-line JSON summary (also echoed as [PERF_JSON])
```

### 3.2 Bench program language (text, parsed with the same `from_chars` style as `keys.cpp`)

A program is an ordered list of **steps**: `WHEN <predicate> DO <action> [GOTO n|NEXT]`.
Evaluation happens in `bench::on_present(frame)`; predicates read guest memory only.

Predicates (all cheap `mem::read`s, throttled to every present — same cost class as `--watch`):

```
menu==0|1                 FrontEndMenuManager+0x5C (base 0xBA6748)
player!=0                 u32 @0xB7CD98
gameframes>=N             presents since menu==0 && player!=0 ("in-game frames", not raw presents)
draws_stable(W,T)         max-min per-frame draws over last W presents <= T  (streaming settled)
clock                     wall seconds since program start (watchdog/timeout only)
```

Actions (each reuses a proven mechanism):

```
load_save N               T1's load entry point (or state-gated menu driver fallback)
set_weather ID            guest_call cdecl 0x72A4F0, ID        (ForceWeatherNow)
set_time H,M              guest_call cdecl 0x52D150, H, M, day (or poke B70153/B70152)
teleport X,Y,Z            write ped+0x14+0x30 (+ zero velocity if T1 finds it needed)
pin_cam X,Y,Z:TX,TY,TZ    same guest calls as camera::apply_pins (0x50BEC0/0x50C8B0)
restore_cam               thiscall 0x50B930
set_wanted N              write dword 0xBAA420 (after confirming via --watch)
set_density PED,VEH       write floats 0x8D2530, 0x8A5B20
start_measure LABEL       begin CSV section (label column); resets per-section stats
stop_measure              end section; emits [PERF] + [PERF_JSON] for the section
key_return / key …        inject into existing input sink (reuses set_script_sink path)
```

Why this fixes the reported failure: nothing references absolute present counts.
`load_save` fires when `menu==1 && player==0`-ish boot state is reached whenever that
happens; `start_measure` fires when `player!=0 && draws_stable(120, …)` after the load,
so logo-skip changes, driver differences, and settings changes only move *when* gates
open, never *whether* the right state is measured. Timeouts (`clock>T => abort with
[BENCH] TIMEOUT <step>`) turn hangs into diagnosed failures instead of 3600 frames of menu.

### 3.3 Scenes (save slots are frozen fixtures, not live playthroughs)

Ship six saves `bench/saves/GTASAsf1..6.b` (created once on device via the trainer +
teleport, verified by screenshot + `--watch`, checksummed; slot file copied into the
app's user-files dir before `am start`, exactly how `m6_save.py` stages `USER_FILES`).
Each scene = save slot + program prologue (weather/time/teleport/pin) + 3600 in-game
frames measured (≈2 min at 30 fps; 0.1% lows need ≥3000 frames — keep 3600).

| # | Scene | Load burden | What varies the backend |
|---|---|---|---|
| S1 | Grove Street idle, noon, sunny LA (id 1), camera pinned at cul-de-sac | low (static geo, few peds) | baseline |
| S2 | Downtown traffic (Pershing Sq area), 17:00, sunny LA, density 1.0/1.0, pinned high view | high draw calls, many vehicles/peds | CPU (game) + driver |
| S3 | Vegetation (Back o' Beyond / Flint County), 10:00, sunny countryside (14) | alpha-tested foliage, overdraw | fill/overdraw, texture streaming |
| S4 | Night rain (SF downtown), 22:00, rainy SF (8), distant lights on | rain particles, wet-road specular, lights | shader + blending |
| S5 | High-speed chase: freeway, wanted ≥4, driving, camera restored (chase cam) | streaming + police + speed | streaming/CDStream, worst-case |
| S6 | Sandstorm desert (Bone County), 15:00, sandstorm (19) | fullscreen particle/fog | fill rate |

S6 doubles as the ANGLE-vs-native particle stress case. S4's "distant lights" uses the
existing `project2dfx` settings keys (already in `CLASSIC_DEFAULTS`), toggled per-scene
via `--set` — no code.

If a save fixture fails to load on a new build, the fallback for that scene is
new-game + teleport + `draws_stable` gate (documented in the save README; still no frame numbers).

### 3.4 Metrics (extends `FrameStats`, `host/src/perf.hpp`)

Per-frame CSV row: `section,frame,ms,cpu_ms,draws,staged,flags`
(`flags`: bit0 menu-active, bit1 zero-draws, bit2 camera-pinned — lets analysis exclude
non-gameplay frames *without* a SKIP magic number).

Summary per section (stderr `[PERF]`, file `--bench-json`, same numbers):
`frames, mean_ms, avg_fps, p50, p95, p99, max, low_1pct_fps, low_01pct_fps, stutters(>2×median or >50ms), over_33ms, zero_draw_frames`. Lows computed from sorted frame times
(fps = 1000/t), CONVENTIONAL esports definition. `cpu_ms` from
`clock_gettime(CLOCK_THREAD_CPUTIME_ID)` delta per present on the game thread
(VERIFIED approach: single game-thread design, BRIEF §fact 10; works under limiter+vsync
where wall deltas lie). No new threads, no locks on the hot path beyond what `perf.cpp`
already does.

### 3.5 Out-of-host measurements (orchestrator scripts, §5)

`run.sh` grows a scene wrapper `bench.sh` (still orchestrator-owned `/tmp/opencode/perf/`,
later promoted to `tools/perf/`): per scene → stage save, `am start` with `--bench`,
poll, pull CSV+JSON+logcat, sample `meminfo`/`battery`/`thermalservice` at start/end,
append one JSONL row per run. Analysis stays a small python snippet (already the pattern).
Perfetto (system tracing, `gfx+freq+sched+am`) and `simpleperf record -g` run on S2/S5
only (CPU-bound scenes; BRIEF fact: game thread ~83% of one core) — not every scene,
to bound device time.

## 4. Ordered implementation tasks

Conventions: each task lists owner files (exclusive — no two tasks share a file),
dependencies, acceptance (Linux `ctest` + exact on-device check), risk, size.
Sizes: S ≤1 day, M 2–3 days (agent time).

| ID | Task | Owner files | Deps | Acceptance | Risk / Size |
|---|---|---|---|---|---|
| T1 | Identify the save-LOAD entry point: string-xref "Load Unsuccessful"/`SaveLoadFileError_SetUpErrorScreen` from `0x619060` neighbourhood (or `m_bWantToLoad` writers); confirm with `--call` + `--watch B7CD98,BA6748` on Linux dev host; record addr+conv+args. Fallback documented: page-gated menu driver. | none (RE notes → this doc's successor) | — | Linux: load slot 8 save written by `m6_save.py`, money `0xB7CE50` restored, `[CALL]` logged, no `[INTERP]` | Low / S |
| T2 | `bench` module: predicate evaluator + `load_save/set_weather/set_time/teleport/pin_cam/restore_cam/set_wanted/set_density/start_measure/stop_measure` + timeout aborts. Parser unit-tested. | `host/src/bench/bench.hpp`, `bench.cpp`, `scene.hpp` (new); `host/src/settings.hpp`, `main.cpp` arg parsing (append-only) | T1 (load addr; stub `load_save` as page-driver until then) | `ctest` parser + fake-memory evaluator tests; Linux: `--bench` program loads save, sets weather 8/time 22:00, measures 600 frames, CSV+`[PERF_JSON]` correct vs python recompute | Medium (guest-call discipline: save/restore regs like `camera_pin.cpp:78-99`) / M |
| T3 | Perf extension: `cpu_ms` (thread-CPU deltas), per-frame `draws/staged/flags`, section stats (1%/0.1% lows, stutters), extended CSV + `[PERF_JSON]`/JSON file. Keep legacy `--frame-times` byte-compatible when no `--bench` given. | `host/src/perf.hpp`, `perf.cpp` (extend only); `host/src/gfx/d3d9.cpp` `dev_present` block (append `bench::on_present` + counters) | T2 (section boundaries) | `ctest`: `summarize()` lows/stutter vectors; Linux: CSV columns parse, `cpu_ms ≤ ms`, uncapped run shows headroom; device: capped S1 ≈30 fps mean | Low / S |
| T4 | Six scene fixtures + programs: create saves on device (trainer+teleport), freeze `bench/saves/GTASAsf1..6.b` + sha256 + creation log (build, settings, screenshot), write six `.bench` programs. | `bench/scenes/*.bench`, `bench/saves/*` (new, data-only) + `bench/saves/README.md` | T2, T3 | Each scene on V2244: gates open (log shows `load→settle→measure`), 3600 in-game frames, screenshot sane, 3-run variance recorded | Medium (save format drift across builds → re-freeze procedure in README) / M |
| T5 | Orchestrator `bench.sh` + analysis: stage saves (`run-as` push to user-files dir), per-scene launch/poll/pull, meminfo+battery+thermal snapshots, JSONL aggregation, A/B wrapper reuse (`ab.sh` pattern: interleave, reinstall per variant, temp guard). Promote to `tools/perf/` when stable. | `tools/perf/bench.sh` (new; `/tmp/opencode/perf` prototype first) | T4 | 1 scene end-to-end on V2244; full 6-scene × 3-run night run completes unattended; JSONL has all fields | Low / S (device-time heavy) |
| T6 | Perfetto config + simpleperf recipes for S2/S5 (sched/freq/gpu/mem, 60 s window aligned to `start_measure` via logcat marker), documented commands + expected sizes. | `tools/perf/bench.perfetto.pbtxt` (new) | T5 | Traces open in Perfetto UI; game-thread slice shows present pacing; simpleperf `-g` attributes ≥60% samples (matches BRIEF baseline shape) | Low / S |
| T7 | Docs + gates: benchmark SOP (when to re-freeze saves, SKIP removal, MA_FPS=0, `--no-audio` kept constant, charger/state-of-charge rule ≥60%, cooldown between runs), pass/fail thresholds for regressions (e.g. >5% mean or >10% p99 vs baseline JSONL = investigate). | `docs/` SOP (orchestrator doc, not `docs/modern/`) | T5 | SOP followed for one A/B without questions back | Low / S |

Explicit non-goals (ponytail): GPU timer queries (defer until a CPU-side question needs them),
video capture per scene, a dashboard, touching `keys.cpp`/`guest_calls.cpp`/`camera_pin.cpp`
(they are reused, not modified).

## 5. Measurements the orchestrator must take on the phone

Setup (once): `adb shell svc power stayon true`, charger connected, SoC ≥60%,
`--es MA_FPS 0`, `--no-audio`, `--ignore-focus-loss` constant across all runs;
cooldown 2 min between runs; record `dumpsys battery` temp before/after (pattern already
in `ab.sh`). Never build on the device; never claim Fold5 numbers.

Commands (CONVENTIONAL simpleperf/Perfetto usage adapted to this app; `$P=org.macandreas.android`):

```bash
# 1. Confirm gate addresses once (Linux dev host is enough, then one device spot-check):
# --watch C81320 --call <F>:0x72A4F0:cdecl:8   -> log shows weather 8; rain visible in screenshot
# --watch B70153 --call <F>:0x52D150:cdecl:22,0,1 -> log shows 22; night in screenshot
# --watch-chain B7CD98>14>30                  -> player xyz floats while walking (teleport pre-check)
# --watch BAA420                               -> wanted stars change value
# 2. Per scene run (bench.sh does this): stage save, am start --bench, poll like run.sh,
#    then:  adb shell dumpsys meminfo $P | grep -E 'TOTAL|Native Heap'
#           adb shell cat /proc/$(adb shell pidof $P | tr -d '\r')/status | grep -E 'VmRSS|RssAnon'
#           adb shell dumpsys battery | awk '/temperature/{print $2/10}'
#           adb shell dumpsys thermalservice | grep -m5 -i 'skin\|battery'
# 3. Perfetto (S2/S5, 60 s, start manually at start_measure logcat marker):
#    adb shell perfetto -c /data/local/tmp/bench.pbtxt -o /data/misc/perfetto-traces/bench.pftrace \
#      --txt --reset --background; sleep 60; adb shell perfetto --stop
#    (pbtxt: ftrace sched/sched_switch, power/freq, gpu_mem; /sys fs freq; 32 MB buffer)
# 4. simpleperf (S2/S5, game thread only, matches BRIEF baseline):
#    adb shell run-as $P sh -c 'simpleperf record -p $(pidof $P) -g -f 1000 --duration 60 -o /data/data/$P/files/sp.data'
#    adb pull …; simpleperf report -i sp.data --sort comm,dso,symbol | head -40
#    Expected shape to beat: game ~83% one core, recomp ~38% (post-B1 numbers will differ)
```

Pass criteria for the *design* (not for any code change): all six scenes complete
`load→settle→measure→exit` with zero `[BENCH] TIMEOUT`, 3-run CV of mean <5% on S1/S3,
screenshots match scene intent, JSONL complete. Regression gate thereafter: >5% mean or
>10% p99 vs stored baseline → investigate before merging perf-sensitive changes.

## 6. 5-line verdict + ponytail ledger

State-gated `--bench` programs reusing `--call`/pin/save machinery fix the broken
frame-keyed routes with two small new files and no changes to existing scripting.
Frozen save-slot fixtures plus `draws_stable` gates give six comparable scenes;
thread-CPU deltas and per-frame draw counts separate CPU, cap, and empty frames.
GPU timer queries, video capture, and any dashboard are cut: simpleperf + draws answer
the current CPU-bound question at zero host risk. Deterministic traffic is not promised;
three interleaved runs with variance reported replace it. Next: T1 (load entry point)
then T2 (bench module) — everything else follows.

Skipped / not checked: exact load-function address (left to T1 RE task); player-velocity
fields for teleport (settle gate covers drift); ANGLE timer-query exposure (deferred
deliberately); Fold5 behavior (no hardware — all claims V2244-only).
Risk the user must know: save fixtures are build-sensitive (recompiler/lift changes can
shift guest layout) — the freeze README must record the exact build hash, and any
`[BENCH] TIMEOUT` after an engine change means re-freeze first, debug second.
