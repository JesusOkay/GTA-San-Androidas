// Stage 1 renderer skeleton (docs/modern/02-vulkan-backend.md, task 1).
//
// Implements the Renderer interface. Selected at runtime with
// MA_RENDERER=vulkan once the orchestrator wires the one-liner in
// Renderer::create_platform (NOT done here; see the report).
#pragma once

#include "gfx/renderer.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace ma::gfx {

// Full Vulkan backend; null when Vulkan is unavailable (the caller falls
// back to GLES/ANGLE). Never aborts.
std::unique_ptr<Renderer> create_vulkan(const PresentOptions& options);

// Test hooks for tests/gfx/vk_backend_test.cpp (offscreen mode only):
// snapshot copies the last presented offscreen frame (BGRA, w*h*4).
bool vk_test_snapshot(const Renderer* r, std::vector<uint8_t>& out, uint32_t& w, uint32_t& h);
// Validation-layer error count (debug builds / MA_VK_VALIDATION=1).
int vk_test_validation_errors(const Renderer* r);
// Which temporal upscaler produced the last upscale_temporal() frame
// (ArmAsr only when the ASR dispatch itself succeeded).
Renderer::TemporalAlgo vk_test_last_temporal_algo(const Renderer* r);
// Device created with Arm ASR's shader features (fp16 + quad + extTypes + fragStores).
bool vk_test_asr_features(const Renderer* r);

// Ring-reuse bookkeeping (renderer_vulkan.cpp). A submit's ring footprint is
// the circular span from the previous close to this one; it may cross a lap
// boundary when a frame's uploads wrap the ring. A later write must wait for
// every in-flight span whose slice at the write's lap intersects the write
// (a single end offset cannot describe a wrapped submit: the pre-wrap high
// region stays live while `end` already points low again).
struct RingSpan {
    size_t start = 0;
    size_t end = 0;
    uint64_t start_lap = 0;
    uint64_t end_lap = 0;
};
// True when the write [at, at+bytes) at `lap` intersects the span's slice at
// that lap. Pure logic, unit-tested in tests/gfx/vk_ring_test.cpp.
bool ring_span_overlaps(const RingSpan& span, uint64_t lap, size_t at, size_t bytes, size_t ring_size);

}  // namespace ma::gfx
