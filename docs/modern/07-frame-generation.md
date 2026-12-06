# 07 — Frame generation / frame interpolation audit

NN=07. Ponytail ultra: the recommendation below is to build *almost nothing*
now — the evidence says FG would hurt at the current base frame rate, and three
prerequisite agents must land first.

## 1. Current state (with evidence)

- Game is CPU-bound at ~20–25 fps gameplay on the V2244 (probe off), 30 fps
  engine limiter (`silentpatch.frame_limit=30`,
  `android/.../GameActivity.java:79`, `mods/settings.yaml:85-91`). Game thread
  `sa-game` ~83% of one core; all GL work runs on the single game thread —
  "no render thread" (BRIEF §10). VERIFIED-IN-CODE / MEASURED.
- Present path today: `dev_present` → `Renderer::present(bb)`
  (`host/src/gfx/d3d9.cpp:1631-1639`) → GLES `show()` blit + `eglSwapBuffers`
  with `eglSwapInterval(display_, 1)` (`host/src/gfx/renderer_gles.cpp:1785,
  1812-1856`). There is no VkSwapchainKHR anywhere in the APK path; the GLES
  backend runs on ANGLE (GLES-over-Vulkan) and the app never sees a VkQueue.
  VERIFIED-IN-CODE.
- Why not Vulkan first: shaders are generated at runtime from D3D9 state and
  "Vulkan would need shaderc (glslang + SPIRV-Tools) inside the APK"
  (`renderer_gles.cpp:4-8`). A native Vulkan backend does not exist yet —
  owner is agent 02. VERIFIED-IN-CODE.
- HUD is drawn by the game itself into the same D3D9 backbuffer (HUD parts are
  pixels in the frame, cf. `tools/route/m8_widescreen.py:22`, `PROGRESS.md:149`).
  There is no separate UI surface and no HUD-less scene buffer. INFERRED (needs
  agent 06/10 to confirm exact draw ordering).
- No velocity/motion-vector buffer exists anywhere in the host: RenderWare emits
  fixed-function + SM2/3 draws through `ff.cpp`/`sm*.cpp` with no velocity
  target. Owner is agent 06. VERIFIED-IN-CODE (grep: no `velocity`/motion-vector
  target in `host/src/gfx`).

### What fsr3-android actually is (external evidence)

- `Snowapril/fsr3-android`: "Android (Vulkan) port of the AMD FidelityFX FSR 3.1
  SDK — upscaling + frame generation on arm64" (repo About). Upstream is
  FidelityFX-SDK v1.1.4, MIT-licensed (upstream `LICENSE.txt`; port notes
  `IMPLEMENTATION.md` §12 "All modifications here are provided under the same
  terms"). License: MIT. VERIFIED (fetched 2026-12-05).
- **FG path does NOT really run on Android today.** Per its own
  `IMPLEMENTATION.md` §11 / `TODO.md` P0: "Frame generation end-to-end —
  ❌ untested — needs a physical device"; the emulator's gfxstream driver
  exposes only 2 queues and the FI swapchain needs 4 distinct ones; FP16 path
  also unexercised (`fp16Supported = 0` on emulator). What compiles and runs is
  context creation + upscaler passes + present; FG falls back to
  `FFX_FSR3_ENABLE_UPSCALING_ONLY` when `QueueSet::fgCapable` is false
  (`IMPLEMENTATION.md` §8). Status: **Compiled, NOT Validated-on-hardware
  (not even by its own author)**. VERIFIED (upstream doc quotes).
- Queue requirement (upstream
  `frame-interpolation-swap-chain.md`, "Context creation"): the Vulkan FI
  swapchain takes **four queue roles — game, async-compute, present,
  image-acquire** — each a `VkQueue + family + optional submit callback`.
  Async execution is optional for quality bring-up ("Start off with Async
  disabled", FSR3 integration notes); sync execution on the game queue is the
  documented fallback. The port's test app additionally hard-requires 4
  *distinct* `VkQueue` handles and disables async workloads entirely
  (`TODO.md` P2: `FFX_FSR3_ENABLE_ASYNC_WORKLOAD_SUPPORT` "currently always
  disabled"). VERIFIED.
- Adreno 619 / 740 queue families: **UNVERIFIED** — vulkan.gpuinfo.org pages are
  JS-gated and could not be read from here. What is known without hardware:
  Qualcomm drivers historically expose a single graphics+compute+transfer
  family (sometimes + a compute-only family); present is supported on the
  graphics family. Whether 4 distinct `VkQueue` handles with the right
  capabilities exist on Adreno 619/740 must be measured on-device (see §5).
  Do NOT assume a dedicated async-compute family exists on tile-based mobile
  GPUs; the FI swapchain works synchronously without one, at a performance
  cost. INFERRED + explicitly unverified.
- FSR3 operating envelope (AMD, `gpuopen.com/amd-fsr-framegeneration`,
  "Minimum frame rate"): FG "runs best when interpolating from a minimum of
  **60 fps** pre-interpolation… going below 60 fps is not recommended…
  **Sub-30 fps pre-interpolation should be absolutely avoided**." Nixxes
  guidance concurs (~60 fps minimum before FG). Our measured base is 20–25
  fps — squarely in the red zone. VERIFIED (vendor docs).
- FSR3 inputs it would need from us (FSR 3.1.4 upscaler integration
  guidelines): per-frame **color + depth + motion vectors** (current-frame,
  pixel→previous position), optional reactive / transparency-composition masks
  and 1×1 exposure. None of depth-as-texture, MVs, or masks currently exit the
  D3D9 emulation as interpolator-ready buffers. VERIFIED (vendor docs + local
  code).
- Memory (upstream table, RX 9070 XTX DX12): 1080p FG swapchain ≈ **42 MB**
  (51 MB with internal UI double-buffering); 720p-class output scales down
  from there. Against 7.6 GB shared memory this is affordable. VERIFIED
  (vendor docs); mobile-Adreno figure still needs measuring (§5).

## 2. Feasibility verdict per option

| Option | Verdict | Why |
|---|---|---|
| A. FSR 3.1 full FG (fsr3-android FI swapchain) | **Not viable now; viable only after 02 + 06 + 10 AND base fps ≥ ~60** | Hard-blocked on native Vulkan backend (02): FG needs Vk compute queues + VkSwapchainKHR replacement, impossible behind the EGL/ANGLE wall. Then needs MV+depth buffers (06) and frame pacing (10). Even unblocked, at 20–25 fps base AMD says don't (sub-30 avoid): latency = base frame time + interp + 1 present, artifacts maximal. FG also adds 2 CPU threads + busy-wait pacer tuned for Windows/DWM — the port stubs the DWM refresh query and flags SurfaceFlinger pacing as P1 work (`TODO.md`). |
| B. FSR 3.1 optical-flow-only FG (no app MVs) | **Not viable on Adreno 619** | Optical flow replaces the MV input but is the most expensive stage (block-match + refine at render res). On a phone GPU already feeding a CPU-bound 20 fps game, spending milliseconds of GPU + shared-memory bandwidth to hallucinate vectors for a HUD-heavy 30-year-old rasterizer is the worst trade in this table. Revisit never; prefer A once MVs exist. INFERRED. |
| C. Simpler motion-vector interpolation (custom warp) | **Viable after 06, as the sane fallback** | Once agent 06 delivers any MV/depth source, a half-res single-pass warp (dilate + reproject, no optical flow, no swapchain replacement, HUD masked or excluded) is ~10× less code than FSR3-FG integration and runs synchronously on the existing queue. Quality ceiling is lower (no occlusion/disocclusion handling like FSR3's reconstruct-previous-depth), but failure modes are predictable and debuggable. |
| D. Image-only interpolation (no MVs: blend / camera-warp / timewarp-style) | **Viable now, tiny, but quality-capped — build the probe, not the product** | Needs no backend change: in `show()`-adjacent code, keep last presented frame; options: (d1) 2-tap blend (ghosting, 1-frame latency), (d2) fullscreen warp by last-frame camera delta (fixes camera pans = the common SA case, breaks on character/object motion; needs camera delta from existing `camera::apply_pins` hooks in `d3d9.cpp`), (d3) frame-rate doubling by repeated present (zero latency benefit, only vsync smoothing). None raises *simulation* rate. Recommend d2 as a ≤200-line experiment behind a flag to quantify ghosting on SA content — and to *prove* FG-skepticism with data. |
| E. Mobile-native research (Mob-FGSR-style splat MV+depth joint FG+SR) | **Not viable for this program** | Interesting paper (Yang et al., SIGGRAPH 2024: splat-based motion estimation from MVs+depth, designed for tile-based mobile) but it is a research prototype, not a drop-in library, and still needs exactly the inputs we lack (06). Cite as direction, do not adopt. |

### Cross-cutting evaluations (all options)

- **Required backend:** A/B need native Vulkan (02). C needs 02 for performance
  but could prototype in GLES. D works on today's GLES-on-ANGLE path.
- **Swapchain/present integration:** A replaces the swapchain (acquire/present
  hooks, 2 presents per real frame, own pacing threads) — maximum collision
  surface with `dev_present` (single game thread!), `eglSwapInterval(1)`,
  Activity teardown (`release_window_surface`). C/D keep `present()` untouched
  and compose *before* `show()` — strictly smaller blast radius.
- **Frame pacing (real vs generated):** FSR3-FG paces by busy-wait to equalize
  display time of unequal-cost frames; on Android it fights SurfaceFlinger/
  Choreographer (port's own P1 item). With a 30 fps limiter + 60/90/120 Hz
  panel, a generated frame shown for unequal intervals reads as judder, not
  smoothness. Owner: agent 10. D2/D3 inherit the existing vsync behavior, no
  new pacer.
- **HUD composition:** FSR3 offers 3 UI modes — (1) re-render UI per present
  (we can't: HUD is game-drawn D3D9, re-rendering = replaying draws), (2)
  separate UI surface blended after (doesn't exist), (3) HUD-less scene +
  final frame for artifact suppression (doesn't exist). So under A the HUD
  interpolates with the scene → text/radar ghosting on every generated frame.
  This alone disqualifies A for a HUD-heavy game until a UI-separation design
  exists (10 + 06). C/D can exclude HUD by construction only if HUD draws are
  identifiable — unverified, needs 06/10 input.
- **Latency at low base fps (say honestly):** at 22 fps base, frame N's input
  is already ~45 ms old; an interpolated frame between N and N+1 displays
  ~22 ms of *extra* staleness vs just showing N, while the next *real* game
  tick still takes 45 ms. Perceived result per AMD/Nixxes guidance: smoother
  motion on camera pans, worse input response everywhere, prominent artifacts
  on fast motion. **FG at 20–25 fps base hurts more than it helps.** FG only
  becomes a net win after the CPU bottleneck (B1 recompiler work) lifts the
  base to ≥45–60 fps — then it converts headroom into display smoothness.
- **GPU cost on Adreno (619 target):** no measured numbers exist anywhere
  (port's `TODO.md` P1 "Measure" is open; our device work is 02/10's). Expect
  at 1280×720: optical flow several ms + interpolation ~1–2 ms + upscale
  ~1 ms (INFERRED from desktop ratios, NOT measured — treat as order-of-magnitude
  only). The game is CPU-bound so GPU headroom likely exists, but shared-memory
  bandwidth + thermals over sustained runs are the real risks on a phone.
- **Quality failure modes with SA content:** (i) HUD text/radar/minimap
  ghosting (no UI separation); (ii) alpha-blended particles (smoke, fire,
  rain) with no MVs/reactive mask → smearing (vendor docs explicitly require
  reactive mask for these); (iii) stencil shadows + mirrors (Project2DFX,
  stencil-heavy per `PROGRESS.md`) reprojecting incorrectly; (iv) loading
  fades/cuts (A-B-A full-screen changes already trip our glitch classifier —
  an interpolator sees the same discontinuities); (v) 30 fps animation ticks
  vs 60+ display rate judder on characters.

## 3. Proposed architecture (adapted to THIS codebase; nothing built in audit)

No existing files are touched by this audit. When prerequisites land, the
integration surface is:

- `host/src/gfx/renderer.hpp` — new capability query + optional FG hooks on
  `Renderer` (e.g. `supports_frame_generation()`, `begin_frame_inputs()` to
  export color/depth/MV handles); GLES backend returns false, Vulkan backend
  (02) implements. One interface change, two backends.
- `host/src/gfx/d3d9.cpp` (`dev_present`, `setup_swap_chain`) — single call
  site where the FI swapchain (or custom warper) would interpose; game-thread
  constraint ("All GL calls run on the game thread", `renderer_gles.cpp:20`)
  must be renegotiated with 02 before any threaded pacer exists.
- Agent 06 delivers MV/depth/reactive-mask buffers; agent 10 owns pacing,
  limiter interplay (`silentpatch.frame_limit`), and HUD-separation design.
  This doc deliberately assigns no code to those subsystems.
- Feature flag (name reserved, not implemented): `modern.frame_generation`
  (`off | fsr3 | warp`), default `off`, plumbed like `silentpatch.frame_limit`
  (`mods/settings.yaml` + `GameActivity.CLASSIC_DEFAULTS`). OFF until
  validated on V2244 hardware; Fold5-only claims stay `pending Fold5 hardware`.

## 4. Ordered implementation tasks (small, file-owned, dependencies explicit)

1. **FG-queue probe spec (no code)** — write the exact `adb` + test-app
   commands to dump `VkQueueFamilyProperties`/queue counts and
   `QueueSet::fgCapable` on the V2244 (see §5). Owner: orchestrator. Dep: none.
   Size: XS. Acceptance: posted log lines.
2. **D2 camera-warp experiment** (only D-build worth doing now) — ≤200-line
   prototype under `/tmp/opencode/modern/07/` + optional GLES hook: keep last
   frame, warp by camera delta from `camera::apply_pins`, A/B screenshots on
   a fixed camera-pan route. Owner: new להשלים? — files: prototype dir only.
   Dep: none. Acceptance: ghosting gallery + ms cost. Risk: proves D
   insufficient — that *is* the result.
3. **Prereq gate: 02 native Vulkan backend** — FG work (A/C) starts only after
   02 lands a Vulkan `Renderer` with VkQueue access. Dep: agent 02.
4. **Prereq gate: 06 MV + depth + HUD-draw identification** — A needs
   color/depth/MVs (+reactive mask for particles); C needs MVs; HUD exclusion
   needs HUD-draw tagging. Dep: agent 06.
5. **Prereq gate: 10 pacing + limiter + UI-separation design** — present
   pacing, `frame_limit` interplay (FG needs limiter ≈ ½ display rate),
   SurfaceFlinger/Choreographer strategy. Dep: agent 10.
6. **Perf gate: base fps ≥ ~45–60 on V2244** (via B1 recompiler + 02) —
   MEASURED, not argued. If base stays ~25 fps, FG stays OFF permanently.
7. **Then: FSR3-FG behind `modern.frame_generation=fsr3`** — link
   fsr3-android static libs (MIT), sync-mode (no async queues) first, FP16
   path validation (`TODO.md` P0), UI mode decision with 10. Default OFF.
   Acceptance: Linux ctest for context plumbing + on-device: 2 presents per
   real frame, pacing trace, HUD-ghosting gallery, thermal soak.
8. **Fallback: custom warp behind `=warp`** — only if A fails quality/perf.
   Dep: 06-lite (camera delta is enough).

## 5. Measurements the orchestrator must take on the phone

1. Queue families: build fsr3-android `samples/android_fsr3` APK (or a
   minimal vkprobe) and capture `Device capabilities:` + `QueueSet::fgCapable`
   + per-family `queueFlags`/`queueCount` + present support on the **V2244
   (Adreno 619)**. Expected: app logcat (`adb logcat -s FSR3TestApp`).
   Decides whether 4 distinct queues exist (mark §2 table VERIFIED/failed).
2. Same dump is still needed on any Adreno 740-class device before Fold5
   claims — currently **pending Fold5 hardware**, never assert from 619 data.
3. Baseline GPU headroom at 1280×720: GPU % / frequency / sustained-thermal
   fps curve over a 10-min gameplay run (ANGLE path, probe off) — decides
   whether any FG budget exists at all.
4. `ffxFsr3ContextGetGpuMemoryUsage`-equivalent footprint once 02 exists
   (upstream: ~42 MB @1080p class; measure at our 720p render size).
5. Pacing: `dumpsys SurfaceFlinger --latency` + Choreographer vsync trace
   with limiter 30/60/uncapped on the 60/90/120 Hz panel modes.

## 6. Verdict (5 lines)

1. fsr3-android's FG path is compiled-not-proven: zero executed FG frames on
   any hardware, own TODO says so — treat it as a parts depot, not a solution.
2. At our measured 20–25 fps CPU-bound base, every FG option adds latency and
   artifacts for no simulation gain; AMD's own floor is 60 fps, hard avoid
   sub-30.
3. FSR3-FG is hard-blocked on agents 02 (Vulkan), 06 (motion vectors/depth),
   10 (pacing/HUD) plus a base-fps gate — sequence them, don't parallelize hope.
4. Only sanctioned near-term build: a ≤200-line camera-warp probe (D2) to put
   numbers behind the skepticism, behind `modern.frame_generation`, default OFF.
5. Licenses are clean (MIT); queues on Adreno 619/740 are UNVERIFIED — the
   orchestrator's queue dump (§5.1) is the single cheapest fact this program
   can buy next.

---
*Skipped at ponytail-ultra scope: no prototype code (D2 is specified, not
built — audit phase forbids touching existing files and the probe needs no
new infra); no Fold5/740 claims (no such hardware). Risk the reader must
carry: §2's GPU-cost figures are INFERRED ratios, not measurements — §5 exists
to replace them.*
