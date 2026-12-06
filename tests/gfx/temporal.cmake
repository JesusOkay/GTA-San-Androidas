# SGSR2 temporal-upscaling host-logic tests (Halton/jitter/MV math, reset
# policy, shader validation). Pure C++23 + glslangValidator, no GL/VK.
# Registered from tests/CMakeLists.txt with
#   include(${CMAKE_SOURCE_DIR}/tests/gfx/temporal.cmake)
# Provides: test_temporal executable + ctest gfx.temporal.
# Standalone: works when included from any project (uses its own location).
if(NOT TARGET test_temporal)
  get_filename_component(_temporal_repo_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
  add_executable(test_temporal
    ${_temporal_repo_root}/tests/gfx/test_temporal.cpp
    ${_temporal_repo_root}/host/src/gfx/post.cpp
    ${_temporal_repo_root}/host/src/gfx/ff.cpp
    ${_temporal_repo_root}/host/src/gfx/sm.cpp
    ${_temporal_repo_root}/host/src/gfx/sm_msl.cpp)
  target_include_directories(test_temporal PRIVATE
    ${_temporal_repo_root}/tests
    ${_temporal_repo_root}/host/src)
  target_compile_features(test_temporal PRIVATE cxx_std_23)
  target_compile_options(test_temporal PRIVATE -Wall -Wextra -Wno-unused-parameter)
  add_test(NAME gfx.temporal COMMAND test_temporal)
endif()
