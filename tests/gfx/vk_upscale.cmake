# Native Vulkan spatial-upscaler regression test (offscreen RADV/lavapipe):
# native (full-res reference) vs bilinear / bicubic / SGSR1 / FSR1 at render
# scale 0.5. Skips 77 without a GPU. Registered from tests/CMakeLists.txt with
#   include(${CMAKE_CURRENT_SOURCE_DIR}/gfx/vk_upscale.cmake)
if(NOT TARGET test_vk_upscale)
  get_filename_component(_vk_ups_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

  if(NOT TARGET ma_vk_shadergen)
    add_library(ma_vk_shadergen STATIC
      ${_vk_ups_root}/host/src/gfx/ff.cpp
      ${_vk_ups_root}/host/src/gfx/sm.cpp
      ${_vk_ups_root}/host/src/gfx/sm_msl.cpp)
    target_include_directories(ma_vk_shadergen PUBLIC ${_vk_ups_root}/host/src)
    target_compile_options(ma_vk_shadergen PRIVATE -Wno-unused-parameter)
  endif()

  find_path(_vk_ups_shaderc_include shaderc/shaderc.hpp REQUIRED)
  find_library(_vk_ups_shaderc_lib NAMES shaderc_shared shaderc shaderc_combined REQUIRED)
  find_library(_vk_ups_vulkan_lib NAMES vulkan REQUIRED)

  add_executable(test_vk_upscale
    ${_vk_ups_root}/tests/gfx/vk_upscale_test.cpp
    ${_vk_ups_root}/host/src/gfx/vk/vk_translate.cpp
    ${_vk_ups_root}/host/src/gfx/vk/vk_capabilities.cpp
    ${_vk_ups_root}/host/src/gfx/vk/vk_shader.cpp
    ${_vk_ups_root}/host/src/gfx/vk/renderer_vulkan.cpp
    ${_vk_ups_root}/host/src/gfx/bc_decode.cpp
    ${_vk_ups_root}/host/src/gfx/formats.cpp)
  target_include_directories(test_vk_upscale PRIVATE
    ${_vk_ups_root}/tests
    ${_vk_ups_root}/host/src
    ${_vk_ups_shaderc_include})
  target_compile_features(test_vk_upscale PRIVATE cxx_std_23)
  target_compile_options(test_vk_upscale PRIVATE -Wall -Wextra)
  if(TARGET ma_shadergen)
    target_link_libraries(test_vk_upscale PRIVATE ma_shadergen ${_vk_ups_shaderc_lib} ${_vk_ups_vulkan_lib})
  else()
    target_link_libraries(test_vk_upscale PRIVATE ma_vk_shadergen ${_vk_ups_shaderc_lib} ${_vk_ups_vulkan_lib})
  endif()
  add_test(NAME gfx.vk_upscale COMMAND test_vk_upscale)
  set_tests_properties(gfx.vk_upscale PROPERTIES
    SKIP_RETURN_CODE 77
    ENVIRONMENT "MA_VK_OFFSCREEN=480x216;MA_VK_VALIDATION=1;MA_SHADER_CACHE=${CMAKE_CURRENT_BINARY_DIR}/vk_upscale_cache;LSAN_OPTIONS=suppressions=${_vk_ups_root}/tests/gfx/vk_backend_lsan.supp")
endif()
