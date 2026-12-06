# Energy layer build rules (T13a). The orchestrator wires this with one line at
# the end of host/CMakeLists.txt:
#   include(src/platform/energy.cmake)
# (path relative to host/CMakeLists.txt; CMAKE_CURRENT_LIST_DIR keeps it robust).
target_sources(sa-host-core PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/energy_policy.cpp")
if(ANDROID)
    target_sources(sa-host-core PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/energy_android.cpp")
endif()
