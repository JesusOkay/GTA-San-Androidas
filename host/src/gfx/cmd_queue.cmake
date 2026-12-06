# T1 library part: adds the command queue to sa-host-core.
# Registered by the orchestrator with one line in host/CMakeLists.txt:
#   include(${CMAKE_SOURCE_DIR}/host/src/gfx/cmd_queue.cmake)
# (T5 wires d3d9.cpp to it; this fragment only compiles it in.)
if(TARGET sa-host-core)
  get_filename_component(_cmd_queue_repo_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
  target_sources(sa-host-core PRIVATE ${_cmd_queue_repo_root}/host/src/gfx/cmd_queue.cpp)
endif()
