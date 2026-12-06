// Linux ctest for the native menu frontend (MENU-M3):
// - the hub screen-table builder produces exactly the bytes shipped in
//   manifest/menu-frontend.yaml (header + 7 hub rows + BACK + 2 zero rows, and
//   the Display Advanced link row);
// - each category page builder produces exactly the bytes of its screen-8
//   record (header + settings rows + BACK + zeroed rest), with the GRAPHICS
//   page pinned to the manifest default poke;
// - the page table is data-driven (hub links map to pages, every page fits:
//   <= 11 settings rows + BACK) and row GXT keys are unique;
// - hub links, restore (accept-only) and the active-category state machine
//   behave, including out-of-range safety;
// - the apply cycle toggles/cycles/restores every bound key against a schema
//   copied from mods/settings.yaml (bool, schema-choice, number presets),
//   with direction, and restart-required rows carry " (R)";
// - every label ("LABEL: VALUE") fits 26 chars for every possible value
//   (except the two device-validated M2 upscale labels, pinned as-is) and
//   the distinct label count fits the guest-literal cache bound;
// - the runtime settings saver round-trips values to disk, the generation
//   counter bumps on every successful set(), and the settings-file registry
//   stores what startup registers.
// The logic lives in host/src/native/menu_frontend.cpp, compiled here with
// MENU_FRONTEND_LOGIC_ONLY so the test needs no guest memory, no remill
// headers and no host libraries (same pattern as HIGHFPS_LOGIC_ONLY).

#include "check.hpp"

#include "macandreas/settings.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>

namespace ma::host::native {

enum class MenuRowKind : uint8_t { Bool, SchemaChoice, NumberPreset, Restore, Link };
struct MenuRowDef {
    const char* gxt;
    const char* setting;
    const char* base;
    MenuRowKind kind;
    const char* const* presets;
    const char* const* tags;
    uint8_t npresets;
    bool restart;
    uint8_t category;
};
struct MenuPageDef {
    const char* title_gxt;
    const MenuRowDef* rows;
    uint8_t nrows;
};

uint16_t menu_back_y(unsigned nrows);
std::array<uint8_t, 190> menu_hub_screen();
std::array<uint8_t, 226> menu_page_screen(unsigned category);
std::array<uint8_t, 36> menu_hub_link();
const MenuRowDef* menu_hub_row(unsigned row);
unsigned menu_page_count();
const MenuPageDef* menu_page(unsigned category);
const MenuRowDef* menu_page_row(unsigned category, unsigned row);
unsigned menu_active_category();
void menu_set_active_category(unsigned category);
const MenuRowDef* menu_find_row(std::string_view gxt);
bool menu_cycle_value(ma::settings::Values& v, const MenuRowDef& row, std::string& out, int dir = 1);
bool menu_apply_row(ma::settings::Values& v, unsigned row, int dir = 0);
bool menu_apply_page_row(ma::settings::Values& v, unsigned category, unsigned row, int dir = 0);
std::string menu_row_text(ma::settings::Values& v, const MenuRowDef& row);

} // namespace ma::host::native

namespace {

using namespace ma::host::native;

std::string hex(const uint8_t* data, size_t n) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < n; ++i) {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 0xf];
    }
    return out;
}

void test_screen_table() {
    // Must stay byte-identical to the data_poke entries in
    // manifest/menu-frontend.yaml (hub screen 7 at 0x8CE636, rows 10-11
    // zeroed at 0x8CE6F4, GRAPHICS page screen 8 at 0x8CE718, link rows at
    // 0x8CF866).
    auto screen = menu_hub_screen();
    CHECK(hex(screen.data(), screen.size()) ==
          "4d415f4d4f4400001b00"
          "2d4d415f43475200000c070039007f000100"
          "2d4d415f43555000000c0700000000000100"
          "2d4d415f43504600000c0700000000000100"
          "2d4d415f46524c00000c0700000000000100"
          "2d4d415f46505300000c0700000000000100"
          "2d4d415f41414d00000c0700000000000100"
          "2d4d415f52535400000c0700000000000100"
          "02464544535f5442000b1b00400159010300"
          "000000000000000000000000000000000000"
          "000000000000000000000000000000000000");
    auto link = menu_hub_link();
    CHECK(hex(link.data(), link.size()) == "054d415f4d4f4400000b0700400159010300"
                                            "02464544535f5442000b0400400181010300");
    auto gfx = menu_page_screen(0);
    CHECK(hex(gfx.data(), gfx.size()) ==
           "4d415f434752000007002d4d415f50535400"
           "000c080039007f0001002d4d415f414e4900"
           "000c08000000000001002d4d415f54524900"
           "000c08000000000001002d4d415f54585100"
           "000c08000000000001002d4d415f56454700"
           "000c08000000000001002d4d415f4d495200"
           "000c08000000000001002d4d415f55444e00"
           "000c08000000000001002d4d415f464f5600"
           "000c080000000000010002464544535f5442"
           "000b07004001770103000000000000000000"
           "000000000000000000000000000000000000"
           "000000000000000000000000000000000000"
           "00000000000000000000");
    // Structural pins (independent of the literals above): MA_MOD title,
    // parent 27, start 0; rows 0-6 action 45; row 7 action 2 BACK named
    // FEDS_TB with target 27; rows 8-9 zeroed.
    CHECK(screen[8] == 27 && screen[9] == 0);
    for (unsigned r = 0; r < 7; ++r) {
        CHECK(screen[10 + r * 18] == 45);
        CHECK(menu_hub_row(r) != nullptr);
    }
    CHECK(menu_hub_row(7) == nullptr); // BACK is not a settings row
    CHECK(screen[10 + 7 * 18] == 2);
    CHECK(std::string(reinterpret_cast<const char*>(screen.data() + 10 + 7 * 18 + 1), 7) == "FEDS_TB");
    CHECK(screen[10 + 7 * 18 + 9 + 1] == 27 && link[9 + 1] == 7);
    for (unsigned i = 0; i < 2 * 18; ++i) {
        CHECK(screen[10 + 8 * 18 + i] == 0); // rows 8-9 spare, zeroed
    }
    // Row-name pins: every hub row key is served by ma_menu_text.
    const char* names[] = {"MA_CGR", "MA_CUP", "MA_CPF", "MA_FRL", "MA_FPS", "MA_AAM", "MA_RST"};
    for (unsigned r = 0; r < 7; ++r) {
        CHECK(std::string(reinterpret_cast<const char*>(screen.data() + 10 + r * 18 + 1), 6) ==
              std::string(names[r], 6));
        CHECK(std::string(menu_hub_row(r)->gxt) == names[r]);
    }
    // Independence pins: the row tails are byte copies of the vanilla
    // ON/OFF-row tail (FED_WIS, screen 27 row 2 @0x8CF800) and the vanilla
    // back-row tail (screen 27 row 7 @0x8CF866); the link tail copies FED_ADV
    // (screen 4 row 6 @0x8CE406). Row 0 anchors the list at (57,127)
    // (0x39, 0x7f); rows 1-6 auto-stack.
    const std::string wis = "1a4645445f574953000c1b00000000000100";
    const std::string adv = "054645445f414456000b1b00400140010300";
    const std::string bak = "02464544535f5442000b0400400168010300";
    CHECK(hex(screen.data() + 10 + 9, 9) == wis.substr(18, 2) + "07" + "0039007f000100");
    CHECK(hex(screen.data() + 10 + 18 + 9, 9) == wis.substr(18, 2) + "07" + wis.substr(22));
    // BACK row: the vanilla back-row tail with y moved 360 -> 375 (0x0177)
    // for 7 content rows (127 + 30*7 + 8).
    CHECK(menu_back_y(7) == 345);
    CHECK(hex(screen.data() + 10 + 7 * 18 + 9, 9) ==
          bak.substr(18, 2) + "1b" + bak.substr(22, 6) + "5901" + bak.substr(32));
    // Link row: FED_ADV's tail retargeted to 7 with y moved 320 -> 345 (0x0159);
    // row 8: the vanilla BACK row byte-for-byte except y 360 -> 385 (0x0181).
    CHECK(hex(link.data() + 9, 9) == adv.substr(18, 2) + "07" + adv.substr(22, 6) + "5901" + adv.substr(32));
    CHECK(hex(link.data() + 18, 18) == bak.substr(0, 28) + "8101" + bak.substr(32));
}

void test_page_blobs() {
    // Every category page: 226-byte record, title key, parent hub (7), start
    // 0, action-45 settings rows with screen-8 tails, BACK to the hub with
    // the formula y, zeroed rest. Unknown categories clamp to GRAPHICS.
    const unsigned nrows[] = {8, 3, 6};
    const char* titles[] = {"MA_CGR", "MA_CUP", "MA_CPF"};
    CHECK(menu_page_count() == 3);
    for (unsigned c = 0; c < 3; ++c) {
        const MenuPageDef* page = menu_page(c);
        CHECK(page != nullptr);
        CHECK(page->nrows == nrows[c]);
        CHECK(page->nrows <= 11); // 12th slot is BACK
        CHECK(std::string(page->title_gxt) == titles[c]);
        auto blob = menu_page_screen(c);
        CHECK(blob.size() == 226);
        CHECK(std::string(reinterpret_cast<const char*>(blob.data()), 6) == std::string(titles[c], 6));
        CHECK(blob[8] == 7 && blob[9] == 0); // parent hub, start 0
        for (unsigned r = 0; r < page->nrows; ++r) {
            CHECK(blob[10 + r * 18] == 45);
            CHECK(menu_page_row(c, r) != nullptr);
            CHECK(std::string(menu_page_row(c, r)->gxt) ==
                  std::string(reinterpret_cast<const char*>(blob.data() + 10 + r * 18 + 1), 6));
            CHECK(blob[10 + r * 18 + 9] == 0x0c); // option-row tail
            CHECK(blob[10 + r * 18 + 9 + 1] == 8); // targets screen 8
        }
        // Row 0 anchors like vanilla option screens; later rows auto-stack.
        CHECK(blob[10 + 9 + 3] == 57 && blob[10 + 9 + 5] == 127);
        for (unsigned r = 1; r < page->nrows; ++r) {
            CHECK(blob[10 + r * 18 + 9 + 3] == 0 && blob[10 + r * 18 + 9 + 5] == 0);
        }
        // BACK row: action 2 FEDS_TB -> hub (7), centred, formula y.
        const unsigned n = page->nrows;
        CHECK(blob[10 + n * 18] == 2);
        CHECK(std::string(reinterpret_cast<const char*>(blob.data() + 10 + n * 18 + 1), 7) == "FEDS_TB");
        CHECK(blob[10 + n * 18 + 9] == 0x0b && blob[10 + n * 18 + 9 + 1] == 7);
        const uint16_t y = menu_back_y(n);
        CHECK(blob[10 + n * 18 + 9 + 5] == static_cast<uint8_t>(y & 0xff));
        CHECK(blob[10 + n * 18 + 9 + 6] == static_cast<uint8_t>(y >> 8));
        // Trailing rows zeroed (no stale rows when switching to a shorter page).
        for (unsigned r = n + 1; r < 12; ++r) {
            for (unsigned i = 0; i < 18; ++i) {
                CHECK(blob[10 + r * 18 + i] == 0);
            }
        }
        CHECK(menu_page_row(c, n) == nullptr); // BACK is not a settings row
        CHECK(menu_page_row(c, 11) == nullptr);
    }
    CHECK(menu_page(3) == nullptr);
    CHECK(hex(menu_page_screen(99).data(), 226) == hex(menu_page_screen(0).data(), 226));
    // BACK-y formula pins (127 + 30*n + 8): no overlap with the stack.
    CHECK(menu_back_y(6) == 315);
    CHECK(menu_back_y(3) == 225);
    CHECK(menu_back_y(5) == 285);
    CHECK(menu_back_y(8) == 375);
    CHECK(menu_back_y(7) == 345);
}

void test_page_table() {
    // Hub links map 1:1 to pages; titles reuse the link keys.
    for (unsigned r = 0; r < 3; ++r) {
        const MenuRowDef* link = menu_hub_row(r);
        CHECK(link != nullptr && link->kind == MenuRowKind::Link);
        CHECK(link->category == r);
        CHECK(std::string(link->gxt) == menu_page(r)->title_gxt);
    }
    for (unsigned r = 3; r < 7; ++r) {
        CHECK(menu_hub_row(r)->kind != MenuRowKind::Link);
    }
    // Row GXT keys are unique across hub and all pages (ma_menu_text only
    // sees the key string, never the screen/row).
    std::set<std::string> keys;
    for (unsigned r = 0; r < 7; ++r) {
        keys.insert(menu_hub_row(r)->gxt);
    }
    for (unsigned c = 0; c < menu_page_count(); ++c) {
        for (unsigned r = 0; r < menu_page(c)->nrows; ++r) {
            keys.insert(menu_page_row(c, r)->gxt);
        }
    }
    CHECK(keys.size() == 7 + 8 + 3 + 6);
    // Key lookup serves every row key; unknown keys (incl. the hub title)
    // fall through to the original CText::Get.
    for (const auto& k : keys) {
        const MenuRowDef* found = menu_find_row(k);
        CHECK(found != nullptr && std::string(found->gxt) == k);
    }
    CHECK(menu_find_row("MA_MOD") == nullptr);
    CHECK(menu_find_row("FEDS_TB") == nullptr);
    CHECK(menu_find_row("NOPE") == nullptr);
    // Active category starts at GRAPHICS (manifest default poke), clamps OOB.
    CHECK(menu_active_category() == 0);
    menu_set_active_category(2);
    CHECK(menu_active_category() == 2);
    menu_set_active_category(99);
    CHECK(menu_active_category() == 2);
    menu_set_active_category(0);
    CHECK(menu_active_category() == 0);
}

// Schema excerpt copied from mods/settings.yaml (types, choices, defaults).
constexpr std::string_view kSchema = R"yaml(- key: upscale.mode
  type: choice
  default: native
  choices: [native, bilinear, bicubic, fsr1, sgsr1]
  title: "Upscaling"
- key: upscale.scale
  type: number
  default: 1.0
  min: 0.5
  max: 1.0
  step: 0.01
  title: "Render scale"
- key: upscale.sharpness
  type: number
  default: 1.0
  min: 0.0
  max: 2.0
  step: 0.1
  title: "Upscaling sharpness"
- key: graphics.aa_mode
  type: choice
  default: off
  choices: [off, fxaa]
  title: "Anti-aliasing"
- key: silentpatch.frame_limit
  type: choice
  default: 30
  choices: [30, 60, uncapped]
  title: "Frame limit"
- key: highfps.wheel_friction
  type: bool
  default: false
  title: "High-FPS fix: wheel friction"
- key: highfps.swimming
  type: bool
  default: false
  title: "High-FPS fix: swimming"
- key: diagnostics.fps_counter
  type: bool
  default: true
  title: "FPS counter"
- key: graphics.preset
  type: choice
  default: custom
  choices: [classic, battery, low, medium, high, ultra, performance, custom]
  title: "Graphics preset"
- key: graphics.aniso
  type: choice
  default: 1
  choices: [1, 2, 4, 8, 16]
  title: "Anisotropic filtering"
- key: graphics.trilinear
  type: bool
  default: false
  title: "Trilinear filtering"
- key: graphics.texture_quality
  type: choice
  default: full
  choices: [full, balanced, performance]
  title: "Texture quality"
- key: graphics.vegetation
  type: number
  default: 1.0
  min: 0.5
  max: 1.5
  step: 0.25
  title: "Vegetation distance"
- key: graphics.reflections
  type: choice
  default: game
  choices: [game, 512, 1024, 2048]
  title: "Mirror reflections"
- key: effects.upside_down_screen
  type: bool
  default: false
  title: "Upside-down screen"
- key: widescreen.fov_factor
  type: number
  default: 1.0
  min: 0.5
  max: 2.0
  step: 0.05
  title: "Field of view"
- key: threading.async_textures
  type: bool
  default: true
  title: "Parallel texture decoding"
- key: threading.render_thread
  type: bool
  default: false
  title: "Render thread"
- key: memory.streaming_budget_mb
  type: number
  default: 512
  min: 64
  max: 768
  step: 64
  title: "Streaming memory (MB)"
- key: graphics.renderer
  type: choice
  default: opengl
  choices: [opengl, vulkan]
  title: "Graphics API"
)yaml";

void test_row_cycles() {
    // Static-lifetime schema: Values only keeps a pointer to it.
    static auto schema_storage = ma::settings::parse_schema(kSchema, "settings.yaml");
    CHECK(schema_storage.has_value());
    ma::settings::Values values(&*schema_storage);
    CHECK(values.generation() == 0);

    // Hub link rows never apply (the hook switches screens instead).
    for (unsigned r = 0; r < 3; ++r) {
        CHECK(!menu_apply_row(values, r));
    }
    CHECK(values.generation() == 0);

    // Hub most-used rows: frame limit 30 -> 60 (row 3), fps toggle (row 4),
    // AA off -> fxaa (row 5).
    CHECK(menu_apply_row(values, 3));
    CHECK(values.choice("silentpatch.frame_limit") == "60");
    CHECK(menu_row_text(values, *menu_hub_row(3)) == "FRAME LIMIT: 60");
    CHECK(menu_apply_row(values, 4));
    CHECK(!values.flag("diagnostics.fps_counter"));
    CHECK(menu_row_text(values, *menu_hub_row(4)) == "FPS COUNTER: OFF");
    CHECK(menu_apply_row(values, 5));
    CHECK(values.choice("graphics.aa_mode") == "fxaa");
    CHECK(menu_row_text(values, *menu_hub_row(5)) == "AA: FXAA");

    // GRAPHICS page: preset custom -> classic, aniso 1 -> 2, trilinear on,
    // textures full -> balanced, vegetation 1.0 -> 1.25, mirrors game -> 512.
    CHECK(menu_apply_page_row(values, 0, 0));
    CHECK(values.choice("graphics.preset") == "classic");
    CHECK(menu_row_text(values, *menu_page_row(0, 0)) == "PRESET: CLASSIC");
    CHECK(menu_apply_page_row(values, 0, 1));
    CHECK(values.choice("graphics.aniso") == "2");
    CHECK(menu_row_text(values, *menu_page_row(0, 1)) == "ANISO: 2");
    CHECK(menu_apply_page_row(values, 0, 2));
    CHECK(values.flag("graphics.trilinear"));
    CHECK(menu_row_text(values, *menu_page_row(0, 2)) == "TRILINEAR: ON");
    CHECK(menu_apply_page_row(values, 0, 3));
    CHECK(values.choice("graphics.texture_quality") == "balanced");
    CHECK(menu_row_text(values, *menu_page_row(0, 3)) == "TEXTURES: BALANCED");
    CHECK(menu_apply_page_row(values, 0, 4));
    CHECK(values.raw("graphics.vegetation") == "1.25");
    CHECK(menu_row_text(values, *menu_page_row(0, 4)) == "VEGETATION: 1.25");
    CHECK(menu_apply_page_row(values, 0, 5));
    CHECK(values.choice("graphics.reflections") == "512");
    CHECK(menu_row_text(values, *menu_page_row(0, 5)) == "MIRRORS: 512 (R)");
    CHECK(menu_apply_page_row(values, 0, 6));
    CHECK(values.flag("effects.upside_down_screen"));
    CHECK(menu_row_text(values, *menu_page_row(0, 6)) == "UPSIDE DOWN: ON");
    // FOV 1.0 -> 1.25 (restart note: the widescreen layer caches the factor
    // once per process).
    CHECK(menu_apply_page_row(values, 0, 7));
    CHECK(values.raw("widescreen.fov_factor") == "1.25");
    CHECK(menu_row_text(values, *menu_page_row(0, 7)) == "FOV: 1.25 (R)");

    // UPSCALING page rows.
    CHECK(menu_apply_page_row(values, 1, 0));
    CHECK(values.choice("upscale.mode") == "bilinear");
    CHECK(menu_row_text(values, *menu_page_row(1, 0)) == "UPSCALING: BILINEAR");
    CHECK(menu_apply_page_row(values, 1, 1));
    CHECK(values.raw("upscale.scale") == "0.77");
    CHECK(menu_row_text(values, *menu_page_row(1, 1)) == "RENDER SCALE: 0.77 ULTRA QUALITY");
    CHECK(menu_apply_page_row(values, 1, 2));
    CHECK(values.raw("upscale.sharpness") == "1.5");

    // PERFORMANCE page rows.
    CHECK(menu_apply_page_row(values, 2, 0));
    CHECK(values.flag("highfps.wheel_friction"));
    CHECK(menu_apply_page_row(values, 2, 1));
    CHECK(values.flag("highfps.swimming"));
    CHECK(menu_apply_page_row(values, 2, 2));
    CHECK(!values.flag("threading.async_textures"));
    CHECK(menu_row_text(values, *menu_page_row(2, 2)) == "PARALLEL TEX: OFF");
    CHECK(menu_apply_page_row(values, 2, 3));
    CHECK(values.flag("threading.render_thread"));
    CHECK(menu_row_text(values, *menu_page_row(2, 3)) == "RENDER THREAD: ON (R)");
    CHECK(menu_apply_page_row(values, 2, 4));
    CHECK(values.raw("memory.streaming_budget_mb") == "576");
    CHECK(menu_row_text(values, *menu_page_row(2, 4)) == "STREAMING (MB): 576");

    // Direction: left cycles backwards and wraps; aniso 2 -> 1, preset
    // classic -> custom (wraps to last), vegetation direction holds.
    uint64_t gen = values.generation();
    {
        std::string next;
        CHECK(menu_cycle_value(values, *menu_page_row(0, 1), next, -1));
        CHECK(next == "1");
        std::string fwd;
        CHECK(menu_cycle_value(values, *menu_page_row(0, 1), fwd, +1));
        CHECK(next != fwd);
        CHECK(menu_cycle_value(values, *menu_page_row(0, 0), next, -1));
        CHECK(next == "custom");
        CHECK(menu_cycle_value(values, *menu_page_row(0, 4), next, -1));
        CHECK(next == "1.0");
        // FOV 1.25 -> 1.0 backwards. Left/right on link rows never applies.
        CHECK(menu_cycle_value(values, *menu_page_row(0, 7), next, -1));
        CHECK(next == "1.0");
        // Left/right on link rows never applies.
        CHECK(!menu_cycle_value(values, *menu_hub_row(0), next, -1));
        CHECK(!menu_cycle_value(values, *menu_hub_row(0), next, +1));
    }
    // BACK row and out-of-range rows apply nothing.
    CHECK(!menu_apply_row(values, 6, -1)); // RESTORE only acts on accept
    CHECK(!menu_apply_row(values, 6, +1));
    CHECK(!menu_apply_row(values, 7));
    CHECK(!menu_apply_row(values, 8));
    CHECK(!menu_apply_row(values, 11));
    CHECK(!menu_apply_page_row(values, 0, 10));
    CHECK(!menu_apply_page_row(values, 1, 3));
    CHECK(!menu_apply_page_row(values, 3, 0));
    CHECK(values.generation() == gen);
}

void test_labels() {
    // Every label of every hub/page row fits 26 chars ("LABEL: VALUE") for
    // every possible value — except the two M2 upscale labels, which stay
    // byte-identical to the device-validated hub. Restart-required rows
    // carry " (R)"; links and RESTORE are bare bases. Also collects the
    // distinct label count for the guest-literal cache bound (128).
    static auto schema_storage = ma::settings::parse_schema(kSchema, "settings.yaml");
    CHECK(schema_storage.has_value());
    ma::settings::Values values(&*schema_storage);
    std::set<std::string> distinct;
    const auto check_row = [&](const MenuRowDef& row) {
        const ma::settings::Spec* spec = values.schema()->find(row.setting);
        if (row.kind == MenuRowKind::Link || row.kind == MenuRowKind::Restore) {
            const std::string text = menu_row_text(values, row);
            CHECK(text == row.base);
            distinct.insert(text);
            return;
        }
        CHECK(spec != nullptr);
        if (!spec) {
            return;
        }
        std::vector<std::string> probe;
        if (row.kind == MenuRowKind::Bool) {
            probe = {"true", "false"};
        } else if (row.kind == MenuRowKind::SchemaChoice) {
            probe = spec->choices;
        } else {
            for (size_t i = 0; i < row.npresets; ++i) {
                probe.emplace_back(row.presets[i]);
            }
        }
        CHECK(!probe.empty());
        for (const auto& want : probe) {
            CHECK(values.set(row.setting, want).has_value());
            const std::string text = menu_row_text(values, row);
            distinct.insert(text);
            const bool legacy_long = std::string(row.gxt) == "MA_UPS" || std::string(row.gxt) == "MA_USH";
            if (!legacy_long) {
                CHECK(text.size() <= 26);
            }
            const bool expect_r = row.restart;
            const bool has_r = text.size() >= 4 && text.substr(text.size() - 4) == " (R)";
            CHECK(has_r == expect_r);
        }
    };
    for (unsigned r = 0; r < 7; ++r) {
        check_row(*menu_hub_row(r));
    }
    for (unsigned c = 0; c < menu_page_count(); ++c) {
        for (unsigned r = 0; r < menu_page(c)->nrows; ++r) {
            check_row(*menu_page_row(c, r));
        }
    }
    CHECK(distinct.size() <= 128);
    std::fprintf(stderr, "[test] distinct menu labels: %zu\n", distinct.size());
}

void test_restore_defaults() {
    static auto schema_storage = ma::settings::parse_schema(kSchema, "settings.yaml");
    CHECK(schema_storage.has_value());
    ma::settings::Values values(&*schema_storage);
    CHECK(menu_apply_row(values, 3)); // frame limit 60
    CHECK(menu_apply_page_row(values, 0, 0)); // preset classic
    CHECK(menu_apply_page_row(values, 0, 5)); // mirrors 512
    CHECK(menu_apply_page_row(values, 1, 1)); // scale 0.77
    CHECK(menu_apply_page_row(values, 2, 3)); // render thread on
    CHECK(menu_apply_row(values, 4)); // fps off
    CHECK(menu_apply_page_row(values, 0, 7)); // fov 1.25
    CHECK(!values.is_default("graphics.preset"));
    uint64_t gen = values.generation();
    CHECK(menu_apply_row(values, 6)); // restore (row 6)
    CHECK(values.generation() == gen + 20); // 3 hub + 8 + 3 + 6 settings keys
    CHECK(values.is_default("graphics.preset"));
    CHECK(values.is_default("upscale.scale"));
    CHECK(values.is_default("threading.render_thread"));
    CHECK(values.is_default("silentpatch.frame_limit"));
    CHECK(values.is_default("diagnostics.fps_counter"));
    CHECK(values.is_default("graphics.aa_mode"));
    CHECK(values.is_default("widescreen.fov_factor"));
    CHECK(values.flag("diagnostics.fps_counter")); // schema default true
    CHECK(menu_row_text(values, *menu_hub_row(4)) == "FPS COUNTER: ON");
}

void test_missing_key_is_safe() {
    // A row whose key is absent from the schema (e.g. a future page row
    // before its schema lands) applies nothing, bumps no generation, and
    // labels as "--" instead of throwing. Links never apply either.
    static constexpr const char* kHudSchema = R"yaml(- key: diagnostics.fps_counter
  type: bool
  default: true
  title: "FPS counter"
)yaml";
    static auto schema_storage = ma::settings::parse_schema(kHudSchema, "settings.yaml");
    CHECK(schema_storage.has_value());
    ma::settings::Values values(&*schema_storage);
    CHECK(!menu_apply_row(values, 3)); // frame limit missing
    CHECK(!menu_apply_page_row(values, 0, 0, +1)); // preset missing
    CHECK(!menu_apply_row(values, 0)); // link: never applies
    CHECK(values.generation() == 0);
    CHECK(menu_row_text(values, *menu_page_row(0, 0)) == "PRESET: --");
    CHECK(menu_row_text(values, *menu_hub_row(0)) == "GRAPHICS");
    // Failed sets leave the value and the counter alone.
    CHECK(!values.set("diagnostics.fps_counter", "maybe").has_value());
    CHECK(values.flag("diagnostics.fps_counter"));
    CHECK(values.generation() == 0);
}

void test_save_round_trip() {
    static auto schema_storage = ma::settings::parse_schema(kSchema, "settings.yaml");
    CHECK(schema_storage.has_value());
    ma::settings::Values values(&*schema_storage);
    CHECK(menu_apply_row(values, 4));
    CHECK(menu_apply_row(values, 3));
    CHECK(menu_apply_page_row(values, 0, 5));
    CHECK(menu_apply_page_row(values, 2, 4));
    CHECK(values.generation() == 4);
    auto path = std::filesystem::temp_directory_path() / "menu_frontend_test_settings.conf";
    auto saved = ma::settings::save_values(path, values);
    CHECK(saved.has_value());
    if (!saved) {
        return;
    }
    auto reloaded = ma::settings::load_values(path, *schema_storage);
    CHECK(reloaded.has_value());
    if (!reloaded) {
        return;
    }
    CHECK(!reloaded->flag("diagnostics.fps_counter"));
    CHECK(reloaded->choice("silentpatch.frame_limit") == "60");
    CHECK(reloaded->choice("graphics.reflections") == "512");
    CHECK(reloaded->raw("memory.streaming_budget_mb") == "576");
    CHECK(reloaded->raw("upscale.scale") == "1.0"); // untouched default round-trips
    CHECK(reloaded->generation() == schema_storage->specs.size()); // serialize writes every key
    std::error_code ec;
    CHECK(!std::filesystem::exists(std::filesystem::path(path.string() + ".tmp"), ec));
    std::filesystem::remove(path, ec);
    CHECK(!ec);
}

void test_settings_file_registry() {
    CHECK(ma::settings::settings_file().empty());
    auto path = std::filesystem::temp_directory_path() / "mod-settings.yaml";
    ma::settings::set_settings_file(path);
    CHECK(ma::settings::settings_file() == path);
    ma::settings::set_settings_file({});
    CHECK(ma::settings::settings_file().empty());
}

} // namespace

int main() {
    test_screen_table();
    test_page_blobs();
    test_page_table();
    test_row_cycles();
    test_labels();
    test_restore_defaults();
    test_missing_key_is_safe();
    test_save_round_trip();
    test_settings_file_registry();
    return ma::test::finish("menu_frontend");
}
