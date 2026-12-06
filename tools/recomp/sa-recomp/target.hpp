#pragma once

#include <expected>
#include <string>
#include <string_view>

// Target selection for sa-recomp code generation and linking.
//
// The default target preserves the historical behaviour: AArch64 macOS
// (Mach-O, Apple CPU). The android-aarch64 target produces AArch64 ELF
// (generic CPU) suitable for linking with Clang/LLD against an NDK sysroot.
//
// This header is intentionally free of LLVM includes so that target
// selection can be unit-tested without LLVM/Remill present.

namespace ma::recomp {

enum class Target {
    MacOS,
    AndroidAarch64,
};

inline constexpr const char* kMacOSTriple = "arm64-apple-macosx26.0.0";
inline constexpr const char* kMacOSCpu = "apple-m1";
inline constexpr const char* kAndroidTriple = "aarch64-unknown-linux-android";
inline constexpr const char* kAndroidCpu = "generic";

// Minimum Android API level for the android-aarch64 target.
//
// AArch64 Android requires API 21 at minimum (first release with the 64-bit
// ABI). We default to 21 so the produced library loads on every 64-bit
// device; raise it with --android-api only if a newer NDK API is needed.
inline constexpr unsigned kAndroidApiDefault = 21;

inline constexpr const char* kMacOSLibName = "libgta_sa_native.dylib";
inline constexpr const char* kAndroidLibName = "libgta_sa_native.so";

// Historical names kept for compatibility; they describe the macOS default.
inline constexpr const char* kHostTriple = kMacOSTriple;
inline constexpr const char* kHostCpu = kMacOSCpu;

struct TargetInfo {
    Target target;
    const char* name;
    const char* triple;
    const char* cpu;
    const char* lib_name;
    bool is_elf;
};

inline constexpr TargetInfo kMacOSTarget{Target::MacOS, "macos", kMacOSTriple, kMacOSCpu, kMacOSLibName, false};
inline constexpr TargetInfo kAndroidTarget{Target::AndroidAarch64, "android-aarch64", kAndroidTriple, kAndroidCpu,
                                           kAndroidLibName, true};

inline const TargetInfo& target_info(Target target) {
    return target == Target::AndroidAarch64 ? kAndroidTarget : kMacOSTarget;
}

inline std::string target_triple(Target target, unsigned android_api = kAndroidApiDefault) {
    return target == Target::AndroidAarch64 ? std::string(kAndroidTriple) + std::to_string(android_api)
                                            : std::string(kMacOSTriple);
}

inline std::expected<Target, std::string> parse_target(std::string_view name) {
    if (name == kMacOSTarget.name) {
        return Target::MacOS;
    }
    if (name == kAndroidTarget.name) {
        return Target::AndroidAarch64;
    }
    return std::unexpected(std::string("unknown target \"") + std::string(name) +
                           "\", expected \"macos\" or \"android-aarch64\"");
}

}
