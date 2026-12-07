# cmake -P script run once by FetchContent after extracting Arm ASR (no
# external patch tool needed). Desktop-only fix: Android builds skip the
# filter it relaxes. Unified-memory devices (lavapipe in CI, integrated GPUs)
# expose only host-visible device-local types, which upstream's
# findMemoryTypeIndex rejects, failing context creation.
set(_f "src/backends/vk/ffxm_vk.cpp")
file(READ "${_f}" _src)
set(_anchor "    return bestCandidate;\n}\n\nVkBufferUsageFlags ffxmGetVKBufferUsageFlagsFromResourceUsage")
string(FIND "${_src}" "${_anchor}" _at)
if(_at EQUAL -1)
  message(FATAL_ERROR "arm_asr_patch: anchor not found in ${_f} (upstream changed?)")
endif()
set(_fix "    // MacAndreas: unified-memory devices expose only host-visible\n    // device-local types; take one instead of failing.\n    for (FfxmUInt32 i = 0; bestCandidate == UINT32_MAX && i < memProperties.memoryTypeCount; i++) {\n        if ((memRequirements.memoryTypeBits & (1 << i)) && (memProperties.memoryTypes[i].propertyFlags & requestedProperties)) {\n            bestCandidate = i;\n            outProperties = memProperties.memoryTypes[i].propertyFlags;\n        }\n    }\n\n")
string(REPLACE "${_anchor}" "${_fix}${_anchor}" _src "${_src}")
file(WRITE "${_f}" "${_src}")
