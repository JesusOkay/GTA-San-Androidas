# adrenotools vendor note (MacAndreas task DRV)

Pinned: see `PIN` (`libadrenotools@8fae8ce`, `liblinkernsbypass@aa39758`).
Upstream: https://github.com/bylaws/libadrenotools (BSD-2-Clause).
License copies: `LICENSE` (adrenotools), `lib/linkernsbypass/LICENSE.linkernsbypass`.

Scope: CUSTOM-driver loading only (`ADRENOTOOLS_DRIVER_CUSTOM`). No
FILE_REDIRECT / GPU_MAPPING_IMPORT / turbo. The native Vulkan backend
(`host/src/gfx/vk`) calls `adrenotools_open_libvulkan` through the
`vk_loader` shim; when adrenotools is absent the shim falls back to the
system `libvulkan.so`.

Hook libs for the APK (`libhook_impl.so`, `libmain_hook.so`,
`libfile_redirect_hook.so`, `libgsl_alloc_hook.so`): build with
`build-hooks.sh` (needs the Android NDK) and package with the 3 lines
reported for `android/build-apk.sh` (DRV report §packaging). `hookLibDir`
must equal the app's `nativeLibraryDir`; `customDriverDir` must be
app-private (`files/vkdrivers/<pkg>/`), never sdcard.
