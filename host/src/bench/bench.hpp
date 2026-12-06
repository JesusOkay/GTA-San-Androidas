#pragma once

// State-gated benchmark programs (--bench). See docs/modern/14-benchmark.md §3.2.
// A program is an ordered list of steps: WHEN <conds> DO <action>.
// Evaluation runs in on_present(frame, draws_delta, staged_delta, flags) on the
// game thread; predicates read guest memory, actions reuse guest_call / pokes.

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ma::host::bench {

struct GuestView {
    bool menu_active = false;
    uint32_t player_ped = 0;
    uint64_t game_frames = 0; // presents since menu==0 && player!=0
    std::deque<uint64_t> recent_draws;
    double elapsed_s = 0.0;
    uint64_t present = 0;
    uint64_t section_frames = 0; // presents since start_measure (0 when idle)
};

struct Condition {
    enum class Kind { menu, player, gameframes, sectionframes, draws_stable, clock } kind = Kind::menu;
    // menu: value 0/1 means menu==value. player: value 0/1 means (player!=0)==value.
    // gameframes/sectionframes: value = N means >=N. clock: seconds (clock>=value).
    int value = 0;
    // draws_stable: window W, tolerance T.
    int window = 0;
    int tolerance = 0;
    double seconds = 0.0;
};

struct Action {
    enum class Kind {
        load_save,
        set_weather,
        set_time,
        teleport,
        pin_cam,
        restore_cam,
        set_wanted,
        set_density,
        start_measure,
        stop_measure,
        key,
        exit,
    } kind = Kind::exit;
    int slot = 0;
    int weather = 0;
    int hour = 0;
    int minute = 0;
    float pos[3] = {};
    float target[3] = {};
    int wanted = 0;
    float ped_density = 1.0f;
    float vehicle_density = 1.0f;
    std::string label;
    std::string key_name;
};

struct Step {
    std::vector<Condition> when;
    Action act;
    int goto_step = -1; // 1-based; -1 = next
    double timeout_s = 0.0; // 0 = use global
};

struct Program {
    std::vector<Step> steps;
    double global_timeout_s = 300.0;
};

std::optional<Program> parse_program(std::string_view text, std::string& error);
bool eval_conditions(const std::vector<Condition>& conds, const GuestView& view);

// Runtime. init returns false + error on parse failure. on_present is invoked
// per present via perf's bench hook (see perf.hpp).
bool init(std::string_view program_text_or_path, std::string& error);
void on_present(uint64_t frame, uint64_t draws_delta, uint64_t staged_delta, uint32_t flags);
void reset_for_tests();
bool active_for_tests();
size_t step_for_tests();

} // namespace ma::host::bench
