#include "check.hpp"

#include "gfx/cmd_queue.hpp"

#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

using namespace ma::gfx;

namespace {

uint64_t fnv(const void* data, size_t size, uint64_t hash = 1469598103934665603ull) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

void poison(void* data, size_t size, uint8_t value) {
    std::memset(data, value, size); // structs here are trivially copyable; void* avoids -Wclass-memaccess
}

// FNV over a DrawCall with pointer targets replaced by hashes of the bytes
// they point at, so direct calls and record + replay produce identical hashes.
uint64_t hash_draw(const DrawCall& c) {
    uint64_t h = 1469598103934665603ull;
    for (size_t s = 0; s < kMaxStreams; ++s) {
        const StreamData& stream = c.streams[s];
        h = fnv(&stream.buffer, sizeof(stream.buffer), h);
        h = fnv(&stream.offset, sizeof(stream.offset), h);
        h = fnv(&stream.size, sizeof(stream.size), h);
        if (stream.data != nullptr && stream.buffer == nullptr) {
            h = fnv(stream.data, stream.size, h);
        }
    }
    h = fnv(&c.index_buffer, sizeof(c.index_buffer), h);
    h = fnv(&c.index_offset, sizeof(c.index_offset), h);
    h = fnv(&c.index_count, sizeof(c.index_count), h);
    h = fnv(&c.index32, sizeof(c.index32), h);
    h = fnv(&c.base_vertex, sizeof(c.base_vertex), h);
    h = fnv(&c.first_vertex, sizeof(c.first_vertex), h);
    h = fnv(&c.vertex_count, sizeof(c.vertex_count), h);
    h = fnv(&c.primitive, sizeof(c.primitive), h);
    if (c.indices != nullptr && c.index_buffer == nullptr) {
        h = fnv(c.indices, size_t(c.index_count) * (c.index32 ? 4 : 2), h);
    }
    h = fnv(c.textures.data(), c.textures.size() * sizeof(GpuTexture*), h);
    h = fnv(c.samplers.data(), c.samplers.size() * sizeof(SamplerDesc), h);
    h = fnv(&c.viewport, sizeof(c.viewport), h);
    h = fnv(&c.scissor_enable, sizeof(c.scissor_enable), h);
    h = fnv(&c.scissor, sizeof(c.scissor), h);
    h = fnv(&c.depth_stencil, sizeof(c.depth_stencil), h);
    h = fnv(&c.cull, sizeof(c.cull), h);
    h = fnv(&c.wireframe, sizeof(c.wireframe), h);
    h = fnv(&c.depth_bias, sizeof(c.depth_bias), h);
    h = fnv(&c.slope_bias, sizeof(c.slope_bias), h);
    h = fnv(&c.stencil_ref, sizeof(c.stencil_ref), h);
    h = fnv(c.blend_color, sizeof(c.blend_color), h);
    h = fnv(&c.vs_const_bytes, sizeof(c.vs_const_bytes), h);
    if (c.vs_consts != nullptr) {
        h = fnv(c.vs_consts, c.vs_const_bytes, h);
    }
    h = fnv(&c.ps_const_bytes, sizeof(c.ps_const_bytes), h);
    if (c.ps_consts != nullptr) {
        h = fnv(c.ps_consts, c.ps_const_bytes, h);
    }
    h = fnv(&c.key, sizeof(c.key), h);
    h = fnv(&c.vs, sizeof(c.vs), h);
    h = fnv(&c.fs, sizeof(c.fs), h);
    return h;
}

struct MockRenderer : Renderer {
    // Log entries: name + fingerprint. Payload bytes are hashed, never stored,
    // so the 10k-command test stays small while still proving byte equality.
    // Upload payloads are checked out-of-band (expected_uploads) because the
    // Renderer::upload signature carries no size.
    std::vector<std::pair<std::string, uint64_t>> log;

    void set_layer(void*) override {}
    GpuTexture* create_texture(const TextureInfo&) override { return nullptr; }
    void destroy_texture(GpuTexture*) override {}
    const TextureInfo& texture_info(const GpuTexture*) const override {
        static TextureInfo info;
        return info;
    }
    void upload(GpuTexture* t, uint32_t face, uint32_t level, const void* data, uint32_t pitch) override {
        uint64_t h = fnv(&t, sizeof(t));
        h = fnv(&face, sizeof(face), h);
        h = fnv(&level, sizeof(level), h);
        h = fnv(&pitch, sizeof(pitch), h);
        log.emplace_back("upload", h);
        // F4: capture the replayed payload pointer so the test can memcmp it
        // against the expected bytes (the arena outlives replay here).
        uploads_seen.push_back({t, face, level, pitch, data});
    }
    struct SeenUpload {
        GpuTexture* texture = nullptr;
        uint32_t face = 0;
        uint32_t level = 0;
        uint32_t pitch = 0;
        const void* data = nullptr;
    };
    std::vector<SeenUpload> uploads_seen;
    GpuBuffer* create_buffer(uint32_t) override { return nullptr; }
    void destroy_buffer(GpuBuffer*) override {}
    void update_buffer(GpuBuffer* b, const uint8_t* contents, uint32_t begin, uint32_t end,
                       BufferWrite write) override {
        uint64_t h = fnv(&b, sizeof(b));
        h = fnv(&begin, sizeof(begin), h);
        h = fnv(&end, sizeof(end), h);
        h = fnv(&write, sizeof(write), h);
        if (end > begin) {
            h = fnv(contents + begin, size_t(end) - begin, h);
        }
        log.emplace_back("update_buffer", h);
        // F2: capture the base pointer so the test can prove it stays inside
        // the frame arena (no `owned - begin` out-of-range formation).
        last_ub_base = contents;
        last_ub_begin = begin;
        last_ub_end = end;
    }
    const uint8_t* last_ub_base = nullptr;
    uint32_t last_ub_begin = 0;
    uint32_t last_ub_end = 0;
    BufferStats buffer_stats() const override { return {}; }
    void set_targets(RenderTarget color, GpuTexture* depth) override {
        uint64_t h = fnv(&color.texture, sizeof(color.texture));
        h = fnv(&color.face, sizeof(color.face), h);
        h = fnv(&color.level, sizeof(color.level), h);
        h = fnv(&depth, sizeof(depth), h);
        log.emplace_back("set_targets", h);
    }
    void clear(uint32_t flags, std::span<const Rect> rects, const Viewport& viewport, uint32_t color, float z,
               uint32_t stencil) override {
        uint64_t h = fnv(&flags, sizeof(flags));
        h = fnv(&viewport, sizeof(viewport), h);
        h = fnv(&color, sizeof(color), h);
        h = fnv(&z, sizeof(z), h);
        h = fnv(&stencil, sizeof(stencil), h);
        if (!rects.empty()) {
            h = fnv(rects.data(), rects.size() * sizeof(Rect), h);
        }
        log.emplace_back("clear", h);
    }
    void draw(const DrawCall& call) override { log.emplace_back("draw", hash_draw(call)); }
    bool draw_light_pools(const LightPoolPass& pass) override {
        uint64_t h = 0;
        if (!pass.vertices.empty()) {
            h = fnv(pass.vertices.data(), pass.vertices.size() * sizeof(LightPoolVertex), h);
        }
        h = fnv(pass.inverse_view_projection, sizeof(pass.inverse_view_projection), h);
        h = fnv(pass.fog, sizeof(pass.fog), h);
        log.emplace_back("draw_light_pools", h);
        return true;
    }
    void stretch(RenderTarget src, const Rect& src_rect, RenderTarget dst, const Rect& dst_rect,
                 bool linear) override {
        uint64_t h = fnv(&src.texture, sizeof(src.texture));
        h = fnv(&src.face, sizeof(src.face), h);
        h = fnv(&src.level, sizeof(src.level), h);
        h = fnv(&src_rect, sizeof(src_rect), h);
        h = fnv(&dst.texture, sizeof(dst.texture), h);
        h = fnv(&dst.face, sizeof(dst.face), h);
        h = fnv(&dst.level, sizeof(dst.level), h);
        h = fnv(&dst_rect, sizeof(dst_rect), h);
        h = fnv(&linear, sizeof(linear), h);
        log.emplace_back("stretch", h);
    }
    void generate_mipmaps(GpuTexture* texture) override {
        log.emplace_back("generate_mipmaps", fnv(&texture, sizeof(texture)));
    }
    bool read_back(RenderTarget, void*, uint32_t) override { return false; }
    void present(GpuTexture* backbuffer) override {
        log.emplace_back("present", fnv(&backbuffer, sizeof(backbuffer)));
    }
    void present_image(const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t pitch) override {
        uint64_t h = fnv(&width, sizeof(width));
        h = fnv(&height, sizeof(height), h);
        h = fnv(&pitch, sizeof(pitch), h);
        h = fnv(bgra, size_t(pitch) * height, h);
        log.emplace_back("present_image", h);
    }
    uint64_t frame() const override { return 0; }
    uint64_t image_frame() const override { return 0; }
};

GpuTexture* fake_texture(uintptr_t id) { return reinterpret_cast<GpuTexture*>(id); }
GpuBuffer* fake_buffer(uintptr_t id) { return reinterpret_cast<GpuBuffer*>(id); }

DrawCall make_up_draw(uint32_t seed, std::vector<uint8_t>& verts, std::vector<uint8_t>& indices,
                      VertexConstants& vs_consts, PixelConstants& ps_consts, bool indexed) {
    for (size_t i = 0; i < verts.size(); ++i) {
        verts[i] = static_cast<uint8_t>((seed + i * 31u) & 0xff);
    }
    for (size_t i = 0; i < indices.size(); ++i) {
        indices[i] = static_cast<uint8_t>((seed * 7u + i * 13u) & 0xff);
    }
    for (size_t i = 0; i < sizeof(vs_consts); ++i) {
        reinterpret_cast<uint8_t*>(&vs_consts)[i] = static_cast<uint8_t>((seed + i) & 0xff);
    }
    for (size_t i = 0; i < sizeof(ps_consts); ++i) {
        reinterpret_cast<uint8_t*>(&ps_consts)[i] = static_cast<uint8_t>((seed * 3u + i) & 0xff);
    }
    DrawCall call;
    call.streams[0] = StreamData{verts.data(), static_cast<uint32_t>(verts.size())};
    call.streams[1] = StreamData{nullptr, 0, fake_buffer(0x5000 + seed % 7), 64}; // GPU-resident: nothing copied
    call.primitive = 4;
    call.vertex_count = static_cast<uint32_t>(verts.size() / 32);
    if (indexed) {
        call.indices = indices.data();
        call.index_count = static_cast<uint32_t>(indices.size() / 2);
        call.index32 = false;
        call.base_vertex = 3;
    } else {
        call.first_vertex = 1;
    }
    call.textures[0] = fake_texture(0x1000 + seed % 5);
    call.samplers[0] = SamplerDesc{};
    call.viewport = Viewport{0, 0, 1280, 720, 0, 1};
    call.vs_consts = &vs_consts;
    call.vs_const_bytes = 2 * 16 + 3 * 16; // used prefix only, like d3d9 prepare_draw
    call.ps_consts = &ps_consts;
    call.ps_const_bytes = 2 * 16 + 1 * 16;
    return call;
}

struct ExpectedUpload {
    GpuTexture* texture;
    uint32_t face;
    uint32_t level;
    uint32_t pitch;
    std::vector<uint8_t> bytes;
};

// Applies op number i to both the direct renderer and the queue (producer
// scratch is reused across calls, exactly like d3d9's Device scratch).
void apply_op(uint32_t i, MockRenderer& direct, CommandQueue& queue, std::vector<uint8_t>& scratch,
              std::vector<uint8_t>& idx, VertexConstants& vs_consts, PixelConstants& ps_consts,
              std::vector<ExpectedUpload>& expected_uploads) {
    switch (i % 10) {
    case 0:
    case 1: {
        DrawCall call = make_up_draw(i, scratch, idx, vs_consts, ps_consts, i % 10 == 1);
        direct.draw(call);
        queue.draw(call);
        break;
    }
    case 2: {
        Rect rects[3] = {{0, 0, 640, 360}, {10, 20, 30, 40}, {-5, -5, 5, 5}};
        std::span<const Rect> span(rects, i % 4); // 0..3 rects, incl. empty
        Viewport vp{0, 0, 1280, 720, 0, 1};
        direct.clear(i, span, vp, 0xff112233u + i, 0.5f, i);
        queue.clear(i, span, vp, 0xff112233u + i, 0.5f, i);
        break;
    }
    case 3: {
        RenderTarget color{fake_texture(0x2000 + i % 3), i % 2, 0};
        direct.set_targets(color, fake_texture(0x3000));
        queue.set_targets(color, fake_texture(0x3000));
        break;
    }
    case 4: {
        RenderTarget src{fake_texture(0x2000), 0, 0};
        RenderTarget dst{fake_texture(0x2001), 0, 0};
        Rect a{0, 0, 640, 360};
        Rect b{0, 0, 1280, 720};
        direct.stretch(src, a, dst, b, (i & 1) != 0);
        queue.stretch(src, a, dst, b, (i & 1) != 0);
        break;
    }
    case 5: {
        for (size_t k = 0; k < scratch.size(); ++k) {
            scratch[k] = static_cast<uint8_t>((i + k * 17u) & 0xff);
        }
        size_t bytes = 64 + (i % 256);
        ExpectedUpload want{fake_texture(0x4000), i % 2, 0, 1024 + i, {scratch.begin(), scratch.begin() + bytes}};
        direct.upload(want.texture, want.face, want.level, scratch.data(), want.pitch);
        queue.upload(want.texture, want.face, want.level, scratch.data(), bytes, want.pitch);
        expected_uploads.push_back(std::move(want));
        break;
    }
    case 6: {
        for (size_t k = 0; k < scratch.size(); ++k) {
            scratch[k] = static_cast<uint8_t>((i * 3u + k) & 0xff);
        }
        uint32_t begin = (i * 16u) % 512;
        uint32_t end = begin + 64 + (i % 128);
        direct.update_buffer(fake_buffer(0x6000), scratch.data(), begin, end, BufferWrite::no_overwrite);
        queue.update_buffer(fake_buffer(0x6000), scratch.data(), begin, end, BufferWrite::no_overwrite);
        break;
    }
    case 7: {
        for (size_t k = 0; k < scratch.size(); ++k) {
            scratch[k] = static_cast<uint8_t>((i * 5u + k * 7u) & 0xff);
        }
        LightPoolPass pass;
        size_t verts = 1 + (i % 8);
        pass.vertices = std::span<const LightPoolVertex>(reinterpret_cast<const LightPoolVertex*>(scratch.data()),
                                                        verts);
        pass.inverse_view_projection[0] = float(i);
        pass.fog[3] = float(i) * 0.5f;
        direct.draw_light_pools(pass);
        queue.draw_light_pools(pass);
        break;
    }
    case 8: {
        if ((i & 2) != 0) {
            direct.generate_mipmaps(fake_texture(0x4000));
            queue.generate_mipmaps(fake_texture(0x4000));
        } else {
            for (size_t k = 0; k < 128 * 4; ++k) {
                scratch[k] = static_cast<uint8_t>((i + k) & 0xff);
            }
            direct.present_image(scratch.data(), 128, 4, 128 * 4);
            queue.present_image(scratch.data(), 128, 4, 128 * 4);
        }
        break;
    }
    case 9: {
        direct.present(fake_texture(0x7000));
        queue.present(fake_texture(0x7000));
        break;
    }
    }
}

void test_replay_equivalence_10k() {
    // 10k mixed commands incl. UP draws: identical mock logs for direct calls
    // vs record + replay prove order, content and ownership at scale.
    constexpr uint32_t kOps = 10000;
    constexpr uint32_t kFrameOps = 97;
    CommandQueue queue(CommandQueue::Options{4096}); // no consumer yet: never block here (see backpressure test)
    MockRenderer direct;
    std::vector<uint8_t> scratch(4096);
    std::vector<uint8_t> idx(1024);
    VertexConstants vs_consts{};
    PixelConstants ps_consts{};
    std::vector<ExpectedUpload> expected_uploads;
    uint32_t frames = 0;
    for (uint32_t i = 0; i < kOps; ++i) {
        apply_op(i, direct, queue, scratch, idx, vs_consts, ps_consts, expected_uploads);
        if ((i + 1) % kFrameOps == 0) {
            queue.end_frame();
            ++frames;
        }
    }
    queue.end_frame();
    ++frames;

    CommandQueue::Counters counters = queue.counters();
    CHECK(counters.commands == kOps);
    CHECK(counters.frames == frames);
    CHECK(counters.bytes_copied > 0);
    CHECK(counters.peak_frame_bytes > 0);

    // Overwrite every producer scratch buffer: replayed bytes must be
    // unaffected (deep copy), which the checks below prove.
    std::memset(scratch.data(), 0xA5, scratch.size());
    std::memset(idx.data(), 0x5A, idx.size());
    poison(&vs_consts, sizeof(vs_consts), 0xC3);
    poison(&ps_consts, sizeof(ps_consts), 0x3C);

    std::vector<Frame> popped;
    Frame frame;
    while (queue.try_pop(frame)) {
        popped.push_back(std::move(frame));
    }
    CHECK(popped.size() == frames);

    // Upload payloads byte-for-byte against the pre-mutation copies.
    size_t uploads = 0;
    for (const Frame& f : popped) {
        for (const Frame::Command& cmd : f.commands) {
            const auto* up = std::get_if<Frame::UploadCmd>(&cmd);
            if (up == nullptr) {
                continue;
            }
            CHECK(uploads < expected_uploads.size());
            const ExpectedUpload& want = expected_uploads[uploads++];
            CHECK(up->texture == want.texture);
            CHECK(up->face == want.face);
            CHECK(up->pitch == want.pitch);
            CHECK(up->bytes.size == want.bytes.size());
            CHECK(std::memcmp(f.bytes(up->bytes), want.bytes.data(), want.bytes.size()) == 0);
        }
    }
    CHECK(uploads == expected_uploads.size());

    MockRenderer replayed;
    for (const Frame& f : popped) {
        replay_frame(replayed, f);
    }
    CHECK(direct.log.size() == replayed.log.size());
    CHECK(direct.log.size() == kOps);
    for (size_t i = 0; i < direct.log.size() && i < replayed.log.size(); ++i) {
        if (direct.log[i] != replayed.log[i]) {
            CHECK(false);
            break;
        }
    }
    // F4: the replayed upload DATA pointer must reference the recorded bytes.
    CHECK(replayed.uploads_seen.size() == expected_uploads.size());
    for (size_t i = 0; i < replayed.uploads_seen.size() && i < expected_uploads.size(); ++i) {
        const auto& seen = replayed.uploads_seen[i];
        const ExpectedUpload& want = expected_uploads[i];
        bool match = seen.texture == want.texture && seen.face == want.face && seen.level == want.level &&
                     seen.pitch == want.pitch && seen.data != nullptr;
        if (match) {
            match = std::memcmp(seen.data, want.bytes.data(), want.bytes.size()) == 0;
        }
        if (!match) {
            CHECK(false);
            break;
        }
    }
}

void test_deep_copy_exact() {
    // Mutate producer scratch after push; consumer bytes must be unchanged.
    CommandQueue queue;
    std::vector<uint8_t> verts(256);
    std::vector<uint8_t> indices(64);
    VertexConstants vs_consts{};
    PixelConstants ps_consts{};
    DrawCall call = make_up_draw(42, verts, indices, vs_consts, ps_consts, true);
    std::vector<uint8_t> want_verts = verts;
    std::vector<uint8_t> want_idx = indices;
    queue.draw(call);
    queue.end_frame();

    std::memset(verts.data(), 0xFF, verts.size());
    std::memset(indices.data(), 0xFF, indices.size());
    poison(&vs_consts, sizeof(vs_consts), 0xFF);

    Frame frame;
    CHECK(queue.wait_pop(frame));
    CHECK(frame.commands.size() == 1u);
    const auto* draw = std::get_if<Frame::DrawCmd>(&frame.commands[0]);
    CHECK(draw != nullptr);
    CHECK(draw->streams[0].size == want_verts.size());
    CHECK(std::memcmp(frame.bytes(draw->streams[0]), want_verts.data(), want_verts.size()) == 0);
    CHECK(std::memcmp(frame.bytes(draw->indices), want_idx.data(), want_idx.size()) == 0);
    CHECK(draw->streams[1].size == 0u); // GPU-resident stream: nothing owned
    CHECK(frame.bytes(draw->streams[1]) == nullptr);
    queue.shutdown();
}

void test_spsc_fifo_threads() {
    // Two threads, one producer one consumer; FIFO order survives the queue.
    constexpr int kFrames = 200;
    CommandQueue queue(CommandQueue::Options{2});
    std::thread producer([&] {
        for (int i = 0; i < kFrames; ++i) {
            queue.clear(uint32_t(i), {}, Viewport{0, 0, 64, 64, 0, 1}, 0xff000000u | uint32_t(i), 1.0f, 0);
            queue.end_frame();
        }
    });
    std::vector<uint64_t> seen;
    seen.reserve(kFrames);
    std::thread consumer([&] {
        MockRenderer renderer;
        Frame frame;
        while (queue.wait_pop(frame)) {
            replay_frame(renderer, frame);
            for (const auto& entry : renderer.log) {
                seen.push_back(entry.second);
            }
            renderer.log.clear();
        }
    });
    producer.join();
    queue.shutdown();
    consumer.join();
    CHECK(seen.size() == size_t(kFrames));
    for (size_t i = 0; i < seen.size(); ++i) {
        // clear() hashes flags (= frame id) first; recompute to extract order.
        MockRenderer probe;
        probe.clear(uint32_t(i), {}, Viewport{0, 0, 64, 64, 0, 1}, 0xff000000u | uint32_t(i), 1.0f, 0);
        if (seen[i] != probe.log[0].second) {
            CHECK(false);
            break;
        }
    }
    CommandQueue::Counters counters = queue.counters();
    CHECK(counters.frames == uint64_t(kFrames));
    CHECK(counters.commands == uint64_t(kFrames));
}

void test_backpressure_blocks() {
    // max_frames = 1: the second end_frame() cannot complete until the
    // consumer pops. Deterministic: the producer structurally cannot proceed.
    CommandQueue queue(CommandQueue::Options{1});
    queue.clear(0, {}, Viewport{}, 0, 0, 0);
    queue.end_frame();
    CHECK(queue.depth() == 1u);

    std::atomic<bool> second_done{false};
    std::thread producer([&] {
        queue.clear(1, {}, Viewport{}, 0, 0, 0);
        queue.end_frame(); // must block: queue already holds 1 frame
        second_done.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(!second_done.load());
    CHECK(queue.depth() == 1u);
    Frame frame;
    CHECK(queue.try_pop(frame));
    producer.join();
    CHECK(second_done.load());
    CHECK(queue.depth() == 1u);
    CommandQueue::Counters counters = queue.counters();
    CHECK(counters.blocked_frames >= 1u);
    CHECK(counters.producer_blocked_ns > 0u);
    queue.shutdown();
    while (queue.try_pop(frame)) {
    }
    CHECK(!queue.wait_pop(frame)); // shut down and drained
}

void test_empty_frame_and_shutdown() {
    CommandQueue queue;
    Frame frame;
    CHECK(!queue.try_pop(frame));
    queue.end_frame(); // empty frame is still a frame
    CHECK(queue.depth() == 1u);
    CHECK(queue.try_pop(frame));
    CHECK(frame.commands.empty());
    queue.shutdown();
    CHECK(!queue.wait_pop(frame));
}

void test_vs_ps_const_clamp() {
    // F1: const byte counts past the struct size must be clamped to the
    // recorded prefix, or replay reads heap OOB (real backends memcpy the
    // count). Pre-fix: blob holds 4416 B but the call claims 100000.
    CommandQueue queue;
    VertexConstants vs_consts{};
    PixelConstants ps_consts{};
    for (size_t i = 0; i < sizeof(vs_consts); ++i) {
        reinterpret_cast<uint8_t*>(&vs_consts)[i] = static_cast<uint8_t>(i & 0xff);
    }
    for (size_t i = 0; i < sizeof(ps_consts); ++i) {
        reinterpret_cast<uint8_t*>(&ps_consts)[i] = static_cast<uint8_t>((i * 3u) & 0xff);
    }
    DrawCall call;
    call.vs_consts = &vs_consts;
    call.vs_const_bytes = 100000;
    call.ps_consts = &ps_consts;
    call.ps_const_bytes = 100000;
    queue.draw(call);
    queue.end_frame();

    Frame frame;
    CHECK(queue.wait_pop(frame));
    CHECK(frame.commands.size() == 1u);
    const auto* draw = std::get_if<Frame::DrawCmd>(&frame.commands[0]);
    CHECK(draw != nullptr);
    CHECK(draw->vs_consts.size == sizeof(VertexConstants));
    CHECK(draw->ps_consts.size == sizeof(PixelConstants));
    CHECK(draw->call.vs_const_bytes == sizeof(VertexConstants));
    CHECK(draw->call.ps_const_bytes == sizeof(PixelConstants));
    CHECK(std::memcmp(frame.bytes(draw->vs_consts), &vs_consts, sizeof(vs_consts)) == 0);
    CHECK(std::memcmp(frame.bytes(draw->ps_consts), &ps_consts, sizeof(ps_consts)) == 0);

    // Replayed with a backend-like memcpy of the full claimed prefix: ASan
    // trips here pre-fix (heap-buffer-overflow over the 4416 B arena copy).
    MockRenderer replayed;
    replay_frame(replayed, frame);
    CHECK(replayed.log.size() == 1u);
    queue.shutdown();
}

void test_update_buffer_base_in_arena() {
    // F2: replay must hand the backend a base pointer inside the frame arena.
    // Pre-fix it formed `owned - begin`, out of range whenever the blob does
    // not start at arena offset 0 (here: first command, begin = 100).
    CommandQueue queue;
    std::vector<uint8_t> backing(1024);
    for (size_t i = 0; i < backing.size(); ++i) {
        backing[i] = static_cast<uint8_t>((i * 7u) & 0xff);
    }
    constexpr uint32_t kBegin = 100;
    constexpr uint32_t kEnd = 200;
    queue.update_buffer(fake_buffer(0x6000), backing.data(), kBegin, kEnd, BufferWrite::no_overwrite);
    queue.end_frame();

    Frame frame;
    CHECK(queue.wait_pop(frame));
    CHECK(frame.commands.size() == 1u);
    const auto* ub = std::get_if<Frame::UpdateBufferCmd>(&frame.commands[0]);
    CHECK(ub != nullptr);
    // The recorded blob covers contents[0, end) so base + begin stays owned.
    CHECK(ub->bytes.size == kEnd);
    CHECK(std::memcmp(frame.bytes(ub->bytes), backing.data(), kEnd) == 0);

    MockRenderer replayed;
    replay_frame(replayed, frame);
    CHECK(replayed.log.size() == 1u);
    const uint8_t* base = replayed.last_ub_base;
    CHECK(base != nullptr);
    CHECK(base >= frame.arena.data());
    CHECK(base + kEnd <= frame.arena.data() + frame.arena.size());
    CHECK(replayed.last_ub_begin == kBegin);
    CHECK(replayed.last_ub_end == kEnd);
    // Backend-visible slice equals the producer's dirty range.
    CHECK(std::memcmp(base + kBegin, backing.data() + kBegin, kEnd - kBegin) == 0);

    // Equivalence with the direct call (MockRenderer hashes contents+begin).
    MockRenderer direct;
    direct.update_buffer(fake_buffer(0x6000), backing.data(), kBegin, kEnd, BufferWrite::no_overwrite);
    CHECK(direct.log == replayed.log);
    queue.shutdown();
}

} // namespace

int main() {
    test_replay_equivalence_10k();
    test_deep_copy_exact();
    test_spsc_fifo_threads();
    test_backpressure_blocks();
    test_empty_frame_and_shutdown();
    test_vs_ps_const_clamp();
    test_update_buffer_base_in_arena();
    return ma::test::finish("cmd_queue");
}
