# VK-TEX texture-association regression test (docs: VK-TEX task).
# Registered by the orchestrator with one line in tests/CMakeLists.txt:
#   include(${CMAKE_CURRENT_SOURCE_DIR}/gfx/vk_tex.cmake)
# Provides test_vk_tex: consecutive/side-by-side draws with different
# textures, LockRect-style re-upload, BC1 + alpha-test cutout, strict fan
# (skips 77 without a GPU).
if(NOT TARGET test_vk_tex)
  get_filename_component(_vk_tex_repo_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

  if(NOT TARGET ma_shadergen)
    add_library(ma_vk_tex_shadergen STATIC
      ${_vk_tex_repo_root}/host/src/gfx/ff.cpp
      ${_vk_tex_repo_root}/host/src/gfx/sm.cpp
      ${_vk_tex_repo_root}/host/src/gfx/sm_msl.cpp)
    target_include_directories(ma_vk_tex_shadergen PUBLIC ${_vk_tex_repo_root}/host/src)
    target_compile_options(ma_vk_tex_shadergen PRIVATE -Wno-unused-parameter)
  endif()

  find_path(_vk_tex_shaderc_include shaderc/shaderc.hpp REQUIRED)
  find_library(_vk_tex_vulkan_lib NAMES vulkan REQUIRED)

  add_executable(test_vk_tex
    ${_vk_tex_repo_root}/tests/gfx/vk_tex_test.cpp
    ${_vk_tex_repo_root}/host/src/gfx/vk/vk_translate.cpp
    ${_vk_tex_repo_root}/host/src/gfx/vk/vk_capabilities.cpp
    ${_vk_tex_repo_root}/host/src/gfx/vk/vk_shader.cpp
    ${_vk_tex_repo_root}/host/src/gfx/vk/renderer_vulkan.cpp
    ${_vk_tex_repo_root}/host/src/gfx/bc_decode.cpp
    ${_vk_tex_repo_root}/host/src/gfx/formats.cpp)
  target_include_directories(test_vk_tex PRIVATE
    ${_vk_tex_repo_root}/tests
    ${_vk_tex_repo_root}/host/src
    ${_vk_tex_shaderc_include})
  target_compile_features(test_vk_tex PRIVATE cxx_std_23)
  target_compile_options(test_vk_tex PRIVATE -Wall -Wextra)
  if(TARGET ma_shadergen)
    target_link_libraries(test_vk_tex PRIVATE ma_shadergen ${_vk_tex_vulkan_lib})
  else()
    target_link_libraries(test_vk_tex PRIVATE ma_vk_tex_shadergen ${_vk_tex_vulkan_lib})
  endif()
  # vk_shader.cpp calls shaderc directly: link it in both configurations
  # (ma_shadergen does not export it).
  find_library(_vk_tex_shaderc_lib NAMES shaderc_shared shaderc shaderc_combined REQUIRED)
  target_link_libraries(test_vk_tex PRIVATE ${_vk_tex_shaderc_lib})
  add_test(NAME gfx.vk_tex COMMAND test_vk_tex)
  set_tests_properties(gfx.vk_tex PROPERTIES
    SKIP_RETURN_CODE 77
    ENVIRONMENT "MA_VK_OFFSCREEN=128x128;MA_VK_VALIDATION=1;MA_SHADER_CACHE=${CMAKE_CURRENT_BINARY_DIR}/vk_tex_cache;LSAN_OPTIONS=suppressions=${_vk_tex_repo_root}/tests/gfx/vk_backend_lsan.supp")
endif()
