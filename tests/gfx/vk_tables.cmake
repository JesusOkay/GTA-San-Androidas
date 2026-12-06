# VK0 stage 0: Vulkan translation-table test (docs/modern/02-vulkan-backend.md).
# Registered by the orchestrator with one line in tests/CMakeLists.txt:
#   include(${CMAKE_SOURCE_DIR}/tests/gfx/vk_tables.cmake)
# Provides: test_vk_translate executable + ctest gfx.vk_translate.
# Standalone: works when included from any project (uses its own location).
if(NOT TARGET test_vk_translate)
  get_filename_component(_vk_repo_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
  add_executable(test_vk_translate
    ${_vk_repo_root}/tests/gfx/vk_translate_test.cpp
    ${_vk_repo_root}/host/src/gfx/vk/vk_translate.cpp)
  target_include_directories(test_vk_translate PRIVATE
    ${_vk_repo_root}/tests
    ${_vk_repo_root}/host/src)
  target_compile_features(test_vk_translate PRIVATE cxx_std_23)
  target_compile_options(test_vk_translate PRIVATE -Wall -Wextra)
  add_test(NAME gfx.vk_translate COMMAND test_vk_translate)
endif()
