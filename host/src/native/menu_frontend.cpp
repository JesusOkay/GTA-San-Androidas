// Native in-game menus (MENU-M3): a MODERN hub screen (7) with live settings
// rows plus category links, and ONE dynamic sub-page (screen 8) shared by
// all categories: activating a hub link rewrites screen 8's whole record in
// guest memory for that category before the game switches to it.
// The game's real menu system (aScreens data + CText + existing input, sound
// and draw code) already does fonts, colours, sounds and navigation for free;
// this file only pokes menu data (via manifest/menu-frontend.yaml), handles
// one reused option action, and serves custom strings through the CText::Get
// fallback (GOODBOY precedent, silentpatch.cpp). No custom drawing.
//
// Guest facts below were verified against the PC 1.0 US exe
// (out/android-game/exe/gta_sa.exe) with llvm-objdump / byte scans.
//
// Screens 42 and 43 are NOT free (menu code special-cases them: 0x57ba53
// screen 43 draws black and calls 0x619b60 -> PostQuitMessage; 0x57c2dd /
// 0x5745dd: 42 is the back-to-game pseudo screen), which made the first hub
// quit the game. The MODERN hub now lives on screen 7 (mission-pack list,
// unreachable without mission packs: only 0x57d6a9 pushes 7, gated on
// pack files found, and no aScreens tail targets 7).
// Screen 8 (FES_LMI mission-pack load ask) is the ONLY spare safe screen,
// proven the same way: no aScreens tail targets 8 (full 44-screen scan);
// the only push-8 + call 0x573680 is the action-11 handler at 0x57725c,
// reachable only from screen-7 rows; the draw map at 0x57c24c sends 8 to
// the generic load-menu draw (no special case). Rejected: 13/14/18 are live
// load/save/delete confirm targets (screens 11/12/17 YES rows via the
// action-3 tail-target handler 0x57723a); 38 is live (actions 8/9 push 0x26
// at 0x57d331 plus custom draw at 0x57f300, which would hide aScreens rows).
// - aScreens[44] at 0x8CE008: screen 0 parses as title "FEP_STA" (bytes
//   46 45 50 5F 53 54 41 00, file 0x4cbc08), parent 42, start 3; struct is a
//   10-byte header (8-char title key, parent screen, start entry) + 12 rows
//   of 18 bytes (action, 8-char name key, 9-byte tail).
// - Action histogram over all 44 screens: actions in use are
//   1-14,18,21,24-25,27-44,46-65 (no 15/16/17/19/23 and no 45 anywhere), so
//   reusing action 45 for every MODERN row collides with nothing. Per M0
//   (device verified): the option switch at 0x57CD88 (movzx
//   edx,[0x57D4DC+action-6] then jmp [0x57D454+edx*4]) maps 45 to remap
//   index 14, and the draw-side switch treats it via its generic default
//   path. Action-5 rows never reach the hook (0x57cd7b jumps over it), so
//   hub links are action 45 too: the hook diverts them to the page switch.
// - The option dispatcher reads manager+0x15d (int8 screen) and manager+0x54
//   (row) and the action byte at aScreens+screen*0xE2+row*0x12 (0x8CE012 is
//   the first row action; exe 0x57CD67). The hook only diverts when the byte
//   is 45, so vanilla rows are untouched.
// - CText::Get is at 0x6A0050 (thiscall, ecx = TheText = 0xC1B340; the
//   GOODBOY site at 0x5320C7 targets it). Hooked menu-local call sites
//   (already lifted for M0, reused unchanged): 0x579688 (screen title: push
//   screen-base, call) and 0x579D73 (row name in edi, single push, call);
//   both are E8 rel32 with no caller stack cleanup, so the replacement pops
//   4 bytes like GOODBOY. CFont::PrintString (0x71A700) reads narrow chars,
//   so plain C strings work.
// - The toggle return address 0x57D447 is the switch default epilogue (pops,
//   ret 8, al = 0 = "not handled"); the caller (0x576FE0) then runs its
//   second switch, where action 45 range-rejects (45-2 > 34) to the benign
//   epilogue at 0x577344 (pops, ret 12).
// New hook sites need a game-lib re-lift with the updated manifest dir
// (hooks bake in at lift time); M3 adds none (same two call sites + same
// mid-hook), only data_poke bytes change. data_pokes apply at runtime from
// the APK; the manifest update still ships with the game re-lift per the
// normal pipeline.
//
// Category switch (no vanilla precedent, verified by reading the code, to be
// confirmed on device): the hook rewrites screen 8 then performs the 7 -> 8
// switch with the same manager writes 0x573680 makes for a plain target
// (prev screen 0x15e, row 0, current 0x15d, plus the 0x57cd30 fields), minus
// the screen-8 mission-pack fixup at 0x573803 (slot save + 0x573330) which
// never runs in this port. Page BACK is a vanilla action-2 row to 7; leaving
// via it may run that same fixup (as does leaving vanilla screen 6), which
// is inert with no packs. Fallback if the device disagrees: make page BACK
// an action-45 hook row with a manual switch back to 7.
//
// Apply model (verified, so most rows carry no restart note):
// - upscale.* are re-read every frame in dev_clear (host/src/gfx/d3d9.cpp:
//   read_config at each frame start) -> next frame.
// - silentpatch.frame_limit is re-read every frame_pacing()
//   (host/src/native/silentpatch.cpp: configured_frame_limit per frame) ->
//   immediate.
// - highfps.* are re-read per physics hook (host/src/native/highfps.cpp:
//   setting_flag + limit_above_30) -> immediate.
// - diagnostics.fps_counter is mirrored to the Java overlay -> immediate.
// - graphics.preset is applied live by graphics_tick
//   (host/src/native/graphics.cpp: refresh() watches the generation and
//   applies the preset row); project2dfx distances inside a preset keep
//   their own next-start semantics.
// - threading.async_textures is re-read when the settings generation bumps
//   (host/src/gfx/d3d9.cpp: cached by generation) -> next toggle.
// - memory.streaming_budget_mb is re-poked live (host/src/native/graphics.cpp:
//   graphics_tick re-pokes CStreaming::ms_memoryAvailable) -> immediate.
// - input.touch_controls/size/opacity are re-read live by the Java overlay
//   (settings-file mtime, no restart) -> immediate. The overlay hides itself
//   while the menu or loading owns the display (touch-UI mirror below).
// - graphics.aniso/trilinear/texture_quality/vegetation are re-read every
//   frame (graphics.cpp refresh()) -> next frame.
// - graphics.reflections and threading.render_thread need a restart
//   (mirror buffers are created once at boot; the render thread is set at
//   CreateDevice), so their labels carry " (R)". graphics.preset is set in
//   mods/settings.yaml by another agent; rows whose key is missing at
//   runtime are skipped safely ("--" label, no toggle).
// - VULKAN DRIVERS rows act on files/vkdrivers/ (selection in the "selected"
//   file, quarantine dirs from the crash-loop guard) instead of settings:
//   DRIVER applies on accept (next start, hence " (R)") and flips
//   graphics.renderer to vulkan with the same accept; IMPORT only pends a UI
//   request (ma_host_android_request_ui(1)) that the hook fires. The settings
//   file is still saved after every driver apply, so the renderer flip sticks.

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <macandreas/settings.hpp>

#if defined(__ANDROID__) || defined(MENU_FRONTEND_LOGIC_ONLY)
// Real package scan/validation (driver_manager.cpp ships in ma_vk_backend on
// Android and is linked into the Linux menu test; other host builds use the
// system-only stub below, so no new core dependency is introduced).
#include "gfx/vk/driver_manager.hpp"
namespace vkdriver = ma::gfx::vkdriver;
#endif

namespace ma::host::native {

// Hub layout (screen 7): 10-byte header + rows 0-7 links/settings/restore +
// row 8 BACK (row 9 zeroed in the blob, rows 10-11 by a separate poke).
// Screen-27 link rows (menu_hub_link) are unchanged from M2.
inline constexpr uint32_t kMenuScreens = 0x008CE008;
inline constexpr uint32_t kMenuScreenSize = 0xE2;
inline constexpr uint32_t kMenuRowSize = 0x12;
inline constexpr uint32_t kDisplayAdvancedScreen = 27;
// Screen 7 (mission-pack list, FEN_MPX rows) is only reachable when mission
// packs are installed, which never happens in this port. Screens 42/43 are
// NOT free: the menu code special-cases them (0x57ba53: screen 43 draws black
// and calls 0x619b60 -> PostQuitMessage; 0x57c2dd/0x5745dd: 42 is the
// back-to-game pseudo screen), which made the first hub quit the game.
inline constexpr uint32_t kHubScreen = 7;
inline constexpr uint32_t kPageScreen = 8;
inline constexpr uint32_t kPageScreenAddr = kMenuScreens + 8 * kMenuScreenSize; // 0x008CE718
inline constexpr uint32_t kHubLinkRow = 8;
inline constexpr uint32_t kScreenTitleSize = 8;
inline constexpr uint32_t kHubRows = 8; // link/settings/restore rows (row 8 is BACK, row 9 zeroed)
// A screen record always carries 12 rows: nrows settings + BACK + zeroed rest.
inline constexpr uint32_t kPageRowCount = 12;

// Row layout: row 0 anchors at (57,127) left-aligned like vanilla option
// screens; later rows auto-stack ~30 units below (zeroed x/y tails). BACK is
// centred at (320, BACK_Y) with BACK_Y(n) = 127 + 30*n + 8 (n = content
// rows), so it always sits just below the last stacked row and never
// overlaps: hub (n=8) y=375, GRAPHICS (n=8) y=375, 3-row pages y=225,
// 5-row pages y=285.
inline constexpr uint8_t kRowAnchorX = 57;
inline constexpr uint8_t kRowAnchorY = 127;
inline constexpr uint16_t menu_back_y(unsigned nrows) { return 127 + 30 * nrows + 8; }

enum class MenuRowKind : uint8_t {
    Bool,         // flag() toggle
    SchemaChoice, // cycle through the schema's own choices (data-driven)
    NumberPreset, // cycle through presets[] below (for number keys)
    Restore,      // reset every table row to its schema default
    Link,         // hub category link: the hook rewrites screen 8 and switches to it
    DriverSelect, // VULKAN DRIVERS: highlight installed driver (left/right),
                  // apply the highlight on accept (next start, hence " (R)")
    DriverVersion, // read-only info for the highlighted driver
    DriverVendor,  // read-only info for the highlighted driver
    DriverState,   // read-only info: OK, or QUARANTINED (<id>.bad)
    DriverRestore, // accept renames the highlighted <id>.bad back
    DriverImport,  // accept fires the Android SAF import picker (UI request 1)
    DriverRemove,  // accept deletes the highlighted package (never SYSTEM)
    DriverRenderer, // graphics.renderer with a NEEDS-VULKAN warning label
};

struct MenuRowDef {
    const char* gxt;     // <= 7 chars (+NUL in the 8-byte field)
    const char* setting; // "" for Restore/Link
    const char* base;    // label base text
    MenuRowKind kind;
    const char* const* presets; // NumberPreset values (schema strings)
    const char* const* tags;    // NumberPreset display tags, may be null
    uint8_t npresets;
    bool restart;     // value label gets " (R)": takes effect on restart
    uint8_t category; // Link rows: index into kMenuPages
};

// Render-scale presets: Ultra Quality 0.77 / Quality 0.67 / Balanced 0.59 /
// Performance 0.50 / Full 1.00. Cycle starts at Full.
constexpr const char* kScalePresets[] = {"1", "0.77", "0.67", "0.59", "0.5"};
constexpr const char* kScaleTags[] = {"FULL", "ULTRA QUALITY", "QUALITY", "BALANCED", "PERFORMANCE"};
constexpr const char* kSharpPresets[] = {"0", "0.5", "1", "1.5", "2"};
// FOV presets for widescreen.fov_factor (schema 0.5-2.0 step 0.05): the
// conventional fix for the fisheye look. The widescreen layer caches the
// factor once per process (widescreen.cpp fov_factor), so the FOV row carries
// the restart note.
constexpr const char* kFovPresets[] = {"0.5", "0.75", "1.0", "1.25", "1.5", "1.75", "2.0"};
// Vegetation 0.5-1.5 step 0.25; streaming budget 64-768 MiB step 64.
// Touch overlay (input.touch_*): opacity 0.25-1.0 step 0.05, size 0.75-1.5
// step 0.25 (both re-read live by the Java overlay, so no restart note).
constexpr const char* kTouchSizePresets[] = {"0.75", "1", "1.25", "1.5"};
constexpr const char* kTouchOpacityPresets[] = {"0.25", "0.4", "0.55", "0.7", "0.85", "1"};
constexpr const char* kVegPresets[] = {"0.5", "0.75", "1.0", "1.25", "1.5"};
constexpr const char* kMemPresets[] = {"64",  "128", "192", "256", "320", "384",
                                       "448", "512", "576", "640", "704", "768"};

// Hub: 4 category links + the most-used rows + RESTORE DEFAULTS + BACK.
// The links are action-45 rows (so the option hook sees them) with the same
// 0x0C option-row tail as settings rows; the hook diverts them to the page
// switch instead of cycling. Page titles reuse the link GXT keys.
constexpr MenuRowDef kMenuHubRows[] = {
    {"MA_CGR", "", "GRAPHICS", MenuRowKind::Link, nullptr, nullptr, 0, false, 0},
    {"MA_CUP", "", "UPSCALING", MenuRowKind::Link, nullptr, nullptr, 0, false, 1},
    {"MA_CPF", "", "PERFORMANCE", MenuRowKind::Link, nullptr, nullptr, 0, false, 2},
    {"MA_CVD", "", "VULKAN DRIVERS", MenuRowKind::Link, nullptr, nullptr, 0, false, 3},
    {"MA_FRL", "silentpatch.frame_limit", "FRAME LIMIT", MenuRowKind::SchemaChoice, nullptr, nullptr, 0, false, 0},
    {"MA_FPS", "diagnostics.fps_counter", "FPS COUNTER", MenuRowKind::Bool, nullptr, nullptr, 0, false, 0},
    {"MA_AAM", "graphics.aa_mode", "AA", MenuRowKind::SchemaChoice, nullptr, nullptr, 0, false, 0},
    {"MA_RST", "", "RESTORE DEFAULTS", MenuRowKind::Restore, nullptr, nullptr, 0, false, 0},
};

// Category pages (each <= 11 settings rows + BACK; every page fits screen 8).
// No hub change and no new page: the hub layout stays as approved.
constexpr MenuRowDef kGfxRows[] = {
    {"MA_PST", "graphics.preset", "PRESET", MenuRowKind::SchemaChoice, nullptr, nullptr, 0, false, 0},
    {"MA_ANI", "graphics.aniso", "ANISO", MenuRowKind::SchemaChoice, nullptr, nullptr, 0, false, 0},
    {"MA_TRI", "graphics.trilinear", "TRILINEAR", MenuRowKind::Bool, nullptr, nullptr, 0, false, 0},
    {"MA_TXQ", "graphics.texture_quality", "TEXTURES", MenuRowKind::SchemaChoice, nullptr, nullptr, 0, false, 0},
    {"MA_VEG", "graphics.vegetation", "VEGETATION", MenuRowKind::NumberPreset, kVegPresets, nullptr, 5, false, 0},
    {"MA_MIR", "graphics.reflections", "MIRRORS", MenuRowKind::SchemaChoice, nullptr, nullptr, 0, true, 0},
    {"MA_UDN", "effects.upside_down_screen", "UPSIDE DOWN", MenuRowKind::Bool, nullptr, nullptr, 0, false, 0},
    {"MA_FOV", "widescreen.fov_factor", "FOV", MenuRowKind::NumberPreset, kFovPresets, nullptr, 7, true, 0},
};

constexpr MenuRowDef kUpsRows[] = {
    {"MA_UPM", "upscale.mode", "UPSCALING", MenuRowKind::SchemaChoice, nullptr, nullptr, 0, false, 0},
    {"MA_UPS", "upscale.scale", "RENDER SCALE", MenuRowKind::NumberPreset, kScalePresets, kScaleTags, 5, false, 0},
    {"MA_USH", "upscale.sharpness", "SHARPNESS", MenuRowKind::NumberPreset, kSharpPresets, nullptr, 5, false, 0},
};

constexpr MenuRowDef kPerfRows[] = {
    {"MA_WHF", "highfps.wheel_friction", "WHEEL FIX", MenuRowKind::Bool, nullptr, nullptr, 0, false, 0},
    {"MA_SWM", "highfps.swimming", "SWIM FIX", MenuRowKind::Bool, nullptr, nullptr, 0, false, 0},
    {"MA_ATX", "threading.async_textures", "PARALLEL TEX", MenuRowKind::Bool, nullptr, nullptr, 0, false, 0},
    {"MA_RTH", "threading.render_thread", "RENDER THREAD", MenuRowKind::Bool, nullptr, nullptr, 0, true, 0},
    {"MA_SMB", "memory.streaming_budget_mb", "STREAMING (MB)", MenuRowKind::NumberPreset, kMemPresets, nullptr, 12,
     false, 0},
    {"MA_RND", "graphics.renderer", "RENDERER", MenuRowKind::SchemaChoice, nullptr, nullptr, 0, true, 0},
    // Touch overlay (input.touch_*): the Java overlay reads these live from
    // the settings file, so they apply without a restart.
    {"MA_TCH", "input.touch_controls", "TOUCH", MenuRowKind::SchemaChoice, nullptr, nullptr, 0, false, 0},
    {"MA_TSI", "input.touch_size", "TOUCH SIZE", MenuRowKind::NumberPreset, kTouchSizePresets, nullptr, 4, false, 0},
    {"MA_TOP", "input.touch_opacity", "TOUCH OPACITY", MenuRowKind::NumberPreset, kTouchOpacityPresets, nullptr, 6,
     false, 0},
};

// VULKAN DRIVERS page (8 settings rows + BACK, so BACK sits at y=375 like
// GRAPHICS had before it). The page is dynamic: DRIVER cycles the highlight
// over SYSTEM + every installed files/vkdrivers/<id>/ package and applies it
// on accept (writes files/vkdrivers/selected through driver_manager: next
// start, hence " (R)"; the saved selection keeps "*"). VERSION/VENDOR/STATE
// describe the highlighted entry (STATE is QUARANTINED for an <id>.bad dir
// left by the crash-loop guard). RESTORE renames that <id>.bad back, IMPORT
// fires the Android SAF picker, REMOVE deletes the highlighted package
// (never SYSTEM; removing the saved one falls back to SYSTEM). RENDERER is
// graphics.renderer with a NEEDS-VULKAN label while a custom driver is saved
// but the renderer is not vulkan; applying a custom driver flips the renderer
// to vulkan with the same accept (a custom driver only loads on the native
// Vulkan path, so it would be dead weight under ANGLE).
constexpr MenuRowDef kDrvRows[] = {
    {"MA_DRV", "", "DRIVER", MenuRowKind::DriverSelect, nullptr, nullptr, 0, true, 0},
    {"MA_VER", "", "VERSION", MenuRowKind::DriverVersion, nullptr, nullptr, 0, false, 0},
    {"MA_VND", "", "VENDOR", MenuRowKind::DriverVendor, nullptr, nullptr, 0, false, 0},
    {"MA_STT", "", "STATE", MenuRowKind::DriverState, nullptr, nullptr, 0, false, 0},
    {"MA_RSD", "", "RESTORE", MenuRowKind::DriverRestore, nullptr, nullptr, 0, false, 0},
    {"MA_IMP", "", "IMPORT DRIVER...", MenuRowKind::DriverImport, nullptr, nullptr, 0, false, 0},
    {"MA_RMV", "", "REMOVE", MenuRowKind::DriverRemove, nullptr, nullptr, 0, false, 0},
    {"MA_DRN", "graphics.renderer", "RENDERER", MenuRowKind::DriverRenderer, nullptr, nullptr, 0, true, 0},
};

// One table entry per category page. Adding a page (e.g. VULKAN DRIVERS once
// a screen is provisioned) is one entry here + its row table + a hub link.
struct MenuPageDef {
    const char* title_gxt; // screen title key, shared with the hub link key
    const MenuRowDef* rows;
    uint8_t nrows; // settings rows (BACK appended by the builder)
};

constexpr MenuPageDef kMenuPages[] = {
    {"MA_CGR", kGfxRows, 8},
    {"MA_CUP", kUpsRows, 3},
    {"MA_CPF", kPerfRows, 9},
    {"MA_CVD", kDrvRows, 8},
};
inline constexpr unsigned kMenuPageCount = 4;
inline constexpr unsigned kDriversCategory = 3;

const MenuRowDef* menu_hub_row(unsigned row) {
    if (row >= kHubRows) {
        return nullptr; // row 7 BACK and out-of-range rows are not settings
    }
    return &kMenuHubRows[row];
}

unsigned menu_page_count() { return kMenuPageCount; }

const MenuPageDef* menu_page(unsigned category) {
    if (category >= kMenuPageCount) {
        return nullptr;
    }
    return &kMenuPages[category];
}

const MenuRowDef* menu_page_row(unsigned category, unsigned row) {
    const MenuPageDef* page = menu_page(category);
    if (!page || row >= page->nrows) {
        return nullptr; // BACK row and out-of-range rows are not settings
    }
    return &page->rows[row];
}

// Active category for screen 8: set by the hub-link hook before the game
// switches screens; starts at GRAPHICS to match the manifest default poke.
static unsigned& menu_active_storage() {
    static unsigned active = 0;
    return active;
}

unsigned menu_active_category() { return menu_active_storage(); }

void menu_set_active_category(unsigned category) {
    if (category < kMenuPageCount) {
        menu_active_storage() = category;
    }
}

// Key -> row lookup for the CText fallback (which only sees the key string,
// never the screen/row). Row GXT keys are unique across hub and all pages
// (page titles reuse their hub link key); see the uniqueness pin in the
// page-table test.
const MenuRowDef* menu_find_row(std::string_view gxt) {
    for (unsigned r = 0; r < kHubRows; ++r) {
        if (kMenuHubRows[r].gxt == gxt) {
            return &kMenuHubRows[r];
        }
    }
    for (unsigned c = 0; c < kMenuPageCount; ++c) {
        for (unsigned r = 0; r < kMenuPages[c].nrows; ++r) {
            if (kMenuPages[c].rows[r].gxt == gxt) {
                return &kMenuPages[c].rows[r];
            }
        }
    }
    return nullptr;
}

// VULKAN DRIVERS page state (game thread only: the option hook and the CText
// fallback both run there). The package list is a cached snapshot refreshed
// when the page is entered, when the highlight moves and after every driver
// action, so an IMPORT shows up while browsing without rescanning on every
// label draw (validation stats each package .so header).
struct DriverEntry {
    std::string id;      // "system" or the package dir name
    std::string version; // driverVersion ("SYSTEM" for system, "" unknown)
    std::string vendor;  // vendor ("SYSTEM" for system, "" unknown)
    bool quarantined = false; // an <id>.bad dir from the crash-loop guard exists
};

struct DriverSnapshot {
    std::vector<DriverEntry> entries{{"system", "SYSTEM", "SYSTEM", false}};
    std::string highlight; // package id under the cursor ("" = follow saved)
    std::string saved = "system";
    bool import_pending = false;
};

static DriverSnapshot& menu_driver_snapshot() {
    static DriverSnapshot snap;
    return snap;
}

static std::string& menu_driver_root_override() {
    static std::string override;
    return override;
}

void menu_driver_refresh();

void menu_set_driver_root(std::string root) {
    menu_driver_root_override() = std::move(root);
    menu_driver_refresh();
}

// Package root: explicit override (tests, desktop) > MA_VK_DRIVER_ROOT
// (exported by GameActivity/DriverManager.earlyInit) > the vkdrivers sibling
// of the settings file (files/mod-settings.yaml on device) > "" (system only).
std::string menu_driver_root() {
    if (!menu_driver_root_override().empty()) {
        return menu_driver_root_override();
    }
#if defined(__ANDROID__) || defined(MENU_FRONTEND_LOGIC_ONLY)
    if (const char* env = std::getenv("MA_VK_DRIVER_ROOT"); env && *env) {
        return env;
    }
#endif
    try {
        auto dir = settings::settings_file().parent_path();
        if (!dir.empty()) {
            return (dir / "vkdrivers").string();
        }
    } catch (...) {
    }
    return {};
}

// ".bad" quarantine suffixes written by the crash-loop guard (<id>.bad, then
// <id>.bad.2, ...): returns the base id, "" when the name is not one.
std::string menu_quarantine_base(std::string_view name) {
    constexpr std::string_view suffix = ".bad";
    if (name.size() > suffix.size() && name.substr(name.size() - suffix.size()) == suffix) {
        return std::string(name.substr(0, name.size() - suffix.size()));
    }
    const size_t pos = name.rfind(".bad.");
    if (pos != std::string_view::npos && pos > 0 && pos + suffix.size() + 1 < name.size()) {
        bool digits = true;
        for (size_t i = pos + suffix.size() + 1; i < name.size(); ++i) {
            if (name[i] < '0' || name[i] > '9') {
                digits = false;
                break;
            }
        }
        if (digits) {
            return std::string(name.substr(0, pos));
        }
    }
    return {};
}

void menu_driver_refresh() {
    DriverSnapshot& snap = menu_driver_snapshot();
    snap.entries.clear();
    snap.entries.push_back({"system", "SYSTEM", "SYSTEM", false});
#if defined(__ANDROID__) || defined(MENU_FRONTEND_LOGIC_ONLY)
    const std::string root = menu_driver_root();
    if (!root.empty()) {
        namespace fs = std::filesystem;
        std::map<std::string, DriverEntry> valid;
        std::map<std::string, DriverEntry> quar; // base id -> display info read from the .bad dir
        std::error_code ec;
        if (fs::is_directory(root, ec)) {
            for (const auto& e : fs::directory_iterator(root, ec)) {
                if (ec) {
                    break;
                }
                if (!e.is_directory(ec)) {
                    continue;
                }
                const std::string name = e.path().filename().string();
                if (vkdriver::sanitize_package_id(name).empty()) {
                    continue;
                }
                const fs::path dir = fs::path(root) / name;
                if (const std::string base = menu_quarantine_base(name); !base.empty()) {
                    // The crash-loop guard owns the .bad suffix: real package
                    // ids never end in it, so this dir is quarantine evidence.
                    if (vkdriver::sanitize_package_id(base).empty() || quar.count(base)) {
                        continue;
                    }
                    DriverEntry q{base, {}, {}, true};
                    if (vkdriver::ValidateResult v = vkdriver::validate_package_dir(dir.string()); v.ok) {
                        q.version = v.meta.driverVersion;
                        q.vendor = v.meta.vendor;
                    }
                    quar.emplace(base, std::move(q));
                    continue;
                }
                if (vkdriver::ValidateResult v = vkdriver::validate_package_dir(dir.string()); v.ok) {
                    valid.emplace(v.meta.id, DriverEntry{v.meta.id, v.meta.driverVersion, v.meta.vendor, false});
                }
            }
        }
        for (auto& [id, e] : valid) {
            if (quar.erase(id)) {
                e.quarantined = true; // stale .bad next to a live package
            }
            snap.entries.push_back(std::move(e));
        }
        for (auto& [id, e] : quar) { // quarantined-only: selectable for RESTORE, not for apply
            snap.entries.push_back(std::move(e));
        }
    }
    snap.saved = root.empty() ? std::string("system") : vkdriver::selected_driver(root);
#else
    snap.saved = "system";
#endif
    const auto known = [&](const std::string& id) {
        for (const auto& e : snap.entries) {
            if (e.id == id) {
                return true;
            }
        }
        return false;
    };
    if (!known(snap.highlight)) {
        snap.highlight = known(snap.saved) ? snap.saved : "system";
    }
}

const std::vector<DriverEntry>& menu_driver_entries() { return menu_driver_snapshot().entries; }

std::string menu_driver_saved() { return menu_driver_snapshot().saved; }

std::string menu_driver_highlight() {
    if (menu_driver_snapshot().highlight.empty()) {
        menu_driver_refresh();
    }
    return menu_driver_snapshot().highlight;
}

const DriverEntry* menu_highlighted_entry() {
    const DriverSnapshot& snap = menu_driver_snapshot();
    for (const auto& e : snap.entries) {
        if (e.id == snap.highlight) {
            return &e;
        }
    }
    return snap.entries.empty() ? nullptr : &snap.entries.front();
}

bool menu_move_driver_highlight(int dir) {
    menu_driver_refresh(); // pick up imports/removals while browsing
    DriverSnapshot& snap = menu_driver_snapshot();
    if (snap.entries.size() <= 1) {
        return false;
    }
    size_t at = 0;
    for (size_t i = 0; i < snap.entries.size(); ++i) {
        if (snap.entries[i].id == snap.highlight) {
            at = i;
        }
    }
    const size_t n = snap.entries.size();
    at = (at + n + (dir < 0 ? n - 1 : 1)) % n;
    if (snap.entries[at].id == snap.highlight) {
        return false;
    }
    snap.highlight = snap.entries[at].id;
    return true;
}

// Persists the highlight through driver_manager (files/vkdrivers/selected:
// next start). A custom driver only loads on the native Vulkan path
// (vk_loader consults the package solely for MA_RENDERER=vulkan), so
// selecting one implies vulkan and flips graphics.renderer with the same
// accept; without that the selection would be dead weight under ANGLE.
bool menu_apply_driver_select(settings::Values& v) {
#if defined(__ANDROID__) || defined(MENU_FRONTEND_LOGIC_ONLY)
    menu_driver_refresh();
    DriverSnapshot& snap = menu_driver_snapshot();
    const std::string root = menu_driver_root();
    const std::string id = snap.highlight.empty() ? "system" : snap.highlight;
    if (root.empty()) {
        std::fprintf(stderr, "[MENU] no driver root (set MA_VK_DRIVER_ROOT)\n");
        return false;
    }
    if (const DriverEntry* e = menu_highlighted_entry(); !e || (id != "system" && e->quarantined)) {
        std::fprintf(stderr, "[MENU] driver '%s' is quarantined: restore it first\n", id.c_str());
        return false;
    }
    if (!vkdriver::set_selected_driver(root, id)) {
        std::fprintf(stderr, "[MENU] cannot select driver '%s'\n", id.c_str());
        return false;
    }
    snap.saved = id;
    if (id != "system" && v.schema() && v.schema()->find("graphics.renderer")) {
        try {
            if (v.choice("graphics.renderer") != "vulkan" && v.set("graphics.renderer", "vulkan")) {
                std::fprintf(stderr, "[MENU] graphics.renderer -> vulkan (custom driver needs it)\n");
            }
        } catch (...) {
        }
    }
    return true;
#else
    (void)v;
    std::fprintf(stderr, "[MENU] custom drivers need the Android build\n");
    return false;
#endif
}

bool menu_restore_driver() {
#if defined(__ANDROID__) || defined(MENU_FRONTEND_LOGIC_ONLY)
    menu_driver_refresh();
    DriverSnapshot& snap = menu_driver_snapshot();
    const std::string root = menu_driver_root();
    const std::string id = snap.highlight.empty() ? "system" : snap.highlight;
    if (root.empty() || id == "system") {
        return false;
    }
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path pick;
    if (fs::is_directory(fs::path(root) / (id + ".bad"), ec)) { // prefer the plain <id>.bad
        pick = fs::path(root) / (id + ".bad");
    } else {
        for (int n = 2; n < 100; ++n) {
            const fs::path p = fs::path(root) / (id + ".bad." + std::to_string(n));
            if (fs::is_directory(p, ec)) {
                pick = p;
                break;
            }
        }
    }
    if (pick.empty() || fs::exists(fs::path(root) / id, ec)) {
        return false;
    }
    fs::rename(pick, fs::path(root) / id, ec);
    if (ec) {
        std::fprintf(stderr, "[MENU] cannot restore '%s': %s\n", id.c_str(), ec.message().c_str());
        return false;
    }
    menu_driver_refresh();
    return true;
#else
    return false;
#endif
}

// Deletes the highlighted package (never SYSTEM; removing the saved one
// falls back to SYSTEM first, since remove_package refuses the selected
// package from under the loader).
bool menu_remove_driver() {
#if defined(__ANDROID__) || defined(MENU_FRONTEND_LOGIC_ONLY)
    menu_driver_refresh();
    DriverSnapshot& snap = menu_driver_snapshot();
    const std::string root = menu_driver_root();
    const std::string id = snap.highlight.empty() ? "system" : snap.highlight;
    if (root.empty() || id == "system") {
        if (id == "system") {
            std::fprintf(stderr, "[MENU] SYSTEM driver cannot be removed\n");
        }
        return false;
    }
    if (snap.saved == id) {
        if (!vkdriver::set_selected_driver(root, "system")) {
            return false;
        }
        snap.saved = "system";
    }
    namespace fs = std::filesystem;
    std::error_code ec;
    if (const auto n = fs::remove_all(fs::path(root) / id, ec); ec || n == 0) {
        std::fprintf(stderr, "[MENU] cannot remove '%s'\n", id.c_str());
        return false;
    }
    snap.highlight = "system";
    menu_driver_refresh();
    return true;
#else
    return false;
#endif
}

bool menu_consume_import_request() {
    DriverSnapshot& snap = menu_driver_snapshot();
    const bool pending = snap.import_pending;
    snap.import_pending = false;
    return pending;
}

std::string menu_trunc_upper(std::string_view s, size_t n) {
    std::string out;
    for (char c : s) {
        if (out.size() >= n) {
            break;
        }
        out += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return out;
}

// Row-record writer shared by both screen builders: action + 8-byte GXT name
// + 9-byte tail. Option rows (action 45) copy the vanilla ON/OFF-row tail
// (screen 27 row 2, FED_WIS); BACK copies the Display Advanced back-row tail.
void write_settings_tail(uint8_t* at, uint8_t screen, unsigned row) {
    const uint8_t x = row == 0 ? kRowAnchorX : 0;
    const uint8_t y = row == 0 ? kRowAnchorY : 0;
    const uint8_t tail[9] = {0x0c, screen, 0x00, x, 0x00, y, 0x00, 0x01, 0x00};
    for (size_t i = 0; i < 9; ++i) {
        at[i] = tail[i];
    }
}

void write_back_tail(uint8_t* at, uint8_t parent, uint16_t y) {
    const uint8_t tail[9] = {0x0b, parent, 0x00, 0x40, 0x01, static_cast<uint8_t>(y & 0xff),
                             static_cast<uint8_t>(y >> 8), 0x03, 0x00};
    for (size_t i = 0; i < 9; ++i) {
        at[i] = tail[i];
    }
}

void write_row_name(uint8_t* at, std::string_view name) {
    for (size_t i = 0; i < kScreenTitleSize; ++i) {
        at[i] = i < name.size() ? static_cast<uint8_t>(name[i]) : 0;
    }
}

// Hub screen blob (190 bytes at 0x8CE636 = screen 7: 10-byte header + 10
// rows; rows 10-11 are zeroed by a separate poke at 0x8CE6F4).
// Header: title "MA_MOD", parent 27 (Display Advanced, so BACK lands there),
// start entry 0. Rows 0-7: action 45 link/settings/restore rows targeting
// screen 7. Row 8: action 2 (BACK) named "FEDS_TB" with the Display Advanced
// back-row tail (screen 27 row 7; target byte 27 = this screen's parent).
// Row 9: zeroed (spare).
std::array<uint8_t, 190> menu_hub_screen() {
    std::array<uint8_t, 190> out{};
    const std::string_view title = "MA_MOD";
    for (size_t i = 0; i < kScreenTitleSize; ++i) {
        out[i] = i < title.size() ? static_cast<uint8_t>(title[i]) : 0;
    }
    out[8] = kDisplayAdvancedScreen;
    out[9] = 0;
    for (unsigned r = 0; r <= kHubRows; ++r) {
        size_t at = 10 + r * 18;
        const std::string_view name = (r < kHubRows) ? kMenuHubRows[r].gxt : "FEDS_TB";
        out[at] = (r < kHubRows) ? 45 : 2;
        write_row_name(&out[at + 1], name);
        if (r < kHubRows) {
            // Row 0 anchors the list like vanilla option screens (screen 27
            // row 0: x=57, y=127, left-aligned); later rows auto-stack below.
            write_settings_tail(&out[at + 9], kHubScreen, r);
        } else if (r == kHubRows) {
            write_back_tail(&out[at + 9], kDisplayAdvancedScreen, menu_back_y(kHubRows));
        }
        // Rows past BACK stay zero (spare).
    }
    return out;
}

// Category page blob (226 bytes at 0x8CE718 = screen 8: 10-byte header +
// 12 rows). Unknown categories clamp to GRAPHICS (the manifest default).
// Header: title = page title key, parent 7 (hub, so BACK lands there),
// start entry 0. Rows 0..n-1: action 45 settings rows targeting screen 8.
// Row n: action 2 (BACK) named "FEDS_TB" with target 7. Rows past BACK are
// zeroed so switching to a shorter page leaves no stale rows behind.
std::array<uint8_t, 226> menu_page_screen(unsigned category) {
    const MenuPageDef* page = menu_page(category);
    if (!page) {
        page = &kMenuPages[0];
    }
    std::array<uint8_t, 226> out{};
    const std::string_view title = page->title_gxt;
    for (size_t i = 0; i < kScreenTitleSize; ++i) {
        out[i] = i < title.size() ? static_cast<uint8_t>(title[i]) : 0;
    }
    out[8] = kHubScreen;
    out[9] = 0;
    for (unsigned r = 0; r < kPageRowCount; ++r) {
        size_t at = 10 + r * 18;
        if (r < page->nrows) {
            out[at] = 45;
            write_row_name(&out[at + 1], page->rows[r].gxt);
            write_settings_tail(&out[at + 9], kPageScreen, r);
        } else if (r == page->nrows) {
            out[at] = 2;
            write_row_name(&out[at + 1], "FEDS_TB");
            write_back_tail(&out[at + 9], kHubScreen, menu_back_y(page->nrows));
        }
    }
    return out;
}

// Link rows (36 bytes at screen 27 rows 7-8, 0x8CF866): row 7 is action 5
// (CHANGEMENU) named "MA_MOD" with the vanilla Advanced-row tail (screen 4
// row 6, FED_ADV -> 27; target byte set to 7); row 8 is the vanilla BACK row
// moved down one slot.
// Display Advanced (screen 27, PC 1.0 US, verified in gta_sa.exe): rows 0-6
// are option rows stacked from (57,127) left-aligned (~30 units apart, so
// RESOLUTION sits near y=307), row 7 is BACK at (320,360) centred, rows 8-11
// are empty. The MODERN link goes in row 7 below the options at y=345 and
// BACK moves to row 8 at y=385, so neither overlaps an option and the
// navigation order stays options -> MODERN -> BACK.
std::array<uint8_t, 36> menu_hub_link() {
    std::array<uint8_t, 36> out{};
    auto row = [&](size_t at, uint8_t action, std::string_view name, uint8_t target, uint16_t y) {
        out[at] = action;
        for (size_t i = 0; i < kScreenTitleSize; ++i) {
            out[at + 1 + i] = i < name.size() ? static_cast<uint8_t>(name[i]) : 0;
        }
        const uint8_t tail[9] = {0x0b, target, 0x00, 0x40, 0x01, static_cast<uint8_t>(y & 0xff),
                                 static_cast<uint8_t>(y >> 8), 0x03, 0x00};
        for (size_t i = 0; i < 9; ++i) {
            out[at + 9 + i] = tail[i];
        }
    };
    row(0, 5, "MA_MOD", kHubScreen, 345);   // CHANGEMENU -> hub screen 7
    row(18, 2, "FEDS_TB", 4, 385);          // vanilla BACK (-> screen 4), moved down one slot
    return out;
}

std::string menu_upper(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return out;
}

// Next value for a row given the live Values. Returns false when the key is
// missing from the schema or the current value is unusable (caller keeps the
// old value and the hook logs instead of writing).
bool menu_cycle_value(settings::Values& v, const MenuRowDef& row, std::string& out, int dir) {
    if (row.kind == MenuRowKind::Restore || row.kind == MenuRowKind::Link || row.setting[0] == '\0') {
        return false;
    }
    const settings::Spec* spec = v.schema() ? v.schema()->find(row.setting) : nullptr;
    if (!spec) {
        return false;
    }
    if (row.kind == MenuRowKind::Bool) {
        try {
            out = v.flag(row.setting) ? "false" : "true";
        } catch (...) {
            return false;
        }
        return true;
    }
    if (row.kind == MenuRowKind::SchemaChoice || row.kind == MenuRowKind::DriverRenderer) {
        std::string cur;
        try {
            cur = v.choice(row.setting);
        } catch (...) {
            return false;
        }
        size_t at = 0;
        bool found = false;
        for (size_t i = 0; i < spec->choices.size(); ++i) {
            if (spec->choices[i] == cur) {
                at = i;
                found = true;
                break;
            }
        }
        if (spec->choices.empty()) {
            return false;
        }
        const size_t n = spec->choices.size();
        out = found ? spec->choices[(at + n + (dir < 0 ? n - 1 : 1)) % n] : spec->choices[0];
        return true;
    }
    // NumberPreset: match the current value to the nearest preset, advance.
    double cur = 0;
    try {
        cur = std::stod(v.raw(row.setting));
    } catch (...) {
        return false;
    }
    size_t at = 0;
    bool found = false;
    for (size_t i = 0; i < row.npresets; ++i) {
        try {
            if (std::stod(row.presets[i]) == cur) {
                at = i;
                found = true;
                break;
            }
        } catch (...) {
        }
    }
    const size_t n = row.npresets;
    out = found ? row.presets[(at + n + (dir < 0 ? n - 1 : 1)) % n] : row.presets[0];
    return true;
}

// Applies one settings-row interaction to live Values (toggle/cycle).
// Returns false for Link/Restore rows, rows whose schema key is missing and
// rows with no setting (nothing written, generation untouched). Driver rows
// act on the package store instead: left/right moves the highlight (select)
// or does nothing (info), accept applies.
bool menu_apply_def(settings::Values& v, const MenuRowDef& row, int dir) {
    switch (row.kind) {
        case MenuRowKind::DriverSelect:
            return dir == 0 ? menu_apply_driver_select(v) : menu_move_driver_highlight(dir);
        case MenuRowKind::DriverRestore:
            return dir == 0 && menu_restore_driver();
        case MenuRowKind::DriverImport:
            if (dir != 0) {
                return false;
            }
            menu_driver_snapshot().import_pending = true;
            return true;
        case MenuRowKind::DriverRemove:
            return dir == 0 && menu_remove_driver();
        case MenuRowKind::DriverVersion:
        case MenuRowKind::DriverVendor:
        case MenuRowKind::DriverState:
            return false; // read-only info rows
        default:
            break;
    }
    if (row.kind == MenuRowKind::Restore || row.kind == MenuRowKind::Link || row.setting[0] == '\0') {
        return false;
    }
    std::string next;
    if (!menu_cycle_value(v, row, next, dir)) {
        return false;
    }
    return static_cast<bool>(v.set(row.setting, next));
}

// Applies one hub-row interaction. RESTORE DEFAULTS resets every key on the
// hub and on all category pages (keys are unique across tables); it only
// acts on accept (dir 0): left/right must never wipe settings.
bool menu_apply_row(settings::Values& v, unsigned row, int dir) {
    const MenuRowDef* def = menu_hub_row(row);
    if (!def) {
        return false;
    }
    if (def->kind == MenuRowKind::Link) {
        return false; // links switch screens in the hook, never apply values
    }
    if (def->kind == MenuRowKind::Restore) {
        if (dir != 0) {
            return false; // left/right must never wipe settings: restore only on accept
        }
        bool any = false;
        const auto reset = [&](const MenuRowDef& other) {
            if (other.kind == MenuRowKind::Restore || other.kind == MenuRowKind::Link || other.setting[0] == '\0') {
                return;
            }
            const settings::Spec* spec = v.schema() ? v.schema()->find(other.setting) : nullptr;
            if (!spec) {
                return; // missing key: skip, keep the rest
            }
            if (auto ok = v.set(other.setting, spec->default_value); ok) {
                any = true;
            }
        };
        for (unsigned r = 0; r < kHubRows; ++r) {
            reset(kMenuHubRows[r]);
        }
        for (unsigned c = 0; c < kMenuPageCount; ++c) {
            for (unsigned r = 0; r < kMenuPages[c].nrows; ++r) {
                reset(kMenuPages[c].rows[r]);
            }
        }
        return any;
    }
    return menu_apply_def(v, *def, dir);
}

// Applies one category-page-row interaction (screen 8 shows the active
// category; pages carry no Restore rows).
bool menu_apply_page_row(settings::Values& v, unsigned category, unsigned row, int dir) {
    const MenuRowDef* def = menu_page_row(category, row);
    if (!def) {
        return false;
    }
    return menu_apply_def(v, *def, dir);
}

// Label text for a row, value included (the game's left/right adjust just
// re-fires the same action, so the label carries the state). Restart-required
// rows say so with " (R)". Missing keys render as "BASE: --" and never throw.
std::string menu_row_text(settings::Values& v, const MenuRowDef& row) {
    if (row.kind == MenuRowKind::Restore || row.kind == MenuRowKind::Link ||
        row.kind == MenuRowKind::DriverImport) {
        return row.base;
    }
    if (row.kind == MenuRowKind::DriverSelect || row.kind == MenuRowKind::DriverVersion ||
        row.kind == MenuRowKind::DriverVendor || row.kind == MenuRowKind::DriverState ||
        row.kind == MenuRowKind::DriverRestore || row.kind == MenuRowKind::DriverRemove) {
        const DriverSnapshot& snap = menu_driver_snapshot();
        const DriverEntry* e = menu_highlighted_entry();
        const std::string id = e ? e->id : "system";
        switch (row.kind) {
            case MenuRowKind::DriverSelect:
                return "DRIVER: " + menu_trunc_upper(id, 13) + (id == snap.saved ? "*" : "") + " (R)";
            case MenuRowKind::DriverVersion:
                return std::string("VERSION: ") +
                       (e && !e->version.empty() ? menu_trunc_upper(e->version, 17) : "--");
            case MenuRowKind::DriverVendor:
                return std::string("VENDOR: ") +
                       (e && !e->vendor.empty() ? menu_trunc_upper(e->vendor, 17) : "--");
            case MenuRowKind::DriverState:
                return std::string("STATE: ") + ((e && e->quarantined) ? "QUARANTINED" : "OK");
            case MenuRowKind::DriverRestore:
                return (e && e->quarantined) ? "RESTORE: " + menu_trunc_upper(id, 13) : "RESTORE: --";
            case MenuRowKind::DriverRemove:
                return id == "system" ? "REMOVE: --" : "REMOVE: " + menu_trunc_upper(id, 14);
            default:
                return row.base;
        }
    }
    if (row.kind == MenuRowKind::DriverRenderer) {
        // graphics.renderer with a warning label while a custom driver is
        // saved but the renderer is not vulkan (that driver would never load).
        const settings::Spec* renderspec = v.schema() ? v.schema()->find(row.setting) : nullptr;
        if (!renderspec) {
            return "RENDERER: --";
        }
        try {
            const std::string cur = v.choice(row.setting);
            if (cur != "vulkan" && menu_driver_snapshot().saved != "system") {
                return "NEEDS RENDERER: VULKAN";
            }
            return std::string("RENDERER: ") + menu_upper(cur) + " (R)";
        } catch (...) {
            return "RENDERER: --";
        }
    }
    const settings::Spec* spec = v.schema() ? v.schema()->find(row.setting) : nullptr;
    if (!spec) {
        return std::string(row.base) + ": --";
    }
    // Restart-required rows (mirror reflections, render thread) say so.
    const std::string suffix = row.restart ? " (R)" : "";
    try {
        if (row.kind == MenuRowKind::Bool) {
            return std::string(row.base) + (v.flag(row.setting) ? ": ON" : ": OFF") + suffix;
        }
        if (row.kind == MenuRowKind::SchemaChoice) {
            return std::string(row.base) + ": " + menu_upper(v.choice(row.setting)) + suffix;
        }
        std::string cur = v.raw(row.setting);
        std::string tag;
        if (row.tags) {
            try {
                double d = std::stod(cur);
                for (size_t i = 0; i < row.npresets; ++i) {
                    if (std::stod(row.presets[i]) == d) {
                        tag = std::string(" ") + row.tags[i];
                        break;
                    }
                }
            } catch (...) {
            }
        }
        return std::string(row.base) + ": " + cur + tag + suffix;
    } catch (...) {
        return std::string(row.base) + ": --";
    }
}

} // namespace ma::host::native

#ifndef MENU_FRONTEND_LOGIC_ONLY

#include "natives.hpp"

#include "../dispatch.hpp"
#include "../guest_memory.hpp"
#include "../mod_settings.hpp"
#ifdef __ANDROID__
#include "../platform/android_bridge.h"
#endif

#include <atomic>
#include <cstdio>
#include <map>
#include <span>

namespace ma::host::native {

namespace {

constexpr uint32_t kToggleAction = 45;
constexpr uint32_t kToggleRemapIndex = 14; // exe: only action 45 maps to remap index 14 (table at 0x57D4DC)
constexpr uint32_t kOptionHandled = 0x0057D447; // switch default epilogue: pops, ret 8, al = 0
constexpr uint32_t kActionTable = 0x008CE012; // aScreens base + 10 (first row action; exe 0x57CD67)
constexpr uint32_t kManagerScreen = 0x15d; // int8 current screen in CMenuManager (exe 0x57CD54)
constexpr uint32_t kManagerRow = 0x54; // current row in CMenuManager (exe 0x57CD5B)
constexpr uint32_t kManagerPrevScreen = 0x15e; // previous screen (exe 0x573689 writes it on every switch)
constexpr uint32_t kManagerField1B18 = 0x1b18; // zeroed by 0x57cd30 on every vanilla switch
constexpr uint32_t kManagerField1AEC = 0x1aec; // set to 0x12c by 0x57cd30 on every vanilla switch

uint32_t guest_literal(std::string_view text) {
    uint32_t addr = allocator().alloc(static_cast<uint32_t>(text.size() + 1));
    mem::write_cstr(addr, text);
    return addr;
}

// Small bounded cache of label text -> guest literal: the pointers stay
// valid across draws (the game may hold them), and the cap stops an
// arbitrary --set value from growing guest memory one draw at a time.
// Distinct labels are bounded by the tables (measured by the ctest,
// printed as "distinct menu labels": each row has finitely many values), so 128 headroom is
// plenty; beyond it new texts share "..." instead of allocating.
uint32_t literal_for(const std::string& text) {
    static std::map<std::string, uint32_t> cache;
    auto it = cache.find(text);
    if (it != cache.end()) {
        return it->second;
    }
    if (cache.size() >= 128) {
        static const uint32_t capped = guest_literal("...");
        return capped;
    }
    uint32_t addr = guest_literal(text);
    cache.emplace(text, addr);
    return addr;
}

void return_to_caller(GuestState& s, uint32_t stack_bytes = 0) {
    eip(s) = mem::read<uint32_t>(esp(s));
    esp(s) += 4 + stack_bytes;
}

uint32_t stack_arg(GuestState& s, unsigned index) { return mem::read<uint32_t>(esp(s) + 4 + 4 * index); }

// Cross-thread mirror of diagnostics.fps_counter: the game thread writes it
// on toggle/restore and re-publishes it below, the Android UI thread reads it
// through ma_host_android_fps_counter() for the Java overlay. Starts at the
// schema default; the UI thread never touches mod_settings() (its globals are
// written by the game thread at startup, so a UI-thread read could race).
std::atomic<bool>& fps_mirror() {
    static std::atomic<bool> mirror(true);
    return mirror;
}

// Re-publishes the setting into the mirror. Game thread only (menu draws and
// the toggle), so the UI thread's atomic read is the only cross-thread access.
void sync_fps_mirror() {
    try {
        fps_mirror().store(mod_settings().flag("diagnostics.fps_counter"), std::memory_order_relaxed);
    } catch (...) {
        // Schema without the key: startup already failed; keep the default.
    }
}

// Mid-hook on the option switch dispatcher (manifest target ma_menu_option).
// Fires for every menu option interaction; only action 45 diverts. Hub rows
// (screen 7) cycle settings, reset defaults or switch to a category page;
// page rows (screen 8) cycle the active category's settings.
uint32_t ma_menu_option(GuestState& s, uint32_t pc) {
    if (edx(s) != kToggleRemapIndex) {
        return pc;
    }
    uint32_t mgr = esi(s);
    int screen = static_cast<int8_t>(mem::read<uint8_t>(mgr + kManagerScreen));
    uint32_t row = mem::read<uint32_t>(mgr + kManagerRow);
    const MenuRowDef* def = nullptr;
    const unsigned category = menu_active_category();
    bool is_link = false;
    if (screen == static_cast<int>(kHubScreen)) {
        if (row > kHubRows) {
            return pc;
        }
        uint32_t addr = kActionTable + static_cast<uint32_t>(screen) * kMenuScreenSize + row * kMenuRowSize;
        if (mem::read<uint8_t>(addr) != kToggleAction) {
            return pc;
        }
        def = menu_hub_row(row);
        if (!def) {
            return kOptionHandled;
        }
        is_link = def->kind == MenuRowKind::Link;
    } else if (screen == static_cast<int>(kPageScreen)) {
        uint32_t addr = kActionTable + static_cast<uint32_t>(screen) * kMenuScreenSize + row * kMenuRowSize;
        if (mem::read<uint8_t>(addr) != kToggleAction) {
            return pc;
        }
        def = menu_page_row(category, row);
        if (!def) {
            return kOptionHandled;
        }
    } else {
        return pc;
    }
    // ProcessMenuOptions (0x57cd50, thiscall) takes the left/right direction
    // as its first stack argument (int8: -1 left, +1 right, 0 accept). At
    // this hook it has pushed ebx, esi and edi, so it sits at esp+16.
    // Left cycles backwards; accept and right cycle forwards.
    const int dir = static_cast<int8_t>(mem::read<uint8_t>(esp(s) + 16));
    try {
        if (is_link) {
            // Category link: rewrite the whole screen-8 record for the target
            // category (226 bytes at 0x8CE718, zeroing stale rows of longer
            // pages), record the category, then switch to screen 8 with the
            // same manager writes 0x573680 makes for a plain target, minus
            // the mission-pack fixups that never run in this port: previous
            // screen, row 0, current screen, plus the two fields 0x57cd30
            // resets on every vanilla switch. Any direction activates (the
            // rewrite is idempotent); vanilla then has nothing left to do,
            // so swallow the action like a settings row.
            const unsigned target = def->category;
            if (target >= menu_page_count()) {
                return kOptionHandled;
            }
            if (target == kDriversCategory) {
                menu_driver_refresh(); // IMPORT shows up when re-entering
            }
            auto blob = menu_page_screen(target);
            for (size_t i = 0; i < blob.size(); ++i) {
                mem::write<uint8_t>(kPageScreenAddr + i, blob[i]);
            }
            menu_set_active_category(target);
            mem::write<uint8_t>(mgr + kManagerPrevScreen, static_cast<uint8_t>(screen));
            mem::write<uint32_t>(mgr + kManagerRow, 0);
            mem::write<uint8_t>(mgr + kManagerScreen, static_cast<uint8_t>(kPageScreen));
            mem::write<uint32_t>(mgr + kManagerField1B18, 0);
            mem::write<uint32_t>(mgr + kManagerField1AEC, 0x12c);
            std::fprintf(stderr, "[MENU] page -> %s\n", menu_page(target)->title_gxt);
            return kOptionHandled;
        }
        // mod_settings() is const-only by file ownership (mod_settings.* is
        // owned by another wave); the underlying global is non-const, so this
        // cast is well-defined and is the only runtime write path.
        settings::Values& values = const_cast<settings::Values&>(mod_settings());
        const bool applied = (screen == static_cast<int>(kHubScreen)) ? menu_apply_row(values, row, dir)
                                                                      : menu_apply_page_row(values, category, row, dir);
        if (!applied) {
            return kOptionHandled;
        }
        if (def->setting[0] == '\0') {
            // Driver page rows carry no settings key (the selection lives in
            // files/vkdrivers/selected): log the live label instead of a
            // key=value pair. The settings file is still saved below, since
            // applying a custom driver flips graphics.renderer to vulkan.
            std::fprintf(stderr, "[MENU] %s\n", menu_row_text(values, *def).c_str());
            if (def->kind == MenuRowKind::DriverImport && menu_consume_import_request()) {
#ifdef __ANDROID__
                ma_host_android_request_ui(1);
#else
                std::fprintf(stderr, "[MENU] driver import needs the Android picker\n");
#endif
            }
        } else {
            std::fprintf(stderr, "[MENU] %s -> %s\n", def->setting[0] ? def->setting : "(restore)",
                         def->kind == MenuRowKind::Restore ? "defaults" : values.raw(def->setting).c_str());
        }
        if (def->kind == MenuRowKind::Restore) {
            sync_fps_mirror();
        } else if (std::string_view(def->setting) == "diagnostics.fps_counter") {
            fps_mirror().store(values.flag(def->setting), std::memory_order_relaxed);
        }
        auto path = settings::settings_file();
        if (!path.empty()) {
            if (auto saved = settings::save_values(path, values); !saved) {
                std::fprintf(stderr, "[MENU] cannot save %s: %s\n", path.string().c_str(),
                             saved.error().c_str());
            }
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[MENU] toggle failed: %s\n", e.what());
    }
    return kOptionHandled;
}

// CText::Get fallback (manifest target ma_menu_text, GOODBOY pattern): serve
// the custom "MA_*" keys, forward everything else to the original.
Memory* ma_menu_text(GuestState& s, uint32_t, Memory* m) {
    // Re-publish the setting into the UI overlay mirror whenever it may have
    // changed, so a relaunch with diagnostics.fps_counter=false hides the
    // overlay from the first menu draw (the title screen) without any startup
    // hook: file-loaded and --set values bump the generation counter, while a
    // missing file leaves generation at 0 and the mirror at the schema
    // default. Game thread only (menu draws), so no cross-thread reads.
    static uint64_t seen = 0;
    try {
        uint64_t now = mod_settings().generation();
        if (now != seen) {
            seen = now;
            sync_fps_mirror();
        }
    } catch (...) {
    }
    uint32_t key_addr = stack_arg(s, 0);
    std::string key = mem::read_cstr(key_addr, 8);
    uint32_t text = 0;
    bool custom = true;
    if (key == "MA_MOD") {
        static const uint32_t mod = guest_literal("MODERN");
        text = mod;
    } else if (const MenuRowDef* found = menu_find_row(key); found != nullptr) {
        // Hub links/settings and every category page row (page titles reuse
        // their hub link key, so a page title resolves here too).
        try {
            settings::Values& values = const_cast<settings::Values&>(mod_settings());
            text = literal_for(menu_row_text(values, *found));
        } catch (...) {
            text = literal_for(std::string(found->base) + ": --");
        }
    } else {
        custom = false;
        text = guest_call<Conv::thiscall, uint32_t>(s, redirect_original(), ecx(s), key_addr);
    }
    if (custom) {
        static bool logged = false;
        if (!logged) {
            logged = true;
            std::fprintf(stderr, "[MENU] custom text for \"%s\" at site 0x%08x\n", key.c_str(), redirect_site());
        }
    }
    eax(s) = text;
    return_to_caller(s, 4);
    return m;
}

constexpr NativeSymbol kSymbols[] = {
    {"ma_menu_text", ma_menu_text},
};

constexpr MidHookSymbol kMidHooks[] = {
    {"ma_menu_option", ma_menu_option},
};

} // namespace

std::span<const NativeSymbol> menu_frontend_symbols() { return kSymbols; }

std::span<const MidHookSymbol> menu_frontend_mid_hooks() { return kMidHooks; }

extern "C" int ma_host_android_fps_counter(void) {
    return fps_mirror().load(std::memory_order_relaxed) ? 1 : 0;
}

} // namespace ma::host::native

#endif // MENU_FRONTEND_LOGIC_ONLY
