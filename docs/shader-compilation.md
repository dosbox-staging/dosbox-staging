# Shader compilation

The bundled shaders are written in Vulkan GLSL, the only source for every
target: GLSL 330, SPIR-V, DXIL and metallib. They're compiled ahead of time,
and the compiled files are checked in under `resources/shaders/compiled/`.
The `opengl` output runs a Vulkan GLSL shader from its compiled GLSL 330.

Custom shaders are OpenGL GLSL; on `opengl`, the graphics driver compiles
them.

For how to write a shader, see [writing-shaders.md](writing-shaders.md). For
where shaders run in a frame, see [render-pipeline.md](render-pipeline.md).


## Dialects

| Dialect     | Marker                   | Loaded on `opengl` from |
|-------------|--------------------------|-------------------------|
| Vulkan GLSL | `#pragma dialect vulkan` | Its compiled GLSL 330 and reflection data |
| OpenGL GLSL | `#pragma dialect opengl`, or none | The `.glsl` file, compiled by the driver |

`#version` doesn't tell the dialects apart: Vulkan GLSL is valid with
`#version 140` or higher. Like the other pragmas, `#pragma dialect` goes in a
comment block; glslang ignores it.

All bundled shaders are Vulkan GLSL. Custom shaders must be OpenGL GLSL (see
[Limitations](#limitations)).


## Compiled files

For each shader, `resources/shaders/compiled/` has the same path as the
source, with one file per stage and target, and one reflection file:

| File | Target | Used by |
|------|--------|---------|
| `<name>.vert.glsl330`, `<name>.frag.glsl330` | GLSL 330 | `opengl` |
| `<name>.vert.spv`, `<name>.frag.spv`         | SPIR-V | Vulkan |
| `<name>.vert.dxil`, `<name>.frag.dxil`       | DXIL (Shader Model 6.0) | Direct3D 12 |
| `<name>.vert.metallib`, `<name>.frag.metallib` | metallib | Metal |
| `<name>.json` | Reflection data | All |

The reflection data is what the renderer needs to know about a compiled
shader without parsing it:

- Uniforms are set by name (from the shader's `#pragma parameter` lines and
  presets), but the compiled shader only has one uniform buffer. The member
  offsets say where each named value goes in that buffer.
- SDL GPU needs the number of samplers and uniform buffers of each stage, and
  the entry point name, when it creates a shader. SPIR-V, DXIL and metallib
  are binary, and reading them back needs the compiler libraries, which the
  DOSBox Staging executable doesn't link.
- Every target uses the same file, so OpenGL and SDL GPU set uniforms the same
  way.

It's written by the `shader_compiler` tool from the SPIR-V, using SPIRV-Cross's
reflection. The reflection data has:

- The uniform block's name and size, and each member's name, type, offset
  and size
- The samplers of each stage, in binding order, and whether the stage uses
  the uniform block
- The entry point of each stage for each target (`main0` for MSL, `main` for
  the rest)

For example, `interpolation/catmull-rom.json`:

```json
{
  "uniform_block": {
    "name": "Params",
    "size_bytes": 8,
    "uniforms": [
      { "name": "INPUT_SIZE_0", "type": "vec2", "offset_bytes": 0, "size_bytes": 8 }
    ]
  },
  "vertex":   { "samplers": [], "uses_uniform_block": true },
  "fragment": { "samplers": ["INPUT_TEXTURE_0"], "uses_uniform_block": true },
  "entry_points": {
    "spirv":   { "vertex": "main",  "fragment": "main" },
    "msl":     { "vertex": "main0", "fragment": "main0" },
    "dxil":    { "vertex": "main",  "fragment": "main" },
    "glsl330": { "vertex": "main",  "fragment": "main" }
  }
}
```

A shader without non-sampler uniforms has an empty block (`"name": ""`,
`"size_bytes": 0`), and `uses_uniform_block` is `false` in both stages.


## Compile chains

`ShaderCompiler`
([src/gui/render/shader_compiler.cpp](/src/gui/render/shader_compiler.cpp))
compiles one shader for one target. It uses no OpenGL and no SDL.

```mermaid
flowchart LR
    src["Vulkan GLSL"]
    spv["SPIR-V<br>SDL GPU layout"]
    glsl["GLSL 330"]
    hlsl["HLSL<br>Shader Model 6.0"]
    dxil["DXIL"]
    msl["MSL 2.4"]
    metallib["metallib"]

    src -- "glslang" --> spv
    spv -- "SPIRV-Cross" --> glsl
    spv -- "SPIRV-Cross" --> hlsl
    hlsl -- "DXC" --> dxil
    spv -- "SPIRV-Cross" --> msl
    msl -- "metal + metallib<br>(macOS)" --> metallib
```

### Vulkan GLSL to SPIR-V

- The source is compiled twice by glslang, once with `#define VERTEX 1` and
  once with `#define FRAGMENT 1`, for Vulkan 1.0 and SPIR-V 1.0. The SPIR-V
  optimiser is off.
- Both stages are linked as one program. Bindings and locations are assigned
  automatically, then `mapIO()` runs with glslang's GLSL resolver
  (`getGlslIoResolver()`), which gives each vertex output and fragment input
  of the same name the same location.
- The compiler checks that every fragment input has a vertex output of the
  same name (see [Writing a Vulkan GLSL shader](writing-shaders.md#writing-a-vulkan-glsl-shader)).

### SDL GPU layout

A shader finds its textures and uniform buffer by descriptor set and
binding number. SDL GPU expects each kind of resource in a fixed set (see
[`SDL_CreateGPUShader()`](https://wiki.libsdl.org/SDL3/SDL_CreateGPUShader)):

| Set | Contents |
|-----|----------|
| 0 | Vertex samplers |
| 1 | Vertex uniform block |
| 2 | Fragment samplers |
| 3 | Fragment uniform block |

Our shaders don't write set or binding numbers, so glslang puts every
resource in set 0, with bindings of its own choosing. Only the vertex
samplers belong there. So after compilation,
[`assign_sdl_gpu_layout()`](/src/gui/render/shader_compiler.cpp#L284)
overwrites each resource's set and binding in the SPIR-V with SDL GPU's
numbers, one stage at a time. Nothing else in the SPIR-V changes.

For example, in the fragment stage of `interpolation/catmull-rom`:

| Resource | From glslang | Patched |
|----------|--------------|---------|
| `INPUT_TEXTURE_0` | Set 0, any binding | Set 2, binding 0 |
| The uniform block | Set 0, any binding | Set 3, binding 0 |

The new numbers are:

- **Samplers:** bindings 0, 1, 2, … in the order SPIRV-Cross lists them,
  which isn't always the order they're declared in. The reflection data
  lists the sampler names in binding order, so the renderer knows which
  texture goes to which binding.
- **The uniform block:** binding 0.

Anything else would stay in set 0 and fail only when SDL GPU creates the
pipeline, so the step rejects it with an error: other resource kinds, such
as storage buffers or push constants, arrays of samplers, and more than one
uniform block.

The patched SPIR-V is the input to every later step: the reflection data and
all the targets. So GLSL 330, HLSL and MSL are all translated from SPIR-V
with SDL GPU's numbers.

### Targets

- **SPIR-V:** the patched SPIR-V, as it is.
- **GLSL 330:** SPIRV-Cross, with Vulkan semantics off and the 420pack
  extension off, so there are no `binding` qualifiers, which macOS OpenGL
  doesn't support. The `opengl` output binds the samplers and the uniform
  block by name.
- **DXIL:** SPIRV-Cross writes HLSL for Shader Model 6.0, and DXC compiles it
  with the `vs_6_0` and `ps_6_0` profiles. `dxcompiler.dll` is loaded at the
  first DXIL compile, from the folder of the executable. It also signs the
  DXIL, which Direct3D 12 requires, so `dxil.dll` isn't needed.
- **MSL:** SPIRV-Cross writes MSL 2.4 for macOS. The samplers of a stage get
  texture and sampler indices 0, 1, 2, … in binding order, and the uniform
  block gets buffer index 0, as SDL GPU expects. The entry point is renamed
  to `main0`, because `main` is reserved in MSL.
- **metallib:** compiled from the MSL on macOS by `metal` and `metallib`, for
  MSL 2.4 and macOS 12.0, the deployment target. `ShaderCompiler` doesn't do
  this step; see [On macOS](#on-macos-metallib).

### Errors

`ShaderCompiler::Compile()` returns either the compiled shader or the error
text, with the glslang, SPIRV-Cross or DXC message.


## Compiling the shaders

The compiled files are checked in, so building DOSBox Staging doesn't need a
shader compiler. After changing a bundled shader, recompile it, and commit
the compiled files together with the shader change.

| Output      | Files                     | Compiled on |
|-------------|---------------------------|-------------|
| OpenGL      | GLSL 330, reflection data | Windows |
| Vulkan      | SPIR-V                    | Windows |
| Direct3D 12 | DXIL                      | Windows |
| Metal       | metallib                  | macOS, from the MSL written on Windows |

### On Windows: GLSL 330, SPIR-V, DXIL and MSL

`shader_compiler`
([src/gui/render/shader_compiler_tool.cpp](/src/gui/render/shader_compiler_tool.cpp))
is a command-line tool built from `ShaderCompiler`. It links glslang,
SPIRV-Cross and DXC, which come from vcpkg (`glslang`, `spirv-cross` and
`directx-dxc` in [vcpkg.json](/vcpkg.json)). DXC is only available on
Windows, so the tool is a Windows-only CMake target. It isn't built by
default, and the DOSBox Staging executable doesn't link any of the three.

Build it, then compile every shader straight into
`resources/shaders/compiled/`:

```shell
cmake --preset release-windows
cmake --build --preset release-windows --target shader_compiler
build/release-windows/src/gui/Release/shader_compiler.exe resources/shaders resources/shaders/compiled
```

The build copies `dxcompiler.dll` from vcpkg next to `shader_compiler.exe`.

The tool compiles every `.glsl` file with `#pragma dialect vulkan` in the
first folder and its subfolders, and skips the rest. It writes every target
except metallib, and writes the MSL instead; Git ignores the MSL files. It
prints one line per shader, reports every shader that doesn't compile, and
exits with an error if any didn't:

```text
_internal/checkerboard-dedither-linearize.glsl: compiled
_internal/checkerboard-dedither-pass1.glsl: compiled
...
21 compiled, 0 failed
```

This is enough to try a change on `opengl`.

### On macOS: metallib

This needs Xcode's Metal toolchain. If `xcrun -sdk macosx metal --version`
fails, install it with `xcodebuild -downloadComponent MetalToolchain`.

Copy the MSL files written on Windows into `resources/shaders/compiled/` on
the Mac, at the same paths; Git ignores them, so they have to be copied by
hand. Then compile each one:

```shell
find resources/shaders/compiled -name '*.msl' | while read -r msl; do
  base="${msl%.msl}"
  xcrun -sdk macosx metal -x metal -std=macos-metal2.4 \
    -mmacosx-version-min=12.0 -c "$msl" -o "$base.air"
  xcrun -sdk macosx metallib "$base.air" -o "$base.metallib"
  rm "$base.air" "$msl"
done
```

### On Linux

No target can be compiled on Linux, as `shader_compiler` builds only on
Windows. A shader changed on Linux needs a Windows machine for the GLSL 330,
SPIR-V and DXIL files, and a Mac for the metallib files.

### Checking the compiled files

The compiled files are the same on every run. So after compiling an
unchanged shader, `git diff --stat resources/shaders/compiled` shows no
changes, and after compiling a changed one, only that shader's files change.
Use `git diff` rather than `git status`: with `core.autocrlf` on, the tool
writes LF line endings, the checkout has CRLF, and `git status` lists every
text file as changed even though the contents are the same.


## Loading on `opengl`

`ShaderManager::LoadAndBuildShader()`
([src/gui/render/shader_manager.cpp](/src/gui/render/shader_manager.cpp))
reads the `.glsl` file and its pragmas, then builds the shader by dialect:

- **OpenGL GLSL:** `Shader::BuildShaderProgram()` compiles the source twice,
  with `#define VERTEX 1` or `#define FRAGMENT 1` inserted after the
  `#version` line, and links the two stages.
- **Vulkan GLSL:** `ShaderManager::LoadCompiledShader()` reads
  `compiled/<name>.vert.glsl330`, `compiled/<name>.frag.glsl330` and
  `compiled/<name>.json`, looking first relative to the current folder, then
  in the `shaders` resources folder, as for the `.glsl` file.
  `Shader::BuildCompiledShaderProgram()` links the two stages and creates
  the uniform buffer. Missing compiled files are an error, so the shader goes
  through the shader fallback (see
  [render-pipeline.md](render-pipeline.md#picking-a-shader)).

The pragmas always come from the `.glsl` source, in both dialects.

### Parameters

Callers set uniforms by name with `Shader::SetUniform1i()`,
`SetUniform1f()`, `SetUniform2f()` and `SetUniform3f()`, whatever the
dialect:

- A name in the uniform block is written into the shader's uniform buffer at
  its reflected offset.
- Any other name is set with `glUniform*()`: the samplers' texture units, and
  every uniform of an OpenGL GLSL shader.

The uniform buffer is sized by OpenGL (`GL_UNIFORM_BLOCK_DATA_SIZE`), which
includes the std140 padding. The reflected member offsets match OpenGL's. The buffer is bound to
binding point 0 when the shader is used.


## Limitations

- Custom shaders must be OpenGL GLSL. A Vulkan GLSL shader runs only if it
  has compiled files, and DOSBox Staging doesn't compile shaders itself.
- Only the GLSL 330 and reflection files are used so far. The SPIR-V, DXIL
  and metallib files are for the SDL GPU output.
- `shader_compiler` builds only on Windows, and the metallib files can only
  be compiled on macOS (see [Compiling the shaders](#compiling-the-shaders)).
- A shader can only have combined samplers and one uniform block. The
  compiler rejects anything else, such as storage buffers, push constants or
  sampler arrays, with an error.
- No uniform can change from frame to frame, as the pipeline doesn't run
  again for an unchanged frame (see
  [render-pipeline.md](render-pipeline.md#present)).


## References

- [`SDL_CreateGPUShader()`](https://wiki.libsdl.org/SDL3/SDL_CreateGPUShader):
  the descriptor sets for SPIR-V, the register spaces for DXIL and the slots
  for MSL
- [GL_KHR_vulkan_glsl](https://github.com/KhronosGroup/GLSL/blob/main/extensions/khr/GL_KHR_vulkan_glsl.txt):
  Vulkan GLSL and the `#version 140` minimum
- [OpenGL 4.6 specification](https://registry.khronos.org/OpenGL/specs/gl/glspec46.core.pdf),
  section 7.6.2.2: the std140 uniform block layout
- [glslang](https://github.com/KhronosGroup/glslang),
  [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross) and
  [DXC](https://github.com/microsoft/DirectXShaderCompiler)
