# Wave-2 independent review (UPSCALE / BENCH / HIGHFPS / T2-retire)

Scope: new files + d3d9.cpp / renderer_gles.cpp / renderer.hpp / perf / silentpatch / natives
regions named in the task. Default path (feature off) must be byte-identical.
Build: `linux-dev` configured + built in /tmp/opencode/modern/R-W2/build (exit 0);
`ctest` 31/31 pass (1 skip: game.lift_smoke, pre-existing env skip).
ASan+UBSan build of test_upscale/test_bench/test_highfps/test_retire: all pass.
Guest addresses re-verified with llvm-objdump against out/android-game/exe/gta_sa.exe.

## B1 (bug, HIGHFPS active path, crash): swim_resistance returns to a garbage address

host/src/native/highfps.cpp:249-251 (`swim_resistance`): after `guest_call`,
it pops the stack top as the return address and returns to the caller.
At the hook site (0x0068b4ab, the `call 0x68a1d0`; preceding `push esi` at
0x0068b4a8 verified in disasm) the stack top is the pushed ped, so `eip`
becomes a heap pointer. It also skips the rest of the stock tail
(0x0068b4b0: `push esi; mov ecx,edi; call 0x68aa70; xor al,al; jmp 0x68b574`).
`run_mid_hook` (host/src/dispatch.cpp:218) uses the hook's return value as
next eip; the manifest `resume: 0x0068b4b0` (manifest/highfps.yaml:22) is
never enforced. Consequence: swimming at >30 fps with the flag on jumps to
garbage (crash/hang). Default path safe (hook returns `pc` when off).
Minimal fix: consume the stock push exactly as the real callee's `ret 4`
would and honor the manifest resume:
`esp(s) += 4; return 0x0068b4b0;` (confirm `guest_call` leaves esp as at entry).

## B2 (bug, HIGHFPS active path, silent): script-queue head points into .text

host/src/native/highfps.cpp:162: `kScriptQueueOperand = 0x00468d76`.
Disasm at 0x00468d76 is code (`xorl %ebx,%ebx; rep stosl; ...;
movl $0xa8b430,%esi`), so `block_code()` reads instruction bytes
(0xA8B430BE) as a script-list head, which resolves to the zero page
(reservation is fully mapped PROT_READ|WRITE, host/src/guest_memory.cpp:57).
Result: no crash, but school/minigame/indoor-mission auto-clamp never fires;
only cutscene + letterbox clamps work. gta-reversed confirms `ScriptsArray`
is the *array* at 0xA8B430 (224 B entries) with separate `pActiveScripts` /
`pIdleScripts` heads, so a head-pointer walk needs the FV-conformant head,
not this address. Minimal fix: replace with the verified active-script head
(from FramerateVigilante source) or iterate `ScriptsArray` with an active
check; add a device-log check (`[SP] auto-clamp … school/minigame script`).

## B3 (bug, UPSCALE active path, visual): upscale_quad leaves stale raster cache

host/src/gfx/renderer_gles.cpp:1289-1291 (`upscale_quad`): `glDisable(CULL,
POLYGON_OFFSET_FILL)` but `state_ = State{...}` keeps the old `cull`,
`depth_bias`, `slope_bias` with `raster_valid=true`. Next `draw()` with
unchanged values skips re-emit (apply_raster, :2218) while GL has them
disabled → wrong culling / missing polygon offset on post-upscale draws
(HUD/world) until the values change. `show()` and `draw_light_pools()` do a
full `state_ = State{...}` (raster_valid=false) and are correct.
Minimal fix: set `state_.raster_valid = false;` in `upscale_quad`
(or save/restore cull + biases). Everything else in the quad cache reset is
coherent (program/vao/texture0/sampler0/viewport/scissor/fbo forced rebind;
textures[1..7] only cost redundant rebinds).

## B4 (bug, UPSCALE active path, visual): split draw forced to fullscreen viewport

host/src/gfx/d3d9.cpp:1188 (`note_draw` runs after key build) →
`finish_world` (:2270) calls `full_viewport` (:1646), then `call.viewport /
call.scissor` are copied from `d.st` (:1206). So the HUD draw that triggers
the split always renders with a fullscreen viewport/scissor, discarding the
game's intended sub-rect (minimap, letterbox bars). Common fullscreen-HUD
case is unaffected. Minimal fix: in `finish_world`, restore the saved
`us.native_vp / us.native_sc` into `d.st` instead of `full_viewport`
(they hold the game's last native values by construction of the S3 hook).

## Risks / nits

- R1 (risk): `dev_present` inactive→active mid-frame toggle drops one frame's
  world work (`destroy_low` rebinds to native without upscaling). One torn
  frame; acceptable, note only.
- R2 (risk): bilinear path (`upscale_now`, :2262) sets `ok=true`
  unconditionally although `stretch()` fails silently (format/FBO). Stale
  backbuffer if the blit ever fails. Return a status or keep the fallback.
- R3 (risk, shared macOS path): T2 `Texture::~Texture` release-instead-of-
  destroy + `setup_swap_chain` release change refcount semantics on Metal too
  (intended ABA fix, audit3/04). Residual leak: a guest-held level surface
  that outlives device reset never runs its GPU destroy (`retire_*` early-outs
  when `g_device/renderer` is gone, and nothing drains at teardown). Sync mode
  otherwise destroys inline at the same point as before (verified order).
- R4 (risk): second fullscreen backbuffer `Clear` mid-frame reopens the world
  phase and rebinds to low-res (present fallback then upscales all incl. HUD).
  Degraded sharpness, never corruption.
- R5 (bench compat): `bench_mode_locked` (host/src/perf.cpp:72) is true when
  only `--bench-csv` is set, so `--frame-times` output is then replaced by the
  7-column CSV. New-flag combo; document, do not "fix".
- R6 (test gap): ctest validates the `.glsl` reference files, never the
  embedded `kEasuFs/...` strings the runtime links. Verified semantically
  identical today (only comment/`precision` text differs); assert or compile
  the embedded strings in `test_upscale`.
- R7 (nit): `read_config` (d3d9.cpp:2172) probes `mod_schema()` once per
  process; keys added later need a restart (fine on device, note for tests).
- R8 (nit): `frame_pacing` calls `highfps::block_code()` every frame whenever
  `frame_limit != 30`, even with all highfps flags off (up to 256 guarded
  guest reads). Cheap but unconditional; gate on the flags.

## Verified correct (do not change)

- Default path: every UPSCALE hook branches on `cfg.active()` before any GL
  call or state mutation; `dev_present` adds one branch + flag reset;
  `GetViewport/GetScissorRect` return native values (saved at clear/Set while
  low-bound). Output is byte-identical when off; added CPU cost is one
  `read_config` per clear + one branch per draw.
- Buoyancy pair: x87-depth accounting exact (resume at 0x006c27c8 re-executes
  `fld st(1)`; 3 pushes + resume-fld == stock 4-deep), cutoff constant at
  0x858b90 is 4.0f, esp emulation matches stock `pop/add/ret 0xc`, bit-identical
  at 30 fps (ratio exactly 1.0f). Wheel friction (all 5 sites `d9 05 cc b9
  c2 00`), swim surface (`d9 05 5c cb b7 00` + `*0.1`, const 0x8708d4 = 0.1f),
  store bytes (`d9 59 08 b0 01 5e 83 c4 0c c2 0c 00`) all match the exe.
  At 30 fps / flags off every hook returns `pc` (stock bytes execute).
- `clamp_reason` / `effective_limit` / `script_class` match tests; pacing
  keeps `effective == fps` whenever configured == 30 (bit-identical).
- Bench: legacy `--frame-times` CSV path identical when bench flags absent;
  `ceil(p*n)-1` percentiles and low1/low0.1 math check against vectors;
  thread-CPU via `CLOCK_THREAD_CPUTIME_ID` on the game thread;
  `load_save` menu driver uses relative-frame timing (deterministic);
  `TIMEOUT` aborts via `finish()` + `_Exit`; bench.sh `@files` alias is
  resolved by GameActivity.java:279. Bench guest addresses spot-checked
  (0x619060 save, 0x72a4e0/0x72a4f0 weather, 0x52d150 clock, 0x50bec0/0x50c8b0/
  0x50b930 camera, 0xb5f851/0xb6f065/0xb72914/0xc2b9cc data refs present).
- T2 `RetireList`: sync mode destroys inline; deferred `collect` preserves
  retire order and runs destroys unlocked; orphan-target null guards hold
  (`target_of`, `surf_lock/unlock_rect`).
- `Renderer::create_platform` wired for both backends; Metal inherits the
  `upscale` no-op → graceful linear `stretch` fallback when on.

## Evidence

- `/tmp/opencode/modern/R-W2/build`: configure ok, build exit 0, `ctest`
  31/31 pass (12.2 s).
- `/tmp/opencode/modern/R-W2/build-asan` (`-fsanitize=address,undefined`):
  test_upscale, test_bench, test_highfps, test_retire all pass.

Skipped: on-device A/B and Fold5 validation (no adb per rules); FV-source
cross-check for the correct script-list head (B2 fix needs it).
Risk the user must know: B1 crashes swimming at >30 fps if the flag is ever
enabled; B2 silently disables the mission/school safety clamp.
