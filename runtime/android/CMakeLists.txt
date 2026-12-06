# Standalone build for the Android runtime area.
# Host use:   cmake -S . -B build/host && cmake --build build/host
# Android:    cmake -S . -B build/android -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
#               -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29
# (The android/build-apk.sh script drives the Android build; this file is
# intentionally NOT wired into the repo-root CMakeLists.)
cmake_minimum_required(VERSION 3.28)

project(MacAndreasAndroid LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_options(-Wall -Wextra -Wpedantic -Werror=return-type)

add_library(ma_android_guestmem STATIC src/guest_mem_portable.cpp)
target_include_directories(ma_android_guestmem PUBLIC include)

add_library(ma_android_probe STATIC src/ma_android_probe.cpp)
target_include_directories(ma_android_probe PUBLIC include)
target_link_libraries(ma_android_probe PUBLIC dl)

if(ANDROID)
    # 16 KiB ELF alignment: required for the library to load on Android 15+
    # devices with 16 KiB pages (bionic refuses under-aligned LOAD segments).
    add_link_options(-Wl,-z,max-page-size=16384)
    add_library(ma_android_runtime SHARED
        src/guest_mem_portable.cpp
        src/ma_android_probe.cpp
        src/ma_android_jni.cpp)
    target_include_directories(ma_android_runtime PRIVATE include)
    target_link_libraries(ma_android_runtime PRIVATE log dl)
    set_target_properties(ma_android_runtime PROPERTIES OUTPUT_NAME ma_android_runtime)
else()
    enable_testing()
    add_executable(test_android_assumptions tests/test_android_assumptions.cpp)
    target_include_directories(test_android_assumptions PRIVATE include)
    target_link_libraries(test_android_assumptions PRIVATE ma_android_guestmem ma_android_probe dl)
    add_test(NAME android.assumptions_host4k COMMAND test_android_assumptions --check-host-assumptions)
    add_test(NAME android.assumptions_android16k COMMAND test_android_assumptions --check-android-16k)
    add_test(NAME android.probe_pending_paths COMMAND test_android_assumptions --probe-pending)
    add_test(NAME android.guestmem_roundtrip COMMAND test_android_assumptions --guestmem)
endif()
