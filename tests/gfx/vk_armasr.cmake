# Arm ASR temporal regression test: the vk_sgsr2 sequence (pan, cut, reset,
# validation) run through Arm ASR (test_vk_armasr --armasr). Every frame must
# come from ASR itself; skips 77 without a GPU or ASR's 16-bit features.
# Registered from tests/CMakeLists.txt with
#   include(${CMAKE_SOURCE_DIR}/tests/gfx/vk_armasr.cmake)
option(MA_ENABLE_ARM_ASR "Build the Arm ASR temporal upscaler into the Vulkan backend" ON)
if(MA_ENABLE_ARM_ASR AND NOT TARGET test_vk_armasr)
  get_filename_component(_vk_asr_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
  include(${_vk_asr_root}/host/src/gfx/vk/arm_asr.cmake)

  if(NOT TARGET ma_vk_shadergen)
    add_library(ma_vk_shadergen STATIC
      ${_vk_asr_root}/host/src/gfx/ff.cpp
      ${_vk_asr_root}/host/src/gfx/sm.cpp
      ${_vk_asr_root}/host/src/gfx/sm_msl.cpp)
    target_include_directories(ma_vk_shadergen PUBLIC ${_vk_asr_root}/host/src)
    target_compile_options(ma_vk_shadergen PRIVATE -Wno-unused-parameter)
  endif()

  find_path(_vk_asr_shaderc_include shaderc/shaderc.hpp REQUIRED)
  find_library(_vk_asr_shaderc_lib NAMES shaderc_shared shaderc shaderc_combined REQUIRED)
  find_library(_vk_asr_vulkan_lib NAMES vulkan REQUIRED)

  add_executable(test_vk_armasr
    ${_vk_asr_root}/tests/gfx/vk_sgsr2_test.cpp
    ${_vk_asr_root}/host/src/gfx/vk/vk_translate.cpp
    ${_vk_asr_root}/host/src/gfx/vk/vk_capabilities.cpp
    ${_vk_asr_root}/host/src/gfx/vk/vk_shader.cpp
    ${_vk_asr_root}/host/src/gfx/vk/renderer_vulkan.cpp
    ${_vk_asr_root}/host/src/gfx/bc_decode.cpp
    ${_vk_asr_root}/host/src/gfx/formats.cpp)
  target_include_directories(test_vk_armasr PRIVATE
    ${_vk_asr_root}/tests
    ${_vk_asr_root}/host/src
    ${_vk_asr_shaderc_include})
  target_compile_features(test_vk_armasr PRIVATE cxx_std_23)
  target_compile_options(test_vk_armasr PRIVATE -Wall -Wextra)
  target_link_libraries(test_vk_armasr PRIVATE ma_vk_shadergen ma_arm_asr ${_vk_asr_shaderc_lib} ${_vk_asr_vulkan_lib})
  add_test(NAME gfx.vk_armasr COMMAND test_vk_armasr --armasr)
  set_tests_properties(gfx.vk_armasr PROPERTIES
    SKIP_RETURN_CODE 77
    ENVIRONMENT "MA_VK_OFFSCREEN=480x216;MA_VK_VALIDATION=1;MA_SHADER_CACHE=${CMAKE_CURRENT_BINARY_DIR}/vk_armasr_cache;LSAN_OPTIONS=suppressions=${_vk_asr_root}/tests/gfx/vk_backend_lsan.supp")
endif()
