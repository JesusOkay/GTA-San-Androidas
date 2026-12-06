// Static Android runner for the fixture: links the SAME recompiled objects
// (lifted shards + guest intrinsics + fixture wrapper) statically and runs
// ma_fixture_run() directly, without dlopen.
//
// Purpose: qemu-aarch64 executes static Android binaries, but the static
// libdl.a is a stub, so the dlopen-based checker (android_fixture_host.cpp,
// used for the APK path) cannot run under qemu. This runner gives separate
// evidence that the recompiled guest function actually executes correctly on
// AArch64, without confusing a libdl stub failure with a bad library.
//
// It is NOT a substitute for the dynamic APK check: the coordinator's
// runtime integration still validates the .so through
// ma_android_fixture_check + dlopen on a device.
//
// Build (NDK 29, Linux), with clang++ from the NDK prebuilt dir:
//     --target=aarch64-linux-android21 plus --sysroot to the NDK sysroot,
//     -static -O2 -o fixture_static_run, then the object list:
//     android_fixture_static_run.cpp fixture_wrapper.o shard_*.o
//     guest_intrinsics.o functable.o
// Run:
//   qemu-aarch64 ./fixture_static_run   (exit 0 == pass)

#include <cstdint>
#include <cstdio>

namespace {

int g_import_calls = 0;
uint32_t g_import_arg = 0;

constexpr uint32_t kExpectedResult = 42;
constexpr uint32_t kExpectedArg = 7;

}  // namespace

extern "C" {

// Same host import as the dynamic checker: the guest crosses here.
__attribute__((visibility("default"))) uint32_t ma_fixture_host_import(uint32_t value) {
    ++g_import_calls;
    g_import_arg = value;
    return value * 6;
}

uint32_t ma_fixture_run(void);

}  // extern "C"

int main() {
    uint32_t result = ma_fixture_run();
    if (result != kExpectedResult) {
        std::fprintf(stderr, "fixture_static_run: ma_fixture_run() = %u, want %u\n", result, kExpectedResult);
        return 4;
    }
    if (g_import_calls != 1) {
        std::fprintf(stderr, "fixture_static_run: import called %d times, want 1\n", g_import_calls);
        return 5;
    }
    if (g_import_arg != kExpectedArg) {
        std::fprintf(stderr, "fixture_static_run: import arg %u, want %u\n", g_import_arg, kExpectedArg);
        return 6;
    }
    std::printf("fixture_static_run: ok (result=42, import x1 arg=7)\n");
    return 0;
}
