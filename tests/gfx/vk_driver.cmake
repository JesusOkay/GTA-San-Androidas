# DRV: custom Vulkan driver manager + loader shim tests (docs/modern/11).
# Registered by the orchestrator with one line in tests/CMakeLists.txt:
#   include(${CMAKE_SOURCE_DIR}/tests/gfx/vk_driver.cmake)
# Provides: test_vk_driver (meta.json/validation/zip-slip/crash-loop/loader).
# Standalone: builds without sa-host-core and without -lvulkan (the shim
# defines the entry points and dlopens the loader at runtime).
if(NOT TARGET test_vk_driver)
  get_filename_component(_vkdrv_repo_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
  find_package(Threads REQUIRED)
  add_executable(test_vk_driver
    ${_vkdrv_repo_root}/tests/gfx/vk_driver_test.cpp
    ${_vkdrv_repo_root}/host/src/gfx/vk/driver_manager.cpp
    ${_vkdrv_repo_root}/host/src/gfx/vk/vk_loader.cpp)
  target_include_directories(test_vk_driver PRIVATE
    ${_vkdrv_repo_root}/tests
    ${_vkdrv_repo_root}/host/src)
  find_path(_vkdrv_vulkan_include vulkan/vulkan.h REQUIRED)
  target_include_directories(test_vk_driver PRIVATE ${_vkdrv_vulkan_include})
  target_compile_features(test_vk_driver PRIVATE cxx_std_23)
  target_compile_options(test_vk_driver PRIVATE -Wall -Wextra)
  target_link_libraries(test_vk_driver PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
  add_test(NAME gfx.vk_driver COMMAND test_vk_driver)
endif()
