// Android controllers: the app reads KeyEvent/MotionEvent from InputDevice
// SOURCE_GAMEPAD|SOURCE_JOYSTICK and forwards one snapshot per change through
// ma_host_android_pad (android_bridge.h). The snapshot feeds the same
// set_device_pad() that gamepad.mm feeds from GameController.framework.
#include "gamepad.hpp"

#include "input_state.hpp"

#include "../platform/android_bridge.h"

#include <algorithm>
#include <atomic>
#include <cstdio>

namespace ma::host::input {

namespace {

std::atomic<bool> g_started{false};
std::atomic<bool> g_connected{false};

}

void start_gamepads() {
    if (!g_started.exchange(true)) {
        std::fprintf(stderr, "[INPUT] Android controllers: waiting for the app to forward pad snapshots\n");
    }
}

}

extern "C" void ma_host_android_pad(int connected, uint32_t buttons, float lx, float ly, float rx, float ry) {
    using namespace ma::host::input;
    bool now = connected != 0;
    if (g_connected.exchange(now) != now) {
        std::fprintf(stderr, "[INPUT] controller %s\n", now ? "connected" : "disconnected");
    }
    if (!now) {
        set_device_pad({});
        return;
    }
    PadState s;
    s.connected = true;
    s.lx = std::clamp(lx, -1.0f, 1.0f);
    s.ly = std::clamp(ly, -1.0f, 1.0f);
    s.rx = std::clamp(rx, -1.0f, 1.0f);
    s.ry = std::clamp(ry, -1.0f, 1.0f);
    s.buttons = buttons & ((1u << static_cast<unsigned>(PadButton::count)) - 1);
    set_device_pad(s);
}
