// Graphics options (GFXMEM): aniso / trilinear / texture quality / vegetation /
// reflections / streaming budget + the graphics.preset applier.
//
// Guest facts (PC 1.0 US, out/android-game/exe/gta_sa.exe, llvm-objdump 23.1.5):
// - 0x005b8e64: `movl $0x32000000, 0x8a5a80` — CStreaming::Init2 writes the
//   50 MiB default into CStreaming::ms_memoryAvailable (0x8a5a80); the
//   manifest/native.yaml data_poke replaces it with 512 MiB (0x20000000).
//   This module re-pokes 0x8a5a80 live from memory.streaming_budget_mb.
// - 0x8e4cb4 is the matching "used" counter (d3d9.cpp log_pools prints
//   used/budget from 0x8e4cb4/0x8a5a80 every 300 frames when pool_stats is on).
// - 0x00a9ae54 (kFxQuality/kVisualQuality = 0x00a9ae00 + 0x54; base 0x00a9ae00
//   is referenced as an absolute in the image): >=2 keeps the full grass
//   distance (project2dfx.cpp), >=3 selects the 2048 mirror raster and >=1
//   the extra directionals (silentpatch.cpp). Values are INFERRED as
//   Low=0/Med=1/High=2/V.High=3 (needs M4 menu screenshots to confirm).
// - 0x008d132c (kGrassFar) and 0x00858b8c (kGrassLowQualityScale) are absolute
//   references in the image; 0x00b6f118 (camera LOD multiplier) likewise.
// - 0x007fb230 (kRwRasterCreate): 16-byte aligned function start (NOP padding
//   at 0x7fb22c-0x7fb22f), used for the mirror colour/z rasters.
// - 0x00c7c71c/0x00c7c720 (mirror colour/z), 0x00c9c050 (MSAA values) match the
//   long-standing silentpatch users of the same addresses.
//
// Model: pure scalar helpers below (GRAPHICS_LOGIC_ONLY, Linux ctest) + a thin
// host layer that reads mods/settings.yaml keys and pokes guest memory. No new
// manifest hooks: every change rides on an existing hook (sampler_desc per
// draw, procedural_draw_distance per procedural object, create_mirror_buffers
// once at boot), so no game re-lift is needed and no natives.cpp entry is
// added. Classic = today's behaviour exactly: every default below is the
// current value (aniso 1, trilinear off, texture full, vegetation 1.0,
// reflections game-driven, budget 512 MiB).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "graphics.hpp"

#ifndef GRAPHICS_LOGIC_ONLY
#include "../gfx/renderer.hpp"
#include "../guest_memory.hpp"
#include "../input/input_state.hpp"
#include "../input/keys.hpp"
#include "../input/touch_map.hpp"
#include "../input/rumble.hpp"
#include "../mod_settings.hpp"
#include "../win32/user32.hpp"

#include <atomic>
#include <cstdio>
#include <string>
#endif

namespace ma::host::native::graphics {

// --- Pure logic (also compiled with GRAPHICS_LOGIC_ONLY for ctest) ---

// Valid aniso choices; anything else rounds down to the nearest valid value.
int clamp_aniso_choice(int v) {
    if (v <= 1) {
        return 1;
    }
    if (v <= 2) {
        return 2;
    }
    if (v <= 4) {
        return 4;
    }
    if (v <= 8) {
        return 8;
    }
    return 16;
}

// Caps clamp: backends ignore aniso when unsupported (GLES checks the
// EXT flag, Vulkan checks samplerAnisotropy), so clamping to 1 keeps the
// game path pixel-identical on hardware without the feature.
int effective_aniso(int requested, int caps_max) {
    if (caps_max <= 1) {
        return 1;
    }
    return clamp_aniso_choice(std::min(requested, std::clamp(caps_max, 1, 16)));
}

// D3DTEXF values: NONE=0, POINT=1, LINEAR=2, ANISOTROPIC=3.
uint8_t mip_for_trilinear(uint8_t game_mip, bool trilinear_on) {
    if (!trilinear_on || game_mip == 0) {
        return game_mip;  // off = passthrough; never enable mipmapping itself
    }
    return 2;  // LINEAR = trilinear when min is linear (backend maps >=2)
}

bool aniso_needs_upgrade(int effective) { return effective > 1; }

uint8_t minmag_for_aniso(uint8_t game_val, int effective) {
    if (effective <= 1 || game_val == 0) {
        return game_val;
    }
    return 3;  // ANISOTROPIC; the backends only apply max_anisotropy then
}

// texture_quality (V2): full keeps every mip, balanced skips the top mip
// (MIN_LOD bias +1), performance biases +2. "high" is accepted as an alias
// of "full" for the 09-audit naming.
int lod_bias_for_quality(const char* quality) {
    if (quality != nullptr) {
        if (std::strcmp(quality, "performance") == 0) {
            return 2;
        }
        if (std::strcmp(quality, "balanced") == 0) {
            return 1;
        }
    }
    return 0;
}

uint8_t max_mip_for_bias(uint8_t game_level, int bias) {
    if (bias <= 0) {
        return game_level;
    }
    // No mips in play (game disabled mipmapping): bias is meaningless.
    // The caller passes game_mip==0 through separately; kept here as well.
    return static_cast<uint8_t>(std::min(15, static_cast<int>(game_level) + bias));
}

float clamp_vegetation(float v) { return std::clamp(v, 0.5f, 1.5f); }

// FX-MIRROR: effective flip for one axis. Settings only flip gameplay: while
// the frontend menu is active (CMenuManager::m_bMenuActive) the axis stays
// off so menus stay readable. Both axes on = 180-degree rotation.
bool fx_mirror_effective(bool setting, bool menu_active) { return setting && !menu_active; }

// Mirror raster width. "game" (default) keeps vanilla FX-quality behaviour:
// 512 / 1024 / 2048 for quality 0 / 1-2 / 3+.
uint32_t mirror_width_for(int fx_quality, const char* setting) {
    if (setting != nullptr) {
        if (std::strcmp(setting, "512") == 0) {
            return 512;
        }
        if (std::strcmp(setting, "1024") == 0) {
            return 1024;
        }
        if (std::strcmp(setting, "2048") == 0) {
            return 2048;
        }
    }
    return fx_quality >= 3 ? 2048 : fx_quality >= 1 ? 1024 : 512;
}

// Engine streaming budget (V1): floor 64 keeps the Wasted-flicker fix working,
// ceiling 768 stays clear of the ~1.7 GiB arena (large blocks are abandoned,
// VirtualFree/MapView unmap are no-ops). Default 512 = today's poke.
int clamp_streaming_budget_mb(int mb) { return std::clamp(mb, 64, 768); }

uint32_t streaming_budget_bytes(int mb) {
    return static_cast<uint32_t>(clamp_streaming_budget_mb(mb)) * 1048576u;
}

// Preset table (values from docs/modern/15-graphics-options.md section 6).
// visual_quality: -1 = leave the game pref as-shipped (classic/custom).
// frame_limit: null = leave untouched (classic keeps the platform default:
// schema 30, Android CLASSIC_DEFAULTS 60).
struct GfxPreset {
    const char* name;
    int aniso;
    bool trilinear;
    const char* texture_quality;
    float vegetation;
    const char* reflections;
    int streaming_mb;
    const char* aa_mode;
    const char* frame_limit;
    double shadow_distance;
    double view_distance;
    double draw_distance;
    double detail_distance;
    bool distant_lights;
    bool distant_pools;
    bool searchlights;
    double distant_light_size;
    const char* distant_traffic;
    const char* upscale_mode;
    double upscale_scale;
    double upscale_sharpness;
    int visual_quality;
};

const GfxPreset kPresets[] = {
    {"classic", 1, false, "full", 1.0f, "game", 512, "off", nullptr, 1.0, 0.0, 1.0, 1.0, false, false,
     false, 1.0, "off", "native", 1.0, 1.0, -1},
    {"battery", 1, false, "performance", 0.5f, "512", 512, "off", "30", 1.0, 0.0, 1.0, 1.0, false,
     false, false, 1.0, "off", "native", 1.0, 1.0, 0},
    {"low", 2, true, "balanced", 0.75f, "512", 512, "off", "30", 1.0, 0.0, 1.0, 1.0, false, false,
     false, 1.0, "off", "native", 1.0, 1.0, 0},
    {"medium", 4, true, "balanced", 1.0f, "1024", 512, "fxaa", "30", 2.0, 150.0, 1.25, 1.25, true,
     false, true, 1.0, "lights", "native", 1.0, 1.0, 1},
    // aa "smaa" from the design table is pending T2; fxaa is the implemented
    // post-AA. shadow_resolution stays game-driven (M3 trace pending).
    {"high", 8, true, "full", 1.25f, "1024", 512, "fxaa", "30", 4.0, 300.0, 1.5, 1.5, true, true,
     true, 1.0, "vehicles", "native", 1.0, 1.0, 2},
    {"ultra", 16, true, "full", 1.5f, "2048", 512, "fxaa", "30", 4.0, 500.0, 1.5, 1.5, true, true,
     true, 1.25, "vehicles", "native", 1.0, 1.0, 3},
    {"performance", 2, true, "performance", 0.5f, "512", 512, "off", "30", 1.0, 0.0, 1.0, 1.0,
     false, false, false, 1.0, "off", "native", 1.0, 1.0, 0},
};

const GfxPreset* find_gfx_preset(const char* name) {
    if (name == nullptr) {
        return nullptr;
    }
    for (const auto& p : kPresets) {
        if (std::strcmp(p.name, name) == 0) {
            return &p;
        }
    }
    return nullptr;
}

// Only table presets write keys/game prefs. classic restores today's defaults
// (but never touches game prefs or the platform frame limit); custom and
// unknown names never write anything.
bool gfx_preset_uses_table(const char* name) {
    if (name == nullptr || std::strcmp(name, "custom") == 0) {
        return false;
    }
    return find_gfx_preset(name) != nullptr;
}

#ifndef GRAPHICS_LOGIC_ONLY

namespace {

constexpr uint32_t kStreamingBudget = 0x008a5a80;
constexpr uint32_t kVisualQuality = 0x00a9ae00 + 0x54;
constexpr uint32_t kMenuActive = 0x00ba67a4;      // CMenuManager::m_bMenuActive
// FrontEndMenuManager (0xBA6748) + 0x15d: CurrentScreen (gtasa-pc-matching
// Frontend.h:512); SCR_PAUSEMENU is aScreens index 41 (Menus.h).
constexpr uint32_t kMenuCurrentScreen = 0x00ba68a5;
constexpr uint8_t kScreenPauseMenu = 41;
constexpr uint8_t kScreenMap = 5;  // SCR_MAP (Menus.h enum order)
// CLoadingScreen::m_bActive (PC 1.0 US, verified in gta_sa.exe disasm:
// CLoadingScreen::Init 0x5902b0 writes 1, Shutdown 0x58ff10 writes 0).
constexpr uint32_t kLoadingActive = 0x00bab318;
struct Cached {
    uint64_t gen = 0;
    bool probed = false;
    bool have_aniso = false;
    bool have_trilinear = false;
    bool have_texq = false;
    bool have_veg = false;
    bool have_refl = false;
    bool have_budget = false;
    bool have_preset = false;
    bool have_upside_down = false;
    int aniso = 1;
    bool trilinear = false;
    int lod_bias = 0;
    float vegetation = 1.0f;
    std::string reflections = "game";
    int streaming_mb = 512;
    std::string preset = "classic";
    bool upside_down = false;
    std::string last_applied;
    bool preset_seeded = false;  // boot value recorded as already applied
    int last_poked_mb = -1;
    bool budget_logged = false;
};

Cached& cache() {
    static Cached c;
    return c;
}

void log_once_static(const char* text) {
    static std::string seen;
    if (seen != text) {
        seen = text;
        std::fprintf(stderr, "%s\n", text);
    }
}

int read_aniso_choice() {
    try {
        return std::stoi(mod_settings().choice("graphics.aniso"));
    } catch (...) {
    }
    try {
        return static_cast<int>(mod_settings().number("graphics.aniso"));
    } catch (...) {
    }
    return 1;
}

// Writes one preset row into live Values (other owners — upscale, project2dfx,
// frame pacing — read those keys themselves) + pokes the game visual-quality
// pref. Missing schema keys (orchestrator has not added them yet) are skipped
// so already-shipped presets keep working for the existing keys.
void apply_preset_row(const GfxPreset& row) {
    settings::Values& v = const_cast<settings::Values&>(mod_settings());
    auto set = [&](const char* key, const std::string& value) {
        if (auto r = v.set(key, value); !r) {
            std::fprintf(stderr, "[GFX] preset %s: skip %s (%s)\n", row.name, key, r.error().c_str());
        }
    };
    auto num = [](double d) { return std::to_string(d); };
    set("graphics.aniso", std::to_string(row.aniso));
    set("graphics.trilinear", row.trilinear ? "true" : "false");
    set("graphics.texture_quality", row.texture_quality);
    set("graphics.vegetation", num(row.vegetation));
    set("graphics.reflections", row.reflections);
    set("memory.streaming_budget_mb", std::to_string(row.streaming_mb));
    set("graphics.aa_mode", row.aa_mode);
    if (row.frame_limit != nullptr) {
        set("silentpatch.frame_limit", row.frame_limit);
    }
    set("project2dfx.shadow_distance", num(row.shadow_distance));
    set("project2dfx.view_distance", num(row.view_distance));
    set("project2dfx.draw_distance", num(row.draw_distance));
    set("project2dfx.detail_distance", num(row.detail_distance));
    set("project2dfx.distant_lights", row.distant_lights ? "true" : "false");
    set("project2dfx.distant_light_shadows", row.distant_pools ? "true" : "false");
    set("project2dfx.searchlights", row.searchlights ? "true" : "false");
    set("project2dfx.distant_light_size", num(row.distant_light_size));
    set("project2dfx.distant_traffic", row.distant_traffic);
    set("upscale.mode", row.upscale_mode);
    set("upscale.scale", num(row.upscale_scale));
    set("upscale.sharpness", num(row.upscale_sharpness));
    if (row.visual_quality >= 0) {
        mem::write<uint32_t>(kVisualQuality, static_cast<uint32_t>(row.visual_quality));
    }
    std::fprintf(stderr, "[GFX] preset %s applied (aniso %d trilinear %d tex %s veg %.2f refl %s)\n", row.name,
                 row.aniso, row.trilinear ? 1 : 0, row.texture_quality, static_cast<double>(row.vegetation),
                 row.reflections);
}

void refresh() {
    Cached& c = cache();
    const uint64_t gen = mod_settings().generation();
    if (c.probed && gen == c.gen) {
        return;
    }
    if (!c.probed) {
        c.probed = true;
        const settings::Schema& s = mod_schema();
        c.have_aniso = s.find("graphics.aniso") != nullptr;
        c.have_trilinear = s.find("graphics.trilinear") != nullptr;
        c.have_texq = s.find("graphics.texture_quality") != nullptr;
        c.have_veg = s.find("graphics.vegetation") != nullptr;
        c.have_refl = s.find("graphics.reflections") != nullptr;
        c.have_budget = s.find("memory.streaming_budget_mb") != nullptr;
        c.have_preset = s.find("graphics.preset") != nullptr;
        c.have_upside_down = s.find("effects.upside_down_screen") != nullptr;
    }
    const bool first_read = !c.preset_seeded;
    try {
        if (c.have_preset) {
            c.preset = mod_settings().choice("graphics.preset");
        }
    } catch (...) {
    }
    // One-shot semantics (schema notes): a preset applies when it CHANGES at
    // runtime (menu pick). The value already loaded at boot was applied when
    // it was picked; re-applying it every launch overwrote the saved keys and
    // the --set overrides (upscale.*, project2dfx.draw_distance, ...).
    if (first_read) {
        c.preset_seeded = true;
        c.last_applied = c.preset;
    }
    if (gfx_preset_uses_table(c.preset.c_str()) && c.preset != c.last_applied) {
        if (const GfxPreset* row = find_gfx_preset(c.preset.c_str())) {
            apply_preset_row(*row);
            c.last_applied = c.preset;
            // The menu saved the file when graphics.preset changed, before
            // this row existed in memory: persist it so it survives restarts
            // (boot never re-applies the preset; see first_read above).
            if (auto path = settings::settings_file(); !path.empty()) {
                if (auto saved = settings::save_values(path, mod_settings()); !saved) {
                    std::fprintf(stderr, "[GFX] preset %s: cannot save %s: %s\n", row->name,
                                 path.string().c_str(), saved.error().c_str());
                }
            }
        }
    }
    try {
        if (c.have_aniso) {
            c.aniso = clamp_aniso_choice(read_aniso_choice());
        }
    } catch (...) {
    }
    try {
        if (c.have_trilinear) {
            c.trilinear = mod_settings().flag("graphics.trilinear");
        }
    } catch (...) {
    }
    try {
        if (c.have_texq) {
            c.lod_bias = lod_bias_for_quality(mod_settings().choice("graphics.texture_quality").c_str());
        }
    } catch (...) {
    }
    try {
        if (c.have_veg) {
            c.vegetation = clamp_vegetation(static_cast<float>(mod_settings().number("graphics.vegetation")));
        }
    } catch (...) {
    }
    try {
        if (c.have_refl) {
            c.reflections = mod_settings().choice("graphics.reflections");
        }
    } catch (...) {
    }
    try {
        if (c.have_budget) {
            c.streaming_mb =
                clamp_streaming_budget_mb(static_cast<int>(mod_settings().number("memory.streaming_budget_mb")));
        }
    } catch (...) {
    }
    try {
        if (c.have_upside_down) {
            c.upside_down = mod_settings().flag("effects.upside_down_screen");
        }
    } catch (...) {
    }
    c.gen = mod_settings().generation();
}

}  // namespace

// Forward: defined below (cross-thread touch mirrors).
std::atomic<bool>& touch_ui_mirror();
std::atomic<int>& touch_context_mirror();
std::atomic<int>& touch_npc_mirror();

// Triangle (top face button, PadButton::north) on the touch overlay or a
// physical pad: both feed the same device pad state.
static bool triangle_held() {
    return ma::host::input::pad_state().pressed(ma::host::input::PadButton::north);
}

// Live budget poke (V1). The lifted data_poke already guarantees 512 MiB, so
// the default path writes the same value once and never again.
void graphics_tick() {
    refresh();
    ma::host::input::rumble_tick();
    Cached& c = cache();
    // Only the upside-down option flips the finished frame vertically; menus
    // and loading screens stay unflipped so their text stays readable.
    bool menu_active = false;
    bool loading_active = false;
    try {
        menu_active = mem::read<uint8_t>(kMenuActive) != 0;
        loading_active = mem::read<uint8_t>(kLoadingActive) != 0;
    } catch (...) {
    }
    const bool frontend = menu_active || loading_active;
    ma::gfx::set_screen_flip(false, fx_mirror_effective(c.upside_down, frontend));
    // Touch-UI mirror: the Android overlay polls this (game thread writes,
    // UI thread reads, same pattern as the fps mirror in menu_frontend.cpp).
    // Starts hidden so the overlay only appears once gameplay is confirmed.
    touch_ui_mirror().store(ma::host::input::touch::ui_visible(menu_active, loading_active),
                            std::memory_order_relaxed);
    // Touch context buttons: cutscene = CCutsceneMgr::ms_running (0xB5F851,
    // the flag highfps.cpp reads); vehicle = CWorld::Players[0].m_pPed
    // (0xB7CD98) -> CPed::m_nPedFlags (+0x46c) bit 0x100 bInVehicle
    // (Ped.h:162/321; same read as silentpatch.cpp:844).
    int context = 0;
    try {
        if (mem::read<uint8_t>(0x00b5f851) != 0) {
            context = 2;
        } else if (const uint32_t ped = mem::read<uint32_t>(0x00b7cd98)) {
            context = (mem::read<uint32_t>(ped + 0x46c) & 0x100) != 0 ? 1 : 0;
            // Bit 3: armed in a vehicle (drive-by possible). Entering a car
            // makes the drive-by weapon current (CPed::
            // RemoveWeaponWhenEnteringVehicle, Ped.cpp:3355); current slot =
            // m_nCurrentWeapon (+0x718), CWeapon m_WeaponSlots[] (+0x5a0,
            // 0x1c each: type +0, total ammo +0xc). Armed vehicles keep the
            // ped unarmed, so they never qualify.
            if (context == 1) {
                // Bit 4: this vehicle has a tunable radio. RadioType (+0x1b)
                // of gVehicleAudioSettings[model - 400] (0x860AF0, 0x24 each,
                // AEVehicleAudioEntity.cpp:132) == AE_RADIO (0); bikes (1),
                // emergency scanners (3) and radio-less vehicles (-1) do not.
                if (const uint32_t veh = mem::read<uint32_t>(ped + 0x58c)) {
                    const uint16_t model = mem::read<uint16_t>(veh + 0x22);
                    if (model >= 400 && model < 400 + 231 &&
                        mem::read<int8_t>(0x00860af0 + (model - 400u) * 0x24u + 0x1b) == 0) {
                        context |= 16;
                    }
                }
                const int8_t slot = mem::read<int8_t>(ped + 0x718);
                if (slot > 0 && slot < 13) {
                    const uint32_t w = ped + 0x5a0 + static_cast<uint32_t>(slot) * 0x1c;
                    if (mem::read<int32_t>(w) != 0 && mem::read<int32_t>(w + 0xc) > 0) {
                        context |= 8;
                    }
                }
            } else {
                // Bit 5: armed on foot (touch Circle auto-aim). Same slot
                // read as above (m_nCurrentWeapon +0x718 into m_WeaponSlots
                // +0x5a0, 0x1c each, type +0; Ped.cpp:3355); unarmed/fists is
                // type 0, so no ammo check: melee has nothing in +0xc.
                const int8_t slot = mem::read<int8_t>(ped + 0x718);
                if (slot > 0 && slot < 13) {
                    const uint32_t w = ped + 0x5a0 + static_cast<uint32_t>(slot) * 0x1c;
                    if (mem::read<int32_t>(w) != 0) {
                        context |= 32;
                    }
                }
            }
        }
    } catch (...) {
    }
    // Bit 6: a loading screen with no menu on top (boot, save load, interior
    // streaming): the overlay hides. CLoadingScreen::m_bActive stays set for
    // a few seconds after a save load while the world already draws, and the
    // main menu can show while it is still set, so menu wins. Bit 7: the
    // pause map (SCR_MAP = aScreens 5, Menus.h): the frontend reads Circle
    // (waypoint) and L2/R2 (zoom) there (Frontend.cpp:2729/2758/2825), so the
    // menu overlay shows those too.
    if (loading_active && !menu_active) {
        context |= 64;
    }
    try {
        if (menu_active && mem::read<uint8_t>(kMenuCurrentScreen) == kScreenMap) {
            context |= 128;
        }
    } catch (...) {
    }
    touch_context_mirror().store(context, std::memory_order_relaxed);
    // Touch NPC mirror: YES/NO + RECRUIT/DISBAND (touch_map.hpp kNpcYesNo /
    // kNpcRecruit), polled by the Java overlay with the context above.
    // - YES/NO: a random ped waits for CJ's answer (CPedToPlayerConversations
    //   ::m_State 0x969A20 == P2PSTATE_PEDHASOPENED, conversations.h/cpp: the
    //   4 s reply window), or CJ is on foot locked onto a ped (CPed::
    //   m_pEntLockOnTarget Ped.h:380 at +0x71c, CEntity::m_info Entity.h:117
    //   at +0x36, low 3 bits == ENTITY_TYPE_PED). Covers street chatter,
    //   dealers, prostitutes and scripted dialogues while aiming. A car
    //   solicit with no lock-on and no open P2P talk has no cheap global,
    //   so the buttons stay hidden there (documented fallback).
    // - RECRUIT/DISBAND: on foot locked onto a ped (CPlayerPed::
    //   ProcessGroupBehaviour reads GetGroupControlForward/Back while aiming;
    //   gang membership itself has no cheap signal, so it shows for any
    //   locked-on ped).
    int npc = 0;
    try {
        if (const uint32_t ped = mem::read<uint32_t>(0x00b7cd98)) {
            const bool in_vehicle = (mem::read<uint32_t>(ped + 0x46c) & 0x100) != 0;
            bool lock_ped = false;
            if (const uint32_t target = mem::read<uint32_t>(ped + 0x71c)) {
                lock_ped = (mem::read<uint8_t>(target + 0x36) & 7) == 3;
            }
            const bool p2p_open = mem::read<uint32_t>(0x00969a20) == 1;
            if (p2p_open || (!in_vehicle && lock_ped)) {
                npc |= 1;
            }
            if (!in_vehicle && lock_ped) {
                npc |= 2;
            }
        }
    } catch (...) {
    }
    touch_npc_mirror().store(npc, std::memory_order_relaxed);
    // input.joypad_controls (default on): CMenuManager::m_ControlMethod
    // (FrontEndMenuManager 0xBA6748 + 0xd0, Frontend.h:492) = 1 joypad, so
    // aiming/camera use the pad scheme the touch overlay and gamepads feed
    // (ControllerConfig.cpp checks it at runtime). Written only on mismatch.
    static uint64_t joy_gen = ~0ull;
    static bool joy_on = true;
    if (mod_settings().generation() != joy_gen) {
        joy_gen = mod_settings().generation();
        joy_on = mod_schema().find("input.joypad_controls") == nullptr || mod_settings().flag("input.joypad_controls");
    }
    try {
        if (joy_on && mem::read<uint8_t>(0x00ba6818) != 1) {
            mem::write<uint8_t>(0x00ba6818, 1);
        }
    } catch (...) {
    }
    // Triangle leaves the pause menu (touch or physical pad). The game backs
    // out of sub-screens with Triangle but explicitly not from SCR_PAUSEMENU
    // (Frontend_PC.cpp:2552); only Escape closes it there
    // (CMenuManager::SwitchMenuOnAndOff, Frontend.cpp:2183). Hold Escape
    // exactly while Triangle is held on that screen.
    static bool esc_held = false;
    bool want_esc = false;
    if (menu_active) {
        try {
            want_esc = mem::read<uint8_t>(kMenuCurrentScreen) == kScreenPauseMenu && triangle_held();
        } catch (...) {
        }
    }
    want_esc = want_esc || (esc_held && triangle_held());
    if (want_esc != esc_held) {
        if (const auto* esc = ma::host::input::key_for_name("escape")) {
            ma::host::win32::key_event(0, *esc, want_esc, false);
            esc_held = want_esc;
        }
    }
    if (!c.have_budget) {
        return;
    }
    if (c.streaming_mb == c.last_poked_mb) {
        return;
    }
    mem::write<uint32_t>(kStreamingBudget, streaming_budget_bytes(c.streaming_mb));
    c.last_poked_mb = c.streaming_mb;
    if (!c.budget_logged) {
        c.budget_logged = true;
        std::fprintf(stderr, "[GFX] streaming budget %d MiB at 0x%08x\n", c.streaming_mb, kStreamingBudget);
    }
}

// Caps clamp (d3d9 caps report MaxAnisotropy 16; the V2244 vkprobe has
// samplerAnisotropy + the GLES EXT, so 16 is the working max; backends gate
// unsupported hardware themselves).
ma::gfx::SamplerDesc graphics_override_sampler(ma::gfx::SamplerDesc d) {
    refresh();
    const Cached& c = cache();
    const int eff = effective_aniso(c.aniso, 16);
    d.max_anisotropy = static_cast<uint8_t>(eff);
    if (aniso_needs_upgrade(eff)) {
        d.min = minmag_for_aniso(d.min, eff);
        d.mag = minmag_for_aniso(d.mag, eff);
    }
    d.mip = mip_for_trilinear(d.mip, c.trilinear);
    if (d.mip != 0 && c.lod_bias > 0) {
        d.max_mip_level = max_mip_for_bias(d.max_mip_level, c.lod_bias);
    }
    return d;
}

float graphics_vegetation_scale() {
    refresh();
    return cache().vegetation;
}

uint32_t graphics_mirror_width(int fx_quality) {
    refresh();
    const Cached& c = cache();
    const uint32_t w = mirror_width_for(fx_quality, c.reflections.c_str());
    static uint32_t logged = 0;
    if (logged != w) {
        logged = w;
        std::fprintf(stderr, "[GFX] mirrors: %ux%u (reflections %s, FX quality %d; needs restart)\n", w, w / 2,
                     c.reflections.c_str(), fx_quality);
    }
    return w;
}

// Cross-thread touch-UI mirror (see graphics_tick): the game thread
// publishes whether the world is interactive (no menu, no loading screen);
// the Android UI thread reads it through ma_host_android_touch_ui().
std::atomic<bool>& touch_ui_mirror() {
    static std::atomic<bool> mirror(false);
    return mirror;
}

extern "C" int ma_host_android_touch_ui(void) {
    return touch_ui_mirror().load(std::memory_order_relaxed) ? 1 : 0;
}

std::atomic<int>& touch_context_mirror() {
    static std::atomic<int> mirror(0);
    return mirror;
}

std::atomic<int>& touch_npc_mirror() {
    static std::atomic<int> mirror(0);
    return mirror;
}

extern "C" int ma_host_android_touch_npc(void) { return touch_npc_mirror().load(std::memory_order_relaxed); }

extern "C" int ma_host_android_touch_context(void) { return touch_context_mirror().load(std::memory_order_relaxed); }

namespace {
std::atomic<int> g_touch_w{0};
std::atomic<int> g_touch_h{0};  // 0 = overlay hidden
}  // namespace

extern "C" void ma_host_android_set_touch_layout(int active, int width, int height) {
    g_touch_w.store(width, std::memory_order_relaxed);
    g_touch_h.store(active ? height : 0, std::memory_order_relaxed);
}

TouchLayout touch_layout() {
    TouchLayout l;
    l.width = g_touch_w.load(std::memory_order_relaxed);
    l.height = g_touch_h.load(std::memory_order_relaxed);
    l.active = l.width > 0 && l.height > 0;
    return l;
}

int touch_context() { return touch_context_mirror().load(std::memory_order_relaxed); }

#endif  // GRAPHICS_LOGIC_ONLY

}  // namespace ma::host::native::graphics
