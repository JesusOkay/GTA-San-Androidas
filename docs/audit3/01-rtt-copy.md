# 01 — RTT copy paths behind glitch #1 (whole 3D world black, HUD fine, 690 draws)

- Date (UTC): 2026-12-05. Role: research sub-agent, audit round 3, agent NN=01.
- Ponytail ultra: questioned the premise; smallest deliverable that decides the issue.
- Scope respected: no existing file edited, no build, no adb/device. Outputs: this report,
  `docs/audit3/01-rtt-copy.patch` (Android/GLES-only instrumentation, env-gated, default off),
  scratch `/tmp/opencode/a3/01/` (analysis + standalone signature test).

## 0. TL;DR

Every normal traced frame ends with the same pass: **two fullscreen additive quads
(`prim=4 n=6`, `pre=1`, `tex0=2048x1024`, `blend 5/2`) drawn onto `rt=1280x720`,
~23 draws before the end of frame, HUD after** (MEASURED, f1921 #468947–468948,
`host/src/gfx/renderer_gles.cpp:1821` trace format). No draw in 62,195 `[DRAW]` lines
ever targets a 2048x1024 surface, so that texture is filled by a non-draw copy path.
**But the blend math refutes the naive story**: `5/2` = `SRCALPHA/ONE` (additive,
`d3d9_defs.hpp:243-248`, `renderer_gles.cpp:187-205`, Metal `renderer_metal.mm:164-182`),
so `out = src·α + dst`: a *black* copy texture is a **no-op**, it cannot blacken the world.
Glitch #1's pure-black world therefore needs either (a) different consumer state in f1906
(blend/texture — no `[DRAW]` lines exist for that run to check), or (b) the world itself
failing to paint (skipped draws / black lighting / cleared-over backbuffer). Ranked below
with the one test that discriminates all of them.

## 1. The prime-suspect pass (MEASURED)

Normal frame f1921 (685 draws, `glitch-hunt.log`), tail:

```
#468946 prim=5 ... rt=1280x720 tex0=32x32  blend=1 pre=0 light=1 ...   <- last world draw
#468947 prim=4 n=6 idx=1 rt=1280x720 depth=1 vs=0 ps=0 stages=1 tex0=2048x1024
        blend=1 5/2 op1 a:5/2 op1 mask=f z=0/0/f8 st=0 ... pre=1 light=0 fog=0/0 at=7
#468948 (identical second quad)
#468949...#468971 HUD (pre=1, light=0, small/untextured sprites, radar 128x128)
```

Signature, stable across all 75 traced frames (`/tmp/opencode/a3/01/copy_sig`
sorts by draw `#` — logcat interleaves same-millisecond lines, so file order is not
emission order; exit 0 on `glitch-hunt.log`):
2 quads (3 in city scenes f2266+, where the 3rd is `prim=4 n=1080 blend 5/6` — normal
blending, different pass), always at index `ndraws-25..ndraws-22`, always `rt=1280x720`,
always `tex0=2048x1024`, always `blend 5/2`, always `pre=1 light=0`.
f1906 (`r3-base.log`): `draws=690 clears=2` vs local baseline 679–685 (f1831–f2073) — +5..11,
within normal culling variance (f1893=638, f2012=658 exist), so counts alone prove nothing.

## 2. Every path from rendered pixels back into a sampled texture

| # | D3D9 entry (`d3d9.cpp`) | GLES calls (`renderer_gles.cpp`) | Metal (`renderer_metal.mm`) | Ordering / state verdict |
|---|---|---|---|---|
| P1 | `dev_stretch_rect` :1924-1935 → `renderer->stretch` | `stretch` :883-901: cached FBOs for src+dst (`fbo` :1188), bind READ+DRAW, `glDisable(SCISSOR)`, `glBlitFramebuffer`, `glEnable(SCISSOR)`, `bound_fbo_=~0u` | :760-803: fresh render pass, `loadAction=Load` on dst, textured quad, `end_encoder` first | Same-frame, in-order in both (GL command stream / Metal encoder chain). Scissor forced off+on in GLES; Metal scissor defaults to full target. Viewport untouched by both. `GL_READ_BUFFER` never set anywhere in GLES — FBO default `COLOR_ATTACHMENT0` is correct. y-flip: both copy "D3D row r → D3D row r" for full-rect (D-10 in `gles-vs-metal.md`, verified). **No functional divergence.** Silent-failure asymmetry: GLES returns silently on format mismatch or incomplete FBO; Metal would fail encoder creation. Measured: 0 `incomplete`, 0 GL errors in all logs. |
| P2 | `dev_get_render_target_data` :1899-1909 → `renderer->read_back` (+ `dev_get_front_buffer_data` :1911 delegates with backbuffer) | `read_back` :913-935 → `read_rgba` :1801-1813: binds cached FBO on READ, `glReadPixels`, restores READ to `bound_fbo_` (**or 0 if `~0u`** — minor wart, next user binds explicitly so harmless) | :817-846: blit to Shared buffer, `submit` + `waitUntilCompleted`, CPU copy | Synchronous in both. GLES restores READ-FBO to 0 when a `stretch`/`probe` set `bound_fbo_=~0u` (INFERRED harmless: every consumer binds explicitly). CPU round-trip; the game would not do this per-frame for postfx (perf). |
| P3 | `dev_update_surface` :1851-1873: CPU `memcpy` + `upload_level` if dst is a texture | `upload` :556-593 (`glTexSubImage2D`, pitch handling, CPU-side BGRA→RGBA for RT textures since `bgra_storage=false` for RT) | :403-434 (`replaceRegion` if Shared+idle else staging blit) | **Trap (INFERRED, shared code)**: `surface_storage` (:1832) allocates *zeroed* guest memory (`guest_memory.cpp:107-130` memsets on both recycle and fresh reserve — MEASURED) *without* GPU readback. A direct `UpdateSurface(backbuffer→texture)` with no prior `GetRenderTargetData` uploads **black**, deterministically, on both backends. Would be permanent, not 1-frame — kept as H4 variant only. |
| P4 | `LockRect` on RT surface `surf_lock_rect` :737-764: **does** `read_back` into storage (:752-754); `tex_lock_rect` :626/:543-571 allocates zeroed storage, no GPU read; `UnlockRect` :766-775 → `upload_level` :510-530 | `read_back` then `upload` as above | same as P2/P3 | Lock-then-unlock of an RT texture surface = GPU→CPU→GPU round trip. Correct but slow; game use per-frame unlikely. Zeroed-storage note as in P3. |
| P5 | `SetRenderTarget(texture surface)` :1953-1971 + draw into it; `ColorFill` :1937-1951 (set_targets + clear + restore) | `bind_targets`/`fbo` :1219-1236 (`FboKey{tex,face,level,depthTex}`), `clear` :646-708 (scissored `glClearBuffer`, updates `state_.scissor` consistently — MEASURED safe) | `set_targets` :436-444 (no-op if unchanged + `end_encoder`), clear :446+ | **Ruled out for the 2048x1024 texture (MEASURED)**: zero `rt=2048x1024` draws in 62,195 lines. `ColorFill` restores targets but the *renderer-side* `bound_fbo_` is re-resolved by the next `bind_targets` via the `~0u` path only if changed — checked `gles:1219-1236`: rebind happens on FBO mismatch, safe. |
| P6 | `GetBackBuffer` :1671 (returns handle, no copy); `Present` :1631 → `present(bb)` | `show` :1750-1799: clear window FBO, sample `bb->tex` with v-flip quad, `eglSwapBuffers`; resets `state_` wholesale; `bound_fbo_=0` | :848-858 + `show` :889+: drawable, `loadAction=Clear`, present | Equivalent. GLES `show` leaves DRAW/READ = window FBO; next `bind_targets` rebinds since `bound_fbo_=0 ≠ cached FBO` (D-17 verified). The glitch probe (`run_glitch_probe` :1013-1037) also blits+reads mid-present but restores correctly. |
| P7 | `UpdateTexture` :1875-1897 (texture→texture CPU copy + upload, skips missing levels) | `upload` per level + `generate_mipmaps` (`glGenerateMipmap` on `kScratchUnit`, :903-911 — outside draw units 0..7, cache-safe by design :68-70) | :805-815 | Needs a filled source; not a root fill path. No divergence. |

Caches/shadows audit (all MEASURED in code):
- FBO cache keyed by GL texture **name** (`fbos_`, `fbo` :1188-1217). `destroy_texture` :526-552 erases entries referencing the dead name AND zeroes `state_.textures[]` (name-reuse safe). `Surface` with `owns_gpu` — release path calls `destroy_texture` (same function; no leak found).
- `bound_fbo_` shadow: every path that binds outside `bind_targets` (`stretch`, probe, `read_rgba`, `show`, `fbo`-create) sets it to `~0u`/`0`, forcing rebind. D-17 verified.
- `sampler()` :1556: mipmaps only if game asks (`k.mip`) AND `levels>1`; immutable `glTexStorage2D` textures are always mip-complete in ES 3.x, so a black-from-incomplete-texture (the classic) is impossible here. No `GL_FRAMEBUFFER_SRGB`/sRGB anywhere on either backend (only PNG output colorspace).
- Draw-time silent skips (all silent, all counted in `diag_frame_draws_` line 711 *before* the returns, so `draws=690` includes skipped draws): `bind_targets` fail :723, program 0 :726-729, vertex/index buffer null :746/:807, stream data null :752, **texture null :771**, empty scissor :798. No incomplete-FBO print exists for f1906's run.

## 3. The constraint that reframes the task

`blend=1 5/2 op1 a:5/2 op1` = `SRCALPHA, ONE, ADD` on both backends (MEASURED:
`d3d9_defs.hpp:242-258`, `renderer_gles.cpp:187-205`, `renderer_metal.mm:164-190`).
`out.rgb = src.rgb·src.a + dst.rgb`. **A black copy texture through these two quads is a
no-op.** The naive "black copy → black world" (preamble H1) is REFUTED for normal-blend
frames. Corollaries: (i) normal frames look right *either way*, so a persistent blend-mapping
bug is excluded too; (ii) for the copy to blacken the world, f1906's consumer must have had
different state (blend replace? different texture? — unknowable: `r3-base.log` has zero
`[DRAW]` lines), or the world never painted and the quads added ~nothing over the
frame-start black clear (`flags=6 color=00000000`, MEASURED in hunt `[CLEAR]` lines).

## 4. Ranked hypotheses (MEASURED vs INFERRED labeled)

- **H1 — f1906's consumer quads differed from the normal 5/2 signature** (different blend,
  different/stale texture, or extra fullscreen black quad among the +5 draws). INFERRED,
  rank 1 *for the copy angle*: it is the only way the traced pass produces black. Proof
  needs `[DRAW]` for a glitch frame — the patch (§6) logs exactly these quads
  (blend+texture+rt) whenever they sample a ≥1024-wide texture (~2–3 lines/frame).
- **H2 — world draws silently skipped (texture/buffer null, empty scissor, target fail),
  backbuffer keeps frame-start black clear.** INFERRED, rank 2: fits pure black + HUD +
  normal counts (skips still count at `:711`) + `clears=2`; HUD uses different
  buffers/textures. Patch counts skips per reason (§6); any nonzero `skips=` on a glitch
  frame confirms, zeros kill it.
- **H3 — scene lighting black for one frame** (bad light color/dir in `vs_consts`/FF
  uniforms; audit2/16 covers NaN *sources* in shaders, this is bad *values* from game
  code or a stale/corrupt UBO write). INFERRED, rank 3: fits everything (all world draws
  are `light=1`, HUD/sky-quads are `light=0`; fog is off `fog=0/0` so fog-glitch is OUT —
  MEASURED). Note `uniform()` `:1372-1381` dedup-skips `glBindBufferRange` on byte-equal
  data — correct by construction, but a UBO-binding clobber between draws would stick;
  no evidence. Discriminate via H2's backbuffer checksum: skipped draws leave *exactly*
  clear-color black; bad lighting leaves computed ~black (alpha/rounding differ) — plus a
  lighting-uniform dump if H2 is clean.
- **H4 — the 2048x1024 texture was fresh-zeroed (D-02 `clear_tex_image_`, `:503-522`) and
  the per-frame copy never landed** (stretch silently skipped: format guard, `!read||!draw`,
  or the texture (re)created that frame with the copy targeting the old object). INFERRED,
  rank 4 as *world-black cause* (blocked by §3: additive no-op) but rank 1 as *copy-content
  cause* — and it is the standing explanation for the cyan→black change after D-02
  (preamble). Patch logs every copy call + a 1-px mean of the copy right after the blit.
- **H5 — backbuffer re-cleared / ColorFill'd black after the world, before HUD.**
  INFERRED, rank 5: `clears=2` matches normal (shadow RT + backbuffer at frame start —
  MEASURED f1921), so this needs the two clears to be *redistributed*, not added. Patch
  logs clear order/flags/target per frame; a backbuffer clear after draw #N confirms.
- **H6 — Adreno tile-resolve loss / FBO content loss mid-frame** (FBO switch, resolve
  drop). INFERRED, rank 6 (lowest): no `glInvalidateFramebuffer` exists in the backend
  (MEASURED — grep finds none), no reset near f1906 (single `swap chain` line at startup
  in `r3-base.log`), FBO cache + `bound_fbo_` discipline verified (D-17), 0 GL errors.
  Only via elimination.

Explicitly NOT repeated: 0-draw frames (falsified H1 in `h1-diag.log`), stencil
imbalance, surface/context loss, stream-ring fence race (`fence_waits=0`), GL errors,
FBO incompleteness, file-open storm, NaN-guard sources (audit2/16), mip-incompleteness
(impossible, §2).

## 5. What the patch does not do (ponytail-ultra)

No fix: confidence is below the bar (§3 blocks the obvious one; H1–H3 need device proof).
No Metal touch, no shared-code touch — the patch is `renderer_gles.cpp`-only, env-gated
(`MA_COPY_TRACE`, default off ⇒ zero behavior/log change, Metal path byte-identical).
No always-on heavy tracing: copy calls are ~1–3/frame; consumer log ~2–3 lines/frame;
the 1-px means are two blits + 8 bytes of readback per frame.

## 6. Discriminating on-device test (ONE test)

Setup (orchestrator): apply `docs/audit3/01-rtt-copy.patch` (`git apply --check` first),
build `android-arm64`, add `"MA_COPY_TRACE"` to the `abKeys` allow-list next to
`GameActivity.java:228` (one line, not in patch since that file is shared policy), then:

```
am start ... --es MA_COPY_TRACE 1   # plus existing MA_GLITCH_EVERY 1
adb logcat -s MacAndreas:V | grep -E "COPY|COPYDIAG|GLITCH.*frame-candidate"
```

Play until one `frame-candidate ... saved` with world-black/HUD-fine. Then read that
frame's `[COPY]`/`[COPYDIAG]` lines (same `fNNNN`):

- `sample tex=2048x1024 blend=1 5/6...` (or any blend ≠ `5/2`), or a `sample` line with a
  *different* texture size, or a third fullscreen `sample` → **H1 confirmed** (consumer
  differed). Fix direction: find why the game picked another effect/texture that frame
  ( taxed streaming / effect state), not a renderer fix.
- `blend=... 5/2` normal but `COPYDIAG skips=t/p/s/x/c nonzero` → **H2 confirmed**
  (reason letter names the culprit: t=target, p=program, s=stream, x=texture, c=scissor).
- `sample` normal 5/2, `skips=0`, `blit dst=2048x1024 mean≈0,0,0` right after the copy →
  **H4 confirmed for the copy** (copy delivered black) — then check whether the world is
  *exactly* clear-black (H2/H5 territory) or computed-black (H3).
- `sample` normal, `skips=0`, `blit ... mean≈scene`, backbuffer still black →
  **H3/H5**: world failed or was cleared over; next step is a lighting-uniform dump
  (follow-up patch, not this one).
- All normal + world black → **H6** by elimination; escalate to driver counters.

## 7. Linux check included

`/tmp/opencode/a3/01/copy_sig.cpp` (standalone `g++`, no repo deps): asserts the §1
signature on a `[DRAW]` trace — exactly-two (or the known city third) fullscreen
`2048x1024` sampling quads near frame end, `blend 5/2`, never an `rt=2048x1024` draw.
Passes on `glitch-hunt.log` (70/70 frames); doubles as the regression detector for the
trace format the on-device test relies on.

## Verdict (3 lines)

The traced fullscreen-copy pass cannot blacken the world with its normal additive blend —
a black copy is a mathematical no-op — so glitch #1 is a changed consumer (H1) or a world
that never painted (H2/H3), not a bad blit. The patch logs exactly the copy calls,
per-reason draw skips, and the consumer quads' blend/texture for a few lines per frame.
Run the §6 test: the `sample`/`skips`/`blit-mean` triplet for the glitch frame names the
culprit outright.

Skipped / not verified: which game effect owns the two quads (needs symbols, irrelevant to
the mechanism); `r3-base.log` neighbor-frame draws (no `[DRAW]` there by design); exact
`+5 draws` content in f1906 (same reason — the patch covers it going forward).
