# 02 — Real-time shadow RT pipeline and the opaque black block (glitch_001999.png)

- Agent NN=02, 2026-12-05. Repo: `/home/jesus/.src/MacAndreas` (current working tree, dirty).
- Scope: glitch #2 only — `glitch_001999.png`: opaque BLACK block on the ground next to CJ,
  straight horizontal top edge, coarse staircase right edge. CJ/bike drawn over it,
  radar HUD drawn over it.
- Ponytail ultra: no behavior fix is shipped — it cannot be justified without one device
  measurement (same-texture vs ping-pong). Deliverables are the ranking + a zero-cost
  instrumentation patch that decides it in one run. What was skipped is listed at the end.

## 1. MEASURED facts

### 1.1 The block (from `/tmp/opencode/a3/glitch_001999.png`, 1280x720)

Script: `/tmp/opencode/a3/02/measure_block.py` (PIL/numpy).

- Interior is pure `(0,0,0)`, std 0.0 over a large sample window — opaque black, not darkened ground.
- Black fraction of frame: 16.6%.
- Top edge: screen-horizontal at y ≈ 366–372 (column x=200 turns black at y=366, stays black to y=676).
- Right edge: coarse axis-aligned jogs, ~5–35 px between sampled rows (y=372 x≈599 … y=420 x≈595,
  with larger jumps where CJ/bike pixels overlap). At 1280x720, one texel is 10 px for a 128x128
  source and 20 px for a 64x64 source — the jogs are ≈ 0.5–3 texels of either small RT.
- r3-base.log:660-665: `f1999 draws=641 clears=2 … lum=62.0 black=19.1%`, next frame
  `f2000 … black=77.6%` (`/tmp/opencode/r3-base.log:930-934`). Draw count 641 is inside the
  normal band (traced normal frames have 639–694 draws), so the glitch frame is NOT missing
  draws at frame granularity — but r3-base has no per-draw trace, so the per-RT breakdown of
  f1999 is unknown.

### 1.2 The shadow-RT pipeline (from `/tmp/opencode/glitch-hunt.log`, 75 traced frames)

Script: `/tmp/opencode/a3/02/shadow_pattern.py`. Result: **75/75 traced frames contain the exact
same 17-draw shadow sequence** (frame size varies only in world draws). Representative frame
f1711 (639 draws, 2 clears):

| # | draws | blend (D3D enum) | meaning |
|---|---|---|---|
| CLEAR | `flags=1 color=00ffffff vp=0,0 128x128 rt=128x128 depth=0` | — | TARGET-only clear, full RT, **no depth surface** |
| 5× | `prim=5 idx=1 rt=128x128 depth=0 … tex0={256x256×2,128x128,128x256,64x64} blend=0 z=0/0 st=0 … pre=0 light=0 at=0 mask=f cull=1` | off | caster silhouettes, textured, opaque overwrite, no z/stencil/alpha-test, one shared vs program `76ec96…` |
| 1× | `prim=5 n=4 idx=0 rt=128x128 tex0=0x0 blend=1 10/1 a:10/1 pre=1 at=5` | SRC=INVDESTCOLOR(10) DST=ZERO(1) | fullscreen invert ≈ `ShadowInvertRaster` (`host/src/native/silentpatch.cpp:3095`) |
| 1× | `prim=5 n=4 rt=64x64 tex0=128x128 blend=1 2/1 pre=1 at=5` | ONE/ZERO | 128→64 downsample copy |
| 8× | `prim=5 n=4 rt=64x64 tex0=64x64 blend=1 2/1 pre=1 at=5` | ONE/ZERO | **same-size self-copies** — `tex0` size == `rt` size |
| 1× | `prim=5 n=4 rt=64x64 tex0=64x64 blend=1 1/3 pre=1 at=5` | ZERO/SRCCOLOR | `out = dst·src` combine |
| 1× | `prim=3 n=5 rt=64x64 tex0=0x0 blend=0` | off | linestrip into the mask |
| CLEAR | `flags=6 color=00000000 rt=1280x720 depth=1` | — | Z+stencil clear only; backbuffer color NOT cleared (sky drawn as Im3D) |

Blend enum decode: `host/src/gfx/d3d9_defs.hpp:242-257` (`zero=1, one=2, srccolor=3,
invsrccolor=4, srcalpha=5, invsrcalpha=6, destalpha=7, invdestalpha=8, destcolor=9,
invdestcolor=10`); prim enum `d3d9_defs.hpp:332-339` (`5=trianglestrip, 6=trianglefan, 3=linestrip`).

Backbuffer consumers of the two small RTs in the same frame (f1711 tail, draw order):

- `prim=4 n=300 tex0=64x64 blend=1 5/6 z=1/1 pre=0` — world-space alpha quad, depth-tested.
- 5× `prim=6 n=4 tex0=128x128 blend=1 2/2 z=1/0 pre=1 at=7` — screen-space ADDITIVE quads.
  Additive output `src+dst` can only brighten: **excluded as the black-block source**.
- 6× `prim=6 n=4 tex0=0x0 blend=0 z=0/0 pre=1` — opaque untextured screen quads (solid fills).
- 3× `prim=6 n=3/n=6/n=3 tex0=128x128 blend=0 z=1/0 pre=1` — **opaque screen-space tris
  sampling the 128x128 mask**; output = texel·diffuse straight to the backbuffer.
- 5× `prim=6 n=4 tex0=64x64 blend=1 5/6 z=0/0 pre=1 at=5` — screen-space alpha quads
  (`out = src·srcA + dst·(1-srcA)`) sampling the 64x64 mask.
- (`prim=4 n=6 idx=0 tex0=64x64 blend=1 1/4` (ZERO/INVSRCCOLOR, `out=dst·(1-src)`) also appears
  in some frames — a darkening multiply.)

So an opaque black block has two plausible carriers: the opaque 128x128 tris (if the 128x128
mask is black there) or the 64x64 alpha quads (if the 64x64 texel is `(0,0,0,1)` — see §2 H1).

DIAG lines in the same log: `glerrors=0 fence_waits=0 ring_wraps=… shader_failed=0` in every
window — no GL errors, no program failures, no ring stalls in traced (normal) frames.

### 1.3 Code facts (all cited, no behavior inferred from logs alone)

- RT format: `make_target_surface` (`host/src/gfx/d3d9.cpp:1543-1561`) always creates
  `GpuFormat::bgra8` and sets `opaque = (fmt == x8r8g8b8 || r5g6b5 || x1r5g5b5)`.
- GLES sampling of an `opaque` RT: `GL_TEXTURE_SWIZZLE_A = GL_ONE`
  (`host/src/gfx/renderer_gles.cpp:519-521`); Metal identical via `sample_view` swizzle
  `Alpha→One` (`host/src/gfx/renderer_metal.mm:325-332`). Non-RT textures keep BGRA bytes +
  R/B swizzle (gles:480,515-518); RTs hold true RGBA (comment gles:16-17).
- Consequence (INFERRED from the two facts above, to be confirmed by the RT-creation log in
  the patch): **if the shadow raster is X8 (no alpha), every sample of it has alpha = 1 on
  BOTH backends**, regardless of what clears/blends wrote to the alpha bits. A zero-RGB mask
  region therefore projects as *opaque* black, not transparent.
- Clear path: `dev_clear` (`d3d9.cpp:2012-2029`) → `GlesRenderer::clear` (`renderer_gles.cpp:646-708`).
  `glColorMask/glDepthMask/glStencilMask` forced open before clearing (gles:671-675); rects are
  clamped to the target (gles:683-688); Metal clamps identically (metal:479-484). No divergence.
- Viewport/scissor on RT switch: `dev_set_render_target` calls `full_viewport`
  (`d3d9.cpp:1953-1971` → `d3d9.cpp:1563-1570`), which resets viewport+scissor to the full RT
  in **shared** code — identical on both backends. Per-draw viewport/scissor are then carried
  in the DrawCall (`d3d9.cpp:1122-1124`) and clamped to the target on both sides
  (gles:795-805, metal:605-621). No divergence found by inspection.
- No ColorFill/StretchRect touches the shadow RTs in any traced frame (only the 2 CLEARs above,
  both `rects=0`).
- Feedback guard: **none on either backend**. GLES `draw()` binds stage textures
  (`renderer_gles.cpp:769-787`) and then binds the target FBO (`bind_targets` call 726, def 1262-1279)
  with no check whether a sampled texture == the bound color target, no flush, no barrier, no
  temp copy. Metal `draw()` binds the texture view (`renderer_metal.mm:559-578`) and
  `set_targets` only ends the encoder when the (color,face,level,depth) tuple *changes*
  (metal:436-444) — so the 8 self-copies run inside **one** encoder with Load/Store.
  Sampling a texture attached as the current render target is undefined in both APIs
  (GLES 3.2 §4.4.3 feedback loop; Metal: reading a texture bound for writing in the same
  pass is undefined); Apple's TBDR makes it deterministic in practice (tile load → draws →
  store, in order), which is why macOS is the stable reference.
- Cross-RT ordering (casters → invert → downsample) is safe on GLES: single game-thread GL
  context (comment gles:20), in-order execution, FBO rebind between passes. Only the
  **same-texture** read+write (the 8× 64x64 copies + the 1/3 combine) is undefined.
- The trace cannot decide same-texture vs ping-pong: it logs only sizes (`tex0=64x64`), never
  texture identities; it also logs no sampler state (mag/min/mip/address/border), no
  viewport/scissor per draw, and no mask contents. That is exactly what the patch adds (§4).
- Sampler defaults: game state defaults to POINT filtering (`ff.cpp:240-245`: mag=min=1) and
  `border_white=0` (`renderer.hpp:36`); GLES maps address 4 (BORDER) to `GL_CLAMP_TO_BORDER`
  **unconditionally** (`renderer_gles.cpp:1612`) with black/white border color
  (gles:1634-1636), Metal maps to `ClampToBorderColor` + TransparentBlack/OpaqueWhite
  (metal:1362-1370). GLES never checks for `GL_EXT_texture_border_clamp`; if address-4 were
  used without the ext, `glSamplerParameteri` would raise INVALID_ENUM — but `glerrors=0`
  in all DIAG windows, so either address-4 is unused here or the ext is present (Adreno 619
  normally exposes it). The patch logs it at startup.
- Stencil volumes are NOT this bug: every traced frame ends with balanced DECR volume pairs
  (`F(1,8,1) cull=2`, e.g. f1711 #307749-58) — consistent with `docs/audit2/06-stencil-balance.md`.

## 2. Ranked hypotheses (H1 = act on this first)

**H1 — Same-texture feedback in the 8× `rt=64x64 tex0=64x64` self-copies resolves to
stale/zero tile data for one frame on Adreno (TOP).**
Mechanism: if `tex0` IS the bound 64x64 raster (single raster, no ping-pong), each copy is a
GLES feedback loop. Adreno TBDR normally forwards in-order (hence 75/75 clean traced frames),
but a 1-frame GMEM/tile-resolution miss serves zeros for affected tiles → mask RGB = 0 there.
With the X8 `opaque` swizzle forcing sampled alpha to 1 (gles:519-521), the texel is
`(0,0,0,1)` = opaque black → the 64x64 SRCALPHA projection quads (and the world-space
`1/4`-multiply where `src=1`) stamp an opaque black block. The texel grid (20 px/texel at
64x64, 10 px at 128x128) plus POINT sampling — or simply a hard single-texel content edge —
gives the staircase; the screen-flat top edge is the projection quad's own authored edge
(all projection quads are `pre=1` screen-space). Metal is immune by construction (one encoder,
Load/Store, deterministic tile order), not by different code. Falsifier: texture IDs in the
extended trace (`rtid == t0id` for the 8 copies?) + `rt-feedback` transition line (§4).

**H2 — Caster-dropout frame: the 5 opaque caster draws don't execute, mask stays
`invert(clear)` = full-RT opaque black.**
`clear = 0x00ffffff` → float4 (1,1,1,0) (`ff.cpp:463-468`); the invert quad
(`src·(1-dst)`) turns untouched background into `(0,0,0,1)` everywhere; every consumer
(opaque tris AND alpha quads) then stamps black. All 5 casters share one vs program
(`76ec96…` in 75/75 frames), so a single program/bind failure — or one culled shadow camera —
removes all five at once. Counter-evidence: `shader_failed=0` everywhere and f1999's total
draw count (641) is in the normal band — but 5 missing draws are within noise, and f1999 has
no DRAW trace, so H2 is alive but second. Falsifier: extended trace of a glitch frame showing
the 5 `rt=128x128 blend=0` draws present (kills H2) or absent (confirms H2). Note: a fix here
would touch game logic/shared code (macOS-affecting) — harder than H1's GLES-only fix.

**H3 — Sampler/addressing explains the staircase, NOT the black (contributor, not cause).**
POINT sampling (game default mag/min=1, `ff.cpp:243-244`) turns any hard mask edge into
texel-scale steps; the trace never logs sampler state so the projection stages' real filters
are unknown (patch logs them). BORDER with the default black border samples `(0,0,0,0)` out
of range — transparent, i.e. it erases shadow, never creates black (unless the opaque
swizzle also forces the border's alpha to 1 — a real polarity trap both backends share, but
it would be persistent, not 1-frame). Rank: confirm filter via the patch; do not "fix" —
Metal uses the same desc.

**H4 — Viewport/scissor/clear partial-RT (FALSIFIED by inspection + logs).**
Full-RT clears every traced frame (`vp=0,0 128x128`, `rects=0`); `full_viewport` on every
`SetRenderTarget` in shared code; both backends clamp identically. The patch adds per-draw
vp/sc to the trace to close this for good, but no code defect was found.

**H5 — Alpha/channel mapping as root cause (FALSIFIED as cause, KEPT as amplifier).**
Mapping is faithful and identical both sides (bgra_storage only for non-RT, swizzle A=ONE both
sides, shared `color_to_float4`). It does not *create* the wrong content — but it converts any
zero-RGB mask content into *opaque* black, which is why the block is solid rather than a
dark smudge. Any fix of H1/H2 must be validated against this mapping (opaque tris need no
alpha at all).

## 3. The ONE discriminating on-device test

Apply `docs/audit3/02-shadow-rt.patch`, rebuild the Android APK (GLES-only; Metal untouched),
and rerun the existing glitch-hunt session (probe every frame + `trace_now` bursts, same as
`/tmp/opencode/glitch-hunt.log`). Then:

```
grep -E 'rt-feedback|frame-candidate|border-clamp|rt 128x128|rt 64x64' logcat.log
# and, for the glitch frame fNNNN, dump its 64x64 draws:
grep '\[DRAW\] fNNNN.*rt=64x64' logcat.log
```

Decision table (each row is a single exact log signature):

- `rt-feedback n=9 (was 9)` steady + glitch-frame draws show `fb>=0 rtid==t0id` on the 8
  copies + `smp=1/1/...` or `2/…` logged → **H1 CONFIRMED** (feedback loop executes on device).
- Glitch frame MISSING the five `rt=128x128 … blend=0` draws (or `t0id=0` on them) while the
  invert/multiply draws remain → **H2 CONFIRMED**.
- `smp=` shows `mag=1 min=1` (POINT) on the `tex0=64x64/128x128` backbuffer quads in ALL frames
  → H3 contributor confirmed (staircase mechanism); game-authored, same on Metal, do not touch.
- `rt 128x128 … opaque / alpha` creation line (new) settles the swizzle premise of H1/H5.
- `border-clamp absent` + any `GL error` after it → addressing fallback issue (not expected;
  `glerrors=0` today).

Cost of the patch when the test is over: the `rt-feedback` line fires only on count *changes*
(once at startup in steady state); the extended `[DRAW]` fields cost nothing unless tracing is
on; no extra readbacks, no behavior change. It can stay in-tree or be reverted wholesale.

## 4. Verdict (3 lines)

The 17-draw shadow-mask sequence is bit-identical in 75/75 traced frames, so the 1-frame black
block is transient mask *content*, not missing draws: the prime suspect is the GLES-undefined
same-texture feedback in the 8× 64x64 self-copies resolving to zero on Adreno, made opaque by
the X8→alpha=1 swizzle both backends share.
Apply the patch, run one hunt session, and read the `rt-feedback` / `rtid==t0id` signature:
same IDs confirm H1 (fix = GLES-only ping-pong of the 64x64 blur raster), missing caster draws
confirm H2 (game-logic fix, shared code — harder).
No behavior fix is proposed until the device picks the winner; the patch is instrumentation-only
plus a Linux unit test for its pure predicate.

## 5. What was skipped / not checked, and risk

- Skipped: vertex/UV/color data of the exact block quad (needs GPU capture beyond the text
  trace); end-to-end polarity proof of the mask (needs a 64x64 mask readback — proposed as a
  follow-up, deliberately left out to keep this patch zero-cost); exact D3D format string of
  the shadow-camera raster (now logged by the patch instead of guessed).
- Risk of the patch: near zero — GLES-only file, trace/counter/log lines only, no GL state
  touched; the trailing `[DRAW]` fields are additive but existing log parsers should be
  re-run once to confirm their regexes still match.
