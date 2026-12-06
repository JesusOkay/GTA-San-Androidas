# Snapdragon Game Super Resolution v2 (SGSR2)

This product uses shader code derived from:

- SnapdragonGameStudios/snapdragon-gsr,
  `sgsr/v2/include/glsl_2_pass_fs/sgsr2_convert.fs` and
  `sgsr/v2/include/glsl_2_pass_fs/sgsr2_upscale.fs`,
  copyright (c) 2024 Qualcomm Innovation Center, Inc.,
  licensed under the BSD-3-Clause License
  (https://github.com/SnapdragonGameStudios/snapdragon-gsr).

Only the mobile 2-pass fragment-shader variant is used (3-pass and compute
variants need an opaque-only scene stream / compute pipelines this port does
not have; per Qualcomm's own table the CS variants are slower on tile GPUs).
The vertex shader is not used: both backends reuse their existing fullscreen
quad (the vendor VS only forwards position/UV attributes).

Adaptations in `host/src/gfx/upscale_shaders.hpp` (`kSgsr2ConvertBody`,
`kSgsr2UpscaleBody`, mechanical only, no algorithmic change):

1. `params.` struct access renamed to `P_` globals (`params.renderSize` ->
   `P_renderSize`), because GLES uses plain uniforms and Vulkan uses a
   packed push-constant block instead of the vendor UBO.
2. `layout(set = 0, binding = N)` qualifiers removed; each backend's
   preamble declares its own samplers (`T_depth`, `T_vel`, `T_motion`,
   `T_color`, `T_prev`) on its own set/binding/unit scheme.
3. `texCoord` (location 0 input) mapped to the quad's `v_uv` varying.
4. `REQUEST_NDC_Y_UP` baked ON (both backends store D3D rows top-first and
   use D3D-style NDC: y up, depth [0,1] non-reversed).
5. `precision` statements kept as authored (mediump math, highp UV/params).

BSD-3-Clause License text (Qualcomm):

> Redistribution and use in source and binary forms, with or without
> modification, are permitted provided that the following conditions are met:
>
> 1. Redistributions of source code must retain the above copyright notice,
>    this list of conditions and the following disclaimer.
>
> 2. Redistributions in binary form must reproduce the above copyright notice,
>    this list of conditions and the following disclaimer in the documentation
>    and/or other materials provided with the distribution.
>
> 3. Neither the name of the copyright holder nor the names of its contributors
>    may be used to endorse or promote products derived from this software
>    without specific prior written permission.
>
> THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
> AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
> IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
> ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
> LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
> CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
> SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
> INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
> CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
> ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
> POSSIBILITY OF SUCH DAMAGE.
