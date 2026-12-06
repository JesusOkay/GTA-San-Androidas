#pragma once

// Render-thread command queue (docs/modern/08-threading.md, task T1).
//
// The producer (game thread; wired up by T5 in d3d9.cpp) records Renderer
// commands into a pending frame; end_frame() publishes the frame to a
// bounded single-producer/single-consumer queue. The consumer (render thread)
// takes frames with wait_pop()/try_pop() and runs replay_frame() against any
// Renderer implementation, which issues the commands in order.
//
// Owned-bytes rule: every byte the consumer reads later is deep-copied into
// the frame arena at record time: vertex stream data (the used `size` bytes
// only, never the whole backing allocation), index bytes
// (index_count * (index32 ? 4 : 2)), the used vs/ps constant prefix
// (vs_const_bytes / ps_const_bytes), LightPoolPass vertices, clear rects,
// upload payloads, update_buffer dirty ranges and present_image pixels.
// Mutating or freeing producer scratch after the record call is safe.
//
// Lifetime contract for handles: GpuTexture*/GpuBuffer* are kept as raw
// handles and never dereferenced by the queue. The producer guarantees every
// handle outlives all queued frames that reference it. Deferred destruction
// is task T2's job: a texture/buffer must NOT be destroyed while a queued
// frame still references it. Likewise create/destroy/info queries,
// read_back (needs a fence) and frame counters stay synchronous and are NOT
// recorded; replay_frame() also discards draw_light_pools()' bool result,
// so the producer must know once (outside the queue) that the consumer
// handles light pools (both backends do).

#include "renderer.hpp"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <span>
#include <variant>
#include <vector>

namespace ma::gfx {

struct Frame {
    // Byte range inside arena. Empty (size == 0) means "no payload"; bytes()
    // then returns nullptr.
    struct Blob {
        size_t offset = 0;
        size_t size = 0;
    };

    struct DrawCmd {
        DrawCall call;
        std::array<Blob, kMaxStreams> streams{};
        Blob indices;
        Blob vs_consts;
        Blob ps_consts;
    };
    struct LightPoolsCmd {
        LightPoolPass pass;
        Blob vertices;
    };
    struct SetTargetsCmd {
        RenderTarget color;
        GpuTexture* depth = nullptr;
    };
    struct ClearCmd {
        uint32_t flags = 0;
        Blob rects;
        Viewport viewport{};
        uint32_t color = 0;
        float z = 0.0f;
        uint32_t stencil = 0;
    };
    struct StretchCmd {
        RenderTarget src;
        Rect src_rect{};
        RenderTarget dst;
        Rect dst_rect{};
        bool linear = false;
    };
    struct GenMipsCmd {
        GpuTexture* texture = nullptr;
    };
    struct UploadCmd {
        GpuTexture* texture = nullptr;
        uint32_t face = 0;
        uint32_t level = 0;
        Blob bytes;
        uint32_t pitch = 0;
    };
    struct UpdateBufferCmd {
        GpuBuffer* buffer = nullptr;
        Blob bytes; // bytes of producer contents[0, end)
        uint32_t begin = 0;
        uint32_t end = 0;
        BufferWrite write = BufferWrite::no_overwrite;
    };
    struct PresentCmd {
        GpuTexture* backbuffer = nullptr;
    };
    struct PresentImageCmd {
        Blob pixels; // pitch * height bytes
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t pitch = 0;
    };

    using Command =
        std::variant<DrawCmd, LightPoolsCmd, SetTargetsCmd, ClearCmd, StretchCmd, GenMipsCmd, UploadCmd,
                     UpdateBufferCmd, PresentCmd, PresentImageCmd>;

    std::vector<Command> commands;
    std::vector<uint8_t> arena;

    // Copies size bytes (or zero-fills when data == nullptr) into the arena
    // at 16-byte alignment. Never fails; worst case the frame grows.
    Blob append(const void* data, size_t size);
    const uint8_t* bytes(const Blob& blob) const { return blob.size == 0 ? nullptr : arena.data() + blob.offset; }
};

class CommandQueue {
  public:
    struct Options {
        size_t max_frames = 2; // frames in flight; end_frame() blocks when full (backpressure, S5)
    };

    explicit CommandQueue();
    explicit CommandQueue(Options options);
    CommandQueue(const CommandQueue&) = delete;
    CommandQueue& operator=(const CommandQueue&) = delete;

    // Producer (exactly one thread): record into the pending frame.
    // upload() copies `size` payload bytes; size must be the full level
    // payload (pitch * level rows, block-row pitch for BC): the backend
    // derives w/h from texture_info and cannot verify it, so a short size
    // over-reads the arena copy. update_buffer() mirrors the Renderer
    // signature and copies contents[0, end).
    void draw(const DrawCall& call);
    void draw_light_pools(const LightPoolPass& pass);
    void set_targets(RenderTarget color, GpuTexture* depth);
    void clear(uint32_t flags, std::span<const Rect> rects, const Viewport& viewport, uint32_t color, float z,
               uint32_t stencil);
    void stretch(RenderTarget src, const Rect& src_rect, RenderTarget dst, const Rect& dst_rect, bool linear);
    void generate_mipmaps(GpuTexture* texture);
    void upload(GpuTexture* texture, uint32_t face, uint32_t level, const void* data, size_t size, uint32_t pitch);
    void update_buffer(GpuBuffer* buffer, const uint8_t* contents, uint32_t begin, uint32_t end, BufferWrite write);
    void present(GpuTexture* backbuffer);
    void present_image(const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t pitch);

    // Publishes the pending frame (even if empty) and starts a new one.
    // Blocks while the queue is full; shutdown() unblocks it and the frame
    // is still queued and drained. May only be called by the producer.
    void end_frame();

    // Consumer (exactly one thread): wait_pop() blocks until a frame arrives
    // or shutdown() drains the queue (false = shut down and drained).
    bool wait_pop(Frame& out);
    bool try_pop(Frame& out);
    void shutdown();

    struct Counters {
        uint64_t commands = 0;           // total commands recorded
        uint64_t frames = 0;             // total frames published
        uint64_t bytes_copied = 0;       // total payload bytes deep-copied
        uint64_t producer_blocked_ns = 0; // total time end_frame() spent under backpressure
        uint64_t blocked_frames = 0;      // frames whose end_frame() had to wait
        size_t peak_frame_bytes = 0;     // largest published frame arena (feeds T7 tuning)
    };
    Counters counters() const;
    size_t depth() const;

  private:
    struct AtomicCounters {
        std::atomic<uint64_t> commands{0};
        std::atomic<uint64_t> frames{0};
        std::atomic<uint64_t> bytes_copied{0};
        std::atomic<uint64_t> producer_blocked_ns{0};
        std::atomic<uint64_t> blocked_frames{0};
        std::atomic<size_t> peak_frame_bytes{0};
    };

    Options options_;
    mutable std::mutex mutex_;
    std::condition_variable not_full_;
    std::condition_variable not_empty_;
    std::deque<Frame> queue_;
    Frame pending_;
    bool shutdown_ = false;
    AtomicCounters counters_;
};

// Issues every command of frame against renderer, in record order.
void replay_frame(Renderer& renderer, const Frame& frame);

} // namespace ma::gfx
