# 03 — Sky geometry: black sky + blue wedge (glitch_002185), road stripes

Role: research sub-agent NN=03. Repo `/home/jesus/.src/MacAndreas`
(all paths below relative to it; working tree holds uncommitted user work,
nothing was edited — only new files under `docs/audit3/` + scratch).
Status labels: **MEASURED** = ran a log/test/pixel scan myself;
**INFERRED** = reasoned from code, marked as such.

## 1. What the glitch is (MEASURED)

`glitch_002185.png` (1280x720, pre-guard hunt APK, probe `CORRUPTION f2185
mean=58.15 p64=49.2% bbox=0.72` in `/tmp/opencode/glitch-hunt.log:42498`):
pixel scan (PIL, step 2) gives **59.7% pure black**, a blue wedge in the
top-right with bbox x 1000–1279, y 0–202 (crop in
`/tmp/opencode/a3/03_wedge.png`). The wedge is one surviving sky triangle
(possibly a 2-triangle strip — there is a vertical seam): left edge runs
from the top edge down to an apex at ~(1145,200), colors grade
blue→violet (`#2429e2` → `#3740ff`), i.e. **plausible sky vertex colors
with wildly wrong positions**. HUD (clock, fist, red bar, money, radar)
draws intact OVER the wedge and over the black, so the wedge is 3D
under the HUD. Near geometry (CJ, bike, walls, ground) is correct.
Palm trunks are visible against the black at the top: only alpha-tested
cutouts survive there.

Post-guard baseline (`/tmp/opencode/r3-base.log`, APK built after the
`isnan/isinf` guard): 4 anomaly PNGs scanned — `1906` black=97.5%
blue=0.0%, `1999`/`2078` black≈19% blue=0.0%, `1424` black=6.4% blue=0.0%.
**Zero blue in all post-guard frames** (MEASURED). The hunt run that
produced `2185` (pre-guard) also produced `1602` (blue=1.6%) and `1674`.
The wedge class appears gone after the guard.

## 2. The sky draws (MEASURED)

Every traced frame opens the backbuffer pass the same way (e.g. `f2313
#798975–78` in `glitch-hunt.log:63840-43`, identical pattern in `f1711`):

| draw | prim | n | meaning |
|---|---|---|---|
| #798975 | 4 = trianglelist | 30 idx | 10 sky gradient tris, untextured, blend 5/6 (SRCALPHA/INVSRCALPHA), z=0/0 (no depth test/write), pre=0, at=5 (alpha GREATER), cull=1 (none), vs=0 ps=0 |
| #798976–78 | 2 = linelist | 26 idx ×3 | 13 segments ×3, same state |

i.e. the first world-space, fixed-function, vertex-colored, blended,
depth-off indexed draws of the frame — the sky/horizon Im3D background.
`idx=1` does NOT say UP vs dynamic-VB: `[DRAW]` cannot distinguish them
(proven in `docs/audit2/05-d3d9-up-streams.md` §2). `f2185` itself was
never traced (only the probe line exists), so the f2313 pattern is the
exemplar, per the task brief.

## 3. Geometry-delivery audit: the "wrong count/offset" class is FALSIFIED

Checked every `D3DPRIMITIVETYPE` (values in
`host/src/gfx/d3d9_defs.hpp:332-338`: 1 point, 2 line, 3 strip, 4 list,
5 strip, 6 fan) through `primitive_vertices()` (`host/src/gfx/d3d9.cpp:1031-1041`):

| prim | code | D3D PrimitiveCount→vertices | verdict |
|---|---|---|---|
| 1 pointlist | `count` | n points | correct |
| 2 linelist | `count*2` | 2 per segment | correct |
| 3 linestrip | `count+1` | n+1 | correct |
| 4 trianglelist | `count*3` | 3 per tri | correct |
| 5 strip / 6 fan | `count+2` | n+2 | correct |

So `f2313 #798975 prim=4 n=30` = 10 tris and `prim=2 n=26` = 13 segs are
decoded correctly; **no prim type maps to a wrong vertex/index count**.
Downstream, all four producers (`dev_draw_primitive:1298`,
`dev_draw_indexed_primitive:1332`, `dev_draw_primitive_up:1407`,
`dev_draw_indexed_primitive_up:1435`) feed `index_count=n` /
`vertex_count=n` consistently into `DrawCall`, and both consumers honor
them: GLES `glDrawElementsBaseVertex(mode, index_count, …)` /
`glDrawArrays(mode, first_vertex, vertex_count)`
(`host/src/gfx/renderer_gles.cpp:804-822`, mode table `:233-242` maps all
6 types, default=TRIANGLES covers prim 4); Metal `drawIndexedPrimitives:
indexCount:` / `drawPrimitives:vertexStart:vertexCount:`
(`host/src/gfx/renderer_metal.mm:688-716`). The staged paths rebase
indices to a 0-based window (`rebase_indices`, `d3d9.cpp:1198-1219`) and
leave `base_vertex=0`; the resident paths pass `base_vertex=base`
(`:1372`) with `index_offset=start_index*isize` (`:1362`) used as a byte
offset in both APIs — all correct. 16 vs 32-bit (`index32`, `GL_UNSIGNED_
INT/SHORT`, `MTLIndexType`) is threaded correctly, including UP
(`:1447`). Only nits found (benign, game never triggers): the range
check `static_cast<uint64_t>(start_index + n)` adds in uint32 *before*
widening (`d3d9.cpp:1349`) — overflows only for absurd inputs; and a
negative combined `base+lo` is skipped-staged but rendered-resident
(`:1363` vs `:1387-1389`). Triangle fan is expanded to a list on Metal
(`renderer_metal.mm:652-687`) but passed as `GL_TRIANGLE_FAN`+baseVertex
on GLES — functionally equal per spec; if Adreno mishandled it the
artifact would be persistent, not 1-frame (INFERRED, rank low).
`D3DRS_CLIPPING` (rs 136) is default-set (`ff.cpp:206`) and never read —
ignored identically on both backends, so it cannot diverge them.
`widen_black_mask` (`d3d9.cpp:45-82`) early-outs for `pre=0`, so sky is
untouched. **Conclusion: no count/offset/stride bug of the
"giant wedges + vanishing tris" shape exists in this path.**

## 4. Vertex-transform audit: GLSL epilogue vs MSL (MEASURED by falsifier)

Sky draws use vs=0/ps=0 → `ff_vertex` non-pretransformed branch
(`ff.cpp:753`: `o.pos = u.wvp * P`, + half-pixel nudge) and the single
shared epilogue in `generate_glsl` (`ff.cpp:1126-1134`):

```glsl
bool bad_pos = any(isnan(o.pos)) || any(isinf(o.pos));
gl_Position = bad_pos ? float4(2.0,2.0,2.0,1.0)
                      : float4(o.pos.x, -o.pos.y, 2.0*o.pos.z - o.pos.w, o.pos.w);
```

MSL needs no epilogue (Metal NDC == D3D NDC; viewport handles rows) —
`vs_main` returns `o.pos` untouched (`ff.cpp:733-734`, `renderer_metal.mm`
viewport `:596-599`). The remap itself is exact for finite inputs
(clip tests `-w≤x≤w`, `-w≤y≤w`, `-w≤2z-w≤w` ⟺ `-w≤x≤w`, `-w≤y≤w`,
`0≤z≤w`). The programmable path (`sm_msl.cpp:81-82`) also emits D3D
clip-space `o.pos`, so the same guard covers it — no double remap.
The guard is **uncommitted working-tree work** (`ff.cpp` mtime
21:59:59, after the 21:57 hunt capture; `git log -S bad_pos` empty):
the hunt APK that drew the wedge did NOT have it; the r3 APK does.
Snippet compiles as `#version 320 es` (MEASURED:
`glslangValidator -S vert` → valid, `scratch/03/epilogue.vert`).

Falsifier (`scratch/03/falsify.cpp`, strict-IEEE fp32, homogeneous
Sheridan–Hodgman clip in float64 + 1280x720 area metric, 52 triangles):
- **37/37 agree**: sane sky shapes, magnitude sweep 1e0–1e30, one-huge-
vertex to 1e10, all `w∈{1e-20…-1, ±0, denormal}`, behind-camera,
straddling `w=0`, NaN-everywhere (both drop). No divergence for anything
a game matrix can produce. FP32 `2z-w` rounding never flips a clip test
below ~1e19.
- `one-huge-3e38`: input finite, guard silent, but `2z-w` overflows to
+Inf *after* the check → rasterizer input non-finite (undefined,
wedge-capable). Needs |z|≳1.7e38 — not game-plausible. Residual, no fix.
- 1–2 non-finite verts of 3: guarded = screen-clipped sliver (up to
~200k px² in the synthetic worst case) vs Metal-assumed drop (area 0).
Bounded and on-screen — the accepted price of the guard (a per-vertex
shader cannot do better than pinning the bad vertex just off-frustum).
- Unguarded (pre-guard APK): NaN reaches the rasterizer in **all 15
non-finite cases** → implementation-defined coverage, i.e. exactly the
Adreno screen-sized wedges observed (INFERRED mechanism, MEASURED
outcome correlation §1).

## 5. Ranked hypotheses

- **H1 — non-finite clip coords (NaN/Inf in a sky vertex or in the WVP
matrix) rasterized unguarded by the pre-guard APK.** Explains black sky
(all/most sky tris clipped or degenerate) + one surviving wedge (the
falsifier's UNDEFINED class) + pure-blue vertex colors + HUD intact.
Preliminaryly FIXED by the uncommitted `bad_pos` guard
(`ff.cpp:1131-1133`): MEASURED zero-blue in all post-guard PNGs.
Confidence: high for mechanism, medium-high for closure (needs the
on-device confirmation in §7).
- **H2 — torn/stale WVP or vertex data for exactly one frame.**
Uniform ring is fenced (`fence_waits=0`, `gles-vs-metal` R-01/02/03) and
dynamic VBs orphan on DISCARD (`d3d9.cpp:816-819`, `renderer_gles.
cpp:625-637`); no evidence of tearing, and tearing would more likely
shift than NaN-ify. Low; the §7 dump distinguishes it (finite-but-
wrong WVP/verts vs NaN).
- **H3 — misindexed sky geometry (wrong stride/base/range).**
FALSIFIED by §3 audit (counts, offsets, 16/32-bit, rebase all correct
for every prim type); kept only because `[DRAW]` still cannot tell UP
from resident (`05` §2d) — the §6 patch closes that visibility gap.
- **H4 — triangle-fan + baseVertex Adreno quirk.** Sky draws are
list/line, not fans; fans appear right after (`prim=6 n=4` sun/glow
quads). Would be persistent, not 1-frame. Low.
- **H5 — user's "stripes across the road".** Two sub-cases: (a) line-
list corruption — mapping verified correct (§3), no evidence in logs;
(b) the black quads over the road in `001999`/`002078` (MEASURED
~19% black, straight edges, staircase right edge in 1999) — that is the
shadow-RT class from the baseline notes (128x128 RT re-projected),
owned by the shadow investigation, not sky geometry. Not pursued here.

## 6. Deliverables

- `docs/audit3/03-sky-geometry.patch` (verified `git apply --check`):
Android-only instrumentation, zero cost when off, macOS byte-identical
(no `renderer_metal.mm` touch; shared-file additions are a behavior-
neutral `bool` + 2 sets). Contents: `DrawCall.from_up`
(`renderer.hpp`), set in both UP paths (`d3d9.cpp`), `up=%u` in `[DRAW]`
plus `glitch_dump_draw()` (`renderer_gles.cpp`: when
`MA_GLITCH_DUMP=1`, dumps frame, prim/n/base/idxoff/idx32/up, viewport,
full WVP matrix, first ≤16 positions as float3/4, first ≤32 indices for
untextured depth-off pre=0 draws; ≤64 draws/process; `<resident gpu
buffer>` when the data lives in a GPU buffer).
- `scratch/03/`: `falsify.cpp` + `falsify.log` (52 cases), `epilogue.vert`
(validated), `dbg*.cpp` (model-bug autopsy, kept for honesty), patch
draft + tree copies used to generate the final patch.

## 7. ONE discriminating on-device test (for the orchestrator)

Build the patch APK with `MA_GLITCH_DUMP=1` next to `MA_GLITCH_PROBE=1`,
play the usual route until the probe logs `[GLITCH] … CORRUPTION`, then
`adb logcat -s MacAndreas:V | grep -E "GLITCH|SKYDUMP"`:
- `[SKYDUMP] fN` within ±1 frame of a glitch `fN` with `nan`/`inf` in any
`v*=` or `wvp=` → **H1 confirmed** (input-side NaN; guard already bounds
it — investigate the game-side producer, e.g. `--trap-nan` lineage).
- `[SKYDUMP] fN` present, all values finite and sane, but indices point
outside the dumped vertex window (or `up=` contradicts the expected
path) → **H3 revived** (reopen the count/offset audit with real data).
- Glitch PNG recurs with **no** nearby `[SKYDUMP]` finite-or-not anomaly
(all dumps sane) → **H1 falsified** for that frame; hand the frame to
the shadow-RT line (H5b class).

## 8. Verdict

- The count/offset/stride path is correct for all six primitive types;
the wedge class is a non-finite-input rasterization issue, not a mapping bug.
- The (uncommitted) `bad_pos` guard bounds it; post-guard captures show zero blue.
- Ship the instrumentation patch, run the §7 test, and only then decide whether any shader change beyond the existing guard is warranted.

---
ponytail ultra: skipped a shader-code fix (the guard already exists uncommitted — duplicating it would be the bigger diff); did not chase the road black-quad class (sibling shadow-RT line owns it). Risk: H1-closure rests on 4 post-guard PNGs — one instrumented run (§7) is still required before calling the wedge fixed.
