// texture_jobs tests: async conversion is byte-identical to the synchronous
// path (d3d9.cpp upload_level CPU stage + renderer_gles.cpp upload BC stage)
// for BC1/2/3 incl. odd sizes and 1x1/2x2 levels, plus converted and
// pass-through formats. The reference below re-implements the sync branch
// logic inline from the public gfx API; the library must match it exactly.
#include "jobs/job_system.hpp"
#include "jobs/texture_jobs.hpp"

#include "check.hpp"
#include "gfx/bc_decode.hpp"
#include "gfx/d3d9_defs.hpp"
#include "gfx/formats.hpp"

#include <cstdint>
#include <vector>

namespace {

using ma::host::jobs::JobSystem;
using ma::host::jobs::LevelInput;
using ma::host::jobs::LevelOutput;
using ma::host::jobs::convert_level_sync;
using ma::host::jobs::submit_texture_level;

uint32_t rng_state = 0x12345678;
uint8_t next_byte() {
    rng_state = rng_state * 1664525u + 1013904223u;
    return static_cast<uint8_t>(rng_state >> 24);
}

// Inline replica of the synchronous branch logic (upload_level + gles upload).
LevelOutput ref_convert(uint32_t fmt, const uint8_t* src, uint32_t pitch, uint32_t w, uint32_t h) {
    using namespace ma::gfx;
    LevelOutput out;
    const FormatInfo fi = format_info(fmt);
    if (fi.compressed) {
        out.dst_pitch = w * 4;
        out.bytes.resize(static_cast<size_t>(out.dst_pitch) * h);
        decode_bc(fi.gpu, src, pitch, w, h, out.bytes.data());
    } else if (needs_conversion(fmt)) {
        out.dst_pitch = w * 4;
        out.bytes.resize(static_cast<size_t>(out.dst_pitch) * h);
        convert_to_bgra8(fmt, src, pitch, w, h, out.bytes.data(), out.dst_pitch);
    } else {
        out.dst_pitch = pitch;
        out.bytes.resize(static_cast<size_t>(pitch) * h);
        for (uint32_t y = 0; y < h; ++y) {
            const uint8_t* s = src + static_cast<size_t>(y) * pitch;
            uint8_t* d = out.bytes.data() + static_cast<size_t>(y) * pitch;
            for (uint32_t x = 0; x < w * 4; ++x) {
                d[x] = s[x];
            }
        }
    }
    return out;
}

struct Case {
    uint32_t fmt;
    uint32_t w;
    uint32_t h;
    uint32_t pad;  // extra pitch bytes beyond the minimum
};

void run_case(JobSystem& js, const Case& c) {
    using namespace ma::gfx;
    using namespace ma::gfx::d3d;
    const FormatInfo fi = format_info(c.fmt);
    uint32_t block_bytes = 0;
    uint32_t min_pitch = 0;
    if (fi.compressed) {
        block_bytes = fi.bytes;
        min_pitch = (c.w + 3) / 4 * block_bytes;
    } else {
        min_pitch = (c.w * fi.bytes + 3) & ~3u;
    }
    const uint32_t pitch = min_pitch + c.pad;
    const uint32_t rows = fi.compressed ? (c.h + 3) / 4 : c.h;
    std::vector<uint8_t> src(static_cast<size_t>(pitch) * rows);
    for (auto& b : src) {
        b = next_byte();
    }
    const LevelInput in{c.fmt, src.data(), pitch, c.w, c.h};
    const LevelOutput ref = ref_convert(c.fmt, src.data(), pitch, c.w, c.h);
    const LevelOutput sync = convert_level_sync(in);
    CHECK(sync.dst_pitch == ref.dst_pitch && sync.bytes == ref.bytes);
    LevelOutput async;
    auto job = submit_texture_level(js, in, async);
    job.wait();
    CHECK(async.dst_pitch == ref.dst_pitch && async.bytes == ref.bytes);
}

void test_all() {
    ma::host::jobs::JobConfig cfg;
    cfg.mode = ma::host::jobs::WorkerMode::Manual;
    cfg.manual_workers = 2;
    ma::host::jobs::CpuTopology t;
    t.total_cores = 8;
    t.big_cores = 4;
    JobSystem js(t, cfg);
    using namespace ma::gfx::d3d;
    const uint32_t bc[] = {fmt::dxt1, fmt::dxt2, fmt::dxt3, fmt::dxt4, fmt::dxt5};
    const uint32_t sizes[][2] = {{4, 4}, {8, 8}, {7, 5}, {13, 9}, {64, 32}, {1, 1},
                                 {2, 2}, {2, 1}, {1, 2}, {5, 3},  {16, 16}};
    for (uint32_t f : bc) {
        for (const auto& s : sizes) {
            run_case(js, {f, s[0], s[1], 0});
        }
    }
    run_case(js, {fmt::dxt1, 8, 8, 16});  // padded BC pitch
    run_case(js, {fmt::dxt5, 7, 5, 16});
    const uint32_t plain[] = {fmt::a8r8g8b8, fmt::x8r8g8b8, fmt::a8b8g8r8, fmt::x8b8g8r8, fmt::r8g8b8,
                              fmt::r5g6b5,  fmt::x1r5g5b5,  fmt::a1r5g5b5, fmt::a4r4g4b4, fmt::a8,
                              fmt::l8,      fmt::a8l8};
    const uint32_t small[][2] = {{7, 5}, {1, 1}, {2, 2}, {13, 9}, {64, 32}};
    for (uint32_t f : plain) {
        for (const auto& s : small) {
            run_case(js, {f, s[0], s[1], 0});
            run_case(js, {f, s[0], s[1], 8});  // padded pitch
        }
    }
}

void test_empty() {
    const LevelOutput o = convert_level_sync(LevelInput{});
    CHECK(o.bytes.empty() && o.dst_pitch == 0);
}

}  // namespace

int main() {
    test_all();
    test_empty();
    return ma::test::finish("test_texture_jobs");
}
