# Tests for ma_jobs (task T4a). Included by the scratch build; the
# orchestrator wires it in-tree with:
#   include(tests/jobs/jobs_tests.cmake)
if(NOT DEFINED MACANDREAS_REPO_ROOT)
    set(MACANDREAS_REPO_ROOT "${CMAKE_SOURCE_DIR}")
endif()

foreach(ma_jobs_test topology job_system texture_jobs nested_submit async_texture)
    add_executable(test_${ma_jobs_test} "${MACANDREAS_REPO_ROOT}/tests/jobs/${ma_jobs_test}_test.cpp")
    target_link_libraries(test_${ma_jobs_test} PRIVATE ma_jobs)
    target_include_directories(test_${ma_jobs_test} PRIVATE "${MACANDREAS_REPO_ROOT}/tests")
    target_compile_options(test_${ma_jobs_test} PRIVATE -Wall -Wextra)
    add_test(NAME jobs.${ma_jobs_test} COMMAND test_${ma_jobs_test})
endforeach()
