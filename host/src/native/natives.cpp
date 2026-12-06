#include "natives.hpp"

#include "../dispatch.hpp"
#include "../thread.hpp"

#include <bit>
#include <cmath>
#include <cstdio>
#include <format>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace ma::host::native {

namespace {

constexpr uint32_t kDirectX9 = 0x900;
constexpr uint32_t kRwEngineGetNumVideoModes = 0x007f2cc0;
constexpr uint32_t kRwEngineGetVideoModeInfo = 0x007f2cf0;
constexpr uint32_t kVideoModeListGlobal = 0x00c920d0;
constexpr uint32_t kRwVideoModeExclusive = 0x1;
constexpr uint32_t kLabelSize = 100;
constexpr uint32_t kControllerActions = 0x00b70d08;
constexpr uint32_t kControllerActionCount = 59;
constexpr uint32_t kControllerActionStride = 0x20;
constexpr uint32_t kJoypadKeyOffset = 0x18;
constexpr uint32_t kJoystickPresent = 0x00c92148;
constexpr uint32_t kInitDefaultControlConfigJoyPad = 0x00530b00;
constexpr uint32_t kBootJoypadButtons = 0x20;

uint32_t get_dx_version() { return kDirectX9; }

double crt_floor(double x) { return std::floor(x); }

uint32_t get_video_mode_list() {
    static std::mutex mutex;
    static std::vector<uint32_t> labels;
    static uint32_t guard = 0;
    static uint32_t base = 0;  // [guard][one slot per RW mode][guard]; the game gets base + 4
    std::lock_guard lock(mutex);
    GuestState& s = current_thread()->state;
    auto count = guest_call<Conv::cdecl_, int32_t>(s, kRwEngineGetNumVideoModes);
    if (count <= 0) {
        return 0;
    }
    if (base != 0 && labels.size() == static_cast<size_t>(count)) {
        mem::write<uint32_t>(kVideoModeListGlobal, base + 4);
        return base + 4;
    }
    for (uint32_t label : labels) {
        allocator().free(label);
    }
    labels.assign(static_cast<size_t>(count), 0);
    allocator().free(base);
    allocator().free(guard);
    base = allocator().alloc((static_cast<uint32_t>(count) + 2) * 4);
    // The Resolution option steps over unlabeled slots with `while (!list[i]) i++/--`: mode 0 (the
    // windowed desktop) is unlabeled, so stepping left from mode 1 reads list[-1], and a list that ends in
    // an unlabeled mode would run past the end. Non-null guards on both sides stop that.
    guard = allocator().alloc(kLabelSize);
    mem::write<uint32_t>(base, guard);
    mem::write<uint32_t>(base + 4 * (static_cast<uint32_t>(count) + 1), guard);
    uint32_t list = base + 4;
    uint32_t info = allocator().alloc(24);
    for (int32_t i = 0; i < count; ++i) {
        guest_call<Conv::cdecl_, uint32_t>(s, kRwEngineGetVideoModeInfo, info, i);
        uint32_t width = mem::read<uint32_t>(info);
        uint32_t height = mem::read<uint32_t>(info + 4);
        uint32_t depth = mem::read<uint32_t>(info + 8);
        uint32_t flags = mem::read<uint32_t>(info + 12);
        // The original menu hides modes under 640x480; RES lowers that to 640x360 so the list can
        // offer 16:9 / 20:9 360p. The game itself has no other lower bound (RsGlobal follows the mode).
        if ((flags & kRwVideoModeExclusive) == 0 || width < 640 || height < 360) {
            continue;
        }
        labels[static_cast<size_t>(i)] = allocator().alloc(kLabelSize);
        mem::write_cstr(labels[static_cast<size_t>(i)], std::format("{} X {} X {}", width, height, depth));
        mem::write<uint32_t>(list + 4u * static_cast<uint32_t>(i), labels[static_cast<size_t>(i)]);
    }
    allocator().free(info);
    mem::write<uint32_t>(kVideoModeListGlobal, list);
    return list;
}

bool joypad_unbound() {
    for (uint32_t i = 0; i < kControllerActionCount; ++i) {
        if (mem::read<uint32_t>(kControllerActions + i * kControllerActionStride + kJoypadKeyOffset) != 0) {
            return false;
        }
    }
    return true;
}

Memory* load_controller_settings(GuestState& s, uint32_t, Memory* m) {
    uint32_t manager = ecx(s);
    uint32_t file = mem::read<uint32_t>(esp(s) + 4);
    uint8_t loaded = guest_call<Conv::thiscall, uint8_t>(s, redirect_original(), manager, file);
    if (loaded && mem::read<uint8_t>(kJoystickPresent) && joypad_unbound()) {
        guest_call<Conv::thiscall>(s, kInitDefaultControlConfigJoyPad, manager, kBootJoypadButtons);
        std::fprintf(stderr, "[INPUT] gta_sa.set has no joypad bindings; the default joypad layout is applied\n");
    }
    eax(s) = loaded;
    eip(s) = mem::read<uint32_t>(esp(s));
    esp(s) += 8;
    return m;
}

struct EdgeIndex {
    uint32_t edges = 0;
    uint32_t count_addr = 0;
    std::unordered_map<uint32_t, uint16_t> slots;
};

uint32_t edge_key(uint16_t a, uint16_t b) {
    return a < b ? (static_cast<uint32_t>(a) << 16) | b : (static_cast<uint32_t>(b) << 16) | a;
}

uint32_t edge_entry(uint32_t edges, uint32_t index) { return edges + 4 * index; }

void rebuild_edges(EdgeIndex& index, uint32_t edges, uint32_t count_addr, uint16_t count) {
    index.edges = edges;
    index.count_addr = count_addr;
    index.slots.clear();
    for (uint16_t i = 0; i < count; ++i) {
        uint32_t at = edge_entry(edges, i);
        index.slots.try_emplace(edge_key(mem::read<uint16_t>(at), mem::read<uint16_t>(at + 2)), i);
    }
}

// WinMain's state 0 shows the EAX and then the NVIDIA logo, each through the
// splash fade loop at 0x590990 (200 fade-in plus 50 fade-out frames). The
// same loop also runs for the state 6 -> 7 screen (0x748c9a), so only the two
// logo call sites (return addresses 0x748ac0 and 0x748ade) are skipped; any
// other caller runs the original code in the host's x86 interpreter.
constexpr uint32_t kSplashFadeLoop = 0x00590990;
constexpr uint32_t kEaxLogoReturn = 0x00748ac0;
constexpr uint32_t kNvidiaLogoReturn = 0x00748ade;

Memory* skip_logo_splash(GuestState& s, uint32_t, Memory* m) {
    uint32_t ret = mem::read<uint32_t>(esp(s));
    if (ret == kEaxLogoReturn || ret == kNvidiaLogoReturn) {
        static bool logged = false;
        if (!logged) {
            logged = true;
            std::fprintf(stderr, "[NATIVE] EAX and NVIDIA logo splashes skipped\n");
        }
        eip(s) = ret;
        esp(s) += 4;
        return m;
    }
    interpret_missing(s, kSplashFadeLoop);
    return m;
}

// The routine WinMain calls just before that loop (0x590860, the other half
// of the title fade) also renders the logo for many frames, which is why the
// logos still flashed by. Skip it from the same two sites (return addresses
// 0x748abb and 0x748ad9); its third caller (0x748c2b) runs the original code.
constexpr uint32_t kSplashFadeOther = 0x00590860;
constexpr uint32_t kEaxFadeOtherReturn = 0x00748abb;
constexpr uint32_t kNvidiaFadeOtherReturn = 0x00748ad9;

Memory* skip_logo_splash_other(GuestState& s, uint32_t, Memory* m) {
    uint32_t ret = mem::read<uint32_t>(esp(s));
    if (ret == kEaxFadeOtherReturn || ret == kNvidiaFadeOtherReturn) {
        eip(s) = ret;
        esp(s) += 4;
        return m;
    }
    interpret_missing(s, kSplashFadeOther);
    return m;
}

Memory* toggle_shadow_edge(GuestState& s, uint32_t, Memory* m) {
    static EdgeIndex index = [] {
        EdgeIndex e;
        e.slots.reserve(2048);
        return e;
    }();
    const uint32_t edges = ecx(s);
    const uint32_t count_addr = edx(s);
    const uint16_t a = static_cast<uint16_t>(edi(s));
    const uint16_t b = static_cast<uint16_t>(mem::read<uint32_t>(esp(s) + 4));
    const uint16_t count = mem::read<uint16_t>(count_addr);
    if (index.edges != edges || index.count_addr != count_addr || index.slots.size() != count) {
        rebuild_edges(index, edges, count_addr, count);
    }
    const uint32_t key = edge_key(a, b);
    auto found = index.slots.find(key);
    if (found == index.slots.end()) {
        uint32_t at = edge_entry(edges, count);
        mem::write<uint16_t>(at, a);
        mem::write<uint16_t>(at + 2, b);
        mem::write<uint16_t>(count_addr, static_cast<uint16_t>(count + 1));
        index.slots.emplace(key, count);
        eax(s) = count;
    } else {
        const uint16_t slot = found->second;
        index.slots.erase(found);
        if (count > 1) {
            const uint32_t last = edge_entry(edges, count - 1u);
            const uint16_t la = mem::read<uint16_t>(last);
            const uint16_t lb = mem::read<uint16_t>(last + 2);
            const uint32_t at = edge_entry(edges, slot);
            mem::write<uint16_t>(at, la);
            mem::write<uint16_t>(at + 2, lb);
            if (slot != count - 1u) {
                index.slots[edge_key(la, lb)] = slot;
            }
        }
        mem::write<uint16_t>(count_addr, static_cast<uint16_t>(count - 1));
        eax(s) = slot;
    }
    eip(s) = mem::read<uint32_t>(esp(s));
    esp(s) += 4;
    return m;
}

Memory* ftol(GuestState& s, uint32_t, Memory* m) {
    const double value = x87_pop(s);
    const double nearest = std::nearbyint(value);
    const bool in_range = nearest >= -9223372036854775808.0 && nearest < 9223372036854775808.0;
    const int64_t rounded = in_range ? static_cast<int64_t>(nearest) : std::numeric_limits<int64_t>::min();
    uint64_t result = static_cast<uint64_t>(rounded);
    if (static_cast<uint32_t>(result) != 0 || (static_cast<uint32_t>(result >> 32) & 0x7fffffffu) != 0) {
        uint32_t diff = std::bit_cast<uint32_t>(static_cast<float>(value - static_cast<double>(rounded)));
        if (std::signbit(value)) {
            diff ^= 0x80000000u;
            result += diff >= 0x80000001u ? 1 : 0;
        } else {
            result -= diff >= 0x80000001u ? 1 : 0;
        }
        ecx(s) = diff + 0x7fffffffu;
    }
    eax(s) = static_cast<uint32_t>(result);
    edx(s) = static_cast<uint32_t>(result >> 32);
    eip(s) = mem::read<uint32_t>(esp(s));
    esp(s) += 4;
    return m;
}

constexpr NativeSymbol kSymbols[] = {
    {"ma_get_dx_version", native_trace<Conv::cdecl_, get_dx_version>},
    {"ma_get_video_mode_list", native_trace<Conv::cdecl_, get_video_mode_list>},
    {"ma_crt_floor", native_trace<Conv::cdecl_, crt_floor>},
    {"ma_ftol", ftol},
    {"ma_load_controller_settings", load_controller_settings},
    {"ma_toggle_shadow_edge", toggle_shadow_edge},
    {"ma_skip_logo_splash", skip_logo_splash},
    {"ma_skip_logo_splash_other", skip_logo_splash_other},
};

}

std::span<const NativeSymbol> builtin_symbols() { return kSymbols; }

TraceFn find_symbol(std::string_view name) {
    for (auto table : {std::span<const NativeSymbol>(kSymbols), silentpatch_symbols(), widescreen_symbols(),
                        widescreen_hud_symbols(), project2dfx_symbols(), menu_frontend_symbols(), trainer_symbols()}) {
        for (const auto& symbol : table) {
            if (symbol.name == name) {
                return symbol.fn;
            }
        }
    }
    return nullptr;
}

MidHookFn find_mid_hook(std::string_view name) {
    for (auto table : {silentpatch_mid_hooks(), widescreen_mid_hooks(), widescreen_hud_mid_hooks(), project2dfx_mid_hooks(),
                        highfps_mid_hooks(), menu_frontend_mid_hooks()}) {
        for (const auto& hook : table) {
            if (hook.name == name) {
                return hook.fn;
            }
        }
    }
    return nullptr;
}

SlotFn find_slot(std::string_view name) {
    for (auto table : {silentpatch_slots(), widescreen_slots(), widescreen_hud_slots(), project2dfx_slots()}) {
        for (const auto& slot : table) {
            if (slot.name == name) {
                return slot.fn;
            }
        }
    }
    return nullptr;
}

}
