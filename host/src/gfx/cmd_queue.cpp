#include "gfx/cmd_queue.hpp"

#include <chrono>
#include <cstring>

namespace ma::gfx {

Frame::Blob Frame::append(const void* data, size_t size) {
    if (size == 0) {
        return {};
    }
    size_t aligned = (arena.size() + 15) & ~size_t(15);
    arena.resize(aligned); // zero-fills the alignment gap
    size_t offset = arena.size();
    arena.resize(offset + size);
    if (data != nullptr) {
        std::memcpy(arena.data() + offset, data, size);
    } else {
        std::memset(arena.data() + offset, 0, size); // keeps replay pointers valid
    }
    return {offset, size};
}

CommandQueue::CommandQueue() : CommandQueue(Options{}) {}

CommandQueue::CommandQueue(Options options) : options_(options) {
    if (options_.max_frames == 0) {
        options_.max_frames = 1;
    }
}

// Record path: producer-only, so no locking here; counters_ members are
// atomic and counters()/depth() synchronize through the queue mutex.

void CommandQueue::draw(const DrawCall& call) {
    Frame::DrawCmd cmd;
    cmd.call = call;
    for (size_t s = 0; s < kMaxStreams; ++s) {
        const StreamData& stream = call.streams[s];
        // Buffer-backed streams are GPU-resident: the data pointer is unused.
        if (stream.data != nullptr && stream.buffer == nullptr && stream.size > 0) {
            cmd.streams[s] = pending_.append(stream.data, stream.size);
            counters_.bytes_copied.fetch_add(cmd.streams[s].size, std::memory_order_relaxed);
        }
    }
    if (call.indices != nullptr && call.index_buffer == nullptr && call.index_count > 0) {
        cmd.indices = pending_.append(call.indices, size_t(call.index_count) * (call.index32 ? 4 : 2));
        counters_.bytes_copied.fetch_add(cmd.indices.size, std::memory_order_relaxed);
    }
    if (call.vs_consts != nullptr && call.vs_const_bytes > 0) {
        size_t size = call.vs_const_bytes;
        if (size > sizeof(VertexConstants)) {
            size = sizeof(VertexConstants);
        }
        cmd.vs_consts = pending_.append(call.vs_consts, size);
        cmd.call.vs_const_bytes = static_cast<uint32_t>(size); // clamp: replay reads exactly the copy
        counters_.bytes_copied.fetch_add(cmd.vs_consts.size, std::memory_order_relaxed);
    }
    if (call.ps_consts != nullptr && call.ps_const_bytes > 0) {
        size_t size = call.ps_const_bytes;
        if (size > sizeof(PixelConstants)) {
            size = sizeof(PixelConstants);
        }
        cmd.ps_consts = pending_.append(call.ps_consts, size);
        cmd.call.ps_const_bytes = static_cast<uint32_t>(size); // clamp: replay reads exactly the copy
        counters_.bytes_copied.fetch_add(cmd.ps_consts.size, std::memory_order_relaxed);
    }
    pending_.commands.emplace_back(std::move(cmd));
    counters_.commands.fetch_add(1, std::memory_order_relaxed);
}

void CommandQueue::draw_light_pools(const LightPoolPass& pass) {
    Frame::LightPoolsCmd cmd;
    cmd.pass = pass;
    if (!pass.vertices.empty()) {
        cmd.vertices = pending_.append(pass.vertices.data(), pass.vertices.size() * sizeof(LightPoolVertex));
        counters_.bytes_copied.fetch_add(cmd.vertices.size, std::memory_order_relaxed);
    }
    pending_.commands.emplace_back(std::move(cmd));
    counters_.commands.fetch_add(1, std::memory_order_relaxed);
}

void CommandQueue::set_targets(RenderTarget color, GpuTexture* depth) {
    Frame::SetTargetsCmd cmd;
    cmd.color = color;
    cmd.depth = depth;
    pending_.commands.emplace_back(cmd);
    counters_.commands.fetch_add(1, std::memory_order_relaxed);
}

void CommandQueue::clear(uint32_t flags, std::span<const Rect> rects, const Viewport& viewport, uint32_t color,
                         float z, uint32_t stencil) {
    Frame::ClearCmd cmd;
    cmd.flags = flags;
    if (!rects.empty()) {
        cmd.rects = pending_.append(rects.data(), rects.size() * sizeof(Rect));
        counters_.bytes_copied.fetch_add(cmd.rects.size, std::memory_order_relaxed);
    }
    cmd.viewport = viewport;
    cmd.color = color;
    cmd.z = z;
    cmd.stencil = stencil;
    pending_.commands.emplace_back(std::move(cmd));
    counters_.commands.fetch_add(1, std::memory_order_relaxed);
}

void CommandQueue::stretch(RenderTarget src, const Rect& src_rect, RenderTarget dst, const Rect& dst_rect,
                           bool linear) {
    Frame::StretchCmd cmd;
    cmd.src = src;
    cmd.src_rect = src_rect;
    cmd.dst = dst;
    cmd.dst_rect = dst_rect;
    cmd.linear = linear;
    pending_.commands.emplace_back(cmd);
    counters_.commands.fetch_add(1, std::memory_order_relaxed);
}

void CommandQueue::generate_mipmaps(GpuTexture* texture) {
    Frame::GenMipsCmd cmd;
    cmd.texture = texture;
    pending_.commands.emplace_back(cmd);
    counters_.commands.fetch_add(1, std::memory_order_relaxed);
}

void CommandQueue::upload(GpuTexture* texture, uint32_t face, uint32_t level, const void* data, size_t size,
                          uint32_t pitch) {
    Frame::UploadCmd cmd;
    cmd.texture = texture;
    cmd.face = face;
    cmd.level = level;
    cmd.bytes = pending_.append(data, size);
    cmd.pitch = pitch;
    counters_.bytes_copied.fetch_add(cmd.bytes.size, std::memory_order_relaxed);
    pending_.commands.emplace_back(std::move(cmd));
    counters_.commands.fetch_add(1, std::memory_order_relaxed);
}

void CommandQueue::update_buffer(GpuBuffer* buffer, const uint8_t* contents, uint32_t begin, uint32_t end,
                                 BufferWrite write) {
    Frame::UpdateBufferCmd cmd;
    cmd.buffer = buffer;
    if (end > begin) {
        // Record contents[0, end): replay hands the backend the owned base
        // with the original begin/end, so base + begin stays in the arena and
        // the discard path (which rereads from the base) is satisfied.
        cmd.bytes = pending_.append(contents != nullptr ? contents : nullptr, size_t(end));
        counters_.bytes_copied.fetch_add(cmd.bytes.size, std::memory_order_relaxed);
    }
    cmd.begin = begin;
    cmd.end = end;
    cmd.write = write;
    pending_.commands.emplace_back(std::move(cmd));
    counters_.commands.fetch_add(1, std::memory_order_relaxed);
}

void CommandQueue::present(GpuTexture* backbuffer) {
    Frame::PresentCmd cmd;
    cmd.backbuffer = backbuffer;
    pending_.commands.emplace_back(cmd);
    counters_.commands.fetch_add(1, std::memory_order_relaxed);
}

void CommandQueue::present_image(const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t pitch) {
    Frame::PresentImageCmd cmd;
    cmd.pixels = pending_.append(bgra, size_t(pitch) * height);
    cmd.width = width;
    cmd.height = height;
    cmd.pitch = pitch;
    counters_.bytes_copied.fetch_add(cmd.pixels.size, std::memory_order_relaxed);
    pending_.commands.emplace_back(std::move(cmd));
    counters_.commands.fetch_add(1, std::memory_order_relaxed);
}

void CommandQueue::end_frame() {
    auto start = std::chrono::steady_clock::now();
    std::unique_lock<std::mutex> lock(mutex_);
    bool waited = queue_.size() >= options_.max_frames;
    // Shutdown unblocks a waiting producer, but the frame is still queued and
    // drained: recording is never silently dropped.
    not_full_.wait(lock, [&] { return shutdown_ || queue_.size() < options_.max_frames; });
    if (waited) {
        auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start);
        counters_.producer_blocked_ns.fetch_add(uint64_t(ns.count()), std::memory_order_relaxed);
        counters_.blocked_frames.fetch_add(1, std::memory_order_relaxed);
    }
    size_t frame_bytes = pending_.arena.size();
    size_t peak = counters_.peak_frame_bytes.load(std::memory_order_relaxed);
    while (frame_bytes > peak) {
        if (counters_.peak_frame_bytes.compare_exchange_weak(peak, frame_bytes, std::memory_order_relaxed)) {
            break;
        }
    }
    queue_.push_back(std::move(pending_));
    pending_ = Frame{};
    counters_.frames.fetch_add(1, std::memory_order_relaxed);
    lock.unlock();
    not_empty_.notify_one();
}

bool CommandQueue::wait_pop(Frame& out) {
    std::unique_lock<std::mutex> lock(mutex_);
    not_empty_.wait(lock, [&] { return shutdown_ || !queue_.empty(); });
    if (queue_.empty()) {
        return false;
    }
    out = std::move(queue_.front());
    queue_.pop_front();
    lock.unlock();
    not_full_.notify_one();
    return true;
}

bool CommandQueue::try_pop(Frame& out) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (queue_.empty()) {
        return false;
    }
    out = std::move(queue_.front());
    queue_.pop_front();
    lock.unlock();
    not_full_.notify_one();
    return true;
}

void CommandQueue::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    shutdown_ = true;
    not_full_.notify_all();
    not_empty_.notify_all();
}

CommandQueue::Counters CommandQueue::counters() const {
    Counters out;
    out.commands = counters_.commands.load(std::memory_order_relaxed);
    out.frames = counters_.frames.load(std::memory_order_relaxed);
    out.bytes_copied = counters_.bytes_copied.load(std::memory_order_relaxed);
    out.producer_blocked_ns = counters_.producer_blocked_ns.load(std::memory_order_relaxed);
    out.blocked_frames = counters_.blocked_frames.load(std::memory_order_relaxed);
    out.peak_frame_bytes = counters_.peak_frame_bytes.load(std::memory_order_relaxed);
    return out;
}

size_t CommandQueue::depth() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.size();
}

namespace {

constexpr uint8_t kEmpty = 0; // stand-in payload for degenerate empty uploads/updates

DrawCall resolve_draw(const Frame& frame, const Frame::DrawCmd& cmd) {
    DrawCall out = cmd.call;
    for (size_t s = 0; s < kMaxStreams; ++s) {
        out.streams[s].data = frame.bytes(cmd.streams[s]);
    }
    out.indices = frame.bytes(cmd.indices);
    out.vs_consts = cmd.vs_consts.size == 0
                        ? nullptr
                        : reinterpret_cast<const VertexConstants*>(frame.bytes(cmd.vs_consts));
    out.ps_consts = cmd.ps_consts.size == 0
                        ? nullptr
                        : reinterpret_cast<const PixelConstants*>(frame.bytes(cmd.ps_consts));
    return out;
}

} // namespace

void replay_frame(Renderer& renderer, const Frame& frame) {
    for (const Frame::Command& command : frame.commands) {
        std::visit(
            [&](const auto& cmd) {
                using T = std::decay_t<decltype(cmd)>;
                if constexpr (std::is_same_v<T, Frame::DrawCmd>) {
                    DrawCall call = resolve_draw(frame, cmd);
                    renderer.draw(call);
                } else if constexpr (std::is_same_v<T, Frame::LightPoolsCmd>) {
                    LightPoolPass pass;
                    pass.vertices = cmd.vertices.size == 0
                                        ? std::span<const LightPoolVertex>{}
                                        : std::span<const LightPoolVertex>(
                                              reinterpret_cast<const LightPoolVertex*>(frame.bytes(cmd.vertices)),
                                              cmd.vertices.size / sizeof(LightPoolVertex));
                    std::memcpy(pass.inverse_view_projection, cmd.pass.inverse_view_projection,
                                sizeof(pass.inverse_view_projection));
                    std::memcpy(pass.fog, cmd.pass.fog, sizeof(pass.fog));
                    renderer.draw_light_pools(pass);
                } else if constexpr (std::is_same_v<T, Frame::SetTargetsCmd>) {
                    renderer.set_targets(cmd.color, cmd.depth);
                } else if constexpr (std::is_same_v<T, Frame::ClearCmd>) {
                    auto rects = cmd.rects.size == 0
                                     ? std::span<const Rect>{}
                                     : std::span<const Rect>(reinterpret_cast<const Rect*>(frame.bytes(cmd.rects)),
                                                             cmd.rects.size / sizeof(Rect));
                    renderer.clear(cmd.flags, rects, cmd.viewport, cmd.color, cmd.z, cmd.stencil);
                } else if constexpr (std::is_same_v<T, Frame::StretchCmd>) {
                    renderer.stretch(cmd.src, cmd.src_rect, cmd.dst, cmd.dst_rect, cmd.linear);
                } else if constexpr (std::is_same_v<T, Frame::GenMipsCmd>) {
                    renderer.generate_mipmaps(cmd.texture);
                } else if constexpr (std::is_same_v<T, Frame::UploadCmd>) {
                    const uint8_t* bytes = frame.bytes(cmd.bytes);
                    renderer.upload(cmd.texture, cmd.face, cmd.level, bytes != nullptr ? bytes : &kEmpty, cmd.pitch);
                } else if constexpr (std::is_same_v<T, Frame::UpdateBufferCmd>) {
                    // contents[0, end) is owned; the backend's contents + begin
                    // lands back inside the arena. No pointer arithmetic here.
                    const uint8_t* base = frame.bytes(cmd.bytes);
                    renderer.update_buffer(cmd.buffer, base != nullptr ? base : &kEmpty, cmd.begin, cmd.end,
                                           cmd.write);
                } else if constexpr (std::is_same_v<T, Frame::PresentCmd>) {
                    renderer.present(cmd.backbuffer);
                } else if constexpr (std::is_same_v<T, Frame::PresentImageCmd>) {
                    const uint8_t* pixels = frame.bytes(cmd.pixels);
                    renderer.present_image(pixels != nullptr ? pixels : &kEmpty, cmd.width, cmd.height, cmd.pitch);
                }
            },
            command);
    }
}

} // namespace ma::gfx
