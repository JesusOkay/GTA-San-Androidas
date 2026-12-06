// High-fps correctness fixes: per-site frame-time rescaling so the simulation
// behaves at 60 fps as it does at 30 fps. Behaviour at 30 fps (or with the
// settings off) is unchanged by construction: every scale factor is 1 there.
//
// Adapted from sonochiwa/sa-high-fps-fixes (MIT licence, Copyright (c) sonochiwa)
// wheels.cpp / swimming.cpp / buoyancy.cpp, re-expressed for this port's
// mid_hook model (the hook pushes the rescaled value and resumes past the
// stock instruction, or returns to it untouched when inactive). The splash
// gating and swim-pitch parts of those upstream fixes are deliberately not
// ported: splashes are cosmetic and the pitch decay is a separate switch.
// FramerateVigilante (ThirteenAG, MIT) documents the same sites; the rail
// wheel-spin reading of CTimer::ms_fTimeStep directly is not used here.
//
// Every guest address below was verified instruction-by-instruction against
// out/android-game/exe/gta_sa.exe (PC 1.0 US) with llvm-objdump; the expected
// bytes are quoted in manifest/highfps.yaml. The data addresses (timestep,
// friction variable) are read live, exactly as the stock code reads them.

#include <cmath>
#include <cstdint>
#include <cstring>

#ifndef HIGHFPS_LOGIC_ONLY
#include "natives.hpp"

#include "../guest_memory.hpp"
#include "../mod_settings.hpp"

#include <atomic>
#include <cstdio>
#endif

namespace ma::host::native::highfps {

// The 30 fps timestep the whole game was tuned for (CTimer::ms_fTimeStep).
inline constexpr float kOriginalTimeStep = 50.0f / 30.0f;

// Frame-time ratio: 1.0 at 30 fps, 0.5 at 60 fps. Degenerate readings keep the
// stock behaviour (ratio 1.0) instead of scaling by garbage.
float timestep_ratio(float time_step) {
    if (!std::isfinite(time_step) || time_step <= 0.0f) {
        return 1.0f;
    }
    return time_step / kOriginalTimeStep;
}

// Wheel friction is a per-frame loss, so it scales linearly with frame time.
float friction_scaled(float base, float time_step) { return base * timestep_ratio(time_step); }

// The swim animation shift is a per-frame displacement; turning it into a
// speed means dividing by the ratio. Only above 30 fps, otherwise identity.
float swim_shift_scale(float time_step) {
    if (!std::isfinite(time_step) || time_step <= 0.0f || time_step >= kOriginalTimeStep) {
        return 1.0f;
    }
    return kOriginalTimeStep / time_step;
}

// Buoyancy: the cutoff is evaluated in original-timestep units, the stored
// impulse is scaled back to the current frame. At 30 fps base * 1.0 is
// bit-identical to the stock impulse, and compare/mass order matches stock.
void buoyancy_terms(float immersion, float buoyancy, float mass, float vz, float time_step, float* stored,
                    float* compare, float* mass_times_vz) {
    float base = immersion * buoyancy * kOriginalTimeStep;
    *stored = base * timestep_ratio(time_step);
    *compare = base * 4.0f;
    *mass_times_vz = mass * vz;
}

// Script blocklist (mirrors [H] forSchools/forMinigames/forMissions): 0 = no
// clamp, 1 = school or minigame script, 2 = the Just-Business indoor mission.
// Case-insensitive like the upstream _stricmp over the 8-byte script name.
int script_class(const char* name) {
    auto matches = [](const char* n, const char* want) {
        for (int i = 0; i < 8; ++i) {
            char a = n[i];
            char b = want[i];
            if (a >= 'a' && a <= 'z') {
                a = static_cast<char>(a - 32);
            }
            if (a != b) {
                return false;
            }
            if (a == 0) {
                return true;
            }
        }
        return true;
    };
    if (matches(name, "DSKOOL") || matches(name, "BOAT") || matches(name, "BSKOOL") || matches(name, "POOL2") ||
        matches(name, "GFSEX")) {
        return 1;
    }
    if (matches(name, "DRUGS1")) {
        return 2;
    }
    return 0;
}

// Clamp reason codes, cutscene first like the upstream check order:
// 0 = no clamp, 1 = cutscene, 2 = letterbox borders, 3 = blocklisted script,
// 4 = indoor mission script.
int clamp_reason(int cutscene, int letterbox, int blocked_script, int drugs_indoor) {
    if (cutscene) {
        return 1;
    }
    if (letterbox) {
        return 2;
    }
    if (blocked_script) {
        return 3;
    }
    if (drugs_indoor) {
        return 4;
    }
    return 0;
}

const char* block_text(int reason) {
    switch (reason) {
    case 1:
        return "cutscene";
    case 2:
        return "letterbox borders";
    case 3:
        return "school/minigame script";
    case 4:
        return "indoor mission script";
    default:
        return "unknown";
    }
}

// configured 0 = uncapped. The clamp only ever lowers the limit, never raises
// one already below 30.
int effective_limit(int configured, int blocked) {
    if (!blocked || configured == 30) {
        return configured;
    }
    if (configured == 0 || configured > 30) {
        return 30;
    }
    return configured;
}

// Running-script list walk (CRunningScript: next at +0, 8-byte name at +8).
// Pure: field reads go through callbacks so Linux ctest can use a fake guest
// memory instead of the real reservation. Returns a clamp_reason() code.
struct ScriptListReads {
    uint32_t (*next)(uint32_t addr);
    void (*name)(uint32_t addr, char out[8]);
};

int classify_script_list(uint32_t head, ScriptListReads reads, int32_t game_area) {
    int blocked_script = 0;
    int drugs_indoor = 0;
    for (uint32_t script = head, i = 0; script != 0 && i < 256; script = reads.next(script), ++i) {
        char name[8];
        reads.name(script + 8, name);
        int cls = script_class(name);
        if (cls == 1) {
            blocked_script = 1;
        } else if (cls == 2 && game_area != 0) {
            drugs_indoor = 1;
        }
    }
    return clamp_reason(0, 0, blocked_script, drugs_indoor);
}

} // namespace ma::host::native::highfps

#ifndef HIGHFPS_LOGIC_ONLY

namespace ma::host::native {

namespace {

constexpr uint32_t kTimeStep = 0x00b7cb5c;
constexpr uint32_t kFrictionConstant = 0x00c2b9cc;
constexpr uint32_t kPedAnimMovingShift = 0x4d8;
constexpr uint32_t kProcessSwimmingResistance = 0x0068a1d0;
constexpr uint32_t kSwimResistanceResume = 0x0068b4b0;
constexpr uint32_t kBuoyancyThresholdReturn = 0x006c27c8;
constexpr uint32_t kCutsceneRunning = 0x00b5f851;
constexpr uint32_t kCameraWideScreenOn = 0x00b6f065;
// Active running-script list head: 0x00a8b42c holds the first CRunningScript
// (next at +0, 8-byte name at +8); 0x00a8b428 is the idle head and 0x00a8b430
// the ScriptsArray itself. Verified in disasm: 0x00468d7a loads 0xa8b430 as
// the array base for init, while the name-search walk at 0x0048a532 loads the
// head from 0xa8b42c and the name via `lea 0x8(%edi)`.
constexpr uint32_t kActiveScriptsHead = 0x00a8b42c;
constexpr uint32_t kGameCurrentArea = 0x00b72914;

// The highfps.* keys do not exist in mods/settings.yaml yet (the orchestrator
// adds them); a missing key gates the fix off instead of throwing. Frame
// limiting itself is the existing silentpatch.frame_limit choice.
bool setting_flag(const char* key) {
    const auto* spec = mod_schema().find(key);
    return spec != nullptr && mod_settings().flag(key);
}

bool limit_above_30() { return mod_settings().choice("silentpatch.frame_limit") != "30"; }

bool wheel_active() { return setting_flag("highfps.wheel_friction") && limit_above_30(); }

bool swim_active() { return setting_flag("highfps.swimming") && limit_above_30(); }

void log_once(std::atomic<bool>& flag, const char* text) {
    if (!flag.exchange(true)) {
        std::fprintf(stderr, "[HF] %s\n", text);
    }
}

struct SavedRegs {
    explicit SavedRegs(GuestState& s)
        : s_(s), eax_(eax(s)), ecx_(ecx(s)), edx_(edx(s)), ebx_(ebx(s)), esi_(esi(s)), edi_(edi(s)), ebp_(ebp(s)) {}
    ~SavedRegs() {
        eax(s_) = eax_;
        ecx(s_) = ecx_;
        edx(s_) = edx_;
        ebx(s_) = ebx_;
        esi(s_) = esi_;
        edi(s_) = edi_;
        ebp(s_) = ebp_;
    }
    GuestState& s_;
    uint32_t eax_, ecx_, edx_, ebx_, esi_, edi_, ebp_;
};

uint32_t wheel_friction(GuestState& s, uint32_t pc) {
    if (!wheel_active()) {
        return pc;
    }
    static std::atomic<bool> reached = false;
    float scaled = highfps::friction_scaled(mem::read<float>(kFrictionConstant), mem::read<float>(kTimeStep));
    x87_push(s, static_cast<double>(scaled));
    log_once(reached, "wheel friction rescaled to the real frame time");
    return pc + 6;
}

uint32_t swim_surface(GuestState& s, uint32_t pc) {
    if (!swim_active()) {
        return pc;
    }
    static std::atomic<bool> reached = false;
    x87_push(s, static_cast<double>(highfps::kOriginalTimeStep));
    log_once(reached, "swim surface pull runs at the 30 fps rate");
    return pc + 6;
}

uint32_t swim_resistance(GuestState& s, uint32_t pc) {
    if (!swim_active()) {
        return pc;
    }
    static std::atomic<bool> reached = false;
    uint32_t ped = esi(s);
    uint32_t task = edi(s);
    float saved[2] = {0.0f, 0.0f};
    bool scaled = false;
    if (ped != 0) {
        float scale = highfps::swim_shift_scale(mem::read<float>(kTimeStep));
        if (scale != 1.0f) {
            saved[0] = mem::read<float>(ped + kPedAnimMovingShift);
            saved[1] = mem::read<float>(ped + kPedAnimMovingShift + 4);
            mem::write<float>(ped + kPedAnimMovingShift, saved[0] * scale);
            mem::write<float>(ped + kPedAnimMovingShift + 4, saved[1] * scale);
            scaled = true;
        }
    }
    {
        SavedRegs saved_regs(s);
        guest_call<Conv::thiscall>(s, kProcessSwimmingResistance, task, ped);
    }
    if (scaled) {
        mem::write<float>(ped + kPedAnimMovingShift, saved[0]);
        mem::write<float>(ped + kPedAnimMovingShift + 4, saved[1]);
    }
    log_once(reached, "swimming speed rescaled to the real frame time");
    // The stock bytes pushed esi (the ped) before this call and the real
    // callee's `ret 4` would have consumed it. guest_call restores esp to its
    // entry value, so consume the stock push here and resume past the call
    // (0x0068b4b0: `push esi; mov ecx,edi; call 0x68aa70; ...`, verified in
    // disasm). Returning the popped stack top instead would jump to the ped
    // pointer; the manifest `resume` is documentary (run_mid_hook uses the
    // hook's return value as the next eip).
    esp(s) += 4;
    return kSwimResistanceResume;
}

uint32_t buoyancy_threshold(GuestState& s, uint32_t pc) {
    if (!swim_active()) {
        return pc;
    }
    static std::atomic<bool> reached = false;
    float immersion = mem::read<float>(esi(s) + 0xbc);
    float buoy = mem::read<float>(esi(s) + 0x6c);
    esp(s) += 0x0c;
    float stored = 0.0f;
    float compare = 0.0f;
    float mass_times_vz = 0.0f;
    highfps::buoyancy_terms(immersion, buoy, mem::read<float>(eax(s) + 0x8c), mem::read<float>(eax(s) + 0x4c),
                            mem::read<float>(kTimeStep), &stored, &compare, &mass_times_vz);
    mem::write<float>(ecx(s) + 8, stored);
    x87_push(s, static_cast<double>(stored));
    x87_push(s, static_cast<double>(mass_times_vz));
    x87_push(s, static_cast<double>(compare));
    log_once(reached, "buoyancy cutoff evaluated in 30 fps units");
    return kBuoyancyThresholdReturn;
}

uint32_t buoyancy_store(GuestState& s, uint32_t pc) {
    if (!swim_active()) {
        return pc;
    }
    static std::atomic<bool> reached = false;
    float impulse = static_cast<float>(x87_pop(s));
    float scaled = impulse * highfps::timestep_ratio(mem::read<float>(kTimeStep));
    mem::write<float>(ecx(s) + 8, scaled);
    eax(s) = (eax(s) & 0xffffff00u) | 1u;
    esi(s) = mem::read<uint32_t>(esp(s));
    esp(s) += 4;
    esp(s) += 0x0c;
    uint32_t ret = mem::read<uint32_t>(esp(s));
    esp(s) += 4;
    esp(s) += 0x0c;
    log_once(reached, "buoyancy reduced impulse scaled to the real frame");
    return ret;
}

constexpr MidHookSymbol kMidHooks[] = {
    {"hf_wheel_friction", wheel_friction},
    {"hf_swim_surface", swim_surface},
    {"hf_swim_resistance", swim_resistance},
    {"hf_buoyancy_threshold", buoyancy_threshold},
    {"hf_buoyancy_store", buoyancy_store},
};

} // namespace

std::span<const MidHookSymbol> highfps_mid_hooks() { return kMidHooks; }

namespace highfps {

// Auto-clamp query for the frame limiter: a blocklisted situation (engine
// cutscene, letterbox borders, school/minigame script, indoor Just-Business
// script) forces the pace back to 30 fps. All reads are null-checked and the
// script walk is capped, so corrupt guest state just reads as "not blocked".
namespace {

uint32_t guest_script_next(uint32_t addr) { return mem::read<uint32_t>(addr); }

void guest_script_name(uint32_t addr, char out[8]) { std::memcpy(out, mem::ptr(addr), 8); }

} // namespace

int block_code() {
    if (mem::read<uint8_t>(kCutsceneRunning) != 0) {
        return 1;
    }
    if (mem::read<uint8_t>(kCameraWideScreenOn) != 0) {
        return 2;
    }
    return classify_script_list(mem::read<uint32_t>(kActiveScriptsHead),
                                {guest_script_next, guest_script_name}, mem::read<int32_t>(kGameCurrentArea));
}

} // namespace highfps

} // namespace ma::host::native

#endif
