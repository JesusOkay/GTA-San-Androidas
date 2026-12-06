# Review: wave-1 libraries T1 (cmd_queue), T4a (jobs), T13a (energy)

Independent read-only review (ponytail ultra: smallest complete change; style nits omitted
unless they hide bugs). Sources read: `host/src/gfx/cmd_queue.{hpp,cpp}`,
`tests/gfx/cmd_queue_test.cpp`, `host/src/gfx/renderer.hpp`, `host/src/gfx/d3d9.cpp`
(upload_level :510, buf_lock :810, resident :1242), `host/src/gfx/renderer_gles.cpp`
(upload :883, update_buffer :945), `host/src/jobs/*`, `tests/jobs/*`,
`host/src/platform/energy*.{hpp,cpp}`, `tests/platform/energy_policy_test.cpp`,
NDK 29 `performance_hint.h` / `thermal.h` / `native_window.h`. Designs:
`docs/modern/08-threading.md` (T1/T4), `docs/modern/13-thermal-energy.md`.

Scratch rebuild: `/tmp/opencode/modern/R-W1/` (own CMakeLists, not the fragments'
`include()` lines). `ctest`: **5/5 pass** (`jobs.topology`, `jobs.job_system`,
`jobs.texture_jobs`, `gfx.cmd_queue`, `platform.energy_policy`). TSan clean for
`cmd_queue` and `job_system` tests. ASan+UBSan adversarial probes below.

---

## T1 — command queue (`host/src/gfx/cmd_queue.{hpp,cpp}`)

### F1 (bug): `vs_const_bytes` / `ps_const_bytes` not clamped — heap OOB read on replay
- `host/src/gfx/cmd_queue.cpp:50-65`: `draw()` copies `min(vs_const_bytes, sizeof(VertexConstants))`
  bytes into the arena but leaves `cmd.call.vs_const_bytes` (and `ps`) at the original value.
- `host/src/gfx/cmd_queue.cpp:254-259` (`resolve_draw`): replays with the original count
  against the truncated copy.
- Failure: producer passes `vs_const_bytes = 100000` → arena holds 4416 B, replayed
  `DrawCall` claims 100000 B. Any backend that reads the full prefix (real backends
  `memcpy` uniforms) reads heap OOB. **Proven**: scratch probe with a `draw()` that touches
  `vs_const_bytes` bytes → `AddressSanitizer: heap-buffer-overflow ... READ of size 1`
  (`cmd_queue.cpp:272` via `replay_frame`), 8832-byte arena region over-read.
- Why tests miss it: `make_up_draw` uses `vs_const_bytes = 80` (`tests/gfx/cmd_queue_test.cpp:211`),
  never the clamp path; `hash_draw` (`:68-70`) hashes `vs_const_bytes` bytes, so it would
  OOB-read too on such input.
- Minimal fix: clamp the count next to the copy —
  `cmd.call.vs_const_bytes = (uint32_t)size;` (same for `ps`) in `draw()`, or copy the full
  `vs_const_bytes`. Former keeps the arena bounded; latter keeps semantics. Either is ~2 lines.

### F2 (bug, UB + latent OOB): `update_buffer` replay forms `owned - begin`
- `host/src/gfx/cmd_queue.cpp:137-150` records only `contents[begin, end)`.
- `host/src/gfx/cmd_queue.cpp:303-307`: replay does `owned - cmd.begin` to rebuild the base
  the backend expects (`contents + begin`, `renderer_gles.cpp:961`).
- Forming `arena.data() + (offset - begin)` is UB whenever `blob.offset < begin` — the common
  case for the first command in a frame (`offset == 0`, `begin > 0`; e.g. my probe:
  `begin=100` on an empty queue). Value-correct by accident (`base + begin == owned`), and
  ASan/UBSan stay silent (no OOB dereference, only OOB pointer formation), but the compiler
  may assume it never happens. The author's `owned - begin` flag is confirmed.
- Worse, the `discard` backend path reads `b->size` bytes from `contents`
  (`renderer_gles.cpp:952-959`), not `end - begin`. A discard upload with `begin != 0`
  (reachable: `buf_lock` with `D::lock::discard` at non-zero `offset`, `d3d9.cpp:810-829`
  merges dirty ranges and `resident()` at `:1257` forwards them) replays from a
  `end - begin`-sized copy → heap OOB read.
- Minimal fix: record `contents[0, end)` instead of `contents[begin, end)` (one-line change
  in `update_buffer()`; replay `base = frame.bytes(cmd.bytes)` becomes in-bounds and the
  discard path is satisfied). Cost is copying the `[0, begin)` prefix (usually 0 or small).
  Alternative (touch replay only) is impossible without changing `Renderer::update_buffer`
  semantics, since the backend needs `base + begin` to be valid.

### F3 (risk): `upload()` size contract is unchecked and invisible to the backend
- `Renderer::upload(texture, face, level, data, pitch)` (`renderer.hpp:168`) carries no size;
  the GLES backend derives `w, h` from `texture_info` (`renderer_gles.cpp:888-889`) and trusts
  `pitch`. The queue stores the producer-passed `size` in `Blob::size` but replay
  (`cmd_queue.cpp:296-298`) cannot verify it.
- Failure: if T5 passes anything other than the full level payload (`pitch * rows`, with BC
  block-row pitch), the backend `decode_bc` over-reads the arena copy. Today there is no
  T5 caller, so no live bug — but the contract lives only in a comment (`cmd_queue.hpp:134-136`).
- Minimal fix: document `size == pitch * level_rows(h)` next to `upload()` and add one
  `assert` in a debug helper, or derive-and-check at the T5 call site (which owns
  `texture_info`). No queue change needed beyond the comment.

### F4 (test hole): replayed upload payload bytes are never verified
- `MockRenderer::upload` (`tests/gfx/cmd_queue_test.cpp:95-101`) hashes only
  `(texture, face, level, pitch)` — the `data` pointer is ignored. The out-of-band check
  (`:361-377`) verifies the *stored* arena bytes, but the direct-vs-replayed log comparison
  (`:385-390`) cannot catch replay passing the wrong pointer to `upload` (unlike
  `update_buffer` at `:104-114`, which hashes `contents + begin` over `end - begin`).
- Minimal fix: capture the `data` pointer in the mock and `memcmp` against
  `expected_uploads[i]` with its known size (arena outlives replay in the test, so the
  pointer stays valid).

### Verified OK (T1)
- Ordering: FIFO deque + in-order `replay_frame` visitation; 10k-op equivalence test with
  producer-scratch poisoning proves deep-copy ownership for draws/streams/indices/consts/
  rects/uploads/present_image/light-pools.
- SPSC protocol: single producer records lock-free; `end_frame`/`wait_pop`/`try_pop`/`shutdown`
  pair mutex + two condvars correctly; shutdown unblocks a waiting producer *and still queues*
  the frame (`:176`), consumer drains then gets `false` (`:199-201`); empty frames are real
  frames. Backpressure counters (`blocked_frames`, `producer_blocked_ns`, `peak_frame_bytes`)
  behave (backpressure test passes). No busy-wait anywhere.
- Raw-handle contract is honest: handles are never dereferenced; lifetime is explicitly
  deferred to T2 (`cmd_queue.hpp:19-27`). `read_back` correctly *not* recorded.
- Arena: 16-byte alignment covers `VertexConstants`/`PixelConstants`/`Rect`/`LightPoolVertex`
  (all 4-byte-aligned); offset-based blobs survive `vector` reallocation; `memcpy` into
  `vector<uint8_t>` + `reinterpret_cast` relies on implicit object creation (C++20) for these
  aggregates — acceptable, no fix needed.
- Buffer-backed streams (`buffer != nullptr`) copy nothing (`:41`, `:46`) and replay restores
  `data = nullptr` (`:251`) — correct, GPU-resident path untouched.
- `shutdown()` is idempotent; `depth()`/`counters()` are race-free (atomics + mutex).
- Nits deliberately not filed: `waited` flag miscounts a shutdown-unblock as backpressure;
  `peak_frame_bytes` CAS loop runs under an already-held lock (could be a plain max). Neither
  affects correctness.

---

## T4a — job system (`host/src/jobs/*`)

### J1 (bug): nested submit + block deadlocks; destructor hangs — proven
- `host/src/jobs/job_system.cpp:59-80`: `submit()` blocks on `space_cv_` when the bounded
  queue (256) is full; `run_worker` (`:82-102`) is the only drain.
- Failure A (proven): 1 worker runs job P; P calls `submit(child)` + `child.wait()`. The worker
  thread is occupied by P while P waits for a job only that worker could run → deadlock.
  Scratch probe (`adv_jobs.cpp`, 1 worker, parent submits + waits): program hung, `timeout 15`
  killed it (`exit=124`) — the hang includes `~JobSystem`, which joins the stuck worker.
- Failure B (same root, no `wait` needed): all N workers each call blocking `submit()` while
  the queue is full → no worker left to drain → all block forever. Any future texture-decode
  continuation that submits from inside a job can hit this once the 256 slots fill.
- The existing tests never submit from inside a job.
- Minimal fix (pick one, document the other): (a) contract fix — document "never block on a
  job from inside a job; split continuations into counted tasks waited from outside" and add
  a `parallel_for`-style join that waits from the submitting thread only; (b) code fix —
  thread-local `in_worker` flag: nested `submit` when the queue is full runs the task inline
  instead of blocking (keeps the 256-bound for outside submitters). At minimum, `~JobSystem`
  must not hang silently — but the real fix is the contract, since inline-nesting still
  deadlocks `wait()`-inside-job on a single worker.

### J2 (risk): throwing `affinity` callback terminates the process
- `host/src/jobs/job_system.cpp:24-31`: `cfg_.affinity(i)` runs unguarded on each new worker
  thread. A throwing callback propagates out of the thread function → `std::terminate`.
  The header says "Must not throw" (`job_system.hpp:26-27`) but the library is one user
  `std::function` away from an unrecoverable crash.
- Minimal fix: wrap in `try { affinity(i); } catch (...) {}` (log once). 3 lines.

### J3 (risk): topology `max_khz` misleads on real Android layouts; offline big cores miscounted
- `host/src/jobs/topology.cpp:84-86`: `max_khz` is the max over *all* cores' `cpuinfo_max_freq`,
  while clustering (`:95-101`) uses `cpu_capacity` when any exists.
- Failure: device where only little cores expose `cpufreq` (bigs offline or vendor-omitted) →
  `use_cap` is true, clusters are right, but `max_khz` reports the *little* max. Proven with a
  fake tree (bigs capacity-only, littles +freq): `big=4` correct, `khz=1800000` (little's).
  `suggest_workers` ignores `max_khz` today, so no behavioral bug — but any future
  freq-based policy inherits a wrong input.
- Related: an offline big core whose `cpu_capacity` reads `0`/garbage gets metric 0 → counted
  into the slowest cluster, shrinking `big_cores` and therefore the worker budget.
- Minimal fix: compute `max_khz` over the fastest cluster's members only (or document
  "max over cores that expose freq"), and note the offline-core caveat in `topology.hpp`.
  No change to `suggest_workers` needed.

### Verified OK (T4a)
- Lifecycle: fixed workers parked on `condition_variable` (no spin); destructor sets
  `stopping_`, drains queued jobs, joins (`job_system.cpp:34-44`); submit racing shutdown
  runs inline instead of losing the task (`:66-71`); zero-worker mode runs inline and never
  blocks (`:63`,`:66`) — so the `from_fallback && ≤4 cores → 0 workers` path cannot deadlock.
- Exceptions: `run_inline` catches everything into `State::error`, `wait()` rethrows
  (`:46-57`,`:104-113`); unwaited jobs just drop their `shared_ptr<State>` — no `terminate`.
- Priority lane is a strict high-first deque pair — starvation of `Normal` under continuous
  `High` load is possible by design; fine for decode-vs-prefetch use, worth one comment line.
- Parser: strict `^cpu[0-9]+$` match, garbage/empty/missing files rejected without throwing,
  units never mixed (one metric source per device), 10%-band clustering with exact-boundary
  tests, deterministic despite `directory_iterator` order (sorted metrics). Host check:
  16-core/16-big/fallback=0 on this machine is self-consistent (all capacities 1024).
- `texture_jobs` byte-identity: at the API boundary the claim holds. BC → `decode_bc`
  (= `renderer_gles.cpp:896` stage), converted → `convert_to_bgra8` (= `d3d9.cpp:522`
  stage, same `w*4` dst pitch), passthrough reachable only for `a8r8g8b8`
  (`needs_conversion` is `f != a8r8g8b8 && !compressed`, `formats.cpp:124`), where the
  lib's `max/min` pitch logic coincides with the reference for all reachable pitches.
  The test exercises BC1-5 incl. 1x1/2x2/odd/padded plus 12 plain formats × 5 sizes × 2
  pitches — good coverage. `LevelInput.src`/`out` lifetime contract is documented
  (`texture_jobs.hpp:13,34`); TSan run of the suite is clean.
- Test-oracle weakness (not a lib bug): `ref_convert` in `texture_jobs_test.cpp:32-56`
  re-implements the branch dispatch instead of calling `d3d9.cpp:upload_level` /
  `renderer_gles.cpp:upload` — but it *does* call the real `decode_bc`/`convert_to_bgra8`,
  so the risk is limited to dispatch drift. The `src_pitch == 0` passthrough path
  (`texture_jobs.cpp:36` fallback vs `ref` `dst_pitch = 0`) is untested, but `d3d9`
  `lock_rect` always sets a real pitch, so unreachable in practice.

---

## T13a — energy layer (`host/src/platform/energy*.{hpp,cpp}`)

### E1 (bug): `effective_fps_cap()` is 0 before `init()` — fail-unsafe default
- `host/src/platform/energy.hpp:32-35`: `cached_fps` defaults to `0`; `init()` stores the
  real cap (`energy_android.cpp:230`) only later. Any T2 clamp shaped as
  `min(setting, effective_fps_cap())` returns **0** pre-init (frame limiter off/undefined),
  and `on_game_mode` computes `1000000000 / cap` (`energy.hpp:57`) — division by zero if a
  mode arrives before `init` marks active (guarded today by `active_flag`, but the 0 is a
  trap for every future reader).
- Minimal fix: default `cached_fps` to `30` (the shipped classic cap). One character-class fix,
  fail-safe by construction.

### E2 (bug): `set_window` / thermal-step race frees the window under the game thread
- `energy_android.cpp:168-175`: `poll_thermal` copies `g_window` under `g_lock`, unlocks,
  then calls `set_display_framerate(window, ...)` outside the lock. A concurrent
  `set_window(nullptr)` (`:289-299`, callable from the UI thread on surface detach) does
  `ANativeWindow_release` + nulls `g_window` in between → the game thread calls
  `ANativeWindow_setFrameRate*` on a freed `ANativeWindow`.
- Minimal fix: `ANativeWindow_acquire(window)` while still holding `g_lock` in `poll_thermal`,
  release after the `set_display_framerate` call. 3 lines.

### E3 (risk): `shutdown()` vs in-flight `end_frame()` data race on `g_session`
- `energy_android.cpp:279-285` reads `g_session`/`g_fns.reportActual` lock-free on the game
  thread; `shutdown()` (`:240-265`) closes + nulls `g_session` under `g_lock` from (presumably)
  another thread. No documented join order → close-while-reporting UAF.
- Minimal fix: document "call `shutdown()` only after the frame loop has stopped" in
  `energy.hpp:69` *and* either make `g_session` atomic or take `g_lock` around the
  `reportActual` section. Contract + 5 lines.

### E4 (risk): sensor loss while derated recovers with *no* sensor data
- `Controller::on_sample` (`energy_policy.cpp:65-93`): `status == kThermalError (-1)` satisfies
  `status <= kThermalLight`, and absent headroom (NaN) skips the `hot` arm → `cool == true`.
- Proven (`adv_energy` probe): `MaximumPerformance`, severe-derated at t=0, then
  `(NaN, kThermalError)` for 60 s → `derated == false`, cap back to **60** with zero evidence
  of cooling. If the thermal service/binder drops mid-soak after a derate, the controller
  silently undoes its own protection.
- Minimal fix: treat unknown as hold, not cool —
  `if (status == kThermalError && !has_headroom) { cool_since_ms_ = 0; return; }`
  before the cool computation. 3 lines. (Unknown + never-derated stays at ceiling either
  way, which is the correct no-sensor posture.)

### Verified OK (T13a)
- `dlsym` signatures match the pinned NDK 29 headers **exactly**: `getManager`,
  `createSession(manager, const int32_t*, size_t, int64_t)`, `updateTarget`,
  `reportActual`, `closeSession` (`performance_hint.h:128-194`); `acquireManager`,
  `releaseManager`, `getCurrentThermalStatus`, `register/unregisterListener(manager, cb, data)`,
  `getThermalHeadroom(manager, int)→float` (`thermal.h:125-227`); `setFrameRate(window, float,
  int8_t)`, `setFrameRateWithChangeStrategy(window, float, int8_t, int8_t)`
  (`native_window.h:270,343-345`). Literal `0, 0` in `set_display_framerate`
  (`energy_android.cpp:312-313`) is indeed `COMPATIBILITY_DEFAULT` + `ONLY_IF_SEAMLESS`
  (both 0 in the headers) — correct but magic; one named-constant line would de-fragilize it.
- Level discipline right: everything ≥33/31 resolved via `dlsym` + null-checked, so the
  `ANDROID_PLATFORM=30` build loads on API 30; `ensure_resolved` is `call_once`;
  `ANativeWindow_acquire/release` are directly linked (available ≪30) — correct.
  `createSession` uses the game tid; `updateTarget` is marshalled to the game thread
  (`pending_target_ns` + `apply_pending_target`, `:122-134`) honoring the header's
  "session methods are not thread safe" (`performance_hint.h:116`).
- Listener does the minimum: binder-thread callback only stores an atomic (`:80-82`); all
  policy runs on the game thread at ≤1 poll/10 s (`:137`), respecting the headroom
  faster-than-1/s→NaN limit (`thermal.h:192-196`).
- Protection invariant holds (modulo E4): `effective_*` returns `30` when derated vs every
  ceiling ≥30 (`energy_policy.cpp:95-103`); `set_ceiling` keeps derate state (`:41-43`);
  `set_custom` sanitizes to `{30,60}`/clamped scale/budget (`:45-63`); mode and thermal paths
  only ever lower. Probe checks: ceiling-raise while derated stays 30; `headroom == 0.85`
  derates (inclusive boundary, matches "≥ 0.85"); custom-60 + SHUTDOWN → 30/30.
- Single binary derate step (vs design §3.4's multi-step scale ladder) is an accepted
  T13a-scope reduction: fps floor is the 30 sim rate, Balanced/Battery derate moves display
  only (30→30 fps is a deliberate no-op), Maximum 60→30. Render-scale derate belongs to the
  renderer-scale task, not this layer — no fix asked here.
- `energy_android.cpp` cannot compile on Linux (needs `<android/...>`); reviewed by reading
  against the sysroot headers. `energy_policy.cpp` builds + passes under ASan/UBSan.
- Cosmetic, not filed as defects: ignored `thermalRegister` return (still sets
  `g_thermal_on`); double `end_frame` without `begin_frame` over-reports one span;
  `g_handle` intentionally never `dlclose`d.

---

## Repro commands (all run, outputs above)

```
cmake -S /tmp/opencode/modern/R-W1 -B /tmp/opencode/modern/R-W1/build && cmake --build ... # ok
ctest --test-dir /tmp/opencode/modern/R-W1/build                            # 5/5 pass
g++ ... adv_cmdqueue.cpp (ASan+UBSan) && ./adv_cmdqueue                     # B mismatch YES-BUG
g++ ... adv_oob.cpp (ASan) && ./adv_oob                                     # heap-buffer-overflow at cmd_queue.cpp:272
timeout 15 ./adv_jobs                                                        # exit=124 (nested-submit hang)
./adv_topo                                                                  # mixed-tree khz caveat
./adv_energy                                                                # sensor-loss recovery; balanced no-op fps
g++ -fsanitize=thread job_system_test / cmd_queue_test                      # clean
```

## Verdict (5 lines)

1. Ship-blockers: F1 (vs/ps OOB read, ASan-proven) and F2 (`owned - begin` UB + discard OOB)
   in `cmd_queue.cpp`, E1 (fps-cap default 0), E2 (window UAF), E3 (shutdown/session race),
   E4 (sensor-loss recovery) in the energy layer, J1 (nested-submit deadlock) in jobs.
2. Each fix is 1–5 lines (given per finding); total review debt ≈ one focused hour, no redesigns.
3. Test suites are genuinely good (10k-op equivalence, topology edges, hysteresis traces) but
   blind exactly at the bugs: upload-payload replay bytes, vs-const clamp path, nested submit,
   pre-init defaults, sensor-loss — extend those five cases when fixing.
4. `dlsym` signatures, sysfs parsing defensiveness, SPSC/shutdown/drain, backpressure, replay
   ordering, and texture byte-identity all check out against the NDK headers and backends.
5. Do not wire T5 (producer) until F1+F2 are fixed: an OOB uniform read on the render thread
   is a wrong-pixels-or-crash bug, and the discard path makes it input-dependent.

Skipped / not checked: on-device ADPF/thermal behavior (no adb per BRIEF); `energy_android.cpp`
compiled review only (Android NDK headers, no API-30 device sysroot link here); T5/T2/T3-owned
call sites untouched per file-ownership rules. Risk the owner must know: J1's deadlock also
hangs `~JobSystem`, so any hung worker at teardown looks like a shutdown hang, not a submit hang.
