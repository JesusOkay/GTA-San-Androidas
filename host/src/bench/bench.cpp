#include "bench.hpp"

#include "scene.hpp"

#include "../abi.hpp"
#include "../guest_memory.hpp"
#include "../input/keys.hpp"
#include "../perf.hpp"
#include "../settings.hpp"
#include "../thread.hpp"
#include "../win32/user32.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace ma::host::bench {

namespace {

struct Runtime {
    Program program;
    bool running = false;
    size_t step = 0;
    std::chrono::steady_clock::time_point prog_start{};
    std::chrono::steady_clock::time_point step_start{};
    uint64_t game_frames = 0;
    std::deque<uint64_t> draws;
    bool camera_pinned = false;
    bool measuring = false;
    uint64_t section_start_present = 0;
    // load_save menu driver (state-gated, relative timing only)
    bool loading = false;
    int load_slot = 0;
    size_t load_phase = 0;
    uint64_t load_next_frame = 0;
    std::vector<std::string> load_keys;
    // key tap releases
    struct PendingUp {
        std::string name;
        uint64_t frame;
    };
    std::vector<PendingUp> pending_ups;
};

Runtime& rt() {
    static Runtime r;
    return r;
}

void send_key_down_up(const std::string& name, bool down) {
    const input::Key* k = input::key_for_name(name);
    if (!k) {
        return;
    }
    win32::key_event(0, *k, down, false);
}

uint32_t scratch36() {
    static const uint32_t addr = allocator().alloc(36);
    return addr;
}

void write_vec(uint32_t addr, const float (&v)[3]) {
    for (int i = 0; i < 3; ++i) {
        mem::write<float>(addr + 4u * static_cast<uint32_t>(i), v[i]);
    }
}

template <typename F>
bool with_guest(F&& fn, const char* what, uint64_t frame) {
    GuestThread* thread = current_thread();
    if (!thread) {
        std::fprintf(stderr, "[BENCH] frame %llu: %s: no guest thread\n", static_cast<unsigned long long>(frame),
                     what);
        return false;
    }
    GuestState& s = thread->state;
    uint32_t saved_eax = eax(s);
    uint32_t saved_ecx = ecx(s);
    uint32_t saved_edx = edx(s);
    fn(s);
    eax(s) = saved_eax;
    ecx(s) = saved_ecx;
    edx(s) = saved_edx;
    return true;
}

void fire_key_tap(const std::string& name, uint64_t frame) {
    send_key_down_up(name, true);
    rt().pending_ups.push_back({name, frame + 5});
    std::fprintf(stderr, "[BENCH] frame %llu: key %s\n", static_cast<unsigned long long>(frame), name.c_str());
}

void start_load_driver(int slot, uint64_t frame) {
    Runtime& r = rt();
    r.loading = true;
    r.load_slot = slot;
    r.load_phase = 0;
    r.load_next_frame = frame + 10;
    r.load_keys = {"return", "down", "return"};
    for (int i = 1; i < slot; ++i) {
        r.load_keys.push_back("down");
    }
    r.load_keys.push_back("return");
    r.load_keys.push_back("return");
    std::fprintf(stderr, "[BENCH] frame %llu: load_save %d: menu driver started (%zu keys)\n",
                 static_cast<unsigned long long>(frame), slot, r.load_keys.size());
}

void pump_load_driver(uint64_t frame, bool menu_active, uint32_t player) {
    Runtime& r = rt();
    if (!r.loading) {
        return;
    }
    if (r.load_phase < r.load_keys.size()) {
        if (frame >= r.load_next_frame) {
            if (!menu_active && player != 0 && r.load_phase > 0) {
                // Menu already closed: load finished early, skip remaining keys.
                r.load_phase = r.load_keys.size();
            } else {
                fire_key_tap(r.load_keys[r.load_phase], frame);
                ++r.load_phase;
                r.load_next_frame = frame + 30;
            }
        }
        return;
    }
    // All keys sent: wait for menu close + player spawn.
    if (!menu_active && player != 0) {
        r.loading = false;
        std::fprintf(stderr, "[BENCH] frame %llu: load_save %d: in game\n", static_cast<unsigned long long>(frame),
                     r.load_slot);
        ++r.step;
        r.step_start = std::chrono::steady_clock::now();
    }
}

[[noreturn]] void abort_timeout(size_t step, double waited_s) {
    std::fprintf(stderr, "[BENCH] TIMEOUT at step %zu after %.1fs (program %.1fs): aborting\n", step + 1, waited_s,
                 std::chrono::duration<double>(std::chrono::steady_clock::now() - rt().prog_start).count());
    std::fflush(stderr);
    perf::finish();
    std::fflush(stderr);
    std::_Exit(1);
}

void do_action(const Action& a, uint64_t frame) {
    switch (a.kind) {
    case Action::Kind::load_save: start_load_driver(a.slot, frame); break;
    case Action::Kind::set_weather:
        with_guest(
            [&](GuestState& s) {
                guest_call<Conv::cdecl_>(s, addr::kForceWeatherNow, static_cast<uint32_t>(a.weather));
                std::fprintf(stderr, "[BENCH] frame %llu: set_weather %d\n",
                             static_cast<unsigned long long>(frame), a.weather);
            },
            "set_weather", frame);
        break;
    case Action::Kind::set_time:
        with_guest(
            [&](GuestState& s) {
                guest_call<Conv::cdecl_>(s, addr::kSetGameClock, static_cast<uint32_t>(a.hour),
                                         static_cast<uint32_t>(a.minute), static_cast<uint32_t>(1));
                std::fprintf(stderr, "[BENCH] frame %llu: set_time %d,%d\n",
                             static_cast<unsigned long long>(frame), a.hour, a.minute);
            },
            "set_time", frame);
        break;
    case Action::Kind::teleport: {
        uint32_t ped = mem::read<uint32_t>(addr::kPlayerPed);
        if (!ped) {
            std::fprintf(stderr, "[BENCH] frame %llu: teleport: no player ped yet\n",
                         static_cast<unsigned long long>(frame));
            return; // stay on step, retry next present
        }
        uint32_t matrix = mem::read<uint32_t>(ped + 0x14);
        uint32_t at = (matrix >= kNullGuardEnd && matrix < kAllocEnd) ? matrix + 0x30 : 0;
        if (!at) {
            std::fprintf(stderr, "[BENCH] frame %llu: teleport: bad matrix\n",
                         static_cast<unsigned long long>(frame));
            return;
        }
        for (int i = 0; i < 3; ++i) {
            mem::write<float>(at + 4u * static_cast<uint32_t>(i), a.pos[i]);
        }
        std::fprintf(stderr, "[BENCH] frame %llu: teleport %.1f,%.1f,%.1f\n",
                     static_cast<unsigned long long>(frame), a.pos[0], a.pos[1], a.pos[2]);
        break;
    }
    case Action::Kind::pin_cam:
        with_guest(
            [&](GuestState& s) {
                uint32_t position = scratch36();
                write_vec(position, a.pos);
                write_vec(position + 12, {0.0f, 0.0f, 0.0f});
                write_vec(position + 24, a.target);
                guest_call<Conv::thiscall>(s, addr::kSetCamFixed, addr::kTheCamera, position, position + 12);
                guest_call<Conv::thiscall>(s, addr::kTakeControl, addr::kTheCamera, position + 24, 2u, 1u);
                perf::set_camera_pinned(true);
                rt().camera_pinned = true;
                std::fprintf(stderr, "[BENCH] frame %llu: pin_cam\n", static_cast<unsigned long long>(frame));
            },
            "pin_cam", frame);
        break;
    case Action::Kind::restore_cam:
        with_guest(
            [&](GuestState& s) {
                guest_call<Conv::thiscall>(s, addr::kRestoreCam, addr::kTheCamera);
                perf::set_camera_pinned(false);
                rt().camera_pinned = false;
                std::fprintf(stderr, "[BENCH] frame %llu: restore_cam\n",
                             static_cast<unsigned long long>(frame));
            },
            "restore_cam", frame);
        break;
    case Action::Kind::set_wanted:
        mem::write<uint32_t>(addr::kWanted, static_cast<uint32_t>(a.wanted));
        std::fprintf(stderr, "[BENCH] frame %llu: set_wanted %d\n", static_cast<unsigned long long>(frame),
                     a.wanted);
        break;
    case Action::Kind::set_density:
        mem::write<float>(addr::kPedDensity, a.ped_density);
        mem::write<float>(addr::kVehicleDensity, a.vehicle_density);
        std::fprintf(stderr, "[BENCH] frame %llu: set_density %.2f,%.2f\n",
                     static_cast<unsigned long long>(frame), a.ped_density, a.vehicle_density);
        break;
    case Action::Kind::start_measure:
        perf::start_section(a.label);
        rt().measuring = true;
        rt().section_start_present = frame;
        std::fprintf(stderr, "[BENCH] frame %llu: start_measure %s\n", static_cast<unsigned long long>(frame),
                     a.label.c_str());
        break;
    case Action::Kind::stop_measure:
        perf::stop_section();
        rt().measuring = false;
        std::fprintf(stderr, "[BENCH] frame %llu: stop_measure\n", static_cast<unsigned long long>(frame));
        break;
    case Action::Kind::key: fire_key_tap(a.key_name, frame); break;
    case Action::Kind::exit:
        std::fprintf(stderr, "[BENCH] frame %llu: exit\n", static_cast<unsigned long long>(frame));
        std::fflush(stderr);
        perf::finish();
        std::fflush(stderr);
        std::_Exit(0);
        break;
    }
}

} // namespace

bool init(std::string_view program_text_or_path, std::string& error) {
    std::string text(program_text_or_path);
    std::error_code ec;
    if (std::filesystem::exists(std::filesystem::path(text), ec) &&
        std::filesystem::is_regular_file(std::filesystem::path(text), ec)) {
        std::ifstream f{std::filesystem::path(text)};
        if (!f) {
            error = "cannot read bench program " + text;
            return false;
        }
        std::string contents((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        text = std::move(contents);
    }
    auto prog = parse_program(text, error);
    if (!prog) {
        return false;
    }
    Runtime& r = rt();
    r.program = std::move(*prog);
    r.running = true;
    r.step = 0;
    r.prog_start = std::chrono::steady_clock::now();
    r.step_start = r.prog_start;
    r.game_frames = 0;
    r.draws.clear();
    r.camera_pinned = false;
    r.measuring = false;
    r.section_start_present = 0;
    r.loading = false;
    r.pending_ups.clear();
    perf::set_bench_hook(&on_present);
    std::fprintf(stderr, "[BENCH] program: %zu steps, timeout %.0fs\n", r.program.steps.size(),
                 r.program.global_timeout_s);
    return true;
}

void on_present(uint64_t frame, uint64_t draws_delta, uint64_t staged_delta, uint32_t flags) {
    (void)staged_delta;
    (void)flags;
    Runtime& r = rt();
    if (!r.running) {
        return;
    }
    bool menu_active = mem::read<uint8_t>(addr::kMenuActiveFlat) != 0;
    if (!menu_active) {
        // Cross-check the manager mirror; trainer uses the flat byte as predicate.
        menu_active = mem::read<uint8_t>(addr::kMenuManager + addr::kMenuActiveOff) != 0;
    }
    uint32_t player = mem::read<uint32_t>(addr::kPlayerPed);
    if (!menu_active && player != 0) {
        ++r.game_frames;
    }
    r.draws.push_back(draws_delta);
    if (r.draws.size() > 600) {
        r.draws.pop_front();
    }
    for (auto it = r.pending_ups.begin(); it != r.pending_ups.end();) {
        if (frame >= it->frame) {
            send_key_down_up(it->name, false);
            it = r.pending_ups.erase(it);
        } else {
            ++it;
        }
    }
    if (r.loading) {
        pump_load_driver(frame, menu_active, player);
        if (r.loading) {
            auto waited =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - r.step_start).count();
            double limit = r.program.steps[r.step].timeout_s > 0 ? r.program.steps[r.step].timeout_s
                                                                 : r.program.global_timeout_s;
            if (waited > limit) {
                abort_timeout(r.step, waited);
            }
        }
        return;
    }
    if (r.step >= r.program.steps.size()) {
        return;
    }
    GuestView view;
    view.menu_active = menu_active;
    view.player_ped = player;
    view.game_frames = r.game_frames;
    view.recent_draws = r.draws;
    view.elapsed_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - r.prog_start).count();
    view.present = frame;
    view.section_frames = r.measuring && frame >= r.section_start_present ? frame - r.section_start_present : 0;
    if (view.elapsed_s > r.program.global_timeout_s) {
        abort_timeout(r.step, view.elapsed_s);
    }
    const Step& s = r.program.steps[r.step];
    double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - r.step_start).count();
    double limit = s.timeout_s > 0 ? s.timeout_s : r.program.global_timeout_s;
    if (!eval_conditions(s.when, view)) {
        if (waited > limit) {
            abort_timeout(r.step, waited);
        }
        return;
    }
    if (s.act.kind == Action::Kind::teleport) {
        // Teleport retries next present when the ped is momentarily null.
        if (mem::read<uint32_t>(addr::kPlayerPed) == 0) {
            return;
        }
    }
    do_action(s.act, frame);
    if (s.act.kind == Action::Kind::load_save) {
        // Driver advances the step when the menu actually closes.
        return;
    }
    if (s.goto_step > 0) {
        r.step = static_cast<size_t>(s.goto_step - 1);
    } else {
        ++r.step;
    }
    r.step_start = std::chrono::steady_clock::now();
    if (r.step >= r.program.steps.size()) {
        r.running = false;
        std::fprintf(stderr, "[BENCH] program finished\n");
    }
}

void reset_for_tests() { rt() = Runtime{}; }

bool active_for_tests() { return rt().running; }

size_t step_for_tests() { return rt().step; }

} // namespace ma::host::bench
