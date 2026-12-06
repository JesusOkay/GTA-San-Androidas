# VK1 Vulkan backend tests (docs/modern/02-vulkan-backend.md).
# Registered by the orchestrator with one line in tests/CMakeLists.txt:
#   include(${CMAKE_CURRENT_SOURCE_DIR}/gfx/vk_backend.cmake)
# Provides: test_vk_shader (offline SPIR-V compile, no device) +
# test_vk_backend (offscreen device render, skips 77 without a GPU).
# Standalone: works when included from any project (uses its own location).
if(NOT TARGET test_vk_shader)
  get_filename_component(_vk_repo_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

  # ma_shadergen already exists in tests/CMakeLists.txt; standalone builds
  # define it here.
  if(NOT TARGET ma_shadergen)
    add_library(ma_vk_shadergen STATIC
      ${_vk_repo_root}/host/src/gfx/ff.cpp
      ${_vk_repo_root}/host/src/gfx/sm.cpp
      ${_vk_repo_root}/host/src/gfx/sm_msl.cpp)
    target_include_directories(ma_vk_shadergen PUBLIC ${_vk_repo_root}/host/src)
    target_compile_options(ma_vk_shadergen PRIVATE -Wno-unused-parameter)
  endif()

  find_path(_vk_shaderc_include shaderc/shaderc.hpp REQUIRED)
  find_library(_vk_shaderc_lib NAMES shaderc_shared shaderc shaderc_combined REQUIRED)
  find_library(_vk_vulkan_lib NAMES vulkan REQUIRED)

  add_executable(test_vk_shader
    ${_vk_repo_root}/tests/gfx/vk_shader_test.cpp
    ${_vk_repo_root}/host/src/gfx/vk/vk_shader.cpp)
  target_include_directories(test_vk_shader PRIVATE
    ${_vk_repo_root}/tests
    ${_vk_repo_root}/host/src
    ${_vk_shaderc_include})
  target_compile_features(test_vk_shader PRIVATE cxx_std_23)
  target_compile_options(test_vk_shader PRIVATE -Wall -Wextra)
  if(TARGET ma_shadergen)
    target_link_libraries(test_vk_shader PRIVATE ma_shadergen ${_vk_shaderc_lib})
  else()
    target_link_libraries(test_vk_shader PRIVATE ma_vk_shadergen ${_vk_shaderc_lib})
  endif()
  add_test(NAME gfx.vk_shader COMMAND test_vk_shader)

  add_executable(test_vk_backend
    ${_vk_repo_root}/tests/gfx/vk_backend_test.cpp
    ${_vk_repo_root}/host/src/gfx/vk/vk_translate.cpp
    ${_vk_repo_root}/host/src/gfx/vk/vk_capabilities.cpp
    ${_vk_repo_root}/host/src/gfx/vk/vk_shader.cpp
    ${_vk_repo_root}/host/src/gfx/vk/renderer_vulkan.cpp
    ${_vk_repo_root}/host/src/gfx/bc_decode.cpp
    ${_vk_repo_root}/host/src/gfx/formats.cpp)
  target_include_directories(test_vk_backend PRIVATE
    ${_vk_repo_root}/tests
    ${_vk_repo_root}/host/src
    ${_vk_shaderc_include})
  target_compile_features(test_vk_backend PRIVATE cxx_std_23)
  target_compile_options(test_vk_backend PRIVATE -Wall -Wextra)
  if(TARGET ma_shadergen)
    target_link_libraries(test_vk_backend PRIVATE ma_shadergen ${_vk_shaderc_lib} ${_vk_vulkan_lib})
  else()
    target_link_libraries(test_vk_backend PRIVATE ma_vk_shadergen ${_vk_shaderc_lib} ${_vk_vulkan_lib})
  endif()
  add_test(NAME gfx.vk_backend COMMAND test_vk_backend)
  set_tests_properties(gfx.vk_backend PROPERTIES
    SKIP_RETURN_CODE 77
    ENVIRONMENT "MA_VK_OFFSCREEN=320x180;MA_VK_VALIDATION=1;MA_SHADER_CACHE=${CMAKE_CURRENT_BINARY_DIR}/vk_backend_cache;LSAN_OPTIONS=suppressions=${_vk_repo_root}/tests/gfx/vk_backend_lsan.supp")
endif()
