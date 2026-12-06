# 06 — Motion vectors & temporal infrastructure (research sub-agent NN=06)

Labels: MEASURED = computed from `/tmp/opencode/glitch-hunt.log` or device data; VERIFIED-IN-CODE = `file:line`; INFERRED = engineering judgement, needs proof.

## 1. Current state (with evidence)

### 1.1 How world/view/projection and vertices reach the emulated GPU

- Fixed-function path (98.8% of draws, MEASURED §1.4): game calls `SetTransform(D3DTS_VIEW/PROJECTION/WORLD)` → stored in `FixedFunctionState::{view,projection,world}` (`host/src/gfx/d3d9.cpp:2031-2056`, VERIFIED-IN-CODE). Only `state==256` (WORLD) is stored; WORLD1–3 (257–259, vertex-blend matrices) hit `transform_slot()==nullptr` and are **silently dropped** (`d3d9.cpp:2041-2045`, VERIFIED-IN-CODE). Per draw, `build_uniforms()` computes `wvp = world*view*projection` on the CPU and uploads it as a uniform (`host/src/gfx/ff.cpp:470-474`, VERIFIED-IN-CODE). So for FF draws the host **owns the full current-frame WVP** at draw time.
- Vertex-shader path (1.2% of draws, MEASURED §1.4): game uploads arbitrary float4 constants via `SetVertexShaderConstantF` → `Device::vs_consts.c[256][4]` (`d3d9.cpp:2486-2492`, VERIFIED-IN-CODE), uploaded wholesale as UBO `VSC` (`host/src/gfx/renderer_gles.cpp:766-768`, `host/src/gfx/renderer_metal.mm:544-546`, VERIFIED-IN-CODE). The game's shader computes clip position itself; **the host never sees a decomposed view/projection or bone matrices** — they are opaque `c[]` registers whose layout is per-shader and currently unknown. `vs_3_0` is rejected (`host/src/gfx/sm_msl.cpp:47-49`, VERIFIED-IN-CODE; SA is vs_1_1/vs_2_0-era, fine).
- Vertex data: `d.streams[s] = {guest buffer handle, offset, stride}` (`d3d9.cpp:353-358`); gather via `gather_streams` (staged CPU copy) or `resident_streams` (resident `GpuBuffer*` + offset) (`d3d9.cpp:1172-1296`, VERIFIED-IN-CODE). Either way the **guest buffer handle + stream offset + stride + index range are available at every draw** and are stable resource identities across frames.
- No previous-frame transforms exist anywhere: `grep prev` over `host/src/gfx` hits only glitch-probe thumbnails, never transforms (VERIFIED-IN-CODE). D3D9 has no history concept; the game only ever sets *current* state. **The game does NOT provide previous-frame transforms; all history must be built host-side.**

### 1.2 What the [DRAW] log proves today (MEASURED)

`/tmp/opencode/glitch-hunt.log`: 62,194 `[DRAW]` lines over 148 frames. Main-RT (`1280x720`, depth=1) draws: 60,919 over 75 frames, min/med/max 621/762/1121 draws/frame. Per-draw fields are emitted by `trace_draw()` (`renderer_gles.cpp:1879-1898`, VERIFIED-IN-CODE).

- `vs=0` (fixed function): 61,426/62,194 (98.8%). Non-zero `vs` (custom vertex shaders): **768 draws, exactly 4 program hashes** (`38e6968c9432cf97`, `397ae0c040814ded`, `76ec962778e762a3`, `7bef72700a9db63c`). `ps` is always 0 (no pixel shaders used at all in this capture).
- Hash `76ec…` appears only on `rt=128x128 depth=0` (pre-passes: reflections/shadow-cameras, ±5 identical draws/frame with n∈{414,629,796,1191,1489}); hashes `7bef…/38e6…/397a…` appear on the main RT with the same n-values — i.e. the same meshes rendered twice (pre-pass + main). INFERRED: skinned/vehicle meshes; proof requires shader dumps (§5, M1).
- Only 845 distinct `(vs,prim,n,tex0)` keys cover all 60,919 main draws; top key `('0','4','2046','0x0')` repeats 1,978×; the same keys recur every frame (367/380/396 distinct keys on 3 consecutive frames). INFERRED: draw *sequence* is highly stable frame-to-frame → occurrence-order matching is plausible, but **today's trace cannot prove object identity**: it has no vertex/index buffer identity, no world-matrix hash, and `tex0` is only a size (`256x256`), not an identity. The brief's "prove it with the [DRAW] logs" is **not currently possible — the trace must first be extended** (task T1).
- Transparency/2D volume (reactive-mask candidates): `blend=1` on 14,512/60,919 main draws (23.8%); `pre=1` (pretransformed) on 2,625 (4.3%); `z=…/0/…` (depth-write off) common on blended draws. prim mix on main RT: strip(5) 49,444 / list(4) 9,158 / fan(6) 2,092 / line(2) 225 — fan(6)+n=4 are the 2D quads. All mask signals (`blend_enable`, `depth_write`, `pretransformed`, `alpha_func=at`) exist per draw in code (`ff.hpp:137,163-166`; `renderer.hpp:48-59`) and in the trace.

### 1.3 Camera, cuts, depth — what exists

- Cut/camera-cut detection inputs (all VERIFIED-IN-CODE): guest `CCamera` at `kTheCamera=0xB6F028` (`host/src/camera_pin.hpp:11`); `kCutsceneRunning=0xB5F851`, `kCameraWideScreenOn=0xB6F065`, fade state at camera `+0x51` (fading flag) / `+0xbfc` (fade alpha) / `+0xbf4+4` (duration) (`host/src/native/widescreen.cpp:19-44,146,223-237`). D3D-layer alternative needs no guest reads: compare current vs stored view-projection per frame.
- Depth buffer: default `D24S8` (`d3d9.cpp:1608` — `pp[10] ? pp[10] : D::fmt::d24s8`); GLES allocates `GL_DEPTH24_STENCIL8` (`renderer_gles.cpp:494-495`); **depth-as-texture sampling already ships**: the light-pool pass binds `depth_->tex` with a nearest sampler and `texelFetch`es it (`renderer_gles.cpp:835-869`, VERIFIED-IN-CODE, used by Project2DFX lamp pools). `read_back` supports color surfaces only for `GetRenderTargetData` (`d3d9.cpp:1908`); depth is never read back to CPU today.
- Frame boundary: `present()` bumps `frame_` (`renderer_gles.cpp:943-945`); `dev_present` runs post-frame hooks (`d3d9.cpp:1631-1669`) — the natural history-swap point.
- Half-texel: every VS (including custom) gets `o.pos.xy += (1/w, −1/h)*o.pos.w` appended by the translator (`sm_msl.cpp:78-82`, VERIFIED-IN-CODE). Any jitter scheme must compose with this (it does — both are post-`oPos` clip-space offsets; jitter goes into the projection matrix instead).
- Zero existing MV/temporal-upscale code: repo-wide grep for motion-vector/TAA/DLSS/FSR3/jitter finds only the unrelated pixel-level glitch probe and MPEG codec tables (VERIFIED-IN-CODE). Clean slate; consumer of this work is NN-05 (temporal upscalers).

## 2. Feasibility verdicts

| Feature | Verdict | Why |
|---|---|---|
| Camera-only MV from depth + previous view-projection | **Viable now** | Depth texture samplable (1.3); FF WVP owned by host (1.1); no shader changes needed — a fullscreen resolve pass reprojects depth with stored prev VP. Works for ~75% static-scene pixels. |
| Reactive/transparency mask | **Viable now** | `blend_enable / depth_write / pretransformed / VS-path` per draw, all in hand (1.2). |
| Subpixel jitter injection | **Viable for FF only** | FF projection lives in `d.st.projection` → jitter in `build_uniforms` behind a flag, skip when `layout.pretransformed`. VS-path projection is hidden in opaque `c[]` → **cannot jitter without per-shader register maps**; jittering FF while VS draws stay unjittered breaks their reprojection → VS draws must be force-reactive until decoded (task T2). |
| Per-object MV by cross-frame draw matching | **Viable after T1+T2** | Identity key `(prim, vb0 guest handle, vb0 offset, ib guest, index/first+count, tex0 guest handle, occurrence-index-in-frame)` is available at every draw (1.1); stability is plausible but UNPROVEN from current logs (1.2). Gate on T1 measurement. |
| Skinned peds (prev-frame bones) | **Viable after T2** | Requires snapshotting `vs_consts.c` per VS draw (~10 VS draws/main-frame MEASURED → ~40 KB/frame — cheap) **plus** knowing which `c[]` registers are bones vs view-proj (needs shader dump + `sm::disassemble`, task M1/T2). |
| Vehicles (body, wheels, parts) | **Covered by per-object matching** | Wheels/parts are separate draws with distinct world matrices; sequence matching handles them identically. No special-casing needed (INFERRED from RW atomic-per-draw structure; confirm in T1). |
| Camera-cut reset | **Viable now** | Primary: D3D-layer `\|\|VP_cur − VP_prev\|\|` threshold (no guest dependency). Secondary: `kCutsceneRunning` / fade-alpha guest flags (1.3). |
| MV debug visualisation | **Viable now** | Fullscreen debug tint pass before `present`; zero game impact behind a settings flag. |
| Depth-buffer access for MV resolve | **Viable now** | Sample `depth_->tex` in-resolve-pass (precedent 1.3). No CPU readback needed. Do NOT `read_back` depth per frame (8 MB stall on a tile GPU). |
| Game-provided previous transforms | **Not viable / nonexistent** | Proven absent (1.1). Host-side history is the only path. |

**Ponytail-ultra pushback (required by level ultra):** at 30 fps on a CPU-bound game thread (~20-25 fps measured, BRIEF) with 60-90% static pixels, the full path (per-object MV + bone snapshots + jitter for 4 shader programs) is disproportionate: it serves only the temporal-upscaler consumer (NN-05) whose own viability is still open. Recommend: ship MVP (camera MV + reactive mask + cut reset + debug view) first; gate every further step on T1/T2 measurements. Do NOT touch `renderer_metal.mm` until the GLES path is validated on V2244 (Metal is macOS-only, zero benefit to the shipping APK). Do NOT add CPU depth readback, per-draw MV shader outputs, or a render thread in this workstream (NN-08 owns threading).

## 3. Proposed architecture (adapted to this codebase)

New pure-logic header (testable on Linux, no GL): `host/src/gfx/motion_vectors.hpp` (+`.cpp`):

- `struct TemporalContext { Matrix prevVP[2 slots per RT-size]; float prevJitter[2]; uint64_t frame; bool valid; }` — `note_frame_end(view, proj, viewport, jitter, cutFlags)` stores the *jittered* VP actually used; `is_cut(curVP)` = norm threshold OR guest cut flags.
- `struct DrawKey { uint32_t prim, vb0, vbOff, stride0, ib, first/count, tex0; uint32_t occurrence; };` + `hash/==`; `class DrawMatcher { begin_frame(); match(key, worldHash) -> prevWorld-or-miss; }` (occurrence-index disambiguation for duplicate keys).
- `jitter_offset(frameIndex, pattern) -> (dx,dy)` in pixels (2×2 or 4-sample Halton; INFERRED optimal pattern — NN-05 confirms what its integrator expects); `apply_jitter(Matrix& proj, dx, dy, vpW, vpH)` with D3D row-major convention (`ff.cpp:23-27` row-vector multiply ⇒ offset `m[8] += 2dx/w`, `m[9] += 2dy/h`; sign convention validated by round-trip unit test, NOT by running the game).
- `reactive_rule(call) = blend_enable \|\| !depth_write \|\| pretransformed \|\| vs_program != 0 (until T2 clears a hash)`.

D3D9-layer integration (`host/src/gfx/d3d9.cpp` only — no renderer interface change for MVP):

- `Device` gains `TemporalContext temporal; DrawMatcher matcher; float jitter[2]; bool mvEnabled;` — populated in `prepare_draw` (store per-draw `WVP or worldHash` for non-pretransformed FF draws; snapshot `vs_consts` for VS draws only when enabled) and swapped in `dev_present` (cut check → invalidate).
- Jitter applied inside `build_uniforms(s, …)` on a *copied* projection (never mutate `d.st`), skipped when `layout.pretransformed` — keeps `ff.cpp` signature stable; flag from `Settings`.
- Extended `[DRAW]` trace (T1, diagnostic-only, behind existing `tracing_` flag): append `vb=<guest> off=<n> ib=<guest> range=<n> tex=<guest> whash=<xxh>` — gives NN-06 (this doc's tasks) the data to prove matching; zero-cost when capture off.

Renderer integration (GLES first, `host/src/gfx/renderer_gles.cpp` only):

- MVP resolve pass at `present()` time (before `show(bb)`): fullscreen triangle reprojects stored depth with `inv(curVP_jittered)` → world → `prevVP_jittered`, writes RG16F-equivalent MV + reactive mask into two small persistent `GpuTexture`s (½ or ⅓ res; tile-GPU-friendly). Reuses `kQuadVs`-style blit scaffolding (`renderer_gles.cpp:75-94`) and nearest-sampler depth binding (`:869`). History textures keyed per RT size; cut → clear + output zero MV.
- Debug view flag: tint `bb` with MV direction/magnitude instead of presenting clean (validates without NN-05).
- Metal parity: explicitly out of scope until V2244 validation (see pushback).

Interface to NN-05 (temporal upscalers): they consume (a) jittered color+depth, (b) MV texture + format, (c) reactive mask, (d) per-frame `jitter[]` + `valid` flag + RT-size key. NN-05 must confirm resolution (½ vs full) and MV encoding (NDC-px vs UV) before T4 finalizes the resolve shader — record as dependency, do not guess.

## 4. Ordered implementation tasks

| ID | Task (owner files; no other agent touches them concurrently) | Deps | Acceptance (Linux ctest and/or on-device) | Risk / Size |
|---|---|---|---|---|
| T1 | Extend `[DRAW]` trace with identity fields (`renderer_gles.cpp:trace_draw` + call-site: thread vb/ib/tex guest handles + world-matrix hash through `DrawCall`, diagnostic-only). Analyze 300+ frames with script under `/tmp/opencode/modern/06/`: key recurrence rate, occurrence-order stability, world-hash change rate, VS-hash→mesh mapping. | — | `ctest` unaffected (trace is `#ifdef`/flag-gated, off by default); script prints recurrence ≥95% for static keys or reports otherwise (decision gate for T3). | Low / S (1–2 days) |
| T2 | Dump the 4 VS programs (`settings.shader_dump_dir` exists, `settings.hpp:48` VERIFIED-IN-CODE) on V2244; disassemble via `sm::disassemble` (`sm.hpp:204`); document per-hash `c[]` layout (view-proj regs, bone regs, count). If a hash is FF-emulation-exotic, mark reactive-permanently. | M-orchestrator dumps (§5 M1) | Doc table hash→register map, reviewed; `reactive_rule` allowlist updated. | Low / S |
| T3 | New `host/src/gfx/motion_vectors.hpp/.cpp` (pure logic: jitter math, cut test, `DrawKey`+`DrawMatcher`, reactive rule) + `tests/gfx/test_motion_vectors.cpp` (round-trip jitter, matcher duplicate-key disambiguation, cut threshold, pretransformed exclusion), registered in `tests/CMakeLists.txt` (pattern: `tests/gfx/test_gfx.cpp` + `check.hpp`). | — (parallel with T1) | `ctest -R motion_vectors` green in `build/linux-dev`-style scratch dir (never `build/linux-dev` itself); no GL dependency. | Low / S |
| T4 | MVP integrate: `Device` temporal state + jitter in `build_uniforms` path + `dev_present` swap + GLES resolve pass (MV + reactive, ½ res) + `mv_debug_view` + settings flags (`mods/settings.yaml` + `Settings`). FF-only jitter; VS draws force-reactive. | T1 (key), T2 (VS list), T3 (logic), NN-05 (MV format/resolution) | Linux: build+ctest green. Device (orchestrator): debug view shows coherent static-scene MV (camera pan ⇒ smooth field; HUD/pretransformed ⇒ reactive/black); cut (fade/cutscene) ⇒ one black frame then valid; fps delta reported. | Medium (shader + history lifetimes on tile GPU) / M (1 week) |
| T5 | Full path (GATE on T1 recurrence ≥95% + T2 maps): per-object MV (prev world per `DrawKey`; skinned: prev bone snapshot for VS draws; resolve pass consumes per-draw MV buffer or falls back to camera MV on matcher miss). | T1–T4 | Same as T4 + vehicle/ped pixels show correct MV in debug view while moving; miss-rate metric logged (`[MV] frame miss%`). | Medium-High / M |
| T6 | `renderer_metal.mm` parity of T4 resolve only. | T4 validated on V2244 | macOS build green; visual parity screenshot. | Low / S — do last or drop |

File-ownership note for orchestrator: T1/T4/T5/T6 touch `renderer_gles.cpp` + `d3d9.cpp` — serialize with any NN-04/NN-05 work in those files; `motion_vectors.*` + `tests/gfx/test_motion_vectors.cpp` are exclusive to this stream.

## 5. Measurements needed from the orchestrator (owns the only device; never adb from agents)

- M1: run with shader dump on (`shader_dump_dir` set) through a street scene with peds + vehicles; return the 4 VS programs (hashes in §1.2) + 300 frames of extended `[DRAW]` (after T1 lands) + `frame_*.png` captures. Expected: register maps for T2, recurrence stats for T1.
- M2 (after T4): A/B fps + thermals with `mv_debug_view` on/off in the same scene; confirm one-black-frame on cutscene start/teleport and coherent MV field on pan. Report `[MV] miss%` line.
- M3: confirm `D3DTS` 257–259 (WORLD1–3) are never set by the game (log in `dev_set_transform` for one session) — if set, FF vertex-blend path needs design work (currently dropped, §1.1).

## 6. Verdict (5 lines)

- Camera-only MV + reactive mask is viable now: depth is samplable, FF WVP is host-owned, no shader changes needed.
- The game provides zero previous-frame state (verified); all history is host-side, swapped at `dev_present`.
- Per-object MV is gated: today's `[DRAW]` log cannot prove identity (no buffer/world fields) — extend trace first (T1), then match.
- Jitter works for FF only; the 4 custom vertex shaders hide projection in opaque `c[]` — dump + disassemble (T2) or keep them reactive.
- Ship MVP on GLES first; Metal parity last; per-object path only if T1 shows ≥95% key recurrence.
