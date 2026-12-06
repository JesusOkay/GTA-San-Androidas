#include "jobs/async_texture.hpp"

#include "gfx/bc_decode.hpp"
#include "gfx/formats.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <functional>
#include <vector>

namespace ma::host::jobs {

namespace {

// Below this pixel count the fan-out costs more than it saves (bench in
// tests/jobs/async_texture_test.cpp: 200 x DXT5 512x512).
constexpr uint32_t kMinPixels = 128 * 128;

std::atomic<bool> g_enabled{false};
std::atomic<uint64_t> g_parallel{0};
std::atomic<uint64_t> g_sync{0};
std::atomic<bool> g_pool_live{false};  // set once texture_worker_pool() runs

// Split [0, rows) into unit-aligned chunks and run fn(i0, i1) on workers;
// the caller blocks until all chunks are done. Returns true when work ran
// on workers. With 0 workers (or a single chunk) fn runs inline, so this is
// always safe to call and never slower than a direct call by more than one
// empty submit.
bool parallel_for_rows(JobSystem& js, uint32_t rows, uint32_t unit,
                       const std::function<void(uint32_t, uint32_t)>& fn) {
    const uint32_t units = (rows + unit - 1) / unit;
    const uint32_t n = std::min<uint32_t>(js.worker_count(), units);
    if (n <= 1) {
        fn(0, rows);
        return false;
    }
    std::vector<JobSystem::Job> jobs;
    jobs.reserve(n);
    for (uint32_t i = 0; i < n; ++i) {
        // Ceiling division keeps the tail chunk unit-aligned too: every
        // boundary is a multiple of unit by construction.
        const uint32_t i0 = static_cast<uint32_t>((static_cast<uint64_t>(i) * units / n) * unit);
        const uint32_t i1 =
            static_cast<uint32_t>(std::min((static_cast<uint64_t>(i + 1) * units / n) * unit, uint64_t{rows}));
        jobs.push_back(js.submit([fn, i0, i1] { fn(i0, i1); }));
    }
    for (const auto& j : jobs) {
        j.wait();
    }
    return true;
}

bool want_parallel(JobSystem& js, uint64_t pixels) {
    return g_enabled.load(std::memory_order_relaxed) && pixels >= kMinPixels && js.worker_count() > 0;
}

}  // namespace

JobSystem& texture_worker_pool() {
    static JobSystem pool(read_topology(), JobConfig{});
    g_pool_live.store(true, std::memory_order_relaxed);
    return pool;
}

void set_async_textures_enabled(bool on) { g_enabled.store(on, std::memory_order_relaxed); }

bool async_textures_enabled() { return g_enabled.load(std::memory_order_relaxed); }

uint32_t async_texture_min_pixels() { return kMinPixels; }

void decode_bc_parallel(JobSystem& js, ma::gfx::GpuFormat format, const uint8_t* src, uint32_t src_pitch,
                        uint32_t width, uint32_t height, uint8_t* dst) {
    if (src == nullptr || dst == nullptr || width == 0 || height == 0) {
        return;
    }
    const uint32_t bh = (height + 3) / 4;  // block rows; bands split here
    if (!want_parallel(js, static_cast<uint64_t>(width) * height) || bh < 2) {
        ma::gfx::decode_bc(format, src, src_pitch, width, height, dst);
        async_texture_note(false);
        return;
    }
    const uint32_t dst_pitch = width * 4;
    const bool ran = parallel_for_rows(js, bh, 1, [&](uint32_t b0, uint32_t b1) {
        // shortcut: band starts/ends on block boundaries, so the sub-image
        // decode clips exactly like the full-image one (blocks independent).
        const uint32_t y0 = b0 * 4;
        const uint32_t band_h = std::min(b1 * 4, height) - y0;
        ma::gfx::decode_bc(format, src + static_cast<size_t>(b0) * src_pitch, src_pitch, width, band_h,
                            dst + static_cast<size_t>(y0) * dst_pitch);
    });
    async_texture_note(ran);
}

void convert_parallel(JobSystem& js, uint32_t d3d_format, const uint8_t* src, uint32_t src_pitch, uint32_t width,
                      uint32_t height, uint8_t* dst, uint32_t dst_pitch) {
    if (src == nullptr || dst == nullptr || width == 0 || height == 0) {
        return;
    }
    if (!ma::gfx::needs_conversion(d3d_format) || !want_parallel(js, static_cast<uint64_t>(width) * height)) {
        if (!ma::gfx::needs_conversion(d3d_format)) {
            // Passthrough (a8r8g8b8): exact row copy, always inline; memcpy
            // of even a 1 MiB level is sub-millisecond.
            const uint32_t min_row = width * 4;
            const uint32_t src_row = src_pitch ? src_pitch : min_row;
            const uint32_t copy = std::min(src_row, min_row);
            const uint32_t out_row = dst_pitch ? dst_pitch : min_row;
            for (uint32_t y = 0; y < height; ++y) {
                std::memcpy(dst + static_cast<size_t>(y) * out_row, src + static_cast<size_t>(y) * src_row,
                            copy);
            }
        } else {
            ma::gfx::convert_to_bgra8(d3d_format, src, src_pitch, width, height, dst, dst_pitch);
        }
        async_texture_note(false);
        return;
    }
    const bool ran = parallel_for_rows(js, height, 1, [&](uint32_t y0, uint32_t y1) {
        ma::gfx::convert_to_bgra8(d3d_format, src + static_cast<size_t>(y0) * src_pitch, src_pitch, width,
                                  y1 - y0, dst + static_cast<size_t>(y0) * dst_pitch, dst_pitch);
    });
    async_texture_note(ran);
}

void async_texture_note(bool parallel) {
    const uint64_t total = (parallel ? g_parallel.fetch_add(1) : g_sync.fetch_add(1)) + 1 +
                           (parallel ? g_sync.load() : g_parallel.load());
    // Count-gated like the pool_stats frame gate: one line per 512 levels.
    if (total % 512 == 0) {
        std::fprintf(stderr, "[TEXJOBS] %s\n", async_texture_stats_line().c_str());
    }
}

std::string async_texture_stats_line() {
    // Must not construct the pool just to log: with the feature off no worker
    // thread may ever spawn (byte-identical default behaviour).
    const uint32_t workers = g_pool_live.load(std::memory_order_relaxed)
                                 ? texture_worker_pool().worker_count()
                                 : 0;
    char buf[160];
    std::snprintf(buf, sizeof(buf), "async_textures=%s workers=%u parallel_levels=%llu sync_levels=%llu",
                  async_textures_enabled() ? "on" : "off", workers,
                  static_cast<unsigned long long>(g_parallel.load()),
                  static_cast<unsigned long long>(g_sync.load()));
    return buf;
}

uint64_t async_texture_parallel_levels() { return g_parallel.load(); }
uint64_t async_texture_sync_levels() { return g_sync.load(); }

}  // namespace ma::host::jobs
