# Audit 3 / 04 — Object-lifetime aliasing (GLES name recycling + COM/guest ABA)

Agent NN=04. Ponytail ultra: the GLES layer already contains the "obvious" fix
(FBO purge on destroy); this report does NOT propose re-doing it. The remaining
hole is one layer up, in `host/src/gfx/d3d9.cpp`, and it is small.

## Question

Could a GL object (texture/renderbuffer/FBO/buffer) be deleted and its name
recycled while a renderer cache still refers to it — or could a cache keyed by
GL name / host pointer return the wrong object — explaining all three
1-frame transients (f1906 all-black world, f1999 black ground block,
f2185 black sky + blue wedge)?

## GLES cache inventory (all caches, `host/src/gfx/renderer_gles.cpp`)

| # | Cache / shadow state | Key | Verdict |
|---|---|---|---|
| 1 | `fbos_`, `std::map<FboKey, GLuint>` (:1930), filled in `fbo()` (:1188–1217), looked up in `bind_targets()` (:1219–1236), `stretch()` (:889–890), `read_rgba()` (:1802), glitch probe (:1024) | raw GL texture names (`color`/`depth` + face/level, :352–358, :1224) | PURGED on destroy — `destroy_texture()` erases every entry referencing `t->tex` and deletes the GL FBOs (:531–537). Name recycling is safe **iff destroy always runs**. |
| 2 | `bound_fbo_` (GLuint) + `bound_color_`/`bound_depth_` (`GpuTexture*`, :1926–1928) | — | `bound_fbo_` invalidated when the bound texture dies (:538–540). The raw pointers dangle after free, but the only use is pointer-equality for that same invalidation; worst case is a redundant rebind. Benign. |
| 3 | `state_.textures[]` per-unit GL names (:1153, rebound in `draw()` :774–778) | unit index | SCRUBBED on destroy (:545–549, with comment explaining exactly the recycle hazard). Safe. |
| 4 | `state_.samplers[]`, `programs_` (:1931), 1-entry `last_program_` memo (:1383–1392), `vaos_` (:1932) + `last_layout_` memo, `BoundUniform` content+lap cache (:1372–1381) | sampler desc / shader bytes / layout bytes / uniform bytes | Never keyed by GL names or host pointers. Safe. |
| 5 | `Ring` vertex/index/uniform stream buffers (:1263–1361) | offsets, never names | Never destroyed mid-run; per-draw `glBindVertexBuffer` always re-emitted for used streams (:749–756). Index-buffer `ELEMENT_ARRAY_BUFFER` binding lives in the VAO, but deleted GL buffers detach from all VAO bindings per spec, and VAOs only store *formats*, never buffer names (:1499–1554). Safe. |
| 6 | Scratch unit 15 for create/upload/mipmap (:70, :489, :564, :908) | — | Outside `state_` tracking (which covers 0..7, `kMaxStages`=8) by design; nothing ever samples unit 15. Benign. |
| 7 | `read_rgba()` READ-FBO restore (:1811), `show()` full-`State` reset (:1781), `draw_light_pools()` reset (:875) | — | All force rebind on the next draw. Safe. |

INFERRED (by code read): inside `renderer_gles.cpp` there is **no remaining
name-keyed cache that can alias** — the FBO purge + texture-bind scrub closed
that class. The residual risk is *upstream*: the wrong `GpuTexture*` being
handed to `set_targets()`/draw in the first place.

## d3d9 destroy path (`host/src/gfx/d3d9.cpp`)

Device slots holding guest IDs (`Device`, :360–382): `render_target` (:373),
`depth_stencil` (:374), `textures[16]` (:372), `streams[8].buffer` (:370),
`indices` (:371). `rebind()` (:409–417) add-refs the new value and releases the
old, so a resource bound through `Set*` normally cannot die — **except**:

- `Texture::~Texture` (:419–431) force-destroys every level surface with
  `com_objects().destroy(s)` (:422), which **ignores refcounts**
  (`ComObjects::destroy`, `host/src/win32/com.cpp:240–253`). But
  `d.render_target`/`d.depth_stencil` hold *surface* guests, and
  `surface_add_ref`/`surface_release` forward to the *container* (:455–469),
  so the device's bind never kept the surface itself alive. Releasing a texture
  to zero while one of its surfaces is still bound leaves a **dangling guest
  ID in a device slot**. Every draw/clear re-resolves it with `com_get`
  (:1095–1096, :2018–2019) and silently draws into nothing (`bind_targets`
  false → draw skipped) when it resolves to null.
- Worse, reuse is deterministic, not probabilistic: `GuestAllocator::free`
  pushes onto a **LIFO** per-class free list (:141–159 of
  `host/src/guest_memory.cpp`) and `alloc` pops it (:111–116); `ComObjects`
  slots are likewise LIFO (`take_slot` :189–194, `wrap` :156–159). A freed
  guest address **and** slot are handed to the very next same-size object.
  If that object is also a `Surface` (very likely during streaming: shadow /
  reflection RTs, render targets are all `Surface`), the stale device slot
  passes the `com_get<Surface>` type check (`com_object.hpp:33–40`) and
  **silently resolves to a different surface**. `target_of()` (:710–715) then
  yields the wrong `GpuTexture*` → the frame renders/clears/StretchRects the
  wrong target. Next frame's `SetRenderTarget` calls overwrite the slots, so
  the corruption lasts **exactly one frame** — the signature of all three
  transients.
- `setup_swap_chain()` (:1596–1605) force-destroys backbuffer/auto-depth the
  same way, but it rebinds the slots to 0 first (:1596–1597), so only
  game-held (already-invalid post-`Reset`) guests dangle. Lower risk.
- `Buffer`/`Texture`/`Surface` dtors correctly guard on
  `gpu && g_device && g_device->renderer` (:428, :435, :442); level surfaces
  never own GL objects (`owns_gpu=false`, `create_level_surface` :788–806),
  and `target_of()` is null-safe (:710–715).

## Metal comparison (`host/src/gfx/renderer_metal.mm`)

Immune to both classes by construction: `destroy_texture`/`destroy_buffer`
`retire()` the `id<MTLTexture>`/`id<MTLBuffer>` against the GPU serial
(:337–343, :359–367) so in-flight work can never observe a recycled object;
there are no integer-name-keyed caches (buffer pools keyed by *size* :1429,
in-flight sets by serial :1433); Objective-C references are refcounted and
never alias. The game-visible refcount bug above exists on macOS too, but
Metal's deferred retirement + no name recycling hides it.

## Log evidence (MEASURED)

- `/tmp/opencode/r3-base.log` (113 KB): 9 `[GLITCH]` lines. Three distinct
  1-frame events at `f1906 draws=690` (whole world black, HUD ok),
  `f1999 draws=641` + `f2000 black=77.6%`, `f2078..2080`. `progs=97` at every
  event (no shader-compile stall). **Zero** `GL error` / `incomplete` lines,
  **zero** `dsy shader` lines. **Zero** texture/buffer create/destroy log
  lines exist anywhere (the 2 grep hits for "release" are MANIFEST hook
  names) — churn is currently uninstrumented, so the logs can neither show
  nor exclude a destroy near a glitch frame.
- Indirect churn proof: `[D3D9] frame` lines show GPU buffers 390 (3.3 MB,
  148 renames) at f1200 → 1242 (6.6 MB, 8012 renames) at f1800: **+852 live
  buffers in 600 streaming frames**. Texture creation is not counted at all.
- `/tmp/opencode/glitch-hunt.log` (16.9 MB, 62,194 `[DRAW]`, 75 traced frames
  f1711–f2313): every traced frame issues exactly 6× `rt=128x128` + 11×
  `rt=64x64` shadow draws — the shadow RTs are persistent, no RT churn in
  the trace. Draw counts climb with streaming (639→1138) with single-frame
  dips against the trend: f1893 −47, f2012 −23, f2178 −56, f2282 −38,
  f2298 −89. A dip is either frustum culling or a batch of draws skipped on
  null resources (`gather_streams` false :1178–1182, null texture :770–773,
  null RT :1221–1223) — the logs cannot discriminate (skips use `log_once`).
- The f2185 glitch frame itself was **not** traced (nearest traced frames are
  f2178/f2206), so no per-draw state exists for any glitch frame in either log.

## Ranked hypotheses

- **H1 (primary): stale device slot → wrong render target (d3d9 ABA).**
  Force-destroy of a still-bound level surface (`d3d9.cpp:419–424`) + LIFO
  guest-address reuse (`guest_memory.cpp:107–159`) + LIFO slot reuse
  (`com.cpp:153–208`) → `d.render_target`/`d.depth_stencil` re-resolves to a
  different `Surface` for the frames until the game re-sets them (usually the
  very next frame). Victim determines the look: backbuffer/colour copy →
  f1906 black world; shadow 128×128 RT → f1999 black block sampled by the
  ground projection; sky/background RT or its copy → f2185 black sky.
  INFERRED mechanism (proven by code + executable model in scratch); game-side
  trigger (release-while-bound during streaming) not yet observed.
- **H2: GLES destroy-while-current.** `color_`/`depth_` raw pointers dangle
  after `destroy_texture` until the next `set_targets()` (every draw/clear
  calls it first: `d3d9.cpp:1099,2018,2020`). Window is one Reset path only.
  Benign in practice; kept as detector event, not fix target.
- **H3: stale-null texture/stream slots → skipped draw batches.** Explains the
  traced draw-count dips as an alternative to frustum culling. Detector
  discriminates (H3 logs without H1).
- **H4: GL-name recycling inside GLES (FBO cache, units, VAOs).** CLOSED by
  committed code (`renderer_gles.cpp:531–549` + spec detach rules). Ranked
  last; no action.

## Patches (in `docs/audit3/04-lifetime.patch`, Android-gated, vs current tree)

- **Detector** (cheap, log-bounded): `d3d9.cpp` draw-resolve logs once per
  distinct slot value when `render_target`/`depth_stencil` is set but resolves
  to null (`log_once` dedups); `renderer_gles.cpp::destroy_texture` logs when
  the destroyed texture is still the current target. Cost is ~zero on the
  happy path (one null check already taken, pointer compares on destroy).
- **Fix** (separate hunk): `Texture::~Texture` uses `release()` instead of
  `destroy()` for level surfaces on Android and nulls survivors'
  `texture` back-pointer (safe: `target_of`, `surf_lock/unlock_rect` are
  already null-guarded). This restores the standard D3D9 invariant
  *bound ⇒ alive*; unbound surfaces still die in the destructor as before.
  No `renderer_metal.mm` change; macOS path byte-identical (`#else` keeps
  `destroy()`).
- **Linux unit test** `tests/gfx/test_lifetime.cpp` (+ ctest entry
  `gfx.lifetime_alias`): executable LIFO-allocator + slot-table model proving
  (a) the old path re-resolves a stale slot to a different object (hazard),
  (b) the fixed path keeps a bound child alive until unbind and then frees it.
  Self-contained, builds on Linux and Android. It tests the fix *rule*, not
  the COM wiring (a full COM-level test needs a device/EGL harness).

## Discriminating on-device test (orchestrator runs this)

1. `git apply --check docs/audit3/04-lifetime.patch && git apply
   docs/audit3/04-lifetime.patch`, rebuild the Android APK with the same
   preset as r3, install, free-drive the same streaming route ~3 min with
   `adb logcat | grep -E "LIFETIME|GLITCH"`.
2. Signatures: `[LIFETIME] dangling render_target/depth_stencil slot …`
   within ±5 frames of a `[GLITCH]` frame → **H1 confirmed** (apply the fix
   hunk permanently). `[LIFETIME] destroy_texture … while still current`
   only → H2. Neither, with glitches persisting → **H1/H2 falsified**, hand
   back to texture-upload/sampler auditing (the dips were frustum culling).
3. Cost: detector adds no per-frame GL work and at most a few log lines per
   distinct slot value; leave it in for one drive, then keep or drop.

## Verdict

- The GLES name-recycling class is already fixed in-tree; the live hole is a
  d3d9 refcount bypass (force-destroyed bound surfaces + deterministic
  LIFO/LIFO address+slot reuse → one-frame wrong-target rendering).
- Ship the detector on the next drive to confirm, then the one-line
  `destroy→release` fix; both are Android-gated and Metal-identical.
- If the drive shows no `[LIFETIME]` near glitches, this audit is falsified
  and the cause lies outside object lifetime.

---
*Skipped: per-draw `glGetFramebufferAttachmentParameteriv` verification (too
costly on Adreno); auditing `ff.cpp`/`sm_msl.cpp` shader code (other agents'
scope). Risk: the game-side release-while-bound trigger is inferred, not yet
observed — the detector exists precisely to close that gap.*
