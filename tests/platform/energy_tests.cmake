# Energy policy tests (T13a, Linux/desktop only: the policy is pure C++ with no
# NDK dependency). The orchestrator wires this with one line in tests/CMakeLists.txt:
#   include(platform/energy_tests.cmake)
if(NOT TARGET test_energy_policy)
    add_executable(test_energy_policy
        "${CMAKE_CURRENT_LIST_DIR}/energy_policy_test.cpp"
        "${CMAKE_SOURCE_DIR}/host/src/platform/energy_policy.cpp")
    target_include_directories(test_energy_policy PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_SOURCE_DIR}/tests" "${CMAKE_SOURCE_DIR}/host/src")
    add_test(NAME platform.energy_policy COMMAND test_energy_policy)
endif()
