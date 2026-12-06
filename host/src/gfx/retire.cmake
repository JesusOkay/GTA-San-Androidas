# T2 library part: adds the retire list to sa-host-core.
# Registered by the orchestrator with one line in host/CMakeLists.txt:
#   include(${CMAKE_SOURCE_DIR}/host/src/gfx/retire.cmake)
# (T5 wires d3d9.cpp's producer side to it; this fragment only compiles it in.)
if(TARGET sa-host-core)
  get_filename_component(_retire_repo_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
  target_sources(sa-host-core PRIVATE ${_retire_repo_root}/host/src/gfx/retire.cpp)
endif()
