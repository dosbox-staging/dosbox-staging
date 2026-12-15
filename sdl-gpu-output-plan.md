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

- Branch lives on `origin` as `vv/sdl-gpu-output`, no upstream configured.
- Rebase onto `jn/video-refactoring` as it moves; push with
  `git push --force-with-lease origin vv/sdl-gpu-output`.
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
  2. Move the loose non-texture `uniform`s into a single uniform block (any
     block name; parameters are found by member name).
- At most one uniform block per shader stage.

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

- Under `sdlgpu`, the mapper draws via `SDL_CreateGPURenderer()` (SDL 3.4+)
  on our GPU device. To verify with experiment 1.

### Testing

- Unit tests prove that every bundled shader compiles for every target the
  platform supports, and run on CI (all three CI platforms already run
  `ctest`). Compile-only, down to each platform's native format:
  - All platforms: glslang → SPIR-V (validated with `spirv-val`), then
    SPIRV-Cross output for every target the platform links.
  - Windows: HLSL → DXC → DXIL.
  - macOS: MSL compiled by the Metal framework (needs a Metal device on the
    CI runner, see experiment 2).
  - Negative cases: a broken shader and an OpenGL-dialect shader on `sdlgpu`
    fail with the expected errors.
- Pipeline tests (from step 5): for every bundled shader, create the SDL GPU
  device and graphics pipeline, and draw one frame into an offscreen texture.
  No window is needed. This catches shaders the GPU driver rejects even
  though they compile (e.g., unsigned DXIL). They run on CI on all three
  platforms:
  - Windows: WARP, Direct3D 12's software driver, part of Windows. The CI
    runners have no GPU, so SDL should pick WARP as the only adapter (to
    confirm in experiment 4).
  - Linux: lavapipe, Mesa's software Vulkan driver. Add `mesa-vulkan-drivers`
    to `extras/linux/ubuntu-24.04-packages.txt`, and run the tests with
    `SDL_VIDEO_DRIVER=offscreen` (SDL's offscreen video driver supports
    Vulkan). Leave SDL's `REQUIRE_HARDWARE_ACCELERATION` option off, so
    lavapipe is accepted.
  - macOS: Metal has no software driver, so the tests need the runner's
    virtual GPU (experiment 2). Both macOS CI jobs run on `macos-26-arm64`
    virtual machines: x86_64 is cross-compiled there and its tests run under
    Rosetta.
- Bundled shaders converted to Vulkan GLSL must look identical on `opengl`
  (screenshot comparison before/after).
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
  there and the generated GLSL 330 has no `binding` qualifiers. The OpenGL
  renderer binds samplers and the uniform block by name.
- Vertex outputs and fragment inputs must get matching locations: compile
  both stages in one glslang program so they are matched by name.
- Bundled shaders on `opengl` now go through glslang and SPIRV-Cross the
  first time they're loaded (before they're in the shader cache): measure
  that first-run cost in experiment 3.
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

1. Mapper: `SDL_CreateGPURenderer()` on a window already claimed by our
   GPU device.
2. Metal on CI: does the GitHub `macos-26` runner have a Metal device, for
   the MSL compile tests and the pipeline tests, natively and under Rosetta?
   (One CI run on a scratch branch.)
3. Convert `crt-hyllian` to Vulkan GLSL and compile it for all four targets.
   Run the GLSL 330 output in today's OpenGL renderer and check it looks
   identical to the original. Also confirms that
   glslang's automatic set/binding/location assignment works for us,
   including vertex→fragment location matching, and that our custom
   `#pragma` lines pass through glslang, and measures compile time.
4. Done (Dec 2026): D3D12 accepts DXIL from `dxcompiler.dll` alone.
   - DXC 1.9 with no `dxil.dll` present, compiling `vs_6_0`/`ps_6_0`: the
     container hash is filled in and `dxil.dll` is never loaded.
   - `CreateGraphicsPipelineState` succeeds on an RTX 5080 and on WARP
     (Windows 11 24H2). Unvalidated DXIL (`-Vd`, zero hash) fails with
     `E_INVALIDARG` on both, so the signature is checked and we pass it.
   - Still to check, in one CI run on a scratch branch: older D3D12
     runtimes (WARP on the `windows-2022` runner), and that SDL picks WARP
     on the `windows-2025-vs2026` runner used by our CI.

## Steps

Every commit compiles and the app works at every step.

1. Dependencies, `ShaderCompiler`, CI compile tests (no visible change)
2. `opengl` accepts `#pragma dialect vulkan` shaders; one bundled shader
   converted to prove it
3. Convert the remaining bundled shaders (screenshot checks)
4. Shader cache on disk
5. `SdlGpuRenderer` basics: device, swapchain, frame upload, single pass,
   `output = sdlgpu`, fallback chain, pipeline tests on CI
6. Multi-pass and internal passes, presets, shader reload
7. Post-shader readback (screenshots), vsync, colour space
8. Key mapper
9. User manual: `output = sdlgpu`, shader conversion guide

## Upstream PRs

Both wait for `jn/video-refactoring` to be merged.

- PR 1: steps 1–4 (OpenGL runs Vulkan GLSL; bundled shaders converted;
  shader cache)
- PR 2: steps 5–9 (the `sdlgpu` output)

## Open questions

None. The experiments may raise new ones.
