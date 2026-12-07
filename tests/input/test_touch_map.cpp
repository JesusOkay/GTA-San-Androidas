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
    // Base diameter ~27% of the screen height.
    CHECK(kStickBaseR >= 0.13f && kStickBaseR <= 0.14f);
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
// Full-width 16:9 backbuffer: the radar would hit L2, so it moves right of it.
void test_radar() {
    using namespace ma::host::input::touch;
    const Rect radar43{40 * 480.0f / 480.0f, 480 - 104 * 480.0f / 448.0f, 125, 480 - 26 * 480.0f / 448.0f};
    Vec2 a = radar_offset(radar43, 640, 480, Rect{480, 0, 1920, 1080}, 2400, 1080);
    CHECK(a.x == 0.0f);
    CHECK(radar43.y0 + a.y < 0.05f * 480 && radar43.y0 + a.y > 0.0f);
    const Rect radar_wide{40 * 1080.0f / 480.0f, 1080 - 104 * 1080.0f / 448.0f, 280, 1080 - 26 * 1080.0f / 448.0f};
    Vec2 b = radar_offset(radar_wide, 2400, 1080, Rect{0, 0, 2400, 1080}, 2400, 1080);
    const float l2_right = 0.081f * 2400 + 2 * 0.045f * 1080;
    CHECK(radar_wide.x0 + b.x >= l2_right);
    CHECK(radar_wide.y0 + b.y < 0.05f * 1080);
}

// Right HUD: full-width 16:9 on 2400x1080 must move left of R2/R1/pause;
// a 4:3 pillarbox already clears them (0 shift).
void test_right_hud() {
    using namespace ma::host::input::touch;
    const float wide = right_hud_shift(2380, 0.0f, 0.4f, 2400, 1080, Rect{0, 0, 2400, 1080}, 2400, 1080);
    const float r2_left = 0.905f * 2400 - 2 * 0.045f * 1080;
    CHECK(wide < 0 && 2380 + wide <= r2_left);
    CHECK(right_hud_shift(620, 0.0f, 0.4f, 640, 480, Rect{480, 0, 1920, 1080}, 2400, 1080) == 0.0f);
}

int main() {
    test_right_hud();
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
