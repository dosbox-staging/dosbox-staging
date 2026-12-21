# Writing shaders

This is the reference for writing shaders for DOSBox Staging: the layout of
a shader file, the uniforms our shaders get, the pragmas that tell the
pipeline how to run them, the presets that set their parameters, and the
rules for Vulkan GLSL.

The bundled shaders are Vulkan GLSL, compiled ahead of time. Custom shaders
must be OpenGL GLSL, which the graphics driver compiles.

For what a shader is and where the passes run in a frame, see
[render-pipeline.md](render-pipeline.md#shaders). For how the bundled shaders
are compiled and loaded, see [shader-compilation.md](shader-compilation.md).


## The shader system

DOSBox Staging uses a semi-modular multi-pass shader system. This
strikes a balance between a fixed system that allows no custom shaders, and a
fully modular one, like the RetroArch shader system.

Our approach is to have a fixed pipeline with stages that can be optionally
toggled (e.g., when checkerboard dedithering is disabled, those passes are
removed from the pipeline). The "main shader" can be set to any of our bundled
shaders (e.g., `sharp`, `interpolation/nearest`, etc.) or one of the adaptive
CRT "meta-shaders" (e.g., `crt-auto`).

From the user experience and usability perspective, this approach has enough
flexibility for the 99% use case, and allows for a much tighter integration
(e.g., we can implement emulated monitor controls in the OSD as the image
adjustments shader is guaranteed to be always present). Limited control and
freedom over the full pipeline is a benefit to most users: we've done the hard
part of researching and picking the best shaders to achieve authentic results,
and have exposed some simple, intuitive controls to tweak the output.

From the code perspective, our implementation is much simpler compared to a
fully flexible system and thus is easier to maintain.


## Shader files

Each shader is one `.glsl` file with both stages; see
[render-pipeline.md](render-pipeline.md#shaders) for what the stages do. The
file starts with the `#version` line, then a comment block with the pragmas.
DOSBox Staging builds the file twice, with `VERTEX` defined for the vertex
stage and `FRAGMENT` for the fragment stage. A complete shader that copies
its input:

```glsl
#version 330 core

/*
#pragma name        Main_Pass1
#pragma output_size Viewport
*/

#if defined(VERTEX)

layout(location = 0) in vec2 a_position;
out vec2 v_texCoord;

void main()
{
    gl_Position = vec4(a_position, 0.0, 1.0);
    v_texCoord  = (a_position + 1.0) / 2.0;
}

#elif defined(FRAGMENT)

in vec2 v_texCoord;
out vec4 FragColor;

uniform sampler2D INPUT_TEXTURE_0;

void main()
{
    FragColor = texture(INPUT_TEXTURE_0, v_texCoord);
}

#endif
```

- **The vertex stage** gets the corners of the triangle in `a_position`, at
  location 0. `(a_position + 1.0) / 2.0` turns that into a texture
  coordinate that goes from 0 to 1 across the output.
- **The fragment stage** writes one `vec4` output: the pixel's colour.
- **`v_texCoord`** is the shader's own name. Any name works, as long as the
  vertex output and the fragment input match.


## Uniforms

The following uniforms are passed to the shader passes:

- `INPUT_TEXTURE_N` — `sampler2D`; sampler object of the Nth input texture (N
  starts from 0). Every shader has at least one input.

- `INPUT_SIZE_N` — `vec2`; size of the Nth input texture (N starts from 0).

- `OUTPUT_SIZE` — `vec2`; size of the output texture in pixels, or the viewport
  for the last pass. This uniform is always present.

  For screen-space drawing that must align with the output image (e.g., pixel
  mask overlays for RGB phosphor emulation in CRT shaders), use
  `v_texCoord * OUTPUT_SIZE` as the pixel position, where `v_texCoord` is
  the 0-to-1 coordinate from the vertex stage (see
  [Shader files](#shader-files)). Don't use `gl_FragCoord`: it counts from the
  bottom of the window on OpenGL, but from the top on Vulkan, Direct3D 12 and
  Metal, so the effect would move between the `opengl` and SDL GPU outputs.

The shader's parameters that can be customised in the presets are also set via
uniforms; see [`parameter`](#parameter).

In Vulkan GLSL, `INPUT_SIZE_N`, `OUTPUT_SIZE` and the parameters are members
of the shader's uniform block; the `INPUT_TEXTURE_N` samplers stay plain
uniforms. See
[Writing a Vulkan GLSL shader](#writing-a-vulkan-glsl-shader).


## Pragmas

Pragmas pass extra information about a shader to DOSBox Staging, e.g. the
pass's name, its output size, and the user-changeable parameters.

> [!IMPORTANT]
>
> Put the pragmas in a multi-line comment block (`/* ... */`). DOSBox Staging
> reads them even when they're commented out, and the graphics driver doesn't
> see them.
>
> GLSL compilers should ignore unknown pragmas, but some non-compliant drivers
> (e.g., old Intel drivers) fail the shader compilation if they find one.

| Pragma | What it sets | Default |
|--------|--------------|---------|
| [`dialect`](#dialect) | The shader language | `opengl` |
| [`name`](#name) | The pass's name, for later passes to use as input | — |
| [`inputN`](#inputn) | Input texture N | `input0 Previous` |
| [`output_size`](#output_size) | The output texture size | `Previous` |
| [`linear_filtering`](#linear_filtering) | Bilinear or nearest-neighbour sampling | `on` |
| [`wrap_modeN`](#wrap_moden) | Sampling outside input N's edges | `ClampToEdge` |
| [`float_output`](#float_output) | 32-bit float output texture | `off` |
| [`force_single_scan`](#force_single_scan) | No VGA double scanning | `off` |
| [`force_no_pixel_doubling`](#force_no_pixel_doubling) | No pixel doubling | `off` |
| [`parameter`](#parameter) | A user-changeable `float` uniform | — |


### dialect

The shader language the file is written in.

- **Values:**
  - `opengl`: OpenGL GLSL. The graphics driver compiles the file.
  - `vulkan`: Vulkan GLSL. The shader runs from its compiled files in
    `resources/shaders/compiled/`; see
    [shader-compilation.md](shader-compilation.md).
- **Default:** `opengl`
- **Example:** `#pragma dialect vulkan`


### name

The name of the shader pass. Later passes use this name in `inputN` to read
this pass's output.

- **Rules:** the main shader must be named `Main_Pass1`. No spaces. Names
  are global, so use the `ShaderName_PassName` convention for multipass
  shaders. `Previous` is reserved.
- **Example:** `#pragma name CheckerboardDedither_Linearize`


### inputN

Input texture N of this shader: `input0`, `input1`, and so on.

- **Values:** the name of an earlier pass in the pipeline, or `Previous` for
  the pass just before this one.
- **Default:** `input0 Previous`. Every shader has at least one input, so
  `INPUT_TEXTURE_0` and `INPUT_SIZE_0` always exist.
- **Uniforms:** each input is passed as the `sampler2D` uniform
  `INPUT_TEXTURE_N`, and its size in pixels as the `vec2` uniform
  `INPUT_SIZE_N`.
- **Example:**

  ```
  #pragma input0 Previous
  #pragma input1 CheckerboardDedither_Linearize
  ```


### output_size

The size of the pass's output texture, in pixels. The last pass must use
`Viewport`.

- **Values:**
  - `Previous`: the size of the previous pass's output.
  - `Rendered`: the size of the image as rendered by the video card
    emulation. From 640x350 up, it's usually the video mode's size. Below
    that, double scanning and pixel doubling can change it, e.g. mode 13h can
    be rendered as 320x200, 320x400 or 640x400.
  - `VideoMode`: the video mode's nominal size, as DOS programs see it. E.g.
    DOS programs always see the pixels of mode 13h as 320 × 200 = 64000
    contiguous bytes in the video card's memory, so its size is always
    320x200, whatever doubling the VGA hardware or our emulation does.
  - `Viewport`: the size of the viewport on the host. It depends on the window
    size, or the screen size in fullscreen, and on viewport settings like
    integer scaling.
- **Default:** `Previous`
- **Uniforms:** the size is passed as the `vec2` uniform `OUTPUT_SIZE`.
- **Example:** `#pragma output_size Viewport`


### linear_filtering

How the input textures are sampled.

- **Values:** `on` for bilinear filtering, `off` for nearest-neighbour.
- **Default:** `on`
- **Example:** `#pragma linear_filtering off`


### wrap_modeN

What sampling input texture N returns outside the texture's edges (see
`inputN`).

- **Values:**
  - `Repeat`: `GL_REPEAT`
  - `MirroredRepeat`: `GL_MIRRORED_REPEAT`
  - `ClampToEdge`: `GL_CLAMP_TO_EDGE`
  - `ClampToBorder`: `GL_CLAMP_TO_BORDER`
- **Default:** `ClampToEdge`
- **Example:** `#pragma wrap_mode0 Repeat`


### float_output

The format of the pass's output texture. It has no effect on the last pass.

- **Values:** `on` for 32-bit float RGBA, `off` for 8-bit RGBA.
- **Default:** `off`
- **Example:** `#pragma float_output on`


### force_single_scan

Renders video modes that VGA double scans, e.g. all 200-line modes, single
scanned.

- **Values:** `on`, `off`
- **Default:** `off`
- **Example:** `#pragma force_single_scan on`


### force_no_pixel_doubling

Renders video modes that EGA and VGA pixel double, e.g. all 200-line modes,
without pixel doubling. This makes them sharper horizontally.

- **Values:** `on`, `off`
- **Default:** `off`
- **Example:** `#pragma force_no_pixel_doubling on`


### parameter

A user-changeable shader parameter, in the RetroArch format.

- **Format:** `NAME "Label" DEFAULT MIN MAX STEP`. Only the name and the
  default are used; the rest is informational.
- **Uniforms:** each parameter is passed as a `float` uniform, so declare one
  for each parameter (in Vulkan GLSL, a `float` member of the uniform block).
- **Presets:** presets can override the defaults. This works only for the
  main shader, not for the internal passes.
- **Example:**
  `#pragma parameter PHOSPHOR_LAYOUT "PHOSPHOR LAYOUT" 2.0 0.0 19.0 1.0`


## Presets

Shader presets are regular INI files containing two sections. They live in
`resources/shader-presets/`, under the shader's path, and the `shader`
setting picks one after a colon: `crt/crt-hyllian:vga-4k` loads
[vga-4k.preset](/resources/shader-presets/crt/crt-hyllian/vga-4k.preset).

The `[settings]` section is optional; it can contain the following shader
settings (see the [Pragmas](#pragmas) section for
more details):

- `float_output` (boolean)
- `force_no_pixel_doubling` (boolean)
- `force_single_scan` (boolean)
- `linear_filtering` (boolean)

The `[parameters]` section is required; it is used to assign values to the
shader's uniform parameters. It's not mandatory to assign values to all
uniforms, but at least a single key-value pair must be present. Unspecified
uniforms will use their default values defined in the `.glsl` file.

Example preset file:


```ini
[settings]
force_single_scan = yes
force_no_pixel_doubling = yes

[parameters]
BEAM_PROFILE    = 0.00
HFILTER_PROFILE = 1.00
...
```


## Writing a Vulkan GLSL shader

The bundled shaders are Vulkan GLSL. To write one, start from an OpenGL GLSL
shader:

1. Add `#pragma dialect vulkan`.
2. Move every non-sampler `uniform` into one uniform block, declared once
   before `#if defined(VERTEX)`. Both stages share it. The block can have any
   name; parameters are found by member name.
3. Leave the samplers (`uniform sampler2D INPUT_TEXTURE_0;`) as they are.

```glsl
uniform Params {
    vec2 INPUT_SIZE_0;
    vec2 OUTPUT_SIZE;
    float SHARPNESS;
};

uniform sampler2D INPUT_TEXTURE_0;

#if defined(VERTEX)
...
```

Both stages are compiled and linked as one program, so a block declared
separately in each stage must match exactly; one shared block avoids that.

Other rules:

- A fragment input needs a vertex output with the same name. GLSL 330 matches
  stage inputs and outputs by name, and the compiler checks it.
- Only combined samplers (`sampler2D`) and one uniform block; no sampler
  arrays, storage buffers or push constants.
- No line continuations (`\` at the end of a line) in macros.
- Words reserved in Vulkan GLSL can't be names: `sampler`, for example.
- MSL is based on C++, so `and`, `or` and `not` can't be function names.
- Screen-space effects, such as a CRT mask, take their position from
  `v_texCoord * OUTPUT_SIZE`, not from `gl_FragCoord` (see
  [Uniforms](#uniforms)).


## References

- [GL_KHR_vulkan_glsl](https://github.com/KhronosGroup/GLSL/blob/main/extensions/khr/GL_KHR_vulkan_glsl.txt):
  the Vulkan GLSL specification
