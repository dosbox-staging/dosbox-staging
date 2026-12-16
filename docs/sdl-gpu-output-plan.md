# SDL GPU output — plan

The plan and progress of the SDL GPU output. It stays in the repo and is
updated as the work goes on. How the code works is described in the design
docs (see Documentation).

## Goal

A new graphics output, `output = sdlgpu`, side-by-side with the existing
OpenGL output, built on the SDL GPU API.

- Windows: Direct3D 12, or Vulkan
- Linux: Vulkan
- macOS: Metal

## Dependencies on other work

- Based on `jn/video-refactoring` (WIP). That branch reshapes the
  `RenderBackend` interface (e.g., `UploadFrame()` replaces
  `StartFrame()`/`EndFrame()`/`PrepareFrame()`).
- Check it frequently for changes and adapt our work to them.
- None of our PRs can be merged before `jn/video-refactoring` is.

## Workflow

- Progress is tracked in the description of draft PR #5212 (PR 1), whose
  checklist matches the Steps below.
- One branch per PR, each based on the previous one, so each PR shows only
  its own commits:

  | PR | Branch                 | Base                                    |
  |----|------------------------|-----------------------------------------|
  | 1  | `vv/sdl-gpu-output`    | `jn/video-refactoring`, later `main`    |
  | 2  | `vv/sdl-gpu-output-2`  | `vv/sdl-gpu-output`                     |
  | 3  | `vv/sdl-gpu-output-3`  | `vv/sdl-gpu-output-2`                   |
  | 4  | `vv/sdl-gpu-output-4`  | `vv/sdl-gpu-output-3`                   |
  | 5  | `vv/sdl-gpu-output-5`  | `vv/sdl-gpu-output-4`                   |

- Each branch tracks its namesake on `origin`; day-to-day work is plain
  commit, push and pull.
- Each PR ticks its own steps in this plan and updates the design docs, in
  its own branch.
- Rebase onto `jn/video-refactoring` only occasionally, when it has changes
  we need or that conflict with ours. Rebase the top branch with
  `git rebase --update-refs` (on by default in this clone via
  `rebase.updateRefs`), which moves every branch below it too, then push each
  branch with `git push --force-with-lease`.
- The repo merges by rebase and deletes merged branches. When a PR merges,
  GitHub moves the next PR's base to `main`; then run
  `git rebase origin/main` on the next branch once (git skips the commits
  already on `main`) and force-push the chain.
- Every commit must compile on its own (project rule).

## Settled decisions

### Output

- Implemented as `SdlGpuRenderer : RenderBackend`.
- `opengl` stays the default; `sdlgpu` is opt-in.
- A new setting picks the GPU driver: `[sdl] gpu_driver = auto`.
  - `auto`: Direct3D 12 on Windows, Vulkan on Linux, Metal on macOS.
  - `direct3d12` (Windows), `vulkan` (Windows and Linux), `metal` (macOS).
  - Each platform lists only its own values.
- Fallback chain on initialisation failure (GPU device can't be created, or
  a bundled shader fails to load): `sdlgpu` → `opengl` → `texture`. Each
  fallback writes a warning to the log, naming the output that failed and the
  one used instead.
- Full feature parity with the OpenGL output by the end of PR 3: every
  `RenderBackend` feature (multi-pass shaders, internal passes, post-shader
  readback, vsync, colour space, auto shader switching) plus the key mapper.
- The debugger keeps its own SDL GPU device.

### Shaders

- Two shader dialects:
  - **Vulkan GLSL**: marked with `#pragma dialect vulkan`. Works on both
    outputs.
  - **OpenGL GLSL**: no marker (today's format). Works on the `opengl` output
    only, loaded exactly as today; rejected on `sdlgpu` with a clear error
    pointing to the conversion guide in the user manual.
- A shader that fails to load on `sdlgpu` goes through the existing shader
  fallback in `render.cpp` (`set_fallback_shader_or_exit()`), as on `opengl`
  today: an on-screen warning, then the default shader, then `sharp`.
- The `#version` line can't tell the dialects apart: Vulkan GLSL is valid with
  any `#version 140` or higher and is selected by compiler mode, not version.
- All bundled shaders are converted to Vulkan GLSL once; that is their single
  source of truth.
- Bundled shaders are compiled at build time (PR 1). A build step runs the
  `shader_compiler` tool on every bundled shader and writes each target the
  platform uses, plus the reflection data. The output files are copied into
  the resources folder next to the `.glsl` sources. A shader that fails to
  compile fails the build.
- Shaders are also compiled at runtime from PR 4, so custom Vulkan GLSL
  shaders and the reload-shader hotkey work on both outputs. Those compiled
  shaders are cached on disk from PR 5 (see Shader cache).
- Compile chains, the same at build time and at runtime:
  - Vulkan (Windows and Linux): glslang → SPIR-V
  - Metal: glslang → SPIR-V → SPIRV-Cross → MSL source, compiled at runtime
    by SDL via the system Metal framework
  - D3D12: glslang → SPIR-V → SPIRV-Cross → HLSL (SM 6.0) → DXC → DXIL
  - OpenGL: glslang → SPIR-V → SPIRV-Cross → GLSL 330
- The `opengl` output runs Vulkan GLSL shaders as their GLSL 330 output;
  their parameters live in a uniform block, set via reflected offsets.
  `Shader` hides which mechanism is used, so callers keep setting parameters
  by name.
- The `.glsl` shader files stay in `resources/shaders/` as today, and their
  `#pragma` lines are still read when a shader is loaded.
- Shader authors write only what Vulkan GLSL requires; `ShaderCompiler`
  assigns descriptor sets, bindings and locations to match SDL GPU's layout.
  Converting an OpenGL GLSL shader takes two edits:
  1. Add `#pragma dialect vulkan`.
  2. Move the loose non-texture `uniform`s into one uniform block, declared
     once before `#if defined(VERTEX)` so both stages share it (any block
     name; parameters are found by member name). glslang links both stages
     as one program, and blocks with the same name or with shared members
     must match exactly across stages (experiment 3).
- One uniform block per shader, shared by both stages; both stages get the
  same bytes.

### Shader cache (PR 5)

- Covers shaders compiled at runtime (custom shaders and reloads). Bundled
  shaders are already compiled at build time.
- Lives in `<config dir>/cache/shaders/` (`get_config_dir()`), one file per
  shader and target.
- Each entry holds the shader source, the versions of glslang, SPIRV-Cross,
  DXC and `ShaderCompiler`, the compiled code for both stages, and the
  reflection data.
- All these versions are known at build time (DXC is the version we include
  with DOSBox Staging), so a cache hit doesn't need to load `dxcompiler.dll`.
- An entry is used only if its stored source and versions exactly match the
  current ones. Otherwise the shader is compiled and the entry overwritten.
  A damaged or unreadable entry counts as missing.
- Covers our compile steps (glslang, SPIRV-Cross, DXC). The GPU driver's own
  compile step is cached by the driver.

### Dependencies

- glslang and SPIRV-Cross are build tools on all platforms from PR 1, and
  are linked into the app from PR 4. Linux packagers can use the system
  packages.
- Link only the SPIRV-Cross modules each platform needs: `glsl` everywhere
  (OpenGL output), plus `hlsl` on Windows and `msl` on macOS. HLSL and MSL
  build on top of GLSL, so GLSL comes at no extra cost there.
- DXC (`directx-dxc` vcpkg port) is a build tool on Windows from PR 1. From
  PR 4, DOSBox Staging comes with DXC's `dxcompiler.dll` (LLVM/NCSA
  licence). GPUs without Shader Model 6.0 fall back to `opengl`.
- SDL3 gets its `vulkan` feature on Windows too.
- PRs 1–3 add only the compiled bundled shader files to the release. From
  PR 4, measured size added to the executable (all built with MSVC x64
  Release, static CRT, Dec 2026; GCC and Clang builds on Linux and macOS will
  differ somewhat):

  | Platform | What                                 | Size added               |
  |----------|--------------------------------------|--------------------------|
  | Linux    | glslang + SPIRV-Cross GLSL           | +3.2 MB                  |
  | Windows  | glslang + SPIRV-Cross GLSL, HLSL     | +3.5 MB                  |
  | Windows  | `dxcompiler.dll` (separate file)     | +18.0 MB (8.0 MB zipped) |
  | macOS    | glslang + SPIRV-Cross GLSL, MSL      | +4.0 MB                  |

### Code structure

- `ShaderCompiler` (new, `src/gui/render/`): pure module, no OpenGL or SDL.
  Input: Vulkan GLSL source + stage + target (SPIR-V, MSL, HLSL→DXIL,
  GLSL 330). Output: compiled code + reflection (parameter name → offset and
  type, uniform block size, sampler bindings/counts).
- `shader_compiler` (new CMake target): a small command-line tool built from
  `ShaderCompiler`, run during the build on the bundled shaders. From PR 4
  the app links the same `ShaderCompiler`, so both paths share one compiler.
- `ShaderPipeline` is split into an API-neutral pass plan (pass order, output
  sizes, input wiring, parameter values) and a thin per-renderer executor.
- Done on this branch; conflicts with `jn/video-refactoring` (which reshapes
  `shader_pipeline.*` and `opengl_renderer.cpp`) are absorbed at each rebase.

### Key mapper

- Under `sdlgpu`, the mapper keeps its current drawing code, on an SDL
  renderer created with `SDL_CreateGPURenderer(our_device, window)` (SDL
  3.4+) on the window our device already claimed (experiment 1).
- Opening the mapper: `SDL_WaitForGPUIdle()`, then create the renderer.
  Closing it: `SDL_DestroyRenderer()`; the window stays claimed by our device.
- Creating the renderer changes our device's swapchain settings (SDR,
  vsync, one frame in flight), and destroying it doesn't restore them. After
  closing the mapper, re-apply ours with `SDL_SetGPUSwapchainParameters()`
  and `SDL_SetGPUAllowedFramesInFlight()`.

### Documentation

- This plan, kept in `docs/` and updated as the work goes on. Its step
  checklist matches the one in the description of draft PR #5212.
- Design docs in `docs/`, in the style of `docs/fpu-80bit.md` (#5155). PR 1
  writes them for the code as it is then; every later PR updates them along
  with its code:
  - `docs/render-pipeline.md`: how a frame goes from the emulated video card
    to the screen on each output: `RenderBackend`, the shader passes and the
    fallback chain, with Mermaid diagrams.
  - `docs/shader-compilation.md`: the two dialects, the compile chains at
    build time and at runtime, the shared uniform block and reflection, and
    the shader cache.
- User manual: `output = sdlgpu` and `gpu_driver` (PR 3), and the shader
  conversion guide (PR 4).

### Testing

- The build compiles every bundled shader for every target the platform uses
  (DXC included on Windows), so CI fails on any shader that doesn't compile.
- macOS CI: a unit test has the Metal framework compile the generated MSL of
  every bundled shader, with no drawing, on the runner's virtual GPU
  (experiment 2). MSL is the only target compiled to its final form at
  runtime.
- PR 4: unit tests for the runtime compiler, including a broken shader and an
  OpenGL GLSL shader on `sdlgpu` failing with the expected errors.
- Testing by hand whenever shaders change: converted shaders must look
  identical on `opengl` (screenshot comparison before/after). Allow a
  difference of 1 per colour channel: on the macOS CI software renderer a few
  pixels of `crt-hyllian` came out 1 level off (experiment 3); NVIDIA and
  Mesa matched exactly.
- Testing by hand on real GPUs before each upstream PR, on whatever hardware
  the team has, and asking for testers in the PR for the rest:
  - Windows: NVIDIA (RTX 5080 available), AMD, Intel; Direct3D 12 and Vulkan
  - Linux: Mesa (AMD, Intel), NVIDIA (RTX 5080 on Arch available)
  - macOS: Apple silicon (M3 MacBook Pro available); Intel Mac if someone on
    the team has one

### Implementation notes (defaults, no decision needed)

- The build-time `shader_compiler` on Windows loads `dxcompiler.dll` from the
  `directx-dxc` port.
- When the build cross-compiles (the macOS x86_64 job runs on arm64), the
  tool is built for the target and runs under Rosetta.
- From PR 4, load DXC with `LoadLibrary` the first time a shader is compiled
  at runtime for D3D12, so other users never load it. If the DLL is missing
  or broken, that shader fails to load and goes through the shader fallback.
- From PR 4, Windows packaging (zip and installer) must include
  `dxcompiler.dll` and exclude `dxil.dll`.
- macOS deployment target is 12.0: set SPIRV-Cross's MSL version to match.
- macOS OpenGL stops at 4.1, so `GL_ARB_shading_language_420pack` is missing
  there. Turn off SPIRV-Cross's 420pack option for the GLSL 330 output on all
  platforms (with it on, SPIRV-Cross still writes `binding` qualifiers and
  macOS fails to compile them). The OpenGL renderer binds samplers and the
  uniform block by name.
- Size the OpenGL uniform buffer from `GL_UNIFORM_BLOCK_DATA_SIZE`, or the
  reflected size rounded up to 16 bytes: std140 padding made `crt-hyllian`'s
  68-byte block 80 bytes. The reflected member offsets matched GL's.
- Vertex outputs and fragment inputs must get matching locations: compile
  both stages in one glslang program and call
  `mapIO(program.getGlslIoResolver(EShLangVertex), GetGlslIoMapper())`, so
  they are matched by name. Plain `mapIO()` matches them by declaration
  order.
- Assign SDL GPU's descriptor sets by patching the set and binding words in
  the SPIR-V after glslang generates it (positions from SPIRV-Cross's
  `get_binary_offset_for_decoration()`; about 0.2 ms). glslang has no option
  for a per-resource-type set.
- `ShaderPragmaParser` needs a `dialect` case; today `#pragma dialect vulkan`
  makes it fail. glslang ignores our custom `#pragma` lines.
- Runtime compile cost (PR 4) for `crt-hyllian` (glslang + SPIRV-Cross, both
  stages, experiment 3): about 20–50 ms cold and under 10 ms warm on every
  platform. On Windows, loading DXC took about 0.1 s and DXC adds about
  30 ms per shader on every compile, which the shader cache removes.
- On macOS the first Metal compile of a shader took about 1.2 s on the CI
  virtual GPU. macOS keeps compiled shaders on disk, across runs, restarts
  and rebuilds of the program (measured on an M3 MacBook Pro: 0.0 ms after a
  restart), so only the first run with a new shader pays it.
- From PR 4, add glslang (BSD/MIT/Apache-2.0) and SPIRV-Cross (Apache-2.0) to
  `LICENSE`. `licenses/` has no `Apache-2.0.txt` yet, even though `glad` uses
  it, so add one. Apache-2.0 is not new to the project, and `mverb` (GPL-3.0)
  already makes the binaries effectively GPLv3.
- From PR 4, add `dxcompiler.dll` to the "Bundled Binaries Licenses" section
  of `LICENSE` (Windows only, with a link to the source). Its licence is
  University of Illinois/NCSA: permissive, BSD-like and GPL-compatible. Its
  only condition is that its copyright notice and disclaimer come with the
  DLL. (The licence table in DXC's release notes assigns LICENSE-LLVM to
  every file except `d3d12shader.h`, which is MIT.)
  - Add DXC's own `LICENSE.TXT` and `ThirdPartyNotices.txt` under
    `licenses/` (their exact text is required) and list them in the licence
    bundle in `CMakeLists.txt`.
  - `ThirdPartyNotices.txt` covers LLVM, Clang, OpenBSD regex and the
    `lib\Headers` files (MIT). The DLL also links SPIRV-Tools (Apache-2.0)
    and DirectX-Headers (MIT) from DXC's submodules. All are permissive.
- From the `directx-dxc` port, use only the include directory: its
  `Microsoft::DirectXShaderCompiler` CMake target depends on
  `Microsoft::DXIL`, which would add `dxil.dll` to the runtime files.

## Experiments (throwaway code, before step 1)

1. Done (Dec 2026): `SDL_CreateGPURenderer()` works on a window our GPU
   device has already claimed, on D3D12, Vulkan and Metal (see Key mapper).
   - SDL counts claims per device, so the renderer sharing our device can
     claim the window again, and destroying it leaves our claim in place.
   - Passed locally on an RTX 5080 (D3D12 and Vulkan), and on CI on WARP,
     lavapipe (Xvfb) and the macOS runner's virtual GPU: the mapper's
     rects and debug text read back correctly, and our own frames drew
     correctly after the mapper closed.
2. Done (Dec 2026): the `macos-26` runner has a usable Metal device, natively
   and under Rosetta.
   - One device, "Apple Paravirtual device" (Mac2; no Apple7/Apple8 families,
     which only gate texture formats we don't use).
   - MSL 2.4 compiles (vertex + fragment with texture, sampler and uniform
     buffer), a broken shader is rejected, the pipeline builds, and an
     offscreen draw reads back with every pixel correct, on arm64 and x86_64.
   - The first MSL compile in a fresh process took 0.6 s; the Metal framework
     caches compiled MSL, so repeats took 0.1 ms.
3. Done (Dec 2026): `crt-hyllian` converted to Vulkan GLSL compiles to
   SPIR-V, GLSL 330, HLSL 6.0 → DXIL and MSL 2.4 on every platform, and the
   native compilers accept it (DXC with `dxcompiler.dll` alone; Metal on
   the macOS runner).
   - On `opengl` the GLSL 330 output renders the same as the original:
     identical on an RTX 5080 and on Mesa llvmpipe, and within 1 level in
     6 pixels on the macOS software renderer.
   - Findings are recorded in Shaders (the shared uniform block) and in
     Implementation notes (420pack, uniform buffer size, `mapIO`, set
     patching, the pragma parser and compile times).
4. Done (Dec 2026): D3D12 accepts DXIL from `dxcompiler.dll` alone.
   - DXC 1.9 with no `dxil.dll` present, compiling `vs_6_0`/`ps_6_0`: the
     container hash is filled in and `dxil.dll` is never loaded.
   - `CreateGraphicsPipelineState` succeeds on an RTX 5080 and on WARP
     (Windows 11 24H2). Unvalidated DXIL (`-Vd`, zero hash) fails with
     `E_INVALIDARG` on both, so the signature is checked and we pass it.
   - Same result on the `windows-2022` (Server 2022, build 20348) and
     `windows-2025-vs2026` (Server 2025, build 26100) runners, on WARP.
     There SDL also created a D3D12 device with no window, built a pipeline
     from our DXIL and drew into an offscreen texture with correct pixels.
     `dxil.dll` was never loaded.
   - WARP on Server 2022 goes up to Shader Model 6.2; we compile for 6.0.
   - On Server 2022 SDL warns that `UnrestrictedBufferTextureCopyPitch` is
     unsupported (older D3D12 runtimes, as on Windows 10). The offscreen
     readback still worked; frame upload on such runtimes gets checked by
     hand.

## Steps

Every commit compiles and the app works at every step. All PRs wait for
`jn/video-refactoring` to be merged. Keep this list in sync with the
checklist in the description of draft PR #5212.

### PR 1: bundled shaders in Vulkan GLSL, compiled at build time (#5212)

No change users should see.

- [ ] 1. `ShaderCompiler` and the `shader_compiler` build tool; glslang,
      SPIRV-Cross and DXC as build dependencies; macOS CI check of the MSL
- [ ] 2. `opengl` runs Vulkan GLSL shaders from their compiled GLSL 330; one
      bundled shader converted to prove it
- [ ] 3. Convert the remaining bundled shaders (screenshot checks by hand)
- [ ] 4. Design docs: render pipeline and shader compilation

### PR 2: the `sdlgpu` output

- [ ] 5. `SdlGpuRenderer` basics: device, swapchain, frame upload, single
      pass, `output = sdlgpu`, fallback chain
- [ ] 6. `gpu_driver` setting; Vulkan on Windows

### PR 3: `sdlgpu` at parity with `opengl`

- [ ] 7. Multi-pass and internal passes, presets, auto shader switching
- [ ] 8. Post-shader readback (screenshots), vsync, colour space
- [ ] 9. Key mapper
- [ ] 10. User manual: `output = sdlgpu`, `gpu_driver`

### PR 4: shaders compiled at runtime

- [ ] 11. `ShaderCompiler` linked into the app: custom Vulkan GLSL shaders and
      shader reload on both outputs; `dxcompiler.dll` and licences
- [ ] 12. Unit tests for the runtime compiler
- [ ] 13. User manual: shader conversion guide

### PR 5: shader cache

- [ ] 14. Shader cache on disk

## Open questions

None.
