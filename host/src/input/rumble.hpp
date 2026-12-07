// Controller vibration (rumble) for Android.
//
// Guest facts (PC 1.0 US, verified in out/android-game/exe/gta_sa.exe):
// - CPad::GetPad 0x53fb70: `imul $0x134; add $0xb73458` -> Pads[0] @
//   0x00B73458, one CPad is 0x134 bytes, so Pads[1] @ 0x00B7358C.
// - CPad::StartShake body 0x53f925 writes [ecx+0x10c] (ShakeDur, word) and
//   [ecx+0x110] (ShakeFreq, byte); StartShake_Distance 0x53f9a0 and
//   StartShake_Train 0x53fa70 write the same fields. Offsets match
//   gtasa-pc-matching src/Game/Core/Pad.h (ShakeDur 0x10c, ShakeFreq 0x110).
// - m_PrefsUseVibration is CMenuManager+0x20, i.e. 0x00BA6768 (base 0x00BA6748
//   is already used by widescreen_hud.cpp); StartShake's 0x40a0b5 thunk and
//   the Distance/Train variants read it and return early when it is off, and
//   outside cutscenes.
// - Nothing ever consumes ShakeDur on PC: CPad::Update/UpdatePads never touch
//   it and StopPadsShaking is empty (dinput8.cpp has no force-feedback path).
//   The fields are a write-only mailbox, so the host implements the missing
//   consumer: each tick reads pad 0/1, and when either holds a shake it
//   clears the guest fields (so repeats re-fire and stale shakes never stick)
//   and publishes one packed event for Java to vibrate on.
#pragma once

#include <cstdint>

namespace ma::host::input {

// Both scales are 0-255: the game's ShakeFreq maps 1:1 onto the Android
// amplitude, i.e. GinputNext's strength s = ShakeFreq/255 on both SDL motors
// (GTAAdapter::MirrorGameRumble, MIT, Copyright (c) 2026 GInputNext
// contributors; see THIRD_PARTY_NOTICES.md). 0 means "no shake" on both.
uint8_t rumble_amplitude(uint8_t freq);
// ShakeDur is milliseconds (game values run 40-400); clamped for one-shot.
int rumble_duration_ms(int dur);

// Packed event for the atomic mirror / JNI jint: 0 = no event yet,
// otherwise [seq:8][duration_ms:16][amplitude:8]. Java vibrates when seq
// changes, so every consumed shake fires exactly once.
uint32_t rumble_pack(uint8_t seq, uint16_t dur_ms, uint8_t amp);
uint8_t rumble_unpack_seq(uint32_t packed);
uint16_t rumble_unpack_dur(uint32_t packed);
uint8_t rumble_unpack_amp(uint32_t packed);
uint8_t rumble_next_seq(uint32_t last_packed);

// True when the consumed guest fields hold a shake and both gates (the
// settings.yaml key and the game's own vibration preference) are on. The AND
// gate mirrors GinputNext's MirrorGameRumble (`ShakeDur > 0 && ShakeFreq > 0`).
bool rumble_should_fire(int dur, int freq, bool setting_on, bool game_pref_on);

struct RumbleShake {
    int dur = 0;
    int freq = 0;
    int pad = 0;
};

// Both pads shake (explosions write pad 1 too); the phone has one motor, so
// the stronger shake wins. Pure, for tests.
RumbleShake rumble_select(int d0, int f0, int d1, int f1);

// Per-present game-thread poll (called from graphics_tick): consume the
// guest shake fields and publish an event. Always consumes, even when muted,
// so a stale shake never fires later.
void rumble_tick();

}  // namespace ma::host::input
