# VK0 stage 0: adb-pushable Vulkan capability probe (docs/modern/02-vulkan-backend.md).
#
# Desktop (report + Linux lavapipe check): orchestrator adds
#   add_subdirectory(tools/vkprobe)
# to the root CMakeLists.txt after tools/verify (desktop-only section).
#
# Device: configure standalone with the NDK toolchain (tools/ is not in the
# ANDROID branch of the root CMakeLists.txt):
#   cmake -S tools/vkprobe -B <build> \
#     -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_ROOT/build/cmake/android.toolchain.cmake \
#     -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30
#   cmake --build <build>   # then adb push vkprobe /data/local/tmp/
cmake_minimum_required(VERSION 3.22)
project(ma_vkprobe CXX)

if(NOT TARGET vkprobe)
  get_filename_component(_vkprobe_repo_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
  add_executable(vkprobe
    ${_vkprobe_repo_root}/tools/vkprobe/main.cpp
    ${_vkprobe_repo_root}/host/src/gfx/vk/vk_capabilities.cpp
    ${_vkprobe_repo_root}/host/src/gfx/vk/vk_translate.cpp)
  target_include_directories(vkprobe PRIVATE ${_vkprobe_repo_root}/host/src)
  target_compile_features(vkprobe PRIVATE cxx_std_23)
  target_compile_options(vkprobe PRIVATE -Wall -Wextra)
  # NDK ships the vulkan stub; Linux uses the system loader.
  find_library(VULKAN_LIB NAMES vulkan REQUIRED)
  target_link_libraries(vkprobe PRIVATE ${VULKAN_LIB})
  if(ANDROID)
    target_link_libraries(vkprobe PRIVATE log)
  endif()
endif()
