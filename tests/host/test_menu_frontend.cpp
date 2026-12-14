// Linux ctest for the native menu frontend (MENU-M3 + VULKAN DRIVERS page):
// - the hub screen-table builder produces exactly the bytes shipped in
//   manifest/menu-frontend.yaml (header + 8 hub rows + BACK + 1 zero row, and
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
// - the VULKAN DRIVERS page cycles/applies/removes/restores packages in a
//   temporary vkdrivers dir (system only, 2 packages, quarantined package,
//   remove active), fires the import request, warns when a custom driver is
//   saved while the renderer is not vulkan, and keeps every label <= 26 chars;
// - every label ("LABEL: VALUE") fits 26 chars for every possible value
//   (except the two device-validated M2 upscale labels, pinned as-is) and
//   the distinct label count fits the guest-literal cache bound;
// - the runtime settings saver round-trips values to disk, the generation
//   counter bumps on every successful set(), and the settings-file registry
//   stores what startup registers.
// The logic lives in host/src/native/menu_frontend.cpp, compiled here with
// MENU_FRONTEND_LOGIC_ONLY so the test needs no guest memory, no remill
// headers and no host libraries (same pattern as HIGHFPS_LOGIC_ONLY).
// driver_manager.cpp is linked for the package scan (pure C++, no Vulkan).

#include "check.hpp"

#include "macandreas/settings.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace ma::host::native {

enum class MenuRowKind : uint8_t {
    Bool,
    SchemaChoice,
    NumberPreset,
    Restore,
    Link,
    DriverSelect,
    DriverVersion,
    DriverVendor,
    DriverState,
    DriverRestore,
    DriverImport,
    DriverRemove,
    DriverRenderer
};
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
struct DriverEntry {
    std::string id;
    std::string version;
    std::string vendor;
    bool quarantined = false;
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
void menu_set_driver_root(std::string root);
std::string menu_driver_root();
void menu_driver_refresh();
const std::vector<DriverEntry>& menu_driver_entries();
std::string menu_driver_saved();
std::string menu_driver_highlight();
bool menu_move_driver_highlight(int dir);
bool menu_apply_driver_select(ma::settings::Values& v);
bool menu_restore_driver();
bool menu_remove_driver();
bool menu_consume_import_request();
std::string menu_quarantine_base(std::string_view name);
std::string menu_trunc_upper(std::string_view s, size_t n);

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
          "2d4d415f43564400000c0700000000000100"
          "2d4d415f46524c00000c0700000000000100"
          "2d4d415f46505300000c0700000000000100"
          "2d4d415f41414d00000c0700000000000100"
          "2d4d415f52535400000c0700000000000100"
          "02464544535f5442000b1b00400177010300"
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
    // The manifest poke must be exactly one 226-byte screen record: a longer
    // one spills into screen 9 (Load Game) and zeroes its title, parent and
    // start row (no cursor, X ignored, BACK -> screen 0). Pin the shipped
    // bytes to the builder, length included.
    {
        std::ifstream f(MA_MANIFEST_DIR "/menu-frontend.yaml");
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        size_t at = text.find("- addr: 0x008ce718");
        CHECK(at != std::string::npos);
        size_t b0 = text.find("bytes: \"", at);
        CHECK(b0 != std::string::npos);
        b0 += 8;
        size_t b1 = text.find('"', b0);
        CHECK(text.substr(b0, b1 - b0) == hex(gfx.data(), gfx.size()));
    }
    // Structural pins (independent of the literals above): MA_MOD title,
    // parent 27, start 0; rows 0-7 action 45; row 8 action 2 BACK named
    // FEDS_TB with target 27; row 9 zeroed.
    CHECK(screen[8] == 27 && screen[9] == 0);
    for (unsigned r = 0; r < 8; ++r) {
        CHECK(screen[10 + r * 18] == 45);
        CHECK(menu_hub_row(r) != nullptr);
    }
    CHECK(menu_hub_row(8) == nullptr); // BACK is not a settings row
    CHECK(screen[10 + 8 * 18] == 2);
    CHECK(std::string(reinterpret_cast<const char*>(screen.data() + 10 + 8 * 18 + 1), 7) == "FEDS_TB");
    CHECK(screen[10 + 8 * 18 + 9 + 1] == 27 && link[9 + 1] == 7);
    for (unsigned i = 0; i < 18; ++i) {
        CHECK(screen[10 + 9 * 18 + i] == 0); // row 9 spare, zeroed
    }
    // Row-name pins: every hub row key is served by ma_menu_text.
    const char* names[] = {"MA_CGR", "MA_CUP", "MA_CPF", "MA_CVD", "MA_FRL", "MA_FPS", "MA_AAM", "MA_RST"};
    for (unsigned r = 0; r < 8; ++r) {
        CHECK(std::string(reinterpret_cast<const char*>(screen.data() + 10 + r * 18 + 1), 6) ==
              std::string(names[r], 6));
        CHECK(std::string(menu_hub_row(r)->gxt) == names[r]);
    }
    // Independence pins: the row tails are byte copies of the vanilla
    // ON/OFF-row tail (FED_WIS, screen 27 row 2 @0x8CF800) and the vanilla
    // back-row tail (screen 27 row 7 @0x8CF866); the link tail copies FED_ADV
    // (screen 4 row 6 @0x8CE406). Row 0 anchors the list at (57,127)
    // (0x39, 0x7f); rows 1-6 auto-stack. MODERN and BACK occupy rows 7/8.
    const std::string wis = "1a4645445f574953000c1b00000000000100";
    const std::string adv = "054645445f414456000b1b00400140010300";
    const std::string bak = "02464544535f5442000b0400400168010300";
    CHECK(hex(screen.data() + 10 + 9, 9) == wis.substr(18, 2) + "07" + "0039007f000100");
    CHECK(hex(screen.data() + 10 + 18 + 9, 9) == wis.substr(18, 2) + "07" + wis.substr(22));
    // BACK row: the vanilla back-row tail with y moved 360 -> 375 (0x0177)
    // for 8 content rows (127 + 30*8 + 8).
    CHECK(menu_back_y(7) == 345);
    CHECK(menu_back_y(8) == 375);
    CHECK(hex(screen.data() + 10 + 8 * 18 + 9, 9) ==
          bak.substr(18, 2) + "1b" + bak.substr(22, 6) + "7701" + bak.substr(32));
    // Link row: FED_ADV's tail retargeted to 7 with y moved 320 -> 345;
    // row 8: vanilla BACK with y 360 -> 385.
    CHECK(hex(link.data() + 9, 9) == adv.substr(18, 2) + "07" + adv.substr(22, 6) + "5901" + adv.substr(32));
    CHECK(hex(link.data() + 18, 18) == bak.substr(0, 28) + "8101" + bak.substr(32));
}

void test_page_blobs() {
    // Every category page: 226-byte record, title key, parent hub (7), start
    // 0, action-45 settings rows with screen-8 tails, BACK to the hub with
    // the formula y, zeroed rest. Unknown categories clamp to GRAPHICS.
    const unsigned nrows[] = {8, 3, 9, 8};
    const char* titles[] = {"MA_CGR", "MA_CUP", "MA_CPF", "MA_CVD"};
    CHECK(menu_page_count() == 4);
    for (unsigned c = 0; c < 4; ++c) {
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
    CHECK(menu_page(4) == nullptr);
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
    for (unsigned r = 0; r < 4; ++r) {
        const MenuRowDef* link = menu_hub_row(r);
        CHECK(link != nullptr && link->kind == MenuRowKind::Link);
        CHECK(link->category == r);
        CHECK(std::string(link->gxt) == menu_page(r)->title_gxt);
    }
    for (unsigned r = 4; r < 8; ++r) {
        CHECK(menu_hub_row(r)->kind != MenuRowKind::Link);
    }
    // Row GXT keys are unique across hub and all pages (ma_menu_text only
    // sees the key string, never the screen/row).
    std::set<std::string> keys;
    for (unsigned r = 0; r < 8; ++r) {
        keys.insert(menu_hub_row(r)->gxt);
    }
    for (unsigned c = 0; c < menu_page_count(); ++c) {
        for (unsigned r = 0; r < menu_page(c)->nrows; ++r) {
            keys.insert(menu_page_row(c, r)->gxt);
        }
    }
    CHECK(keys.size() == 8 + 8 + 3 + 9 + 8);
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
    menu_set_active_category(3);
    CHECK(menu_active_category() == 3);
    menu_set_active_category(99);
    CHECK(menu_active_category() == 3);
    menu_set_active_category(0);
    CHECK(menu_active_category() == 0);
}

// Schema excerpt copied from mods/settings.yaml (types, choices, defaults).
constexpr std::string_view kSchema = R"yaml(- key: upscale.mode
  type: choice
  default: native
  choices: [native, bilinear, bicubic, fsr1, sgsr1, sgsr2, armasr]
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
  default: 60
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
  default: vulkan
  choices: [opengl, vulkan]
  title: "Graphics API"
- key: input.touch_controls
  type: choice
  default: auto
  choices: [auto, on, off]
  title: "Touch controls"
- key: input.touch_size
  type: number
  default: 1.0
  min: 0.75
  max: 1.5
  step: 0.05
  title: "Touch size"
- key: input.touch_opacity
  type: number
  default: 0.7
  min: 0.25
  max: 1.0
  step: 0.05
  title: "Touch opacity"
)yaml";

void test_row_cycles() {
    // Static-lifetime schema: Values only keeps a pointer to it.
    static auto schema_storage = ma::settings::parse_schema(kSchema, "settings.yaml");
    CHECK(schema_storage.has_value());
    ma::settings::Values values(&*schema_storage);
    CHECK(values.generation() == 0);

    // Hub link rows never apply (the hook switches screens instead).
    for (unsigned r = 0; r < 4; ++r) {
        CHECK(!menu_apply_row(values, r));
    }
    CHECK(values.generation() == 0);

    // Hub most-used rows: frame limit 60 -> uncapped (row 4), fps toggle (row 5),
    // AA off -> fxaa (row 6).
    CHECK(menu_apply_row(values, 4));
    CHECK(values.choice("silentpatch.frame_limit") == "uncapped");
    CHECK(menu_row_text(values, *menu_hub_row(4)) == "FRAME LIMIT: UNCAPPED");
    CHECK(menu_apply_row(values, 5));
    CHECK(!values.flag("diagnostics.fps_counter"));
    CHECK(menu_row_text(values, *menu_hub_row(5)) == "FPS COUNTER: OFF");
    CHECK(menu_apply_row(values, 6));
    CHECK(values.choice("graphics.aa_mode") == "fxaa");
    CHECK(menu_row_text(values, *menu_hub_row(6)) == "AA: FXAA");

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

    // PERFORMANCE touch rows: TOUCH auto -> on, SIZE 1 -> 1.25, OPACITY
    // 0.55 -> 0.7. Labels fit the 26-char pin (checked for all rows below).
    CHECK(menu_apply_page_row(values, 2, 6));
    CHECK(values.choice("input.touch_controls") == "on");
    CHECK(menu_row_text(values, *menu_page_row(2, 6)) == "TOUCH: ON");
    CHECK(menu_apply_page_row(values, 2, 7));
    CHECK(values.raw("input.touch_size") == "1.25");
    CHECK(menu_row_text(values, *menu_page_row(2, 7)) == "TOUCH SIZE: 1.25");
    CHECK(menu_apply_page_row(values, 2, 8));
    CHECK(values.raw("input.touch_opacity") == "0.85");
    CHECK(menu_row_text(values, *menu_page_row(2, 8)) == "TOUCH OPACITY: 0.85");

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
    CHECK(!menu_apply_row(values, 7, -1)); // RESTORE only acts on accept
    CHECK(!menu_apply_row(values, 7, +1));
    CHECK(!menu_apply_row(values, 8));
    CHECK(!menu_apply_row(values, 9));
    CHECK(!menu_apply_row(values, 11));
    CHECK(!menu_apply_page_row(values, 0, 10));
    CHECK(!menu_apply_page_row(values, 1, 3));
    CHECK(!menu_apply_page_row(values, 2, 9));  // BACK row of the 9-row PERFORMANCE page
    CHECK(!menu_apply_page_row(values, 2, 10));
    CHECK(!menu_apply_page_row(values, 4, 0));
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
        if (row.kind == MenuRowKind::Link || row.kind == MenuRowKind::Restore ||
            row.kind == MenuRowKind::DriverImport) {
            const std::string text = menu_row_text(values, row);
            CHECK(text == row.base);
            distinct.insert(text);
            return;
        }
        if (row.kind == MenuRowKind::DriverSelect || row.kind == MenuRowKind::DriverVersion ||
            row.kind == MenuRowKind::DriverVendor || row.kind == MenuRowKind::DriverState ||
            row.kind == MenuRowKind::DriverRestore || row.kind == MenuRowKind::DriverRemove) {
            // Probed per highlight against a fixture in test_driver_page;
            // here just the current highlight (system-only without a root).
            const std::string text = menu_row_text(values, row);
            distinct.insert(text);
            CHECK(text.size() <= 26);
            return;
        }
        CHECK(spec != nullptr);
        if (!spec) {
            return;
        }
        std::vector<std::string> probe;
        if (row.kind == MenuRowKind::Bool) {
            probe = {"true", "false"};
        } else if (row.kind == MenuRowKind::SchemaChoice || row.kind == MenuRowKind::DriverRenderer) {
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
    for (unsigned r = 0; r < 8; ++r) {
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
    CHECK(menu_apply_row(values, 4)); // frame limit uncapped
    CHECK(menu_apply_page_row(values, 0, 0)); // preset classic
    CHECK(menu_apply_page_row(values, 0, 5)); // mirrors 512
    CHECK(menu_apply_page_row(values, 1, 1)); // scale 0.77
    CHECK(menu_apply_page_row(values, 2, 3)); // render thread on
    CHECK(menu_apply_row(values, 5)); // fps off
    CHECK(menu_apply_page_row(values, 0, 7)); // fov 1.25
    CHECK(!values.is_default("graphics.preset"));
    uint64_t gen = values.generation();
    CHECK(menu_apply_row(values, 7)); // restore (row 7)
    CHECK(values.generation() == gen + 24); // 3 hub + 8 + 3 + 9 + 1 (driver-page RENDERER) settings keys
    CHECK(values.is_default("graphics.preset"));
    CHECK(values.is_default("upscale.scale"));
    CHECK(values.is_default("threading.render_thread"));
    CHECK(values.is_default("silentpatch.frame_limit"));
    CHECK(values.is_default("diagnostics.fps_counter"));
    CHECK(values.is_default("graphics.aa_mode"));
    CHECK(values.is_default("widescreen.fov_factor"));
    CHECK(values.is_default("graphics.renderer"));
    CHECK(values.flag("diagnostics.fps_counter")); // schema default true
    CHECK(menu_row_text(values, *menu_hub_row(5)) == "FPS COUNTER: ON");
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
    menu_set_driver_root(""); // deterministic: system-only snapshot, no env/root leak
    CHECK(!menu_apply_row(values, 4)); // frame limit missing
    CHECK(!menu_apply_page_row(values, 0, 0, +1)); // preset missing
    CHECK(!menu_apply_row(values, 0)); // link: never applies
    CHECK(values.generation() == 0);
    CHECK(menu_row_text(values, *menu_page_row(0, 0)) == "PRESET: --");
    CHECK(menu_row_text(values, *menu_hub_row(0)) == "GRAPHICS");
    // Driver page without its schema key: the RENDERER row labels "--" and
    // applies nothing; IMPORT needs no settings key and pends the UI request.
    CHECK(menu_row_text(values, *menu_page_row(3, 7)) == "RENDERER: --");
    CHECK(!menu_apply_page_row(values, 3, 7));
    CHECK(menu_row_text(values, *menu_page_row(3, 0)) == "DRIVER: SYSTEM* (R)");
    CHECK(menu_apply_page_row(values, 3, 5)); // IMPORT DRIVER...
    CHECK(menu_consume_import_request());
    CHECK(!menu_consume_import_request());
    CHECK(values.generation() == 0);
    // Failed sets leave the value and the counter alone.
    CHECK(!values.set("diagnostics.fps_counter", "maybe").has_value());
    CHECK(values.flag("diagnostics.fps_counter"));
    CHECK(values.generation() == 0);
}

static void drv_write(const std::string& path, const std::string& s) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << s;
}

// Minimal 64-bit LE AArch64 ELF (the arch check reads e_ident only).
static void drv_fake_elf(const std::string& path) {
    unsigned char e[128] = {};
    e[0] = 0x7f;
    e[1] = 'E';
    e[2] = 'L';
    e[3] = 'F';
    e[4] = 2; // 64-bit
    e[5] = 1; // LE
    e[6] = 1; // version
    e[18] = 183; // EM_AARCH64 lo
    e[19] = 0;
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<char*>(e), sizeof(e));
}

static void drv_make_pkg(const std::string& root, const std::string& id, const std::string& vendor,
                         const std::string& drvver) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(root) / id, ec);
    drv_write(root + "/" + id + "/meta.json",
              "{\"name\":\"" + id + " driver\",\"description\":\"test\",\"author\":\"t\","
              "\"packageVersion\":\"1\",\"vendor\":\"" + vendor + "\","
              "\"driverVersion\":\"" + drvver + "\",\"minApi\":30,"
              "\"libraryName\":\"libvulkan_test.so\"}");
    drv_fake_elf(root + "/" + id + "/libvulkan_test.so");
}

static std::string drv_read(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::string s;
    char c;
    while (f.get(c)) {
        s += c;
    }
    return s;
}

void test_driver_page() {
    // VULKAN DRIVERS page (category 3) against a temporary vkdrivers dir:
    // system only, installed packages, quarantine/restore, remove active,
    // import request, renderer coupling, 26-char labels.
    static auto schema_storage = ma::settings::parse_schema(kSchema, "settings.yaml");
    CHECK(schema_storage.has_value());
    ma::settings::Values values(&*schema_storage);
    const std::string tmp =
        (std::filesystem::temp_directory_path() /
         ("menu-drv-test-" + std::to_string(static_cast<unsigned long long>(::getpid()))))
            .string();
    const std::string root = tmp + "/vkdrivers";
    constexpr unsigned drv = 3; // VULKAN DRIVERS category

    // .bad suffix parsing (crash-loop guard names), no FS needed.
    CHECK(menu_quarantine_base("turnip-r8.bad") == "turnip-r8");
    CHECK(menu_quarantine_base("turnip-r8.bad.2") == "turnip-r8");
    CHECK(menu_quarantine_base("turnip-r8.bad.17") == "turnip-r8");
    CHECK(menu_quarantine_base("turnip-r8") == "");
    CHECK(menu_quarantine_base("system") == "");
    CHECK(menu_quarantine_base(".bad") == "");
    CHECK(menu_quarantine_base("x.bad.") == "");
    CHECK(menu_quarantine_base("x.bad.2y") == "");
    CHECK(menu_trunc_upper("turnip-r8", 13) == "TURNIP-R8");

    // Missing root: SYSTEM only; accept writes the selection file.
    menu_set_driver_root(root);
    {
        const auto& entries = menu_driver_entries();
        CHECK(entries.size() == 1 && entries[0].id == "system");
        CHECK(menu_driver_saved() == "system");
        CHECK(menu_driver_highlight() == "system");
        CHECK(!menu_move_driver_highlight(+1)); // single entry: no move
        const uint64_t gen = values.generation();
        CHECK(menu_apply_page_row(values, drv, 0));
        CHECK(menu_driver_saved() == "system");
        CHECK(drv_read(root + "/selected") == "system\n");
        CHECK(values.generation() == gen); // FS-only write, no settings touched
    }
    CHECK(menu_row_text(values, *menu_page_row(drv, 0)) == "DRIVER: SYSTEM* (R)");
    CHECK(menu_row_text(values, *menu_page_row(drv, 1)) == "VERSION: SYSTEM");
    CHECK(menu_row_text(values, *menu_page_row(drv, 2)) == "VENDOR: SYSTEM");
    CHECK(menu_row_text(values, *menu_page_row(drv, 3)) == "STATE: OK");
    CHECK(menu_row_text(values, *menu_page_row(drv, 4)) == "RESTORE: --");
    CHECK(menu_row_text(values, *menu_page_row(drv, 5)) == "IMPORT DRIVER...");
    CHECK(menu_row_text(values, *menu_page_row(drv, 6)) == "REMOVE: --");
    CHECK(menu_row_text(values, *menu_page_row(drv, 7)) == "RENDERER: VULKAN (R)");

    // Installed packages: alphabetical cycle order, wraps both ways.
    drv_make_pkg(root, "turnip-r8", "Mesa", "Vulkan 1.4.335");
    drv_make_pkg(root, "qcom-oem", "Qualcomm", "Vulkan 1.3.280");
    drv_make_pkg(root, "very-long-driver-name-for-test", "Mesa", "Vulkan 1.4.335.99-extra-long");
    menu_driver_refresh();
    {
        const auto& entries = menu_driver_entries();
        CHECK(entries.size() == 4);
        CHECK(entries[0].id == "system");
        CHECK(entries[1].id == "qcom-oem");
        CHECK(entries[2].id == "turnip-r8");
        CHECK(entries[3].id == "very-long-driver-name-for-test");
    }
    CHECK(menu_move_driver_highlight(+1)); // -> qcom-oem
    CHECK(menu_driver_highlight() == "qcom-oem");
    CHECK(menu_move_driver_highlight(+1)); // -> turnip-r8
    CHECK(menu_move_driver_highlight(+1)); // -> very-long-...
    CHECK(menu_move_driver_highlight(+1)); // wrap -> system
    CHECK(menu_driver_highlight() == "system");
    CHECK(menu_move_driver_highlight(-1)); // -> very-long-...
    CHECK(menu_driver_highlight() == "very-long-driver-name-for-test");
    // Long names truncate into the 26-char label budget.
    CHECK(menu_row_text(values, *menu_page_row(drv, 0)) == "DRIVER: VERY-LONG-DRI (R)");
    CHECK(menu_row_text(values, *menu_page_row(drv, 1)) == "VERSION: VULKAN 1.4.335.99");
    CHECK(menu_move_driver_highlight(+1)); // -> system
    CHECK(menu_move_driver_highlight(+1)); // -> qcom-oem
    CHECK(menu_row_text(values, *menu_page_row(drv, 0)) == "DRIVER: QCOM-OEM (R)");
    CHECK(menu_row_text(values, *menu_page_row(drv, 1)) == "VERSION: VULKAN 1.3.280");
    CHECK(menu_row_text(values, *menu_page_row(drv, 2)) == "VENDOR: QUALCOMM");

    // Accept applies the highlight and flips the renderer to vulkan.
    CHECK(values.set("graphics.renderer", "opengl").has_value());
    CHECK(menu_apply_page_row(values, drv, 0)); // highlight qcom-oem, accept
    CHECK(menu_driver_saved() == "qcom-oem");
    CHECK(menu_driver_highlight() == "qcom-oem");
    CHECK(drv_read(root + "/selected") == "qcom-oem\n");
    CHECK(values.choice("graphics.renderer") == "vulkan"); // auto-flip
    CHECK(menu_row_text(values, *menu_page_row(drv, 0)) == "DRIVER: QCOM-OEM* (R)");

    // Renderer warning while a custom driver is saved but inactive.
    CHECK(values.set("graphics.renderer", "opengl").has_value());
    CHECK(menu_row_text(values, *menu_page_row(drv, 7)) == "NEEDS RENDERER: VULKAN");
    CHECK(menu_apply_page_row(values, drv, 7)); // accept cycles forward
    CHECK(values.choice("graphics.renderer") == "vulkan");
    CHECK(menu_row_text(values, *menu_page_row(drv, 7)) == "RENDERER: VULKAN (R)");
    CHECK(menu_apply_page_row(values, drv, 7, -1)); // left cycles back
    CHECK(values.choice("graphics.renderer") == "opengl");
    CHECK(values.set("graphics.renderer", "vulkan").has_value());

    // Quarantine: simulate the crash-loop guard renaming the package away.
    {
        std::error_code ec;
        std::filesystem::rename(std::filesystem::path(root) / "turnip-r8",
                                std::filesystem::path(root) / "turnip-r8.bad", ec);
        CHECK(!ec);
    }
    menu_driver_refresh();
    {
        // Quarantined-only entries sort after the valid ones.
        const auto& entries = menu_driver_entries();
        CHECK(entries.size() == 4);
        CHECK(entries[3].id == "turnip-r8" && entries[3].quarantined);
    }
    CHECK(menu_move_driver_highlight(+1)); // qcom-oem -> very-long-...
    CHECK(menu_move_driver_highlight(+1)); // -> turnip-r8
    CHECK(menu_driver_highlight() == "turnip-r8");
    CHECK(menu_row_text(values, *menu_page_row(drv, 0)) == "DRIVER: TURNIP-R8 (R)");
    CHECK(menu_row_text(values, *menu_page_row(drv, 1)) == "VERSION: VULKAN 1.4.335");
    CHECK(menu_row_text(values, *menu_page_row(drv, 2)) == "VENDOR: MESA");
    CHECK(menu_row_text(values, *menu_page_row(drv, 3)) == "STATE: QUARANTINED");
    CHECK(menu_row_text(values, *menu_page_row(drv, 4)) == "RESTORE: TURNIP-R8");
    CHECK(menu_row_text(values, *menu_page_row(drv, 6)) == "REMOVE: TURNIP-R8");
    CHECK(!menu_apply_page_row(values, drv, 0)); // quarantined: cannot apply
    CHECK(!menu_apply_page_row(values, drv, 6)); // dir gone: cannot remove
    CHECK(std::filesystem::is_directory(std::filesystem::path(root) / "turnip-r8.bad"));
    CHECK(menu_apply_page_row(values, drv, 4)); // RESTORE
    CHECK(std::filesystem::is_directory(std::filesystem::path(root) / "turnip-r8"));
    CHECK(!std::filesystem::exists(std::filesystem::path(root) / "turnip-r8.bad"));
    CHECK(menu_row_text(values, *menu_page_row(drv, 3)) == "STATE: OK");
    CHECK(menu_apply_page_row(values, drv, 0)); // now applies
    CHECK(menu_driver_saved() == "turnip-r8");

    // Removing the active package falls back to SYSTEM.
    CHECK(menu_apply_page_row(values, drv, 6)); // REMOVE turnip-r8 (saved)
    CHECK(menu_driver_saved() == "system");
    CHECK(drv_read(root + "/selected") == "system\n");
    CHECK(menu_driver_highlight() == "system");
    CHECK(menu_driver_entries().size() == 3);
    CHECK(!menu_apply_page_row(values, drv, 6)); // REMOVE on SYSTEM: no-op
    CHECK(menu_row_text(values, *menu_page_row(drv, 6)) == "REMOVE: --");

    // IMPORT pends the UI request for the hook (no settings key touched).
    {
        const uint64_t gen = values.generation();
        CHECK(menu_apply_page_row(values, drv, 5));
        CHECK(menu_consume_import_request());
        CHECK(!menu_consume_import_request());
        CHECK(values.generation() == gen);
        CHECK(!menu_apply_page_row(values, drv, 5, +1)); // left/right: no-op
        CHECK(!menu_apply_page_row(values, drv, 5, -1));
    }

    // Every label fits the 26-char budget on every highlight.
    {
        const size_t n = menu_driver_entries().size();
        for (size_t i = 0; i < n; ++i) {
            for (unsigned r = 0; r < 8; ++r) {
                const std::string text = menu_row_text(values, *menu_page_row(drv, r));
                CHECK(text.size() <= 26);
            }
            CHECK(menu_move_driver_highlight(+1));
        }
    }

    menu_set_driver_root(""); // no temp-root leak into later tests
    {
        std::error_code ec;
        std::filesystem::remove_all(tmp, ec);
        CHECK(!ec);
    }
}

void test_save_round_trip() {
    static auto schema_storage = ma::settings::parse_schema(kSchema, "settings.yaml");
    CHECK(schema_storage.has_value());
    ma::settings::Values values(&*schema_storage);
    CHECK(menu_apply_row(values, 5));
    CHECK(menu_apply_row(values, 4));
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
    CHECK(reloaded->choice("silentpatch.frame_limit") == "uncapped");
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
    test_driver_page();
    test_labels();
    test_restore_defaults();
    test_missing_key_is_safe();
    test_save_round_trip();
    test_settings_file_registry();
    return ma::test::finish("menu_frontend");
}
