# 01-engine — architecture audit: process/threads, frame flow, dispatcher, timing, audio, I/O, FPS limits, bottlenecks, insertion seams

NN=01. Ponytail ultra applied: this is a read-only audit, so the smallest complete change is one
doc, zero code, zero prototype (no `/tmp/opencode/modern/01` scratch needed). Every claim is tagged
MEASURED (log/profile number), VERIFIED-IN-CODE (`file:line`), or INFERRED (reasoned, needs a check).

## 1. Current state with evidence

### 1.1 Process / thread layout, end to end

Java process `org.macandreas.android`, one Activity (`GameActivity.java`):

1. `GameActivity.onCreate` loads `libma_host.so`, builds argv, spawns **one** thread named
   `sa-game` with a 64 MB stack and runs the whole game on it — VERIFIED-IN-CODE
   (`android/app/src/main/java/org/macandreas/android/GameActivity.java:101-116,218-286`;
   stack size constant at `:42` cites `host/src/win32/sync.cpp kHostThreadStack`).
2. `nativeRun` → `ma_host_android_run` (`host/src/platform/android_jni.cpp:48-66`) redirects
   stdout/stderr to logcat on a **detached pump thread** (`host/src/platform/android_entry.cpp:47-61`)
   and calls `ma_host_main` **on the caller (`sa-game`) thread** (`android_entry.cpp:65-73`).
3. `ma_host_main` (`host/src/main.cpp:281-427`, library entry at `:278-281`) parses args, verifies
   `gta_sa.exe`, reserves the 4 GB guest address space, maps the PE, `dlopen`s the user's
   `libgta_sa_native.so`, loads `ma_functable`/`ma_functable_count`
   (`host/src/dispatch.cpp:153-164`), resolves imports into IAT thunks (`main.cpp:264-273`),
   applies manifest + settings, registers all Win32 APIs, creates the main `GuestThread`
   (`main.cpp:402-404`; `host/src/thread.cpp:29-60`), then `dispatch()`es from the entry VA with a
   `kReturnSentinel` (`main.cpp:415-420`). WinMain's state machine lives at guest `0x748710`
   (cited across `ROADMAP.md`, `manifest/native.yaml:162-170`).
4. The original `WinMain` message loop, `Idle`/`CGame::Process`, RenderWare, the emulated D3D9,
   the GLES renderer, `eglSwapBuffers`, synchronous file I/O, and DSound buffer control **all run
   on `sa-game`** — VERIFIED-IN-CODE (`host/src/gfx/d3d9.cpp:1631-1669` does present + pins +
   `pump_events` inline; `host/src/gfx/renderer_gles.cpp:385` pins GL context ownership to the
   creating thread; `docs/audit3/05-perf.md:34-36` confirms no render thread).

Full thread inventory today (all VERIFIED-IN-CODE unless marked):

| # | Thread | What runs on it | Evidence |
|---|--------|-----------------|----------|
| 1 | `sa-game` (Java-created) | All guest code (WinMain loop, game update, RenderWare, D3D9 emulation, GLES submission, `Present`, file I/O syscalls, DSound control, `WaitForSingleObject` stalls) | `GameActivity.java:284`, `android_entry.cpp:68`, `main.cpp:419` |
| 2 | Guest worker threads (game-created via emulated `CreateThread`) | CdStream thread (`0x406560`), streaming/audio-stream workers: each gets its own host `pthread` (detached, 64 MB stack), own `GuestThread`/TEB, runs `call_guest(start,param)` | `host/src/win32/sync.cpp:243-279` (+ `[THREAD]` log at `:261`); CdStream addrs `manifest/native.yaml:36-55` |
| 3 | AAudio data-callback thread (OS-owned) | `produce()` → `dsound::render` mix + `mix_streams`, 48 kHz float stereo | `host/src/audio/output_android.cpp:98-101,75-96` |
| 4 | Fallback mixer thread | Same `produce()` on a 10 ms `sleep_until` loop when AAudio is unavailable/silent/clockless — the audio clock never stalls | `output_android.cpp:105-133` |
| 5 | AAudio error-reopen helper | Detached one-shot thread that reopens the stream after a disconnect | `output_android.cpp:152-158` |
| 6 | Logcat pump thread | `read(pipe)` → `__android_log_write`, detached, once | `android_entry.cpp:59` |
| 7 | Java UI thread + FPS handler | Activity lifecycle, surface/input callbacks (which only *queue*), `nativeFps()` poll every 500 ms | `GameActivity.java:165-173,296-306` |
| — | ANGLE / GL driver internals | Driver worker threads, if any | INFERRED (not in source; 12.7% GL-driver share in simpleperf is attributed to the game thread, BRIEF) |

Input and windowing are deliberately **not** threads: UI-thread JNI calls only enqueue into a
mutexed `deque` (`host/src/platform/window_android.cpp:84-88,222-236`); delivery happens on the
game thread inside `pump_events()` (`window_android.cpp:333-377`), which is called from
`PeekMessageA` (`host/src/win32/user32.cpp:94-120`) and from `dev_present` (`d3d9.cpp:1658`).

### 1.2 How a frame flows (game update → RenderWare → D3D9 → renderer → present)

VERIFIED-IN-CODE chain (addresses are guest VAs from manifests):

1. **WinMain loop** (`0x748710`) → **limiter test** at `0x748d1f`, replaced by mid-hook
   `sp_frame_pacing` (`manifest/native.yaml:57-63`). `frame_pacing()`
   (`host/src/native/silentpatch.cpp:1128-1170`) sleeps on the host `steady_clock` until the next
   `1/fps` slot, then returns `kRenderFrame` (`0x748d98`); otherwise the frame is skipped via
   `kSkipFrame` (`0x748da3`). `fps` comes from `silentpatch.frame_limit` (30 default, 60, or
   uncapped→`RsFrameLimit` at `0xc1704c`) gated on the menu limiter (`0xba6794`), the forced flag
   (`0xa43088`), or the cutscene-audio check (`silentpatch.cpp:1128-1153`).
2. **Idle → `CGame::Process`**: trainer hooks bracket it — `tr_process` before (`0x53e981`),
   `tr_draw` after the last `CFont::DrawFonts` (`0x53ebb1`) (`manifest/native.yaml:135-148`).
   SilentPatch's `no-frame-delay` patch removed Idle's 14 ms busy wait at `0x53e968`
   (`manifest/silentpatch.yaml:219-239`).
3. **RenderWare (recompiled game code)** issues D3D9 calls into `host/src/gfx/d3d9.cpp` (`Device`
   vtable at `:2632-2661`; `SwapChain` at `:1015-1027`). Draws go through `prepare_draw`
   (`d3d9.cpp:1073-…`: shader lookup, `current_layout`, sampler desc) into the `Renderer`
   interface (`host/src/gfx/renderer.hpp:150-181`).
4. **`GlesRenderer`** (`host/src/gfx/renderer_gles.cpp`) records into per-frame stream rings
   (vertex/index/uniform, 32 MB each, `:410-415`), `draw_light_pools`, `stretch`, `clear`;
   `present()` (`:943-982`) bumps the frame counter, updates the on-screen FPS meter (`:1118-1130`,
   read by Java via `ma_host_android_fps` at `:2053`), runs the (default-off) glitch probe,
   and `show()`s through `eglSwapBuffers` (`:1852`) with `eglSwapInterval(_,1)` (`:1785`).
5. Back in `dev_present` (`d3d9.cpp:1631-1669`): `perf::frame_presented()`, camera pins, scripted
   calls, operand-slot refresh, shadow note, key script, `platform::pump_events()`, and the
   `--exit-after-frames` check — **all still on the game thread**.

### 1.3 Dispatcher / recompiled-code / interpreter split

- **Trace table**: `host/src/dispatch.cpp:28-164` — open-addressed `addr → TraceFn` map filled from
  the dylib's `ma_functable`. `dispatch()` (`:344-360`) per target: thunk → native trace →
  interpreter. `call_fast` (`:362-374`) is the hot-path inline-cache version used by
  `__remill_function_call` (`:422-436`).
- **Thunks**: Win32/D3D imports resolve to host `ApiDef`s (`invoke_thunk`, `thunks.cpp:94`);
  `main.cpp:264-273` rewrites the guest IAT with thunk addresses.
- **Interpreter fallback**: `interpret()` (`dispatch.cpp:281-296`) runs `interp::run` with hooks so
  interpreted code re-enters native traces whenever the PC has one (`interp_has_native`,
  `interp_call_native` at `:272-279`). Remill entry points `__remill_missing_block`,
  `__remill_error`, `__remill_jump`, `__ma_mid_hook` at `:438-460`. The interpreter ABI is the
  whole contract: `interp/include/macandreas/interp.hpp:10-29`. `force_interpret[_range]`
  (`:227-229`) lets mods exclude traces (used for logo-skip fallbacks, `natives.cpp:154-163`).
- **Mods**: `register_mid_hook` / `register_redirect` (`dispatch.cpp:203-215`) + `manifest_runtime`
  applied in `main.cpp:386-396`. CdStream cross-thread protocol relies on plain stores with
  `tso:true` markers at `0x406560`/`0x156cd80`/`0x1563850` (`manifest/native.yaml:36-55`) —
  x86-TSO ordering preserved on ARM by acquire/release (INFERRED from marker intent; the actual
  fence lowering lives in the recompiler, which this audit did not re-verify).

### 1.4 Timing sources (all monotonic, frequencies partly fictional)

| Source | Host implementation | Notes |
|--------|---------------------|-------|
| `QueryPerformanceCounter/Frequency` | `QPC = now_ns()/100`, `QPF = 10^7` | `host/src/win32/kernel32.cpp:390-399`. VERIFIED-IN-CODE; 10 MHz by definition |
| `GetTickCount` | `now_ns()`-based, `+0x10000` offset | `kernel32.cpp:47-52`. The offset avoids the game's zero-time assumptions (INFERRED) |
| `timeGetTime` (WINMM) | `monotonic_ns`-based ms | `host/src/win32/small_modules.cpp:66-68,196` |
| `RDTSC` | `monotonic_ns() * 2` | `dispatch.cpp:124` → claims a 2 GHz TSC. INFERRED RISK: any guest code converting TSC→seconds with a *measured* CPU frequency disagrees with QPC's 10 MHz |
| `Sleep` | `usleep(ms*1000)` | `kernel32.cpp:400` — ms granularity only |
| Msg timestamps | `steady_clock` ms | `user32.cpp:88-92` |
| Audio-utility ms | `steady_clock` ms since first call | `silentpatch.cpp:868-872` |
| Frame pacing | `steady_clock` + `sleep_until(next-1ms)` + 1 ms spin | `silentpatch.cpp:1154-1169` — the spin burns a core every capped frame |

Base clock is `CLOCK_MONOTONIC` (never steps with wall time): `host/src/platform/clock.hpp:15-28`.

### 1.5 Audio threading

Already the best-threaded subsystem. Game thread only does **control**: `CreateSoundBuffer`,
`Lock` (hands out a guest-memory pointer), `Unlock` (no-op), `Play/Stop`, 3D attributes — all under
`g_mutex` (`host/src/win32/dsound.cpp:44-749`, e.g. `:237-262`). **Mixing is pulled off-thread**:
`produce()` zeroes, calls the registered `render` fn (`dsound::render`, `:498-522`, advances each
buffer's `position` under the same mutex), then `mix_streams` (`host/src/audio/stream.cpp:79-84`).
`play_cursor()`/`write_cursor()` (`dsound.cpp:88-102`) derive from that audio-clock position, so the
game polls rather than being interrupted. Silent and clockless modes keep the same pull shape
(`output_android.cpp:220-246`).

### 1.6 File I/O path (CdStream / streaming reads)

- `CreateFileA/W` → host `open(2)` (`host/src/win32/files.cpp:110-164`). The log-throttle comment
  at `:150-161` documents that **streaming audio reopens the same file ~60×/second** — MEASURED
  (code comment + `[FILE] … (x1000)` counters).
- `ReadFile` is **fully synchronous**: plain `read`/`pread`, overlapped offsets honored but
  completed inline via `complete_overlapped`, `GetOverlappedResult` returns immediately
  (`files.cpp:166-173,381-416,459-473`). No async I/O exists: every guest read blocks its calling
  thread in the kernel.
- CdStream: the game streaming thread does the `pread`; the game thread's `CdStreamSync` takes
  `cdstream_lock`, sets `bLocked`, then blocks in `WaitForSingleObject(INFINITE)` on the channel
  semaphore; the worker's completion path releases it under the same lock
  (`silentpatch.cpp:1172-1206`; original race documented at
  `manifest/silentpatch.yaml:178-192`). Consequence: **streaming-disk latency stalls the game
  thread** even though the read itself happens elsewhere.

### 1.7 Original engine FPS limitations

- **30 fps by design**: limiter slot `RsFrameLimit` (`0xc1704c`), menu toggle (`0xba6794`), forced
  flag (`0xa43088`), SP default `silentpatch.frame_limit=30` (`silentpatch.cpp:1117-1126`).
  Effective value today is 30: `startGame` appends `--set silentpatch.frame_limit=60` first and
  `CLASSIC_DEFAULTS` (containing `frame_limit=30`) **after** it (`GameActivity.java:229-234`),
  and overrides apply in order with last-wins (`host/src/mod_settings.cpp:39-47`) — so the `60`
  is dead config and the `:228` comment ("60 fps pacing") is stale. VERIFIED-IN-CODE.
- **25 fps without SilentPatch**: Idle's 14 ms busy wait (`0x53e968`) capped the loop below the
  limiter; SP's `no-frame-delay` bytes (`silentpatch.yaml:219-239`) remove it to "reach 30 fps".
- **CTimer coupling**: only VERIFIED-IN-CODE facts are `CTimer::m_UserPause` used by the trainer
  to pause (`manifest/native.yaml:135-140`). The exact fixed-timestep constants were **not**
  verified in this audit (no `CTimer` symbols in `host/src`); treat any "physics assumes 30 Hz"
  claim as INFERRED until NN-task E1 resolves the addresses. Practical consequence is already
  visible: `frame_limit=60` exists as an option but changes game speed if logic is frame-counted —
  any uncap/parallel work must keep a fixed-step update (see §3).

## 2. Ranked single-thread bottlenecks (evidence first)

Numbers from the BRIEF simpleperf (V2244, native driver, probe on: 14.9 fps, p50 58 ms,
`sa-game` ~83% of one core) + `docs/audit3/05-perf.md` (up to ~830 draws/frame, p50 779/p95 1093,
menu 45–100 fps vs gameplay 6–31 fps). Post-recompile + ANGLE numbers are the orchestrator's B0/B1.

| Rank | Bottleneck | Share / magnitude | Evidence | Location |
|------|------------|-------------------|----------|----------|
| 1 | Recompiled game code, incl. ~17% of it (~6.6% of thread) in out-of-line `__remill_read/write_memory_*` | 38.6% of game thread | MEASURED (BRIEF); fix in flight (`tools/recomp/sa-recomp/compile.cpp:112-122` AlwaysInline) | recompiler + `dispatch.cpp:422-436` call path |
| 2 | Kernel (sync `read`/`pread` stalls + futex waits in `wait_for`/limiter sleep) | 27% | MEASURED share; link INFERRED | `files.cpp:381-416`, `sync.cpp:335-352`, `silentpatch.cpp:1160-1165` |
| 3 | Per-draw CPU on game thread: ~830 draws × full UBO re-upload (`VertexUniforms` 1664 B, `VertexConstants` 4416 B, `PixelConstants` 3904 B, `memcmp+memcpy+glBindBufferRange` each) + ~15 GL calls ≈ 15–20k GL calls/frame; all single-threaded EGL | dominant in city (p50 varies by area, 5–14 fps zones) | MEASURED sizes/counts, GPU-bound INFERRED (`05-perf.md:42-43`) | `renderer.hpp:67-77`, `renderer_gles.cpp:758-822`, `d3d9.cpp:1073-…` |
| 4 | GL driver work on the game thread | 12.7% | MEASURED (BRIEF) | `renderer_gles.cpp:20,385` (thread affinity) |
| 5 | Host emulation (thunks, D3D9 state tracking, BC decode, COM) | 10.7% | MEASURED (BRIEF) | `d3d9.cpp` (`create_texture`/`upload` `:1696-1738`), `bc_decode.cpp` |
| 6 | Texture streaming on game thread: heap `vector` per BC upload + CPU `decode_bc` + `glTexSubImage2D` + `glGenerateMipmap` for autogen mips | medium, spikes while driving | VERIFIED-IN-CODE | `d3d9.cpp:510-530` (cited `05-perf.md:44`), `renderer_gles.cpp:556-593,903-911` |
| 7 | Limiter + vsync double pacing: `sleep_until(next-1ms)` + 1 ms spin vs `eglSwapInterval(_,1)` on a 60 Hz panel → 16.7/50 ms judder + a spinning core | large p95 spread | INFERRED (no `eglPresentationTime` anywhere; needs `05-measure.sh`) | `silentpatch.cpp:1154-1168`, `renderer_gles.cpp:1785` |
| 8 | Cold shader compile (~80 programs × tens of ms) | one-off hitches | MEASURED (`4→83 progs`, cache hits after warmup) | `renderer_gles.cpp:1432-1435` per `05-perf.md:32` |
| — | Diagnostic probe (blit + 9 KB readback + PNGs) | 5.4% when on, ~0 off | MEASURED, already resolved (default off; `GameActivity.java:263-266` forces `MA_GLITCH_PROBE=0`) | `renderer_gles.cpp:1020-1112` |

Deliberately **not** ranked as code fixes: draw distance, resolution, shadow/light-pool passes —
they change classic visuals (same call as `05-perf.md:51-53`).

## 3. Seams for a render thread, job system, or async I/O (without breaking determinism)

Determinism constraints that bind all three (VERIFIED-IN-CODE): the game polls `CdStreamGetStatus`
lock-free (`native.yaml:50-55`); cross-thread status uses plain stores + TSO markers
(`:36-48`); `Present` is the once-per-frame sync point where pins/calls/slots/shadow/keys/pump all
run (`d3d9.cpp:1639-1658`); DSound `GetData`-style queries already return canned values
(`d3d9.cpp:960-964`), i.e. the game tolerates non-literal GPU answers.

### S1 — Render thread (hardest, biggest prize: removes ranks 3–4 + part of 5 from `sa-game`)

- **Narrowest seam**: the `Renderer` interface (`renderer.hpp:150-181`). `d3d9.cpp` is the only
  caller; `renderer_gles.cpp` / `renderer_metal.mm` are the only callees. A deferred design records
  `DrawCall`s on the game thread and consumes them on a GL thread.
- **What must be copied at record time**: `DrawCall` currently borrows everything —
  `streams[].data` (guest or ring pointers), `indices`, `vs_consts`/`ps_consts`, `LightPoolPass`
  spans (`renderer.hpp:79-140`). The recorder must snapshot stream bytes + constants into a
  frame arena; textures are the subtle part (game can `Unlock`/reuse a staging surface while the
  render thread reads it — D3D `Lock` semantics are the contract to enforce, `buf_lock`-style
  discipline already exists for DSound at `dsound.cpp:237-261`).
- **What already helps**: stream rings are frame-scoped with `close_ring_frame`
  (`renderer_gles.cpp:1425-1428`) and fence discipline that is MEASURED clean (`fence_waits=0`,
  no hot-path `glGet/glFinish`; `05-perf.md:49`); `owner_` (`:385,1958`) marks exactly the
  thread-affinity to move.
- **Sync rule**: the render thread must join at `dev_present` — frame counter, `[PERF]`,
  pins/calls/slots, `pump_events` stay on the game thread in issue order. EGL context moves to the
  new thread (fresh `eglMakeCurrent` + surface handoff through the existing
  `acquire_surface`/`surface_in_use` generation protocol, `window_android.cpp:195-214`); ANGLE
  additionally requires all GL objects be created/used on one thread unless shared contexts are
  introduced — verify against the bundled ANGLE, not desktop GL lore.
- **Not viable**: threading the *game logic* itself (pools, entity lists, script VM assume
  single-threaded x86 TSO; the CdStream protocol is a hand-rolled lock-free scheme that already
  needed one deadlock fix).

### S2 — Job system (viable only for host-side parallel work)

- **Safe work items** (pure functions of their inputs, game-thread commit): BC texture decode
  (`d3d9.cpp:510-530`, `gfx/bc_decode.cpp`), PNG capture encode, shader program compile/link,
  large `memcpy`/ring uploads. Seam: the call sites in `d3d9.cpp` upload paths and
  `renderer_gles.cpp:upload_level`; results rejoin on the game thread before `draw`/`present`
  references them.
- **Unsafe**: anything touching guest memory the game can concurrently mutate (vertex/index
  streams, `DrawCall` constants) or guest-visible ordering (COM refcounts, `handle_insert`).
  The 05-perf scratch-buffer fix (thread-local reuse in `upload_level`) is the pattern to copy:
  remove per-frame heap traffic first, thread second.

### S3 — Async I/O (cheapest deterministic win: removes part of rank 2)

- **Seam**: `ReadFile`/`WriteFile` + `wait_for` (`files.cpp:381-448`, `sync.cpp:335-352`) with the
  existing `complete_overlapped`/`signal_event` completion vocabulary (`files.cpp:166-173`).
- **Option A (no ABI change)**: host-level readahead/prefetch for the streaming pattern —
  sequential `pread`s on IMG/audio files issued from the game's streaming threads. Pure win:
  reads are byte-identical, completion order unchanged.
- **Option B (true overlapped async)**: return pending for `FILE_FLAG_OVERLAPPED` handles and
  complete on a small I/O pool. The game already speaks this protocol for streaming, but two
  invariants must hold: per-handle completion **in issue order**, and the `cdstream_lock`
  discipline (`silentpatch.cpp:1172-1206`) stays the interlock between `nSectorsToRead`/`bLocked`
  and the channel semaphore — do not "optimize" that lock away.
- **Also**: the ~60/s streaming-audio reopen (`files.cpp:150-161`) is a name-lookup + `open`
  per play-cursor wrap; a tiny guest-path → fd cache (respecting `DeleteFile`/writes) removes
  syscalls without touching timing at all.

## 4. Ordered implementation tasks (small, file-scoped, no two agents share files)

| ID | Task | Owner files | Deps | Acceptance (Linux ctest + on-device) | Risk / Size |
|----|------|-------------|------|--------------------------------------|-------------|
| E1 | Verify CTimer/frame-step addresses (`CTimer::Update`, `ms_fTimeStep`, script-timing constants) via manifest + disasm notes; document which rates are frame-counted | `docs/modern/01-engine.md` (append) + read-only grep of `manifest/*.yaml` | none | Doc lists guest VAs + which SP/group covers them; `git status` shows only that file | trivial / S |
| E2 | Re-baseline after B0/B1: `05-measure.sh 2400 3` (probe off) + `--frame-times` CSV + `[PERF]` line; confirm ranks 1–4 moved | orchestrator (phone); analyst reads `/tmp/opencode/perf/*.csv` | B0, B1 | Steady-run p50/p95/max + simpleperf top-5 posted | none (measure only) / S |
| E3 | A/B `silentpatch.frame_limit` 30 vs 60, same key script (`--keys`), same scene; check game-speed correctness (timer/clock drift) + p50/p95 | orchestrator: `--set silentpatch.frame_limit=60` via `--es args` (`GameActivity.java:250-256`); analyst compares | E2 | CSVs + verdict whether 60 changes speed (determines if logic is frame-counted) | low (config-only) / S |
| E4 | Guest-path → fd cache for repeated streaming-audio reopens in `files.cpp` (invalidate on write/delete; cap size; stats to stderr like the `x1000` counter) | `host/src/win32/files.cpp` only | E2 | `ctest` existing file tests + on-device: `[FILE]` open-count for the hot path drops ≥10×, fps non-regressed | low (pure cache, same bytes) / M |
| E5 | Sequential readahead for IMG streaming `pread`s (opt-in flag, default off; order-preserving, completion-inline so ABI is unchanged) | `host/src/win32/files.cpp` only | E4 | `ctest` + A/B fps during fast driving; no `[THREAD]`/deadlock regressions | medium (must not reorder) / M |
| E6 | Background shader compile: compile+link on worker with EGL shared context (Android path only), game thread uses placeholder-tolerant draw-skip until ready; keep `MA_SHADER_CACHE` as the commit point | `host/src/gfx/renderer_gles.cpp` + `renderer.hpp` (additive API) | E2 | Cold-start hitch: p99/max warm-vs-cold gap shrinks; `--capture-frames` pixel-identical vs single-thread | medium (EGL share + ANGLE validation) / L |
| E7 | Render-thread spike **behind a flag** (default off): record `DrawCall` snapshots at the `d3d9.cpp`→`Renderer` boundary, consume on GL thread, join in `dev_present`; `--capture-frames N,M` PNG-compare vs single-thread | `host/src/gfx/d3d9.cpp` (record), `renderer_gles.cpp` (consume), `renderer.hpp` (submit API) — exclusive to this task | E2, E6 | Pixel-identical frames + `pump_events`/pins ordering unchanged; fps A/B posted; flag defaults off | high (guest-memory aliasing) / XL — do last |

Out of scope for this program (ponytail ultra: named, not built): threading game logic, Vulkan
backend swap, resolution scalers, draw-distance culling, `eglPresentationTime` pacing surgery
(waits on E2 data), desktop-only techniques (see §6 of BRIEF: tile GPU, shared memory, thermals).

## 5. Measurements the orchestrator must take (exact, phone-only; no adb for NN-01)

1. `docs/audit3/05-measure.sh 2400 3` with probe off (`--es MA_GLITCH_PROBE 0`); expect three
   `perf_run{N}.csv` + printed all/steady stats (p50/p95/max, `over33.3`); post the steady table.
2. Same script after B1 full recompile; expect `__remill_read/write_memory_*` ≈ 0 samples and the
   recompile shard check (`5109 -> 0 calls` pattern) green.
3. Frame-limit A/B, identical key script: default (30, effective per §1.7) vs
   `--es args "--set silentpatch.frame_limit=60"`; expect fps + game-speed verdict (does the
   in-game clock run fast at 60?).
4. `simpleperf record -t sa-game` (gameplay, warm, probe off) ≥60 s; expect top-5 symbols/DSOs to
   re-rank §2 (kernel share and `pread` frames are the signal for E4/E5).
5. Cold vs warm shader-cache run (`MA_SHADER_CACHE` cleared vs populated); expect program count
   `4→~83` and p99/max gap (the E6 baseline).
6. During fast driving with `[FILE]` open-counters on: expect the streaming-audio path reopen rate
   (E4 baseline; comment at `files.cpp:150-161` predicts ~60/s + `x1000` counter lines).

## 6. Verdict (5 lines)

- One thread (`sa-game`) runs the game, RenderWare, D3D9, GLES, Present, and all I/O waits; audio
  mixing and CdStream reads are already off-thread, everything else is not.
- Ranked costs: recompiled-code bloat (fix in flight) → kernel stalls → ~830-draw single-thread GL
  submission → driver/host → game-thread texture streaming → limiter-vs-vsync judder.
- The clean seams are the `Renderer` interface (render thread), host-pure upload/compile work
  (jobs), and `ReadFile`/`wait_for` completions (async/prefetch I/O) — game logic stays single-threaded.
- Do E1–E3 (verify + measure) before E4–E7 (change); E7 goes last and defaults off.
- Open risk: CTimer step constants unverified (E1), TSC-vs-QPC frequency mismatch, and the stale
  `frame_limit=60` comment vs effective 30 (§1.7) — all cheap to close on-device or by grep.

---
*Skipped / not checked: recompiler internals beyond `compile.cpp:112-122`, ANGLE's own threading,
exact CTimer VAs (left as E1), Fold5 hardware (none exists — all mobile claims are V2244-only).
Risk the reader must know: the `frame_limit=60` argv entry in `GameActivity.java:231` is currently
shadowed by `CLASSIC_DEFAULTS`; "fixing" that ordering changes game speed, not just smoothness.*
