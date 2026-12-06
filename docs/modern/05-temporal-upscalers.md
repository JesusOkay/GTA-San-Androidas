# 05 — Temporal upscalers audit (GSR2 / Arm ASR / FSR 3.1)

Scope: which upscaler to implement FIRST for this port, on a CPU-bound Adreno 619
target (vivo V2244, game renders 3D at 1280x720), running on the GLES-on-ANGLE
backend, with the native Vulkan backend (agent 02) still pending. Clones used:
`/tmp/opencode/modern/05/{gsr,asr,ffx-sdk,fsr3-android}` (depth-1, 2026-12-05).

Honesty labels: MEASURED = someone measured it (cite who); VERIFIED-IN-CODE =
I read the exact file:line; INFERRED = reasoned, needs on-device check.

## 1. Current state (with evidence)

### 1.1 Project facts that constrain this choice (VERIFIED-IN-CODE, repo)

- Game is CPU-bound, not GPU-bound: 14.9 fps / p50 58 ms with probe, ~20–25 fps
  without; game thread ~83% of one core; 38.6% recompiled game code (BRIEF §facts).
  **Upscaling cannot raise fps by itself** — it only moves GPU load. Any fps win
  must come from the recompiler fix (B1), the Vulkan backend (02), or freeing the
  GPU so ANGLE/driver overhead drops. Upscaling buys: (a) lower render res at same
  output (power/thermals), (b) sharper-than-bilinear present to the 1080x2400
  panel, (c) headroom for a future higher output res.
- GLES backend is GLES **3.2** (`renderer_gles.cpp:373`
  `EGL_CONTEXT_MAJOR_VERSION 3 / MINOR 2`) and already ships `#version 320 es`
  shaders using `layout(binding = 0)` **without** `set=` (`renderer_gles.cpp:86-94`
  kQuadFs; `in vec2 v_uv` varyings with no location qualifier). This is the exact
  dialect any candidate's shaders must speak on ANGLE.
- Depth buffer **is** a sampleable texture: `GL_DEPTH24_STENCIL8` via
  `glTexStorage2D`, `GL_NEAREST` (`renderer_gles.cpp:494-503`). No renderbuffers.
- Jitter injection point exists: projection matrix lives in `d.st.projection`,
  written via `SetTransform` (`d3d9.cpp:2035`), readable back at `d3d9.cpp:2994`.
  The game (not the host) owns the matrix, so jitter = host-side bias added at
  SetTransform/draw time. Owner: agent 06.
- No motion-vector buffer exists anywhere in the host (RenderWare 2005 game;
  `grep motion d3d9.cpp renderer_gles.cpp` → nothing). Any upscaler that
  hard-requires velocity is blocked on agent 06 inventing one (camera-only MVs
  from matrices + depth, or a full velocity prepass).
- HUD is drawn through the same D3D9 device/frame as the 3D scene. All vendors
  require scene-only input + UI composited at display res after upscaling.
  Owner: agent 04 (HUD split). Without it, the fallback is upscaling the
  composited frame (UI gets filtered — acceptable for GSR1, harmful for
  temporal sharpness claims).

### 1.2 Snapdragon GSR 2 — VERIFIED-IN-CODE (`05/gsr`, BSD-3-Clause, `05/gsr/LICENSE`)

- Variants: **2-pass-FS (recommended for mobile)**, 2-pass-CS, 3-pass-CS
  (`05/gsr/sgsr/v2/README.md`, Integration section).
- API it needs: **none** — it is 2–3 raw GLSL shaders + a UBO. No SDK, no host
  runtime, no backend interface to implement. UBO fields: renderSize,
  displaySize, rcp sizes, jitterOffset (Halton [-0.5,0.5]), clipToPrevClip[4],
  preExposure ratio, cameraFovAngleHor, cameraNear, minLerpContribution,
  bSameCamera, reset (`sgsr2/README.md` uniform-buffer section).
- Required inputs: InputColor (any RGBA), InputDepth (**D24S8** — exactly our
  `GL_DEPTH24_STENCIL8`, `renderer_gles.cpp:495`), InputVelocity (RGBA, encoded
  `v*0.2495 + 32767/65535`; **zero = static**). 3-pass additionally takes
  InputOpaqueColor (pre-transparency color) and derives a transparency
  alpha-mask internally (`3_pass` table in README).
- **Zero-velocity fallback VERIFIED-IN-CODE**: both
  `glsl_2_pass_fs/sgsr2_convert.fs` (else-branch: `ScreenPos → clipToPrevClip →
  motion = Position.xy - PreScreen`) and `glsl_3_pass_cs/sgsr2_convert.comp:78-97`
  (`if (EncodedVelocity.x > 0.0) decode; else reproject depth via clipToPrevClip`).
  With a cleared (zero) velocity texture, camera motion is reconstructed from
  depth + prev/current matrices; only per-object motion of dynamic actors is
  lost. **GSR2 runs usefully with no motion-vector buffer at all.**
- Shader model/features: `#version 320 es`, `mediump float` math with `highp`
  UV/params, `textureGather` + `texelFetch` on depth, std140 UBO. Grep of all
  five `.comp`/`.fs` files: **no subgroup/wave ops, no FP16, no extensions**
  (VERIFIED-IN-CODE — `grep -rn subgroup|wave` → zero hits). Only Vulkan-ism is
  `layout(set = 0, binding = N)`; our ANGLE path proves `layout(binding = N)`
  without `set=` works (`renderer_gles.cpp:89`), so porting = mechanical strip
  of `set = 0, ` (+ keep `#version 320 es`). `textureGather` in FS is ESSL
  3.1+/3.2-core (INFERRED — 5-minute on-device compile check).
- Real Android state: sample lives in a *different* repo (Vulkan-only sample in
  `SnapdragonStudios/adreno-gpu-vulkan-code-sample-framework`, per README note)
  — NOT VERIFIED-IN-CODE here (not cloned; Vulkan-only anyway, irrelevant to our
  ANGLE path). GSR1's `#version 300 es` frag has one ESSL-3.00-illegal construct
  (`layout(location=0) in` on a *fragment input*, `sgsr1_shader_mobile.frag:47`;
  glslangValidator rejects it; our kPoolFs proves bare `in vec4` varyings work)
  → 1-line fix, link by name. No open-issue signal checked (no device to test).
- Cost MEASURED by Qualcomm (SD8 Gen 3, max freq, 1260x2800 output, v2 README
  Performance table): 2-pass-FS **0.905 ms (2.0x) / 1.024 (1.7x) / 1.107 (1.5x)**;
  2-pass-CS 1.8–2.0 ms; 3-pass-CS 2.0–2.4 ms. GSR1 MEASURED (v1 README): 0.29 ms
  SD8G2 @2400x1600 (≈bilinear 0.16 ms; scales linearly with output pixels →
  INFERRED ~0.07 ms at 1280x720 on 8G2-class, low-single-digit 0.1 ms on A619).
  GSR2 memory: render-res RGBA16F motion/depth/clip + R32UI luma/color +
  display-res RGBA history ≈ single-digit MB at our sizes (INFERRED from the
  resource tables — two small RTs + one history buffer; no published MB table).
- License: BSD-3-Clause, Qualcomm Innovation Center (`05/gsr/LICENSE:1-12`).
  Ship-in-APK friendly (attribution only).

### 1.3 Arm ASR (Accuracy Super Resolution) — VERIFIED-IN-CODE (`05/asr`, MIT, `05/asr/LICENSES/MIT.txt`)

- What it is: AMD FSR 2.2.2 fork, mobile-optimized (fragment-shader passes,
  explicit 16-bit types, Quality/Balanced/Performance + experimental Ultra
  Performance presets), v25.06 (`05/asr/RELEASE-NOTES.md`, `05/asr/README.md`).
- API it needs: full host API (`ffxmFsr2ContextCreate/Dispatch/Destroy`,
  `include/host/ffxm_fsr2.h`) + a **backend implementing `FfxmInterface`**
  (memory, resource creation, pipeline compile, barriers, dispatches).
  Out of the box only a **Vulkan standalone backend** exists ("Arm ASR only
  provides a built-in Vulkan backend as it targets Vulkan mobile apps",
  README Modular-backend section; `src/backends/{vk,shared}` only).
- GLES path exists **on paper**: tight integration + `FFXM_FSR2_OPENGL_ES_3_2`
  context flag + `FFXM_SHADER_PLATFORM_GLES_3_2` permutation
  (`README.md` Targeting-OpenGL-ES-3.2; `include/gpu/ffxm_core_gpu_common.h:54`;
  one known workaround: `FFXM_UAV_RG_QUALIFIER rg32f`,
  `include/gpu/fsr2/ffxm_fsr2_callbacks_glsl.h:36-40`). But its GLSL still uses
  `layout(set = 0, binding = …)` (same file:43) → same strip needed, plus writing
  the entire GLES backend ourselves (resource/PSO/barrier code ≈ hundreds of
  lines against `renderer_gles.cpp`). No GLES sample, no GLES validation claims
  anywhere in the repo.
- Required inputs (README Input-resources table): color, depth (float, inverted/
  infinite flags), **motion vectors (mandatory, no depth-reprojection fallback —
  zero MVs = broken camera reprojection)**, reactive mask R8 (optional but
  "strongly encouraged"; auto-generation pass needs opaque-only + full color
  buffers = second geometry stream we do not have), exposure 1x1 or
  AUTO_EXPOSURE, Halton[2,3] jitter, reset flag, frameTimeDelta, mipmap bias.
- Shader features: `FFXM_HALF`/explicit 16-bit via `VK_KHR_shader_float16_int8`
  on VK; on GLES needs `GL_EXT_shader_16bit_storage`-class support on Adreno
  (INFERRED present on A619, unvalidated). Prebuilt blobs in
  `src/backends/shared/blob_accessors/prebuilt_shaders/` are **SPIR-V for the VK
  backend** — useless for GLES; the GLES path compiles `include/gpu/*.h` sources
  at runtime through our own compiler wrapper. Host shader compiler is a Windows
  PE (`tools/bin/FidelityFX_SC.exe` default in `CMakeLists.txt:35`) + a source
  `.diff` (`tools/ffx_shader_compiler.diff`) — same host-tool build dance as
  fsr3-android. `FFXM_REMOVE_ARM_ASR_VK_STANDALONE_BACKEND` defaults ON.
- Real Android state: **no Android sample, no APK, no device claims, no perf on
  Adreno** in the repo. Published cost is Mali-only (README Performance table):
  2400x1080 Balanced-2x = 3.6 ms (G715) / 2.2 ms (G720); 2800x1260 Quality-1.5x =
  6.5 ms (G715). Adreno 619 numbers: none exist (INFERRED similar-or-better than
  G715 given Adreno ALU, must measure).
- Memory: FSR2-class working set (history color + depth + lock/status at display
  res ≈ tens of MB at 720p — INFERRED, no table published).

### 1.4 AMD FSR 3.1 upscaling (+ fsr3-android port) — VERIFIED-IN-CODE

- License: MIT (`05/fsr3-android/LICENSE.txt`, AMD). Upstream SDK 1.1.4
  (`05/fsr3-android/readme.md`); port baseline tag v1.1.4.
- API it needs: `ffxFsr3*` context + **Vulkan backend only** (`sdk/src/backends/`
  = `dx12, shared, vk`; `sdk/src/backends/vk/ffx_vk.cpp`). No GLES path exists
  or is conceivable without a full new backend. **Hard-blocked on agent 02's
  native Vulkan backend.**
- Required inputs (`sdk/include/FidelityFX/host/ffx_fsr3upscaler.h:192-209`,
  `docs/techniques/super-resolution-upscaler.md:129-133`): color, 32-bit depth,
  **motion vectors (mandatory, same as ASR — no fallback)**, optional reactive +
  transparency/composition masks, optional exposure, jitterOffset,
  motionVectorScale, preExposure. Plus `FFX_FSR3UPSCALER_ENABLE_*` flags
  (HDR, jittered-MV cancellation, inverted/infinite depth, auto-exposure).
- Pass count: upscaler alone = PREPARE_INPUTS, LUMA_PYRAMID (SPD),
  SHADING_CHANGE_PYRAMID, SHADING_CHANGE, PREPARE_REACTIVITY, LUMA_INSTABILITY,
  ACCUMULATE(+SHARPEN variant), RCAS, (+GENERATE_REACTIVE optional)
  (`ffx_fsr3upscaler.h:83-96`) ≈ **9–10 compute dispatches/frame**, several at
  display res. Heaviest candidate by far.
- Shader features: FP16 **optional** (`fp16Supported` flag; 32-bit fallback is
  the path that actually ran — see below), subgroup-size-control optional
  (`ffx_vk.cpp:2088-2114`), sync2/descriptor-indexing optional
  (`ffx_vk.cpp:2157-2180`). Runs without FP16/subgroup (VERIFIED-IN-CODE that
  the fallbacks exist; quality/perf of 32-bit path on mobile unmeasured).
- Memory MEASURED by AMD (RX 6700XT DX12 table, doc §Memory-requirements):
  1080p-Performance(2x) 40 MB working / 33 MB persistent; 1080p-Quality 61/51 MB.
  Linear pixel scaling → INFERRED ~18/15 MB at 1280x720 output. 3–5x the
  footprint of GSR2's buffers.
- Real Android state of `Snowapril/fsr3-android` (single-commit repo,
  `3a369b3`, 2026-08-16; **0 open / 0 closed issues** — the issue tracker is
  empty, VERIFIED via github.com fetch 2026-12-05):
  `IMPLEMENTATION.md:§11` validation table: Windows VK/DX12 build ✅ CI, Android
  cross-build + APK ✅ CI, **FSR3 context creation + upscaler passes + present ✅
  on emulator** (llvmpipe SW Vulkan AND gfxstream `-gpu host`, API 35 arm64),
  teardown/re-init ✅, 16KB-page zipalign ✅. **Frame generation ❌ untested**
  (emulator exposes 2 queues, FI swapchain needs 4 — `TODO.md:P0`), **FP16 path
  ❌ unexercised** (emulator reports `fp16Supported = 0`), **no performance
  numbers at all** (`TODO.md:P1` "Measure"), no physical-device run anywhere.
  Status: Compiled + Tested-on-emulator (upscaler-only) / Experimental /
  Pending-hardware-validation. The sample app renders at `display/2` (2x) and
  falls back to upscaler-only when `fgCapable == false`
  (`samples/android_fsr3/…/main.cpp:52`, `fsr3_integration.cpp:89`).
- Frame generation specifically: needs 4 queue families, presenter/interp
  threads, `VK_GOOGLE_display_timing`-style pacing work (`TODO.md:P1`), and
  would interpolate an already-CPU-starved 20–25 fps base while adding latency.
  Out of scope — recommend never pursuing FG for this title.

## 2. Feasibility verdicts

| Candidate | Verdict | Why (one line each) |
|---|---|---|
| GSR1 (spatial) | **Viable now** on ANGLE | Color-only, ESSL 3.00, 1-line qualifier fix, no inputs from 06/04 strictly required, ~0.1–0.3 ms INFERRED. |
| GSR2 2-pass-FS (temporal) | **Viable after 06-lite + 04-lite** (or with degraded no-jitter/no-split fallback) | Depth ✅ present, velocity ✅ optional (depth-reprojection fallback VERIFIED), jitter needs 06 hook (exists: `d3d9.cpp:2035`), HUD split needs 04. ~1 ms flagship → low single-digit ms A619 INFERRED. |
| GSR2 2/3-pass-CS, 3-pass-FS… | Viable after same as above, but pointless now | CS variants are *slower* than FS on tile GPUs per Qualcomm's own table (1.8–2.4 vs 0.9–1.1 ms); 3-pass transparency needs opaque-only stream we can't produce. Never pick these first. |
| Arm ASR | **Viable after 02 OR large GLES-backend effort + full 06 + 04** | VK backend needs 02's Vulkan; GLES path means writing a full `FfxmInterface` backend + FP16-on-GLES validation. MVs mandatory. Only if GSR2 fails. |
| FSR 3.1 upscaler | **Viable after 02 + full 06 + 04** | VK-only; 9–10 passes + ~15–40 MB; heaviest, least mobile-proven (emulator-only). Revisit only on the native VK backend. |
| FSR 3.1 frame generation | **Not viable / not wanted** | CPU-bound base rate + 4-queue need + latency + zero HW validation. Drop from the program. |

Do-not-assume-FSR3-is-best, answered with data: on this hardware FSR 3.1 is the
*worst* first pick — most passes, most memory, mandatory MVs, VK-only (backend
we don't have), and its only Android existence is emulator-tested. The Adreno-
tuned, input-lean, backend-free option (GSR) dominates for Adreno 619/740.

## 3. Proposed architecture (this codebase)

Applies to GSR1 now, GSR2 next; ASR/FSR3 reuse the same slots on the VK backend.

- **New subsystem** `host/src/gfx/upscale/` (new files only — no edits to
  existing files in this phase): `upscale.hpp` (backend-agnostic interface:
  `Configure(render, display, jitter, reset)`, `Upscale(sceneColor, depth, …)`),
  `gsr1.cpp` (single FS pass), `gsr2.cpp` (convert FS + upscale FS + UBO fill +
  history ping-pong). Owns its RTs (scene color render-res, GSR2 MotionDepthClip
  RGBA16F + LumaHistory R32UI + display-res history) via the existing
  `Renderer::create_texture` path; samplers bound per-frame.
- **Renderer seam**: extend `ma::gfx::Renderer` (`host/src/gfx/renderer.hpp`)
  with `upscale_pass()` hook called from `renderer_gles.cpp` present path
  (owner file for the ANGLE slot-in); agent 02 adds the same hook to the future
  native VK backend, where the *same* GSR GLSL compiles to SPIR-V with `set=`
  qualifiers restored. One shader source, two qualifier headers.
- **06 seam (motion/jitter)**: jitter bias added where the game sets projection
  (`d3d9.cpp` SetTransform path, `d.st.projection`); Halton[2,3] sequence from
  the GSR UBO spec (same math all three vendors document). GSR2 phase 1 runs
  with `jitterOffset = 0` + zero velocity texture (camera-motion-from-depth
  active, dynamic objects approximate) — zero 06 dependency for first light.
- **04 seam (HUD split)**: scene renders to offscreen RT at render-res;
  upscaler writes display-res; HUD composited after at display res. Phase 1
  fallback: upscale the composited frame (GSR1 tolerates this; GSR2 quality
  claim waits for 04).
- **Toggles**: `mods/settings.yaml` (`upscaler: off/gsr1/gsr2`, render scale)
  with Android defaults in `GameActivity.java` CLASSIC_DEFAULTS (follow existing
  `silentpatch.frame_limit=30` pattern). Resolution policy: keep 3D at/below
  1280x720; panel upscale handled by presenting the display-res target.

## 4. Ordered implementation tasks

| # | Task (owner subsystem/files) | Deps | Acceptance (Linux ctest and/or on-device) | Risk / Size |
|---|---|---|---|---|
| U0 | GSR1 single-pass on ANGLE: `host/src/gfx/upscale/{upscale.hpp,gsr1.cpp}`, hook in `renderer_gles.cpp` present path, `settings.yaml` + GameActivity toggle. Fix `in_TEXCOORD0` qualifier; render 3D ≤720p → GSR1 → present. | None (color only; 04/06 not needed) | ctest: shader compiles under ANGLE-version ESSL rules (offline glslang prescreen + repo GL test if present); on-device: A/B screenshot vs bilinear + `fps` unchanged-or-better, no new glitch-probe hits | Low / S (days) |
| U1 | Render-scale plumbing: redirect 3D scene to offscreen RT (render-res e.g. 960x540/854x480), present display-res target; depth stays paired (`GL_DEPTH24_STENCIL8` sampleable, `renderer_gles.cpp:494`). | U0 | On-device: same scene, frametime + power delta, history-less so no ghosting possible | Low / S |
| U2 | GSR2 2-pass-FS, no-MV mode: convert.fs + upscale.fs (`upscale/gsr2.cpp`), UBO fill (sizes, `clipToPrevClip = prevVP * invVP` per README formula, FOV/near from game matrices, preExposure=1.0, reset on camera cut), zero velocity texture, `jitterOffset=0`, `bSameCamera` detection per README snippet. | U1; 06-lite (matrix snapshots only) | Emulator/offline: UBO snapshot test (clipToPrevClip math vs glm reference); on-device: camera-pan ghosting check + ms via `GL_EXT_disjoint_timer_query` or frame delta | Medium (first temporal code here) / M |
| U3 | Jitter (with 06): Halton[2,3] via `ffx-style GetJitterOffset` equivalent, inject at SetTransform (`d3d9.cpp:2035`), feed `jitterOffset` to UBO every frame; verify 06's MV work doesn't conflict. | U2 + agent 06 delivery | On-device: static-scene shimmer test (jitter on/off), text/HUD stability after 04 | Medium / S–M |
| U4 | HUD split (with 04): scene-only RT → GSR2 → composite HUD at display res. | U2 + agent 04 delivery | On-device: HUD text sharpness A/B, no UI ghosting trails | Medium / M (04 owns bulk) |
| U5 | GSR2 tuning on V2244: `minLerpContribution`, exposure hookup, reset heuristics, render-scale ladder (1.5x/1.7x/2.0x), thermal soak. | U3+U4 | MEASURED ms + screenshots, V2244 only; Fold5 items marked pending-hardware | Low / S + device time |
| U6 | ASR spike (only if U5 disappoints): GLES tight-integration backend prototype under `/tmp/opencode/modern/05/` first; go/no-go on compile + first frame. | U5 verdict + full 06 (MVs) + 04 | First frame correct on V2244, ms < GSR2 | High / L — likely shelved |
| U7 | FSR 3.1 upscaler (only on native VK backend): port `fsr3-android` VK backend approach onto 02's backend; upscaler-only, never FG. | Agent 02 + full 06 + 04 | Emulator parity then V2244 ms/memory (`ffxFsr3ContextGetGpuMemoryUsage`) | High / L — last resort |

Not doing (ultra): 3-pass GSR2 (needs opaque-only stream — would require a
second scene raster we cannot afford on a CPU-bound title), GSR-CS variants
(slower than FS per vendor table), FSR frame generation (dropped, §1.4),
fetching the GSR Vulkan sample framework (Vulkan-only, answers nothing for ANGLE).

## 5. Measurements the orchestrator must take on the phone (owner: orchestrator)

Exact commands, V2244 only (never claim Fold5):

1. `adb shell dumpsys SurfaceFlinger --latency` + in-game fixed-scene fps A/B:
   baseline (bilinear present) vs U0 (GSR1) vs U2 (GSR2) at 1.5x/1.7x/2.0x render
   scales. Expected: fps ≈ flat (CPU-bound); record GPU-time delta instead.
2. GPU time per pass: `GL_EXT_disjoint_timer_query` around convert/upscale (U2
   code exposes `upscale_pass_ms()`; orchestrator reads logcat tag `[UPSCALE]`
   `ms_convert=X ms_upscale=Y`). Target: GSR1 < 0.5 ms, GSR2-2FS < 3 ms at 720p.
3. Memory: `adb shell dumpsys meminfo org.macandreas.android` before/after
   enabling each upscaler (GSR2 budget: single-digit MB; flag if > 15 MB).
4. Ghosting/shimmer: 10 s camera-pan + static-scene captures at each stage
   (U2 with jitter=0, U3 with jitter, U4 with HUD split) for visual sign-off.
5. ANGLE shader-compile log: confirm zero `set=`-related compile errors after
   the strip, and that `textureGather` compiles on Adreno 619 ESSL 3.2
   (`adb logcat -s MA_GLES` or equivalent tag U2 adds).

## 6. Verdict (5 lines)

- Implement **GSR1 first** (days, color-only, no 04/06 deps): replaces the
  bilinear stretch with Lanczos+sharpen at ~0.1–0.3 ms.
- Implement **GSR2 2-pass-FS second**: only temporal option that runs without
  motion vectors (depth-reprojection fallback is in its shader source) and
  without a backend (raw GLSL, Adreno-tuned, ~1 ms flagship-class).
- **Do not start with FSR 3.1**: 9–10 passes, ~2x memory, mandatory MVs,
  Vulkan-only (backend doesn't exist), emulator-only Android proof.
- Keep **Arm ASR as backup** if GSR2 underwhelms; it needs a hand-written GLES
  backend + mandatory MVs, so it can never be first.
- **Kill frame generation** from the program: a CPU-bound 20–25 fps base gains
  smoothness theater plus latency, at 4-queue + swapchain cost nobody can test.

---
Skipped / not checked (ponytail ledger): the GSR Vulkan sample framework repo
(Vulkan-only, irrelevant to ANGLE); ASR/FSR3 Adreno-619 cycle counts (no public
data — flagged as INFERRED with on-device tasks); Fold5/Adreno 740 (no hardware
— all such claims marked pending). Risk the user must know: the whole ranking
assumes the game frame's depth texture is readable at upscale time — true in
`renderer_gles.cpp` today, but agent 02's Vulkan backend must preserve a
sampleable-depth path or GSR2 regresses to GSR1-only.
