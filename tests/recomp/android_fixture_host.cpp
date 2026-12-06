// Host-side checker for the Android fixture library.
//
// Contract (see tests/recomp/README-android.md):
// - Exports `ma_android_fixture_check(const char *library_path)` (C ABI,
//   default visibility). Returns 0 only when every check passes:
//   1. dlopen(library_path, RTLD_NOW) succeeds.
//   2. dlsym(ma_fixture_run) succeeds.
//   3. Calling ma_fixture_run() returns 42 (the recompiled guest executed).
//   4. The guest crossed into the host import exactly once:
//      ma_fixture_host_import(7) was called, returning 7*6 = 42.
// - Defines the host import `ma_fixture_host_import(uint32_t)` (C ABI,
//   default visibility) returning `value * 6`. The fixture .so leaves it
//   undefined; it resolves to this definition from the host process, so the
//   host executable must export dynamic symbols (-rdynamic / -export-dynamic
//   on Linux; the Android app's linker namespace must expose it in the APK).
//
// Build the standalone checker with -DANDROID_FIXTURE_HOST_MAIN to get a
// main() that runs the check on argv[1].

#include <cstdint>
#include <cstdio>
#include <dlfcn.h>

namespace {

int g_import_calls = 0;
uint32_t g_import_arg = 0;

constexpr uint32_t kExpectedResult = 42;
constexpr uint32_t kExpectedArg = 7;

}  // namespace

extern "C" {

__attribute__((visibility("default"))) uint32_t ma_fixture_host_import(uint32_t value) {
    ++g_import_calls;
    g_import_arg = value;
    return value * 6;
}

__attribute__((visibility("default"))) int ma_android_fixture_check(const char* library_path) {
    g_import_calls = 0;
    g_import_arg = 0;
    void* lib = dlopen(library_path, RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        std::fprintf(stderr, "ma_android_fixture_check: dlopen: %s\n", dlerror());
        return 2;
    }
    using RunFn = uint32_t (*)();
    auto run = reinterpret_cast<RunFn>(dlsym(lib, "ma_fixture_run"));
    if (!run) {
        std::fprintf(stderr, "ma_android_fixture_check: dlsym(ma_fixture_run): %s\n", dlerror());
        dlclose(lib);
        return 3;
    }
    uint32_t result = run();
    int rc = 0;
    if (result != kExpectedResult) {
        std::fprintf(stderr, "ma_android_fixture_check: ma_fixture_run() = %u, want %u\n", result, kExpectedResult);
        rc = 4;
    }
    if (g_import_calls != 1) {
        std::fprintf(stderr, "ma_android_fixture_check: import called %d times, want 1\n", g_import_calls);
        rc = 5;
    }
    if (g_import_arg != kExpectedArg) {
        std::fprintf(stderr, "ma_android_fixture_check: import arg %u, want %u\n", g_import_arg, kExpectedArg);
        rc = 6;
    }
    if (rc == 0) {
        std::printf("ma_android_fixture_check: ok (result=42, import x1 arg=7)\n");
    }
    dlclose(lib);
    return rc;
}

#ifdef ANDROID_FIXTURE_HOST_MAIN
int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <libgta_sa_native.so>\n", argc > 0 ? argv[0] : "android_fixture_host");
        return 64;
    }
    return ma_android_fixture_check(argv[1]);
}
#endif

}  // extern "C"
