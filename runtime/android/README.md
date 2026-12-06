# runtime/android — portable guest memory + Android probe

Scope (worktree split): this directory and `android/` are this agent's area.
It never implements `ma_android_fixture_check` (see `include/ma_android_fixture.h`):
that contract is provided by the coordinator from
`tests/recomp/android_fixture_host.cpp` and is resolved at runtime with `dlsym()`.

## Files

| File | Role |
|---|---|
| `include/ma_android_fixture.h` | Contract prototype only. No implementation, no stub. |
| `include/ma_android_guest_mem.h` | Portable 4 GiB reservation API (C). |
| `src/guest_mem_portable.cpp` | Implementation: no `MAP_NORESERVE`, page-size-rounded bounds, explicit truncation checks. |
| `include/ma_android_probe.h` | Three-state probe API (portable, log-callback based). |
| `src/ma_android_probe.cpp` | ELF check + locate + `dlopen` + contract call. Game lib → `IMPORT_PENDING`, never success. |
| `src/ma_android_jni.cpp` | `__ANDROID__`-only JNI bridge (`libma_android_runtime.so`). |
| `CMakeLists.txt` | Standalone build (host tests, or NDK shared lib with `-z max-page-size=16384`). |
| `tests/test_android_assumptions.cpp` | Guest/host page separation + guestmem + probe + ELF checks. |

## Guest pages versus host pages

`host/src/win32/kernel32.cpp` reports `dwPageSize = 0x1000` and rounds guest
addresses with `addr & ~0xfffu`. Those are Windows guest ABI values and must not
be replaced by the Android host page size. The boundary that needs care is a
real `mprotect`: a 4 KiB guest address/length passed unchanged to a 16 KiB
kernel would produce `EINVAL`. The test verifies real `mprotect` alignment on
the running kernel, rejects that direct 16 KiB mapping mathematically, and
accepts separately rounded host bounds. The portable reservation uses
`ma_android_page_size()` for real protections while retaining 4 KiB guest
pages. No 16 KiB physical device was available, so this is not claimed as an
on-device failure measurement.

`MAP_NORESERVE` and the 4 GiB-aligned reservation were also exercised under
`qemu-aarch64` with an Android static binary and passed. The portable code
omits `MAP_NORESERVE` because it is only a hint, not because it was shown to
fail.
