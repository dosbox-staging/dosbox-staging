// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DOSBOX_SHADER_COMPILER_H
#define DOSBOX_SHADER_COMPILER_H

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// Compiles one Vulkan GLSL shader into the form each render backend needs.
//
// We write every bundled shader once, in Vulkan GLSL: the dialect of GLSL
// defined by the GL_KHR_vulkan_glsl extension. What matters here:
//
//   - All parameters are members of one uniform block: a struct-like
//     `uniform Params { ... };` with a fixed memory layout (std140), which
//     the program fills as a single buffer.
//
//   - Textures (samplers) and uniform blocks are addressed by a pair of
//     numbers: a descriptor set and a binding within that set.
//
//   - Vertex outputs and fragment inputs are matched by a numeric location.
//
// None of the GPU APIs we target can run Vulkan GLSL text directly:
//
//   - Vulkan consumes SPIR-V, a binary intermediate format (a list of
//     32-bit words) that describes the shader as typed instructions.
//
//   - Direct3D 12 consumes DXIL, a binary format produced by Microsoft's
//     DirectX Shader Compiler (DXC) from HLSL source.
//
//   - Metal consumes MSL (Metal Shading Language, a C++-like language) or a
//     precompiled `.metallib`; Apple's `metal` tool turns the MSL into a
//     `.metallib`, and that tool only runs on macOS, so it isn't used here.
//
//   - OpenGL consumes GLSL source; for `opengl` we produce GLSL 330.
//
// So compilation goes through SPIR-V as the common format:
//
//   Vulkan GLSL --glslang--> SPIR-V --+-------------------------> SPIR-V
//                                     |
//                                     +--SPIRV-Cross-----------> GLSL 330
//                                     |
//                                     +--SPIRV-Cross-----------> MSL
//                                     |
//                                     +--SPIRV-Cross--> HLSL --DXC--> DXIL
//
//   - glslang is Khronos' reference GLSL compiler. It parses the Vulkan
//     GLSL and emits SPIR-V.
//
//   - SPIRV-Cross reads SPIR-V. It uses reflection to find which samplers
//     and uniforms a shader has, and where they are in memory. It also
//     translates SPIR-V into GLSL, HLSL and MSL source.
//
//   - DXC compiles the HLSL into DXIL.
//
// A shader runs in two stages on the GPU: the vertex stage places the
// corners of the triangle we draw, and the fragment stage computes the
// colour of each output pixel. Our shader files have the code of both
// stages, in `#if defined(VERTEX)` and `#elif defined(FRAGMENT)` blocks. The
// vertex stage is compiled with `VERTEX` defined, the fragment stage with
// `FRAGMENT` defined.
//
// SDL GPU requires each kind of resource in a fixed descriptor set (see
// `SDL_CreateGPUShader()`):
//
//   - vertex samplers:     descriptor set 0
//   - vertex uniforms:     descriptor set 1
//   - fragment samplers:   descriptor set 2
//   - fragment uniforms:   descriptor set 3
//
// Our shaders don't specify the sets; the compiler assigns them in
// `assign_sdl_gpu_layout()`.
//
// This module uses no OpenGL and no SDL. It's built only on Windows, for the
// `shader_compiler` tool, because DXC is a Windows DLL.

// What to compile a shader into
enum class ShaderTarget {
	// SPIR-V binary, for Vulkan
	Spirv,

	// Metal Shading Language source, for Metal
	Msl,

	// DXIL binary, for Direct3D 12
	Dxil,

	// GLSL 330 source, for OpenGL 3.3
	Glsl330
};

enum class ShaderStage { Vertex, Fragment };

// One member of the shader's uniform block, e.g. `float CRT_GAMMA;` inside
// `uniform Params { ... };`. The program sets a shader parameter by writing
// its value at `offset_bytes` into the buffer that backs the block.
struct ShaderUniform {
	// The member name, e.g. "CRT_GAMMA"
	std::string name = {};

	// The GLSL type name, e.g. "float", "vec2" or "mat4"
	std::string type = {};

	// Where the member starts, counted from the start of the block. Uniform
	// blocks use the std140 layout rules, which add padding: a `vec2`, for
	// example, always starts at a multiple of 8 bytes.
	int offset_bytes = 0;

	// How many bytes the member takes, e.g. 4 for a `float`
	int size_bytes = 0;
};

// The samplers of one stage (vertex or fragment), and whether it uses the
// uniform block
struct ShaderStageReflection {
	// Names of the samplers (input textures) the stage reads, in binding
	// order. SDL GPU binds textures by this order, not by name.
	std::vector<std::string> samplers = {};

	// Whether the stage has the uniform block. SDL GPU takes uniform data
	// for each stage separately, with `SDL_PushGPUVertexUniformData()` and
	// `SDL_PushGPUFragmentUniformData()`, so it only needs to go to the
	// stages that have the block.
	bool uses_uniform_block = false;
};

// Everything the renderer needs to know about a compiled shader's inputs,
// found by reading the compiled SPIR-V.
//
// Both stages share one uniform block, so it's described once.
struct ShaderReflection {
	// The block's type name, e.g. "Params" for `uniform Params { ... };`.
	// Empty if neither stage has a uniform block.
	std::string uniform_block_name = {};

	// The size of the block by the std140 rules. OpenGL may report a larger
	// size for the same block (it can add padding at the end), so the
	// OpenGL renderer asks OpenGL for the size instead of using this.
	int uniform_block_size_bytes = 0;

	// The members of the block, in declaration order
	std::vector<ShaderUniform> uniforms = {};

	// The samplers of each stage, and whether it uses the uniform block
	ShaderStageReflection vertex   = {};
	ShaderStageReflection fragment = {};
};

// One stage, compiled for one target
struct CompiledStage {
	// SPIR-V and DXIL are binary. GLSL 330 and MSL are source text stored
	// as bytes. SPIR-V words are stored little-endian.
	std::vector<uint8_t> code = {};

	// The name of the stage's entry function, which the GPU API needs to
	// start the shader. It's "main" for every target except MSL, where
	// `main` is reserved and SPIRV-Cross renames it to "main0".
	std::string entry_point = {};
};

// A shader, compiled for one target
struct CompiledShader {
	CompiledStage vertex        = {};
	CompiledStage fragment      = {};
	ShaderReflection reflection = {};
};

class DxcLibrary;

// Compiles Vulkan GLSL shaders; see the top of this file. One instance can
// compile any number of shaders; DXC is loaded once and kept loaded.
class ShaderCompiler {
public:
	ShaderCompiler();
	~ShaderCompiler();

	ShaderCompiler(const ShaderCompiler&)            = delete;
	ShaderCompiler& operator=(const ShaderCompiler&) = delete;

	// Compiles both stages of the Vulkan GLSL `source` for `target`.
	//
	// Returns the compiled shader, or the error text. Errors include the
	// messages of glslang, SPIRV-Cross and DXC; those of glslang and DXC
	// name the stage and the line in the source.
	std::variant<CompiledShader, std::string> Compile(std::string_view source,
	                                                  ShaderTarget target);

private:
	// Runs the steps of `Compile()`. SPIRV-Cross reports errors only by
	// throwing `CompilerError`, from any of steps 2 to 5; `Compile()`
	// catches it and returns its message as the error text.
	std::variant<CompiledShader, std::string> CompileSteps(std::string_view source,
	                                                       ShaderTarget target);

	// Loaded on the first DXIL compilation
	std::unique_ptr<DxcLibrary> dxc;
};

#endif // DOSBOX_SHADER_COMPILER_H
