// I-PERF regression tests (docs/audit4/21-perf-res-fsr.md):
//  - should_open_world: the dev_clear menu-gate predicate (menu frames stay
//    native, gameplay frames with an active config open the world phase).
//  - schema lock: mods/settings.yaml must carry the four upscale keys that
//    read_config() overlays plus graphics.preset defaulting to custom, so the
//    classic preset row can no longer wipe a user --set upscale.scale=0.67.
//  - clamp message inputs: the highfps (configured, blocked) -> effective
//    table the [SP] clamp line reports; the energy-vs-mission precedence is a
//    3-line branch in frame_pacing (guest-bound, not linkable here) and is
//    covered by these exact input pairs.
#include "check.hpp"

#include "gfx/post.hpp"

#include <macandreas/settings.hpp>

#include <filesystem>
#include <string>

namespace ma::host::native::highfps {

int effective_limit(int configured, int blocked);
const char* block_text(int reason);

}  // namespace ma::host::native::highfps

namespace {

using namespace ma::gfx::upscale;
using ma::host::native::highfps::block_text;
using ma::host::native::highfps::effective_limit;
namespace fs = std::filesystem;

ma::gfx::upscale::Config active_cfg() {
    Config c;
    c.mode = Mode::Fsr1;
    c.scale = 0.67f;
    return c;
}

void test_gate_matrix() {
    const Config on = active_cfg();
    Config off;  // native default: inactive
    // Gameplay frame, active config: open the world phase.
    CHECK(should_open_world(on, true, true, false));
    // Frontend menu open: stay native (contract mods/settings.yaml).
    CHECK(!should_open_world(on, true, true, true));
    // Inactive config (native mode or scale 1.0): never redirect.
    CHECK(!should_open_world(off, true, true, false));
    Config scale_one = on;
    scale_one.scale = 1.0f;
    CHECK(!scale_one.active());
    CHECK(!should_open_world(scale_one, true, true, false));
    // Non-backbuffer clears (aux RTTs) and partial clears never open it.
    CHECK(!should_open_world(on, false, true, false));
    CHECK(!should_open_world(on, true, false, false));
    CHECK(!should_open_world(on, false, false, true));
}

void test_mode_names() {
    CHECK(std::string(mode_name(Mode::Native)) == "native");
    CHECK(std::string(mode_name(Mode::Bilinear)) == "bilinear");
    CHECK(std::string(mode_name(Mode::Bicubic)) == "bicubic");
    CHECK(std::string(mode_name(Mode::Fsr1)) == "fsr1");
    CHECK(std::string(mode_name(Mode::Sgsr1)) == "sgsr1");
    CHECK(std::string(mode_name(Mode::Sgsr2)) == "sgsr2");
    CHECK(std::string(mode_name(Mode::ArmAsr)) == "armasr");
    CHECK(temporal_mode(Mode::Sgsr2) && temporal_mode(Mode::ArmAsr) && !temporal_mode(Mode::Sgsr1));
}

void test_schema_keys() {
    fs::path schema_path = fs::path(__FILE__).parent_path() / "../../mods/settings.yaml";
    auto schema = ma::settings::load_schema(schema_path);
    CHECK(schema.has_value());
    const ma::settings::Schema& s = *schema;
    // read_config() overlays exactly these four; all must exist or it falls
    // back to env (Native/1.0) and FSR stays off.
    for (const char* key : {"upscale.mode", "upscale.scale", "upscale.sharpness", "graphics.aa_mode"}) {
        CHECK(s.find(key) != nullptr);
    }
    // The no-clobber default: with graphics.preset=custom the GFXMEM preset
    // applier never writes, so file/--set/hub upscale values survive boot.
    const ma::settings::Spec* preset = s.find("graphics.preset");
    CHECK(preset != nullptr);
    CHECK(preset->default_value == "custom");
    bool has_custom = false;
    bool has_classic = false;
    for (const auto& c : preset->choices) {
        if (c == "custom") has_custom = true;
        if (c == "classic") has_classic = true;
    }
    CHECK(has_custom && has_classic);
}

void test_clamp_message_inputs() {
    // Free roam at 60: no clamp (message must not print).
    CHECK(effective_limit(60, 0) == 60);
    // Uncapped limiter, nothing blocking: uncapped (energy only caps it to
    // the 30 fps safety floor under thermal derate or battery-saver; the
    // Balanced 60 ceiling no longer binds uncapped).
    CHECK(effective_limit(0, 0) == 0);
    // Mission/script clamp binds to 30 regardless of the configured rate.
    CHECK(effective_limit(60, 1) == 30);
    CHECK(effective_limit(0, 1) == 30);
    CHECK(effective_limit(30, 2) == 30);
    // Reason strings the message prints for the mission path.
    CHECK(std::string(block_text(0)) == "unknown");
    CHECK(std::string(block_text(1)) == "cutscene");
    CHECK(std::string(block_text(2)) == "letterbox borders");
}

}  // namespace

int main() {
    test_gate_matrix();
    test_mode_names();
    test_schema_keys();
    test_clamp_message_inputs();
    return ma::test::finish("test_upscale_config");
}
