// Touch -> pad mapping for the Android on-screen controls: a fixed,
// DuckStation-style gamepad (thin white strokes over dark translucent discs,
// drawn by TouchOverlayView; no Rockstar or DuckStation art or code).
//
// The Java overlay (android/.../TouchControls.java) mirrors this header
// one-to-one: same layout, same drag math, same pad-bit order; tested here
// in tests/input/test_touch_map.cpp. Bit indices match PadButton order
// (input_state.hpp: south=0, east=1, west=2, north=3, lb=4, rb=5, lt=6, rt=7,
// back=8, start=9, ls=10, rs=11, up=12, down=13, left=14, right=15), so the
// composed snapshot feeds set_device_pad() exactly like a physical gamepad
// (gamepad_android.cpp -> dinput8.cpp write_joystick_state); the game's own
// CPad logic then stays contextual (on foot vs in vehicle), like a real pad.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace ma::host::input::touch {

// PadButton bit indices (input_state.hpp order); the touch overlay sends the
// same bits a physical pad does for each face/shoulder button.
inline constexpr uint8_t kPadSouth = 0;  // cross
inline constexpr uint8_t kPadEast = 1;   // circle
inline constexpr uint8_t kPadWest = 2;   // square
inline constexpr uint8_t kPadNorth = 3;  // triangle
inline constexpr uint8_t kPadLb = 4;     // L1
inline constexpr uint8_t kPadRb = 5;     // R1
inline constexpr uint8_t kPadLt = 6;     // L2
inline constexpr uint8_t kPadRt = 7;     // R2
inline constexpr uint8_t kPadBack = 8;   // select
inline constexpr uint8_t kPadStart = 9;  // start (game maps joy start to escape) + pause
inline constexpr uint8_t kPadLs = 10;    // L3 (center button)
inline constexpr uint8_t kPadRs = 11;    // R3 (double-tap right zone)
inline constexpr uint8_t kPadUp = 12;    // d-pad up (PC joypad DI 13: GROUP_CONTROL_FWD / radio up)
inline constexpr uint8_t kPadDown = 13;  // d-pad down (PC joypad DI 15: GROUP_CONTROL_BWD / radio down)
inline constexpr uint8_t kPadLeft = 14;  // d-pad left (PC joypad DI 16: CONVERSATION_NO)
inline constexpr uint8_t kPadRight = 15;  // d-pad right (PC joypad DI 14: CONVERSATION_YES)

// Touch-mode HUD growth: while the overlay is up the radar and the HUD
// text/bars grow by this factor (phone readability); classic size otherwise.
// 1.3 = +30%, inside the asked ~25-40%.
inline constexpr float kTouchHudScale = 1.3f;
inline constexpr float kTouchRightScale = 1.5f;  // right HUD block only (quest item 2)
inline float touch_hud_scale(bool active) { return active ? kTouchHudScale : 1.0f; }
inline float touch_right_scale(bool active) { return active ? kTouchRightScale : 1.0f; }

// Only a finger landing on the stick (base radius x kStickGrab) grabs it, and
// the deflection is measured from that landing point (physical-stick feel:
// no jump on an off-center press). Any other non-button touch is a camera
// drag (right stick).
inline constexpr float kStickGrab = 1.2f;
// Fixed stick home (fractions) and base size (fraction of min(w, h)): the
// base radius is +30% over the original 0.140 so thumbs land it, and the home
// sits higher so the bigger base stays fully on-screen (2400x1080: base
// r 151 -> 197 px, center (384, 907) -> (384, 864)).
inline constexpr float kStickHomeX = 0.160f;
inline constexpr float kStickHomeY = 0.800f;
inline constexpr float kStickBaseR = 0.182f;
inline constexpr float kCamRange = 0.22f;  // camera full deflection, fraction of min(w, h)
inline constexpr float kDeadzone = 0.08f;  // same 8% as the physical-pad Java path

struct TouchButton {
    const char* id;  // stable id; shoulders/select carry a text label, faces a line symbol
    uint8_t pad;     // PadButton bit index
    float cx;        // center x, fraction of width
    float cy;        // center y, fraction of height (down-positive)
    float r;         // hit radius, fraction of min(width, height)
};

// One fixed set, always the same layout (proportions measured on the user's
// DuckStation reference screenshot): L2/L1 and R2/R1 as wide rounded
// rectangles down the outer edges (r = half height, half width = 2r), face
// diamond bottom-right, bare select/center/start glyphs bottom-center, bare
// pause bars in the top-right corner.
inline constexpr TouchButton kTouchButtons[] = {
    {"l2", kPadLt, 0.081f, 0.231f, 0.045f},
    {"l1", kPadLb, 0.081f, 0.393f, 0.045f},
    {"r2", kPadRt, 0.905f, 0.231f, 0.045f},
    {"r1", kPadRb, 0.905f, 0.393f, 0.045f},
    {"tri", kPadNorth, 0.875f, 0.600f, 0.063f},
    {"sq", kPadWest, 0.815f, 0.735f, 0.063f},
    {"cir", kPadEast, 0.935f, 0.735f, 0.063f},
    {"cross", kPadSouth, 0.875f, 0.870f, 0.063f},
    {"select", kPadBack, 0.410f, 0.935f, 0.045f},
    {"center", kPadLs, 0.500f, 0.935f, 0.045f},
    {"start", kPadStart, 0.590f, 0.935f, 0.045f},
    {"pause", kPadStart, 0.962f, 0.090f, 0.035f},
};
inline constexpr unsigned kTouchButtonCount = 12;

struct Vec2 {
    float x = 0;
    float y = 0;  // +y is up (gamepad convention; screen dy is down-positive)
};

inline float clamp01(float v) { return v < -1.0f ? -1.0f : (v > 1.0f ? 1.0f : v); }

// Normalizes a drag (dx right-positive, dy down-positive, pixels) by range_px
// into a unit-circle-clamped stick vector with deadzone. Used for both the
// left stick (range = base radius) and the camera drag (range = full
// deflection); the right stick recenters on release, like a physical stick.
inline Vec2 drag_vector(float dx, float dy, float range_px) {
    Vec2 out;
    if (!(range_px > 0)) {
        return out;
    }
    float x = dx / range_px;
    float y = -dy / range_px;
    float len = std::sqrt(x * x + y * y);
    if (len > 1.0f) {
        x /= len;
        y /= len;
        len = 1.0f;
    }
    if (len < kDeadzone) {
        return out;
    }
    out.x = clamp01(x);
    out.y = clamp01(y);
    return out;
}

// Double-tap detector for R3 on the camera zone: two downs within window_ms
// whose anchors are within max_dist_px. A drag (anchor moves past the
// threshold) is a camera move, not a tap, so the two never conflict.
inline bool double_tap(long now_ms, long last_ms, float dx_px, float dy_px, long window_ms = 350,
                       float max_dist_px = 60.0f) {
    if (now_ms < last_ms || now_ms - last_ms > window_ms) {
        return false;
    }
    return dx_px * dx_px + dy_px * dy_px <= max_dist_px * max_dist_px;
}

// Overlay visibility: hidden while the frontend menu or the loading screen
// owns the display (game thread publishes this per present in graphics_tick;
// the Java overlay polls it). Kept separate from input.touch_controls so the
// setting (auto/on/off) and the game state stay independent inputs.
inline bool ui_visible(bool menu_active, bool loading_active) { return !menu_active && !loading_active; }

// Game context for the context buttons (game thread publishes it per present
// in graphics_tick; the Java overlay polls it).
enum class Context : uint8_t { foot = 0, vehicle = 1, cutscene = 2 };

// Context buttons, appended after kTouchButtons on the Java side (indices
// 12..14): two tab arrows that cycle weapons on foot (bottom center, pad bits
// lt/rt = DirectInput 5/6, PED_CYCLE_WEAPON_LEFT/RIGHT) and tune the radio in
// a vehicle (top center, pad bits up/down = DirectInput 13/15,
// VEHICLE_RADIO_STATION_UP/DOWN; ControllerConfig.cpp joypad defaults via
// input_state.cpp kJoyButtons), and SKIP, the only control during a cutscene
// (a left click: CCutsceneMgr::IsCutsceneSkipButtonBeingPressed accepts
// GetLeftMouseButtonJustDown, CutsceneMgr.cpp:172).
struct ContextButton {
    const char* id;
    float foot_cx, foot_cy;  // fractions of width/height
    float car_cx, car_cy;
    float r;                 // fraction of height (tab half-height)
    int8_t foot_bit, car_bit;  // pad bit, -1 = none
};
inline constexpr ContextButton kContextButtons[] = {
    {"prev", 0.300f, 0.935f, 0.400f, 0.090f, 0.050f, kPadLt, 12},  // in a vehicle r = 0.032 (radio, only with a radio)
    {"next", 0.700f, 0.935f, 0.600f, 0.090f, 0.050f, kPadRt, 13},
    {"skip", 0.875f, 0.870f, 0.875f, 0.870f, 0.055f, -1, -1},
};
inline constexpr unsigned kContextButtonCount = 3;

// During a cutscene only SKIP exists; otherwise everything but SKIP.
inline bool context_button_visible(unsigned i, Context c) {
    const bool skip = std::string_view(kContextButtons[i].id) == "skip";
    return c == Context::cutscene ? skip : !skip;
}
inline bool fixed_controls_visible(Context c) { return c != Context::cutscene; }

// HUD obstacles: the pause icon is gone everywhere; L2/R2 only exist in a
// vehicle (on foot the bottom weapon tabs send those bits: TouchControls
// CTX_FOOT_BIT). Must match TouchControls.active() one-to-one.
inline bool hud_obstacle_visible(unsigned i, Context c) {
    const std::string_view id(kTouchButtons[i].id);
    if (id == "pause") {
        return false;
    }
    if (c == Context::foot && (id == "l2" || id == "r2")) {
        return false;
    }
    return fixed_controls_visible(c);
}

// L1's top edge (surface px): on foot the radar sits just above it, in the
// space L2 leaves (kTouchButtons[1] is l1; shoulders are 2r wide, r tall).
inline float l1_top(float surf_w, float surf_h) {
    const auto& b = kTouchButtons[1];
    return b.cy * surf_h - b.r * std::min(surf_w, surf_h);
}

// L1's right edge (surface px): on foot the help box shifts right past it.
inline float l1_right(float surf_w, float surf_h) {
    const auto& b = kTouchButtons[1];
    return b.cx * surf_w + 2 * b.r * std::min(surf_w, surf_h);
}
inline int context_button_bit(unsigned i, Context c) {
    return c == Context::vehicle ? kContextButtons[i].car_bit : kContextButtons[i].foot_bit;
}

// NPC answers on foot: YES/NO (random-ped chatter, prostitutes, dealers,
// scripted dialogues) and RECRUIT/DISBAND (gang members while aiming at
// them). Same pad bits a physical d-pad sends (see kPadUp..kPadRight); the
// game's own CPad getters (ConversationYes/No, GroupControlFwd/Back) stay
// contextual. A compact 2x2 cluster right of center, clear of the HUD bands
// the overlay moves (top band ends at 0.45, bottom band starts at 0.70) and
// of the face buttons. Labels are the game's English words.
struct NpcButton {
    const char* id;
    const char* label;
    uint8_t pad;  // PadButton bit index
    float cx;     // center x, fraction of width
    float cy;     // center y, fraction of height (down-positive)
    float r;      // hit half-height, fraction of min(width, height); wide rect, half width 2r
};
inline constexpr NpcButton kNpcButtons[] = {
    {"yes", "YES", kPadRight, 0.620f, 0.530f, 0.038f},
    {"no", "NO", kPadLeft, 0.724f, 0.530f, 0.038f},
    {"rec", "RECRUIT", kPadUp, 0.620f, 0.630f, 0.038f},
    {"dis", "DISBAND", kPadDown, 0.724f, 0.630f, 0.038f},
};
inline constexpr unsigned kNpcButtonCount = 4;

// NPC mirror bits (game thread publishes them per present in graphics_tick;
// the Java overlay polls them): YES/NO answers apply, RECRUIT/DISBAND apply.
inline constexpr int kNpcYesNo = 1;
inline constexpr int kNpcRecruit = 2;
// YES/NO show on foot and in a vehicle (a solicit can reach CJ in his car);
// RECRUIT/DISBAND only on foot (ProcessGroupBehaviour needs no vehicle).
// Never in cutscenes or menus.
inline bool npc_button_visible(unsigned i, int npc, Context c, bool menu) {
    if (menu || c == Context::cutscene) {
        return false;
    }
    const bool recruit = std::string_view(kNpcButtons[i].id) == "rec" || std::string_view(kNpcButtons[i].id) == "dis";
    if (recruit) {
        return c == Context::foot && (npc & kNpcRecruit) != 0;
    }
    return (npc & kNpcYesNo) != 0;
}

struct Rect {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool overlaps(const Rect& o) const { return x0 < o.x1 && o.x0 < x1 && y0 < o.y1 && o.y0 < y1; }
};

// Radar placement while the touch overlay is up: the radar (radar_bb, in
// backbuffer pixels) goes to y0_bb, then right of any visible left-side
// control it would touch (touch_obstacle_visible: no pause anywhere, no
// L2/R2 on foot). fit = backbuffer rect inside the surface (present_fit).
// Returns the backbuffer-pixel (dx, dy) to apply.
inline Vec2 radar_offset(Rect radar_bb, float bb_w, float bb_h, Rect fit, float surf_w, float surf_h, Context ctx,
                         float y0_bb) {
    Vec2 out;
    if (!(bb_w > 0 && bb_h > 0 && surf_w > 0 && surf_h > 0) || fit.x1 <= fit.x0 || fit.y1 <= fit.y0) {
        return out;
    }
    const float sx = (fit.x1 - fit.x0) / bb_w;
    const float sy = (fit.y1 - fit.y0) / bb_h;
    const float margin = 0.02f * surf_h;
    out.y = y0_bb - radar_bb.y0;
    Rect r{fit.x0 + radar_bb.x0 * sx, fit.y0 + (radar_bb.y0 + out.y) * sy, fit.x0 + radar_bb.x1 * sx,
           fit.y0 + (radar_bb.y1 + out.y) * sy};
    Rect obstacles[kTouchButtonCount];
    unsigned n = 0;
    for (unsigned i = 0; i < kTouchButtonCount; ++i) {
        if (!hud_obstacle_visible(i, ctx)) {
            continue;
        }
        const auto& b = kTouchButtons[i];
        const float rr = b.r * surf_h;
        const bool shoulder = (b.id[0] == 'l' || b.id[0] == 'r') && (b.id[1] == '1' || b.id[1] == '2');
        const float hw = shoulder ? 2 * rr : rr;  // shoulders are 4r wide
        obstacles[n++] = {b.cx * surf_w - hw - margin, b.cy * surf_h - rr - margin, b.cx * surf_w + hw + margin,
                          b.cy * surf_h + rr + margin};
    }
    for (unsigned pass = 0; pass < n; ++pass) {
        bool moved = false;
        for (unsigned i = 0; i < n; ++i) {
            if (r.overlaps(obstacles[i]) && obstacles[i].x0 < surf_w * 0.5f) {
                const float shift = obstacles[i].x1 - r.x0;
                r.x0 += shift;
                r.x1 += shift;
                moved = true;
            }
        }
        if (!moved) {
            break;
        }
    }
    out.x = (r.x0 - fit.x0) / sx - radar_bb.x0;
    return out;
}

// Right-side HUD while the touch overlay is up: elements drawn in the
// vertical band [band_y0, band_y1] (fractions of the backbuffer height) move
// left, by the same amount for the whole band, until their right edge
// (right_bb, backbuffer px) clears every visible right-half control in that
// band (R2/R1/pause on top, the face buttons at the bottom; no pause
// anywhere, no R2 on foot). Returns the backbuffer-pixel dx (<= 0).
inline float right_hud_shift(float right_bb, float band_y0, float band_y1, float bb_w, float bb_h, Rect fit,
                             float surf_w, float surf_h, Context ctx) {
    if (!(bb_w > 0 && bb_h > 0 && surf_w > 0 && surf_h > 0) || fit.x1 <= fit.x0 || fit.y1 <= fit.y0) {
        return 0.0f;
    }
    const float sx = (fit.x1 - fit.x0) / bb_w;
    const float sy = (fit.y1 - fit.y0) / bb_h;
    const float y0 = fit.y0 + band_y0 * bb_h * sy;
    const float y1 = fit.y0 + band_y1 * bb_h * sy;
    const float margin = 0.02f * surf_h;
    float limit = surf_w;  // leftmost control edge in the band
    for (unsigned i = 0; i < kTouchButtonCount; ++i) {
        if (!hud_obstacle_visible(i, ctx)) {
            continue;
        }
        const auto& b = kTouchButtons[i];
        if (b.cx < 0.5f) {
            continue;
        }
        const float rr = b.r * surf_h;
        const bool shoulder = (b.id[0] == 'l' || b.id[0] == 'r') && (b.id[1] == '1' || b.id[1] == '2');
        const float hw = shoulder ? 2 * rr : rr;
        const float by0 = b.cy * surf_h - rr - margin;
        const float by1 = b.cy * surf_h + rr + margin;
        if (by1 > y0 && by0 < y1) {
            limit = std::min(limit, b.cx * surf_w - hw - margin);
        }
    }
    const float right_screen = fit.x0 + right_bb * sx;
    return right_screen > limit ? (limit - right_screen) / sx : 0.0f;
}

}  // namespace ma::host::input::touch
