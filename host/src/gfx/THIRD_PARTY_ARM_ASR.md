# Arm Accuracy Super Resolution (Arm ASR)

This product uses source code from:

- arm/accuracy-super-resolution-generic-library,
  pinned commit `0501f490bd9946a2e1806b5363d7ab8a9a6a5e0a`
  (v25.06, an AMD FSR 2.2.2 fork optimized for mobile),
  copyright (c) 2023 Advanced Micro Devices, Inc. and
  copyright (c) 2024-2025 Arm Limited,
  licensed under the MIT License
  (https://github.com/arm/accuracy-super-resolution-generic-library).

What is used and how it is built (`host/src/gfx/vk/arm_asr.cmake`):

1. `ma_arm_asr` static library: the upstream `ffxm_fsr2` component, its
   shared/VK-backend sources and the prebuilt 16-bit SPIR-V shader blobs
   (`ffxm_fsr2_shaderblobs.cpp`, registered with `FFXM_FSR=1`; without it
   every blob is empty and pipeline creation fails or crashes in the driver). Only the built-in
   Vulkan standalone backend is used; no volk (device functions come from
   vkGetDeviceProcAddr; the few direct calls resolve to the host's
   `vk_loader.cpp` shim on Android).
2. Fetched at the pinned tarball with a pinned SHA256; a local checkout of
   the same commit works via
   `FETCHCONTENT_SOURCE_DIR_MA_ARM_ASR_SRC`. Upstream is never edited in
   `build/_deps`: the one source fix lives in `arm_asr_patch.cmake`
   (`cmake -P`, fails loudly if its anchor disappears).
3. Patched (desktop-only; Android builds skip the filter it relaxes):
   `ffxm_vk.cpp::findMemoryTypeIndex` rejected every memory type on
   unified-memory devices (lavapipe in CI, integrated GPUs) because none
   is host-invisible device-local. The patch also accepts a host-visible
   device-local type instead of failing context creation.

Consumed only by the Vulkan backend (`upscale.mode=armasr`; GLES keeps
falling back to SGSR2). The host feeds it the same camera motion vectors
as SGSR2 plus an R32F copy of the depth buffer (ASR needs float depth);
see `VulkanRenderer::upscale_asr` in `host/src/gfx/vk/renderer_vulkan.cpp`.

MIT License text (Arm/AMD):

> Copyright  © 2023 Advanced Micro Devices, Inc.
> Copyright  © 2024-2025 Arm Limited.
>
> Permission is hereby granted, free of charge, to any person obtaining a copy
> of this software and associated documentation files (the "Software"), to deal
> in the Software without restriction, including without limitation the rights
> to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
> copies of the Software, and to permit persons to whom the Software is
> furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all
> copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
> IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
> FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
> LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
> SOFTWARE.
