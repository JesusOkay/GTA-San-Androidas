# VK-MESH ring test (docs: VK-MESH task). Registered by the orchestrator with:
#   include(${CMAKE_CURRENT_SOURCE_DIR}/gfx/vk_ring.cmake)
# Provides test_vk_ring: predicate unit tests (no device) + pixel-exact
# indexed-draw checks on the offscreen device (skips 77 without a GPU).
if(NOT TARGET test_vk_ring)
  get_filename_component(_vk_ring_repo_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

  if(NOT TARGET ma_shadergen)
    add_library(ma_vk_ring_shadergen STATIC
      ${_vk_ring_repo_root}/host/src/gfx/ff.cpp
      ${_vk_ring_repo_root}/host/src/gfx/sm.cpp
      ${_vk_ring_repo_root}/host/src/gfx/sm_msl.cpp)
    target_include_directories(ma_vk_ring_shadergen PUBLIC ${_vk_ring_repo_root}/host/src)
    target_compile_options(ma_vk_ring_shadergen PRIVATE -Wno-unused-parameter)
  endif()

  find_path(_vk_ring_shaderc_include shaderc/shaderc.hpp REQUIRED)
  find_library(_vk_ring_vulkan_lib NAMES vulkan REQUIRED)

  add_executable(test_vk_ring
    ${_vk_ring_repo_root}/tests/gfx/vk_ring_test.cpp
    ${_vk_ring_repo_root}/host/src/gfx/vk/vk_translate.cpp
    ${_vk_ring_repo_root}/host/src/gfx/vk/vk_capabilities.cpp
    ${_vk_ring_repo_root}/host/src/gfx/vk/vk_shader.cpp
    ${_vk_ring_repo_root}/host/src/gfx/vk/renderer_vulkan.cpp
    ${_vk_ring_repo_root}/host/src/gfx/bc_decode.cpp
    ${_vk_ring_repo_root}/host/src/gfx/formats.cpp)
  target_include_directories(test_vk_ring PRIVATE
    ${_vk_ring_repo_root}/tests
    ${_vk_ring_repo_root}/host/src
    ${_vk_ring_shaderc_include})
  target_compile_features(test_vk_ring PRIVATE cxx_std_23)
  target_compile_options(test_vk_ring PRIVATE -Wall -Wextra)
  if(TARGET ma_shadergen)
    target_link_libraries(test_vk_ring PRIVATE ma_shadergen ${_vk_ring_vulkan_lib})
  else()
    target_link_libraries(test_vk_ring PRIVATE ma_vk_ring_shadergen ${_vk_ring_vulkan_lib})
  endif()
  # vk_shader.cpp calls shaderc directly: link it in both configurations
  # (ma_shadergen does not export it).
  find_library(_vk_ring_shaderc_lib NAMES shaderc_shared shaderc shaderc_combined REQUIRED)
  target_link_libraries(test_vk_ring PRIVATE ${_vk_ring_shaderc_lib})
  add_test(NAME gfx.vk_ring COMMAND test_vk_ring)
  set_tests_properties(gfx.vk_ring PROPERTIES
    SKIP_RETURN_CODE 77
    ENVIRONMENT "MA_VK_OFFSCREEN=320x180;MA_VK_VALIDATION=1;MA_SHADER_CACHE=${CMAKE_CURRENT_BINARY_DIR}/vk_ring_cache;LSAN_OPTIONS=suppressions=${_vk_ring_repo_root}/tests/gfx/vk_backend_lsan.supp")
endif()
