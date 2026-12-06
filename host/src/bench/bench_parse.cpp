// Pure bench logic: program parser, predicate evaluation, section math.
// No guest/host includes (only bench.hpp, perf.hpp, input/keys.hpp); this TU
// builds on Linux for ctest. Runtime (guest calls, key injection) lives in bench.cpp.

#include "bench.hpp"

#include "../input/keys.hpp"
#include "../perf.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <sstream>
#include <string>
#include <vector>

namespace ma::host::bench {

namespace {

std::string trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return std::string(s);
}

bool parse_int(std::string_view s, int& out) {
    auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc{} && end == s.data() + s.size();
}

bool parse_float(std::string_view s, float& out) {
    auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc{} && end == s.data() + s.size();
}

bool parse_vec3(std::string_view s, float (&out)[3]) {
    for (int i = 0; i < 3; ++i) {
        auto comma = s.find(',');
        std::string_view part = s.substr(0, comma);
        if (!parse_float(trim(part), out[i])) {
            return false;
        }
        if ((i < 2) == (comma == std::string_view::npos)) {
            return false;
        }
        s = comma == std::string_view::npos ? std::string_view{} : s.substr(comma + 1);
    }
    return true;
}

std::optional<Condition> parse_one_cond(std::string_view t, std::string& error) {
    std::string owned = trim(t);
    t = owned;
    Condition c;
    if (t == "menu==0" || t == "menu==1") {
        c.kind = Condition::Kind::menu;
        c.value = t.back() - '0';
        return c;
    }
    if (t == "player==0" || t == "player!=0") {
        c.kind = Condition::Kind::player;
        c.value = t[6] == '!' ? 1 : 0;
        return c;
    }
    if (t.starts_with("gameframes>=")) {
        c.kind = Condition::Kind::gameframes;
        if (!parse_int(trim(t.substr(12)), c.value) || c.value < 0) {
            error = "bad gameframes count in \"" + std::string(t) + "\"";
            return std::nullopt;
        }
        return c;
    }
    if (t.starts_with("sectionframes>=")) {
        c.kind = Condition::Kind::sectionframes;
        if (!parse_int(trim(t.substr(15)), c.value) || c.value < 0) {
            error = "bad sectionframes count in \"" + std::string(t) + "\"";
            return std::nullopt;
        }
        return c;
    }
    if (t.starts_with("draws_stable(") && t.back() == ')') {
        c.kind = Condition::Kind::draws_stable;
        auto inner = t.substr(13, t.size() - 14);
        auto comma = inner.find(',');
        if (comma == std::string_view::npos || !parse_int(trim(inner.substr(0, comma)), c.window) ||
            !parse_int(trim(inner.substr(comma + 1)), c.tolerance) || c.window <= 0 || c.tolerance < 0) {
            error = "bad draws_stable(W,T) in \"" + std::string(t) + "\"";
            return std::nullopt;
        }
        return c;
    }
    if (t.starts_with("clock>=")) {
        c.kind = Condition::Kind::clock;
        std::string num = trim(t.substr(7));
        try {
            c.seconds = std::stod(num);
        } catch (...) {
            error = "bad clock seconds in \"" + std::string(t) + "\"";
            return std::nullopt;
        }
        if (c.seconds < 0) {
            error = "bad clock seconds in \"" + std::string(t) + "\"";
            return std::nullopt;
        }
        return c;
    }
    error = "unknown predicate \"" + std::string(t) + "\"";
    return std::nullopt;
}

std::optional<Action> parse_one_action(std::string_view t, std::string& error) {
    std::string owned = trim(t);
    t = owned;
    Action a;
    if (t.starts_with("load_save")) {
        a.kind = Action::Kind::load_save;
        if (!parse_int(trim(t.substr(9)), a.slot) || a.slot < 1 || a.slot > 8) {
            error = "load_save expects slot 1..8";
            return std::nullopt;
        }
        return a;
    }
    if (t.starts_with("set_weather")) {
        a.kind = Action::Kind::set_weather;
        if (!parse_int(trim(t.substr(11)), a.weather) || a.weather < 0 || a.weather > 22) {
            error = "set_weather expects id 0..22";
            return std::nullopt;
        }
        return a;
    }
    if (t.starts_with("set_time")) {
        a.kind = Action::Kind::set_time;
        auto rest = trim(t.substr(8));
        auto comma = rest.find(',');
        if (comma == std::string::npos || !parse_int(trim(rest.substr(0, comma)), a.hour) ||
            !parse_int(trim(rest.substr(comma + 1)), a.minute) || a.hour < 0 || a.hour > 23 || a.minute < 0 ||
            a.minute > 59) {
            error = "set_time expects H,M (0-23,0-59)";
            return std::nullopt;
        }
        return a;
    }
    if (t.starts_with("teleport")) {
        a.kind = Action::Kind::teleport;
        if (!parse_vec3(trim(t.substr(8)), a.pos)) {
            error = "teleport expects X,Y,Z";
            return std::nullopt;
        }
        return a;
    }
    if (t.starts_with("pin_cam")) {
        a.kind = Action::Kind::pin_cam;
        auto rest = trim(t.substr(7));
        auto colon = rest.find(':');
        if (colon == std::string::npos || !parse_vec3(trim(rest.substr(0, colon)), a.pos) ||
            !parse_vec3(trim(rest.substr(colon + 1)), a.target)) {
            error = "pin_cam expects X,Y,Z:TX,TY,TZ";
            return std::nullopt;
        }
        return a;
    }
    if (t == "restore_cam") {
        a.kind = Action::Kind::restore_cam;
        return a;
    }
    if (t.starts_with("set_wanted")) {
        a.kind = Action::Kind::set_wanted;
        if (!parse_int(trim(t.substr(10)), a.wanted) || a.wanted < 0 || a.wanted > 6) {
            error = "set_wanted expects 0..6";
            return std::nullopt;
        }
        return a;
    }
    if (t.starts_with("set_density")) {
        a.kind = Action::Kind::set_density;
        auto rest = trim(t.substr(11));
        auto comma = rest.find(',');
        if (comma == std::string::npos || !parse_float(trim(rest.substr(0, comma)), a.ped_density) ||
            !parse_float(trim(rest.substr(comma + 1)), a.vehicle_density)) {
            error = "set_density expects PED,VEH floats";
            return std::nullopt;
        }
        return a;
    }
    if (t.starts_with("start_measure")) {
        a.kind = Action::Kind::start_measure;
        a.label = trim(t.substr(13));
        if (a.label.empty()) {
            error = "start_measure expects LABEL";
            return std::nullopt;
        }
        return a;
    }
    if (t == "stop_measure") {
        a.kind = Action::Kind::stop_measure;
        return a;
    }
    if (t.starts_with("key ")) {
        a.kind = Action::Kind::key;
        a.key_name = trim(t.substr(4));
        if (a.key_name.empty() || !input::key_for_name(a.key_name)) {
            error = "unknown key \"" + a.key_name + "\"";
            return std::nullopt;
        }
        return a;
    }
    if (t == "exit") {
        a.kind = Action::Kind::exit;
        return a;
    }
    error = "unknown action \"" + std::string(t) + "\"";
    return std::nullopt;
}

} // namespace

bool eval_conditions(const std::vector<Condition>& conds, const GuestView& view) {
    for (const auto& c : conds) {
        switch (c.kind) {
        case Condition::Kind::menu:
            if ((view.menu_active ? 1 : 0) != c.value) {
                return false;
            }
            break;
        case Condition::Kind::player:
            if (((view.player_ped != 0) ? 1 : 0) != c.value) {
                return false;
            }
            break;
        case Condition::Kind::gameframes:
            if (view.game_frames < static_cast<uint64_t>(c.value)) {
                return false;
            }
            break;
        case Condition::Kind::sectionframes:
            if (view.section_frames < static_cast<uint64_t>(c.value)) {
                return false;
            }
            break;
        case Condition::Kind::draws_stable: {
            if (static_cast<int>(view.recent_draws.size()) < c.window) {
                return false;
            }
            auto it = view.recent_draws.end() - c.window;
            uint64_t mn = *it, mx = *it;
            for (; it != view.recent_draws.end(); ++it) {
                mn = std::min(mn, *it);
                mx = std::max(mx, *it);
            }
            if (mx - mn > static_cast<uint64_t>(c.tolerance)) {
                return false;
            }
            break;
        }
        case Condition::Kind::clock:
            if (view.elapsed_s < c.seconds) {
                return false;
            }
            break;
        }
    }
    return true;
}

std::optional<Program> parse_program(std::string_view text, std::string& error) {
    Program p;
    std::string src(text);
    std::istringstream in(src);
    std::string line;
    size_t lineno = 0;
    while (std::getline(in, line)) {
        ++lineno;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        auto hash = line.find('#');
        if (hash != std::string::npos) {
            line = line.substr(0, hash);
        }
        std::string t = trim(line);
        if (t.empty()) {
            continue;
        }
        if (t.starts_with("timeout")) {
            try {
                p.global_timeout_s = std::stod(trim(t.substr(7)));
            } catch (...) {
                error = "line " + std::to_string(lineno) + ": bad timeout";
                return std::nullopt;
            }
            if (p.global_timeout_s <= 0) {
                error = "line " + std::to_string(lineno) + ": bad timeout";
                return std::nullopt;
            }
            continue;
        }
        if (!t.starts_with("WHEN ")) {
            error = "line " + std::to_string(lineno) + ": expected WHEN ... DO ...";
            return std::nullopt;
        }
        auto do_at = t.find(" DO ");
        if (do_at == std::string::npos) {
            error = "line " + std::to_string(lineno) + ": expected WHEN ... DO ...";
            return std::nullopt;
        }
        std::string cond_text = trim(t.substr(5, do_at - 5));
        std::string act_text = trim(t.substr(do_at + 4));
        // Optional trailing "GOTO n" / "NEXT" and "TIMEOUT s".
        // Order: action [GOTO n|NEXT] [TIMEOUT s].
        int goto_step = -1;
        double step_timeout = 0.0;
        {
            auto at = act_text.rfind(" TIMEOUT ");
            if (at != std::string::npos) {
                std::string v = trim(act_text.substr(at + 9));
                if (v.find(' ') != std::string::npos) {
                    error = "line " + std::to_string(lineno) + ": expected TIMEOUT last";
                    return std::nullopt;
                }
                try {
                    step_timeout = std::stod(v);
                } catch (...) {
                    error = "line " + std::to_string(lineno) + ": bad TIMEOUT";
                    return std::nullopt;
                }
                if (step_timeout <= 0) {
                    error = "line " + std::to_string(lineno) + ": bad TIMEOUT";
                    return std::nullopt;
                }
                act_text = trim(act_text.substr(0, at));
            }
        }
        {
            auto g = act_text.rfind(" GOTO ");
            auto n = act_text.rfind(" NEXT");
            if (g != std::string::npos && (n == std::string::npos || g > n)) {
                std::string v = trim(act_text.substr(g + 6));
                if (v.find(' ') != std::string::npos) {
                    v = trim(v.substr(0, v.find(' ')));
                }
                int dest = 0;
                if (!parse_int(v, dest) || dest < 1) {
                    error = "line " + std::to_string(lineno) + ": bad GOTO (1-based step)";
                    return std::nullopt;
                }
                goto_step = dest;
                act_text = trim(act_text.substr(0, g));
            } else if (n != std::string::npos && n + 5 == act_text.size()) {
                act_text = trim(act_text.substr(0, n));
            }
        }
        Step step;
        step.goto_step = goto_step;
        step.timeout_s = step_timeout;
        std::string_view rest = cond_text;
        while (true) {
            auto amp = rest.find("&&");
            std::string one_s = trim(rest.substr(0, amp));
            std::string_view one = one_s;
            auto c = parse_one_cond(one, error);
            if (!c) {
                error = "line " + std::to_string(lineno) + ": " + error;
                return std::nullopt;
            }
            step.when.push_back(*c);
            if (amp == std::string_view::npos) {
                break;
            }
            rest = rest.substr(amp + 2);
        }
        auto a = parse_one_action(act_text, error);
        if (!a) {
            error = "line " + std::to_string(lineno) + ": " + error;
            return std::nullopt;
        }
        step.act = *a;
        p.steps.push_back(std::move(step));
    }
    if (p.steps.empty()) {
        error = "empty program";
        return std::nullopt;
    }
    for (const auto& s : p.steps) {
        if (s.goto_step > static_cast<int>(p.steps.size())) {
            error = "GOTO past end of program";
            return std::nullopt;
        }
    }
    return p;
}

} // namespace ma::host::bench

// Pure section math (declared in perf.hpp, defined here so Linux ctest can
// build it without the full host).
namespace ma::host::perf {

BenchSectionStats summarize_bench_section(std::span<const float> ms, std::span<const float> cpu_ms,
                                          std::span<const uint64_t> draws_delta) {
    BenchSectionStats s;
    s.frames = ms.size();
    if (ms.empty()) {
        return s;
    }
    std::vector<float> sorted(ms.begin(), ms.end());
    std::ranges::sort(sorted);
    double total = 0;
    double cpu_total = 0;
    for (float v : sorted) {
        total += v;
    }
    for (float v : cpu_ms) {
        cpu_total += v;
    }
    auto pct = [&](double p) {
        if (sorted.empty()) {
            return 0.0;
        }
        auto index = static_cast<size_t>(std::ceil(p * static_cast<double>(sorted.size()))) - 1;
        return static_cast<double>(sorted[std::min(index, sorted.size() - 1)]);
    };
    s.mean_ms = total / static_cast<double>(sorted.size());
    s.avg_fps = s.mean_ms > 0 ? 1000.0 / s.mean_ms : 0.0;
    s.cpu_mean_ms = cpu_ms.empty() ? 0.0 : cpu_total / static_cast<double>(cpu_ms.size());
    s.p50_ms = pct(0.50);
    s.p95_ms = pct(0.95);
    s.p99_ms = pct(0.99);
    s.max_ms = sorted.back();
    s.low1_fps = s.p99_ms > 0 ? 1000.0 / s.p99_ms : 0.0;
    double p999 = pct(0.999);
    s.low01_fps = p999 > 0 ? 1000.0 / p999 : 0.0;
    double median = s.p50_ms;
    for (float v : ms) {
        if ((median > 0 && v > 2 * median) || v > 50.0f) {
            ++s.stutters;
        }
        s.over_33ms += v > 33.4f ? 1 : 0;
    }
    for (uint64_t d : draws_delta) {
        s.zero_draw_frames += d == 0 ? 1 : 0;
    }
    return s;
}

std::string format_bench_json(std::string_view label, const BenchSectionStats& s) {
    return std::format(
        "{{\"section\":\"{}\",\"frames\":{},\"mean_ms\":{:.3f},\"avg_fps\":{:.2f},\"cpu_mean_ms\":{:.3f},"
        "\"p50_ms\":{:.3f},\"p95_ms\":{:.3f},\"p99_ms\":{:.3f},\"max_ms\":{:.3f},\"low_1pct_fps\":{:.2f},"
        "\"low_01pct_fps\":{:.2f},\"stutters\":{},\"over_33ms\":{},\"zero_draw_frames\":{}}}",
        label, s.frames, s.mean_ms, s.avg_fps, s.cpu_mean_ms, s.p50_ms, s.p95_ms, s.p99_ms, s.max_ms, s.low1_fps,
        s.low01_fps, s.stutters, s.over_33ms, s.zero_draw_frames);
}

} // namespace ma::host::perf
