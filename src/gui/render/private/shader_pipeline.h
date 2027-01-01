// SPDX-FileCopyrightText:  2025-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DOSBOX_SHADER_PIPELINE_H
#define DOSBOX_SHADER_PIPELINE_H

#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "gui/render/render.h"
#include "misc/std_filesystem.h"
#include "misc/video.h"
#include "shader.h"
#include "shader_common.h"
#include "utils/rect.h"

// Glad must be included before SDL
#include "glad/gl.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

struct ShaderPass {
	Shader shader = {};

	// Input texture; contains at least one element
	std::vector<GLuint> in_textures = {};

	// Output texture size for intermediate shader passes (width & height
	// only), or the position and size of the viewport for the final pass.
	DosBox::Rect out_viewport = {};

	// Output texture and FBO of the shader pass. The final pass renders
	// into its own viewport-sized FBO, which the render backend then
	// blits to the window's framebuffer.
	GLuint out_fbo     = 0;
	GLuint out_texture = 0;

	std::string ToString() const;
};

class ShaderPipeline {

public:
	ShaderPipeline();
	~ShaderPipeline();

	bool IsPipelineComplete() const;

	void NotifyRenderSizeChanged(const int input_texture_width,
	                             const int input_texture_height,
	                             const bool double_width, const bool double_height,
	                             const GLuint input_texture);

	void NotifyViewportSizeChanged(const DosBox::Rect& viewport);
	void NotifyVideoModeChanged(const VideoMode& video_mode);

	void SetMainShader(const Shader& shader);
	void SetMainShaderPreset(const ShaderPreset& preset);

	void SetColorSpace(const ColorSpace color_space);
	void EnableImageAdjustments(const bool enable);
	void SetImageAdjustmentSettings(const ImageAdjustmentSettings& settings);
	void SetDeditheringStrength(const float strength);

	void Render(const GLuint vertex_array_object);

	// The input texture's contents have changed; the next `Render()` call
	// must re-run the pipeline.
	void NotifyInputTextureUpdated();

	// True when the output FBO does not reflect the current input
	// texture contents or pipeline settings. Cleared by `Render()`.
	bool IsOutputStale() const;

	// The FBO holding the final pipeline output at viewport size,
	// positioned at the origin. Only valid when the pipeline is complete.
	GLuint GetOutputFbo() const;

	// prevent copying
	ShaderPipeline(const ShaderPipeline&) = delete;
	// prevent assignment
	ShaderPipeline& operator=(const ShaderPipeline&) = delete;

private:
	void CreateSamplers();
	void DestroySamplers();

	void LoadAndAddInternalPasses();
	void LoadAndAddInternalPassOrExit(const std::string& shader_name);

	void SetPassOutputSizes();
	void CreatePassOutputTextures();

	void CreatePipeline();
	void DestroyPipeline();

	ShaderPass& GetShaderPass(const std::string& name);

	std::pair<GLuint, DosBox::Rect> GetPreviousPassOutputTextureAndViewport(
	        const std::vector<ShaderPass>::iterator pass) const;

	GLuint CreateTexture(const DosBox::Rect& size, const bool float_texture) const;

	void UpdatePassTextureUniforms();
	void UpdateTextureUniforms(const std::vector<ShaderPass>::iterator pass) const;

	void RenderPass(const ShaderPass& pass, const GLuint vertex_array_object) const;

	struct {
		bool dedithering_enabled = false;
	} config = {};

	// Pass output is a pure function of the input texture and the
	// pipeline settings (there are no per-frame uniforms), so presents
	// can skip re-running the pipeline and re-blit the cached output FBO
	// when nothing changed. If a shader ever needs per-frame animation
	// (e.g. a time or frame-count uniform), it must opt out of this
	// optimisation.
	bool output_stale = true;

	struct {
		DosBox::Rect size = {};
		GLuint texture    = 0;

		// Additional doubling requested on top of the input texture
		// dimensions; the `Rendered` output size is the input texture
		// size multiplied by these.
		bool double_width  = false;
		bool double_height = false;
	} input_texture = {};

	VideoMode video_mode  = {};
	DosBox::Rect viewport = {};

	std::optional<Shader> main_shader = {};

	// Pre-created OpenGL sampler objects, one per (filter, wrap)
	// combination. Indexed by [TextureFilterMode][TextureWrapMode].
	static constexpr size_t NumFilterModes        = 2;
	static constexpr size_t NumWrapModes          = 4;
	GLuint samplers[NumFilterModes][NumWrapModes] = {};

	GLuint GetSampler(const TextureFilterMode filter,
	                  const TextureWrapMode wrap) const;

	// ---------------------------------------------------------------------
	// Shader passes
	// ---------------------------------------------------------------------
	std::vector<ShaderPass> shader_passes = {};

	// Image adjustments pass params
	// -----------------------------
	ColorSpace color_space = {};

	ImageAdjustmentSettings image_adjustment_settings = {};

	bool enable_image_adjustments = false;

	void UpdateImageAdjustmentsPassUniforms();

	// Dedither pass params
	// --------------------
	float dedithering_strength = {};

	void UpdateDeditherPassUniforms();

	// Main shader pass params
	// -----------------------
	ShaderPreset main_shader_preset = {};

	void UpdateMainShaderPassUniforms();
};

#endif // DOSBOX_SHADER_PIPELINE_H
