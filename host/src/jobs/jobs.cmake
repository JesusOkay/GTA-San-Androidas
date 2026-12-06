# ma_jobs: async job system + texture conversion library (task T4a).
#
# Orchestrator wiring: add ONE line to the top-level CMakeLists.txt,
# next to the other subdirectory includes:
#   include(host/src/jobs/jobs.cmake)
#
# In-tree, formats.cpp/bc_decode.cpp already compile into sa-host-core, so
# set MA_JOBS_BUNDLE_GFX=OFF before including to avoid duplicate symbols:
#   set(MA_JOBS_BUNDLE_GFX OFF)
#   include(host/src/jobs/jobs.cmake)
# Standalone test builds (tests/jobs/jobs_tests.cmake) leave it ON so the
# library builds without sa-host-core.
if(NOT DEFINED MACANDREAS_REPO_ROOT)
    set(MACANDREAS_REPO_ROOT "${CMAKE_SOURCE_DIR}")
endif()
option(MA_JOBS_BUNDLE_GFX "compile gfx formats/bc_decode into ma_jobs (standalone tests)" ON)

add_library(ma_jobs STATIC
    "${MACANDREAS_REPO_ROOT}/host/src/jobs/topology.cpp"
    "${MACANDREAS_REPO_ROOT}/host/src/jobs/job_system.cpp"
    "${MACANDREAS_REPO_ROOT}/host/src/jobs/texture_jobs.cpp"
    "${MACANDREAS_REPO_ROOT}/host/src/jobs/async_texture.cpp")
if(MA_JOBS_BUNDLE_GFX)
    target_sources(ma_jobs PRIVATE
        "${MACANDREAS_REPO_ROOT}/host/src/gfx/formats.cpp"
        "${MACANDREAS_REPO_ROOT}/host/src/gfx/bc_decode.cpp")
endif()
target_include_directories(ma_jobs PUBLIC "${MACANDREAS_REPO_ROOT}/host/src")
find_package(Threads REQUIRED)
target_link_libraries(ma_jobs PUBLIC Threads::Threads)
