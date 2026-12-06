# 13 — Android Dynamic Performance Framework (ADPF) + thermal/energy design

Status labels: Implemented / Compiled / Tested / Validated-on-hardware (V2244 only) / Experimental / Not-compatible / Pending.
Claim tags: MEASURED (device/log numbers) / VERIFIED-IN-CODE (file:line read) / INFERRED (reasoned, needs check).

## 1. Current state (evidence)

**Nothing ADPF exists today.** `grep Thermal|PerformanceHint|GameManager|gameMode|FrameRate|setFrameRate` over
`host/src` + `android/` returns zero hits (VERIFIED-IN-CODE, 2026-12-05). What does exist:

- Single game thread `"sa-game"` created in `android/.../GameActivity.java:284`, stack 64 MiB
  (`GameActivity.java:41`). All GL work happens there; there is no render thread
  (BRIEF §10, MEASURED: `sa-game` ~83% of one core, CPU-bound).
- Frame pacing lives in `host/src/native/silentpatch.cpp:1128-1170` (`frame_pacing()`):
  `sleep_until(next-1ms)` + 1 ms spin against `silentpatch.frame_limit` ∈ {30, 60, uncapped}
  (`configured_frame_limit()`, `silentpatch.cpp:1117-1126`). It re-reads the setting **every frame**,
  so a runtime cap change takes effect on the next frame (VERIFIED-IN-CODE).
- `GameActivity.startGame()` appends `--set silentpatch.frame_limit=60` (`GameActivity.java:230-231`)
  but `CLASSIC_DEFAULTS` later appends `frame_limit=30` (`GameActivity.java:79`); last `--set` wins,
  so the effective shipped default is **30 fps** (VERIFIED-IN-CODE; `--set` last-wins confirmed by
  `main.cpp` options parsing order — INFERRED, needs one log check: `[SP] frame limiter:` line).
- Vsync is hard-coded: `eglSwapInterval(display_, 1)` in `host/src/gfx/renderer_gles.cpp:1785`
  (VERIFIED-IN-CODE). No `eglPresentationTime` / `ANativeWindow_setFrameRate` anywhere (VERIFIED-IN-CODE).
- FPS readout exists: `ma_host_android_fps()` (`renderer_gles.cpp:2053` → polled by
  `GameActivity.nativeFps()`, `GameActivity.java:57,168-173`) — reusable as the hint-loop's signal.
- Render resolution is fixed: `CreateDevice … requested 1280x720` (`d3d9.cpp:2927-2930`, MEASURED in logcat);
  `show()` in `renderer_gles.cpp:1812-1858` already letterbox-scales the backbuffer to the window.
  There is **no render-scale knob** today (VERIFIED-IN-CODE). Game screen size comes from
  `platform::display_pixels()` → `user32.cpp:659-674`.
- Manifest: `minSdkVersion=30`, `targetSdkVersion=34` (`AndroidManifest.xml:7`); NDK **29.0.14206865**,
  `ANDROID_PLATFORM=android-30` (`CMakePresets.json:47`), host links `android log aaudio jnigraphics
  EGL/GLESv3` (`host/CMakeLists.txt:141`). No `appCategory="game"`, no `game_mode_config` meta-data
  (`AndroidManifest.xml:9-31`) → `GameManager.getGameMode()` returns `GAME_MODE_UNSUPPORTED` today (INFERRED).
- The APK already bundles ANGLE (`libEGL_angle.so`/`libGLESv2_angle.so`, VERIFIED-IN-CODE in
  `android/build/MacAndreas-android.apk` listing) — relevant because OEM Game-Mode ANGLE interventions
  must be left **allowed** (we already ship ANGLE ourselves; opting out of the driver intervention is
  unnecessary and risks losing nothing — keep `allowGameAngleDriver=true`).

### NDK header facts (checked in the pinned NDK 29 sysroot — VERIFIED-IN-CODE, paths under `~/Android/Sdk/ndk/29.0.14206865/.../sysroot/usr/include/android/`)

| API | Symbol | Since | Note for minSdk 30 |
|---|---|---|---|
| `performance_hint.h` | `APerformanceHint_getManager`, `APerformanceHint_createSession`, `APerformanceHint_reportActualWorkDuration`, `APerformanceHint_updateTargetWorkDuration`, `APerformanceHint_getPreferredUpdateRateNanos` | **API 33** (`__ANDROID_API_T__`, `performance_hint.h:128-185`) | Must be runtime-guarded (`android_get_device_api_level() >= 33` or `dlsym`); weak-link only. Test device API 35 ✓ |
| `performance_hint.h` | `APerformanceHint_setThreads` | **API 34** (`:210`) | Guarded; nice-to-have (our threads are static, can just recreate session) |
| `performance_hint.h` | `APerformanceHint_reportActualWorkDuration2`, `AWorkDuration_*` | **API 35** (`:248-309`, `__ANDROID_API_V__`) | GPU-split timing; optional phase 2 |
| `performance_hint.h` | `APerformanceHint_createSessionUsingConfig` (graphics-pipeline mode) | **API 36** | Not on test device → **do not use** |
| `thermal.h` | `AThermal_acquireManager`, `getCurrentThermalStatus`, `register/unregisterThermalStatusListener` | **API 30** (`thermal.h:125-184`) | Works on all supported devices |
| `thermal.h` | `AThermal_getThermalHeadroom` | **API 31** (`thermal.h:226`) | Works on all supported devices; ≤1 call/s (NaN if faster) |
| `thermal.h` | `AThermal_getThermalHeadroomThresholds` | **API 35** (`thermal.h:290`) | Works on V2244, guard for older |
| `thermal.h` | headroom listener | API 36 | **Do not use** (no test device) |
| `native_window.h` | `ANativeWindow_setFrameRate` | **API 30** (`native_window.h:270`) | Usable everywhere |
| `native_window.h` | `ANativeWindow_setFrameRateWithChangeStrategy` | **API 31** (`:343`) | Usable everywhere; use `ONLY_IF_SEAMLESS` for games |
| Java `GameManager.getGameMode` / `GAME_MODE_*` | — | **API 31**; `GAME_MODE_CUSTOM` **API 34**, `setGameState` **API 33** (developer.android.com reference) | `targetSdk 34` ✓; manifest work needed |
| `game_mode_config.xml` attrs (`supportsBatteryGameMode`, `allowGameDownscaling`, …) | — | **API 33** (`platforms/android-34/data/api-versions.xml:511-513,1645-1651`) | Ignored on 30–32, harmless |
| Java `Surface.setFrameRate` | — | API 30 (2-arg), API 31 (3-arg w/ strategy) | Alternative to NDK call; NDK preferred (game thread owns `ANativeWindow*`) |
| `BatteryManager.getIntProperty(CAPACITY)` / sticky `EXTRA_TEMPERATURE` (tenths °C) | — | API 21+ / 19+ | No permission, no root (sticky broadcast) |

Licenses for referenced material: developer.android.com docs (reference use, no code copied);
`android/adpf-game-adaptability-codelab` sample is Apache-2.0 (pattern reference only, do not copy);
perfetto trace protos/configs are Apache-2.0 (config text is data, safe to ship under `/tmp`).

## 2. Feasibility verdicts

| # | Feature | Verdict | Why |
|---|---|---|---|
| F1 | `APerformanceHint` session on `sa-game` tid, `reportActualWorkDuration` per frame, `updateTargetWorkDuration` on profile change | **Viable now** | Headers present in NDK 29 (VERIFIED-IN-CODE); device is API 35 ≥ 33. Single long-lived game thread fits the session model exactly. Guard with `android_get_device_api_level()>=33`, no-ops below. |
| F2 | `AThermal` status + headroom + status listener | **Viable now** | All ≤ API 31 except thresholds (35, guarded; test device OK). Listener fires on binder thread → post to game thread, never act inline. |
| F3 | Game Mode API (`appCategory`, `game_mode_config.xml`, `getGameMode` in `onResume`, `setGameState`) | **Viable now** | Pure Java+manifest, API 31–33 surface. Declaring `supportsBattery/PerformanceGameMode=true` **disables OEM interventions for those modes** (framework docs) — this is what we want (we self-optimize), but it is a behavior change to note. `GAME_MODE_CUSTOM` (34): read-only, never self-apply. |
| F4 | `ANativeWindow_setFrameRate` adaptive refresh | **Viable now** | Since API 30; call in `window_surface()` after `eglCreateWindowSurface`. Use `COMPATIBILITY_DEFAULT` + `ONLY_IF_SEAMLESS`. V2244 panel does 60/90/120 Hz (BRIEF). Note Android 15 games default to 60 Hz unless requested (developer docs) — so request explicitly. No throttling effect; display-side only. |
| F5 | Battery/capacity + temperature readout for diagnostics | **Viable now** | `BatteryManager` + sticky `ACTION_BATTERY_CHANGED`, no permission/root. Display-only + logcat `[ENERGY]` lines; never gate gameplay on battery % (user-hostile, and charging state confounds it). |
| F6 | Energy profiles as parameter sets | **Viable now, scoped** | fps cap knob exists ({30,60,uncapped}); render scale and worker budget need the small new code in §3. |
| F7 | Headroom→fps/scale feedback loop with hysteresis, thermal protection never off | **Viable now** | Pure logic in new file + existing per-frame settings read. Safety invariant enforced by construction (§3.4). |

What ultra-ponytail questioned and dropped: per-thread CPU/GPU split timing (`reportActualWorkDuration2`, API 35-only, needs GPU timestamps we don't have — INFERRED no source); `createSessionUsingConfig` graphics-pipeline mode (API 36, no test device); Game-Mode FPS/downscale **interventions** as our mechanism (OEM-driven, restart-required, conflicts with self-optimization once we declare support — use our own loop instead); battery-%-gated throttling (confounded by charging, user-hostile).

## 3. Proposed architecture (adapted to THIS codebase)

### 3.1 New owner-subsystem: `host/src/platform/adpf.{hpp,cpp}` (+ tiny JNI bridge)

All ADPF/thermal logic lives in **two new files** — no other subsystem is touched except at 4 call sites.
`adpf.hpp` exposes a dependency-free controller (unit-testable on Linux) plus the platform glue:

```cpp
// host/src/platform/adpf.hpp (new)
namespace ma::host::adpf {
struct Profile { const char* name; int fps_cap; float render_scale; int hint_target_ns; int display_fps; };
struct State  { Profile profile; Profile ceiling; int headroom_c; /*°C x100*/; int cool_polls; int status; float headroom; };
const Profile& profile_for(int game_mode /*0 unsupported/1 standard/2 perf/3 battery/4 custom*/);
void apply_game_mode(int game_mode);          // ceiling = profile, never raises thermal floor
void on_thermal(float headroom, int status);  // called ≤1/10s; hysteresis inside; only steps DOWN fast
void on_cool_poll();                          // step UP only after 6 consecutive cool polls, capped at ceiling
int  effective_fps_cap(); float effective_render_scale(); // thermal-derated values
// platform glue (android only, no-op elsewhere / below API level):
void  init(unsigned game_tid); void shutdown();   // AThermal_acquire + hint session create
void  begin_frame(); void end_frame();            // CLOCK_MONOTONIC span → reportActualWorkDuration
void  set_display_framerate(struct ANativeWindow*, int fps); // ANativeWindow_setFrameRate, guarded
float thermal_headroom(); int thermal_status();   // NDK calls, NaN/ERROR-safe
}
```

- `init()` runs once on the game thread (`gettid()`), calls `android_get_device_api_level()`:
  thermal init if ≥30 (always true), hint session if ≥33, thresholds query if ≥35. Below: all functions no-op.
- Never call NDK symbols directly at link time for ≥33 APIs from an `ANDROID_PLATFORM=30` build:
  resolve via `dlsym(RTLD_DEFAULT, …)` once (libandroid is always loaded) OR rely on NDK weak symbols +
  `__builtin_available(android 33, *)`. Prefer `dlsym` — one code path, testable with fakes.
- Listener callbacks (`AThermal_StatusCallback`) run on a binder thread: copy values into atomics only.
  The game thread consumes them in `begin_frame()` (no locks on the hot path beyond a relaxed atomic).

### 3.2 Call sites (the complete diff surface — 4 edits, ~15 lines total)

1. `renderer_gles.cpp:window_surface()` after `eglSwapInterval(display_,1)` (`:1785`):
   `adpf::set_display_framerate(window_, adpf::effective_display_fps());` — re-call on profile change only.
2. `renderer_gles.cpp` present path (`show()`/`dev_present`): wrap with `adpf::begin_frame()/end_frame()`.
   (Alternative: hook `silentpatch.cpp:frame_pacing()` — same thread, same effect; renderer preferred because
   it measures the real produced frame including EGL swap.)
3. `silentpatch.cpp:configured_frame_limit()`: after computing `fps`, clamp:
   `return std::min(fps, adpf::effective_fps_cap());` — thermal loop can only ever *lower* the cap.
   (Requires extending the setting parser to accept integer caps like 20/24 for Battery Saver — see T2.)
4. `android_jni.cpp` + `android_bridge.h`: add 3 JNI entry points
   (`nativeAdpfInit(tid)`, `nativeAdpfGameMode(int)`, `nativeAdpfDiag()` returning headroom/status/battery
   string for the overlay/logcat). `GameActivity.onResume()` queries `GameManager.getGameMode()` (API-guarded,
   `Build.VERSION_CODES.S`) → `nativeAdpfGameMode`; reports `GameState` loading/gameplay (API 33-guarded);
   calls `Surface.setFrameRate` is **not** needed (NDK call in renderer covers it — one path, ponytail choice).

### 3.3 Render scale without touching the renderer core

`show()` already scales the backbuffer to the window (`renderer_gles.cpp:1831-1845`). Add one member
`render_scale_` (default 1.0, set from `adpf::effective_render_scale()` once per second, not per frame):
render the D3D9 backbuffer at `720p × scale` (nearest of {1.0, 0.75, 0.66, 0.5} → height 720/540/480/360),
upload path unchanged, `show()` upscales. Fill-rate and texture bandwidth scale ~quadratically; CPU
(recomp code, the actual bottleneck per BRIEF) is unaffected — label render-scale gains INFERRED until B0/A/B.
This is the only renderer-internal change, ~20 lines. No shader/metal changes (Android-only file).

### 3.4 Energy profiles (concrete parameter sets) — thermal protection NEVER disabled

Invariant (enforced in code, not policy): `effective_* ≤ profile ceiling`; thermal events only move the
*derate* index down; the derate index resets upward only via `on_cool_poll()` and never exceeds the ceiling.
No profile, mode, or debug flag can raise clocks, mask `SEVERE`, or skip `frame_pacing()`.

| Profile (Game Mode) | fps cap | hint target | render scale | display `setFrameRate` | worker budget | notes |
|---|---|---|---|---|---|---|
| Balanced = STANDARD (default, `getGameMode` 0/1) | 30 | 33.3 ms | 1.00 (1280×720) | 60 Hz, DEFAULT, seamless-only | `sa-game` tid only | ships today |
| Battery Saver (BATTERY=3) | 30 (sim) / hint 33.3 ms | 33.3 ms | **0.66** (~848×478) | **30 Hz**, DEFAULT | `sa-game` tid only | display 30 Hz removes 60 Hz judder source; needs 30 Hz mode present or system keeps 60 (fine) |
| Performance (PERFORMANCE=2) | 30 | 33.3 ms | 1.00 | **60 Hz** explicit (Android 15 default-for-games escape) | `sa-game` + streaming tid* | same pixels, steadier clocks via hint; no fidelity loss |
| Maximum Performance | **60 (Experimental)** | 16.6 ms | 1.00 | 90/120 Hz per panel | `sa-game` + streaming tid* | **Pending**: 60 fps sim never validated in long session (docs/android.md:283-286); gate behind `--set adpf.max_performance=1`, default OFF |
| Custom (CUSTOM=4, targetSdk 34 reads it as STANDARD — platform behavior, VERIFIED in docs) | user `--set adpf.fps_cap=N adpf.render_scale=F` | 1000/N ms | F | N Hz | as set | power-user/testing only; still thermal-derated |

*Streaming/audio thread tids: add via `setThreads` (API 34, guarded) or session recreate; phase 2. Start with
game tid only — it is 83% of one core (MEASURED), so the hint lands where the bottleneck is.

Hysteresis loop (game thread, driven by 10 s poll + status-listener fast path):
- Fast down: `status ≥ SEVERE` **or** `headroom ≥ 0.85` → derate one step immediately
  (steps: drop display fps → scale 0.75 → scale 0.66 → scale 0.5 → fps_cap 30→24→20*).
- Slow up: `headroom < 0.5` **and** `status ≤ LIGHT` for **6 consecutive polls** (60 s) → one step up, stop at ceiling.
- Poll `AThermal_getThermalHeadroom(0)` every 10 s from the game thread (doc limit: faster → NaN;
  Unity/AGDK poll 10–12 s — VERIFIED in docs above); status listener only arms an early poll.
- Log every step as `[ADPF] mode=.. headroom=.. status=.. cap=.. scale=..` (logcat-greppable for the orchestrator).

*24/20 fps caps need the T2 parser extension; until then the bottom step is 30 fps + scale 0.5.

### 3.5 Manifest / Java / res (exact files)

- EDIT `android/app/src/main/AndroidManifest.xml`: `<application android:appCategory="game" …>` +
  `<meta-data android:name="android.game_mode_config" android:resource="@xml/game_mode_config" />`.
- NEW `android/app/src/main/res/xml/game_mode_config.xml`:
  `supportsBatteryGameMode=true supportsPerformanceGameMode=true` (keep `allowGameDownscaling`,
  `allowGameFpsOverride`, `allowGameAngleDriver` **absent** = default true; we self-optimize per-mode so the
  framework stands down for those modes, while STANDARD keeps OEM interventions available).
- EDIT `GameActivity.java`: `onResume` → `getGameMode()` (SDK ≥31 guard) → `nativeAdpfGameMode(mode)`;
  loading→gameplay `setGameState()` (SDK ≥33 guard); diagnostics runnable every 10 s:
  `BatteryManager.getIntProperty(CAPACITY)` + sticky `EXTRA_TEMPERATURE`/10 → `TextView` overlay + logcat.
  No new permissions.

## 4. Ordered implementation tasks (small, file-disjoint)

| ID | Owner files (exclusive) | Work | Depends | Acceptance | Size / risk |
|---|---|---|---|---|---|
| T1 | NEW `host/src/platform/adpf.{hpp,cpp}`, `host/CMakeLists.txt` (+2 lines, android-only sources), NEW `host/src/platform/tests/test_adpf.cpp` + ctest entry | Controller (profiles, hysteresis, derate) as pure logic + `dlsym`-guarded NDK glue; fake clock/sensor unit tests (Linux `ctest`, no device) | — | `ctest -R adpf` green; API<33 path no-ops covered | S / low |
| T2 | `host/src/native/silentpatch.cpp` (`configured_frame_limit` only) | Accept integer caps (`frame_limit=20/24/30/60/uncapped`) + `min(fps, adpf::effective_fps_cap())` | T1 | Linux ctest of parser; device: `[SP] frame limiter` line shows derated cap | XS / low (setting read per-frame already) |
| T3 | `host/src/gfx/renderer_gles.cpp` (`window_surface` + present wrapper), `host/src/platform/{android_bridge.h,android_jni.cpp}` | `begin/end_frame` reporting, `setFrameRate` after surface create, 3 JNI entries | T1 | Device: `setFrameRate` return logged; `[ADPF] report ok` in logcat; 0 GL errors | S / medium (hot path: 2 clock reads + 1 NDK call/frame) |
| T4 | `android/.../GameActivity.java`, `AndroidManifest.xml`, NEW `res/xml/game_mode_config.xml` | GameMode query/setGameState (SDK-guarded), battery/temp overlay, manifest entries | — (parallel w/ T1–T3) | `dumpsys game` shows package `game`, modes available; overlay shows values | S / low |
| T5 | T3+T4 integration + docs | Hysteresis tuning run (see §5), `[ADPF]` log contract, `docs/selfdiag.md` 5-line addendum | T2–T4 | 30-min soak: no `status≥SEVERE` runaway, steps logged both directions | M / medium (tuning, not code) |

Build isolation: new dir `/tmp/opencode/modern/13/` for any compile checks; never touch
`build/android-arm64`, `build/linux-dev` (BRIEF rule).

## 5. Measurements for the orchestrator (phone owner; do NOT run from this agent)

Pre-flight (1 min, game NOT running — record baselines):
```
adb shell dumpsys thermalservice              # expect: IsStatusOverride:false, Thermal Status:0; record all mValue/mName
adb shell dumpsys battery                      # record level/scale/temperature(tenths °C)
adb shell dumpsys game | grep -E "package|mode|downscale|fps|angle"   # after T4: package listed, modes [standard,performance,battery]
adb shell cmd game list-modes org.macandreas.android
```
Per-profile runs (each: install, `cmd game mode <standard|performance|battery> org.macandreas.android`,
force-stop, 10-min gameplay same route, logcat `adb logcat -s MacAndreas:V | grep -E "ADPF|SP frame limiter|GLES.*fps"`):
```
adb shell cmd game mode performance org.macandreas.android   # repeat with battery, standard
adb shell dumpsys thermalservice   # post-run status + peak zone temps
adb shell device_config get game_overlay org.macandreas.android  # expect null (self-optimized, no OEM override)
```
Perfetto (power+thermal, 60 s per profile, game running; config from perfetto.dev power template):
```
# /tmp/opencode/modern/13/power_thermal.pbtxt: buffers{size_kb:63488 fill_policy:RING_BUFFER}
# data_sources: android.power{battery_poll_ms:1000, BATTERY_COUNTER_{CAPACITY_PERCENT,CHARGE,CURRENT}, collect_power_rails:true}
#               linux.sys_stats{cpufreq_period_ms:500}
#               linux.ftrace{ftrace_events:"power/cpu_frequency","power/cpu_idle","power/suspend_resume","thermal/thermal_temperature","thermal/cdev_update"; atrace_categories:"power"}
adb push power_thermal.pbtxt /data/local/tmp/ && adb shell "perfetto -c /data/local/tmp/power_thermal.pbtxt --txt -o /data/local/tmp/e_$MODE.perfetto-trace --duration 60s" &
# then: trace_processor SQL: batt.current_ua mean per profile; thermal_temperature max slope; cpu_frequency residency ≥1.5GHz %
```
Frame-rate proof: `adb shell dumpsys display | grep -i "mActiveMode\|fps"` before/after `setFrameRate` to confirm
the display actually switched; `[GLES] N fps` line for delivered fps. Success = Battery profile shows lower
`batt.current_ua` magnitude + `Thermal Status` stays 0 with same delivered 30 fps; Performance shows fewer
p95 frame-time outliers at identical pixels.

## 6. Verdict (5 lines)

1. All five ADPF pieces are viable now on minSdk 30 / device API 35: hint session (33), thermal (30/31/35),
   Game Mode (31–34), `setFrameRate` (30/31), BatteryManager (no permission) — headers verified in NDK 29.
2. Start with the game-thread-only hint session + 10 s headroom poll + hysteresis derate; it fits the measured
   CPU-bound single-thread bottleneck with ~15 lines at 4 call sites in two new files.
3. Ship three real profiles (Battery 30 Hz/0.66×, Balanced 1.0×, Performance steady-30) and keep 60 fps Maximum
   Performance experimental-gated until a long session validates sim timing.
4. Thermal protection is structural (derate-only, ceiling-capped, no mask/skip path), never a flag — safe by construction.
5. Biggest risk is not API availability but tuning (thresholds/hysteresis on one vivo panel) — the §5 soak +
   perfetto battery-current comparison is the acceptance gate, not code review.

---
Skipped / not verified: on-device `dumpsys`/`cmd game`/perfetto outputs (no adb per BRIEF — commands specified for
orchestrator); `GAME_MODE_CUSTOM` runtime behavior on V2244 (docs say targetSdk 34 maps it to STANDARD — INFERRED);
render-scale fps/thermal gains (INFERRED, CPU-bound game may gain little — needs §5 A/B); exact `--set` last-wins
precedence (one log line check in §5). Risk the owner must know: declaring mode support disables OEM interventions
for those modes — intended, but STANDARD-mode users keep OEM behavior, so test all three modes.
