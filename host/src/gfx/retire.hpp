#pragma once

// Deferred GPU destruction (docs/modern/08-threading.md, task T2).
//
// Contract: a GpuTexture/GpuBuffer referenced by recorded-but-not-yet-replayed
// commands must outlive those commands. In deferred mode retire_*() queues the
// handle under a frame number; collect() runs the destroy callbacks for every
// entry with frame <= completed, in retire order. In synchronous mode (the
// default; no render thread yet) retire_*() invokes the destroy callback
// immediately at the same point, so behaviour is byte-identical to destroying
// inline. T5 flips set_deferred(true), keys retires by producer frame, and
// drains on the consumer after replaying that frame.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

namespace ma::gfx {

struct GpuTexture;
struct GpuBuffer;

class RetireList {
  public:
    using DestroyTexture = std::function<void(GpuTexture*)>;
    using DestroyBuffer = std::function<void(GpuBuffer*)>;

    void set_deferred(bool deferred) { deferred_.store(deferred, std::memory_order_relaxed); }
    bool deferred() const { return deferred_.load(std::memory_order_relaxed); }

    // Null handles are ignored. In synchronous mode destroy runs inline (it
    // may be empty); in deferred mode it is stored and runs in collect/drain.
    void retire_texture(GpuTexture* texture, uint64_t frame, DestroyTexture destroy);
    void retire_buffer(GpuBuffer* buffer, uint64_t frame, DestroyBuffer destroy);

    size_t pending() const;

    // Destroys every queued entry with frame <= completed_frame, in retire
    // order. Destroy callbacks run without the lock held.
    void collect(uint64_t completed_frame);
    void drain();

  private:
    struct Entry {
        void* ptr = nullptr;
        uint64_t frame = 0;
        bool texture = false;
        DestroyTexture destroy_texture;
        DestroyBuffer destroy_buffer;
    };

    static void run(Entry& entry);

    std::atomic<bool> deferred_{false};
    mutable std::mutex mutex_;
    std::vector<Entry> pending_;
};

} // namespace ma::gfx
