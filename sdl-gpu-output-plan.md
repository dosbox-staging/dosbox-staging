# SDL GPU output — plan

Temporary working notes for the `vv/sdl-gpu-output` branch. Delete before
merging.

## Goal

A new graphics output, `output = sdlgpu`, side-by-side with the existing
OpenGL output, built on the SDL GPU API.

- Windows: Direct3D 12
- Linux: Vulkan
- macOS: Metal

## Dependencies on other work

- Based on `jn/video-refactoring` (WIP). That branch reshapes the
  `RenderBackend` interface (e.g., `UploadFrame()` replaces
  `StartFrame()`/`EndFrame()`/`PrepareFrame()`).
- Check it frequently for changes and adapt our work to them.
- This branch cannot be merged before `jn/video-refactoring` is.

## Workflow

- Branch lives on `origin` as `vv/sdl-gpu-output` and tracks it as its
  upstream; day-to-day work is plain commit, push and pull.
- Rebase onto `jn/video-refactoring` only occasionally, when it has changes
  we need or that conflict with ours. Only that push needs
  `git push --force-with-lease`.
- Every commit must compile on its own (project rule).

## Settled decisions

### Output

- Implemented as `SdlGpuRenderer : RenderBackend`.
- `opengl` stays the default; `sdlgpu` is opt-in.
- Fallback chain on initialisation failure (GPU device can't be created, or
  a bundled shader fails to compile): `sdlgpu` → `opengl` → `texture`.
  Each fallback writes a warning to the log, naming the output that failed
  and the one used instead.
- Full feature parity with the OpenGL output before the upstream PR: every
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
- A shader that fails to load on `sdlgpu` (a broken or OpenGL GLSL custom
  shader) goes through the existing shader fallback in `render.cpp`
  (`set_fallback_shader_or_exit()`), as on `opengl` today: an on-screen
  warning, then the default shader, then `sharp`.
- The `#version` line can't tell the dialects apart: Vulkan GLSL is valid with
  any `#version 140` or higher and is selected by compiler mode, not version.
- All bundled shaders are converted to Vulkan GLSL once; that is their single
  source of truth.
- The `opengl` output runs Vulkan GLSL shaders by cross-compiling them to
  GLSL 330 at runtime; their parameters live in a uniform block, set via
  reflected offsets. `Shader` hides which mechanism is used, so callers keep
  setting parameters by name.
- Shaders are compiled at runtime, so custom user shaders and the
  reload-shader hotkey work. Compiled shaders are cached on disk and reused
  on later runs (see Shader cache).
- Runtime pipelines (glslang and SPIRV-Cross linked as libraries):
  - Vulkan: glslang → SPIR-V
  - Metal: glslang → SPIR-V → SPIRV-Cross → MSL source, compiled by SDL via
    the system Metal framework
  - D3D12: glslang → SPIR-V → SPIRV-Cross → HLSL (SM 6.0) → DXC → DXIL
  - OpenGL: glslang → SPIR-V → SPIRV-Cross → GLSL 330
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

### Shader cache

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

- glslang and SPIRV-Cross are required on all platforms (the `opengl` output
  needs them for the bundled shaders). Linux packagers can use the system
  packages.
- Link only the SPIRV-Cross modules each platform needs: `glsl` everywhere
  (OpenGL output), plus `hlsl` on Windows and `msl` on macOS. HLSL and MSL
  build on top of GLSL, so GLSL comes at no extra cost there.
- On Windows, DOSBox Staging comes with DXC's `dxcompiler.dll` (LLVM/NCSA
  licence). GPUs without Shader Model 6.0 fall back to `opengl`.
- Measured size added to the executable (all built with MSVC x64 Release,
  static CRT, Dec 2026; GCC and Clang builds on Linux and macOS will differ
  somewhat):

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
  type, uniform block size, sampler bindings/counts). Used by both renderers
  and the unit tests.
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

### Testing

- Unit tests prove that every bundled shader compiles for every target the
  platform supports, and run on CI (all three CI platforms already run
  `ctest`). Compile-only, down to each platform's native format:
  - All platforms: glslang → SPIR-V (validated with `spirv-val`), then
    SPIRV-Cross output for every target the platform links.
  - Windows: HLSL → DXC → DXIL.
  - macOS: MSL compiled by the Metal framework, on the runner's virtual GPU
    (experiment 2).
  - Negative cases: a broken shader and an OpenGL-dialect shader on `sdlgpu`
    fail with the expected errors.
- Pipeline tests (from step 5): for every bundled shader, create the SDL GPU
  device and graphics pipeline, and draw one frame into an offscreen texture.
  No window is needed. This catches shaders the GPU driver rejects even
  though they compile (e.g., unsigned DXIL). They run on CI on all three
  platforms:
  - Windows: WARP, Direct3D 12's software driver, part of Windows. The CI
    runners have no GPU, so SDL picks WARP ("Microsoft Basic Render Driver")
    and creates a D3D12 device with no window (confirmed in experiment 4).
  - Linux: lavapipe, Mesa's software Vulkan driver. Add `mesa-vulkan-drivers`
    to `extras/linux/ubuntu-24.04-packages.txt`, and run the tests with
    `SDL_VIDEO_DRIVER=offscreen` (SDL's offscreen video driver supports
    Vulkan). Leave SDL's `REQUIRE_HARDWARE_ACCELERATION` option off, so
    lavapipe is accepted.
  - macOS: the runner's virtual GPU, "Apple Paravirtual device" (Mac2 GPU
    family, which is all SDL's Metal backend requires). Both macOS CI jobs
    run on `macos-26-arm64`
    virtual machines: x86_64 is cross-compiled there and its tests run under
    Rosetta.
- Bundled shaders converted to Vulkan GLSL must look identical on `opengl`
  (screenshot comparison before/after). Allow a difference of 1 per colour
  channel: on the macOS CI software renderer a few pixels of `crt-hyllian`
  came out 1 level off (experiment 3); NVIDIA and Mesa matched exactly.
- Testing by hand on real GPUs before each upstream PR, on whatever hardware
  the team has, and asking for testers in the PR for the rest:
  - Windows: NVIDIA (RTX 5080 available), AMD, Intel
  - Linux: Mesa (AMD, Intel), NVIDIA (RTX 5080 on Arch available)
  - macOS: Apple silicon (M3 MacBook Pro available); Intel Mac if someone on
    the team has one

### Implementation notes (defaults, no decision needed)

- Load DXC with `LoadLibrary` the first time `sdlgpu` compiles a shader, so
  `opengl` users never load it. If the DLL is missing or broken, fall back to
  `opengl` with a log warning (see Output).
- Windows packaging (zip and installer) must include `dxcompiler.dll` and
  exclude `dxil.dll`.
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
- First-run cost of our compile steps for `crt-hyllian` (glslang +
  SPIRV-Cross, both stages, experiment 3): about 20–50 ms cold and under
  10 ms warm on every platform. On Windows, loading DXC took about 0.1 s
  and DXC adds about 30 ms per shader on every compile, which the shader
  cache removes. On macOS the first Metal compile of a shader took about
  1.2 s on the CI virtual GPU. macOS keeps compiled shaders on disk, across
  runs, restarts and rebuilds of the program (measured on an M3 MacBook Pro:
  0.0 ms after a restart), so only the first run with a new shader pays it.
- Add glslang (BSD/MIT/Apache-2.0) and SPIRV-Cross (Apache-2.0) to `LICENSE`.
  `licenses/` has no `Apache-2.0.txt` yet, even though `glad` uses it, so
  add one. Apache-2.0 is not new to the project, and `mverb` (GPL-3.0)
  already makes the binaries effectively GPLv3.
- Add `dxcompiler.dll` to the "Bundled Binaries Licenses" section of
  `LICENSE` (Windows only, with a link to the source). Its licence is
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
     readback still worked; frame upload on such runtimes gets checked in
     the pipeline tests and by hand.

## Steps

Every commit compiles and the app works at every step. Both PRs wait for
`jn/video-refactoring` to be merged. Keep this list in sync with the
progress list in the draft PR's description.

### PR 1: `opengl` runs Vulkan GLSL shaders

No change users should see.

- [ ] 1. Dependencies, `ShaderCompiler`, CI compile tests
- [ ] 2. `opengl` accepts `#pragma dialect vulkan` shaders; one bundled shader
      converted to prove it
- [ ] 3. Convert the remaining bundled shaders (screenshot checks)
- [ ] 4. Shader cache on disk

### PR 2: the `sdlgpu` output

- [ ] 5. `SdlGpuRenderer` basics: device, swapchain, frame upload, single pass,
      `output = sdlgpu`, fallback chain, pipeline tests on CI
- [ ] 6. Multi-pass and internal passes, presets, shader reload
- [ ] 7. Post-shader readback (screenshots), vsync, colour space
- [ ] 8. Key mapper
- [ ] 9. User manual: `output = sdlgpu`, shader conversion guide

## Open questions

None.
