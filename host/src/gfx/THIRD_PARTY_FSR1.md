# AMD FidelityFX Super Resolution 1 (FSR 1) — EASU/RCAS scalar ports

This product uses shader code derived from:

- FidelityFX FSR (`ffx_fsr1.h`, EASU + RCAS algorithm), copyright (c) 2021
  Advanced Micro Devices, Inc., licensed under the MIT License
  (https://github.com/GPUOpen-Effects/FidelityFX-FSR).
- The scalar Shader-Model-3 ports in Akionka/gta-sa-fsr
  (`src/shaders.rs`), MIT (c) Akionka, which this port mirrors operation
  for operation (see `docs/modern/04-spatial-upscalers.md` §2a).

MIT License text (AMD):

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
