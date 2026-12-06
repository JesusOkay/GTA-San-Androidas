#pragma once

// Portable (macOS/Linux/Android) 32-bit guest address-space reservation.
//
// Mirrors the layout in host/src/guest_memory.hpp but without any macOS-only
// assumptions:
//   * never uses MAP_NORESERVE (Linux-only hint; meaningless for correctness),
//   * every mmap()/mprotect() bound is rounded to the *runtime* page size
//     (Android devices may run 16 KiB pages; macOS/Linux hosts use 4 KiB),
//   * pointer<->address translation validates the range explicitly so a
//     truncation can never silently alias memory.
//
// Guest layout (identical to the host):
//   [0x00000000, 0x00010000)  null guard, PROT_NONE
//   [0x00010000, 0xFFFF0000)  usable, PROT_READ|PROT_WRITE
//   [0xFFFF0000, 0x100000000) top guard, PROT_NONE
// Base is 4 GiB-aligned so host = guest_base + zext32(guest_addr).

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern uint8_t* ma_android_guest_base;

// Reserve the 4 GiB guest span. Returns 0 on success.
// On failure returns -1 and writes a message into err (truncated to err_len).
int ma_android_reserve_guest_space(char* err, size_t err_len);

// Release a reservation made by ma_android_reserve_guest_space().
void ma_android_release_guest_space(void);

// Runtime OS page size in bytes (sysconf(_SC_PAGESIZE)).
size_t ma_android_page_size(void);

// guest -> host. Returns NULL when not reserved. Cannot truncate:
// the input is 32 bits and the addition is done in 64 bits.
static inline uint8_t* ma_android_guest_to_host(uint32_t guest_addr) {
    if (!ma_android_guest_base) {
        return NULL;
    }
    return ma_android_guest_base + (uint64_t)guest_addr;
}

// host -> guest. Returns 0 and stores the address in *out when p lies inside
// the reserved span; returns -1 otherwise (explicit truncation check:
// the 64-bit offset is range-checked BEFORE narrowing to 32 bits).
int ma_android_host_to_guest(const void* p, uint32_t* out);

#ifdef __cplusplus
}
#endif
