# 04 — Spatial upscalers (Native / Bilinear / Bicubic / FSR 1 / Snapdragon GSR 1)

- Date (UTC): 2026-12-05. Role: research sub-agent NN=04, audit round (modern program).
- Ponytail ultra: questioned the request; smallest deliverable that decides the port.
  Prototype shaders are greenfield files under `/tmp/opencode/modern/04/` (no existing
  file touched). Skipped: FSR 2 / temporal / frame-gen (no motion vectors in this
  engine — same conclusion as Akionka), SGSR v2 (compute-shader path; our backend is a
  fragment-quad path), SGSR edge-direction variant (port only if A/B demands it),
  FXAA (orthogonal AA, not an upscaler; Akionka ships it as a bonus pass).
- Risk the user must know: the game is CPU-bound on the single game thread
  (BRIEF: 83% of one core, ~20–25 fps probe-off), so upscaling buys GPU headroom /
  power / quality options first, fps second — until the recompiler fix lands.

## 0. TL;DR

Split the frame inside the emulated D3D9 stream (`host/src/gfx/d3d9.cpp`): render the
3D world into a new low-res render target, run ONE upscale quad into the native
backbuffer at the HUD split, draw HUD native. Backbuffer stays native-sized for the
whole frame (HUD coordinates remain valid — no game change). Post-effect passes that
copy the backbuffer (`StretchRect`/`GetRenderTargetData`, see `docs/audit3/01-rtt-copy.md`)
are remapped to the low-res target during the world phase. All five filters are
viable; prototype GLSL ES 3.2 shaders compile + link under glslangValidator 16.6.0
(ESSL 3.20). License impact: AMD FSR1 = MIT (attribute), SGSR1 = BSD-3-Clause (attribute).

## 1. Current state (with evidence)

- No upscaling today (VERIFIED-IN-CODE): `present` = one bilinear blit of the
  backbuffer to the window via `kQuadVs`/`kQuadFs`
  (`host/src/gfx/renderer_gles.cpp:75-92`, `show` `:1812-1861`, `GL_TRIANGLE_STRIP`
  of 4 `gl_VertexID` verts on an empty VAO). "Bilinear" therefore costs ~nothing new.
- The backend is already ESSL 3.2 (`#version 320 es` everywhere in `renderer_gles.cpp`),
  so `textureGather` (needs ES 3.1+) is available (VERIFIED-IN-CODE by successful
  compile of `sgsr1_fs.glsl`, §4).
- D3D9 emulation has NO frame-phase tracking (VERIFIED-IN-CODE): `dev_begin_scene` /
  `dev_end_scene` are no-ops (`d3d9.cpp:2009-2010`); `dev_set_render_target(0)` rebinds
  and resets to a full-size viewport (`:1953-1971`, `full_viewport` `:1563-1570`);
  `dev_present` presents the backbuffer (`:1631-1638`). Every draw carries
  `viewport`, `scissor`, and `key.shader.pretransformed` into `DrawCall`
  (`:1122-1124`, `build_pipeline_key` `:1109`) — the signals a split detector can use.
- World-vs-HUD signature in the traced stream (MEASURED, `docs/audit3/01-rtt-copy.md`
  §1): world draws are `pre=0 light=1`; the frame ends with two fullscreen additive
  copy quads (`prim=4 n=6 pre=1 tex0=2048x1024 blend 5/2`) then HUD (`pre=1 light=0`,
  small/untextured sprites, radar 128x128). Frame start = full-rect target `Clear`
  (`count==0`).
- Backbuffer-sized render targets used by post effects (the constraint this design
  must respect): full-rect copies go through `dev_stretch_rect` (`d3d9.cpp:1924-1935`)
  and `dev_get_render_target_data` (`:1899-1909`); full audit in `docs/audit3/01-rtt-copy.md` §2.

## 2. References (cloned to `/tmp/opencode/modern/04/`, licenses checked)

### 2a. Akionka gta-sa-fsr — the split point (cite this)

- Repo: https://github.com/Akionka/gta-sa-fsr — MIT (`Cargo.toml:5`); EASU/RCAS are
  scalar Shader-Model-3 ports of AMD FSR 1, MIT (c) 2021 AMD, via
  https://github.com/GPUOpen-Effects/FidelityFX-FSR (`THIRD_PARTY_NOTICES.md:1-26`).
  FSR1 upstream itself was NOT cloned (unneeded: the scalar ports in
  `gta-sa-fsr/src/shaders.rs:1-259` are the verified reference; `cargo test`
  `shaders_compile_for_shader_model_3` compiles EASU+RCAS+FXAA for `ps_3_0`).
- THE split (all `src/hooks.rs`, GTA SA 1.0 US x86 addresses):
  - frame begins at `RenderScene` `0x53DF40` (`:186-195`, `:315-406`): if the current
    target IS the backbuffer, bind low-res color+depth, set low viewport/scissor,
    clear with the captured native clear color; else (auxiliary RenderWare raster)
    do nothing. Auxiliary scenes are rejected by **backbuffer-identity check**
    (`renderer.rs:295-299`: `GetRenderTarget(0) != GetBackBuffer → return Ok(())`).
    Non-full viewports are skipped (`:308-326`).
  - `RwCameraBeginUpdate` `0x7EE190` (`hooks.rs:254-265`, `:621-645`) rebinds the
    low-res targets (RenderWare camera restarts reset them mid-pass;
    `renderer.rs:863-928`).
  - `CPostEffects::Render` `0x7046E0` (`:197-207`, `:435-454`) is DEFERRED while the
    world frame is active; coronas run at scaled dimensions (`:456-526`); the sky
    gradient is replayed inside the low-res frame (`:408-424`).
  - `Render2dStuff` `0x53E230` (`:208-218`, `:580-588`) and `CHud::Draw` `0x58FAE0`
    (`:267-279`, `:426-433`) first finish the pending world frame = EASU→(RCAS)→(FXAA)
    into the native backbuffer, THEN run the original — so postfx + HUD draw native.
    `EndScene` is a fallback finish point (`:929-964`).
  - `world_hud_easu` is the validated path: "World and late effects EASU+RCAS
    completed before native post-effects and HUD" (`renderer.rs:144-148`).
- Quality presets (`config.rs:79-87`): UltraQuality 0.77 / Quality 0.67 / Balanced
  0.59 / Performance 0.50; `custom` uses `render_scale` directly. Sharpness:
  coefficient `2^-sharpness`, `0.0` = sharpest .. `2.0` = softest
  (`renderer.rs:1001`, `:1362`; README "Configuration").
- Upscale mechanics (`renderer.rs:1287-1446`): state block capture, detach depth,
  `SetRenderTarget(native)` + native viewport + fullscreen-state, EASU constants =
  `(inW, inH, 1/inW, 1/inH)`, RCAS constants = `(1/outW, 1/outH, 2^-sharp, 0)`,
  fullscreen quad (`draw_fullscreen_quad`, HLSL `ps_3_0`), full state restore.

### 2b. Snapdragon GSR 1

- Repo: https://github.com/SnapdragonGameStudios/snapdragon-gsr —
  BSD-3-Clause (`LICENSE:1-29`, Qualcomm (c) 2023). Shaders:
  `sgsr/v1/include/glsl/sgsr1_shader_mobile.frag` (+ `_edge_direction` variant).
- Single-pass 12-tap Lanczos-like + adaptive sharpen; RGBA(mode 1)/RGBY/LERP modes;
  needs input texture + `ViewportInfo=(1/inW, 1/inH, inW, inH)`; edge threshold
  default `8/255`, sharpness default `2.0` (`sgsr/v1/README.md:36-66`).
- MEASURED (Qualcomm, 1240x576 input, max GPU clocks — `sgsr/v1/README.md:68-92`):
  SGSR 0.4756 ms (SD888) / 0.3563 ms (SD8G1) / 0.2952 ms (SD8G2);
  bilinear 0.2476 / 0.1963 / 0.1558 ms. Scales linearly with output pixels.

### 2c. FidelityFX FSR 1

- Not cloned; license + algorithm provenance verified via Akionka
  `THIRD_PARTY_NOTICES.md` (MIT, AMD (c) 2021, `GPUOpen-Effects/FidelityFX-FSR`).
  scalar EASU (12 taps, edge-directed) + RCAS (5 taps, `2^-sharpness`) confirmed
  line-for-line portable (my GLSL ports mirror `shaders.rs` operations exactly).

## 3. KEY QUESTION — where the 3D world ends and HUD begins in OUR stream

x86 hook addresses are meaningless here (the game is statically recompiled LLVM, not
x86; no MinHook). The detector must use D3D9-stream observables only:

| # | Signal (all VERIFIED-IN-CODE in `d3d9.cpp` / trace format) | Meaning |
|---|---|---|
| S1 | `render_target == backbuffer` at frame-start `Clear` (target full-rect, `count==0`) | world phase begins → redirect to low-res RT |
| S2 | `SetRenderTarget(non-backbuffer)` | aux RTT (shadow/postfx/mirror) → pass through unscaled |
| S3 | `SetViewport(full-backbuffer-size)` issued by the game while S1-redirect is active | scale it to low-res (game resets viewport after every `SetRenderTarget` — `full_viewport` `:1563-1570` proves the pattern) |
| S4 | first `pretransformed==1` draw with depth-test off after the copy-quad signature (two `prim=4 n=6 pre=1 blend 5/2` quads, audit3 §1) | **world end → run upscale, restore native target, HUD phase begins** |
| S5 | `Present` | frame end; HUD drew native, nothing to do |

INFERRED (needs T0 confirmation on 2–3 traced frames): S4 is the exact equivalent of
Akionka's `Render2dStuff`/`CHud::Draw` hooks — the traced HUD (`pre=1 light=0`
sprites) starts right after the copy quads, and nothing else in the frame is
pretransformed fullscreen. Fallback if S4 misfires on some scene: first `pre=1` draw
with a fullscreen native viewport, same action. Explicit recompiled-function markers
are NOT proposed (no symbols, would touch the orchestrator's recompiler work).

Proposed mechanism (smallest that works, backbuffer stays native-sized all frame):

1. Frame-start `Clear` on backbuffer (S1): ensure low-res color+depth `Surface`s at
   `round(backbuffer × s)` (persist across frames; recreate on `Reset`/size change);
   set flag `world_phase=true`; redirect subsequent `SetRenderTarget(backbuffer)` to
   the low-res color surface + low-res depth; scale the implicit full viewport/scissor.
2. World draws (incl. postfx ping-pong) proceed at low res. `StretchRect` /
   `GetRenderTargetData` with `src==backbuffer` while `world_phase` → substitute
   `src=low-res RT` (same content, smaller; rects are full-size on both sides so no
   coordinate change). Textured-quad postfx sampling fixed-size textures is untouched
   (same content argument as Akionka's deferral, without needing deferral: the copy
   quads sample their own texture, not the backbuffer — audit3 §1–2).
3. At S4: dispatch the selected upscale quad (low-res RT → backbuffer, native
   viewport, depth detached — mirrors Akionka `upscale_world_to_native`), restore
   native target/viewport/scissor, `world_phase=false`. All later draws (HUD, menu,
   text, `CSprite2d`) execute exactly as today at native resolution.

## 4. Prototype shaders (`/tmp/opencode/modern/04/`, all glslangValidator-clean)

Shared VS `upscale_vs.glsl` is byte-compatible in behavior with `kQuadVs`
(`renderer_gles.cpp:75-84`): `gl_VertexID` strip, `u_dst`/`u_src`, no attributes —
drop the FS bodies into `renderer_gles.cpp::link()` + `glGetUniformLocation` as-is.

| File | What | Validation (MEASURED, glslang 16.6.0, ESSL 3.20) |
|---|---|---|
| `upscale_vs.glsl` | fullscreen VS | PASS individual + linked with all four FS |
| `easu_fs.glsl` | FSR1 EASU, `u_params=(inW,inH,1/inW,1/inH)` | PASS (ops mirror `shaders.rs` EASU exactly) |
| `rcas_fs.glsl` | FSR1 RCAS, `u_params=(1/outW,1/outH,2^-sharp,0)` | PASS (incl. faithful `min/max`-with-`e` lobe limits) |
| `sgsr1_fs.glsl` | SGSR1 RGBA mode, `u_viewport=(1/inW,1/inH,inW,inH)`, `u_edge=(8/255,2.0)` | PASS after 2 fixes: `highp vec2(...)` constructors rejected (Qualcomm toolchain accepts, glslang/ANGLE-conformant compilers don't — use bare `vec2(...)`); upstream's over-parenthesized `sum` line rebalanced (rewritten as flat sum, identical value) |
| `bicubic_fs.glsl` | Catmull-Rom, 4 HW-bilinear taps, `u_params` as EASU | PASS + numeric check: weights sum to 1.0 at f∈{0,.25,.5,.75,.999,1} and a **real 0/0 NaN at exact texel centers** found by the check and fixed with guarded denominators (`d0/d1=max(s,1e-6)`; zero-weight tap, value irrelevant) |

Bilinear needs no file (existing `kQuadFs` + linear sampler). Native needs no pass.
SGSR edge-direction variant NOT ported (extra ALU + wave-occupancy cost for small
gain; one-line upgrade path noted in `sgsr1_fs.glsl` footer).

## 5. Feasibility verdict per requested feature

| Feature | Verdict | Notes |
|---|---|---|
| Native (no upscale) | viable now | status quo; the quality baseline for A/B |
| Bilinear | viable now | existing quad path, ~0 new GPU cost |
| Bicubic | viable now (needs T2 only) | 4 taps; best cheap option |
| FSR 1 EASU+RCAS + presets + sharpness | viable after T0–T3 | adopt Akionka presets 0.77/0.67/0.59/0.50 + `sharpness∈[0,2]`→`2^-sharp`; RCAS runs at OUTPUT res (second full-res pass) |
| Snapdragon GSR 1 | viable after T0–T3 | single pass (cheaper than EASU+RCAS); `textureGather` OK on ES 3.2; BSD-3-Clause attribution required (T6) |
| HUD/menu/text at native res | viable (by construction) | backbuffer never resized; invariant holds for all filters |
| Viewport/scissor + backbuffer-sized RTT remap | viable after T1 | S2/S3 + StretchRect-src substitution (§3); stale-content risk is bounded: only `src==backbuffer` copies are remapped, fixed-size postfx textures untouched |
| FSR 2 / temporal / frame-gen | NOT viable | no motion vectors / temporal pipeline (agrees with Akionka README) |
| SGSR v2 | not compatible | compute-shader path; our backend is fragment-quad |

GPU cost at 1280x720 output, render scale 0.5 (all INFERRED — method: scale
Qualcomm's MEASURED 1240x576 table by output pixels ×arch factor 619≈0.6× SD888,
740≈SD8G2; EASU ≈2.2× SGSR pixels-ALU by tap count; RCAS second full-res pass):

| Filter | Adreno 619 (V2244) | Adreno 740 (Fold5 — pending hardware) |
|---|---|---|
| Bilinear (status quo path) | ~0.2 ms | ~0.15 ms (cf. Qualcomm bilinear 0.2476/0.1558) |
| Bicubic 4-tap | ~0.3–0.5 ms | ~0.2 ms |
| SGSR1 single pass | ~0.8–1.2 ms | ~0.3–0.5 ms (Qualcomm: 0.2952 @SD8G2) |
| EASU (half-res in, full-res out) + RCAS (full-res) | ~1.5–2.5 ms total | ~0.8–1.2 ms |

Countervailing saving (INFERRED): world fragment + GL-driver work (driver was 12.7%
of the game thread, BRIEF) scales ~linearly with rendered pixels — at s=0.5 the
world pass costs ~1/4 fill. Net fps effect is still gated by the CPU recompiler fix;
measure per §7.

## 6. Ordered implementation tasks (owners = files; no two agents share a file)

- T0 — Confirm S4 split signal on 2–3 traced frames. Owner: `host/src/gfx/d3d9.cpp`
  (additive env-gated `[SPLIT]` log: `SetRenderTarget` identity + `SetViewport` size +
  per-draw `pre/depth-test/viewport/RT` near frame end; default off). Deps: none.
  Acceptance: exact draw index of world→HUD transition identified in ≥2 scenes incl.
  city (postfx 3rd-quad variant, audit3 §1). Risk: low (log only). Size: S.
- T1 — Low-res world RT plumbing. Owner: `host/src/gfx/d3d9.cpp` (Device-owned
  low-res color+depth `Surface`s; S1 redirect; S3 viewport/scissor scaling;
  StretchRect/GetRenderTargetData `src==backbuffer`→low-res substitution; recreate
  on `Reset`). Deps: T0. Acceptance: with upscale = identity copy, frame renders
  identically (screenshot diff vs baseline + trace `rt=` sizes show low-res world).
  Risk: game viewport clobber mid-world (mitigate: scale ANY full-backbuffer-size
  `SetViewport` while `world_phase`). Size: M.
- T2 — Upscale-pass dispatch. Owner: `host/src/gfx/renderer_gles.cpp` ONLY
  (new programs from `/tmp/opencode/modern/04/{easu,rcas,sgsr1,bicubic}_fs.glsl` +
  `upscale_vs.glsl` via existing `link()`; `glGetUniformLocation` uniforms;
  `Renderer::upscale(src,dst,mode,params)` reusing the quad path; keep Metal
  untouched). Deps: T1 (or drive standalone via a debug key). Acceptance:
  glslangValidator (done, re-run) + on-device A/B screenshots per filter.
  Risk: medium (new GL state; keep scissor/blend discipline of `stretch` `:883-901`).
  Size: M.
- T3 — S4 split state machine + upscale trigger. Owner: `host/src/gfx/d3d9.cpp`
  (world→HUD transition, depth-detach, native restore; HUD untouched). Deps: T1, T2.
  Acceptance: HUD pixel-identical to native render (diff), world visibly upscaled,
  no `incomplete`/GL errors in log. Risk: medium (heuristic; T0 de-risks). Size: S–M.
- T4 — Settings wiring. Owner: `manifest/*.yaml` + `host/src/native/*.cpp` settings
  plumbing ONLY (keys: `upscale.mode={native,bilinear,bicubic,easu,sg 
...[truncated 2057 chars]