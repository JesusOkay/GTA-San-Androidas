// Render thread (docs/modern/08-threading.md, task T5). See render_thread.hpp
// for the model. Ponytail ultra: the proxy implements Renderer so d3d9 needs
// no call-site changes; the synchronous path (setting off) is untouched.

#include "gfx/render_thread.hpp"

#include "gfx/formats.hpp"

#include <atomic>
#include <algorithm>
#include <condition_variable>
#include <exception>
#include <thread>
#include <chrono>
#include <cstdio>
#include <functional>
#include <mutex>
#include <unordered_map>

#ifdef __ANDROID__
#include "../platform/energy.hpp"
#endif

namespace ma::gfx {

namespace {
class Proxy;
extern Proxy* g_proxy;

std::atomic<bool> g_active{false};

uint32_t level_rows_for(GpuFormat format, uint32_t h) {
    // Mirrors level_rows() in formats.cpp, keyed by GpuFormat (the producer
    // only sees the backend handle, not the D3D format).
    const bool bc = format == GpuFormat::bc1 || format == GpuFormat::bc2 || format == GpuFormat::bc3;
    return bc ? std::max<uint32_t>(1, (h + 3) / 4) : h;
}

class Proxy final : public Renderer {
  public:
    using Factory = std::function<std::unique_ptr<Renderer>()>;

    Proxy(Factory factory, RetireList* retire) : factory_(std::move(factory)), retire_(retire) { start(); }

    Proxy(const PresentOptions& options, RetireList* retire)
        : factory_([options] { return Renderer::create_platform(options); }), retire_(retire) {
        start();
    }

    void start() {
        try {
            thread_ = std::thread([this] { loop(); });
        } catch (...) {
            failed_ = true;
        }
        if (!failed_) {
            std::unique_lock lock(rm_);
            rm_cv_.wait(lock, [&] { return renderer_ready_ || failed_; });
        }
    }

    bool ok() const { return !failed_ && real_published_.load(std::memory_order_acquire) != nullptr; }

    ~Proxy() override {
        if (g_proxy == this) {
            g_proxy = nullptr;
        }
        if (thread_.joinable()) {
            publish(); // flush trailing commands; usually empty after present()
            {
                std::lock_guard lock(rm_);
                running_ = false;
                queue_.shutdown();
            }
            rm_cv_.notify_all();
            thread_.join();
        }
        g_active.store(false, std::memory_order_release);
    }

    void set_layer(void* layer) override {
        void* copy = layer;
        run_sync([this, copy] { real_->set_layer(copy); });
    }

    GpuTexture* create_texture(const TextureInfo& info) override {
        return run_sync([this, info] { return real_->create_texture(info); });
    }

    void destroy_texture(GpuTexture* texture) override {
        // Unreachable: d3d9 destroys via the retire list holding the real
        // renderer. Drain-and-destroy keeps it correct if ever hit.
        if (texture == nullptr) {
            return;
        }
        std::fprintf(stderr, "[RENDER_THREAD] destroy_texture outside retire list (slow path)\n");
        run_sync([this, texture] { real_->destroy_texture(texture); });
    }

    const TextureInfo& texture_info(const GpuTexture* texture) const override {
        // Immutable after creation; safe from the game thread (the worker
        // never mutates info, and creation completes before the game sees
        // the handle).
        return real_unsafe()->texture_info(texture);
    }

    void upload(GpuTexture* texture, uint32_t face, uint32_t level, const void* data, uint32_t pitch) override {
        if (texture == nullptr) {
            return;
        }
        // True payload size for the queue contract (pitch * level rows,
        // block rows for BC): the backend derives w/h the same way.
        const TextureInfo& info = real_unsafe()->texture_info(texture);
        const uint32_t w = level_dim(info.width, level);
        const uint32_t h = level_dim(info.height, level);
        const size_t size = size_t(pitch) * level_rows_for(info.format, h);
        (void)w;
        queue_.upload(texture, face, level, data, size, pitch);
        pending_ = true;
    }

    GpuBuffer* create_buffer(uint32_t size) override {
        GpuBuffer* buffer = run_sync([this, size] { return real_->create_buffer(size); });
        if (buffer != nullptr) {
            // Discard uploads re-read the whole buffer on the backend
            // (glBufferSubData(0, size)), so the queue copy must cover it even
            // when the dirty range is partial (merged ranges, mid-buffer
            // DISCARD locks). Sizes are producer-side only.
            buffer_sizes_[buffer] = size;
        }
        return buffer;
    }

    void destroy_buffer(GpuBuffer* buffer) override {
        if (buffer == nullptr) {
            return;
        }
        buffer_sizes_.erase(buffer);
        std::fprintf(stderr, "[RENDER_THREAD] destroy_buffer outside retire list (slow path)\n");
        run_sync([this, buffer] { real_->destroy_buffer(buffer); });
    }

    void update_buffer(GpuBuffer* buffer, const uint8_t* contents, uint32_t begin, uint32_t end,
                       BufferWrite write) override {
        if (buffer == nullptr || begin >= end) {
            return;
        }
        if (write == BufferWrite::discard) {
            // The backend re-reads b->size bytes from the base; a partial
            // dirty range would leave the arena copy short (heap over-read on
            // replay). Widen the recorded end to the full buffer; the discard
            // path ignores begin/end, so replay is identical.
            if (auto it = buffer_sizes_.find(buffer); it != buffer_sizes_.end()) {
                end = std::max(end, it->second);
            }
        }
        queue_.update_buffer(buffer, contents, begin, end, write);
        pending_ = true;
    }

    BufferStats buffer_stats() const override {
        std::lock_guard lock(rm_);
        return stats_snapshot_;
    }

    void set_targets(RenderTarget color, GpuTexture* depth) override {
        queue_.set_targets(color, depth);
        pending_ = true;
    }

    void clear(uint32_t flags, std::span<const Rect> rects, const Viewport& viewport, uint32_t color, float z,
               uint32_t stencil) override {
        queue_.clear(flags, rects, viewport, color, z, stencil);
        pending_ = true;
    }

    void draw(const DrawCall& call) override {
        queue_.draw(call);
        pending_ = true;
    }

    bool draw_light_pools(const LightPoolPass& pass) override {
        queue_.draw_light_pools(pass);
        pending_ = true;
        // Capability-only answer (both backends handle pools); per-call false
        // cases (empty span, missing targets) are decided at replay. The only
        // caller use is a diagnostic log (project2dfx), not a branch.
        return !pass.vertices.empty();
    }

    void stretch(RenderTarget src, const Rect& src_rect, RenderTarget dst, const Rect& dst_rect,
                 bool linear) override {
        queue_.stretch(src, src_rect, dst, dst_rect, linear);
        pending_ = true;
    }

    void generate_mipmaps(GpuTexture* texture) override {
        queue_.generate_mipmaps(texture);
        pending_ = true;
    }

    bool read_back(RenderTarget src, void* out, uint32_t pitch) override {
        if (src.texture == nullptr || out == nullptr) {
            return false;
        }
        return run_sync([this, src, out, pitch] { return real_->read_back(src, out, pitch); });
    }

    bool upscale(GpuTexture* src, GpuTexture* dst, UpscaleFilter filter, float sharpness, bool fxaa) override {
        if (src == nullptr || dst == nullptr) {
            return false;
        }
        // Only reached with a non-native upscale mode (native returns early
        // in the caller); drain and run on the worker to preserve order.
        return run_sync([this, src, dst, filter, sharpness, fxaa] {
            return real_->upscale(src, dst, filter, sharpness, fxaa);
        });
    }

    void present(GpuTexture* backbuffer) override {
        queue_.present(backbuffer);
        pending_ = true;
        publish();
        ++producer_presents_;
#ifdef __ANDROID__
        ma::host::energy::end_frame(); // game-thread span (worker skips its own; session stays here)
#endif
    }

    void present_image(const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t pitch) override {
        queue_.present_image(bgra, width, height, pitch);
        pending_ = true;
        publish(); // standalone movie frame, not part of the game batch
        ++producer_images_;
#ifdef __ANDROID__
        ma::host::energy::end_frame(); // parity with show() calling it per image
#endif
    }

    uint64_t frame() const override { return producer_presents_; }
    uint64_t image_frame() const override { return producer_images_; }

    // Game-thread side (producer is single-threaded; no locking needed).
    uint64_t queue_frame() const { return producer_frames_; }
    Renderer* real_published() const { return real_published_.load(std::memory_order_acquire); }

    RenderThreadStats stats() const {
        RenderThreadStats out;
        CommandQueue::Counters c = queue_.counters();
        out.producer_blocked_ns = c.producer_blocked_ns;
        out.blocked_frames = c.blocked_frames;
        out.peak_frame_bytes = c.peak_frame_bytes;
        out.depth = queue_.depth();
        std::lock_guard lock(rm_);
        out.frames_replayed = frames_replayed_;
        out.replay_ns = replay_ns_;
        out.sync_ops = sync_ops_;
        out.sync_wait_ns = sync_wait_ns_;
        return out;
    }

  private:
    Renderer* real_unsafe() const { return real_published_.load(std::memory_order_acquire); }

    void publish() {
        if (!pending_) {
            return;
        }
        queue_.end_frame(); // blocks under backpressure (max 2 in flight)
        ++producer_frames_;
        pending_ = false;
        rm_cv_.notify_one();
    }

    struct SyncCall {
        std::function<void()> fn;
        bool done = false;
        std::exception_ptr err;
    };

    // Drain-and-run: prior commands replay first (ordering), then fn runs on
    // the worker. The game thread blocks; the worker never blocks on the game
    // here, so there is no deadlock (end_frame backpressure resolves via the
    // still-running worker).
    template <typename F>
    auto run_sync(F&& fn) -> decltype(fn()) {
        using R = decltype(fn());
        const auto t0 = std::chrono::steady_clock::now();
        publish();
        SyncCall call;
        if constexpr (std::is_void_v<R>) {
            call.fn = [&] { fn(); };
        } else {
            R result{};
            call.fn = [&] { result = fn(); };
            {
                std::unique_lock lock(rm_);
                rm_cv_.wait(lock, [&] { return queue_.depth() == 0 && worker_idle_; });
                active_sync_ = &call;
                rm_cv_.notify_one();
                rm_cv_.wait(lock, [&] { return call.done; });
                active_sync_ = nullptr;
            }
            if (call.err) {
                std::rethrow_exception(call.err);
            }
            const auto dt = std::chrono::steady_clock::now() - t0;
            std::lock_guard lock(rm_);
            ++sync_ops_;
            sync_wait_ns_ += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(dt).count());
            return result;
        }
        {
            std::unique_lock lock(rm_);
            rm_cv_.wait(lock, [&] { return queue_.depth() == 0 && worker_idle_; });
            active_sync_ = &call;
            rm_cv_.notify_one();
            rm_cv_.wait(lock, [&] { return call.done; });
            active_sync_ = nullptr;
        }
        if (call.err) {
            std::rethrow_exception(call.err);
        }
        const auto dt = std::chrono::steady_clock::now() - t0;
        std::lock_guard lock(rm_);
        ++sync_ops_;
        sync_wait_ns_ += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(dt).count());
    }

    void loop() {
        // The EGL context is created on THIS thread and never leaves it.
        try {
            real_ = factory_ ? factory_() : nullptr;
        } catch (...) {
            failed_ = true;
        }
        factory_ = nullptr;
        real_published_.store(real_.get(), std::memory_order_release);
        {
            std::lock_guard lock(rm_);
            renderer_ready_ = true;
            if (!real_) {
                failed_ = true;
            }
        }
        rm_cv_.notify_all();
        if (!real_) {
            return;
        }
        for (;;) {
            {
                std::lock_guard lock(rm_);
                worker_idle_ = false;
            }
            Frame f;
            if (queue_.try_pop(f)) {
                const auto t0 = std::chrono::steady_clock::now();
                replay_frame(*real_, f);
                const auto dt = std::chrono::steady_clock::now() - t0;
                const uint64_t c = ++completed_;
                if (retire_ != nullptr) {
                    retire_->collect(c - 1);
                }
                {
                    std::lock_guard lock(rm_);
                    stats_snapshot_ = real_->buffer_stats();
                    replay_ns_ += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(dt).count());
                    ++frames_replayed_;
                    worker_idle_ = true;
                }
                rm_cv_.notify_all();
                continue;
            }
            std::unique_lock lock(rm_);
            if (active_sync_ != nullptr) {
                SyncCall* op = active_sync_;
                active_sync_ = nullptr;  // consume it: loop() must not replay the same stack SyncCall twice
                lock.unlock();
                try {
                    op->fn();
                } catch (...) {
                    op->err = std::current_exception();
                }
                lock.lock();
                op->done = true;
                lock.unlock();
                rm_cv_.notify_all();
                continue;
            }
            if (!running_) {
                break;
            }
            worker_idle_ = true;
            rm_cv_.notify_all();
            rm_cv_.wait(lock, [&] { return active_sync_ != nullptr || !running_ || queue_.depth() > 0; });
        }
        // Shutdown: replay what is left, retire everything, then destroy the
        // real renderer here so all GL destroys run on the owner thread.
        Frame f;
        while (queue_.try_pop(f)) {
            replay_frame(*real_, f);
            const uint64_t c = ++completed_;
            if (retire_ != nullptr) {
                retire_->collect(c - 1);
            }
        }
        if (retire_ != nullptr) {
            retire_->drain();
        }
        real_.reset();
    }

    Factory factory_;
    RetireList* retire_ = nullptr; // worker-side collect/drain only
    CommandQueue queue_;
    std::thread thread_;
    std::unique_ptr<Renderer> real_; // worker thread only
    std::atomic<Renderer*> real_published_{nullptr};

    mutable std::mutex rm_;
    mutable std::condition_variable rm_cv_;
    bool running_ = true;
    bool worker_idle_ = false;
    bool renderer_ready_ = false;
    bool failed_ = false;
    SyncCall* active_sync_ = nullptr; // at most one: single producer
    BufferStats stats_snapshot_;
    uint64_t frames_replayed_ = 0;
    uint64_t replay_ns_ = 0;
    uint64_t sync_ops_ = 0;
    uint64_t sync_wait_ns_ = 0;

    // Producer side (game thread only).
    uint64_t producer_frames_ = 0;  // queue frames published (retire key space)
    uint64_t producer_presents_ = 0;
    uint64_t producer_images_ = 0;
    bool pending_ = false;
    // Buffer sizes for discard widening (game thread only; entries for
    // retired buffers persist until teardown — bounded by session count).
    std::unordered_map<GpuBuffer*, uint32_t> buffer_sizes_;

    std::atomic<uint64_t> completed_{0}; // worker-side replay count
};

Proxy* g_proxy = nullptr; // set while a threaded renderer lives (single device)

} // namespace

bool render_thread_active() { return g_active.load(std::memory_order_acquire); }

uint64_t render_thread_queue_frame() {
    Proxy* p = g_proxy;
    return p != nullptr ? p->queue_frame() : 0;
}

Renderer* render_thread_consumer() {
    Proxy* p = g_proxy;
    return p != nullptr ? p->real_published() : nullptr;
}

RenderThreadStats render_thread_stats() {
    Proxy* p = g_proxy;
    return p != nullptr ? p->stats() : RenderThreadStats{};
}

std::unique_ptr<Renderer> create_threaded_proxy_for_test(std::unique_ptr<Renderer> real, RetireList* retire) {
    struct Holder {
        std::unique_ptr<Renderer> renderer;
    };
    auto holder = std::make_shared<Holder>();
    holder->renderer = std::move(real);
    auto proxy = std::make_unique<Proxy>(
        [holder] {
            std::unique_ptr<Renderer> out = std::move(holder->renderer);
            return out;
        },
        retire);
    if (!proxy->ok()) {
        return nullptr;
    }
    g_proxy = proxy.get();
    g_active.store(true, std::memory_order_release);
    return proxy;
}

std::unique_ptr<Renderer> create_threaded_renderer(const PresentOptions& options, RetireList* retire) {
    if (const char* r = std::getenv("MA_RENDERER"); r != nullptr && std::string_view(r) == "vulkan") {
        std::fprintf(stderr, "[RENDER_THREAD] off: MA_RENDERER=vulkan keeps the Vulkan backend unthreaded\n");
        return nullptr;
    }
    auto proxy = std::make_unique<Proxy>(options, retire);
    if (!proxy->ok()) {
        std::fprintf(stderr, "[RENDER_THREAD] worker failed to create a renderer, falling back to synchronous\n");
        return nullptr; // Proxy dtor joins the worker on the shutdown path
    }
    g_proxy = proxy.get();
    g_active.store(true, std::memory_order_release);
    std::fprintf(stderr, "[RENDER_THREAD] on: game records, worker replays (max 2 frames in flight)\n");
    return proxy;
}

} // namespace ma::gfx
