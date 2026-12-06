#include "check.hpp"

#include "bench/bench.hpp"
#include "perf.hpp"

#include <cmath>
#include <string>
#include <vector>

using namespace ma::host;

namespace {

void test_parse_ok() {
    std::string error;
    const char* text =
        "# comment\n"
        "timeout 300\n"
        "WHEN menu==1 DO load_save 1 TIMEOUT 120\n"
        "WHEN menu==0 && player!=0 DO set_weather 8\n"
        "WHEN menu==0 && player!=0 DO set_time 22,0\n"
        "WHEN menu==0 && player!=0 DO teleport 1.5,-2.5,3.0\n"
        "WHEN menu==0 && player!=0 DO pin_cam 1,2,3:4,5,6\n"
        "WHEN menu==0 && player!=0 DO restore_cam\n"
        "WHEN menu==0 && player!=0 DO set_wanted 4\n"
        "WHEN menu==0 && player!=0 DO set_density 1.0,0.5\n"
        "WHEN player!=0 && draws_stable(120,50) DO start_measure S1 TIMEOUT 180\n"
        "WHEN sectionframes>=3600 DO stop_measure\n"
        "WHEN clock>=5.5 DO key return\n"
        "WHEN player!=0 DO exit\n";
    auto prog = bench::parse_program(text, error);
    CHECK(prog.has_value());
    CHECK(error.empty());
    CHECK(prog && prog->steps.size() == 12);
    CHECK(prog && prog->global_timeout_s == 300.0);
    if (prog && prog->steps.size() == 12) {
        CHECK(prog->steps[0].act.kind == bench::Action::Kind::load_save);
        CHECK(prog->steps[0].act.slot == 1);
        CHECK(prog->steps[0].timeout_s == 120.0);
        CHECK(prog->steps[1].act.kind == bench::Action::Kind::set_weather);
        CHECK(prog->steps[1].act.weather == 8);
        CHECK(prog->steps[3].act.kind == bench::Action::Kind::teleport);
        CHECK(prog->steps[3].act.pos[0] == 1.5f);
        CHECK(prog->steps[4].act.kind == bench::Action::Kind::pin_cam);
        CHECK(prog->steps[4].act.target[2] == 6.0f);
        CHECK(prog->steps[8].act.kind == bench::Action::Kind::start_measure);
        CHECK(prog->steps[8].act.label == "S1");
        CHECK(prog->steps[9].act.kind == bench::Action::Kind::stop_measure);
        CHECK(prog->steps[9].when.size() == 1);
        CHECK(prog->steps[10].act.kind == bench::Action::Kind::key);
        CHECK(prog->steps[10].act.key_name == "return");
        CHECK(prog->steps[11].act.kind == bench::Action::Kind::exit);
    }
}

void test_parse_goto() {
    std::string error;
    auto prog = bench::parse_program("WHEN menu==1 DO load_save 1 GOTO 1\nWHEN player!=0 DO exit NEXT\n", error);
    CHECK(prog.has_value());
    CHECK(prog && prog->steps.size() == 2);
    CHECK(prog && prog->steps[0].goto_step == 1);
    CHECK(prog && prog->steps[1].goto_step == -1);
}

void test_parse_errors() {
    std::string error;
    CHECK(!bench::parse_program("", error) && !error.empty());
    CHECK(!bench::parse_program("WHEN menu==2 DO exit\n", error));
    CHECK(!bench::parse_program("WHEN menu==1 DO fly_away\n", error));
    CHECK(!bench::parse_program("WHEN menu==1 load_save 1\n", error));
    CHECK(!bench::parse_program("WHEN menu==1 DO load_save 9\n", error));
    CHECK(!bench::parse_program("WHEN menu==1 DO load_save 1 GOTO 99\nWHEN player!=0 DO exit\n", error));
    CHECK(!bench::parse_program("WHEN menu==1 DO exit TIMEOUT 0\n", error));
    CHECK(!bench::parse_program("WHEN bogus DO exit\n", error));
    CHECK(!bench::parse_program("WHEN draws_stable(0,1) DO exit\n", error));
    CHECK(!bench::parse_program("WHEN menu==1 DO set_weather 99\n", error));
    CHECK(!bench::parse_program("WHEN menu==1 DO key nosuchkey\n", error));
}

bench::GuestView fake(bool menu, uint32_t player) {
    bench::GuestView v;
    v.menu_active = menu;
    v.player_ped = player;
    return v;
}

void test_eval() {
    bench::GuestView v = fake(false, 0x1234);
    v.game_frames = 100;
    v.section_frames = 3600;
    v.elapsed_s = 10.0;
    v.recent_draws = {10, 10, 11, 10};
    std::string error;
    auto cond = [&](const char* prog_text) {
        auto p = bench::parse_program(std::string("WHEN ") + prog_text + " DO exit\n", error);
        CHECK(p.has_value());
        return p->steps[0].when;
    };
    CHECK(bench::eval_conditions(cond("menu==0"), v));
    CHECK(!bench::eval_conditions(cond("menu==1"), v));
    CHECK(bench::eval_conditions(cond("player!=0"), v));
    CHECK(!bench::eval_conditions(cond("player==0"), v));
    CHECK(bench::eval_conditions(cond("gameframes>=100"), v));
    CHECK(!bench::eval_conditions(cond("gameframes>=101"), v));
    CHECK(bench::eval_conditions(cond("sectionframes>=3600"), v));
    CHECK(!bench::eval_conditions(cond("sectionframes>=3601"), v));
    CHECK(bench::eval_conditions(cond("draws_stable(4,1)"), v));
    CHECK(!bench::eval_conditions(cond("draws_stable(4,0)"), v));
    CHECK(!bench::eval_conditions(cond("draws_stable(5,100)"), v)); // not enough history
    CHECK(bench::eval_conditions(cond("clock>=5.0"), v));
    CHECK(!bench::eval_conditions(cond("clock>=50.0"), v));
    CHECK(bench::eval_conditions(cond("menu==0 && player!=0 && gameframes>=100"), v));
    CHECK(!bench::eval_conditions(cond("menu==0 && player==0"), v));
    bench::GuestView menu = fake(true, 0);
    CHECK(bench::eval_conditions(cond("menu==1 && player==0"), menu));
}

void test_lows_math() {
    std::vector<float> ms;
    for (int i = 0; i < 98; ++i) {
        ms.push_back(16.0f);
    }
    ms.push_back(25.0f);
    ms.push_back(40.0f);
    std::vector<float> cpu(ms.size(), 5.0f);
    std::vector<uint64_t> draws(ms.size(), 100);
    draws[0] = 0;
    draws[1] = 0;
    auto s = perf::summarize_bench_section(ms, cpu, draws);
    CHECK(s.frames == 100);
    CHECK(std::fabs(s.mean_ms - 16.33) < 0.01);
    CHECK(s.p50_ms == 16.0f);
    CHECK(s.p95_ms == 16.0f);
    CHECK(s.p99_ms == 25.0f);
    CHECK(s.max_ms == 40.0f);
    CHECK(std::fabs(s.low1_fps - 40.0) < 0.01);  // 1000 / p99
    CHECK(std::fabs(s.low01_fps - 25.0) < 0.01); // 1000 / p99.9
    CHECK(s.stutters == 1);
    CHECK(s.over_33ms == 1);
    CHECK(s.zero_draw_frames == 2);
    CHECK(std::fabs(s.cpu_mean_ms - 5.0) < 1e-6);
    CHECK(std::fabs(s.avg_fps - 1000.0 / 16.33) < 0.1);
    std::string json = perf::format_bench_json("S1", s);
    CHECK(json.find("\"section\":\"S1\"") != std::string::npos);
    CHECK(json.find("\"low_1pct_fps\":40.00") != std::string::npos);
    auto empty = perf::summarize_bench_section({}, {}, {});
    CHECK(empty.frames == 0 && empty.mean_ms == 0);
}

} // namespace

int main() {
    test_parse_ok();
    test_parse_goto();
    test_parse_errors();
    test_eval();
    test_lows_math();
    return ma::test::finish("bench");
}
