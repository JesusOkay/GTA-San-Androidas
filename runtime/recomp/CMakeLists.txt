set(MA_GUEST_INTRINSICS_BC "${CMAKE_CURRENT_BINARY_DIR}/guest_intrinsics.bc")

# Recompiler target: "macos" (default, preserves historical behaviour) or
# "android-aarch64" (AArch64 ELF linked with Clang/LLD against an NDK sysroot).
set(MA_RECOMP_TARGET "macos" CACHE STRING "Recompiler target: macos or android-aarch64")
set(MA_ANDROID_API "21" CACHE STRING "Android API level for the android-aarch64 target")
set(MA_ANDROID_SYSROOT "" CACHE PATH "Android NDK sysroot for the android-aarch64 target")

if(MA_RECOMP_TARGET STREQUAL "android-aarch64")
    if(MA_ANDROID_SYSROOT STREQUAL "" AND DEFINED ENV{ANDROID_NDK_SYSROOT})
        set(MA_ANDROID_SYSROOT "$ENV{ANDROID_NDK_SYSROOT}")
    endif()
    if(MA_ANDROID_SYSROOT STREQUAL "")
        message(FATAL_ERROR
            "MA_RECOMP_TARGET=android-aarch64 needs an NDK sysroot: "
            "pass -DMA_ANDROID_SYSROOT=<ndk>/toolchains/llvm/prebuilt/<host>/sysroot "
            "or set ANDROID_NDK_SYSROOT.")
    endif()
    # Same portable C source, retargeted: AArch64 ELF, generic CPU, NDK
    # sysroot, explicit API level. No Mach-O/Apple assumptions.
    add_custom_command(
        OUTPUT "${MA_GUEST_INTRINSICS_BC}"
        COMMAND "${MACANDREAS_LLVM_CLANG}"
            -target aarch64-linux-android${MA_ANDROID_API}
            --sysroot "${MA_ANDROID_SYSROOT}"
            -O2 -std=c17 -fno-math-errno -ffp-model=strict
            -Wno-unused-parameter
            -emit-llvm -c "${CMAKE_CURRENT_SOURCE_DIR}/guest_intrinsics.c"
            -o "${MA_GUEST_INTRINSICS_BC}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/guest_intrinsics.c"
        COMMENT "Compiling guest intrinsics to LLVM bitcode (android-aarch64, API ${MA_ANDROID_API})"
        VERBATIM)
else()
    execute_process(COMMAND xcrun --show-sdk-path OUTPUT_VARIABLE MA_SDK_PATH OUTPUT_STRIP_TRAILING_WHITESPACE)

    add_custom_command(
        OUTPUT "${MA_GUEST_INTRINSICS_BC}"
        COMMAND "${MACANDREAS_LLVM_CLANG}"
            -target arm64-apple-macosx${CMAKE_OSX_DEPLOYMENT_TARGET}
            -isysroot "${MA_SDK_PATH}"
            -O2 -std=c17 -fno-math-errno -ffp-model=strict
            -Wno-unused-parameter
            -emit-llvm -c "${CMAKE_CURRENT_SOURCE_DIR}/guest_intrinsics.c"
            -o "${MA_GUEST_INTRINSICS_BC}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/guest_intrinsics.c"
        COMMENT "Compiling guest intrinsics to LLVM bitcode"
        VERBATIM)
endif()

add_custom_target(ma_guest_intrinsics ALL DEPENDS "${MA_GUEST_INTRINSICS_BC}")

set(MA_GUEST_INTRINSICS_BC "${MA_GUEST_INTRINSICS_BC}" PARENT_SCOPE)
