// T5: render thread behind threading.render_thread (docs/modern/08-threading.md).
//
// A mock Renderer stands in for the GLES backend: the worker replays into it
// while the game thread records through the proxy. Checks:
// - on_vs_off_identity: a realistic frame script (set_targets, clear, staged
//   + resident draws, UP draws, stretch, uploads incl. BC payload size,
//   update_buffer incl. discard, light pools, present) produces the identical
//   mock log direct vs proxied, and present_image matches too.
// - read_back_mid_frame: read_back issued mid-frame sees prior draws first
//   (worker order) and returns the mock's pixels.
// - destroy_after_queued_draws: retire keyed by queue frame destroys only
//   after the referencing draws replayed.
// - upload_payload_size: the proxy passes pitch*rows (block rows for BC);
//   the mock reads exactly that many bytes, so a short copy trips ASan.
// - set_layer ordering: set_layer lands between the draws on the worker.
// - vulkan_refused: MA_RENDERER=vulkan yields nullptr (unthreaded fallback).

#include "check.hpp"

#include "gfx/render_thread.hpp"
#include "gfx/retire.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace ma::gfx;

// The proxy's PresentOptions constructor references create_platform(), which
// is only defined by a platform backend (GLES/Metal/Vulkan). This test drives
// the worker with a mock via create_threaded_proxy_for_test(), so a stub is
// enough to link the unused constructor.
namespace ma::gfx {
std::unique_ptr<Renderer> Renderer::create_platform(const PresentOptions&) { return nullptr; }
}  // namespace ma::gfx

namespace {

uint64_t fnv(const void* data, size_t size, uint64_t hash = 1469598103934665603ull) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

uint64_t hash_draw(const DrawCall& c) {
    uint64_t h = 1469598103934665603ull;
    for (size_t s = 0; s < kMaxStreams; ++s) {
        h = fnv(&c.streams[s].buffer, sizeof(c.streams[s].buffer), h);
        h = fnv(&c.streams[s].offset, sizeof(c.streams[s].offset), h);
        h = fnv(&c.streams[s].size, sizeof(c.streams[s].size), h);
        if (c.streams[s].data != nullptr && c.streams[s].buffer == nullptr) {
            h = fnv(c.streams[s].data, c.streams[s].size, h);
        }
    }
    h = fnv(&c.index_buffer, sizeof(c.index_buffer), h);
    if (c.indices != nullptr && c.index_buffer == nullptr) {
        h = fnv(c.indices, size_t(c.index_count) * (c.index32 ? 4 : 2), h);
    }
    h = fnv(&c.index_count, sizeof(c.index_count), h);
    h = fnv(&c.vs_const_bytes, sizeof(c.vs_const_bytes), h);
    if (c.vs_consts != nullptr) {
        h = fnv(c.vs_consts, c.vs_const_bytes, h);
    }
    h = fnv(&c.ps_const_bytes, sizeof(c.ps_const_bytes), h);
    if (c.ps_consts != nullptr) {
        h = fnv(c.ps_consts, c.ps_const_bytes, h);
    }
    return h;
}

GpuTexture* fake_texture(uintptr_t id) { return reinterpret_cast<GpuTexture*>(id); }
GpuBuffer* fake_buffer(uintptr_t id) { return reinterpret_cast<GpuBuffer*>(id); }

using Log = std::vector<std::pair<std::string, uint64_t>>;

struct MockRenderer : Renderer {
    // The threaded proxy destroys the worker-side renderer at teardown, so the
    // inspection state must live in the test frame, not inside the mock.
    MockRenderer(Log& log, size_t& bytes) : log(log), last_upload_bytes(bytes) {}
    Log& log;
    size_t& last_upload_bytes;
    TextureInfo info_{}; // texture_info() answer for every handle

    void set_layer(void*) override { log.emplace_back("set_layer", 0); }
    GpuTexture* create_texture(const TextureInfo& info) override {
        info_ = info;
        GpuTexture* t = fake_texture(++next_);
        infos_[t] = info;
        log.emplace_back("create_texture", fnv(&info.width, sizeof(info.width)));
        return t;
    }
    void destroy_texture(GpuTexture* t) override { log.emplace_back("destroy_texture", fnv(&t, sizeof(t))); }
    const TextureInfo& texture_info(const GpuTexture* t) const override {
        auto it = infos_.find(const_cast<GpuTexture*>(t));
        return it != infos_.end() ? it->second : info_;
    }
    void upload(GpuTexture* t, uint32_t face, uint32_t level, const void* data, uint32_t pitch) override {
        // Reads the full level payload the backend would read: w*h*4 for
        // bgra8, pitch*block-rows for BC. A short proxy copy trips ASan here.
        (void)face;
        const TextureInfo& info = texture_info(t);
        uint32_t w = std::max<uint32_t>(1, info.width >> level);
        uint32_t h = std::max<uint32_t>(1, info.height >> level);
        bool bc = info.format == GpuFormat::bc1 || info.format == GpuFormat::bc2 || info.format == GpuFormat::bc3;
        uint32_t rows = bc ? std::max<uint32_t>(1, (h + 3) / 4) : h;
        (void)w;
        uint64_t hsh = fnv(&pitch, sizeof(pitch));
        hsh = fnv(data, size_t(pitch) * rows, hsh);
        log.emplace_back("upload", hsh);
        last_upload_bytes = size_t(pitch) * rows;
    }
    GpuBuffer* create_buffer(uint32_t size) override {
        GpuBuffer* b = fake_buffer(++next_);
        buffer_sizes_[b] = size;
        log.emplace_back("create_buffer", fnv(&size, sizeof(size)));
        return b;
    }
    void destroy_buffer(GpuBuffer* b) override { log.emplace_back("destroy_buffer", fnv(&b, sizeof(b))); }
    void update_buffer(GpuBuffer* b, const uint8_t* contents, uint32_t begin, uint32_t end,
                       BufferWrite write) override {
        // Emulate the real backends: a discard re-reads b->size bytes from
        // the base (GLES glBufferSubData(0, size), Vulkan/Metal memcpy) and
        // ignores begin/end. A short arena copy trips ASan here, exactly as
        // on device.
        uint64_t hsh = 1469598103934665603ull;
        if (write == BufferWrite::discard) {
            auto it = buffer_sizes_.find(b);
            uint32_t size = it != buffer_sizes_.end() ? it->second : end;
            hsh = fnv(contents, size, hsh);
        } else {
            hsh = fnv(&begin, sizeof(begin), hsh);
            hsh = fnv(&end, sizeof(end), hsh);
            if (end > begin) {
                hsh = fnv(contents + begin, end - begin, hsh);
            }
        }
        log.emplace_back("update_buffer", hsh);
    }
    BufferStats buffer_stats() const override { return {}; }
    void set_targets(RenderTarget color, GpuTexture* depth) override {
        log.emplace_back("set_targets", fnv(&color.texture, sizeof(color.texture)));
        (void)depth;
    }
    void clear(uint32_t flags, std::span<const Rect> rects, const Viewport& viewport, uint32_t color, float z,
               uint32_t stencil) override {
        uint64_t hsh = fnv(&flags, sizeof(flags));
        hsh = fnv(&color, sizeof(color), hsh);
        if (!rects.empty()) {
            hsh = fnv(rects.data(), rects.size() * sizeof(Rect), hsh);
        }
        (void)viewport;
        (void)z;
        (void)stencil;
        log.emplace_back("clear", hsh);
    }
    void draw(const DrawCall& call) override { log.emplace_back("draw", hash_draw(call)); }
    bool draw_light_pools(const LightPoolPass& pass) override {
        log.emplace_back("draw_light_pools", fnv(pass.fog, sizeof(pass.fog)));
        return true;
    }
    void stretch(RenderTarget, const Rect&, RenderTarget, const Rect&, bool linear) override {
        log.emplace_back("stretch", linear ? 1 : 0);
    }
    void generate_mipmaps(GpuTexture* t) override { log.emplace_back("gen_mips", fnv(&t, sizeof(t))); }
    bool read_back(RenderTarget, void* out, uint32_t pitch) override {
        // Canned 4x4 BGRA checkerboard; pitch-sized rows.
        for (uint32_t y = 0; y < 4; ++y) {
            auto* row = static_cast<uint8_t*>(out) + size_t(y) * pitch;
            for (uint32_t x = 0; x < 4; ++x) {
                row[4 * x] = static_cast<uint8_t>((x + y) & 1 ? 0xff : 0);
                row[4 * x + 1] = 0x80;
                row[4 * x + 2] = 0x40;
                row[4 * x + 3] = 0xff;
            }
        }
        log.emplace_back("read_back", fnv(&pitch, sizeof(pitch)));
        return true;
    }
    bool upscale(GpuTexture*, GpuTexture*, UpscaleFilter, float, bool) override {
        log.emplace_back("upscale", 0);
        return true;
    }
    void present(GpuTexture* bb) override { log.emplace_back("present", fnv(&bb, sizeof(bb))); }
    void present_image(const uint8_t* bgra, uint32_t w, uint32_t h, uint32_t pitch) override {
        log.emplace_back("present_image", fnv(bgra, size_t(pitch) * h));
        (void)w;
    }
    uint64_t frame() const override { return 0; }
    uint64_t image_frame() const override { return 0; }

    uintptr_t next_ = 0x1000;
    mutable std::unordered_map<GpuTexture*, TextureInfo> infos_;
    std::unordered_map<GpuBuffer*, uint32_t> buffer_sizes_;
};

DrawCall make_draw(uint32_t seed, std::vector<uint8_t>& verts, VertexConstants& vs) {
    for (size_t i = 0; i < verts.size(); ++i) {
        verts[i] = static_cast<uint8_t>((seed + i * 31u) & 0xff);
    }
    DrawCall call;
    call.streams[0] = StreamData{verts.data(), static_cast<uint32_t>(verts.size())};
    call.primitive = 4;
    call.vertex_count = static_cast<uint32_t>(verts.size() / 32);
    call.viewport = Viewport{0, 0, 1280, 720, 0, 1};
    call.vs_consts = &vs;
    call.vs_const_bytes = 3 * 16;
    return call;
}

// The same script against a direct renderer and through the proxy.
void run_script(Renderer& r, std::vector<uint8_t>& verts, VertexConstants& vs, GpuTexture* tex, GpuBuffer* buf) {
    r.set_targets(RenderTarget{tex, 0, 0}, nullptr);
    Rect rects[2] = {{0, 0, 640, 360}, {10, 20, 30, 40}};
    r.clear(1, std::span<const Rect>(rects, 2), Viewport{0, 0, 1280, 720, 0, 1}, 0xff112233u, 1.0f, 0);
    for (uint32_t i = 0; i < 4; ++i) {
        DrawCall call = make_draw(100 + i, verts, vs);
        call.textures[0] = tex;
        r.draw(call);
    }
    {
        DrawCall gpu;
        gpu.streams[0] = StreamData{nullptr, 0, buf, 64};
        gpu.primitive = 4;
        gpu.vertex_count = 6;
        r.draw(gpu);
    }
    {
        DrawCall up;
        static uint8_t idx[6] = {0, 1, 2, 2, 1, 3};
        up.indices = idx;
        up.index_count = 3;
        up.streams[0] = StreamData{verts.data(), 96};
        up.primitive = 4;
        up.vertex_count = 4;
        r.draw(up);
    }
    std::vector<uint8_t> pixels(64 * 64 * 4, 0x7f);
    r.upload(tex, 0, 0, pixels.data(), 64 * 4);
    r.generate_mipmaps(tex);
    std::vector<uint8_t> backing(1024, 0x11);
    r.update_buffer(buf, backing.data(), 0, 512, BufferWrite::keep);
    r.update_buffer(buf, backing.data(), 100, 200, BufferWrite::discard);
    RenderTarget src{tex, 0, 0};
    RenderTarget dst{fake_texture(0x9999), 0, 0};
    r.stretch(src, Rect{0, 0, 64, 64}, dst, Rect{0, 0, 128, 128}, true);
    LightPoolPass pass;
    pass.fog[0] = 1.0f;
    r.draw_light_pools(pass);
    r.present(tex);
}

void test_on_vs_off_identity() {
    // Direct: one mock. Threaded: a second mock behind the proxy. Both mocks
    // hand out identical fake handles in identical order, so the hashed logs
    // must compare exactly equal.
    Log direct_log;
    size_t direct_bytes = 0;
    Log worker_log;
    size_t worker_bytes = 0;
    MockRenderer direct(direct_log, direct_bytes);
    direct.info_ = TextureInfo{.width = 64, .height = 64, .levels = 1, .format = GpuFormat::bgra8};
    GpuTexture* dtex = direct.create_texture(direct.info_);
    GpuBuffer* dbuf = direct.create_buffer(1024);
    direct_log.clear();

    auto mock = std::make_unique<MockRenderer>(worker_log, worker_bytes);
    mock->info_ = TextureInfo{.width = 64, .height = 64, .levels = 1, .format = GpuFormat::bgra8};
    RetireList retire;
    retire.set_deferred(true);
    std::unique_ptr<Renderer> proxy = create_threaded_proxy_for_test(std::move(mock), &retire);
    CHECK(proxy != nullptr);
    GpuTexture* ptex = proxy->create_texture(TextureInfo{.width = 64, .height = 64, .levels = 1});
    GpuBuffer* pbuf = proxy->create_buffer(1024);
    worker_log.clear();

    std::vector<uint8_t> verts(256);
    VertexConstants vs{};
    run_script(direct, verts, vs, dtex, dbuf);
    {
        std::vector<uint8_t> img(32 * 4 * 4, 0x33);
        direct.present_image(img.data(), 32, 4, 32 * 4);
    }
    run_script(*proxy, verts, vs, ptex, pbuf);
    {
        std::vector<uint8_t> img(32 * 4 * 4, 0x33);
        proxy->present_image(img.data(), 32, 4, 32 * 4);
    }
    // Poison producer scratch after recording: replayed bytes must be
    // unaffected (the queue owns them).
    std::memset(verts.data(), 0xA5, verts.size());
    proxy.reset();              // flush, join, destroy worker-side
    CHECK(direct_log.size() == worker_log.size());
    CHECK(!direct_log.empty());
    for (size_t i = 0; i < direct_log.size() && i < worker_log.size(); ++i) {
        if (direct_log[i] != worker_log[i]) {
            CHECK(false);
            break;
        }
    }
    CHECK(render_thread_stats().frames_replayed == 0u); // proxy gone: no stats
}

void test_read_back_mid_frame() {
    Log worker_log;
    size_t worker_bytes = 0;
    auto mock = std::make_unique<MockRenderer>(worker_log, worker_bytes);
    RetireList retire;
    retire.set_deferred(true);
    std::unique_ptr<Renderer> proxy = create_threaded_proxy_for_test(std::move(mock), &retire);
    CHECK(proxy != nullptr);

    std::vector<uint8_t> verts(128, 0x5a);
    VertexConstants vs{};
    proxy->set_targets(RenderTarget{fake_texture(0x42), 0, 0}, nullptr);
    DrawCall call = make_draw(7, verts, vs);
    proxy->draw(call);
    uint8_t pixels[4 * 64] = {};
    bool ok = proxy->read_back(RenderTarget{fake_texture(0x42), 0, 0}, pixels, 64);
    CHECK(ok);
    // Mock's checkerboard: (x+y)&1 ? 0xff : 0 in R, G=0x80, B=0x40, A=0xff.
    CHECK(pixels[0] == 0 && pixels[1] == 0x80 && pixels[2] == 0x40 && pixels[3] == 0xff);
    CHECK(pixels[4] == 0xff && pixels[7] == 0xff);
    // Order on the worker: set_targets, draw, then read_back.
    proxy.reset();
    CHECK(worker_log.size() == 3u);
    if (worker_log.size() == 3u) {
        CHECK(worker_log[0].first == "set_targets");
        CHECK(worker_log[1].first == "draw");
        CHECK(worker_log[2].first == "read_back");
    }
}

void test_destroy_after_queued_draws() {
    Log worker_log;
    size_t worker_bytes = 0;
    // Mirrors d3d9's retire helpers: key by queue frame, capture the real
    // renderer, collect on the worker after each replayed frame.
    auto mock = std::make_unique<MockRenderer>(worker_log, worker_bytes);
    RetireList retire;
    retire.set_deferred(true);
    std::unique_ptr<Renderer> proxy = create_threaded_proxy_for_test(std::move(mock), &retire);
    CHECK(proxy != nullptr);
    Renderer* real = render_thread_consumer();
    CHECK(real != nullptr);

    std::vector<uint8_t> verts(128, 0x11);
    VertexConstants vs{};
    DrawCall a = make_draw(1, verts, vs);
    a.textures[0] = fake_texture(0x7777);
    DrawCall b = make_draw(2, verts, vs);
    b.textures[0] = fake_texture(0x7777);
    proxy->draw(a);
    proxy->draw(b);
    retire.retire_texture(fake_texture(0x7777), render_thread_queue_frame(),
                          [real](GpuTexture* t) { real->destroy_texture(t); });
    CHECK(retire.pending() == 1u);
    proxy->present(fake_texture(0x1));
    proxy.reset(); // drains: replay draws, collect, destroy, teardown

    // Worker order: two draws, then destroy_texture (present may sit anywhere
    // after the draws; destroy must come after both draws).
    size_t draws = 0;
    size_t destroy_at = 0;
    for (size_t i = 0; i < worker_log.size(); ++i) {
        if (worker_log[i].first == "draw") {
            ++draws;
        }
        if (worker_log[i].first == "destroy_texture") {
            destroy_at = i;
        }
    }
    CHECK(draws == 2u);
    CHECK(destroy_at >= 2u);
    CHECK(retire.pending() == 0u);
}

void test_upload_payload_size_bc() {
    Log worker_log;
    size_t worker_bytes = 0;
    auto mock = std::make_unique<MockRenderer>(worker_log, worker_bytes);
    RetireList retire;
    retire.set_deferred(true);
    std::unique_ptr<Renderer> proxy = create_threaded_proxy_for_test(std::move(mock), &retire);
    CHECK(proxy != nullptr);

    // 8x8 BC1: pitch 16 (2 blocks x 8 B), 2 block rows => 32 bytes.
    TextureInfo info{.width = 8, .height = 8, .levels = 1, .format = GpuFormat::bc1};
    GpuTexture* tex = proxy->create_texture(info);
    std::vector<uint8_t> payload(32, 0xAB);
    proxy->upload(tex, 0, 0, payload.data(), 16);
    proxy->present(tex);
    proxy.reset();
    CHECK(worker_bytes == 32u);
}

void test_set_layer_ordering() {
    Log worker_log;
    size_t worker_bytes = 0;
    auto mock = std::make_unique<MockRenderer>(worker_log, worker_bytes);
    RetireList retire;
    retire.set_deferred(true);
    std::unique_ptr<Renderer> proxy = create_threaded_proxy_for_test(std::move(mock), &retire);
    CHECK(proxy != nullptr);
    std::vector<uint8_t> verts(64, 0x1);
    VertexConstants vs{};
    proxy->draw(make_draw(1, verts, vs));
    proxy->set_layer(nullptr); // surface change / fold sync point
    proxy->draw(make_draw(2, verts, vs));
    proxy->present(fake_texture(0x5));
    proxy.reset();
    CHECK(worker_log.size() == 4u);
    if (worker_log.size() == 4u) {
        CHECK(worker_log[0].first == "draw");
        CHECK(worker_log[1].first == "set_layer");
        CHECK(worker_log[2].first == "draw");
        CHECK(worker_log[3].first == "present");
    }
}

void test_partial_discard_widens() {
    // Finding 1: a partial DISCARD range (mid-buffer DISCARD lock, merged
    // dirty ranges) must replay the full buffer. Pre-fix the arena copy is
    // short and the mock's full-size re-read trips ASan.
    Log worker_log;
    size_t worker_bytes = 0;
    auto mock = std::make_unique<MockRenderer>(worker_log, worker_bytes);
    RetireList retire;
    retire.set_deferred(true);
    std::unique_ptr<Renderer> proxy = create_threaded_proxy_for_test(std::move(mock), &retire);
    CHECK(proxy != nullptr);
    GpuBuffer* buf = proxy->create_buffer(1024);
    std::vector<uint8_t> backing(1024, 0x2b);
    proxy->update_buffer(buf, backing.data(), 512, 768, BufferWrite::discard);
    proxy->present(fake_texture(0x1));
    proxy.reset();
    // One update_buffer replayed, reading the full 1024 B.
    size_t updates = 0;
    for (const auto& e : worker_log) {
        updates += e.first == "update_buffer" ? 1 : 0;
    }
    CHECK(updates == 1u);
}

void test_mip_level_upload_size() {
    // Level-1 upload of an 8x8 texture covers 4x4 rows.
    Log worker_log;
    size_t worker_bytes = 0;
    auto mock = std::make_unique<MockRenderer>(worker_log, worker_bytes);
    RetireList retire;
    retire.set_deferred(true);
    std::unique_ptr<Renderer> proxy = create_threaded_proxy_for_test(std::move(mock), &retire);
    CHECK(proxy != nullptr);
    TextureInfo info{.width = 8, .height = 8, .levels = 3, .format = GpuFormat::bgra8};
    GpuTexture* tex = proxy->create_texture(info);
    std::vector<uint8_t> payload(4 * 4 * 4, 0xCD);
    proxy->upload(tex, 0, 1, payload.data(), 4 * 4);
    proxy->present(tex);
    proxy.reset();
    CHECK(worker_bytes == 4u * 4u * 4u);
}

void test_retire_across_full_queue() {
    // Finding 5: retire keying under backpressure (2 frames in flight).
    // Publish 3 frames without sync, retire a texture used in frame 1
    // mid-stream; destroy must land after frame 1's replay.
    Log worker_log;
    size_t worker_bytes = 0;
    auto mock = std::make_unique<MockRenderer>(worker_log, worker_bytes);
    RetireList retire;
    retire.set_deferred(true);
    std::unique_ptr<Renderer> proxy = create_threaded_proxy_for_test(std::move(mock), &retire);
    CHECK(proxy != nullptr);
    Renderer* real = render_thread_consumer();
    CHECK(real != nullptr);

    std::vector<uint8_t> verts(64, 0x3);
    VertexConstants vs{};
    GpuTexture* tex = fake_texture(0x4242);
    for (int f = 0; f < 3; ++f) {
        DrawCall call = make_draw(uint32_t(10 + f), verts, vs);
        call.textures[0] = tex;
        proxy->draw(call);
        proxy->present(fake_texture(uintptr_t(0x100 + f)));
        if (f == 1) {
            retire.retire_texture(tex, render_thread_queue_frame(),
                                  [real](GpuTexture* t) { real->destroy_texture(t); });
        }
    }
    proxy.reset();

    // Order: draw,present,draw,present,draw,present with the destroy after
    // the first draw (collect runs after every replayed frame).
    size_t first_draw = 0;
    size_t destroy_at = 0;
    size_t draws = 0;
    for (size_t i = 0; i < worker_log.size(); ++i) {
        if (worker_log[i].first == "draw") {
            if (draws == 0) {
                first_draw = i;
            }
            ++draws;
        }
        if (worker_log[i].first == "destroy_texture") {
            destroy_at = i;
        }
    }
    CHECK(draws == 3u);
    CHECK(destroy_at > first_draw);
    CHECK(retire.pending() == 0u);
}

void test_vulkan_refused() {
    ::setenv("MA_RENDERER", "vulkan", 1);
    RetireList retire;
    std::unique_ptr<Renderer> proxy = create_threaded_renderer(PresentOptions{}, &retire);
    CHECK(proxy == nullptr);
    ::unsetenv("MA_RENDERER");
}

} // namespace

int main() {
    test_on_vs_off_identity();
    test_read_back_mid_frame();
    test_destroy_after_queued_draws();
    test_upload_payload_size_bc();
    test_partial_discard_widens();
    test_mip_level_upload_size();
    test_retire_across_full_queue();
    test_set_layer_ordering();
    test_vulkan_refused();
    return ma::test::finish("render_thread");
}
