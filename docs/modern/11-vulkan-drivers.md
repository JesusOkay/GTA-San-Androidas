# 11 — In-app custom Vulkan drivers via libadrenotools (AUDIT + DESIGN)

Status: audit/design only. No existing file touched. Scratch clones:
`/tmp/opencode/modern/11/libadrenotools` (commit `8fae8ce`, 2024-09-10),
`/tmp/opencode/modern/11/liblinkernsbypass`.
Deliverable: `docs/modern/11-vulkan-drivers.md`. NN=11.

Ponytail-ultra note: this doc pushes back — see verdicts V3/V6. The smallest
complete step is the §5 experiment, not a driver manager, not a Vulkan backend.

## 1. Current state (with evidence)

### 1.1 Our graphics stack today

- `host/src/gfx/renderer_gles.cpp:29-30` includes EGL/GLES; `GlesRenderer`
  ctor does `eglGetDisplay(EGL_DEFAULT_DISPLAY)` + `eglInitialize` + ES 3.2
  context (`renderer_gles.cpp:366-378`) — VERIFIED-IN-CODE.
- `Renderer::create_platform` returns `GlesRenderer` on Android
  (`renderer_gles.cpp:2047-2049`); called from `d3d9.cpp:2935` — VERIFIED-IN-CODE.
- The EGL/GLES symbols resolve to **bundled system ANGLE**: `host/CMakeLists.txt:131-142`
  links `libEGL_angle.so`/`libGLESv2_angle.so` when `MA_ANDROID_ANGLE_DIR` is set;
  `android/build-apk.sh:142-150` + `tools/android/build-game-apk.sh:42-58` bundle them
  from the device's own `/system/lib64` — VERIFIED-IN-CODE. User confirmed zero
  glitches on ANGLE (BRIEF). There is **no native Vulkan backend** in the tree.
- No Vulkan loader usage anywhere in host/ or the app today (grep: only
  `MA_ANDROID_ANGLE_DIR`/ANGLE hits; no `vk*`/`libvulkan` references) — VERIFIED-IN-CODE.
- Init order: `GameActivity.startGame` → `nativeRun` (`GameActivity.java:279-285`,
  game thread `sa-game`) → `ma_host_android_run` (`android_entry.cpp:65`) →
  `ma_host_main` → D3D9 → `create_platform`. EGL init happens lazily inside
  `GlesRenderer`; nothing loads Vulkan before `nativeRun` — VERIFIED-IN-CODE.
- Manifest: `minSdk=30 targetSdk=34`, `extractNativeLibs="true"`, zero permissions
  (`AndroidManifest.xml:6-12`) — VERIFIED-IN-CODE.
- No settings/driver UI exists: `GameActivity` auto-starts; `MainActivity.java`
  is probe-only — VERIFIED-IN-CODE.

### 1.2 How adrenotools actually works (source-read, not docs-lore)

- License: **BSD-2-Clause** (`libadrenotools/LICENSE`; `SPDX` headers in every
  source file). Redistribution requires keeping the copyright notice — put it in
  the APK's `assets/` notices file. `liblinkernsbypass` likewise BSD-2-Clause
  (`android_linker_ns.h:1-2`). Turnip/Mesa binaries are MIT (upstream fact —
  INFERRED for any specific community build; verify per release, §4 T2).
- Entry point `adrenotools_open_libvulkan(...)` (`include/adrenotools/driver.h:13-31`,
  `src/driver.cpp:19-94`) does, in order — VERIFIED-IN-CODE:
  1. Gate: `linkernsbypass_load_status()` must be true; that is false on **API < 28**
     (`liblinkernsbypass/android_linker_ns.cpp:129-133`). Our minSdk=30 clears it.
  2. On API ≥ 29 `tmpLibDir` is forced to `nullptr` → **memfd**, no writable-dir
     staging needed (`driver.cpp:25-26`). V2244 (API 35) takes the memfd path.
  3. Creates an **isolated linker namespace** (`android_create_namespace(...)`,
     `driver.cpp:59`), links it to default for `libandroid` etc.
  4. Preloads `libhook_impl.so`, passes params via `init_hook_param`.
  5. Loads `libmain_hook.so` (`-z global` → lands on that namespace's LD_PRELOAD
     list) and then a **unique SONAME-patched copy** of `/system/lib64/libvulkan.so`
     (`linkernsbypass_namespace_dlopen_unique`, memfd-backed).
  6. Returns a handle to **that private libvulkan instance**. Only Vulkan created
     through this handle sees the hooks.
- The interception itself (`src/hook/hook_impl.cpp:38-140`, `main_hook.c:3-9`) —
  VERIFIED-IN-CODE: inside the hook namespace, `android_dlopen_ext("vulkan.*")`
  and `android_load_sphal_library(...)` are overridden. With
  `ADRENOTOOLS_DRIVER_CUSTOM`, the driver's own `dlopen` of the ICD is redirected
  to `customDriverDir/customDriverName`. With no flag, the system ICD loads
  normally. Known limitation, stated in code: *"If there is already an instance
  of a Vulkan driver loaded hooks won't be applied"* (`hook_impl.cpp:125-126`).
- Constraints from the header contract (`driver.h:14-31`) — VERIFIED-IN-CODE:
  `hookLibDir` MUST equal `getApplicationInfo().nativeLibraryDir` (needs the
  legacy packaging layout — we have `extractNativeLibs="true"`, satisfies it);
  `customDriverDir` MUST be app-private, **never sdcard/storage**.
- Deliberately OUT of scope for us: `FILE_REDIRECT`, `GPU_MAPPING_IMPORT`,
  `adrenotools_set_turbo` — emulator/import-table features we don't need.
  Use `featureFlags = ADRENOTOOLS_DRIVER_CUSTOM` only.
- ADPKG package format (`tools/ADPKG.md:1-96`) — VERIFIED-IN-CODE: `meta.json`
  (`schemaVersion:1`, `name`, `author`, `packageVersion`, `vendor ∈ {Qualcomm,
  Mesa}`, `driverVersion ~ ^[0-9]+\.[0-9]+\.[0-9]+`, `minApi`, `libraryName`)
  + main driver `.so` + (Qualcomm only) renamed-support libs + mapper shims.
  Turnip packages are typically just `meta.json + libvulkan_freedreno.so`
  (self-contained; no shims needed) — INFERRED from format + community usage.
- Trusted-build sources (INFERRED from ecosystem, not built/tested here):
  `K11MCH1/AdrenoToolsDrivers` ("for Skyline, Strato, Vita3K, Yuzu Android…",
  5.2k stars, serves Turnip + Qualcomm zips), `WinNative-Emu/Drivers` (Winlator
  team, builds Mesa main + `patches/`). Both are *unofficial community builds*:
  pin exact release + sha256, never auto-update.

### 1.3 The ANGLE side (why the hook can't reach it)

- Fetched ANGLE `DisplayVk.cpp` (chromium/8127) — VERIFIED-IN-CODE (upstream):
  `ChooseICDFromAttribs` returns `ICD::Default` unconditionally on
  `ANGLE_PLATFORM_ANDROID` ("Mock ICD does not currently run on Android").
  There is **no EGL-attrib ICD selector on Android**. The remaining knobs
  (`EGL_PLATFORM_ANGLE_DEVICE_ID_*`, `vulkanDeviceUUID/DriverUUID`,
  `EGL_PLATFORM_ANGLE_VULKAN_DRIVER_ID_ANGLE`) only pick **among devices the
  system loader already enumerated** — they cannot make an invisible Turnip visible.
- ANGLE (like the `volk.c` in its own tree) acquires Vulkan by `dlopen("libvulkan.so")`
  by name in its own (classloader) namespace → the **system** loader instance with
  the **system** ICD enumeration. Our adrenotools handle lives in a separate
  isolated namespace (`driver.cpp:59-93`); nothing in the public API re-targets
  another namespace's loads — VERIFIED-IN-CODE for our half, INFERRED (standard
  bionic namespace isolation) for ANGLE's half.
- Independent corroboration from a shipped app: PPSSPP documents *"these drivers
  only apply to the Vulkan backend, not OpenGL. OpenGL always uses the
  pre-installed proprietary driver"*
  (`ppsspp.org/docs/reference/custom-drivers`, VERIFIED via fetch). PPSSPP is the
  closest analog to us (GLES + Vulkan backends, in-app ADPKG driver manager since
  1.17, same K11MCH1 zips). No shipped app is known to route Turnip *through*
  ANGLE — INFERRED from ecosystem survey (§5 falsifies or confirms).
- Android's own Vulkan loader (AOSP, `/system/lib64/libvulkan.so`) enumerates
  drivers via hw modules through sphal — it is not the Khronos desktop loader and
  honors no in-app ICD override path usable without root — INFERRED; the §5
  experiment tests `VK_ICD_FILENAMES` empirically rather than asserting.

### 1.4 GPU coverage

- V2244 = Adreno 619 (a6xx). Turnip is documented as *"a Vulkan 1.3 driver for
  Adreno 6xx"* (`docs.mesa3d.org/drivers/freedreno.html`; chip list in Mesa
  `src/freedreno/common/freedreno_devices.py` — check at build time). a619 is a
  mature a6xx target — INFERRED (secondary sources), pending §5.
- Adreno 740 (a7xx, Fold5 — no hardware here): initial Turnip a730/a740 support
  landed upstream (phoronix archive); community builds ship a7xx-capable Turnip
  today (K11MCH1 releases note a7xx; `nihui/mesa-turnip-android-driver` claims
  6xx/7xx/8xx). Treat as **viable after validation, pending Fold5 hardware** —
  INFERRED, must not be claimed working.

## 2. Feasibility verdicts

| # | Requested feature | Verdict |
|---|---|---|
| V1 | Load a custom Vulkan driver in-app, rootless, via libadrenotools | **Viable now.** Mechanism source-verified (§1.2); API 35 + memfd + `extractNativeLibs=true` satisfy every stated constraint. |
| V2 | Use that driver when Vulkan is loaded **indirectly by ANGLE** (current backend) | **Not viable via the public adrenotools API.** Private-namespace handle (§1.2.6) vs ANGLE's system-loader instance (§1.3); no Android ICD selector in ANGLE; PPSSPP scopes the same feature to its Vulkan backend. Only outs are a private adrenotools fork (namespace injection — fragile, unsupported) or ANGLE upstream support. Spike in §5 exists to falsify this, not to ship it. |
| V3 | …vs only for a **native Vulkan backend** | **Viable, but we have no Vulkan backend and must not build one on speculation.** Standard pattern (Yuzu/Skyline/Winlator/PPSSPP-Vulkan: `vkCreateInstance` from the hooked handle). Gate on §5 + perf data showing ANGLE/system-driver is actually the bottleneck (today: CPU-bound per BRIEF, ~83% game thread). |
| V4 | Mesa Turnip on Adreno 619 (V2244) | **Viable after validation.** Mature a6xx target; pick one pinned community build (K11MCH1 or WinNative-Emu), verify `meta.json` + ELF + hash on device (§5). |
| V5 | Mesa Turnip on Adreno 740 (Fold5) | **Viable after prerequisite (hardware).** a7xx supported upstream; nothing may be claimed until tested on the Fold5. |
| V6 | Driver package format / validation / isolation / crash-loop guard / Java+menu side | **Viable now, small.** ADPKG schema is 30 lines; validation reuses the repo's existing ELF-check pattern (`runtime/android`, `build-apk.sh` §3); isolation = `files/vkdrivers/<pkg>/` (never sdcard, never global); crash-loop guard = marker file + quarantine; menu = new files only (no menu exists today). |

Pushback (ultra): with zero glitches on ANGLE+system driver and a CPU-bound
profile, Turnip currently buys an *unproven* perf gain for a *proven* maintenance
and crash-loop cost. Do §5, then decide. Do not start T3–T6 before the gate.

## 3. Proposed architecture (adapted to this codebase)

```
GameActivity (new: DriverNotice UI only, no game-path edits)
  │  intent extra MA_VKDRIVER=<pkgId>|system   (A/B without rebuild, same pattern as MA_GLITCH_*)
  ▼
nativeDriverInit(pkgId)  [NEW JNI, android_jni.cpp +1 function, or first lines of nativeRun]
  │  must run BEFORE first eglInitialize (hook_impl.cpp:125 TODO) → call before
  │  Renderer::create_platform; game thread is fine (process-wide dlopen state)
  ▼
host/src/platform/vkdriver.{h,cpp}  [NEW, owns everything below]
  ├─ files/vkdrivers/<pkgId>/{meta.json, libvulkan_*.so}   (app-private; Java extracts or user picks zip)
  ├─ validate(pkg): meta.json schema → minApi≤35 → ELFCLASS64/EM_AARCH64/SONAME==libraryName
  │                 → SONAME-dep closure present → sha256 pin → 16K LOAD-alignment note
  ├─ marker files/vkdriver_attempt.json {pkgId, n} BEFORE adrenotools_open_libvulkan(CUSTOM,…)
  ├─ handle = adrenotools_open_libvulkan(RTLD_NOW, CUSTOM, nullptr, nativeLibDir, pkgDir, soname, …)
  │           hookLibDir MUST == nativeLibraryDir (driver.h contract); hook .so bundled in APK lib/
  ├─ vkGetInstanceProcAddr = dlsym(handle, "vkGetInstanceProcAddr") → vkEnumeratePhysicalDevices
  │   → log MA_VKDRIVER driverName/driverID/apiVersion (proves which driver answered)
  └─ after N good presents (e.g. 300 frames): delete marker. Marker present at next
      start → quarantine pkg (rename to <pkg>.bad), force system, log MA_VKDRIVER status=fallback.
```

Key non-decisions (ponytail): no `useLegacyPackaging` migration needed
(`extractNativeLibs="true"` already satisfies the hook-lib layout); no new
permissions; no FILE_REDIRECT/GSL/turbo flags; no ANGLE EGL-attrib changes
(they cannot help, §1.3); no Zink detour.

Threading/init-order rule (load-bearing): the init call must precede ANY
Vulkan load in the process. Today that means "before `create_platform`";
if any future code (or a library) touches Vulkan earlier, the hooks silently
don't apply — log `MA_VKDRIVER status=hooked devices=N` at init and treat
`devices=0`/wrong-driver as fallback, never fatal.

## 4. Ordered implementation tasks (two agents never share files)

Gate: T0 first. T1–T2 may proceed in parallel after T0-go; T3 needs T2's paths;
T4 (packaging) last. No task edits another task's files.

- [ ] **T0 — SPIKE: is Turnip-under-ANGLE even possible? (gate)** Owner: NEW dir
  `android/vkspike/` + NEW `tools/android/vkspike-apk.sh` only (nothing existing).
  Build a minimal APK with adrenotools hook libs that: (a) extracts a pinned
  Turnip ADPKG to `files/vkdrivers/test/`; (b) calls `adrenotools_open_libvulkan`
  + enumerates devices via the returned handle; (c) inits ANGLE EGL (same
  `MA_ANDROID_ANGLE_DIR` libs) and logs `GL_RENDERER` + which driver answers;
  (d) retries with `VK_ICD_FILENAMES` pointed at the package. Success = answers
  §5 Q1–Q4. Accept: logcat transcript on V2244. Risk: none (throwaway APK).
  Size S. **If (c)/(d) still show the Qualcomm driver → V2 confirmed; stop.**
- [ ] **T1 — Vendor adrenotools.** Owner (new only): `third_party/adrenotools/`
  (pinned commit + `LICENSE` copy + `assets/NOTICES` entry), `host/cmake/…` or
  `tools/android/build-…sh` build glue. Build with NDK: static `libadrenotools`
  for `ma_host` + 4 hook `.so` (`libhook_impl`, `libmain_hook`,
  `libfile_redirect_hook`, `libgsl_alloc_hook`) into APK `lib/arm64-v8a`.
  Deps: none. Accept: `llvm-readelf -d` shows hook libs present; `ctest` host
  build unaffected; Linux `linux-dev` preset untouched. Risk: NDK API-30 build
  of the mprotect/`__loader_dlopen` trick — mitigated by T0 on-device proof. Size S.
- [ ] **T2 — Package manager + validation + crash-loop guard.** Owner (new only):
  `host/src/platform/vkdriver.{h,cpp}`, `host/tests/test_vkdriver.cpp` (ctest).
  Implements §3 `validate()` (reuse ELF-parse approach from
  `runtime/android/tests/test_android_assumptions.cpp`), marker/quarantine, `[VKDRIVER]`
  log lines. Deps: T1 headers. Accept: `ctest` covers corrupt-meta/wrong-arch/
  SONAME-mismatch/hash-mismatch/marker-fallback cases; no test weakened. Risk:
  low (pure logic, host-side unit tests). Size S–M.
- [ ] **T3 — Java/driver-menu side.** Owner (existing-adjacent, additive):
  `android/app/.../DriverManager.java` (NEW), `GameActivity.java` (+init call +
  intent-extra passthrough, tiny), `AndroidManifest.xml` (+activity entry only).
  No game-path logic. Driver zips installed from Downloads (PPSSPP pattern) or
  pre-seeded under `assets/`; selection persisted in `files/vkdriver_selected`.
  Deps: T2 paths. Accept: select system/broken pkg → boots on system driver with
  `MA_VKDRIVER status=fallback`; menu lists `meta.json` name/version. Risk:
  activity-recreation double-init — guard with `sGameThread`-style once-flag.
  Size S.
- [ ] **T4 — Packaging + docs.** Owner: `android/build-apk.sh`,
  `tools/android/build-game-apk.sh` (+hook-lib bundling next to the ANGLE block),
  `docs/android.md` (+short section). Deps: T1–T3. Accept: clean `BUILD_OK`,
  `unzip -l` shows hook libs, license notice present. Risk: keystore/APK churn —
  reuse existing flow. Size S.
- [ ] **T5 — (ONLY if T0 shows a path AND perf data demands it) native Vulkan
  backend** `host/src/gfx/renderer_vk.cpp` behind `Renderer::create_platform`.
  Explicitly out of this plan's scope; needs its own NN brief. Mentioned so nobody
  starts it by accident.

## 5. Measurements the orchestrator must take (never adb from agents)

Device: V2244 only. Never claim Fold5 results.

```
adb shell getprop ro.product.model; getprop ro.build.version.sdk; getprop ro.board.platform
adb shell getprop ro.hardware.vulkan; adb shell ls /vendor/lib64/hw/ | grep -i vulkan
adb shell "ls -l /system/lib64/libvulkan.so /system/lib64/libEGL_angle.so /system/lib64/libGLESv2_angle.so"
adb logcat -c; <run T0 spike>; adb logcat -d -s MacAndreas:V hook_impl:V | grep -E 'MA_VKDRIVER|hook_android|GL_RENDERER'
```

Decide on this transcript (pass = exact log lines, not "looks faster"):

- Q1 (SELinux/memfd gate): T0 (a) enumerates ≥1 physical device through the
  hooked handle on API 35 with no `avc: denied` in `adb logcat -b events`?
  If no → stop, report driver.cpp/memfd assumption broken.
- Q2 (which driver answers): does `VK_DRIVER_ID_QUALCOMM_PROPRIETARY` vs
  `VK_DRIVER_ID_MESA_TURNIP` (+`driverName`) in `MA_VKDRIVER` show Turnip?
  If no → package/GPU mismatch (try the other pinned build once, then stop).
- Q3 (the ANGLE question): after (a) succeeds, does ANGLE's `GL_RENDERER` /
  driver pick-up change vs the no-driver run? Expected: **unchanged**
  (confirms V2). Any change → capture full transcript, halt plan, re-audit.
- Q4 (`VK_ICD_FILENAMES` at app-private path): any effect on ANGLE's choice?
  Expected: none. Record either way.
- Q5 (baseline for the perf gate): with system driver under ANGLE, 3×
  `MA_GLITCH_PROBE`-off runs of the fixed scene (reuse `/tmp/opencode/perf/ab.sh`
  B0 rows) → fps p50. Only if a future native backend exists may Turnip claim a
  delta against this.

## 6. Verdict (5 lines)

- adrenotools in-app custom drivers are source-verified viable on API 35 via memfd + app-private dirs; do T0→T2→T3→T4.
- Turnip-under-ANGLE is not viable via the public API (private hook namespace; ANGLE/Android has no ICD selector) — T0 exists to prove this on hardware.
- Turnip on Adreno 619 is validation-pending (pin K11MCH1/WinNative build + hash); on Adreno 740 nothing may be claimed before Fold5 hardware.
- No Vulkan backend, no ANGLE changes, no extra flags: CUSTOM-only, and only if T0 + CPU-bottleneck perf data justify it.
- Skipped: Qualcomm-blob packages (proprietary redistribution), FILE_REDIRECT/GSL/turbo, Zink, auto-updates — none needed for the question asked.
