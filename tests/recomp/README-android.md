# Android fixture: contract and verification

Synthetic, redistributable PE32 x86 fixture for the static AArch64 Android
port. It carries **no game data** and never touches `sa-verify`: the game
verifier keeps requiring the supported `gta_sa.exe`, while `sa-recomp lift`
accepts this fixture only with the explicit `--fixture-exe` flag (bounded to
the lift path via `GuestImage::load(..., require_supported=false)`).

## Guest behaviour

`tools/recomp/make_android_fixture.py` assembles `ma_android_fixture.exe`
(image base `0x00400000`, one `.text` + one `.idata`, import
`ma_fixture.dll!ma_fixture_host_import`) plus its own analysis directory
(`functions.json`, `jumptables.json`, `meta.json` with the matching sha256,
empty `extra_roots.txt`). The single guest function at `0x00401000`:

```asm
push ebp
mov  ebp, esp
push 7
call dword ptr [0x00402030]   ; IAT slot of ma_fixture_host_import
add  esp, 4
pop  ebp
ret
```

It goes through the **real** `lift/compile/link` path
(`sa-recomp build --fixture-exe --target android-aarch64 ...`), so the
library contains genuinely lifted traces, not hand-written IR.

## Contract

| Symbol | Side | Signature | Value |
|---|---|---|---|
| `ma_fixture_run` | guest (exported by `libgta_sa_native.so`) | `uint32_t ma_fixture_run(void)` | runs the recompiled trace, returns guest `eax` |
| `ma_fixture_host_import` | native host side | `uint32_t ma_fixture_host_import(uint32_t)` | returns `value * 6`; the host counts calls |
| `ma_android_fixture_check` | host test (`android_fixture_host.cpp`) | `int ma_android_fixture_check(const char *library_path)` | `0` iff all checks pass |

Pass criteria for `ma_android_fixture_check`:

1. `dlopen(library_path, RTLD_NOW)` succeeds.
2. `dlsym("ma_fixture_run")` succeeds.
3. `ma_fixture_run()` returns **42** (guest pushed 7, import returned 7*6).
4. The import was called **exactly once**, with argument **7**.

Non-zero exit codes: 2 = dlopen, 3 = dlsym, 4 = wrong result,
5 = wrong call count, 6 = wrong argument.

Guest glue (`tests/recomp/fixture_wrapper.cpp`, linked into the fixture
library only via `sa-recomp link --extra-obj`):

- defines `ma_guest_base` over a 5 MiB static array covering the IAT slot
  (`0x00402030`) and the guest stack (`0x00300000` down);
- installs the `0xF0000000` sentinel into the IAT slot before the run;
- implements `__remill_function_call` to route that sentinel to the host
  import, plus traps for unused `__remill_*` paths (firing one fails rather
  than returning fake success);
- exports `ma_fixture_run`, which zeroes an `X86State` (asserted 3504 bytes,
  same defines as `host/src/guest_cpu.hpp`), runs `sub_00401000`, and returns
  `eax`.

For the installable fixture, `build_android_fixture.sh` also cross-compiles
`android_fixture_host.cpp` and links it into the same `.so`. Thus the APK needs
no global-symbol trick: it contains the lifted guest, the native import and the
checker. `ma_android_fixture_check(path)` still exercises a real `dlopen` and
`dlsym` before checking the return and import count.

## Android target details

- Triple `aarch64-unknown-linux-android<API>`, generic CPU (no Apple/Mach-O assumptions;
  `guest_intrinsics.c` is shared, `runtime/recomp/CMakeLists.txt` selects the
  NDK sysroot + API level for the `.bc` build).
- Minimum API level: **21** — the lowest with the AArch64 ABI (NDK docs).
  Override with `sa-recomp ... --android-api N` / `-DMA_ANDROID_API=N`.
- NDK paths are taken from `--android-sysroot` / `--android-clang`,
  else `ANDROID_NDK_SYSROOT` / `ANDROID_NDK_ROOT` (prebuilt
  `toolchains/llvm/prebuilt/<host>`), else plain `clang` in `PATH`.
- Output library name for this target: `libgta_sa_native.so`
  (macOS default `libgta_sa_native.dylib` is unchanged).

## Verification without a device

`qemu-aarch64` runs **static** Android binaries, but static `libdl.a` is a
stub, so the dlopen checker cannot run under qemu. Two separate evidences:

1. **ELF generated**: `readelf -h libgta_sa_native.so` shows
   `Machine: AArch64`, plus `readelf -d` SONAME. No execution claimed.
   (`tools/recomp/check_android_fixture.py` automates the header checks.)
2. **Recompiled function executed**: `tests/recomp/android_fixture_static_run.cpp`
   links the **same** recompiled objects (shards + intrinsics + wrapper)
   statically (`-static`, no dlopen) and calls `ma_fixture_run()` directly
   under `qemu-aarch64`. Exit 0 means result 42 + exactly one import call.
   This is not a substitute for the dynamic APK check, which still needs a
   device (or the Android linker) via `ma_android_fixture_check`.

3. **Loaded and executed by the real bionic linker**:
   `tools/recomp/run_android_bionic_qemu.sh` (step 8 of the fixture script)
   extracts `linker64`, `libc`, `libdl` and `libm` from the AOSP
   `system-images;android-34;default;arm64-v8a` image and runs
   `tests/recomp/android_bionic_dlopen_runner.c` (a PIE with interpreter
   `/system/bin/linker64`) under `qemu-aarch64 -L`. It prints
   `STATE2_LOADED` / `STATE3_EXECUTED` like the APK. This check caught the
   missing C++ runtime (`__cxa_guard_acquire`) that the static runner could not
   see. `sa-recomp link` now uses `clang++ -static-libstdc++` for Android, and
   step 6 rejects any unversioned undefined dynamic symbol.

The game itself links differently: lifted shards only, plus
`--host-lib libma_host.so`, so bionic binds `ma_guest_base` and `__remill_*` to
the host. `tools/android/check-host-bionic.sh` covers that path, including a
negative control without `--host-lib`.

## Full flow from a clean Linux x86_64 checkout

```sh
LLVM_MAJOR=23 LLVM_PREFIX=/usr ./tools/recomp/setup-remill.sh
export MACANDREAS_REMILL_PREFIX="$PWD/.cache/remill"
export ANDROID_NDK_ROOT="$HOME/Android/Sdk/ndk/29.0.14206865"
export ANDROID_NDK_SYSROOT="$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/sysroot"
cmake --preset linux-dev -DMACANDREAS_REMILL_PREFIX="$PWD/.cache/remill"
cmake --build --preset linux-dev
./tools/recomp/build_android_fixture.sh --work "$PWD/build/android-fixture" --jobs 8 --api 21
export MA_ANDROID_FIXTURE_LIB="$PWD/build/android-fixture/out/libgta_sa_native.so"
./android/build-apk.sh
```

The fixture script runs the real lift/compile/link pipeline, checks the ELF
with `llvm-readelf`, and executes the same lifted objects under qemu. The APK
script checks signatures/ELF contents and packages that library as
`libma_android_fixture.so`. On an ARM64 device, install and start the APK as in
`android/README.md`; only logcat can establish dynamic `dlopen` and execution
on Android. No device execution is claimed without that evidence.
