# NN-03: XHYN-IV-recomp audit — graphics/performance tech, what is real, and what maps to MacAndreas

Source: `https://github.com/XHYN-PH/XHYN-IV-recomp`, cloned 2026-12-05 into `/tmp/opencode/modern/03/repo`
(pinned Test12 release commit `025986d`). All paths below are relative to that clone unless stated.
Labels: VERIFIED-IN-CODE = read the implementation; INFERRED = reasonable reading, flagged; MENU-ONLY = appears in UI but no backend.

## 1. Current state (theirs) — technology by technology

### 1.1 Vulkan backend — IMPLEMENTED (their only Android renderer)
- The game (GTA IV, Xbox 360 PPC) is statically recompiled; rendering goes through the
  `gta4-native` Vulkan plugin: `glue/rexglue-sdk-main/src/graphics/gta4_native/graphics_system.{h,cpp}`
  (~30k-line .cpp) on top of `glue/rexglue-sdk-main/src/graphics/vulkan/` (command processor,
  `pipeline_cache.cpp`, `render_target_cache.cpp`). VERIFIED-IN-CODE.
- `gta4_app.cpp:701-703`: if no graphics config, `gpu_plugin` defaults to `"gta4-native"`.
  Desktop also has D3D12/Metal plugins; Android uses Vulkan only. VERIFIED-IN-CODE.
- Device floor is real, not a README wish: `os/android/native/DRIVERS.md:15-22` — Vulkan 1.2,
  `shaderInt64`, `sampleRateShading`, `independentBlend`, `bufferDeviceAddress`,
  `runtimeDescriptorArray`, `dynamicRendering`; loader probe rejects devices before use. VERIFIED-IN-CODE.

### 1.2 Upscalers
| Name | Verdict | Evidence |
|---|---|---|
| FSR 1 (spatial EASU/RCAS/CAS) | IMPLEMENTED on Android | Presenter embeds the FSR1 shaders and compiles them in unconditionally: `glue/rexglue-sdk-main/src/ui/CMakeLists.txt:133` sets `REX_HAS_FIDELITYFX_FSR1=1`; `src/ui/vulkan/vulkan_presenter.cpp:166-177` includes `guest_output_ffx_fsr_easu/rcas/cas_*` SPIR-V; use sites `:2199,:2543,:3311,:3376`. Android launcher offers `native`/`fsr1` (`MobileSettingsUi.java:22`), extent selection in `gta4_native_hooks.cpp:2908-2915` (`SelectFsr1RenderExtent`, HDR-unsupported and 640x360-floor fallbacks `:2947-2952`), status reported via `gta4_effective_upscaling`. VERIFIED-IN-CODE |
| FSR 3.1 (temporal + frame gen) | Desktop-only; Android STUB (menu entries compiled out) | `LibertyRecomp/CMakeLists.txt:305-311`: `upscaler_{xess,fsr3,dlss}.cpp` built only on Windows (D3D12). Native Vulkan path `temporal/fsr_vulkan.cpp` (749 lines) + `vulkan_frame_generation.cpp` (448 lines) is guarded by `REX_HAS_FIDELITYFX_VULKAN` (`fsr_vulkan.cpp:17-24`, else `FsrSupportsDevice` always rejects at `:30`). That flag comes only from the `rexglue_fidelityfx_vulkan` CMake target (`cmake/rexglue_fidelityfx.cmake:196`), and frontend choices exist only under `#if defined(LIBERTY_HAS_FSR3)` (`gta4_frontend_hooks.cpp:343-353`), which is set only when that target (or DLSS SDK) exists (`tools/vulkan/VulkanShaderArchive.cmake:93-106`). The submodule dirs `tools/DLSS/`, `tools/FidelityFX-SDK/`, `tools/fsr1/` are empty placeholders in a fresh clone. Launcher states it outright: `CompatibilityPage.java:40`: "Temporal upscaling / frame generation: unavailable in this build." VERIFIED-IN-CODE |
| DLSS (SR + FG) | Same as FSR3: desktop-only, needs NVIDIA NGX SDK | `upscaler_dlss.h` (Windows/RTX only), `temporal/dlss_sdk.h` guarded by `REX_HAS_DLSS_NGX` (from `cmake/rexglue_dlss.cmake:20`); `gta4_app.cpp:704-722` forces `gta4_native_frame_generation=off` unless upscaler is fsr3/dlss, and forces vsync when FG is on. VERIFIED-IN-CODE |
| XeSS | Desktop D3D12 only ("Windows/Linux Vulkan: Requires XeSS 2.0+ SDK (not yet implemented)", `upscaler_xess.h:1-13`). MENU/naming only outside Windows. VERIFIED-IN-CODE |
| MetalFX upscaling + FG | macOS (`gta4-metal` backend) only; on other backends the choice is forced back to native (`gta4_app.cpp:738-752`). VERIFIED-IN-CODE |
| SGSR (old Android option) | REMOVED, migrated | `MobileConfig.java:29-41` rewrites saved `sgsr` to `native`; `LibertyActivity.java:824` strips `--gta4_native_upscaler=sgsr` launch args. VERIFIED-IN-CODE |

Bottom line: on Android the only real upscaler is **FSR 1 spatial**. Everything temporal/frame-gen is
real code on desktop, absent from the Android build by construction.

### 1.3 Frame generation — NOT in Android builds (see above)
Desktop Vulkan FG (`vulkan_frame_generation.cpp`, mailbox-sized retained pairs, `kMaximumRetainedPairs=8`)
and MetalFX FG exist; Android has no FG provider, and `gta4_app.cpp:716-722` disables the cvar at startup
when requirements are unmet. MENU-ONLY at best on Android (choice compiled out). VERIFIED-IN-CODE.

### 1.4 Anti-aliasing: MSAA/SSAA/FXAA/SMAA — IMPLEMENTED
- Scene MSAA/SSAA (`msaa4x`, `msaa4x_smaa`, `ssaa2x`…`ssaa16x`, `frontend_hooks.cpp:330-341`) enforced
  through `UsesSceneMsaa`/`UsesSceneSupersampling` guards (`gta4_app.cpp:731-735`, `frontend_hooks.cpp:1627-1641`).
- Post-process FXAA/SMAA: `MobileSettingsUi.java:25-26` (`off`/`fxaa`/`smaa` + SMAA quality low…ultra);
  native `smaa_pipeline.{h,cpp}`, `split_postfx_pass`, `sun_shafts_pass` in `gta4_native/`;
  temporal-AA requests are downgraded to SMAA off-Metal (`gta4_app.cpp:740-745`). VERIFIED-IN-CODE
  (desktop+Android paths share the native renderer; SSAA 8-16x entries are desktop-sensible, not phone-sensible).

### 1.5 Resolution / reflections / shadows / draw distance — IMPLEMENTED
- In-game Advanced Graphics page (see 1.9) exposes resolution, HDR, present mode, frame limit, upscaler,
  FSR quality, AA, frame-gen, texture filtering, anisotropy, shadows, reflections, dither, motion blur.
- Reflections: per-family overrides (`gta4_{mirror,water,environment}_reflection_resolution`,
  `gta4_native_hooks.cpp:2521-2541`) with **half/quarter** divisors (`:2544`), `original`, `1080p`,
  capped full (`:2546-2572`); sample-count override off/2x/4x (`:2574-2586`); capture distance
  near(20m)/40m/extended(60m)/far(80m) (`:2588-2600`). VERIFIED-IN-CODE.
- Shadows: base size 256/512/1024 with a 4096 point-shadow cache (`gta4_app.cpp:148-149` comment),
  distance scale, "shadow guard" keeping 1x minimum (FORK-DIFFERENCES.md). VERIFIED-IN-CODE (cvars + UI).
- VSync/present: `gta4_present_mode` vsync/immediate (+mailbox path), `ApplyPresentationMode`
  (`gta4_app.cpp:590-596` sets `vulkan_prefer_present_mode_fifo` etc.); in-game UI shows requested vs
  active (`gta4_session_present_mode`, `MobileSettingsUi.java:202`). Frame limit via `gta4_frame_limit`.
  VERIFIED-IN-CODE.

### 1.6 Caches (pipeline/shader/prepare-ahead) — IMPLEMENTED
- `VulkanPipelineCache` (`graphics/vulkan/pipeline_cache.cpp`): async creation threads
  (`vulkan_pipeline_creation_threads`, `:53-54`, auto-count `:371-376`), `InitializeShaderStorage`
  persisting to `cache_root/shaders` (`:391-399`), pipeline storage filtering (`:494`), background
  `StorageWriteThread` (`:3625`). VERIFIED-IN-CODE.
- Startup "preparation": bounded prewarm of learned pipelines (`gta4_native_pipeline_prewarm`,
  `gta4_native_startup_prepare_seconds` 0/3/5/10/20, `MobileSettingsUi.java:46,49`;
  status/cancel cvars `graphics_system.cpp:157-158`; progress UI `PreparationUi.java:17` with Skip).
  VERIFIED-IN-CODE.
- Background graphics compiler workers 1–5: `gta4_native_pipeline_workers`
  (`graphics_system.cpp:155`, `.range(1,5)`, restart-required); launcher
  (`MobileSettingsUi.java:45`, `LibertyActivity.java:583` per-driver override 1–5 via TurnipSettingsUi).
  VERIFIED-IN-CODE.

### 1.7 Threading — IMPLEMENTED (multi-threaded frame, unlike ours)
- Recorder/worker split: `render_worker_`, `frame_recorder_` threads (`graphics_system.h:2016-2028,2217`),
  deferred diagnostic worker, texture-capture threads; cvar to record+submit on a second thread
  (`graphics_system.cpp:432`). VERIFIED-IN-CODE.
- Android CPU placement: `android_thread_pinning.cpp` ranks threads by `/proc` CPU time every 2 s and
  pins the busiest N (cvar `gta4_thread_pinning` 0–4) to big cores, never confining audio threads.
  VERIFIED-IN-CODE.
- Power: ADPF performance-hint sessions (Android 13+, frame-work vs budget reporting) + 2 s thermal-headroom
  sampling, `android_power.cpp:1-30`; target = frame budget or `android_perf_hint_target_ms`.
  VERIFIED-IN-CODE.

### 1.8 Driver loading / libadrenotools — IMPLEMENTED
- APK ships `libvulkan.so` proxy (`os/android/native/driver_proxy.cpp`) that interposes the loader and
  delegates to System or a bundled/imported driver via vendored libadrenotools
  (`vendor/libadrenotools` @ `8fae8ce`, + `liblinkernsbypass` @ `aa39789`), documented in
  `os/android/native/PROVENANCE.md:1-20`. VERIFIED-IN-CODE.
- Bundled: Turnip 26.3.0-R6 (Adreno), PanVK Kbase RC3 (Mali/Immortalis, Android 15+), Vauzi v4.3
  (Mesa 27.0.0-devel, Adreno 613/710/720/722), RADV Xclipse 1.6/1.8, plus source-built
  ESMERINGHOY (Mesa `f28352d117`, NDK r29, `drivers/esmeringhoy/source.lock.json` + `build.py` +
  aggregate patch; "has not been run on a phone", README). Admission = GPU-family allowlist, then
  native capability probe; unusable bundles listed with reason; saved bad choices fall back
  (`DRIVERS.md`, `DriverPolicy`/`DriverPackages`/`BundledDrivers.java`). VERIFIED-IN-CODE.

### 1.9 Menus — IMPLEMENTED, two layers
- **Launcher (Java):** categorized settings with one-line explanations, search, Save/Discard
  (`PendingSettings`), restart markers, `Performance` tab grouping (`MobileSettingsUi.java:134`),
  one-tap "Balanced settings" shortcut (`MobileSettingsUi.java:196`: gpu_turbo=false,
  thermal_guard=true, battery-refresh, sustained-where-supported), FPS overlay + fullscreen editor
  (`PerformanceHud`, `OverlayEditorUi`), per-driver worker/cache controls (`TurnipSettingsUi`),
  session/diagnostics/benchmark history (`SessionRecorder/History`), log-share ZIPs. VERIFIED-IN-CODE.
- **In-game pause menu injection (native):** patches the Xbox 360 guest's own menu descriptor tables at
  hardcoded addresses (`kScreenDescriptorsAddress=0x831DAE28`, display-options ptr/count
  `0x831DAEF8…`, `frontend_hooks.cpp:44-80`), adds an "Advanced Graphics" page without exceeding the
  retail 20-row list widget (`frontend_menu_policy.h: kRetailListSlotCapacity=20`), intercepts
  option-adjust at return address `0x8225903C`, binds rows to `rex` cvars with restart-required flags,
  and skips choices the build lacks via `ChoiceAvailable`+`TemporalCapabilities`
  (`frontend_hooks.cpp:1604-1700`). Controller-navigable. VERIFIED-IN-CODE.

### 1.10 Presets — a shortcut, not a render preset system
- "Balanced" = the launcher shortcut button above (a fixed bundle of existing toggles), plus FSR
  quality presets (render scales 0.77/0.67/0.58/0.50/0.33, `LibertyRecomp/gpu/upscaler.cpp:46-55`;
  Android FSR1 extent mapping in `SelectFsr1RenderExtent`). No auto-quality / dynamic-resolution
  system exists. VERIFIED-IN-CODE. (Note: `LibertyRecomp/gpu/upscaler*.cpp` FSR1-context code is the
  *desktop* `LibertyRecomp` app path; Android FSR1 runs in the rexglue presenter — same algorithm,
  different call site. INFERRED from the two `IsAvailable`/presenter wirings.)

### 1.11 Benchmark — IMPLEMENTED
- `gta4_native_benchmark_trigger`: increment → 90 s run (30 s warm-up + 60 s measured) writing CSV +
  status file (`graphics_system.cpp:571-573,7485-7497`); `NativeBenchmarkConditions`
  (`native_benchmark_conditions.h:15-64`) snapshots frame_limit/resolution/upscaler/effective-upscaling/
  present/draw-distance/thermal/turbo/mods (+ opt-in watchlist) and flags `conditions.mixed` if any
  change mid-run. Launcher side: `SessionRecorder` (records upscaler/resolution/shadow/draw-distance/
  cache/thermal), `SessionHistory`, `PerformanceSampler`, `PerformanceHud`. VERIFIED-IN-CODE.

### 1.12 Thermal/heat management — IMPLEMENTED (several cooperating pieces)
- `android_thermal_guard` (default off): `ThermalDrawDistance` lowers draw distance to ≥0.5x/0.7x under
  pressure, restores after 10 s cool hold; manual edits cancel the override (`android_power_policy.h:25-48`).
  Hot/cool defaults 78/68 °C GPU without thermal HAL (`gta4_app.cpp:819-833`). VERIFIED-IN-CODE.
- `android_gpu_turbo` (default off): KGSL power-control ioctl on `/dev/kgsl-3d0`, re-applied when
  pressure changes, auto-backed-off under pressure (`gta4_app.cpp:834-848,856-870`). Adreno-only,
  fails safe (`refused`). VERIFIED-IN-CODE.
- 5 s thermal log thread (GPU level/clocks/busy/temp, CPU limits, yield counts, `gta4_app.cpp:854-883`);
  `ThermalStatus.java` renders guard/turbo/draw-scale state ("samples describe protection state and
  requests, not achieved GPU clocks"). VERIFIED-IN-CODE.
- Sustained-performance-mode request where supported (`ui_sustained`, `MobileSettingsUi.java:110,126`).
  VERIFIED-IN-CODE.

### 1.13 License — VERIFIED
- Own code: **GNU GPL v3** (`COPYING`). INFERRED to cover XHYN's launcher + glue changes; upstream
  ReXGlue SDK files carry BSD-3 (`glue/rexglue-sdk-main/LICENSE`).
- Vendored/third-party (keep their own licenses): libadrenotools **BSD-2**, liblinkernsbypass (see
  PROVENANCE.md); Mesa/Turnip/PanVK/RADV/ESMERINGHOY **MIT** (package notices under
  `assets/drivers/licenses/{panvk,radv18,turnip-v43}`, `TOUCH-NOTICE.txt` for Mali-fork artwork);
  SDL **zlib**, ImGui **MIT**, concurrentqueue, ddspp, stb, GameNetworkingSockets etc. (thirdparty/);
  FSR 1.x shader code **MIT (GPUOpen)** — but the `tools/fsr1`, `tools/DLSS`, `tools/FidelityFX-SDK`
  submodule checkouts are absent from this clone (empty dirs; network fetch needed for desktop builds).
- NOT freely reusable: XeSS SDK **Intel proprietary binary license** (`tools/xess/LICENSE.txt`:
  no reverse engineering/modification); DLSS SDK **NVIDIA proprietary**; MetalFX **Apple proprietary**
  (macOS only); Xbox 360 game files + Title Update (user-supplied, as with our game files).

## 2. Feasibility verdicts for MacAndreas (GTA SA, D3D9-on-`Renderer`, GLES-on-ANGLE, vivo V2244)

Facts from BRIEF.md: all GL work on the single game thread (~14.9 fps, game thread 83% of a core,
CPU-bound), zero glitches already via bundled ANGLE, D3D9 emulated in `host/src/gfx/d3d9.cpp` over
`host/src/gfx/renderer.hpp` (`renderer_metal.mm` source of truth, `renderer_gles.cpp` on Android;
note: `renderer.hpp:155-157` comment names a `renderer_android.cpp` that does not exist — stale comment).
(No Fold5 hardware; nothing below is validated on it.)

| # | Technology | Verdict for us |
|---|---|---|
| 1 | FSR 1 spatial upscale | **Viable after prerequisite**: no temporal data needed. Port EASU/RCAS (MIT) as a final-blit pass in `renderer_gles.cpp` behind `stretch()`/`present()`, driven by a `mods/settings.yaml` scale. Needs render-at-lower-res plumbing first (viewport/render-target scale in `d3d9.cpp`). |
| 2 | FSR 3 / DLSS / XeSS / FG | **Not viable**: need motion vectors + async compute + vendor SDKs; RenderWare fixed-function pipeline has no velocity buffers; proprietary SDKs can't ship on Android. Skip entirely. |
| 3 | Vulkan backend | **Not viable / not needed**: our stack is D3D9→GLES-on-ANGLE by design; ANGLE already fixed the Adreno glitches. Do not chase. |
| 4 | Custom driver loading (libadrenotools) | **Not viable / must not**: we bundle ANGLE, not drivers; impersonating `libvulkan.so` fights the ANGLE story and risks Play/SELinux trouble. Skip. |
| 5 | Pipeline/shader caches + prewarm + 1–5 workers | **Viable**: ANGLE program-link/binary-cache warmup at startup with a seconds-budget + cancel; 1–2 background "prepare" workers compiling known shader keys. GLES program binaries via `GL_PROGRAM_BINARY_OES` where ANGLE offers them. |
| 6 | Thread pinning / big-core bias | **Viable after measurement**: their 6-thread model ≠ ours (single game thread). Only knob that transfers: pin the game thread + SurfaceFlinger-adjacent work off little cores via `sched_setaffinity` in Knox-friendly way — measure first, tiny gain expected while CPU-bound in recompiled code. |
| 7 | ADPF perf-hint + thermal guard + GPU turbo | **Partially viable**: ADPF session + thermal-headroom sampling + draw-distance backoff ports cleanly (`android_power_policy.h` is header-only logic). KGSL turbo ioctl is Adreno-only, fails safe, SELinux-sensitive — treat as experimental, default off, never on V2244 without orchestrator A/B. |
| 8 | Benchmark harness | **Viable now**: copy the pattern — trigger cvar → fixed warmup+measured window → frame-time CSV + conditions snapshot (settings hash) + mixed-flag. Small, high value for our CPU-bound work. |
| 9 | Presets ("Balanced") | **Viable now**: a settings.yaml bundle (turbo-off/guard-on/frame-limit/draw-distance), not engine work. |
| 10 | Launcher menus | **Adapt, don't port**: categories + explanations + Save/Discard + restart markers map to `GameActivity` + `mods/settings.yaml`; overlay editor/FPS HUD map to our probe HUD. Java code itself is not reusable (different app). |
| 11 | In-game menu integration for GTA SA `CMenuManager` | **Viable with adaptation** (see §3.4). Their guest-table-patching is needed because they can't recompile the menu; we statically recompile the whole game, so hooking is easier — but their capability-gating + restart-required + choice-filtering discipline is worth copying. |

## 3. Proposed architecture (adapted to THIS codebase)

### 3.1 FSR-1-style spatial upscale (post-prerequisite)
- `host/src/gfx/d3d9.cpp`: add render-scale factor (0.5/0.58/0.67) applied to backbuffer size negotiation;
  game keeps rendering at output size until this lands.
- `host/src/gfx/renderer.hpp` + `renderer_gles.cpp` (+ `renderer_metal.mm` to keep source-of-truth parity):
  add `upscale_blit(src, dst_rect, sharpness)` implementing CAS+EASU/RCAS-equivalent from the MIT
  FidelityFX FSR1 GLSL (single fragment pass; no compute needed on GLES 3.0). `d3d9.cpp` calls it in
  `present()` when scale < 1, else current `stretch()` path.
- `manifest`/`mods/settings.yaml`: `render_scale`, `fsr1_quality`, `fsr1_sharpness` (mirror their cvar
  names minus the `gta4_` prefix); Android `GameActivity.CLASSIC_DEFAULTS` default `render_scale=1.0`
  (off until measured).

### 3.2 Caches + preparation workers
- `renderer_gles.cpp`: program-binary cache keyed by (FF key + shader-model key + ANGLE version) under
  app cache dir; prewarm pass at startup bounded by `startup_prepare_seconds` (default 3, 0 = skip),
  cancellable, no minimum display time (copy `PreparationUi` behavior in our launcher dialog).
- `host/src/gfx/ff.cpp` / `sm.cpp`: enumerate the static key space so prewarm doesn't need a trace file.
- 1 background worker (`std::thread`, GL context sharing or deferred link on game thread — ANGLE
  constraint; spike-test first), count configurable 1–2 on phones (their 1–5 range is desktop-shaped).

### 3.3 Benchmark + thermal (small, independent)
- `host/src/native/`: `benchmark.cpp`: trigger → 30 s warmup + 60 s capture → CSV + conditions line
  (frame_limit, resolution, render_scale, draw distance, ANGLE version, thermal state) + `mixed` flag.
  Reuse their `NativeBenchmarkConditions` observer shape (registry callbacks, sampled per frame).
- Thermal: port `ThermalDrawDistance` + `ThermalRecoveryHold` + `ClassifyThermals` into a new
  `host/src/native/thermal_guard.cpp` reading Android Thermal HAL headroom (API 29+) else estimated
  skin temp; action = reduce SA draw distance / car density via existing manifest patches, restore on
  cool-hold. Default OFF; ADPF hint session default ON (API 33+) — both behind settings.yaml.

### 3.4 Menu integration technique applicable to SA's `CMenuManager`
Their constraint (can't recompile the pause menu, so patch guest descriptor tables at fixed addresses
within a 20-row widget limit) does not apply to us — SA's menu code IS recompiled, so:
- Preferred: add settings rows natively where `CMenuManager` builds its option lists (game-side patch in
  `tools/recomp/sa-recomp` output or a manifest patch), each row bound 1:1 to a `settings.yaml` key with
  `restart_required` metadata — copying their `Setting{restart_required, ChoiceAvailable}` discipline
  (`frontend_hooks.cpp:1604-1700` pattern: filter choices by capability, refuse+log otherwise).
- What transfers directly: (a) show requested-vs-active where they can differ (their present-mode row);
  ours: render_scale active only after restart; (b) in-game rows only for live-appliable settings, the
  rest in the Android launcher with Save/Discard (their `PendingSettings`); (c) keep SA menu row budget
  in mind (their 20-row lesson: paginate, don't cram).
- Do NOT copy: hardcoded guest-address patching — unnecessary and brittle here.

## 4. Ordered tasks (small, file-disjoint)

| # | Task | Files (owner) | Deps | Acceptance | Risk / Size |
|---|---|---|---|---|---|
| 1 | Benchmark harness: trigger + 30/60 s CSV + conditions+`mixed` | `host/src/native/benchmark.{cpp,hpp}` (new), ctest | none | `ctest` run prints CSV with schema v1 + conditions line on Linux dev build | Low / S |
| 2 | Launcher settings plumbing: `render_scale`, `startup_prepare_seconds`, `thermal_guard`, `perf_hint` in `mods/settings.yaml` + `GameActivity` defaults | `manifest/*.yaml`, `GameActivity.java` (no engine) | none | Settings round-trip; off-by-default on V2244 | Low / S |
| 3 | Render-scale negotiation in D3D9 layer (renders small, presents big via existing `stretch`) | `host/src/gfx/d3d9.cpp` | 2 | Linux ctest: backbuffer at 0.67x, present OK; visual check on dev | Med / M (touches hot path) |
| 4 | FSR1 CAS/EASU fragment pass in GLES (+ Metal parity) | `renderer_gles.cpp`, `renderer_metal.mm`, `renderer.hpp` | 3 | Side-by-side vs bilinear; V2244 A/B fps via orchestrator | Med / M |
| 5 | Program-binary cache + bounded prewarm + cancel | `renderer_gles.cpp`, `ff.cpp`, `sm.cpp` | 2 | 2nd cold start faster to first frame; `0`=skip works | Med / M |
| 6 | Thermal guard (port policy headers) + ADPF hints | `host/src/native/thermal_guard.cpp` (new) | 2 | Guard lowers/restores draw distance on forced-hotcape; log line format fixed | Low / S (guard off by default) |
| 7 | SA menu rows for live settings + launcher for the rest | recomp game menu code + `GameActivity` | 2 | Row count unchanged when capability absent (their `ChoiceAvailable` rule) | Low / S |
| 8 | KGSL turbo experiment (Adreno, default off) | `thermal_guard.cpp` only | 6 + orchestrator A/B | Refused-safe on V2244; never default-on | High (SELinux/device-specific) / XS |

## 5. Measurements for the orchestrator (vivo V2244 only — no Fold5 claims)
1. Baseline before task 3/4: `render_scale=1.0` gameplay fps + p50 frame ms (probe off), to compare
   0.67/0.50 render scales (GPU-bound test — expect SMALL gain: we are CPU-bound per BRIEF).
2. Per-program link time distribution at startup (to size `startup_prepare_seconds`; confirm 3 s default sane).
3. `GL_PROGRAM_BINARY_OES` availability through our ANGLE build (determines task 5 design: binary cache vs re-link only).
4. Thermal: skin-temp/headroom availability on V2244 (Thermal HAL present? `/sys/class/thermal` zones readable from app?); KGSL `/dev/kgsl-3d0` ioctl from app context = refused? (do not ship if refused).
5. Post-4 A/B: fps at 720p native vs 0.67x+FSR1-CAS in the same scene, same conditions file.

## 6. Verdict (5 lines)
1. Real on Android: Vulkan renderer, FSR 1 spatial, FXAA/SMAA, MSAA/SSAA, reflections/shadows/draw-distance,
   pipeline+shader disk caches, 1–5 prepare workers, driver proxy+libadrenotools, pause-menu injection,
   benchmark harness, thermal guard + KGSL turbo — all VERIFIED-IN-CODE.
2. Not on Android by construction: FSR3/DLSS/XeSS temporal, any frame generation (desktop/macOS code exists
   but compiles out; launcher says so explicitly).
3. For SA the temporal/FG/Vulkan/driver work is correctly un-reusable; the portable wins are FSR1-spatial,
   cache+prewarm, benchmark harness, and the thermal-policy headers.
4. Menu lesson to copy is process, not code: capability-gated choices, requested-vs-active display,
   restart-required flags — and for SA, hook `CMenuManager` natively instead of patching guest tables.
5. Biggest risk is chasing GPU features while CPU-bound: land benchmark (task 1) first, then let V2244
   numbers gate every later task; keep KGSL turbo off by default.

---
*Ponytail-ultra notes: skipped — full audit of desktop D3D12/Metal paths, audio/input/mod-manager/launcher-touch code, and validating ESMERINGHOY/PanVK/RADV binaries (no hardware, no need: we ship ANGLE, not drivers). Risk the user must know: all verdicts are static-code audit, zero on-device validation; "implemented" ≠ "fast on V2244" — every perf claim needs the §5 measurements.*
