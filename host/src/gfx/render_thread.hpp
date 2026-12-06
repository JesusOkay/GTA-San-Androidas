#pragma once

// Render thread (docs/modern/08-threading.md, task T5).
//
// Threading model: the game thread records every Renderer call into a
// CommandQueue (owned bytes, see gfx/cmd_queue.hpp); a dedicated worker owns
// the real Renderer (and its EGL context on Android/ANGLE) and replays
// frames. At most 2 frames are in flight; CommandQueue::end_frame() blocks
// the producer under backpressure (S5).
//
// The proxy implements the Renderer interface, so d3d9.cpp (and the movie
// path in dshow.cpp via active_renderer()) need no call-site changes: when
// the setting is off the device holds the real renderer directly and the
// path is byte-identical to today.
//
// Synchronisation (exact):
// - Hot path (draw, set_targets, clear, stretch, generate_mipmaps, upload,
//   update_buffer, draw_light_pools): recorded, never blocks. Upload derives
//   the true payload size (pitch * level rows, block rows for BC) from
//   texture_info, satisfying the cmd_queue size contract.
// - Present / present_image: recorded, then the pending frame is published.
//   Present also ends the ADPF span on the game thread (energy::end_frame);
//   the GLES worker skips its own end_frame while a render thread is active,
//   so the hint session stays on the game (hinted) thread with no data race.
// - Sync points (S1/S2/S6...): create_texture, create_buffer, read_back,
//   upscale (only when a non-native upscale mode is active; native default
//   never touches the renderer), set_layer, texture_info-adjacent queries
//   that need the worker: publish the pending frame, drain the queue, then
//   run the op on the worker and return the result to the game thread.
// - Destruction: never inline. d3d9 keys retires by the queue-frame index
//   (see render_thread_queue_frame()); the worker collects after replaying
//   each frame and drains before destroying the real renderer.
// - Surface change / fold (Android): the worker polls the window generation
//   inside show(); set_layer is still routed as a sync op to preserve order.
// - Reset / shutdown: ordered through the same sync path; the worker destroys
//   all GL objects (including retired ones) before the context goes away.
//
// Vulkan: the proxy wraps whatever create_platform() returns, but threaded
// mode is refused when MA_RENDERER=vulkan (falls back to synchronous): the
// Vulkan backend keeps working unthreaded. See the T5 report for what it
// would need.

#include "gfx/cmd_queue.hpp"
#include "gfx/retire.hpp"

#include <cstdint>
#include <memory>

namespace ma::gfx {

class Renderer;
struct PresentOptions;

// True while a render-thread worker owns the GL context. Checked by the GLES
// backend to skip its game-thread energy report (the proxy reports instead).
bool render_thread_active();

// Queue frames published by the producer so far. A retire keyed with this
// value is safe to destroy once the worker has replayed that many frames.
// d3d9's retire helpers call this at release time (game thread only).
uint64_t render_thread_queue_frame();

// The real renderer. Stable after creation; only store the pointer (e.g. in
// retire callbacks run by the worker). Never call it from the game thread.
Renderer* render_thread_consumer();

// Counters for the periodic [D3D9] line and the orchestrator's A/B.
struct RenderThreadStats {
    uint64_t producer_blocked_ns = 0; // queue backpressure (game waits)
    uint64_t blocked_frames = 0;      // frames that had to wait
    size_t peak_frame_bytes = 0;      // largest published arena (T7 tuning)
    size_t depth = 0;                 // frames currently queued
    uint64_t frames_replayed = 0;     // worker-side presents replayed
    uint64_t replay_ns = 0;           // worker-side replay wall time
    uint64_t sync_ops = 0;            // drain-and-run round trips
    uint64_t sync_wait_ns = 0;        // game time spent in drain-and-run
};
RenderThreadStats render_thread_stats();

// Creates the threaded proxy around create_platform(options) built ON the
// worker thread (so the EGL context is worker-owned from the start).
// Returns nullptr (caller falls back to synchronous create_platform) when the
// Vulkan backend is selected or the worker fails to bring up a renderer.
// retire must outlive the proxy; the worker collects into it after every
// replayed frame and drains it before destroying the real renderer.
std::unique_ptr<Renderer> create_threaded_renderer(const PresentOptions& options, RetireList* retire);

// Test hook: same proxy, but the worker replays into a caller-built renderer
// (a mock in tests) instead of create_platform(). The worker still owns it.
std::unique_ptr<Renderer> create_threaded_proxy_for_test(std::unique_ptr<Renderer> real, RetireList* retire);

} // namespace ma::gfx
