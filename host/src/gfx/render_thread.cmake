# T5 library part: adds the render thread + command queue to sa-host-core.
# Registered by the orchestrator with one line in host/CMakeLists.txt:
#   include(${CMAKE_SOURCE_DIR}/host/src/gfx/render_thread.cmake)
# (cmd_queue.cpp is included here too: T1's fragment was never registered in
# the host library, and the render thread needs it.)
if(TARGET sa-host-core)
  get_filename_component(_render_thread_repo_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
  target_sources(sa-host-core PRIVATE ${_render_thread_repo_root}/host/src/gfx/render_thread.cpp
                                      ${_render_thread_repo_root}/host/src/gfx/cmd_queue.cpp)
endif()
