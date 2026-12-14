// Unit test for the touch -> pad mapping reference
// (host/src/input/touch_map.hpp): stick/camera vector math, overlay
// visibility predicate, double-tap detector, and the hand-placed fixed
// layout (in-bounds, pairwise non-overlapping, distinct pad bits except the
// intentional start/pause share). The Java overlay (TouchControls.java)
// mirrors these constants; any layout change here must be carried over there.
#include "../check.hpp"
#include "input/touch_map.hpp"

#include <cmath>
#include <cstdint>
#include <string_view>

namespace {

using ma::host::input::touch::double_tap;
using ma::host::input::touch::drag_vector;
using ma::host::input::touch::kCamRange;
using ma::host::input::touch::kDeadzone;
using ma::host::input::touch::kStickBaseR;
using ma::host::input::touch::kStickHomeX;
using ma::host::input::touch::kStickHomeY;
using ma::host::input::touch::kStickGrab;
using ma::host::input::touch::kTouchButtonCount;
using ma::host::input::touch::kTouchButtons;
using ma::host::input::touch::ui_visible;

bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }

void test_drag() {
    // Centered: zero vector.
    auto c = drag_vector(0, 0, 100);
    CHECK(c.x == 0 && c.y == 0);
    // Full right (screen +x): lx = +1.
    auto r = drag_vector(100, 0, 100);
    CHECK(near(r.x, 1.0f) && near(r.y, 0.0f));
    // Full screen-down: ly = -1 (gamepad +y is up).
    auto d = drag_vector(0, 100, 100);
    CHECK(near(d.x, 0.0f) && near(d.y, -1.0f));
    // Full screen-up: ly = +1.
    auto u = drag_vector(0, -100, 100);
    CHECK(near(u.x, 0.0f) && near(u.y, 1.0f));
    // Diagonal clamps to the unit circle, direction preserved.
    auto g = drag_vector(100, 100, 100);
    CHECK(near(g.x, 0.70710678f, 1e-3f) && near(g.y, -0.70710678f, 1e-3f));
    // Beyond the range clamps (thumb slides off the base).
    auto f = drag_vector(300, 0, 100);
    CHECK(near(f.x, 1.0f) && f.y == 0.0f);
    // Inside the deadzone: zero.
    auto z = drag_vector(kDeadzone * 100 * 0.5f, 0, 100);
    CHECK(z.x == 0 && z.y == 0);
    // Just outside the deadzone: kept.
    auto k = drag_vector(kDeadzone * 100 * 2.0f, 0, 100);
    CHECK(k.x > 0);
    // Degenerate range: zero, no NaN.
    auto n = drag_vector(10, 10, 0);
    CHECK(n.x == 0 && n.y == 0);
    auto neg = drag_vector(10, 10, -5);
    CHECK(neg.x == 0 && neg.y == 0);
}

void test_constants() {
    CHECK(kStickGrab >= 1.0f && kStickGrab <= 1.5f);
    CHECK(kStickHomeX > 0 && kStickHomeX < 0.5f);
    CHECK(kStickHomeY > 0.5f && kStickHomeY < 1.0f);
    // Base radius +30% (0.140 -> 0.182); home raised so base + grab margin stay on-screen.
    CHECK(kStickBaseR >= 0.17f && kStickBaseR <= 0.19f);
    CHECK(kCamRange > kStickBaseR);
    CHECK(kDeadzone > 0 && kDeadzone < 0.2f);
    CHECK(kTouchButtonCount == 12);
}

void test_layout() {
    // Every button inside the screen.
    for (unsigned i = 0; i < kTouchButtonCount; ++i) {
        const auto& b = kTouchButtons[i];
        CHECK(b.cx - b.r >= 0.0f && b.cx + b.r <= 1.0f);
        CHECK(b.cy - b.r >= 0.0f && b.cy + b.r <= 1.0f);
        CHECK(b.r > 0.02f && b.r < 0.14f);
        CHECK(b.pad < 16);
    }
    // One fixed set: all pad bits used once, except the intentional
    // start/pause share (both toggle the menu, like II/select+start).
    uint32_t bits = 0;
    unsigned start_users = 0;
    for (unsigned i = 0; i < kTouchButtonCount; ++i) {
        if (kTouchButtons[i].pad == 9) {
            ++start_users;
            continue;
        }
        CHECK((bits & (1u << kTouchButtons[i].pad)) == 0);
        bits |= 1u << kTouchButtons[i].pad;
    }
    CHECK(start_users == 2);  // start + pause
    CHECK(bits == ((1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5) | (1u << 6) |
                   (1u << 7) | (1u << 8) | (1u << 10)));
    // Pairwise non-overlapping at 16:9 landscape (tangents allowed within
    // epsilon; wider phone aspects only spread x further apart).
    constexpr float kAspect = 16.0f / 9.0f;
    for (unsigned i = 0; i < kTouchButtonCount; ++i) {
        for (unsigned j = i + 1; j < kTouchButtonCount; ++j) {
            const auto& a = kTouchButtons[i];
            const auto& b = kTouchButtons[j];
            float dx = (a.cx - b.cx) * kAspect;
            float dy = a.cy - b.cy;
            float dist = std::sqrt(dx * dx + dy * dy);
            CHECK(dist + 1e-4f >= a.r + b.r);
        }
    }
    // The fixed stick home clears every button (shoulders above, select row
    // right of it).
    for (unsigned i = 0; i < kTouchButtonCount; ++i) {
        const auto& b = kTouchButtons[i];
        float dx = (b.cx - kStickHomeX) * kAspect;
        float dy = b.cy - kStickHomeY;
        CHECK(std::sqrt(dx * dx + dy * dy) + 1e-4f >= b.r + kStickBaseR);
    }
    // Spot-check the pad-bit assignment (SA PC/PS2 pad convention).
    auto bit = [](const char* id) -> int {
        for (unsigned i = 0; i < kTouchButtonCount; ++i) {
            const char* a = kTouchButtons[i].id;
            const char* b = id;
            bool eq = true;
            while (*a || *b) {
                if (*a++ != *b++) {
                    eq = false;
                    break;
                }
            }
            if (eq) {
                return kTouchButtons[i].pad;
            }
        }
        return -1;
    };
    CHECK(bit("tri") == 3);    // triangle: enter/exit
    CHECK(bit("cross") == 0);  // cross: sprint
    CHECK(bit("sq") == 2);     // square: jump
    CHECK(bit("cir") == 1);    // circle: fire
    CHECK(bit("l2") == 6 && bit("r2") == 7);
    CHECK(bit("l1") == 4 && bit("r1") == 5);
    CHECK(bit("select") == 8);
    CHECK(bit("center") == 10);  // L3
    CHECK(bit("start") == 9 && bit("pause") == 9);
}

void test_visibility() {
    CHECK(ui_visible(false, false));
    CHECK(!ui_visible(true, false));
    CHECK(!ui_visible(false, true));
    CHECK(!ui_visible(true, true));
}

void test_double_tap() {
    // Too slow: no tap. Too far: a drag, not a tap.
    CHECK(!double_tap(500, 0, 0, 0));
    CHECK(!double_tap(100, 0, 200, 0));
    CHECK(!double_tap(100, 200, 0, 0));  // clock skew guard
    // Quick re-tap in place: R3.
    CHECK(double_tap(200, 0, 10, 5));
    CHECK(double_tap(350, 0, 0, 0));
    CHECK(!double_tap(351, 0, 0, 0));
}

}  // namespace

// NPC answers: YES/NO + RECRUIT/DISBAND on the physical d-pad's bits, shown
// only while the game says an answer applies; a 2x2 cluster right of center
// that clears the fixed controls and both HUD bands (top ends 0.45, bottom
// starts 0.70).
void test_npc() {
    using namespace ma::host::input::touch;
    CHECK(kNpcButtonCount == 4);
    CHECK(kNpcButtons[0].pad == kPadRight);  // YES = d-pad right (DI 14)
    CHECK(kNpcButtons[1].pad == kPadLeft);   // NO = d-pad left (DI 16)
    CHECK(kNpcButtons[2].pad == kPadUp);     // RECRUIT = d-pad up (DI 13)
    CHECK(kNpcButtons[3].pad == kPadDown);   // DISBAND = d-pad down (DI 15)
    for (unsigned i = 0; i < kNpcButtonCount; ++i) {
        // Nothing applies: hidden everywhere, even on foot.
        CHECK(!npc_button_visible(i, 0, Context::foot, false));
        CHECK(!npc_button_visible(i, 0, Context::vehicle, false));
        // Never in cutscenes or menus.
        CHECK(!npc_button_visible(i, kNpcYesNo | kNpcRecruit, Context::cutscene, false));
        CHECK(!npc_button_visible(i, kNpcYesNo | kNpcRecruit, Context::foot, true));
    }
    // YES/NO ride along in a vehicle (a solicit can reach CJ in his car).
    CHECK(npc_button_visible(0, kNpcYesNo, Context::foot, false));
    CHECK(npc_button_visible(1, kNpcYesNo, Context::vehicle, false));
    // RECRUIT/DISBAND need CJ on foot; YES/NO alone never shows them.
    CHECK(npc_button_visible(2, kNpcRecruit, Context::foot, false));
    CHECK(npc_button_visible(3, kNpcRecruit, Context::foot, false));
    CHECK(!npc_button_visible(2, kNpcRecruit, Context::vehicle, false));
    CHECK(!npc_button_visible(2, kNpcYesNo, Context::foot, false));
    // Geometry at 16:9 landscape (wide rects: half width 2r, half height r).
    constexpr float kAspect = 16.0f / 9.0f;
    auto wide = [](float cx, float cy, float r) {
        return Rect{cx * kAspect - 2 * r, cy - r, cx * kAspect + 2 * r, cy + r};
    };
    auto disc = [](float cx, float cy, float r) {
        return Rect{cx * kAspect - r, cy - r, cx * kAspect + r, cy + r};
    };
    for (unsigned i = 0; i < kNpcButtonCount; ++i) {
        const auto& n = kNpcButtons[i];
        CHECK(n.cx - 2 * n.r / kAspect >= 0.0f && n.cx + 2 * n.r / kAspect <= 1.0f);
        CHECK(n.cy - n.r >= 0.0f && n.cy + n.r <= 1.0f);
        CHECK(n.cy - n.r >= 0.45f && n.cy + n.r <= 0.70f);  // between the HUD bands
        const Rect nr = wide(n.cx, n.cy, n.r);
        for (unsigned j = i + 1; j < kNpcButtonCount; ++j) {
            CHECK(!nr.overlaps(wide(kNpcButtons[j].cx, kNpcButtons[j].cy, kNpcButtons[j].r)));
        }
        for (unsigned j = 0; j < kTouchButtonCount; ++j) {
            const auto& b = kTouchButtons[j];
            CHECK(!nr.overlaps(disc(b.cx, b.cy, b.r + 0.02f)));  // + camera-drag margin
        }
    }
}

// Context buttons: SKIP alone in cutscenes; tab arrows cycle weapons on foot
// (lt/rt) and tune the radio in a vehicle (up/down).
void test_context() {
    using namespace ma::host::input::touch;
    for (unsigned i = 0; i < kContextButtonCount; ++i) {
        const bool skip = std::string_view(kContextButtons[i].id) == "skip";
        CHECK(context_button_visible(i, Context::cutscene) == skip);
        CHECK(context_button_visible(i, Context::foot) == !skip);
        CHECK(context_button_visible(i, Context::vehicle) == !skip);
    }
    CHECK(!fixed_controls_visible(Context::cutscene) && fixed_controls_visible(Context::foot));
    CHECK(context_button_bit(0, Context::foot) == 6 && context_button_bit(1, Context::foot) == 7);
    CHECK(context_button_bit(0, Context::vehicle) == 12 && context_button_bit(1, Context::vehicle) == 13);
    CHECK(context_button_bit(2, Context::foot) == -1);
}

// Radar placement: 2400x1080 surface. 4:3 pillarbox (640x480 backbuffer,
// fit 480..1920): the top-left of the game image is clear, so only dy moves.
// Full-width 16:9 backbuffer in a vehicle: the radar would hit L2, so it
// moves right of it; on foot L2 is gone and the radar sits above L1.
void test_radar() {
    using namespace ma::host::input::touch;
    const Rect radar43{40 * 480.0f / 480.0f, 480 - 104 * 480.0f / 448.0f, 125, 480 - 26 * 480.0f / 448.0f};
    Vec2 a = radar_offset(radar43, 640, 480, Rect{480, 0, 1920, 1080}, 2400, 1080, Context::foot, 0.03f * 480);
    CHECK(a.x == 0.0f);
    CHECK(radar43.y0 + a.y < 0.05f * 480 && radar43.y0 + a.y > 0.0f);
    const Rect radar_wide{40 * 1080.0f / 480.0f, 1080 - 104 * 1080.0f / 448.0f, 280, 1080 - 26 * 1080.0f / 448.0f};
    Vec2 b = radar_offset(radar_wide, 2400, 1080, Rect{0, 0, 2400, 1080}, 2400, 1080, Context::vehicle, 0.03f * 1080);
    const float l2_right = 0.081f * 2400 + 2 * 0.045f * 1080;
    CHECK(radar_wide.x0 + b.x >= l2_right);
    CHECK(radar_wide.y0 + b.y < 0.05f * 1080);
}

// Right HUD: player info + wanted [0, 0.30] stay full-right on foot (their
// block ends ~y0.29, above R1, with R2/pause gone) but shift left of R2 in a
// vehicle; timers [0.30, 0.45] tuck left of R1 in both. Pillarbox: 0 shift.
void test_right_hud() {
    using namespace ma::host::input::touch;
    const Rect full{0, 0, 2400, 1080};
    const float r1_left = 0.905f * 2400 - 2 * 0.045f * 1080;
    CHECK(right_hud_shift(2390, 0.0f, 0.30f, 2400, 1080, full, 2400, 1080, Context::foot) == 0.0f);
    const float car = right_hud_shift(2390, 0.0f, 0.30f, 2400, 1080, full, 2400, 1080, Context::vehicle);
    CHECK(car < 0 && 2390 + car <= r1_left);
    const float tim = right_hud_shift(2390, 0.30f, 0.45f, 2400, 1080, full, 2400, 1080, Context::foot);
    CHECK(tim < 0 && 2390 + tim <= r1_left);
    CHECK(right_hud_shift(620, 0.0f, 0.30f, 640, 480, Rect{480, 0, 1920, 1080}, 2400, 1080, Context::foot) == 0.0f);
}

// Obstacle visibility mirrors TouchControls.active(): pause never, L2/R2
// only in a vehicle, nothing in a cutscene.
void test_obstacles() {
    using namespace ma::host::input::touch;
    unsigned pause = 11, l2 = 0, r2 = 2, l1 = 1;
    CHECK(!hud_obstacle_visible(pause, Context::foot));
    CHECK(!hud_obstacle_visible(pause, Context::vehicle));
    CHECK(!hud_obstacle_visible(l2, Context::foot) && !hud_obstacle_visible(r2, Context::foot));
    CHECK(hud_obstacle_visible(l2, Context::vehicle) && hud_obstacle_visible(r2, Context::vehicle));
    CHECK(hud_obstacle_visible(l1, Context::foot) && hud_obstacle_visible(l1, Context::vehicle));
    for (unsigned i = 0; i < kTouchButtonCount; ++i) {
        CHECK(!hud_obstacle_visible(i, Context::cutscene));
    }
}

// Foot radar with the real numbers (2400x1080, radar 85.5x78 grown 1.3x):
// bottom clears L1's top by the margin, x stays at the classic left edge.
void test_foot_radar() {
    using namespace ma::host::input::touch;
    const float s = touch_hud_scale(true);
    const float rw = 85.5f * s, rh = 78.0f * s;
    const float ys = 1080.0f / 448.0f, ring = 6.0f * ys;
    const float fx = 2400.0f / 640.0f * (4.0f / 3.0f) / (2400.0f / 1080.0f);  // scale_x factor
    const Rect bb{40 * fx - ring, 1080 - 104 * ys - ring, (40 + rw) * fx + ring, 1080 - (104 - rh) * ys + ring};
    // Quest item 3: the radar top aligns with the right HUD top (0.03 margin),
    // foot and vehicle alike; the x-shift only clears L2/L1, none vertically.
    Vec2 d = radar_offset(bb, 2400, 1080, Rect{0, 0, 2400, 1080}, 2400, 1080, Context::foot, 0.03f * 1080);
    CHECK(d.x == 0.0f);  // top row is clear of L2/L1 at this height
    CHECK(near(bb.y0 + d.y, 0.03f * 1080, 1.0f));
    CHECK(bb.y1 + d.y <= l1_top(2400, 1080) - 0.02f * 1080);  // bottom above L1
    const float l1t = l1_top(2400, 1080);
    // L1 helpers match the overlay table.
    CHECK(near(l1t, 0.393f * 1080 - 0.045f * 1080));
    CHECK(near(l1_right(2400, 1080), 0.081f * 2400 + 2 * 0.045f * 1080));
    CHECK(touch_hud_scale(true) == 1.3f && touch_hud_scale(false) == 1.0f);
    CHECK(touch_right_scale(true) == 1.5f && touch_right_scale(false) == 1.0f);
}

// Stats box (device-observed 2400x1080, hud_height 0.8, touch scale 1.3):
// drawn classic rect x0 = 40 raw, y0 = h - 140*(h/448)*0.8 (= 810), 398 wide,
// 245 tall. The top placement must land it fully on-screen at the radar's old
// top margin, right of the grown foot radar and clear of L1.
void test_stats() {
    using namespace ma::host::input::touch;
    const float s = touch_hud_scale(true);
    const float hscale = 0.8f;
    const float yfac = (1080.0f / 448.0f) * hscale;
    const float wxs = (2400.0f / 640.0f) / (2400.0f / 1080.0f) * (4.0f / 3.0f) * hscale * s;
    const Rect classic{40.0f, 1080.0f - 140.0f * yfac, 40.0f + 170.0f * wxs, 1080.0f - 13.0f * yfac};
    CHECK(near(classic.y0, 810.0f, 1.0f));  // drawn classic top (device)
    CHECK(near(classic.x1 - classic.x0, 398.0f, 2.0f));  // drawn width (device)
    Vec2 d = radar_offset(classic, 2400, 1080, Rect{0, 0, 2400, 1080}, 2400, 1080, Context::vehicle, 0.03f * 1080);
    // Foot-radar clearance, same formula as touch_stats_offset: grown radar
    // x1 plus margin, past the rect's left edge.
    const float fx = 2400.0f / 640.0f * (4.0f / 3.0f) / (2400.0f / 1080.0f);
    const float ring = 6.0f * 1080.0f / 448.0f;
    const float radar_x1 = (40.0f + 85.5f * s) * fx + ring;
    const float need = radar_x1 + 0.02f * 1080 - classic.x0;
    float dx = d.x;
    if (need > dx) {
        dx = need;
    }
    const float x0 = classic.x0 + dx, y0 = classic.y0 + d.y, y1 = classic.y1 + d.y;
    CHECK(y0 >= 0.03f * 1080 - 1.0f && y1 <= 1080.0f);  // fully on-screen
    CHECK(x0 >= radar_x1 + 0.02f * 1080 - 1.0f);  // right of the foot radar
    CHECK(y1 <= l1_top(2400, 1080) || x0 >= l1_right(2400, 1080));  // clear of L1
}

int main() {
    test_right_hud();
    test_obstacles();
    test_foot_radar();
    test_stats();
    test_npc();
    test_context();
    test_radar();
    test_drag();
    test_constants();
    test_layout();
    test_visibility();
    test_double_tap();
    return ma::test::finish("input.touch_map");
}
