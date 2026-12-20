# Render pipeline

This is the path of a single frame from the emulated video card to the
window. It covers the ideas the renderer is built on; follow the code links
for the details.


## Two clocks

The renderer connects two clocks:

- **The emulated video card** draws frames at the emulated refresh rate,
  e.g. 70 Hz for VGA mode 13h, in emulated time.
- **The host display** shows frames at its own refresh rate, in real time.

The two are decoupled by the **latched frame**. To latch a frame is to copy
it, once it's finished, into a buffer that stays unchanged until the next
frame is finished. Everything that shows or saves the image reads the
latched frame, so it never sees a half-drawn frame.

```mermaid
flowchart TD
    vga["VGA emulation"]
    cache["Source cache"]
    latch["Latched frame"]
    backend["Render backend"]
    window["Window"]

    vga -- "scanout: one line at a time, in emulated time" --> cache
    cache -- "latch: at the end of the frame" --> latch
    latch -- "upload: at a present, converted to 32-bit BGRX" --> backend
    backend -- "present: shaders or plain scaling" --> window
```

| Step | When | Code |
|------|------|------|
| Scanout | Every emulated frame | [`RENDER_StartUpdate()`](/src/gui/render/render.cpp#L116), [`RENDER_DrawLine()`](/src/gui/render/render.cpp#L84) |
| Latch | At the end of a scanout | [`RENDER_EndUpdate()`](/src/gui/render/render.cpp#L365) |
| Upload | At a present, if the latched frame changed | [`RENDER_MaybeUploadFrame()`](/src/gui/render/render.cpp#L231) |
| Present | When the presentation mode says a frame is due | [`GFX_MaybePresentFrame()`](/src/gui/sdl_gui.cpp#L2532) |

Both clocks run on the main thread: the emulation loop calls
`GFX_MaybePresentFrame()` in between bits of emulation.

| `presentation_mode` | A present happens |
|---------------------|-------------------|
| `dos-rate` | At the end of every scanout ([`GFX_EndUpdate()`](/src/gui/sdl_gui.cpp#L1207)) |
| `host-rate` | When the host display is about to refresh; the emulation loop checks several times per emulated millisecond ([dosbox.cpp](/src/dosbox.cpp#L574)) |


## Scanout

The VGA emulation does what a real video card does: it reads video memory
and turns it into pixels, one scanline at a time, at the emulated time of
each line. Some games change the palette or other registers mid-frame, so
the timing matters.

- [`VGA_VerticalTimer()`](/src/hardware/video/vga_draw.cpp#L1405) starts
  each frame and schedules the line draws.
- Each draw passes one finished scanline to `RENDER_DrawLine()`, which
  compares it with the same row of the source cache. Only a changed line is
  copied in, and its row is marked dirty.
- After the last line, `RENDER_EndUpdate()` latches the frame.

A scanout can be aborted, e.g. by a video mode change. An aborted frame
isn't latched, but its rows stay dirty, so they're latched with the next
finished frame.


## Skipping unchanged rows

Many DOS games redraw little of the screen, or run at low frame rates. So
each step only works on what changed:

- **Scanout** copies only changed lines into the source cache.
- **Latch** copies only the dirty rows, and only if any row is dirty.
- **Upload** converts and uploads only the rows latched since the last
  upload, and only if a new frame was latched.
- **Present** on `opengl` runs the shaders only if the frame changed
  (see [Present](#present)).

[`FrameDirtyTracker`](/src/gui/render/frame_dirty_tracker.h#L51) keeps
track of this. Each latch increments a counter, and an upload is due when
the backend's last uploaded count differs. Changed rows are kept as a single
span, from the first changed row to the last.

A video mode change or a window reset forces a redraw: the next present
uploads the whole frame.


## Source size and doubling

Low-resolution modes are doubled on the way to the screen, in one of two
places:

- **In the VGA emulation:** each scanline is drawn twice. VGA mode 13h
  (320×200) arrives as 320×400, as on real VGA hardware.
- **In the backend:** the frame arrives at 320×200, with `double_width` or
  `double_height` set, and the backend doubles it.

The **source size** is what the VGA emulation draws. The **rendered size**
is the source size after the backend's doubling.

The shader decides whether doubling happens at all. `interpolation/sharp`
has `#pragma force_single_scan` and `#pragma force_no_pixel_doubling`, as
nearest-neighbour scaling of the undoubled image looks the same and allows
finer integer scaling steps. This makes the shader choice feed back into the
VGA emulation: after a shader change,
[`RENDER_SetScanAndPixelDoubling()`](/src/gui/render/render.cpp#L626)
tells the VGA emulation whether to double, which takes effect the next time
the drawing is set up.

When the video mode changes,
[`VGA_SetupDrawing()`](/src/hardware/video/vga_draw.cpp#L3296) works out the
new source size, pixel format and doubling, and calls
[`RENDER_SetSize()`](/src/gui/render/render.cpp#L588).


## Render backends

The upload converts the latched frame to 32-bit BGRX, whatever the video
mode's pixel format, and passes it to
[`RenderBackend`](/src/gui/render/render_backend.h#L23). The `output`
setting picks the backend:

| `output` | Backend | What it does |
|----------|---------|--------------|
| `opengl` | [`OpenGlRenderer`](/src/gui/render/opengl_renderer.cpp) | Runs the shader pipeline |
| `texture`, `texturenb` | [`SdlRenderer`](/src/gui/render/sdl_renderer.cpp) | Doubles on the CPU, then lets SDL scale a texture, bilinear or nearest-neighbour |

If OpenGL fails to start, DOSBox Staging falls back to `texture`.


## Shaders

A shader is a small program that the GPU runs while it draws. GPUs draw
everything as triangles. The shaders run in passes, one after another (see
[Shader pipeline](#shader-pipeline)), and each pass draws into its output:
a texture, or the window for the last pass.

We want to draw every pixel of the output, so each pass draws one triangle
that's bigger than the output. The GPU clips the parts outside. In the GPU's
coordinates, the output goes from (-1, -1) at the bottom left to (1, 1) at
the top right, and the triangle's
[corners](/src/gui/render/opengl_renderer.cpp#L176) are:

![A triangle with corners (-1, -1), (3, -1) and (-1, 3) that covers the output box from (-1, -1) to (1, 1)](images/render-pipeline-triangle.svg)

Drawing the triangle runs the shader in two stages:

1. **The vertex stage** runs once for each of the three corners. It returns
   the corner's position, and values for the next stage, e.g. `v_texCoord`,
   the point in the input texture at that corner.
2. The GPU finds every output pixel inside the triangle; here, that's every
   pixel of the output.
3. **The fragment stage** runs once for each of those pixels, for all of
   them in parallel. ("Fragment" is the GPU's word for a pixel that's being
   drawn.) It gets the vertex stage's values blended for the pixel's
   position, so `v_texCoord` is the point in the input texture under this
   pixel. It reads the input texture around that point and returns the
   pixel's colour.

So the fragment stage is where the work happens: scaling, smoothing,
scanlines and phosphor masks.

A shader reads two kinds of input:

- **Textures**, `INPUT_TEXTURE_0` and so on: the previous pass's output, or
  the uploaded frame for the first pass.
- **Uniforms**: values that are the same for every pixel, e.g. the sizes
  `INPUT_SIZE_0` and `OUTPUT_SIZE`, and the shader's parameters.

### Shader files

Each shader is one `.glsl` file with both stages. When we build a stage, we
define `VERTEX` or `FRAGMENT`, which picks that stage's code. Pragmas in a
comment block at the top tell the pipeline how to run the shader. Trimmed
from [sharp.glsl](/resources/shaders/interpolation/sharp.glsl):

```glsl
/*
#pragma dialect     vulkan
#pragma name        Main_Pass1
#pragma output_size Viewport

#pragma force_single_scan       on
#pragma force_no_pixel_doubling on
*/

uniform Params {
    vec2 INPUT_SIZE_0;
    vec2 OUTPUT_SIZE;
};

#if defined(VERTEX)
// Passes the texel coordinate and the scale factor
#elif defined(FRAGMENT)
uniform sampler2D INPUT_TEXTURE_0;
// Nearest-neighbour, but blends the pixels next to each texel edge
#endif
```

The pragmas set e.g. the pass's output size, how the input textures are
sampled, the user-changeable parameters, and whether the VGA emulation
doubles (see [Source size and doubling](#source-size-and-doubling)).
[`ShaderPragma::Parse()`](/src/gui/render/shader_pragma_parser.cpp#L241)
reads them; [writing-shaders.md](writing-shaders.md) covers them all, and how
to write a shader.

A **preset** is an INI file that sets a shader's parameters and can change
its pragma settings. E.g. `crt/crt-hyllian:vga-4k` loads
[vga-4k.preset](/resources/shader-presets/crt/crt-hyllian/vga-4k.preset)
for `crt/crt-hyllian`.

### Bundled shaders

| Folder | Shaders | Look |
|--------|---------|------|
| [interpolation/](/resources/shaders/interpolation/) | `sharp`, `bilinear`, `nearest`, `catmull-rom` | Plain scaling, sharp or smooth |
| [crt/](/resources/shaders/crt/) | `crt-hyllian`, `vga-1080p`, `vga-1080p-fake-double-scan` | CRT monitor emulation: scanlines, phosphor masks, glow |
| [scaler/](/resources/shaders/scaler/) | `advmame`, `advinterp`, `xbr` variants | Pixel art scalers that smooth diagonal edges |
| [_internal/](/resources/shaders/_internal/) | Image adjustments, doubling, dedithering | The internal passes, not picked by the user |

`crt-auto` picks `crt-hyllian` with a preset for the video mode and the
viewport size; for VGA on a 1080p screen it picks one of the `vga-1080p`
shaders. See [Picking a shader](#picking-a-shader).

### Dialects

The bundled shaders are Vulkan GLSL, compiled ahead of time into
[resources/shaders/compiled/](/resources/shaders/compiled/): GLSL 330 for
`opengl`, and SPIR-V, DXIL and metallib for SDL GPU. Custom shaders are
OpenGL GLSL, which the graphics driver compiles at load time. See
[shader-compilation.md](shader-compilation.md).


## Picking a shader

The `shader` setting can be a path, e.g. `crt/crt-hyllian`, or a symbolic
name:

- **Adaptive names**, e.g. `crt-auto`, pick a shader and preset for the
  current video mode and viewport size. They're picked again whenever
  either changes.
- **Short names**, e.g. `sharp`, map to paths, e.g. `interpolation/sharp`.

[`AutoShaderSwitcher`](/src/gui/render/auto_shader_switcher.cpp) resolves the
names. [`ShaderManager::LoadShader()`](/src/gui/render/shader_manager.cpp#L141)
loads and builds the shader, and keeps it cached by name; see
[shader-compilation.md](shader-compilation.md).

If a shader fails to load,
[`set_fallback_shader_or_exit()`](/src/gui/render/render.cpp#L896) tries
`crt-auto`, then `sharp`, and exits if neither loads.


## Shader pipeline

[`ShaderPipeline`](/src/gui/render/shader_pipeline.cpp) runs a list of
passes. Each pass draws one triangle that covers its output texture; the
next pass reads that texture.

```mermaid
flowchart TD
    input["Input texture<br>source size"]
    dedither["integer-downscale<br>checkerboard-dedither passes"]
    adjust["image-adjustments"]
    up["integer-upscale"]
    main["Main shader"]
    out["Viewport"]

    input -- "dedithering on" --> dedither --> adjust
    input -- "dedithering off" --> adjust
    adjust -- "dedithering on, or doubling" --> up --> main
    adjust -- "no doubling" --> main
    main --> out
```

- **The main shader** is the one picked by the `shader` setting. It's
  always last, and always draws at the viewport size.
- **The internal passes**, in
  [resources/shaders/_internal/](/resources/shaders/_internal/), do the
  colour space conversion and image adjustments, the backend's doubling,
  and the optional dedithering.
- **`image-adjustments` runs before `integer-upscale`**, so the colour maths
  runs on the smaller, undoubled image.
- **Each pass's output size** comes from its `#pragma output_size`, e.g. the
  video mode's size for the dedithering passes.

The pipeline is built once, in
[`CreatePipeline()`](/src/gui/render/shader_pipeline.cpp#L220), which also
sets every uniform. It's built again when the viewport, the source size, the
doubling, the video mode or the main shader changes. A preset or an image
adjustment change only sets the affected uniforms again.


## Present

No uniform changes from frame to frame, so the pipeline output depends only
on the input texture and the settings.
[`OpenGlRenderer::PresentFrame()`](/src/gui/render/opengl_renderer.cpp#L458)
uses that:

- **The frame or a setting changed:** run the pipeline, with the last pass
  drawing straight into the window.
- **Nothing changed:** copy the last output into the window. The pipeline
  doesn't run.

For the copy, the last output is kept in an off-screen buffer (FBO), which
is redrawn only when it's needed. A rendered capture also reads that buffer.

So in `host-rate` on a static DOS screen, an expensive CRT shader runs once,
not on every display refresh.


## Limitations

- Only the `opengl` output runs shaders.
- A shader can't change from frame to frame, e.g. with a time or frame-count
  uniform, as the pipeline doesn't run for an unchanged frame.
- Changed rows are handled as one span, so a frame that changes only its top
  and bottom rows copies every row in between.
- A preset that fails to load is only logged, not shown on screen:
  `OpenGlRenderer` never returns `PresetError`.
- The code links point to line numbers, which go out of date as the code
  changes.


## References

- [shader-compilation.md](shader-compilation.md): the shader dialects and
  the compiled files
- [writing-shaders.md](writing-shaders.md): the shader uniforms, pragmas
  and presets, for shader authors
- [src/gui/render/frame_dirty_tracker.h](/src/gui/render/frame_dirty_tracker.h):
  the comment at the top explains the change tracking in full
- [src/hardware/video/vga_draw.cpp](/src/hardware/video/vga_draw.cpp): the
  comment at the top describes how the VGA emulation sets up drawing; its
  part about scalers is out of date
