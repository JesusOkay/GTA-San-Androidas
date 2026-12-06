# ma_caps: runtime capability model + feature gates (task CAPS, library only).
#
# Orchestrator wiring: add ONE line next to the other subdirectory includes:
#   include(host/src/caps/caps.cmake)
# (path relative to the repo root; MACANDREAS_REPO_ROOT keeps it robust).
#
# Standalone test builds set MACANDREAS_REPO_ROOT to the repo checkout.
# vk_capabilities.cpp is compiled in here (it is NOT part of sa-host-core),
# so including this fragment twice in one link would duplicate its symbols.
if(NOT DEFINED MACANDREAS_REPO_ROOT)
    set(MACANDREAS_REPO_ROOT "${CMAKE_SOURCE_DIR}")
endif()

add_library(ma_caps STATIC
    "${MACANDREAS_REPO_ROOT}/host/src/caps/caps.cpp"
    "${MACANDREAS_REPO_ROOT}/host/src/caps/features.cpp"
    "${MACANDREAS_REPO_ROOT}/host/src/jobs/topology.cpp"
    "${MACANDREAS_REPO_ROOT}/host/src/gfx/vk/vk_capabilities.cpp"
    "${MACANDREAS_REPO_ROOT}/host/src/gfx/vk/vk_translate.cpp")
target_include_directories(ma_caps PUBLIC "${MACANDREAS_REPO_ROOT}/host/src")
target_compile_features(ma_caps PUBLIC cxx_std_23)
target_compile_options(ma_caps PRIVATE -Wall -Wextra)
# NDK ships the vulkan stub; Linux uses the system loader.
find_library(MA_CAPS_VULKAN_LIB NAMES vulkan REQUIRED)
target_link_libraries(ma_caps PRIVATE ${MA_CAPS_VULKAN_LIB})
if(ANDROID)
    target_link_libraries(ma_caps PRIVATE log android)
endif()
