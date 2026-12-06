// Guest-side glue for the Android fixture library.
//
// This file is linked into libgta_sa_native.so ONLY for the synthetic
// fixture build (via sa-recomp link --extra-obj). It is not part of the game
// path: the game library gets its __remill_function_call and dispatch from
// the host instead.
//
// The lifted fixture trace (sub_00401000, produced by the real lift path from
// tools/recomp/make_android_fixture.py output) performs one indirect guest
// call: `call dword ptr [IAT]` where the IAT slot holds kImportThunk.
// Our __remill_function_call intercepts that address and forwards to the
// host import ma_fixture_host_import, which the host process provides (the
// .so leaves it undefined and it resolves from the host at dlopen time).
//
// Contract constants must match tools/recomp/make_android_fixture.py and
// tests/recomp/android_fixture_host.cpp; check_android_fixture.py verifies.

#include <cstdint>
#include <cstring>

#define ADDRESS_SIZE_BITS 32
#define HAS_FEATURE_AVX 0
#define HAS_FEATURE_AVX512 0
#include "remill/Arch/X86/Runtime/State.h"

struct Memory;

namespace {

constexpr uint32_t kEntry = 0x00401000;
constexpr uint32_t kIatVa = 0x00402030;
constexpr uint32_t kImportThunk = 0xF0000000;
constexpr uint32_t kStackTop = 0x00300000;
constexpr uint32_t kReturnSentinel = 0xFFFFFFF0;
// Covers the IAT slot (0x00402030) and the guest stack below kStackTop.
constexpr uint32_t kGuestMemSize = 0x00510000;

alignas(4096) uint8_t g_fixture_mem[kGuestMemSize];

void write_u32(uint8_t* base, uint32_t va, uint32_t value) {
    std::memcpy(base + va, &value, sizeof(value));
}

uint32_t read_u32(const uint8_t* base, uint32_t va) {
    uint32_t value = 0;
    std::memcpy(&value, base + va, sizeof(value));
    return value;
}

}  // namespace

extern "C" {

uint8_t* ma_guest_base = g_fixture_mem;

// Host-provided import (undefined here, resolved from the host at load).
uint32_t ma_fixture_host_import(uint32_t value);

// Lifted fixture trace from the real lift path.
Memory* sub_00401000(X86State* state, uint32_t pc, Memory* memory);

Memory* __remill_function_call(X86State& state, uint32_t pc, Memory* memory) {
    if (pc == kImportThunk) {
        uint32_t arg = read_u32(ma_guest_base, state.gpr.rsp.dword + 4);
        state.gpr.rax.dword = ma_fixture_host_import(arg);
        return memory;
    }
    __builtin_trap();
}

// Traps: the fixture trace never takes these paths. They exist so the
// fixture .so is self-contained at dlopen time; firing one means the lift
// produced something unexpected.
Memory* __remill_jump(X86State&, uint32_t, Memory*) { __builtin_trap(); }
Memory* __remill_missing_block(X86State&, uint32_t, Memory*) { __builtin_trap(); }
Memory* __remill_error(X86State&, uint32_t, Memory*) { __builtin_trap(); }
Memory* __remill_async_hyper_call(X86State&, uint32_t, Memory*) { __builtin_trap(); }
Memory* __remill_sync_hyper_call(X86State&, Memory*, SyncHyperCall::Name) { __builtin_trap(); }

// Simple C entry point exported by the fixture library. Sets up guest
// memory, installs the import thunk, runs the recompiled trace, and returns
// the guest eax (expected 42).
__attribute__((visibility("default"))) uint32_t ma_fixture_run(void) {
    static X86State state;
    static_assert(sizeof(X86State) == 3504, "remill X86 State layout changed; update the fixture");
    std::memset(&state, 0, sizeof(state));
    write_u32(ma_guest_base, kIatVa, kImportThunk);
    uint32_t esp = kStackTop;
    esp -= 4;
    write_u32(ma_guest_base, esp, kReturnSentinel);
    state.gpr.rsp.dword = esp;
    Memory* memory = nullptr;
    Memory* out = sub_00401000(&state, kEntry, memory);
    (void)out;
    return state.gpr.rax.dword;
}

}  // extern "C"
