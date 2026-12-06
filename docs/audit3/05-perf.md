# 05-perf — frame-time audit (vivo V2244, Adreno 619, 1280x720, frame_limit=30)

Agent NN=05. Ponytail ultra applied: only two micro-patches with zero visual/
pacing change ship; everything else is measurement + ranked analysis.

## Method

Static inspection of the hot path (`host/src/gfx/renderer_gles.cpp`,
`host/src/gfx/d3d9.cpp`, `host/src/native/silentpatch.cpp`,
`host/src/perf.cpp`, `android/.../GameActivity.java`) plus log evidence on
disk (`/tmp/opencode/{glitch-hunt,h1-diag,iofix-verify,round2-gameplay}.log`).
Each claim is tagged MEASURED (log/code) or INFERRED. The host already has
`--frame-times` + `[PERF]` (`host/src/perf.cpp:70-105`) and
`--exit-after-frames` (`host/src/gfx/d3d9.cpp:1659-1667`,
`host/src/main.cpp:235-236`); `GameActivity.java:210-214` forwards
`--es args '...'` with `@files` expansion, and `:228-234` accepts
`--es MA_GLITCH_PROBE 0`. New: `docs/audit3/05-measure.sh` (orchestrator runs
it; probe OFF, cold run 1 vs warm runs 2+, warmup cut, stdlib stats).

## What the logs already say (MEASURED)

- Traced gameplay (`glitch-hunt.log`, probe every frame): 75 traced frames,
  62,194 `[DRAW]` → mean 829, p50 779, p95 1093, max 1138 draws/frame.
- Menu 45–100 fps (4 programs) → gameplay 6–14 fps with every-frame probe,
  11–31 fps with probe every 6 (`iofix-verify.log`), 14.7–23.3 fps mods-off
  no-probe baseline (PROGRESS). Probe readback + full-PNG captures are a
  large cost: baseline runs must use `MA_GLITCH_PROBE=0` (script does).
- `h1-diag.log` frame 2400: 403,651 draws, 1306 GPU buffers (6.3 MB),
  40,254 updates (517 MB), 6,896 renames (683 MB). `fence_waits=0`,
  `ring_wraps` 16/2713 frames, `glerrors=0`, stencil balanced every `[DIAG]`.
- Programs 4 → 83, ~all from disk cache after warmup
  (`renderer_gles.cpp:1432-1435`: Adreno compile is tens of ms/program, hence
  the cold-vs-warm split in the script).
- All GL work happens on the game thread (`renderer_gles.cpp:20`);
  `dev_present` also runs key script, camera pins and `pump_events` there
  (`d3d9.cpp:1637-1658`). No render thread exists.

## Ranked costs

| # | Cost | Est. | Evidence | Location |
|---|------|------|----------|----------|
| 1 | Fragment/GPU load: 720p × ~830 draws + overdraw (stencil shadow volumes, light pools, post `StretchRect` blits) | dominant in city areas | MEASURED draw counts; INFERRED GPU-bound (p50 varies by area, user: 5–14 fps zones) | `renderer_gles.cpp:710-881` |
| 2 | Double pacing: 30 fps limiter (`sleep_until(next-1ms)` + 1 ms spin) beating against vsync (`eglSwapInterval(_,1)` on a 60 Hz display) → 16.7/50 ms judder + a spinning core + thermal throttle | large (p95 spread) | INFERRED (needs `05-measure.sh`: p95 at ~50 ms multiples = pacing, not GPU) | `silentpatch.cpp:1154-1168`, `renderer_gles.cpp:1723`; no `eglPresentationTime` anywhere (grep) |
| 3 | Per-draw CPU: ~830 draws × up to ~10 KB UBO `memcmp`+`memcpy`+`glBindBufferRange` (`VertexUniforms` 1664 B, `VertexConstants` 4416 B, `PixelConstants` 3904 B) + ~15 GL calls → ~15–20k GL calls/frame | medium | MEASURED sizes/counts (`renderer.hpp:67-77`, `ff.hpp:189-209`); INFERRED µs each | `renderer_gles.cpp:758-822`, `uniform()` `:1372-1381` |
| 4 | Texture streaming on game thread: heap `vector` per BC upload + CPU `decode_bc` + `glTexSubImage2D` + `glGenerateMipmap` for autogen mips | medium during driving | MEASURED code path | `d3d9.cpp:510-530`, `renderer_gles.cpp:556-593,903-911` |
| 5 | Cold program compile (~80 programs × tens of ms) | one-off hitches | MEASURED (`4→83 progs`, cache hits after) | `renderer_gles.cpp:1394-1430` |
| 6 | `glGetUniformLocation` ×2 per light-pool pass (driver string lookup on hot path) | tiny | MEASURED code | `renderer_gles.cpp:854-855` |
| 7 | Self-diagnostic probe (blit + 9 KB `glReadPixels`; full PNG per candidate) | large when on, ~0 when off | MEASURED (7–12 fps every-frame vs 11–31 every-6th) | `renderer_gles.cpp:1013-1105` |
| — | Stream-ring fences, `glGet*`/`glFinish` stalls, FBO completeness | ~0 | MEASURED (`fence_waits=0`, grep: no hot-path `glGet/glFinish`; `glCheckFramebufferStatus` only for new FBOs `:1206`) | `renderer_gles.cpp:244-253,1290-1297` |

Deliberately NOT patched: draw distance, resolution, shadow/pool passes,
`frame_limit`, `eglSwapInterval` — all would change classic visuals, draw
distance or game speed. Those are config A/Bs (see test below), not code.

## Patches (`docs/audit3/05-perf.patch`, `git apply --check` passes)

1. Cache pool `u_inverse`/`u_fog` locations at link time (was: 2
   `glGetUniformLocation` per pool pass). Zero behaviour change.
2. Reuse a `thread_local` scratch buffer for BC conversion in
   `upload_level` (was: heap alloc + zero per streamed texture). Identical
   bytes on both backends; no shader/MSL change (`renderer_metal.mm`
   untouched).

## Discriminating on-device test (orchestrator)

1. Run `docs/audit3/05-measure.sh 2400 3` (probe OFF, keys identical to
   PROGRESS continuation). It pulls `perf_run{1,2,3}.csv` and prints
   all/steady stats plus the host `[PERF]` line for cross-check.
2. Read the steady stats of a warm run:
   - **Pacing verdict** if steady p50 ≈ 33 ms but p95 ≥ 50 ms with frames
     clustering at ~16.7 ms multiples and high `over33.3`: the game renders
     in time but limiter+vsync judder (cost #2). Next A/B (config only):
     `--set silentpatch.frame_limit=60` vs default, same script.
   - **GPU verdict** if steady p50 itself is 70–200 ms in the city stretch
     but ≤ 35 ms in menu/countryside: fragment-bound (cost #1). No safe code
     fix under the visuals constraint; options are resolution scale or draw
     culling, both rejected for classic edition.
   - **Cold verdict** if run 1 p99/max ≫ warm runs: shader-compile hitches
     (cost #5); already mitigated by `MA_SHADER_CACHE`, nothing to do.

## Verdict

- Hot path is stall-clean (no `glGet`/`glFinish`/`glReadPixels`, 0 fence waits MEASURED); cost is volume: ~830 draws/frame with full UBO re-uploads plus texture streaming on the single game thread.
- Biggest judder suspect is limiter+vsync double pacing (INFERRED until `05-measure.sh` data); biggest throughput suspect is 720p fragment load in the city (INFERRED).
- Two zero-risk micro-patches ship (`05-perf.patch`); everything bigger would trade visuals, draw distance or game speed and is out of scope.

Skipped: `show()`'s 2× `eglQuerySurface`/present and `report_progress` logging (µs, not worth churn); UBO sub-range uploads (risky, same bytes on the wire anyway). Risk: patches are untested on device (no adb for this agent); both are behaviour-preserving by inspection and `git apply --check` clean.
