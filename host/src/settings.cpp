#include "settings.hpp"

#include "platform/present_fit.hpp"
#include "platform/window.hpp"

#include <algorithm>
#include <cstdio>
#include <string>

namespace ma::host {

namespace {

constexpr DisplayMode kStandardModes[] = {
    {1280, 720},  {1280, 800},  {1366, 768},  {1440, 900},  {1600, 900},  {1680, 1050},
    {1920, 1080}, {1920, 1200}, {2560, 1440}, {2560, 1600}, {3840, 2160},
};

}

Settings& settings() {
    static Settings s;
    return s;
}

bool parse_window_mode(std::string_view text, WindowMode& out) {
    if (text == "windowed") {
        out = WindowMode::windowed;
    } else if (text == "borderless") {
        out = WindowMode::borderless;
    } else if (text == "fullscreen") {
        out = WindowMode::fullscreen;
    } else {
        return false;
    }
    return true;
}

std::string_view window_mode_name(WindowMode mode) {
    switch (mode) {
    case WindowMode::windowed: return "windowed";
    case WindowMode::borderless: return "borderless";
    case WindowMode::fullscreen: return "fullscreen";
    }
    return "windowed";
}

bool parse_mode(std::string_view text, DisplayMode& out) {
    unsigned w = 0;
    unsigned h = 0;
    char tail = 0;
    // RES: same floor as the ladder (640x360, the lowest the game menu labels);
    // a lower --resolution used to fail arg parsing and abort the boot.
    if (std::sscanf(std::string(text).c_str(), "%ux%u%c", &w, &h, &tail) != 2 || w < 640 || h < 360 || w > 8192 ||
        h > 8192) {
        return false;
    }
    out = {w, h};
    return true;
}

std::vector<DisplayMode> build_mode_list(DisplayMode configured, const std::vector<DisplayMode>& requested,
                                         DisplayMode display) {
    std::vector<DisplayMode> rest;
    if (!requested.empty()) {
        rest = requested;
    } else {
        if (display.width == 0) {
            rest.assign(std::begin(kStandardModes), std::end(kStandardModes));  // headless: no panel to size against
        } else {
            // RES: native, standard heights, fractions and super-sampling at the panel aspect.
            rest = platform::resolution_ladder(display);
        }
    }
    std::ranges::sort(rest, [](const DisplayMode& a, const DisplayMode& b) {
        uint64_t aa = static_cast<uint64_t>(a.width) * a.height;
        uint64_t ba = static_cast<uint64_t>(b.width) * b.height;
        return aa != ba ? aa < ba : a.width < b.width;
    });
    std::vector<DisplayMode> out{configured};
    for (const DisplayMode& m : rest) {
        if (std::ranges::find(out, m) == out.end()) {
            out.push_back(m);
        }
    }
    return out;
}

const std::vector<DisplayMode>& display_modes() {
    // RES: rebuilt when the surface/display or the explicit list changes, so a
    // fold/unfold offers the new native panel resolution. Not when the current mode
    // does: Reset updates settings().width/height, and the mode the game started in
    // (first entry, its saved-index base) must not move under it.
    DisplayMode current = platform::display_pixels(settings().display);
    DisplayMode configured{settings().width, settings().height};
    static DisplayMode cached_display{};
    static std::vector<DisplayMode> cached_requested{};
    static std::vector<DisplayMode> modes;
    if (modes.empty() || !(current == cached_display) || settings().modes != cached_requested) {
        modes = build_mode_list(configured, settings().modes, current);
        cached_display = current;
        cached_requested = settings().modes;
        const DisplayMode& first = modes.empty() ? configured : modes.front();
        std::fprintf(stderr, "[RES] modes: surface %ux%u configured %ux%u -> %zu modes, first %ux%u\n", current.width,
                     current.height, configured.width, configured.height, modes.size(), first.width, first.height);
    }
    return modes;
}

}
