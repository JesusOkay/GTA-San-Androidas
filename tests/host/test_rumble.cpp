// Linux ctest for the controller vibration (RUMBLE task):
// pure mapping in host/src/input/rumble.cpp, compiled here with
// RUMBLE_LOGIC_ONLY so the test needs no guest memory, no remill headers
// and no host libraries (same pattern as GRAPHICS_LOGIC_ONLY).
//
// Reference: GinputNext's GTAAdapter::MirrorGameRumble (MIT, Copyright (c)
// 2026 GInputNext contributors) gates on ShakeDur > 0 && ShakeFreq > 0 with
// strength ShakeFreq/255; GInput (Silent, closed source) is the behaviour
// spec (PS2-like vibration). This port consumes the guest fields per
// present instead of re-firing fixed 60 ms slices, so repeats re-fire and
// stale shakes never stick on a PC build whose actuator path is unwired.

#include "check.hpp"

#include "../../host/src/input/rumble.hpp"

namespace {

using namespace ma::host::input;

void test_amplitude() {
    // GinputNext strength s = freq/255 on both motors; Android amplitude is
    // the same 0-255 scale, so the mapping is the identity.
    CHECK(rumble_amplitude(0) == 0);
    CHECK(rumble_amplitude(1) == 1);
    CHECK(rumble_amplitude(30) == 30);   // train shake floor (PAD_TRAIN_SHAKE_MIN_FREQ)
    CHECK(rumble_amplitude(128) == 128);  // crash / shot
    CHECK(rumble_amplitude(224) == 224);  // hard crash
    CHECK(rumble_amplitude(255) == 255);
}

void test_duration() {
    CHECK(rumble_duration_ms(0) == 0);
    CHECK(rumble_duration_ms(-3) == 0);
    CHECK(rumble_duration_ms(1) == 1);
    CHECK(rumble_duration_ms(100) == 100);  // train
    CHECK(rumble_duration_ms(240) == 240);  // crash / shot
    CHECK(rumble_duration_ms(300) == 300);  // explosion
    CHECK(rumble_duration_ms(1000) == 1000);
    CHECK(rumble_duration_ms(1001) == 1000);  // one-shot cap
    CHECK(rumble_duration_ms(32767) == 1000);
}

void test_pack() {
    CHECK(rumble_pack(0, 0, 0) == 0);  // mirror init = no event yet
    const uint32_t ev = rumble_pack(7, 240, 128);
    CHECK(rumble_unpack_seq(ev) == 7);
    CHECK(rumble_unpack_dur(ev) == 240);
    CHECK(rumble_unpack_amp(ev) == 128);
    const uint32_t full = rumble_pack(255, 1000, 255);
    CHECK(rumble_unpack_seq(full) == 255);
    CHECK(rumble_unpack_dur(full) == 1000);
    CHECK(rumble_unpack_amp(full) == 255);
    // Sequence wraps; Java fires on inequality, so wrap still fires once.
    CHECK(rumble_next_seq(rumble_pack(0, 0, 0)) == 1);
    CHECK(rumble_next_seq(ev) == 8);
    CHECK(rumble_next_seq(full) == 0);
    // High seq values travel through the JNI jint as negative ints; the
    // Java side decodes with >>>, so the round-trip must survive the cast.
    const uint32_t hi = rumble_pack(200, 240, 128);
    const int32_t neg = static_cast<int32_t>(hi);
    CHECK(neg < 0);
    CHECK(rumble_unpack_seq(static_cast<uint32_t>(neg)) == 200);
    CHECK(rumble_unpack_dur(static_cast<uint32_t>(neg)) == 240);
    CHECK(rumble_unpack_amp(static_cast<uint32_t>(neg)) == 128);
}

void test_should_fire() {
    // AND gate (GinputNext): both fields set plus both switches on.
    CHECK(rumble_should_fire(240, 128, true, true));
    CHECK(!rumble_should_fire(0, 0, true, true));
    CHECK(!rumble_should_fire(0, 128, true, true));
    CHECK(!rumble_should_fire(240, 0, true, true));
    CHECK(!rumble_should_fire(240, 128, false, true));   // input.vibration=off
    CHECK(!rumble_should_fire(240, 128, true, false));   // game pref off
    CHECK(!rumble_should_fire(240, 128, false, false));
    CHECK(!rumble_should_fire(0, 0, false, false));
}

void test_select() {
    // One phone motor: the stronger pad wins (explosions write pad 1).
    RumbleShake w = rumble_select(240, 128, 300, 128);
    CHECK(w.pad == 1 && w.dur == 300 && w.freq == 128);
    w = rumble_select(300, 128, 240, 128);
    CHECK(w.pad == 0 && w.dur == 300 && w.freq == 128);
    w = rumble_select(240, 128, 240, 200);
    CHECK(w.pad == 1 && w.freq == 200);
    w = rumble_select(240, 128, 240, 128);
    CHECK(w.pad == 0 && w.dur == 240 && w.freq == 128);
    w = rumble_select(0, 0, 0, 0);
    CHECK(w.pad == 0 && w.dur == 0 && w.freq == 0);
}

void test_gate_then_select() {
    // The tick gates each pad before picking a winner: an invalid pair on
    // one pad (the game never writes dur>0 with freq==0, but a torn read or
    // a future writer could) must not discard the other's valid shake.
    auto fire = [](int d0, int f0, int d1, int f1) {
        const bool f0ok = rumble_should_fire(d0, f0, true, true);
        const bool f1ok = rumble_should_fire(d1, f1, true, true);
        if (!f0ok && !f1ok) {
            return RumbleShake{-1, -1, -1};
        }
        return (f0ok && f1ok) ? rumble_select(d0, f0, d1, f1)
                              : (f1ok ? RumbleShake{d1, f1, 1} : RumbleShake{d0, f0, 0});
    };
    RumbleShake w = fire(240, 0, 10, 255);
    CHECK(w.pad == 1 && w.dur == 10 && w.freq == 255);
    w = fire(10, 255, 240, 0);
    CHECK(w.pad == 0 && w.dur == 10 && w.freq == 255);
    w = fire(240, 0, 0, 0);
    CHECK(w.pad == -1);
    w = fire(300, 200, 240, 128);
    CHECK(w.pad == 0 && w.dur == 300 && w.freq == 200);
}

}  // namespace

int main() {
    test_amplitude();
    test_duration();
    test_pack();
    test_should_fire();
    test_select();
    test_gate_then_select();
    return ma::test::finish("rumble");
}
