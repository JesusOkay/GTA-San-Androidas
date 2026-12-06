# Minimal NDK build for the adrenotools hook .so files (task DRV).
# Not wired into host/CMakeLists.txt (VKFIX owns the Vulkan build); built
# standalone with third_party/adrenotools/build-hooks.sh and packaged into
# the APK by android/build-apk.sh (see DRV report).
cmake_minimum_required(VERSION 3.14)
project(ma_adrenotools_hooks LANGUAGES CXX C)
if(NOT ANDROID OR NOT CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
  message(FATAL_ERROR "adrenotools hooks need Android arm64-v8a (use build-hooks.sh)")
endif()
add_subdirectory(lib/linkernsbypass)
add_subdirectory(src/hook)
