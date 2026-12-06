// T4b tests: the parallel upload paths are byte-identical to the synchronous
// ones, through a MockGL that captures exactly the payload bytes each path
// would hand to glTexSubImage2D (w*h*4 RGBA for BC, w*4-pitch BGRA for
// converted, row copy for passthrough). Plus a micro-benchmark (200 DXT5
// 512x512 levels, sync vs parallel) that reports ms without asserting a win.
#include "jobs/async_texture.hpp"
#include "jobs/job_system.hpp"

#include "check.hpp"
#include "gfx/bc_decode.hpp"
#include "gfx/d3d9_defs.hpp"
#include "gfx/formats.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

using ma::host::jobs::JobSystem;
using ma::host::jobs::async_texture_min_pixels;

// Captures the payload bytes an upload path hands to GL, the way
// renderer_gles.cpp upload() passes scratch_.data() to glTexSubImage2D.
struct MockGL {
    uint32_t w = 0;
    uint32_t h = 0;
    std::vector<uint8_t> payload;
    void tex_sub_image(uint32_t w_, uint32_t h_, const uint8_t* data) {
        w = w_;
        h = h_;
        payload.assign(data, data + static_cast<size_t>(w_) * h_ * 4);
    }
};

uint32_t rng_state = 0x9e3779b9;
uint8_t next_byte() {
    rng_state = rng_state * 1664525u + 1013904223u;
    return static_cast<uint8_t>(rng_state >> 24);
}

JobSystem& pool() {
    static ma::host::jobs::CpuTopology topo = [] {
        ma::host::jobs::CpuTopology t;
        t.total_cores = 8;
        t.big_cores = 4;
        return t;
    }();
    static ma::host::jobs::JobConfig cfg = [] {
        ma::host::jobs::JobConfig c;
        c.mode = ma::host::jobs::WorkerMode::Manual;
        c.manual_workers = 4;
        return c;
    }();
    static JobSystem js(topo, cfg);
    return js;
}

void check_bc(uint32_t fmt, uint32_t w, uint32_t h, uint32_t pad) {
    using namespace ma::gfx;
    const FormatInfo fi = format_info(fmt);
    const uint32_t min_pitch = (w + 3) / 4 * fi.bytes;
    const uint32_t pitch = min_pitch + pad;
    const uint32_t rows = (h + 3) / 4;
    std::vector<uint8_t> src(static_cast<size_t>(pitch) * rows);
    for (auto& b : src) {
        b = next_byte();
    }
    // Sync stage: what upload() does today.
    std::vector<uint8_t> sync(static_cast<size_t>(w) * h * 4);
    decode_bc(fi.gpu, src.data(), pitch, w, h, sync.data());
    MockGL gl_sync;
    gl_sync.tex_sub_image(w, h, sync.data());
    // Parallel stage: what upload() does with the flag on.
    std::vector<uint8_t> async(static_cast<size_t>(w) * h * 4);
    ma::host::jobs::decode_bc_parallel(pool(), fi.gpu, src.data(), pitch, w, h, async.data());
    MockGL gl_async;
    gl_async.tex_sub_image(w, h, async.data());
    CHECK(gl_async.w == gl_sync.w && gl_async.h == gl_sync.h);
    CHECK(gl_async.payload == gl_sync.payload);
}

void check_convert(uint32_t fmt, uint32_t w, uint32_t h, uint32_t pad) {
    using namespace ma::gfx;
    const FormatInfo fi = format_info(fmt);
    const uint32_t min_pitch = (w * fi.bytes + 3) & ~3u;
    const uint32_t pitch = min_pitch + pad;
    std::vector<uint8_t> src(static_cast<size_t>(pitch) * h);
    for (auto& b : src) {
        b = next_byte();
    }
    // Sync stage: what upload_level() does today.
    std::vector<uint8_t> sync(static_cast<size_t>(w) * h * 4);
    if (needs_conversion(fmt)) {
        convert_to_bgra8(fmt, src.data(), pitch, w, h, sync.data(), w * 4);
    } else {
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w * 4; ++x) {
                sync[static_cast<size_t>(y) * w * 4 + x] = src[static_cast<size_t>(y) * pitch + x];
            }
        }
    }
    MockGL gl_sync;
    gl_sync.tex_sub_image(w, h, sync.data());
    // Parallel stage: what upload_level() does with the flag on.
    std::vector<uint8_t> async(static_cast<size_t>(w) * h * 4);
    ma::host::jobs::convert_parallel(pool(), fmt, src.data(), pitch, w, h, async.data(), w * 4);
    MockGL gl_async;
    gl_async.tex_sub_image(w, h, async.data());
    CHECK(gl_async.payload == gl_sync.payload);
}

void test_identity() {
    using namespace ma::gfx::d3d;
    ma::host::jobs::set_async_textures_enabled(true);
    const uint32_t bc[] = {fmt::dxt1, fmt::dxt2, fmt::dxt3, fmt::dxt4, fmt::dxt5};
    const uint32_t sizes[][2] = {{4, 4}, {8, 8}, {7, 5}, {13, 9}, {64, 32}, {1, 1},
                                 {2, 2}, {2, 1}, {1, 2}, {5, 3},  {16, 16}};
    for (uint32_t f : bc) {
        for (const auto& s : sizes) {
            check_bc(f, s[0], s[1], 0);
        }
    }
    check_bc(fmt::dxt1, 8, 8, 16);  // padded BC pitch
    check_bc(fmt::dxt5, 7, 5, 16);
    check_bc(fmt::dxt3, 512, 512, 0);  // game-size level
    const uint32_t plain[] = {fmt::a8r8g8b8, fmt::x8r8g8b8, fmt::r8g8b8, fmt::r5g6b5,
                              fmt::x1r5g5b5, fmt::a1r5g5b5, fmt::a4r4g4b4, fmt::a8l8};
    for (uint32_t f : plain) {
        for (const auto& s : sizes) {
            check_convert(f, s[0], s[1], 0);
            check_convert(f, s[0], s[1], 8);  // padded pitch
        }
    }
    check_convert(fmt::x8r8g8b8, 512, 512, 0);
    ma::host::jobs::set_async_textures_enabled(false);
}

void test_threshold_routing() {
    using namespace ma::gfx;
    ma::host::jobs::set_async_textures_enabled(true);
    const uint64_t before_par = ma::host::jobs::async_texture_parallel_levels();
    const uint64_t before_sync = ma::host::jobs::async_texture_sync_levels();
    // Tiny level: must run inline (sync counter), never on workers.
    std::vector<uint8_t> src(8 * 8 * 4, 0xab);
    std::vector<uint8_t> dst(8 * 8 * 4, 0);
    ma::host::jobs::decode_bc_parallel(pool(), GpuFormat::bc3, src.data(), 8 * 4, 8, 8, dst.data());
    CHECK(ma::host::jobs::async_texture_sync_levels() == before_sync + 1);
    CHECK(ma::host::jobs::async_texture_parallel_levels() == before_par);
    // Large level: must fan out (parallel counter).
    const uint32_t w = 512;
    const uint32_t h = 512;
    std::vector<uint8_t> big_src(static_cast<size_t>(w / 4) * (h / 4) * 16, 0x12);
    std::vector<uint8_t> big_dst(static_cast<size_t>(w) * h * 4, 0);
    ma::host::jobs::decode_bc_parallel(pool(), GpuFormat::bc3, big_src.data(), w / 4 * 16, w, h,
                                       big_dst.data());
    CHECK(ma::host::jobs::async_texture_parallel_levels() == before_par + 1);
    // Flag off: large level runs sync again.
    ma::host::jobs::set_async_textures_enabled(false);
    ma::host::jobs::decode_bc_parallel(pool(), GpuFormat::bc3, big_src.data(), w / 4 * 16, w, h,
                                       big_dst.data());
    CHECK(ma::host::jobs::async_texture_sync_levels() == before_sync + 2);
    CHECK(async_texture_min_pixels() == 128 * 128);
}

template <typename Fn>
double time_ms(Fn&& fn) {
    const auto t0 = std::chrono::steady_clock::now();
    fn();
    const auto t1 = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

// 200 DXT5 512x512 levels, sync vs parallel. Identity is asserted per level;
// the ms numbers are reported for the T4b verdict (no speedup asserted: CI
// machines vary, and 0-worker configs run inline by design).
void bench_dxt5_512() {
    using namespace ma::gfx;
    ma::host::jobs::set_async_textures_enabled(true);
    constexpr int kLevels = 200;
    constexpr uint32_t w = 512;
    constexpr uint32_t h = 512;
    constexpr uint32_t pitch = w / 4 * 16;
    std::vector<uint8_t> src(static_cast<size_t>(pitch) * (h / 4));
    for (auto& b : src) {
        b = next_byte();
    }
    std::vector<uint8_t> sync(static_cast<size_t>(w) * h * 4);
    std::vector<uint8_t> async(static_cast<size_t>(w) * h * 4);
    const double sync_ms = time_ms([&] {
        for (int i = 0; i < kLevels; ++i) {
            decode_bc(GpuFormat::bc3, src.data(), pitch, w, h, sync.data());
        }
    });
    const double par_ms = time_ms([&] {
        for (int i = 0; i < kLevels; ++i) {
            ma::host::jobs::decode_bc_parallel(pool(), GpuFormat::bc3, src.data(), pitch, w, h,
                                               async.data());
        }
    });
    CHECK(async == sync);
    std::printf("[BENCH] dxt5-512x512 x%d sync=%.1fms parallel=%.1fms speedup=%.2fx (workers=%u)\n", kLevels,
                sync_ms, par_ms, sync_ms / par_ms, pool().worker_count());
    ma::host::jobs::set_async_textures_enabled(false);
}

// Same for the d3d9 upload_level stage (x8r8g8b8 -> BGRA).
void bench_convert_512() {
    using namespace ma::gfx;
    using namespace ma::gfx::d3d;
    ma::host::jobs::set_async_textures_enabled(true);
    constexpr int kLevels = 200;
    constexpr uint32_t w = 512;
    constexpr uint32_t h = 512;
    constexpr uint32_t pitch = w * 4;
    std::vector<uint8_t> src(static_cast<size_t>(pitch) * h);
    for (auto& b : src) {
        b = next_byte();
    }
    std::vector<uint8_t> sync(static_cast<size_t>(w) * h * 4);
    std::vector<uint8_t> async(static_cast<size_t>(w) * h * 4);
    const double sync_ms = time_ms([&] {
        for (int i = 0; i < kLevels; ++i) {
            convert_to_bgra8(fmt::x8r8g8b8, src.data(), pitch, w, h, sync.data(), w * 4);
        }
    });
    const double par_ms = time_ms([&] {
        for (int i = 0; i < kLevels; ++i) {
            ma::host::jobs::convert_parallel(pool(), fmt::x8r8g8b8, src.data(), pitch, w, h, async.data(),
                                             w * 4);
        }
    });
    CHECK(async == sync);
    std::printf("[BENCH] x8r8g8b8-512x512 x%d sync=%.1fms parallel=%.1fms speedup=%.2fx (workers=%u)\n",
                kLevels, sync_ms, par_ms, sync_ms / par_ms, pool().worker_count());
    ma::host::jobs::set_async_textures_enabled(false);
}

}  // namespace

int main() {
    test_identity();
    test_threshold_routing();
    bench_dxt5_512();
    bench_convert_512();
    return ma::test::finish("test_async_texture");
}
