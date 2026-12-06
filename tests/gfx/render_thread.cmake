# T5: render-thread proxy test (docs/modern/08-threading.md).
# Registered by the orchestrator with one line in tests/CMakeLists.txt:
#   include(${CMAKE_SOURCE_DIR}/tests/gfx/render_thread.cmake)
# Provides: test_render_thread executable + ctest gfx.render_thread.
# Linux-only logic (mock renderer, no EGL); TSan-clean by design.
if(NOT TARGET test_render_thread)
  get_filename_component(_render_thread_repo_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
  add_executable(test_render_thread
    ${_render_thread_repo_root}/tests/gfx/render_thread_test.cpp
    ${_render_thread_repo_root}/host/src/gfx/render_thread.cpp
    ${_render_thread_repo_root}/host/src/gfx/cmd_queue.cpp
    ${_render_thread_repo_root}/host/src/gfx/retire.cpp
    ${_render_thread_repo_root}/host/src/gfx/formats.cpp)
  target_include_directories(test_render_thread PRIVATE
    ${_render_thread_repo_root}/tests
    ${_render_thread_repo_root}/host/src)
  target_compile_features(test_render_thread PRIVATE cxx_std_23)
  target_compile_options(test_render_thread PRIVATE -Wall -Wextra)
  find_package(Threads REQUIRED)
  target_link_libraries(test_render_thread PRIVATE Threads::Threads)
  add_test(NAME gfx.render_thread COMMAND test_render_thread)
endif()
