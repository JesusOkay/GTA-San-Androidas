# 08 — CPU parallelism: render-thread split, job system, async candidates

NN=08. Status: audit + design (read-only; no code changed).
Labels: MEASURED = orchestrator-measured numbers from BRIEF; VERIFIED-IN-CODE = I read the file;
INFERRED = estimate, needs on-device confirmation.

## 1. Current state (evidence)

### 1.1 Where the frame goes

- MEASURED (BRIEF): V2244, 14.9 fps p50 58 ms; game thread `sa-game` ~83% of one core.
  simpleperf of the game thread: 38.6% recompiled game code (17% of that in out-of-line
  `__remill_read/write_memory_*`, fix in progress in `tools/recomp/sa-recomp/compile.cpp`),
  27% kernel, 12.7% GL driver, 10.7% host, 5.4% PNG probe (now off by default).
  Probe off: ~20–25 fps. Hard 30 fps cap: `silentpatch.frame_limit=30`
  (`host/src/native/silentpatch.cpp:1117` VERIFIED-IN-CODE).
- INFERRED budget at 58 ms/frame: ~22 ms recompiled game, ~16 ms kernel, ~7 ms GL driver,
  ~6 ms host (incl. BC decode/format conversion/uploads on the game thread), ~3 ms probe.
  The 27% kernel share is the red flag for any threading design: extra threads that add
  syscalls (futex storms, `glClientWaitSync` timeouts, logcat writes) can eat the gain.

### 1.2 There is no render thread and no job system today

- VERIFIED-IN-CODE: all four draw paths in `host/src/gfx/d3d9.cpp` call
  `d->renderer->draw(call)` synchronously on the caller's (game) thread:
  `dev_draw_primitive` (:1317), `dev_draw_indexed_primitive` (:1374 staged :1396),
  `dev_draw_primitive_up` (:1431), `dev_draw_indexed_primitive_up` (:1472).
  Same for `upload` (via `upload_level` :510), `update_buffer` (via `resident` :1257),
  `read_back` (:753, :1908), `present` (:1637). The GLES backend's `current()`
  binds the EGL context on whatever thread calls it — today always the game thread.
- VERIFIED-IN-CODE: repo-wide grep for `thread pool|task queue|job|worker` in `host/src`
  finds nothing except audio fallback threads (`host/src/audio/output_android.cpp:44`,
  `output.mm:44`) and the DSound mixer lock (`win32/dsound.cpp:31`). No job system exists.
- VERIFIED-IN-CODE: guest threads exist (`host/src/win32/sync.cpp:243` `CreateThread`
  → detached pthread, `host_thread_main` :111; per-thread `GuestState` in
  `host/src/thread.hpp:16`), and the game itself runs its streaming (`CdStream`) thread —
  `manifest/silentpatch.yaml:184` documents the `CdStreamSync`/stream-thread lock+semaphore
  protocol. So the process is already multi-threaded; the *rendering* is not.

### 1.3 Correction to the brief: `DrawCall` is NOT a self-contained value type

- VERIFIED-IN-CODE `host/src/gfx/renderer.hpp:79-109`: `DrawCall` holds **raw pointers**
  into other owners' memory: `StreamData::data` (:60, points into guest-allocator VRAM
  shadows e.g. `d3d9.cpp:1193`), `indices` (:84, points into `d->rebased` / guest memory),
  `vs_consts`/`ps_consts` (:105-108, point into `Device::vs_consts` :380, mutated by every
  `Set*ShaderConstant` :2486-2532), `textures` (:94, raw `GpuTexture*` with COM-refcount
  lifetime owned by `com_objects()`), `index_buffer` (:85). The `Device` reuses ONE
  `DrawCall d.call` (:390) reset by `begin_call` (:1221). A queued copy of this struct is
  a use-after-free bug, not a command. Any render-thread design must deep-copy or
  ring-own the payload (see §3.1). This is the highest-risk fact in this doc.

### 1.4 Synchronisation points that force a sync (all VERIFIED-IN-CODE)

| # | Site | Why it syncs |
|---|------|--------------|
| S1 | `surf_lock_rect` on a render target `d3d9.cpp:752-754` | calls `renderer->read_back` — CPU read of GPU output; full pipeline stall |
| S2 | `dev_get_render_target_data` :1899-1909 | same `read_back` path (`renderer_gles.cpp:919`, `renderer_metal.mm:817`) |
| S3 | `tex_unlock_rect`/`cube_unlock_rect`/`surf_unlock_rect` :631-667 and `dev_update_surface/texture` :1851-1896 | CPU→GPU upload; not a stall today (synchronous `glTexSubImage2D`), but on a render thread the *pixel buffer must stay alive* until the consumer uploads it |
| S4 | `resident`/`update_buffer` :1242-1263 → `renderer_gles.cpp:621` | `glBufferSubData` on game thread; orphaning (`discard`) relies on driver renaming; queued version needs the bytes owned by the command |
| S5 | `dev_present` :1631-1669 | frame boundary: `renderer->present`, `close_ring_frame`, `eglSwapBuffers` (:1852), event pump; the only legal backpressure point |
| S6 | Program compile/link `renderer_gles.cpp:288-331` + binary cache :1502-1557 | Adreno compile is "tens of ms per program" (comment :1494-1497); happens inline in `program_lookup` on first use → mid-frame hitches on new scenes |
| S7 | Buffer/texture destruction `Texture::~Texture` :419, `Buffer::~Buffer` :433, `Surface::~Surface` :440 | destroys GL objects on the calling thread; on a render thread these must be deferred to the consumer or they free GPU objects the GPU is still reading |
| S8 | Ring fences `renderer_gles.cpp:1352-1358` | `glClientWaitSync` 2 s timeout → `glFinish()` fallback; already the "never overwrite in-flight data" mechanism — the render thread reuses it, it does not replace it |

### 1.5 Async candidates in host code (VERIFIED-IN-CODE)

- BC decode: `decode_bc` (`bc_decode.cpp:87-116`, pure function, no globals) runs on the
  game thread *inside* `upload` (`renderer_gles.cpp:570-574`) into a scratch vector.
  Embarrassingly parallel per-block rows; input is the locked mip bytes, output is
  `w*h*4`. No GL call needed until `glTexSubImage2D`.
- Format conversion: `convert_to_bgra8` (`formats.cpp:126-209`, pure per-pixel) runs in
  `upload_level` (`d3d9.cpp:520-523`) via a per-call `std::vector<uint8_t> tmp` heap alloc.
- File reads: `ReadFile`/`MapViewOfFile` use blocking `pread`/`read` (`files.cpp:391-396, :711`).
  The game already overlaps streaming at the guest level via its CdStream thread + semaphore
  (see §1.2); host reads are synchronous syscalls on whichever guest thread called.
- Audio mixing: already off the game thread — `dsound_render` (`win32/process.hpp:69`,
  `dsound.cpp:745`) runs on the platform audio callback thread; `g_mutex` is a
  recursive mutex held only for short list/state ops. Not a game-thread problem today.
- Shader cache I/O: `load/store_cached_program` (:1502-1557) does blocking file I/O on
  first-use path. Small, infrequent, but on the game thread inside a draw.

## 2. Feasibility verdicts

| Feature | Verdict |
|---------|---------|
| (a) Render thread: split `d3d9.cpp` recording from `renderer` execution | **Viable now, high risk, medium gain.** No recompiler or game-code change needed; all GL calls already funnel through `Renderer`. Risk is lifetime/ordering bugs (§1.3, S7), not architecture. Do AFTER T1–T3 (queue + lifetime tests on the synchronous path first). |
| (b) Job system with big.LITTLE topology, no busy-wait, bounded workers, no hard pinning | **Viable now, low risk.** Pure host-side addition, no game interaction. Topology files (`cpu_capacity`, `cpufreq`) are standard Linux sysfs; must be read defensively (missing files → sane default). No pinning unless a measured win (pinning the game thread can *lose* on thermals). |
| (c1) Async BC decode + format conversion + upload prep | **Viable now, best perf/line ratio.** Pure functions + owned buffers; job system plugs straight in even *without* a render thread (decode ahead on workers, upload on game thread). Do first. |
| (c2) Async/background shader compile + binary cache | **Viable now, low-medium risk.** Cache already exists; add async compile with a fallback (draw skipped or previous program) while compiling. Big hitch reducer on new scenes. |
| (c3) Async file reads in host | **Viable, defer.** Game already streams via its own thread; host `pread` is fast page-cache hits after first load. Only revisit if simpleperf shows `read`/`pread` in the game-thread profile. Do not build an overlapped-I/O emulation layer speculatively. |
| (c4) Async audio mixing | **Not needed.** Already on the audio thread. Verify budget only (task T8). |
| (d1) Parallelising recompiled game logic | **Not viable (correctness).** One shared flat guest memory (`mem::ptr`), one `GuestState` (3504 B, `guest_cpu.hpp:17`) per thread, remill `Memory*` token threading (`dispatch.cpp:422`), game code full of racy-by-design x86 idioms. The game is single-threaded-by-construction plus its own streaming thread; splitting its frame loop would be a recompiler research project. |
| (d2) Exploiting the game's own streaming thread | **Viable now, zero code:** it already runs. Work is (i) don't break its semaphore protocol (silentpatch fix :184), (ii) keep its I/O path fast (page cache, no host-side serialization like the `log_mutex` in `files.cpp:154` — note: that mutex is taken on *every* `CreateFile`, including the ~60/s streaming-audio reopens; make it `try_lock`/counter-only). |

### Expected gains (INFERRED — ranges for the orchestrator to confirm)

Frame is ~58 ms wall, game thread at ~83% of a core ≈ ~48 ms CPU per frame.
- Render thread alone hides at most the GL-driver share **12.7% ≈ 5–8 ms** plus part of
  host upload/GL-call overhead **≈ 2–4 ms**, *if* the game thread never blocks on S1/S2/S5.
  Realistic: **58 ms → ~48–52 ms (≈ 19–21 fps at same content)** — helpful, not transformative.
  It composes with, not substitutes, the recompiler inline fix (17% of the 38.6% game-code
  share ≈ up to ~6% of thread time) and probe removal (already done: 14.9 → 20–25 fps).
- Async BC decode/conversion (no render thread): removes multi-ms hitches on texture-heavy
  frames and ~1–3 ms/frame average; also *required* prep for the render thread (S3 bytes
  must be owned anyway).
- Async shader compile: kills tens-of-ms first-scene hitches; ~zero average-fps effect,
  large p99 effect.
- Combined INFERRED ceiling with all of §4 done and no content change:
  **~30–40 ms/frame (≈ 25–30 fps, i.e. at the 30 fps limiter)** on V2244. Mark as target,
  not promise.

## 3. Proposed architecture (adapted to THIS codebase)

### 3.1 Render thread: record in `d3d9.cpp`, execute in `renderer_*`

New file owner: `host/src/gfx/cmd_queue.{hpp,cpp}` (new files — no existing-file conflicts).

- **Producer (game thread, `d3d9.cpp`):** the four draw entry points + `Clear`,
  `SetTargets` (folded into commands, not immediate), `Upload`, `UpdateBuffer`,
  `StretchRect`, `ColorFill`, `GenerateMipmaps`, `ReadBack`, `Present` build command
  structs and push them. `Device::call` stays as the *scratch* builder; `begin_call` is
  followed by `seal(call) → OwnedDraw` before push.
- **Owned payload rule (follows from §1.3):** the queue owns every byte the consumer
  touches: vertex/index data copied into a per-frame arena (reuse the existing ring
  concept: `renderer_gles.cpp:1325` ring, but CPU-side so the producer can write without
  GL), uniforms + `vs/ps_consts` **copied by value** (4 KB + 3.5 KB max — small),
  `sampler_desc`/state copied, texture/buffer *handles* with COM ref held until consumed
  (use existing `add_ref_guest`/`release_guest` :403-417 on push/consume).
  `DrawPrimitiveUP`/`DrawIndexedPrimitiveUP` (guest pointers :1424-1466) and the
  `rebased`/`widened` scratch vectors become arena copies — this also deletes the
  aliasing hazard where the next draw overwrites `d->rebased` while the consumer reads it.
- **Consumer (render thread):** owns the EGL context exclusively (`current()` called once
  there; game thread never touches GL again). Executes commands in order, then
  `eglSwapBuffers`. All `renderer_gles.cpp`/`renderer_metal.mm` code runs here unchanged
  except destruction paths (S7 → deferred destroy commands) and `read_back` (next point).
- **Frames in flight: 2** (double-buffered command arenas). 3 only if the orchestrator
  measures the game thread blocked on queue-full >5% of frames. Bound the queue (e.g.
  4 MB or 4096 commands); push blocks with a `condition_variable` when full — that block
  IS the backpressure that replaces today's implicit vsync throttle. No busy-wait anywhere.
- **What forces a sync (exact):**
  1. `Present` — producer pushes `PresentCmd(frame_id)` + waits on a per-frame fence
     only if 2 frames already in flight (swap-interval throttling preserved).
  2. `GetRenderTargetData` / RT `LockRect` (S1/S2) — push a `ReadBackCmd` with a
     `std::promise`/fence; game thread blocks. Rare in SA (screenshots, some effects);
     correctness over speed here.
  3. `Reset` / `set_layer` / device teardown — drain + join.
  4. Resource destroy with in-flight use — deferred: producer pushes `DestroyCmd`, consumer
     destroys after executing all prior commands. Never destroy inline on the game thread.
  5. `Get*` state queries (`GetRenderState`, `GetTexture`, …) stay synchronous on the
     shadow `Device::st` (already just struct reads) — no GPU round-trip needed.

### 3.2 Job system: `host/src/jobs/` (new directory, new files)

- `jobs.hpp`: `init(topology)`, `shutdown()`, `submit(fn) -> future`, `parallel_for(n, fn)`.
  Fixed worker count = number of **big** cores (see §5 for detection), clamped [1, 6];
  default 0 extra threads if topology unreadable AND device has ≤4 cores (single-cluster
  fallback: run inline). MPMC bounded queue (e.g. 256 slots), workers park on
  `condition_variable`, producers never spin. Tasks are `std::function<void()>` with small-
  buffer so `parallel_for` over 4 KB texture rows costs no alloc.
- **Topology** (`topology.cpp`): read `/sys/devices/system/cpu/cpu[N]/cpu_capacity`
  (fallback: `cpuinfo_max_freq`, fallback: core count), group cores by capacity (±10%),
  report `{big_count, little_count, max_khz}`. Pure sysfs parsing, unit-testable with fake
  trees. **No `sched_setaffinity`/`pthread_setaffinity_np` in v1** — grep confirms none
  exists today and the win is unmeasured; affinity enters only as `threading.affinity`
  manual option if T9 shows >5% gain.
- First clients (no render thread needed): `decode_bc` row-chunks + `convert_to_bgra8`
  row-chunks (T4), shader cache file I/O + `sm::parse` offload (T6).

### 3.3 What stays on the game thread forever

Recompiled game logic (§2 d1), all `Device::st` shadow-state mutation, COM refcounting
protocol, guest-memory allocator (`allocator()` — audit for thread-safety before any worker
touches guest memory; workers in v1 only touch **host-owned** buffers), file `pread`
fast path, DSound state queries.

## 4. Ordered tasks (each independently testable; no two agents touch the same files)

| ID | Title / owner files | Deps | Acceptance (Linux ctest and/or device metric) | Risk / size |
|----|---------------------|------|-----------------------------------------------|-------------|
| T1 | **Command queue + owned-draw types** — NEW `host/src/gfx/cmd_queue.{hpp,cpp}`, `tests/gfx/cmd_queue_test.cpp` | none | `ctest -R cmd_queue`: push 10k mixed commands incl. UP-draws, pop in order; ASAN clean; deep-copy test: mutate producer scratch after push, consumer bytes unchanged | Low / S (new code only) |
| T2 | **Lifetime audit + deferred destroy** — `host/src/gfx/d3d9.cpp` (destroy paths :419-445 only), `host/src/win32/com*.{hpp,cpp}` | T1 | Linux unit: destroy texture with 2 queued draws → GL destroy runs after both; device metric: 600-frame soak, `buffer_stats` deltas match synchronous baseline | Med / S |
| T3 | **Sync-point inventory test** — NEW `tests/gfx/sync_points_test.cpp` (drives `d3d9.cpp` stubs) | T1 | every S1–S8 site produces the command/fence the table in §1.4 says; `GetRenderTargetData` round-trips correct pixels through the queue | Low / S |
| T4 | **Async BC decode + format conversion** — `host/src/jobs/*` (NEW), call sites `host/src/gfx/d3d9.cpp:510` (`upload_level`), `host/src/gfx/renderer_gles.cpp:559` (`upload`) | T1 (arena alloc reuse) | Linux: byte-identical output vs synchronous for bc1/bc2/bc3 + all `convert_to_bgra8` formats incl. odd widths; device metric: texture-upload microbench (orchestrator: 200 DXT5 `UnlockRect`s, time before/after) | Low / M |
| T5 | **Render thread cutover** — `host/src/gfx/d3d9.cpp` (producer edits), `renderer_gles.cpp` (consumer: `current()` affinity assert), `main.cpp` (thread bring-up) | T1–T4 | `threading.mode=off` build pixel-identical to baseline (frame capture hashes); `=on`: same hashes ± driver nondeterminism allowlist; device metric: game-thread simpleperf share of GL symbols ↓, fps before/after same scene | High / L — keep `off` default until soak passes |
| T6 | **Async shader compile + cache** — `host/src/gfx/renderer_gles.cpp:1445-1557` only | T5 or standalone | Linux: cache hit/miss unit test with temp dir; device metric: new-scene hitch count (frames >100 ms in first 10 s) before/after | Med / M |
| T7 | **Frames-in-flight=2 + backpressure tuning** — `cmd_queue.*` + `d3d9.cpp:1631` (`dev_present`) | T5 | device metric: queue-full block fraction <5%, no added input latency vs `=off` (camera-pin frame compare); memory +≤8 MB | Med / S |
| T8 | **Audio/file-path verification (no code expected)** — `win32/dsound.cpp`, `win32/files.cpp:154`, `audio/*` | none, parallel | device metric: audio callback p95 <5 ms; `CreateFile` log-mutex contention: with streaming-audio reopen storm, game-thread time in `create_file` <0.5%; if over, apply the `try_lock`/counter fix (2 lines) | Low / XS |
| T9 | **Affinity experiment (only if T5 under-delivers)** — NEW `topology.cpp` option wiring | T5 | device metric A/B: `none` vs `big-only` workers, 3+3 runs same scene; adopt only on >5% consistent win, else delete the option (ponytail: unmeasured knobs ship as dead code) | Low / S |

File-ownership rule: T5 owns producer call-sites in `d3d9.cpp`; T2 owns destroy paths in the
same file — run T2 before T5, never concurrently. No task touches `tools/recomp/*`,
`manifest/*`, or game code.

## 5. Measurements the orchestrator must take (phone owner; do NOT use adb from agents)

1. **Baseline re-take after B1 + probe-off** (same scene, 3 runs): fps, p50/p99 frame time,
   `simpleperf record -t sa-game` share of `__remill_read/write`, kernel %, `libEGL_adreno` %.
2. **Upload microbench**: scene with heavy DXT streaming; time 200 consecutive
   `UnlockRect`s (stderr timing already in `dev_present` stats :1640-1651) before/after T4.
3. **Topology dump** (one `adb shell`): `for f in /sys/devices/system/cpu/cpu[0-7]/cpu_capacity; do echo "$f $(cat $f)"; done; cat /sys/devices/system/cpu/cpu[0-7]/cpufreq/cpuinfo_max_freq` — feeds T9 defaults and validates "big" set.
4. **Render-thread A/B** (after T5): same scene, `threading.mode=off` vs `on`: fps,
   game-thread CPU %, queue-full block fraction (new counter), frame-capture hash diff.
5. **Hitch count** (after T6): frames >100 ms in first 10 s of a fresh scene, cold vs warm
   shader cache (`MA_SHADER_CACHE` cleared or not).
6. **Soak** (after T5+T7): 30-min session, `threading.mode=on`: ANR/crash count, `buffer_stats`
   leak check (buffers/bytes return to baseline after scene change), thermals note.

## 6. Verdict (5 lines)

1. The game thread does everything; only ~20 ms of its ~48 ms/frame is even in principle offloadable (GL driver + host upload/convert).
2. `DrawCall` is pointers, not values — the queue must own its bytes; that lifetime work (T1–T3) is the critical path, not thread bring-up.
3. Build the job system + async BC decode first (T1+T4): low risk, no game interaction, prerequisite for everything else.
4. Render thread (T5) is viable with 2 frames in flight and exact syncs at Present/ReadBack/teardown — keep `off` default until pixel-parity soak passes.
5. Never parallelise recompiled game logic; exploit the game's own streaming thread by leaving its protocol alone and keeping its I/O path lock-free.
