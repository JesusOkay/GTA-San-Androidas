# Native Vulkan backend library (docs/modern/02-vulkan-backend.md, VK1).
#
# Wiring (host/CMakeLists.txt, ANDROID branch only — the backend presents on
# the ANativeWindow; Linux uses the offscreen path in tests/gfx only):
#   include(${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/vk/vk_backend.cmake)
#   target_sources(sa-host-core PRIVATE ${MA_VK_SOURCES})
#   target_include_directories(sa-host-core PRIVATE ${MA_SHADERC_INCLUDE})
#   target_link_libraries(sa-host-core PRIVATE ma_vk_backend)
# (Or link ma_vk_backend into sa-host-core; the SOURCES form keeps the OBJECT
# library pattern used by the platform file lists above.)
#
# Selected at runtime with MA_RENDERER=vulkan; create_platform falls back to
# GLES/ANGLE when create_vulkan returns null. Default stays GLES.
set(MA_VK_SOURCES
  ${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/vk/vk_translate.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/vk/vk_capabilities.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/vk/vk_shader.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/vk/renderer_vulkan.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/vk/vk_loader.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/vk/driver_manager.cpp)

include(${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/vk/shaderc.cmake)

add_library(ma_vk_backend STATIC ${MA_VK_SOURCES})
target_include_directories(ma_vk_backend PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(ma_vk_backend PRIVATE ${MA_SHADERC_INCLUDE})
target_compile_features(ma_vk_backend PUBLIC cxx_std_23)
target_link_libraries(ma_vk_backend PUBLIC ma_shaderc)
# Arm ASR temporal upscaler (upscale.mode=armasr); OFF builds fall back to SGSR2.
option(MA_ENABLE_ARM_ASR "Build the Arm ASR temporal upscaler into the Vulkan backend" ON)
if(MA_ENABLE_ARM_ASR)
  include(${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/vk/arm_asr.cmake)
  target_link_libraries(ma_vk_backend PRIVATE ma_arm_asr)
endif()
# DRV: the backend no longer links libvulkan directly. vk_loader.cpp defines
# every vk* entry point the backend uses (hidden visibility) and resolves
# them at startup with dlopen: system libvulkan.so by default, or a custom
# driver via libadrenotools when vulkan.driver names an installed package.
# (Custom drivers apply only to MA_RENDERER=vulkan; ANGLE never sees them.)
if(ANDROID)
  # libadrenotools itself (custom Vulkan driver loading, BSD-2-Clause, pinned
  # in third_party/adrenotools/PIN). Without it adrenotools_open_libvulkan is
  # a null weak symbol and every custom driver silently falls back to system.
  set(_ma_at ${CMAKE_SOURCE_DIR}/third_party/adrenotools)
  add_library(ma_adrenotools STATIC
    ${_ma_at}/src/driver.cpp
    ${_ma_at}/lib/linkernsbypass/android_linker_ns.cpp
    ${_ma_at}/lib/linkernsbypass/elf_soname_patcher.cpp)
  target_include_directories(ma_adrenotools PUBLIC ${_ma_at}/include
    PRIVATE ${_ma_at}/src ${_ma_at}/lib/linkernsbypass)
  target_link_libraries(ma_adrenotools PRIVATE android log ${CMAKE_DL_LIBS})
  target_link_libraries(ma_vk_backend PUBLIC ma_adrenotools android log ${CMAKE_DL_LIBS})
else()
  target_link_libraries(ma_vk_backend PUBLIC ${CMAKE_DL_LIBS})
endif()
