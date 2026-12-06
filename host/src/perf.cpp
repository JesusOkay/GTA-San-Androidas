#include "perf.hpp"

#include "bench/bench.hpp"
#include "guest_memory.hpp"
#include "settings.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <mutex>
#include <optional>
#include <vector>

#if defined(__linux__) || defined(__ANDROID__)
#include <time.h>
#endif

namespace ma::host::perf {

namespace {

struct Recorder {
    std::mutex mutex;
    bool started = false;
    bool finished = false;
    std::chrono::steady_clock::time_point last;
    std::vector<float> frames;
    // Bench extension (parallel to frames; empty when bench inactive).
    std::vector<float> cpu_frames;
    std::vector<uint64_t> draws_deltas;
    std::vector<uint64_t> staged_deltas;
    std::vector<uint32_t> flags;
    std::vector<std::string> row_section;
    uint64_t draws_total_last = 0;
    uint64_t staged_total_last = 0;
    uint64_t draws_prev = 0;
    uint64_t staged_prev = 0;
    bool prev_valid = false;
    bool counters_seen = false;
    bool camera_pinned = false;
    std::optional<std::string> active_section;
    size_t active_start = 0;
    struct Done {
        std::string label;
        BenchSectionStats stats;
    };
    std::vector<Done> done;
    BenchHook hook = nullptr;
    bool bench_init_attempted = false;
#if defined(__linux__) || defined(__ANDROID__)
    struct timespec last_cpu = {};
    bool cpu_started = false;
#endif
};

Recorder& recorder() {
    static Recorder* r = new Recorder;
    return *r;
}

double percentile(const std::vector<float>& sorted, double p) {
    if (sorted.empty()) {
        return 0;
    }
    auto index = static_cast<size_t>(std::ceil(p * static_cast<double>(sorted.size()))) - 1;
    return sorted[std::min(index, sorted.size() - 1)];
}

bool bench_mode_locked(const Recorder& r) {
    return r.hook != nullptr || r.active_section.has_value() || !r.done.empty() ||
           !settings().bench_csv.empty();
}

} // namespace

FrameStats summarize(std::span<const float> frame_ms) {
    FrameStats s;
    s.frames = frame_ms.size();
    if (frame_ms.empty()) {
        return s;
    }
    std::vector<float> sorted(frame_ms.begin(), frame_ms.end());
    std::ranges::sort(sorted);
    double total = 0;
    for (float ms : sorted) {
        total += ms;
        s.over_20ms += ms > 20.0f ? 1 : 0;
        s.over_33ms += ms > 33.4f ? 1 : 0;
    }
    s.mean_ms = total / static_cast<double>(sorted.size());
    s.p50_ms = percentile(sorted, 0.50);
    s.p95_ms = percentile(sorted, 0.95);
    s.p99_ms = percentile(sorted, 0.99);
    s.max_ms = sorted.back();
    return s;
}

std::string format_stats(const FrameStats& s) {
    return std::format("{} frames, mean {:.2f} ms ({:.1f} fps), p50 {:.2f}, p95 {:.2f}, p99 {:.2f}, max {:.1f} ms, "
                       "{} over 20 ms, {} over 33 ms",
                       s.frames, s.mean_ms, s.mean_ms > 0 ? 1000.0 / s.mean_ms : 0.0, s.p50_ms, s.p95_ms, s.p99_ms,
                       s.max_ms, s.over_20ms, s.over_33ms);
}

void note_counters(uint64_t draws_total, uint64_t staged_total) {
    Recorder& r = recorder();
    std::lock_guard lock(r.mutex);
    r.draws_total_last = draws_total;
    r.staged_total_last = staged_total;
    r.counters_seen = true;
}

void set_camera_pinned(bool pinned) {
    Recorder& r = recorder();
    std::lock_guard lock(r.mutex);
    r.camera_pinned = pinned;
}

void set_bench_hook(BenchHook hook) {
    Recorder& r = recorder();
    std::lock_guard lock(r.mutex);
    r.hook = hook;
}

void start_section(std::string label) {
    Recorder& r = recorder();
    std::lock_guard lock(r.mutex);
    if (r.active_section.has_value()) {
        // Close the previous section first (no nesting).
        size_t n = r.frames.size() > r.active_start ? r.frames.size() - r.active_start : 0;
        std::vector<float> ms(r.frames.begin() + static_cast<ptrdiff_t>(r.active_start), r.frames.end());
        std::vector<float> cpu(r.cpu_frames.begin() + static_cast<ptrdiff_t>(r.active_start), r.cpu_frames.end());
        std::vector<uint64_t> dr(r.draws_deltas.begin() + static_cast<ptrdiff_t>(r.active_start),
                                 r.draws_deltas.end());
        BenchSectionStats st = summarize_bench_section(ms, cpu, dr);
        std::string prev = *r.active_section;
        r.done.push_back({prev, st});
        FrameStats base = summarize(ms);
        std::fprintf(stderr, "[PERF] %s: %s\n", prev.c_str(), format_stats(base).c_str());
        std::fprintf(stderr, "[PERF_JSON] %s\n", format_bench_json(prev, st).c_str());
        (void)n;
    }
    r.active_section = std::move(label);
    r.active_start = r.frames.size();
}

void stop_section() {
    Recorder& r = recorder();
    std::lock_guard lock(r.mutex);
    if (!r.active_section.has_value()) {
        std::fprintf(stderr, "[PERF] stop_section with no active section\n");
        return;
    }
    std::vector<float> ms(r.frames.begin() + static_cast<ptrdiff_t>(r.active_start), r.frames.end());
    std::vector<float> cpu(r.cpu_frames.begin() + static_cast<ptrdiff_t>(r.active_start), r.cpu_frames.end());
    std::vector<uint64_t> dr(r.draws_deltas.begin() + static_cast<ptrdiff_t>(r.active_start),
                              r.draws_deltas.end());
    BenchSectionStats st = summarize_bench_section(ms, cpu, dr);
    std::string label = *r.active_section;
    r.done.push_back({label, st});
    r.active_section.reset();
    FrameStats base = summarize(ms);
    std::fprintf(stderr, "[PERF] %s: %s\n", label.c_str(), format_stats(base).c_str());
    std::fprintf(stderr, "[PERF_JSON] %s\n", format_bench_json(label, st).c_str());
}

void frame_presented() {
    Recorder& r = recorder();
    bool want_bench_cfg = !settings().bench.empty() || !settings().bench_csv.empty();
    if (settings().frame_times.empty() && !want_bench_cfg) {
        return;
    }
    auto now = std::chrono::steady_clock::now();
    std::unique_lock lock(r.mutex);
    if (!r.started) {
        r.started = true;
        r.last = now;
#if defined(__linux__) || defined(__ANDROID__)
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &r.last_cpu);
        r.cpu_started = true;
#endif
        std::atexit(finish);
        bool need_init = !settings().bench.empty() && !r.bench_init_attempted;
        std::string bench_arg = need_init ? settings().bench : std::string{};
        r.bench_init_attempted = true;
        lock.unlock();
        if (need_init) {
            std::string error;
            if (!bench::init(bench_arg, error)) {
                std::fprintf(stderr, "[BENCH] init failed: %s\n", error.c_str());
            }
        }
        return;
    }
    float wall_ms = std::chrono::duration<float, std::milli>(now - r.last).count();
    r.last = now;
    float cpu_ms = wall_ms;
#if defined(__linux__) || defined(__ANDROID__)
    struct timespec ts = {};
    if (r.cpu_started && clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0) {
        double cur =
            static_cast<double>(ts.tv_sec) * 1000.0 + static_cast<double>(ts.tv_nsec) / 1e6;
        double last =
            static_cast<double>(r.last_cpu.tv_sec) * 1000.0 + static_cast<double>(r.last_cpu.tv_nsec) / 1e6;
        cpu_ms = static_cast<float>(cur - last);
        r.last_cpu = ts;
    }
#endif
    bool bench_on = bench_mode_locked(r);
    if (!bench_on) {
        r.frames.push_back(wall_ms);
        return;
    }
    uint64_t draws_delta = 0;
    uint64_t staged_delta = 0;
    if (r.counters_seen) {
        if (r.prev_valid) {
            draws_delta = r.draws_total_last >= r.draws_prev ? r.draws_total_last - r.draws_prev : 0;
            staged_delta = r.staged_total_last >= r.staged_prev ? r.staged_total_last - r.staged_prev : 0;
        }
        r.draws_prev = r.draws_total_last;
        r.staged_prev = r.staged_total_last;
        r.prev_valid = true;
    }
    uint32_t flags = 0;
    uint8_t menu = 0;
    // Guest memory is mapped on the game thread; reads are safe after reserve_guest_space.
    if (ma_guest_base != nullptr) {
        menu = mem::read<uint8_t>(0x00ba67a4);
        if (menu) {
            flags |= 1u;
        }
    }
    if (draws_delta == 0) {
        flags |= 2u;
    }
    if (r.camera_pinned) {
        flags |= 4u;
    }
    r.frames.push_back(wall_ms);
    r.cpu_frames.push_back(cpu_ms);
    r.draws_deltas.push_back(draws_delta);
    r.staged_deltas.push_back(staged_delta);
    r.flags.push_back(flags);
    r.row_section.push_back(r.active_section.value_or(""));
    BenchHook hook = r.hook;
    uint64_t present_index = r.frames.size();
    lock.unlock();
    if (hook) {
        hook(present_index, draws_delta, staged_delta, flags);
    }
}

void finish() {
    Recorder& r = recorder();
    std::lock_guard lock(r.mutex);
    if (!r.started || r.finished) {
        return;
    }
    r.finished = true;
    if (!bench_mode_locked(r)) {
        const auto& path = settings().frame_times;
        if (FILE* f = std::fopen(path.c_str(), "w")) {
            std::fprintf(f, "frame,ms\n");
            for (size_t i = 0; i < r.frames.size(); ++i) {
                std::fprintf(f, "%zu,%.3f\n", i + 2, r.frames[i]);
            }
            std::fclose(f);
        } else {
            std::fprintf(stderr, "[PERF] cannot write %s\n", path.c_str());
        }
        std::fprintf(stderr, "[PERF] %s\n", format_stats(summarize(r.frames)).c_str());
        return;
    }
    if (r.active_section.has_value()) {
        std::vector<float> ms(r.frames.begin() + static_cast<ptrdiff_t>(r.active_start), r.frames.end());
        std::vector<float> cpu(r.cpu_frames.begin() + static_cast<ptrdiff_t>(r.active_start),
                               r.cpu_frames.end());
        std::vector<uint64_t> dr(r.draws_deltas.begin() + static_cast<ptrdiff_t>(r.active_start),
                                 r.draws_deltas.end());
        BenchSectionStats st = summarize_bench_section(ms, cpu, dr);
        std::string label = *r.active_section;
        r.done.push_back({label, st});
        r.active_section.reset();
        FrameStats base = summarize(ms);
        std::fprintf(stderr, "[PERF] %s: %s\n", label.c_str(), format_stats(base).c_str());
        std::fprintf(stderr, "[PERF_JSON] %s\n", format_bench_json(label, st).c_str());
    }
    std::string csv_path = settings().bench_csv.empty() ? settings().frame_times : settings().bench_csv;
    if (!csv_path.empty()) {
        if (FILE* f = std::fopen(csv_path.c_str(), "w")) {
            std::fprintf(f, "section,frame,ms,cpu_ms,draws,staged,flags\n");
            for (size_t i = 0; i < r.frames.size(); ++i) {
                float cpu = i < r.cpu_frames.size() ? r.cpu_frames[i] : 0.0f;
                uint64_t dr = i < r.draws_deltas.size() ? r.draws_deltas[i] : 0;
                uint64_t st = i < r.staged_deltas.size() ? r.staged_deltas[i] : 0;
                uint32_t fl = i < r.flags.size() ? r.flags[i] : 0;
                std::string sec = i < r.row_section.size() ? r.row_section[i] : "";
                std::fprintf(f, "%s,%zu,%.3f,%.3f,%llu,%llu,%u\n", sec.c_str(), i + 2, r.frames[i], cpu,
                             static_cast<unsigned long long>(dr), static_cast<unsigned long long>(st), fl);
            }
            std::fclose(f);
        } else {
            std::fprintf(stderr, "[PERF] cannot write %s\n", csv_path.c_str());
        }
    }
    std::string json_path = settings().bench_json;
    if (!json_path.empty()) {
        if (FILE* f = std::fopen(json_path.c_str(), "w")) {
            std::fprintf(f, "[");
            for (size_t i = 0; i < r.done.size(); ++i) {
                if (i > 0) {
                    std::fprintf(f, ",");
                }
                std::fprintf(f, "%s", format_bench_json(r.done[i].label, r.done[i].stats).c_str());
            }
            std::fprintf(f, "]\n");
            std::fclose(f);
        } else {
            std::fprintf(stderr, "[PERF] cannot write %s\n", json_path.c_str());
        }
    }
    std::fprintf(stderr, "[PERF] %s\n", format_stats(summarize(r.frames)).c_str());
}

void reset_for_tests() {
    Recorder& r = recorder();
    std::lock_guard lock(r.mutex);
    r.started = false;
    r.finished = false;
    r.frames.clear();
    r.cpu_frames.clear();
    r.draws_deltas.clear();
    r.staged_deltas.clear();
    r.flags.clear();
    r.row_section.clear();
    r.draws_total_last = 0;
    r.staged_total_last = 0;
    r.draws_prev = 0;
    r.staged_prev = 0;
    r.prev_valid = false;
    r.counters_seen = false;
    r.camera_pinned = false;
    r.active_section.reset();
    r.active_start = 0;
    r.done.clear();
    r.hook = nullptr;
    r.bench_init_attempted = false;
#if defined(__linux__) || defined(__ANDROID__)
    r.cpu_started = false;
#endif
}

} // namespace ma::host::perf
