// DRV tests: meta.json parsing/validation, zip-slip safety, crash-loop
// state machine, loader fallback (fake driver dir). No Vulkan device needed.
#include "check.hpp"

#include "gfx/vk/driver_manager.hpp"
#include "gfx/vk/vk_loader.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace ma::gfx::vkdriver;
using ma::gfx::vkloader::Config;

namespace {

std::string tmp_root() {
    const char* t = std::getenv("TMPDIR");
    fs::path p = (t && *t ? fs::path(t) : fs::temp_directory_path()) /
                  ("vkdrv-test-" + std::to_string(static_cast<unsigned long long>(::getpid())));
    std::error_code ec;
    fs::remove_all(p, ec);
    fs::create_directories(p, ec);
    return p.string();
}

void write_file(const std::string& path, const std::string& s) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << s;
}

const char* kGoodMeta =
    R"({"name":"Turnip Test","description":"test driver","author":"Tester",)"
    R"("packageVersion":"26.3.0","vendor":"Mesa","driverVersion":"26.3.0",)"
    R"("minApi":30,"libraryName":"libvulkan_freedreno.so"})";

// Minimal 64-bit LE AArch64 ELF (header only; arch check reads e_ident only).
void write_fake_elf(const std::string& path) {
    unsigned char e[128] = {};
    e[0] = 0x7f;
    e[1] = 'E';
    e[2] = 'L';
    e[3] = 'F';
    e[4] = 2;    // 64-bit
    e[5] = 1;    // LE
    e[6] = 1;    // version
    e[18] = 183;  // EM_AARCH64 lo
    e[19] = 0;
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<char*>(e), sizeof(e));
}

void test_meta_parse() {
    auto ok = parse_meta_json(kGoodMeta, "turnip-test");
    CHECK(ok.ok);
    // Real K11MCH1 Turnip v26.0.0 R8 meta.json (device regression): numeric
    // packageVersion without dots and a free-text driverVersion.
    auto real = parse_meta_json(
        R"({"schemaVersion":1,"name":"Mesa Turnip driver v26.0.0 - R8","description":"Compiled from Source + unsupported gpu hacks",)"
        R"("author":"KIMCHI","packageVersion":"1","vendor":"Mesa","driverVersion":"Vulkan 1.4.335","minApi":27,)"
        R"("libraryName":"vulkan.ad07xx.so"})", "turnip-v26-r8");
    CHECK(real.ok);
    CHECK(ok.meta.name == "Turnip Test");
    CHECK(ok.meta.vendor == "Mesa");
    CHECK(ok.meta.minApi == 30);
    CHECK(ok.meta.libraryName == "libvulkan_freedreno.so");

    auto bad_vendor = parse_meta_json(
        R"({"name":"x","description":"d","author":"a","packageVersion":"1.0.0",)"
        R"("vendor":"NVIDIA","driverVersion":"1.0.0","minApi":30,"libraryName":"libvulkan_x.so"})",
        "x");
    CHECK(!bad_vendor.ok);
    auto bad_ver = parse_meta_json(
        R"({"name":"x","description":"d","author":"a","packageVersion":"abc",)"
        R"("vendor":"Mesa","driverVersion":"1.0.0","minApi":30,"libraryName":"libvulkan_x.so"})",
        "x");
    CHECK(!bad_ver.ok);
    auto bad_lib = parse_meta_json(
        R"({"name":"x","description":"d","author":"a","packageVersion":"1.0.0",)"
        R"("vendor":"Mesa","driverVersion":"1.0.0","minApi":30,"libraryName":"../evil.so"})",
        "x");
    CHECK(!bad_lib.ok);
    auto bad_api = parse_meta_json(
        R"({"name":"x","description":"d","author":"a","packageVersion":"1.0.0",)"
        R"("vendor":"Mesa","driverVersion":"1.0.0","minApi":19,"libraryName":"libvulkan_x.so"})",
        "x");
    CHECK(!bad_api.ok);
}

void test_zip_slip() {
    CHECK(zip_entry_safe("libvulkan_freedreno.so"));
    CHECK(zip_entry_safe("meta.json"));
    CHECK(zip_entry_safe("a/b/c.so"));
    CHECK(!zip_entry_safe(""));
    CHECK(!zip_entry_safe("/abs.so"));
    CHECK(!zip_entry_safe("../evil.so"));
    CHECK(!zip_entry_safe("a/../../evil.so"));
    CHECK(!zip_entry_safe("a\\b.so"));
    CHECK(!zip_entry_safe("C:/evil.so"));
    CHECK(!zip_entry_safe("a//b.so"));
    CHECK(sanitize_package_id("turnip-r6").size() > 0);
    CHECK(sanitize_package_id("../evil").empty());
    CHECK(sanitize_package_id("UPPER").empty());
}

void test_validate_and_select(const std::string& root) {
    const std::string pkg = root + "/turnip-test";
    std::error_code ec;
    fs::create_directories(pkg, ec);
    write_file(pkg + "/meta.json", kGoodMeta);
    write_fake_elf(pkg + "/libvulkan_freedreno.so");
    auto v = validate_package_dir(pkg, 35);
    CHECK(v.ok);
    auto v_old = validate_package_dir(pkg, 29);
    CHECK(!v_old.ok);  // minApi 30 > device 29
    auto pkgs = list_packages(root, 35);
    CHECK(pkgs.size() == 1);
    CHECK(info_string(pkgs[0]).find("Turnip Test") != std::string::npos);
    CHECK(selected_driver(root) == "system");
    CHECK(set_selected_driver(root, "turnip-test"));
    CHECK(selected_driver(root) == "turnip-test");
    CHECK(!set_selected_driver(root, "no-such-pkg"));
    CHECK(!remove_package(root, "turnip-test"));  // selected: refused
    CHECK(set_selected_driver(root, "system"));
    CHECK(remove_package(root, "turnip-test"));
    CHECK(list_packages(root, 35).empty());
}

void test_crash_loop(const std::string& root) {
    const std::string pkg = root + "/turnip-crash";
    std::error_code ec;
    fs::create_directories(pkg, ec);
    write_file(pkg + "/meta.json", kGoodMeta);
    write_fake_elf(pkg + "/libvulkan_freedreno.so");
    CHECK(set_selected_driver(root, "turnip-crash"));
    CHECK(mark_attempt(root, "turnip-crash"));
    std::string who;
    CHECK(has_attempt(root, &who) && who == "turnip-crash");
    // Same process (the Java side marked this boot before native init): this
    // is NOT a previous crash; nothing is quarantined (device regression).
    CHECK(!check_crash_loop(root).fallback);
    CHECK(has_attempt(root));
    // A marker left by another (dead) process is a crash.
    write_file(root + "/attempt.json", "{\"pkgId\":\"turnip-crash\",\"pid\":\"999999999\"}\n");
    CrashCheck c = check_crash_loop(root);
    CHECK(c.fallback);
    CHECK(c.pkg == "turnip-crash");
    CHECK(!c.reason.empty());
    CHECK(!has_attempt(root));              // marker cleared
    CHECK(selected_driver(root) == "system");  // forced back
    CHECK(fs::is_directory(root + "/turnip-crash.bad", ec));  // quarantined
    CHECK(clear_attempt(root));             // idempotent no-op ok
    CHECK(should_clear_after_frames(300));
    CHECK(!should_clear_after_frames(299));
}

void test_loader_fallback(const std::string& root) {
    using namespace ma::gfx::vkloader;
    reset_for_test();
    // Fake driver dir that does not exist: must fall back to system (or fail
    // clean when no loader present, never crash).
    Config cfg;
    cfg.use_custom = true;
    cfg.driver_dir = root + "/does-not-exist";
    cfg.driver_name = "libnope.so";
    const bool custom_ok = init(cfg);
    // Either the system loader answered (linux-dev has lavapipe) or init
    // failed cleanly; both are acceptable — what must hold is no crash and
    // a coherent status string.
    const std::string st = status_text();
    const std::string src = active_source();
    CHECK(!st.empty());
    CHECK(src == "system" || src == "uninitialized");
    if (custom_ok) {
        CHECK(src == std::string("system"));
        // Pre-init the bootstrap must resolve: with no handle the shim
        // returns null rather than crashing.
        CHECK(initialized());
    }
    reset_for_test();
    // Plain system init path.
    Config sys;
    init(sys);
    CHECK(!std::string(status_text()).empty());
    reset_for_test();
}

}  // namespace

int main() {
    const std::string root = tmp_root();
    test_meta_parse();
    test_zip_slip();
    test_validate_and_select(root + "/vkdrivers");
    test_crash_loop(root + "/vkdrivers2");
    test_loader_fallback(root);
    std::error_code ec;
    fs::remove_all(root, ec);
    return ma::test::finish("vk_driver");
}
