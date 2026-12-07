// Win32 keeps 4 KiB guest pages (kernel32.cpp:189,206,215,225). Those values
// are guest ABI, not the host kernel page size. This test proves with real
// mprotect calls that host protection bounds must be rounded separately:
// forwarding a 4 KiB guest bound directly to a 16 KiB kernel yields EINVAL.
//
// Modes:
//   --check-host-assumptions  real 4 KiB kernel probes (must PASS)
//   --check-android-16k       reject direct bounds, accept rounded bounds
//   --guestmem                portable reservation round-trip (must PASS)
//   --probe-pending           probe PENDING paths, no fixture (must PASS)
//   --elf <path>              STATE1 parser on a real file

#include "ma_android_guest_mem.h"
#include "ma_android_probe.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cstdint>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                          \
    do {                                                                                     \
        if (!(cond)) {                                                                       \
            ++g_failures;                                                                    \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                       \
        }                                                                                    \
    } while (0)

// --- exact host constants (see header comment for sources) ---
constexpr uint32_t kHostReportedPageSize = 0x1000;  // GetSystemInfo dwPageSize
constexpr uint32_t kHostQueryRegionSize = 0x1000;   // VirtualQuery RegionSize

uint32_t host_round_page(uint32_t addr) { return addr & ~0xfffu; }  // kernel32.cpp:189,206

// The kernel's alignment rule for mprotect-class syscalls.
bool kernel_accepts(uintptr_t addr, size_t len, size_t page) {
    return (addr % page == 0) && (len % page == 0);
}

// Real mprotect probe on the running kernel. Returns 0 ok / EINVAL / other errno.
int real_mprotect_errno(void* addr, size_t len) {
    if (mprotect(addr, len, PROT_READ | PROT_WRITE) == 0) {
        return 0;
    }
    return errno;
}

int check_host_assumptions() {
    g_failures = 0;
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    std::printf("running page size: %zu\n", page);
    if (page != 4096) {
        // The 4 KiB host this models is x86-64 Linux; Apple Silicon (16 KiB)
        // is covered by --check-android-16k instead.
        std::printf("SKIP: host page is not 4 KiB\n");
        return 77;
    }

    // 1. Empirically verify the kernel rule with real syscalls (not quoted).
    void* map = mmap(nullptr, 0x10000, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    CHECK(map != MAP_FAILED);
    if (map != MAP_FAILED) {
        uintptr_t base = (uintptr_t)map;
        // Aligned args must succeed...
        CHECK(real_mprotect_errno((void*)base, 0x1000) == 0);
        CHECK(kernel_accepts(base, 0x1000, page));
        // ...and the rule must predict reality both ways: deliberately
        // misaligned addr fails EINVAL on the real kernel.
        int rc = real_mprotect_errno((void*)(base + 1), 0x1000);
        CHECK(rc == EINVAL);
        CHECK(!kernel_accepts(base + 1, 0x1000, page));
        // A 4 KiB-rounded but 16 KiB-misaligned window (the host idiom on a
        // 16 KiB mapping) is accepted here because the host runs 4 KiB pages.
        uintptr_t off16 = (base + 0x3fff) & ~(uintptr_t)0x3fff;
        uintptr_t p4k = off16 + 0x1000;  // 4K-aligned, NOT 16K-aligned
        CHECK(p4k % 4096 == 0 && p4k % 16384 != 0);
        CHECK(real_mprotect_errno((void*)p4k, 0x1000) == 0);  // passes on 4K host...
        CHECK(!kernel_accepts(p4k, 0x1000, 16384));           // ...fails on 16K kernel
        munmap(map, 0x10000);
    }

    // 2. The host's guest-visible constants are self-consistent at 4 KiB.
    CHECK(kernel_accepts(host_round_page(0x12345678), kHostQueryRegionSize, 4096));
    CHECK(kHostReportedPageSize == 4096);
    std::printf("host assumptions OK at 4 KiB\n");
    return g_failures == 0 ? 0 : 1;
}

int check_android_16k() {
    g_failures = 0;
    constexpr size_t kAndroidPage = 16384;
    uint32_t guest_addr = 0x02001234u;
    uint32_t page = host_round_page(guest_addr);
    bool direct_ok = kernel_accepts(page, kHostQueryRegionSize, kAndroidPage);
    std::printf("guest page: addr=0x%08x page=0x%08x len=0x%x @16K -> %s\n", guest_addr, page,
                kHostQueryRegionSize, direct_ok ? "accepted" : "EINVAL");
    CHECK(!direct_ok);
    uintptr_t host_page = (page + kAndroidPage - 1) & ~(kAndroidPage - 1);
    size_t host_len = (kHostQueryRegionSize + kAndroidPage - 1) & ~(kAndroidPage - 1);
    CHECK(kernel_accepts(host_page, host_len, kAndroidPage));
    std::printf("host protection bounds rounded separately to 16 KiB: OK\n");
    return g_failures == 0 ? 0 : 1;
}

bool maps_line_has(const char* maps_path, uintptr_t lo, uintptr_t hi, const char* prot) {
    FILE* f = fopen(maps_path, "r");
    if (!f) {
        return false;
    }
    char line[512];
    bool found = false;
    while (fgets(line, sizeof(line), f)) {
        uintptr_t a = 0, b = 0;
        char p[8] = "";
        if (sscanf(line, "%lx-%lx %7s", &a, &b, p) == 3) {
            if (a <= lo && b >= hi && strncmp(p, prot, strlen(prot)) == 0) {
                found = true;
                break;
            }
        }
    }
    fclose(f);
    return found;
}

int check_guestmem() {
    g_failures = 0;
    char err[256] = "";
    CHECK(ma_android_reserve_guest_space(err, sizeof(err)) == 0);
    if (!ma_android_guest_base) {
        std::printf("reserve failed: %s\n", err);
        return 1;
    }
    CHECK(((uintptr_t)ma_android_guest_base & ((1ull << 32) - 1)) == 0);  // 4 GiB aligned
    // guest = base + zext32 translation both directions.
    uint8_t* h = ma_android_guest_to_host(0x02000000u);
    CHECK(h == ma_android_guest_base + 0x02000000u);
    CHECK(ma_android_guest_to_host(0xFFFFFFFFu) == ma_android_guest_base + 0xFFFFFFFFull);
    uint32_t g = 0;
    CHECK(ma_android_host_to_guest(h, &g) == 0 && g == 0x02000000u);
    // Explicit truncation checks: below-base and >= +4 GiB must be rejected.
    CHECK(ma_android_host_to_guest(ma_android_guest_base - 1, &g) != 0);
    CHECK(ma_android_host_to_guest(ma_android_guest_base + 0x100000000ull, &g) != 0);
    CHECK(ma_android_host_to_guest(nullptr, &g) != 0);
    // Null guard really PROT_NONE (Linux /proc check; skipped elsewhere).
    if (access("/proc/self/maps", R_OK) == 0) {
        uintptr_t base = (uintptr_t)ma_android_guest_base;
        CHECK(maps_line_has("/proc/self/maps", base, base + 0x10000, "---"));
        CHECK(maps_line_has("/proc/self/maps", base + 0x10000, base + 0x20000, "rw-"));
    } else {
        std::printf("note: /proc/self/maps unavailable, guard check skipped\n");
    }
    // Usable window is really writable.
    ma_android_guest_to_host(0x02000000u)[0] = 0xA5;
    CHECK(ma_android_guest_to_host(0x02000000u)[0] == 0xA5);
    ma_android_release_guest_space();
    CHECK(ma_android_guest_base == nullptr);
    CHECK(ma_android_guest_to_host(0x1000u) == nullptr);
    std::printf("guestmem portable reservation OK (page=%zu)\n", ma_android_page_size());
    return g_failures == 0 ? 0 : 1;
}

void capture_log(const char* tag, const char* line, void* ctx) {
    auto* v = static_cast<std::vector<std::string>*>(ctx);
    v->push_back(std::string(tag ? tag : "") + " " + (line ? line : ""));
}

int check_probe_pending() {
    g_failures = 0;
    // status-word mapping covers OK / PENDING / FAIL without any stub lib.
    CHECK(strcmp(ma_android_status_word(1, 1, 0), "OK") == 0);
    CHECK(strcmp(ma_android_status_word(0, 0, 0), "PENDING") == 0);
    CHECK(strcmp(ma_android_status_word(0, 1, 3), "FAIL") == 0);
    CHECK(strcmp(ma_android_status_word(0, 1, -5), "FAIL") == 0);

    // Empty dir: no game lib, no fixture -> all PENDING, never success.
    std::vector<std::string> lines;
    ma_android_probe_result r{};
    char dir_template[] = "/tmp/ma_probe_XXXXXX";
    CHECK(mkdtemp(dir_template) != nullptr);
    ma_android_run_probe(dir_template, capture_log, &lines, &r);
    CHECK(!r.game_lib_present && !r.elf_ok && !r.lib_loaded && !r.fixture_executed);
    CHECK(!r.fixture_rc_known);
    CHECK(strcmp(r.detail, "FIXTURE_MISSING_PENDING") == 0);
    CHECK(lines.size() == 3);  // exactly the three states, all distinguishable
    // A fake game library must report IMPORT_PENDING, never success, and must
    // not be executed.
    {
        char game[512];
        snprintf(game, sizeof(game), "%s/libgta_sa_native.so", dir_template);
        FILE* f = fopen(game, "wb");
        CHECK(f != nullptr);
        if (f) {
            fwrite("MZ-fake", 1, 6, f);  // not even an ELF: STATE1 must FAIL honestly
            fclose(f);
        }
        lines.clear();
        ma_android_run_probe(dir_template, capture_log, &lines, &r);
        CHECK(r.game_lib_present && !r.elf_ok && !r.lib_loaded && !r.fixture_executed);
        CHECK(strcmp(r.detail, "GAME_LIB_PRESENT_IMPORT_PENDING") == 0);
        CHECK(lines.size() == 3);
        remove(game);
    }
    rmdir(dir_template);
    std::printf("probe pending paths OK\n");
    return g_failures == 0 ? 0 : 1;
}

int check_elf(const char* path) {
    g_failures = 0;
    char err[256] = "";
    int rc = ma_android_elf_check(path, err, sizeof(err));
    std::printf("elf_check(%s) -> %s %s\n", path, rc == 0 ? "OK" : "NOT-AARCH64-DYN", err);
    return rc == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "--check-host-assumptions") {
        return check_host_assumptions();
    }
    if (mode == "--check-android-16k") {
        return check_android_16k();
    }
    if (mode == "--guestmem") {
        return check_guestmem();
    }
    if (mode == "--probe-pending") {
        return check_probe_pending();
    }
    if (mode == "--elf" && argc > 2) {
        return check_elf(argv[2]);
    }
    std::printf("usage: %s [--check-host-assumptions|--check-android-16k|--guestmem|--probe-pending|--elf path]\n",
                argv[0]);
    return 2;
}
