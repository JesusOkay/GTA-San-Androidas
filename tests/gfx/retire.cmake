# T2: deferred-destruction retire list test (docs/modern/08-threading.md).
# Registered by the orchestrator with one line in tests/CMakeLists.txt:
#   include(${CMAKE_SOURCE_DIR}/tests/gfx/retire.cmake)
# Provides: test_retire executable + ctest gfx.retire.
# Standalone: works when included from any project (uses its own location).
if(NOT TARGET test_retire)
  get_filename_component(_retire_repo_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
  add_executable(test_retire
    ${_retire_repo_root}/tests/gfx/retire_test.cpp
    ${_retire_repo_root}/host/src/gfx/retire.cpp
    ${_retire_repo_root}/host/src/gfx/cmd_queue.cpp)
  target_include_directories(test_retire PRIVATE
    ${_retire_repo_root}/tests
    ${_retire_repo_root}/host/src)
  target_compile_features(test_retire PRIVATE cxx_std_23)
  target_compile_options(test_retire PRIVATE -Wall -Wextra)
  find_package(Threads REQUIRED)
  target_link_libraries(test_retire PRIVATE Threads::Threads)
  add_test(NAME gfx.retire COMMAND test_retire)
endif()
