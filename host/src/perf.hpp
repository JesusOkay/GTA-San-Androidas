#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ma::host::perf {

struct FrameStats {
    size_t frames = 0;
    double mean_ms = 0;
    double p50_ms = 0;
    double p95_ms = 0;
    double p99_ms = 0;
    double max_ms = 0;
    size_t over_20ms = 0;
    size_t over_33ms = 0;
};

FrameStats summarize(std::span<const float> frame_ms);
std::string format_stats(const FrameStats& stats);
void frame_presented();
void finish();

// --- Benchmark extension (additive; legacy --frame-times path unchanged) ---

struct BenchSectionStats {
    size_t frames = 0;
    double mean_ms = 0;
    double avg_fps = 0;
    double cpu_mean_ms = 0;
    double p50_ms = 0;
    double p95_ms = 0;
    double p99_ms = 0;
    double max_ms = 0;
    double low1_fps = 0;  // 1000 / p99
    double low01_fps = 0; // 1000 / p99.9
    size_t stutters = 0;  // ms > 2*median or ms > 50
    size_t over_33ms = 0;
    size_t zero_draw_frames = 0;
};

// Pure math for ctest: wall ms + cpu ms + per-frame draws deltas.
BenchSectionStats summarize_bench_section(std::span<const float> ms, std::span<const float> cpu_ms,
                                          std::span<const uint64_t> draws_delta);
std::string format_bench_json(std::string_view label, const BenchSectionStats& stats);

// Per-present draw counters from d3d9 (totals; deltas computed here).
void note_counters(uint64_t draws_total, uint64_t staged_total);
void set_camera_pinned(bool pinned);

// Measurement sections delimited by bench start_measure/stop_measure.
void start_section(std::string label);
void stop_section();

// Bench per-present hook: (present_index, draws_delta, staged_delta, flags).
// flags bit0 menu-active, bit1 zero-draws, bit2 camera-pinned.
using BenchHook = void (*)(uint64_t, uint64_t, uint64_t, uint32_t);
void set_bench_hook(BenchHook hook);

void reset_for_tests();

} // namespace ma::host::perf
