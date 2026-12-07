// See rumble.hpp for the guest facts. Pure mapping first (RUMBLE_LOGIC_ONLY,
// Linux ctest), host polling below.

#include "rumble.hpp"

#ifndef RUMBLE_LOGIC_ONLY
#include "../guest_memory.hpp"
#include "../mod_settings.hpp"

#include <atomic>
#include <cstdio>
#endif

namespace ma::host::input {

uint8_t rumble_amplitude(uint8_t freq) { return freq; }

int rumble_duration_ms(int dur) {
    if (dur <= 0) {
        return 0;
    }
    if (dur > 1000) {
        return 1000;
    }
    return dur;
}

uint32_t rumble_pack(uint8_t seq, uint16_t dur_ms, uint8_t amp) {
    return (static_cast<uint32_t>(seq) << 24) | (static_cast<uint32_t>(dur_ms) << 8) | amp;
}

uint8_t rumble_unpack_seq(uint32_t packed) { return static_cast<uint8_t>(packed >> 24); }

uint16_t rumble_unpack_dur(uint32_t packed) { return static_cast<uint16_t>((packed >> 8) & 0xffff); }

uint8_t rumble_unpack_amp(uint32_t packed) { return static_cast<uint8_t>(packed & 0xff); }

uint8_t rumble_next_seq(uint32_t last_packed) {
    return static_cast<uint8_t>(rumble_unpack_seq(last_packed) + 1);
}

bool rumble_should_fire(int dur, int freq, bool setting_on, bool game_pref_on) {
    return dur > 0 && freq > 0 && setting_on && game_pref_on;
}

RumbleShake rumble_select(int d0, int f0, int d1, int f1) {
    if (d1 > d0 || (d1 == d0 && f1 > f0)) {
        return {d1, f1, 1};
    }
    return {d0, f0, 0};
}

#ifndef RUMBLE_LOGIC_ONLY

namespace {

// Pads[0] @ 0x00B73458, stride 0x134; m_PrefsUseVibration @ 0x00BA6768.
constexpr uint32_t kPad0 = 0x00b73458;
constexpr uint32_t kPadStride = 0x134;
constexpr uint32_t kShakeDurOff = 0x10c;
constexpr uint32_t kShakeFreqOff = 0x110;
constexpr uint32_t kVibrationPref = 0x00ba6768;

std::atomic<uint32_t>& rumble_mirror() {
    static std::atomic<uint32_t> mirror(0);
    return mirror;
}

struct Cached {
    uint64_t gen = 0;
    bool probed = false;
    bool have = false;
    bool enabled = true;
};

Cached& cache() {
    static Cached c;
    return c;
}

// Generation-gated settings read (same pattern as graphics.cpp): the UI
// thread only reads the atomic mirror, never mod_settings().
void refresh() {
    Cached& c = cache();
    const uint64_t gen = mod_settings().generation();
    if (c.probed && gen == c.gen) {
        return;
    }
    if (!c.probed) {
        c.probed = true;
        c.have = mod_schema().find("input.vibration") != nullptr;
    }
    c.gen = gen;
    try {
        if (c.have) {
            c.enabled = mod_settings().flag("input.vibration");
        }
    } catch (...) {
        // Schema without the key: startup already failed; keep default on.
    }
}

}  // namespace

void rumble_tick() {
    refresh();
    const int16_t d0 = mem::read<int16_t>(kPad0 + kShakeDurOff);
    const uint8_t f0 = mem::read<uint8_t>(kPad0 + kShakeFreqOff);
    const int16_t d1 = mem::read<int16_t>(kPad0 + kPadStride + kShakeDurOff);
    const uint8_t f1 = mem::read<uint8_t>(kPad0 + kPadStride + kShakeFreqOff);
    if (d0 == 0 && f0 == 0 && d1 == 0 && f1 == 0) {
        return;
    }
    // Consume: the game never clears these (PC has no actuator path), so a
    // consumed shake stays cleared until the game issues a new one. Repeats
    // with identical values re-fire; stale shakes never stick.
    mem::write<int16_t>(kPad0 + kShakeDurOff, 0);
    mem::write<uint8_t>(kPad0 + kShakeFreqOff, 0);
    mem::write<int16_t>(kPad0 + kPadStride + kShakeDurOff, 0);
    mem::write<uint8_t>(kPad0 + kPadStride + kShakeFreqOff, 0);
    const bool game_pref = mem::read<uint8_t>(kVibrationPref) != 0;
    // Gate each pad first: the winner is picked only among pads that may
    // fire, so a stale/invalid pair never discards the other's valid shake.
    const bool f0ok = rumble_should_fire(d0, f0, cache().enabled, game_pref);
    const bool f1ok = rumble_should_fire(d1, f1, cache().enabled, game_pref);
    if (!f0ok && !f1ok) {
        return;
    }
    const RumbleShake win =
        (f0ok && f1ok) ? rumble_select(d0, f0, d1, f1) : (f1ok ? RumbleShake{d1, f1, 1} : RumbleShake{d0, f0, 0});
    const uint8_t seq = rumble_next_seq(rumble_mirror().load(std::memory_order_relaxed));
    const uint32_t ev =
        rumble_pack(seq, static_cast<uint16_t>(rumble_duration_ms(win.dur)), rumble_amplitude(
                                                                                   static_cast<uint8_t>(win.freq)));
    rumble_mirror().store(ev, std::memory_order_relaxed);
    // One line per shake, only when the values change: rough terrain
    // re-fires the same pair every present, which must not spam logcat.
    static RumbleShake last_logged{-1, -1, -1};
    if (win.dur != last_logged.dur || win.freq != last_logged.freq) {
        last_logged = win;
        std::fprintf(stderr, "[RUMBLE] shake pad=%d dur=%d freq=%d -> %ums amp=%u seq=%u\n", win.pad, win.dur,
                     win.freq, rumble_unpack_dur(ev), rumble_unpack_amp(ev), seq);
    }
}

// Polled by Rumble.java (UI thread); the game thread is the only writer.
extern "C" int ma_host_android_rumble(void) {
    return static_cast<int>(rumble_mirror().load(std::memory_order_relaxed));
}

#endif  // RUMBLE_LOGIC_ONLY

}  // namespace ma::host::input
