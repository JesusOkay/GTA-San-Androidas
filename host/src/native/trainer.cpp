#include "natives.hpp"

#include "../dispatch.hpp"
#include "../guest_memory.hpp"
#include "../input/input_state.hpp"
#include "../mod_settings.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>

namespace ma::host::native {

namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kApplyCheat = 0x00438370;
constexpr uint32_t kCheatsActive = 0x00969130;
constexpr uint32_t kUserPause = 0x00b7cb49;
constexpr uint32_t kMenuActive = 0x00ba67a4;
constexpr uint32_t kPlayerPed = 0x00b7cd98;
constexpr uint32_t kRsGlobalWidth = 0x00c17044;
constexpr uint32_t kRsGlobalHeight = 0x00c17048;
constexpr uint32_t kDrawRect = 0x00727b60;
constexpr uint32_t kFontSetScale = 0x00719380;
constexpr uint32_t kFontSetColor = 0x00719430;
constexpr uint32_t kFontSetFontStyle = 0x00719490;
constexpr uint32_t kFontSetWrapx = 0x007194d0;
constexpr uint32_t kFontSetRightJustifyWrap = 0x007194f0;
constexpr uint32_t kFontSetAlphaFade = 0x00719500;
constexpr uint32_t kFontSetDropColor = 0x00719510;
constexpr uint32_t kFontSetEdge = 0x00719590;
constexpr uint32_t kFontSetProportional = 0x007195b0;
constexpr uint32_t kFontSetBackground = 0x007195c0;
constexpr uint32_t kFontSetJustify = 0x00719600;
constexpr uint32_t kFontSetOrientation = 0x00719610;
constexpr uint32_t kFontPrintString = 0x0071a700;
constexpr uint32_t kFontDrawFonts = 0x0071a210;

constexpr uint8_t kVkReturn = 0x0d;
constexpr uint8_t kVkBack = 0x08;
constexpr uint8_t kVkLeft = 0x25;
constexpr uint8_t kVkUp = 0x26;
constexpr uint8_t kVkRight = 0x27;
constexpr uint8_t kVkDown = 0x28;
constexpr uint8_t kVkF5 = 0x74;

constexpr uint8_t kFontSubtitles = 1;
constexpr uint8_t kFontMenu = 2;
constexpr uint8_t kAlignLeft = 1;
constexpr uint8_t kAlignRight = 2;

constexpr int kVisibleRows = 16;
constexpr auto kRepeatDelay = std::chrono::milliseconds(380);
constexpr auto kRepeatInterval = std::chrono::milliseconds(70);
constexpr auto kStatusTime = std::chrono::milliseconds(2500);
constexpr uint32_t kTextSlots = 48;
constexpr uint32_t kTextSlotSize = 96;

struct Cheat {
    uint8_t id;
    std::string_view name;
    bool toggle;
};

struct Category {
    std::string_view name;
    std::span<const Cheat> cheats;
};

constexpr Cheat kPlayer[] = {
    {3, "Health, armour and 250,000", false},
    {61, "Infinite health", true},
    {62, "Infinite lung capacity", true},
    {68, "Never hungry", true},
    {60, "Mega jump", true},
    {49, "Huge bunny hop", true},
    {67, "Mega punch", true},
    {71, "Adrenaline mode", true},
    {79, "Max respect", true},
    {80, "Max sex appeal", true},
    {83, "Max driving skills", false},
    {36, "Fat CJ", false},
    {37, "Muscular CJ", false},
    {38, "Skinny CJ", false},
    {29, "Suicide", false},
};

constexpr Cheat kWanted[] = {
    {65, "Never wanted", true},
    {4, "Wanted level up two stars", false},
    {5, "Clear wanted level", false},
    {66, "Six star wanted level", false},
};

constexpr Cheat kWeapons[] = {
    {0, "Weapon set 1 (thug's tools)", false},
    {1, "Weapon set 2 (professional tools)", false},
    {2, "Weapon set 3 (nutter tools)", false},
    {72, "Infinite ammo, no reload", true},
    {73, "Full weapon aiming while driving", true},
    {82, "Hitman level for all weapons", false},
};

constexpr Cheat kVehicles[] = {
    {17, "Rhino", false},
    {84, "Hunter", false},
    {50, "Hydra", false},
    {51, "Vortex hovercraft", false},
    {88, "Stunt plane", false},
    {89, "Monster truck", false},
    {85, "Quad", false},
    {18, "Bloodring Banger", false},
    {19, "Rancher", false},
    {20, "Hotring Racer", false},
    {21, "Hotring Racer 2", false},
    {22, "Romero (hearse)", false},
    {23, "Stretch", false},
    {24, "Trashmaster", false},
    {25, "Caddy", false},
    {86, "Tanker", false},
    {87, "Dozer", false},
    {64, "Jetpack", false},
    {63, "Parachute", false},
};

constexpr Cheat kDriving[] = {
    {28, "Perfect handling", true},
    {53, "All cars have nitro", true},
    {81, "Taxis have nitro and hop", true},
    {48, "Cars fly", true},
    {35, "Boats fly", true},
    {27, "Only wheels visible", true},
    {54, "Cars float away when hit", true},
    {52, "Cars explode on contact", true},
    {30, "All green lights", true},
    {31, "Aggressive drivers", true},
    {74, "Reduced traffic", true},
    {32, "Pink traffic", true},
    {33, "Black traffic", true},
    {46, "Cheap cars traffic", true},
    {47, "Fast cars traffic", true},
    {75, "Country traffic", true},
    {26, "Blow up all cars", false},
};

constexpr Cheat kPeds[] = {
    {69, "Riot mode", true},
    {16, "Everyone is armed", true},
    {14, "Pedestrians attack each other", true},
    {15, "Pedestrians attack CJ", true},
    {40, "Pedestrians attack CJ with weapons", true},
    {42, "Gang members everywhere", true},
    {43, "Gangs control the streets", true},
    {76, "Recruit anyone (9mm)", true},
    {78, "Recruit anyone (rockets)", true},
    {39, "Elvis is everywhere", true},
    {41, "Beach party theme", true},
    {44, "Ninja theme", true},
    {70, "Funhouse theme", true},
    {77, "Rural theme", true},
    {45, "Women follow CJ", true},
};

constexpr Cheat kWorld[] = {
    {6, "Sunny weather", false},
    {7, "Very sunny weather", false},
    {8, "Overcast weather", false},
    {9, "Rainy weather", false},
    {10, "Foggy weather", false},
    {57, "Thunderstorm", false},
    {58, "Sandstorm", false},
    {55, "Always midnight", true},
    {56, "Orange sky, 21:00", true},
    {11, "Faster clock", true},
    {12, "Faster gameplay", false},
    {13, "Slower gameplay", false},
};

constexpr Category kCategories[] = {
    {"Player", kPlayer},    {"Wanted level", kWanted}, {"Weapons", kWeapons}, {"Vehicles", kVehicles},
    {"Driving", kDriving},  {"Pedestrians", kPeds},    {"World", kWorld},
};
constexpr int kCategoryCount = static_cast<int>(std::size(kCategories));

struct KeyRepeat {
    bool was_down = false;
    Clock::time_point next{};
};

struct Trainer {
    bool open = false;
    uint8_t saved_pause = 0;
    int category = 0;
    int row = 0;
    int scroll = 0;
    int pending = -1;
    const Cheat* status_cheat = nullptr;
    Clock::time_point status_until{};
    std::array<KeyRepeat, 256> keys{};
    uint32_t pad_buttons = 0;
};

Trainer g_trainer;

bool enabled() { return mod_settings().flag("trainer.enabled"); }

bool cheat_active(uint8_t id) { return mem::read<uint8_t>(kCheatsActive + id) != 0; }

const Category& current_category() { return kCategories[g_trainer.category]; }

bool key_pressed(uint8_t vk, bool repeat) {
    auto& k = g_trainer.keys[vk];
    bool down = input::vk_down(vk);
    auto now = Clock::now();
    bool fire = false;
    if (down && !k.was_down) {
        fire = true;
        k.next = now + kRepeatDelay;
    } else if (down && repeat && now >= k.next) {
        fire = true;
        k.next = now + kRepeatInterval;
    }
    k.was_down = down;
    return fire;
}

bool pad_pressed(const input::PadState& pad, input::PadButton b) {
    uint32_t bit = 1u << static_cast<unsigned>(b);
    return pad.pressed(b) && (g_trainer.pad_buttons & bit) == 0;
}

void open_trainer() {
    g_trainer.open = true;
    g_trainer.saved_pause = mem::read<uint8_t>(kUserPause);
    mem::write<uint8_t>(kUserPause, 1);
}

void close_trainer(bool restore_pause) {
    g_trainer.open = false;
    if (restore_pause) {
        mem::write<uint8_t>(kUserPause, g_trainer.saved_pause);
    }
}

void move_row(int delta) {
    int count = static_cast<int>(current_category().cheats.size());
    g_trainer.row = (g_trainer.row + delta + count) % count;
    if (g_trainer.row < g_trainer.scroll) {
        g_trainer.scroll = g_trainer.row;
    } else if (g_trainer.row >= g_trainer.scroll + kVisibleRows) {
        g_trainer.scroll = g_trainer.row - kVisibleRows + 1;
    }
}

void move_category(int delta) {
    g_trainer.category = (g_trainer.category + delta + kCategoryCount) % kCategoryCount;
    g_trainer.row = 0;
    g_trainer.scroll = 0;
}

void update_input() {
    bool f5 = key_pressed(kVkF5, false);
    bool up = key_pressed(kVkUp, true);
    bool down = key_pressed(kVkDown, true);
    bool left = key_pressed(kVkLeft, true);
    bool right = key_pressed(kVkRight, true);
    bool enter = key_pressed(kVkReturn, false);
    bool back = key_pressed(kVkBack, false);
    input::PadState pad = input::pad_state();
    bool pad_up = pad_pressed(pad, input::PadButton::up);
    bool pad_down = pad_pressed(pad, input::PadButton::down);
    bool pad_left = pad_pressed(pad, input::PadButton::left);
    bool pad_right = pad_pressed(pad, input::PadButton::right);
    bool pad_apply = pad_pressed(pad, input::PadButton::south);
    bool pad_close = pad_pressed(pad, input::PadButton::east);
    g_trainer.pad_buttons = pad.buttons;

    bool menu = mem::read<uint8_t>(kMenuActive) != 0;
    bool player = mem::read<uint32_t>(kPlayerPed) != 0;
    if (g_trainer.open && (menu || !player)) {
        close_trainer(false);
        return;
    }
    if (!g_trainer.open) {
        if (f5 && !menu && player) {
            open_trainer();
        }
        return;
    }
    if (f5 || back || pad_close) {
        close_trainer(true);
        return;
    }
    if (up || pad_up) {
        move_row(-1);
    }
    if (down || pad_down) {
        move_row(1);
    }
    if (left || pad_left) {
        move_category(-1);
    }
    if (right || pad_right) {
        move_category(1);
    }
    if (enter || pad_apply) {
        g_trainer.pending = g_trainer.row;
    }
}

void apply_pending(GuestState& s) {
    if (g_trainer.pending < 0) {
        return;
    }
    const auto& cheats = current_category().cheats;
    int index = std::min(g_trainer.pending, static_cast<int>(cheats.size()) - 1);
    g_trainer.pending = -1;
    const Cheat& cheat = cheats[static_cast<size_t>(index)];
    guest_call<Conv::cdecl_>(s, kApplyCheat, static_cast<uint32_t>(cheat.id));
    g_trainer.status_cheat = &cheat;
    g_trainer.status_until = Clock::now() + kStatusTime;
    std::fprintf(stderr, "[TRAINER] %.*s%s\n", static_cast<int>(cheat.name.size()), cheat.name.data(),
                 cheat.toggle ? (cheat_active(cheat.id) ? ": on" : ": off") : "");
}

uint32_t rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return static_cast<uint32_t>(r) | static_cast<uint32_t>(g) << 8 | static_cast<uint32_t>(b) << 16 |
           static_cast<uint32_t>(a) << 24;
}

struct Painter {
    GuestState& s;
    float unit;
    uint32_t next_slot = 0;

    static uint32_t text_pool() {
        static const uint32_t pool = allocator().alloc(kTextSlots * kTextSlotSize);
        return pool;
    }

    static uint32_t rect_buffer() {
        static const uint32_t buffer = allocator().alloc(16);
        return buffer;
    }

    static uint32_t color_buffer() {
        static const uint32_t buffer = allocator().alloc(4);
        return buffer;
    }

    void rect(float left, float top, float right, float bottom, uint32_t color) {
        uint32_t r = rect_buffer();
        mem::write<float>(r, left);
        mem::write<float>(r + 4, bottom);
        mem::write<float>(r + 8, right);
        mem::write<float>(r + 12, top);
        mem::write<uint32_t>(color_buffer(), color);
        guest_call<Conv::cdecl_>(s, kDrawRect, r, color_buffer());
    }

    void font(uint8_t style, float sx, float sy, uint8_t align) {
        guest_call<Conv::cdecl_>(s, kFontSetFontStyle, static_cast<uint32_t>(style));
        guest_call<Conv::cdecl_>(s, kFontSetScale, sx * unit, sy * unit);
        guest_call<Conv::cdecl_>(s, kFontSetOrientation, static_cast<uint32_t>(align));
    }

    void text(float x, float y, std::string_view str, uint32_t color) {
        if (next_slot >= kTextSlots) {
            return;
        }
        uint32_t at = text_pool() + next_slot++ * kTextSlotSize;
        std::string clipped(str.substr(0, kTextSlotSize - 1));
        mem::write_cstr(at, clipped);
        guest_call<Conv::cdecl_>(s, kFontSetColor, color);
        guest_call<Conv::cdecl_>(s, kFontPrintString, x, y, at);
    }
};

void draw_trainer(GuestState& s) {
    float w = static_cast<float>(mem::read<int32_t>(kRsGlobalWidth));
    float h = static_cast<float>(mem::read<int32_t>(kRsGlobalHeight));
    if (w <= 0.0f || h <= 0.0f) {
        return;
    }
    Painter p{s, h / 448.0f};
    float u = p.unit;
    const Category& cat = current_category();
    int count = static_cast<int>(cat.cheats.size());
    int rows = std::min(count, kVisibleRows);

    float left = 24.0f * u;
    float right = left + 250.0f * u;
    float top = 36.0f * u;
    float title_h = 22.0f * u;
    float tab_h = 18.0f * u;
    float row_h = 13.0f * u;
    float footer_h = 30.0f * u;
    float list_top = top + title_h + tab_h + 4.0f * u;
    float bottom = list_top + rows * row_h + 4.0f * u + footer_h;
    float pad = 8.0f * u;

    p.rect(left, top, right, bottom, rgba(0, 0, 0, 190));
    p.rect(left, top, right, top + title_h, rgba(20, 44, 82, 235));
    p.rect(left, top + title_h, right, top + title_h + tab_h, rgba(12, 26, 48, 220));
    float sel_top = list_top + (g_trainer.row - g_trainer.scroll) * row_h;
    p.rect(left + 2.0f * u, sel_top, right - 2.0f * u, sel_top + row_h, rgba(54, 104, 168, 210));
    p.rect(left, bottom - footer_h, right, bottom - footer_h + 1.0f * u, rgba(80, 80, 80, 200));

    guest_call<Conv::cdecl_>(s, kFontSetAlphaFade, 255.0f);
    guest_call<Conv::cdecl_>(s, kFontSetBackground, 0u, 0u);
    guest_call<Conv::cdecl_>(s, kFontSetProportional, 1u);
    guest_call<Conv::cdecl_>(s, kFontSetJustify, 0u);
    guest_call<Conv::cdecl_>(s, kFontSetWrapx, w);
    guest_call<Conv::cdecl_>(s, kFontSetRightJustifyWrap, 0.0f);
    guest_call<Conv::cdecl_>(s, kFontSetEdge, 1u);
    guest_call<Conv::cdecl_>(s, kFontSetDropColor, rgba(0, 0, 0, 255));

    p.font(kFontMenu, 0.55f, 1.05f, kAlignLeft);
    p.text(left + pad, top + 3.0f * u, "Trainer", rgba(226, 192, 99, 255));

    p.font(kFontSubtitles, 0.36f, 0.82f, kAlignLeft);
    p.text(left + pad, top + title_h + 3.0f * u, cat.name, rgba(255, 255, 255, 255));
    p.font(kFontSubtitles, 0.36f, 0.82f, kAlignRight);
    p.text(right - pad, top + title_h + 3.0f * u,
           std::to_string(g_trainer.category + 1) + "/" + std::to_string(kCategoryCount), rgba(170, 170, 170, 255));

    for (int i = 0; i < rows; ++i) {
        int index = g_trainer.scroll + i;
        const Cheat& cheat = cat.cheats[static_cast<size_t>(index)];
        float y = list_top + i * row_h + 1.5f * u;
        bool selected = index == g_trainer.row;
        p.font(kFontSubtitles, 0.34f, 0.76f, kAlignLeft);
        p.text(left + pad, y, cheat.name, selected ? rgba(255, 255, 255, 255) : rgba(205, 205, 205, 255));
        if (cheat.toggle) {
            bool on = cheat_active(cheat.id);
            p.font(kFontSubtitles, 0.34f, 0.76f, kAlignRight);
            p.text(right - pad, y, on ? "ON" : "OFF", on ? rgba(120, 210, 120, 255) : rgba(150, 150, 150, 255));
        }
    }
    float footer = bottom - footer_h + 4.0f * u;
    if (count > kVisibleRows) {
        p.font(kFontSubtitles, 0.30f, 0.66f, kAlignRight);
        p.text(right - pad, footer + 12.0f * u,
               std::to_string(g_trainer.row + 1) + " of " + std::to_string(count), rgba(150, 150, 150, 255));
    }

    p.font(kFontSubtitles, 0.30f, 0.66f, kAlignLeft);
    if (g_trainer.status_cheat && Clock::now() < g_trainer.status_until) {
        const Cheat& c = *g_trainer.status_cheat;
        std::string line(c.name);
        line += c.toggle ? (cheat_active(c.id) ? ": on" : ": off") : ": done";
        p.text(left + pad, footer, line, rgba(226, 192, 99, 255));
    } else {
        p.text(left + pad, footer, "Up/Down: choose   Enter: apply", rgba(170, 170, 170, 255));
    }
    p.text(left + pad, footer + 12.0f * u, "Left/Right: category   F5: close", rgba(170, 170, 170, 255));
    guest_call<Conv::cdecl_>(s, kFontDrawFonts);
}

Memory* trainer_process(GuestState& s, uint32_t, Memory* m) {
    if (enabled()) {
        update_input();
        apply_pending(s);
    }
    guest_call<Conv::cdecl_>(s, redirect_original());
    eip(s) = mem::read<uint32_t>(esp(s));
    esp(s) += 4;
    return m;
}

Memory* trainer_draw(GuestState& s, uint32_t, Memory* m) {
    guest_call<Conv::cdecl_>(s, redirect_original());
    if (g_trainer.open && enabled()) {
        draw_trainer(s);
    }
    eip(s) = mem::read<uint32_t>(esp(s));
    esp(s) += 4;
    return m;
}

constexpr NativeSymbol kSymbols[] = {
    {"tr_process", trainer_process},
    {"tr_draw", trainer_draw},
};

}

std::span<const NativeSymbol> trainer_symbols() { return kSymbols; }

}
