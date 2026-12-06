#include "check.hpp"
#include "target.hpp"

#include <string>

namespace {

void test_parse_targets() {
    auto macos = ma::recomp::parse_target("macos");
    CHECK(macos.has_value());
    CHECK(*macos == ma::recomp::Target::MacOS);
    auto android = ma::recomp::parse_target("android-aarch64");
    CHECK(android.has_value());
    CHECK(*android == ma::recomp::Target::AndroidAarch64);
    CHECK(!ma::recomp::parse_target("").has_value());
    CHECK(!ma::recomp::parse_target("windows").has_value());
    CHECK(!ma::recomp::parse_target("MACOS").has_value());
}

void test_macos_is_default_and_unchanged() {
    const auto& info = ma::recomp::target_info(ma::recomp::Target::MacOS);
    CHECK(std::string(info.name) == "macos");
    CHECK(std::string(info.triple) == "arm64-apple-macosx26.0.0");
    CHECK(std::string(info.cpu) == "apple-m1");
    CHECK(std::string(info.triple) == ma::recomp::kHostTriple);
    CHECK(std::string(info.cpu) == ma::recomp::kHostCpu);
    CHECK(std::string(info.lib_name) == "libgta_sa_native.dylib");
    CHECK(!info.is_elf);
}

void test_android_triple_is_generic_elf() {
    const auto& info = ma::recomp::target_info(ma::recomp::Target::AndroidAarch64);
    CHECK(std::string(info.name) == "android-aarch64");
    CHECK(std::string(info.triple) == "aarch64-unknown-linux-android");
    CHECK(std::string(info.cpu) == "generic");
    CHECK(std::string(info.lib_name) == "libgta_sa_native.so");
    CHECK(info.is_elf);
    CHECK(ma::recomp::kAndroidApiDefault == 21);
    CHECK(ma::recomp::target_triple(ma::recomp::Target::AndroidAarch64, 21) == "aarch64-unknown-linux-android21");
    CHECK(ma::recomp::target_triple(ma::recomp::Target::AndroidAarch64, 29) == "aarch64-unknown-linux-android29");
    CHECK(ma::recomp::target_triple(ma::recomp::Target::MacOS, 21) == ma::recomp::kMacOSTriple);
}

}

int main() {
    test_parse_targets();
    test_macos_is_default_and_unchanged();
    test_android_triple_is_generic_elf();
    return ma::test::finish("recomp.target_selection");
}
