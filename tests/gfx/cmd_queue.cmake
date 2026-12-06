# T1: render-thread command queue test (docs/modern/08-threading.md).
# Registered by the orchestrator with one line in tests/CMakeLists.txt:
#   include(${CMAKE_SOURCE_DIR}/tests/gfx/cmd_queue.cmake)
# Provides: test_cmd_queue executable + ctest gfx.cmd_queue.
# Standalone: works when included from any project (uses its own location).
if(NOT TARGET test_cmd_queue)
  get_filename_component(_cmd_queue_repo_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
  add_executable(test_cmd_queue
    ${_cmd_queue_repo_root}/tests/gfx/cmd_queue_test.cpp
    ${_cmd_queue_repo_root}/host/src/gfx/cmd_queue.cpp)
  target_include_directories(test_cmd_queue PRIVATE
    ${_cmd_queue_repo_root}/tests
    ${_cmd_queue_repo_root}/host/src)
  target_compile_features(test_cmd_queue PRIVATE cxx_std_23)
  target_compile_options(test_cmd_queue PRIVATE -Wall -Wextra)
  find_package(Threads REQUIRED)
  target_link_libraries(test_cmd_queue PRIVATE Threads::Threads)
  add_test(NAME gfx.cmd_queue COMMAND test_cmd_queue)
endif()
