// Portable 4 GiB guest reservation. See include/ma_android_guest_mem.h.
//
// Deliberate differences from host/src/guest_memory.cpp:
//   * No MAP_NORESERVE (Linux-only; harmless where defined, absent on some
//     libcs, and irrelevant to correctness).
//   * All PROT_NONE/mprotect bounds are rounded to ma_android_page_size()
//     (16 KiB on recent Android devices, 4 KiB on macOS/Linux hosts).
//   * host->guest translation range-checks before narrowing (no silent
//     truncation of a 64-bit offset into 32 bits).

#include "ma_android_guest_mem.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <stdint.h>

#ifdef __ANDROID__
#include <android/api-level.h>
#endif

uint8_t* ma_android_guest_base = NULL;

static uint8_t* g_raw_mapping = NULL;
static size_t g_raw_len = 0;

static size_t round_up(size_t v, size_t gran) { return (v + gran - 1) & ~(gran - 1); }

size_t ma_android_page_size(void) {
    long p = sysconf(_SC_PAGESIZE);
    return p > 0 ? (size_t)p : 4096u;
}

int ma_android_reserve_guest_space(char* err, size_t err_len) {
    if (ma_android_guest_base) {
        return 0;
    }
    const uint64_t kSpan = 1ull << 32;
    const uint64_t kAlign = 1ull << 32;
    const uint32_t kNullGuardEnd = 0x00010000u;
    const uint32_t kTopGuardStart = 0xFFFF0000u;
    const size_t page = ma_android_page_size();
    if ((page & (page - 1)) != 0) {
        if (err && err_len) {
            snprintf(err, err_len, "page size %zu is not a power of two", page);
        }
        return -1;
    }

    const size_t raw_len = (size_t)(kSpan + kAlign);
    void* raw = mmap(NULL, raw_len, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (raw == MAP_FAILED) {
        if (err && err_len) {
            snprintf(err, err_len, "mmap 8GiB PROT_NONE failed: %s", strerror(errno));
        }
        return -1;
    }
    uintptr_t aligned = ((uintptr_t)raw + kAlign - 1) & ~(uintptr_t)(kAlign - 1);

    // Usable window, rounded out to the runtime page size so the mprotect()
    // arguments are valid on 4 KiB and 16 KiB kernels alike.
    uintptr_t use_start = aligned + round_up(kNullGuardEnd, page);
    uintptr_t use_end = aligned + (kTopGuardStart & ~((uint64_t)page - 1));
    if (use_end <= use_start) {
        if (err && err_len) {
            snprintf(err, err_len, "page size %zu leaves no usable window", page);
        }
        munmap(raw, raw_len);
        return -1;
    }
    if (mprotect((void*)use_start, use_end - use_start, PROT_READ | PROT_WRITE) != 0) {
        if (err && err_len) {
            snprintf(err, err_len, "mprotect usable window failed: %s", strerror(errno));
        }
        munmap(raw, raw_len);
        return -1;
    }
    // Keep the whole 64 KiB null guard PROT_NONE (it already is), plus the
    // top 64 KiB guard. Nothing else to do: the initial mapping was PROT_NONE.
    g_raw_mapping = (uint8_t*)raw;
    g_raw_len = raw_len;
    ma_android_guest_base = (uint8_t*)aligned;
    return 0;
}

void ma_android_release_guest_space(void) {
    if (g_raw_mapping) {
        munmap(g_raw_mapping, g_raw_len);
        g_raw_mapping = NULL;
        g_raw_len = 0;
    }
    ma_android_guest_base = NULL;
}

int ma_android_host_to_guest(const void* p, uint32_t* out) {
    if (!ma_android_guest_base || !out) {
        return -1;
    }
    uintptr_t base = (uintptr_t)ma_android_guest_base;
    uintptr_t addr = (uintptr_t)p;
    if (addr < base) {
        return -1;
    }
    uint64_t off = (uint64_t)(addr - base);  // 64-bit offset, checked first
    if (off > 0xFFFFFFFFull) {
        return -1;  // would truncate: reject instead of aliasing
    }
    *out = (uint32_t)off;
    return 0;
}
