// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "private/shader_compiler.h"

#include <algorithm>
#include <cassert>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <glslang/SPIRV/GlslangToSpv.h>
#include <spirv_cross/spirv_glsl.hpp>
#include <spirv_cross/spirv_hlsl.hpp>
#include <spirv_cross/spirv_msl.hpp>

#include "private/shader_compiler_dxc.h"
#include "utils/checks.h"

CHECK_NARROWING();

// How the code is laid out: the free functions below are the steps of the
// compile chain, in the order `ShaderCompiler::CompileSteps()` (at the end of
// the file) calls them:
//
//   1. compile_to_spirv()         Vulkan GLSL to SPIR-V, both stages
//   2. check_stage_names_match()  vertex outputs and fragment inputs agree
//   3. assign_sdl_gpu_layout()    descriptor sets and bindings for SDL GPU
//   4. reflect()                  read the samplers and the uniform block
//   5. to_glsl330(), to_msl(),    SPIR-V to the target's language
//      to_hlsl()
//   6. DxcLibrary::CompileToDxil()  HLSL to DXIL, in
//                                   shader_compiler_dxc.cpp

namespace {

// SPIR-V is a sequence of 32-bit words. The first few words are a header;
// every instruction after that starts with one word for its opcode and
// length, followed by its operands. In memory, the words are in the byte
// order of the computer; the compiled `.spv` files store them little-endian
// (see `to_bytes()`).
using Spirv = std::vector<uint32_t>;

struct SpirvProgram {
	Spirv vertex   = {};
	Spirv fragment = {};
};

// SDL GPU's descriptor sets; see the top of shader_compiler.h
constexpr uint32_t VertexSamplerSet   = 0;
constexpr uint32_t VertexUniformSet   = 1;
constexpr uint32_t FragmentSamplerSet = 2;
constexpr uint32_t FragmentUniformSet = 3;

uint32_t get_sampler_set(const ShaderStage stage)
{
	return (stage == ShaderStage::Vertex) ? VertexSamplerSet : FragmentSamplerSet;
}

uint32_t get_uniform_set(const ShaderStage stage)
{
	return (stage == ShaderStage::Vertex) ? VertexUniformSet : FragmentUniformSet;
}

// Appends glslang's `messages`, if any, to `log` as "<prefix>: <messages>"
std::string append_log(const std::string& log, const std::string_view prefix,
                       const char* messages)
{
	if (messages == nullptr || *messages == '\0') {
		return log;
	}
	return log + std::string(prefix) + ": " + messages;
}

// glslang has global state that must be set up once per process before the
// first compilation. A function-local static runs the set-up exactly once.
void initialise_glslang()
{
	[[maybe_unused]] static const auto initialised = glslang::InitializeProcess();
	assert(initialised);
}

// Step 1: compiles both stages of the Vulkan GLSL `source` to SPIR-V.
//
// glslang works in three phases, much like a C compiler:
//
//   - parse: preprocess and compile each stage on its own (`TShader`)
//
//   - link: combine the stages into one program (`TProgram`) and check that
//     they agree with each other
//
//   - I/O mapping: assign location and binding numbers to the inputs,
//     outputs, samplers and uniform blocks that don't have them
//
// Then each stage's intermediate form is turned into SPIR-V.
std::variant<SpirvProgram, std::string> compile_to_spirv(const std::string_view source)
{
	initialise_glslang();

	// glslang takes C-style string pointers and lengths
	const auto source_ptr    = source.data();
	const auto source_length = static_cast<int>(source.size());

	auto setup = [&](glslang::TShader& shader,
	                 const EShLanguage language,
	                 const char* preamble) {
		shader.setStringsWithLengths(&source_ptr, &source_length, 1);

		// The preamble is text glslang inserts after the source's
		// `#version` line. We use it to define `VERTEX` or `FRAGMENT`,
		// so the source compiles as one stage or the other.
		shader.setPreamble(preamble);

		// The input is GLSL with Vulkan semantics, i.e. Vulkan GLSL.
		// 100 is the version of those semantics; it's also the value of
		// the `VULKAN` macro the source can test.
		shader.setEnvInput(glslang::EShSourceGlsl,
		                   language,
		                   glslang::EShClientVulkan,
		                   100);

		// Target the oldest Vulkan and SPIR-V versions. We use no newer
		// features, and SPIRV-Cross reads these everywhere.
		shader.setEnvClient(glslang::EShClientVulkan,
		                    glslang::EShTargetVulkan_1_0);

		shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);

		// Vulkan GLSL requires every sampler and uniform block to have
		// a binding number, and every value passed between stages (e.g.
		// `v_texCoord`) to have a location number. Our shaders leave
		// most of them out, so let glslang assign the missing ones. The
		// bindings are replaced with SDL GPU's in step 3 anyway.
		shader.setAutoMapBindings(true);
		shader.setAutoMapLocations(true);
	};

	glslang::TShader vertex(EShLangVertex);
	glslang::TShader fragment(EShLangFragment);

	setup(vertex, EShLangVertex, "#define VERTEX 1\n");
	setup(fragment, EShLangFragment, "#define FRAGMENT 1\n");

	// Report errors for anything SPIR-V or Vulkan doesn't allow, e.g. a
	// loose `uniform float FOO;` outside a uniform block
	const auto messages = static_cast<EShMessages>(EShMsgSpvRules |
	                                               EShMsgVulkanRules);

	// The GLSL version to assume if the source has no `#version` line
	constexpr auto DefaultVersion = 100;

	// Forward-compatible mode rejects deprecated OpenGL features; it
	// doesn't apply to Vulkan GLSL
	constexpr auto ForwardCompatible = false;

	// `GetDefaultResources()` is glslang's table of implementation limits,
	// e.g. the maximum number of textures. Ours are far below them.
	std::string log = {};

	// Parse both stages before reporting, so the log shows the errors
	const auto vertex_ok = vertex.parse(GetDefaultResources(),
	                                    DefaultVersion,
	                                    ForwardCompatible,
	                                    messages);
	log = append_log(log, "Vertex stage", vertex.getInfoLog());

	const auto fragment_ok = fragment.parse(GetDefaultResources(),
	                                        DefaultVersion,
	                                        ForwardCompatible,
	                                        messages);
	log = append_log(log, "Fragment stage", fragment.getInfoLog());

	if (!vertex_ok || !fragment_ok) {
		return log;
	}

	glslang::TProgram program = {};
	program.addShader(&vertex);
	program.addShader(&fragment);

	if (!program.link(messages)) {
		return append_log(log, "Link", program.getInfoLog());
	}

	// Assign the missing binding and location numbers. A vertex output and
	// a fragment input with the same name get the same location, so e.g.
	// `v_texCoord` in the vertex stage connects to `v_texCoord` in the
	// fragment stage.
	const std::unique_ptr<glslang::TIoMapper> io_mapper(
	        glslang::GetGlslIoMapper());

	const std::unique_ptr<glslang::TIoMapResolver> resolver(
	        program.getGlslIoResolver(EShLangVertex));

	if (!program.mapIO(resolver.get(), io_mapper.get())) {
		return append_log(log, "I/O mapping", program.getInfoLog());
	}

	// Leave the optimiser off, so the GLSL, HLSL and MSL that SPIRV-Cross
	// writes from the SPIR-V follow the original source closely. The
	// shaders are small; the GPU drivers optimise them anyway.
	glslang::SpvOptions options = {};
	options.disableOptimizer    = true;

	SpirvProgram spirv = {};
	glslang::GlslangToSpv(*program.getIntermediate(EShLangVertex),
	                      spirv.vertex,
	                      &options);
	glslang::GlslangToSpv(*program.getIntermediate(EShLangFragment),
	                      spirv.fragment,
	                      &options);
	return spirv;
}

// Step 2: checks that every fragment input has a vertex output of the same
// name. The I/O mapping in step 1 connects the stages by name; a fragment
// input without a matching output, e.g. because of a typo, would still get a
// location of its own and compile, but read undefined values at run time.
//
// Returns the error text, or nothing if the names match.
std::optional<std::string> check_stage_names_match(const SpirvProgram& spirv)
{
	const spirv_cross::Compiler vertex(spirv.vertex);
	const spirv_cross::Compiler fragment(spirv.fragment);

	const auto outputs = vertex.get_shader_resources().stage_outputs;
	const auto inputs  = fragment.get_shader_resources().stage_inputs;

	for (const auto& input : inputs) {
		if (std::ranges::find(outputs, input.name, &spirv_cross::Resource::name) ==
		    outputs.end()) {
			return "Fragment input '" + input.name +
			       "' has no vertex output of the same name";
		}
	}
	return {};
}

// Step 3: puts the samplers and the uniform block of one stage into the
// descriptor sets SDL GPU expects, and numbers them within each set from 0.
//
// Why: SDL GPU requires these sets (see `SDL_CreateGPUShader()`):
//
//   - set 0: vertex samplers
//   - set 1: vertex uniforms
//   - set 2: fragment samplers
//   - set 3: fragment uniforms
//
// Our shaders don't write set numbers, so glslang puts everything in set 0.
// Only vertex samplers belong there, so this step moves every other
// resource into its SDL GPU set.
//
// How: SPIR-V is a list of 32-bit words, which we patch in memory, before
// `to_bytes()` writes them out little-endian. The set and binding of a
// resource are stored in instructions like
// `OpDecorate %INPUT_TEXTURE_0 Binding 1`, whose last word is the number.
// For each number, we:
//
//   - ask SPIRV-Cross where its word is, with
//     `get_binary_offset_for_decoration()`
//   - overwrite that word with SDL GPU's number
//
// Nothing else in the SPIR-V changes.
//
// The alternative is writing the numbers in each shader, as SDL GPU's
// documentation expects, e.g.
// `layout(set = 2, binding = 0) uniform sampler2D INPUT_TEXTURE_0;`. We
// don't, because:
//
//   - The uniform block is declared once for both stages, but needs set 1 in
//     the vertex stage and set 3 in the fragment stage, so every shader
//     would need a macro for it. GLSL 330 doesn't allow `binding` either,
//     so every shader would also need `#version 450` or an extension.
//
//   - Shader authors would have to learn SDL GPU's numbering, and shaders
//     converted from elsewhere would have to be renumbered.
//
//   - It saves no code: a shader with wrong numbers would compile but fail
//     on SDL GPU, so this step would have to check every number instead.
//
// glslang's options can't assign these sets either: it can only put all
// resources of a stage into one set, unless we list every resource by name
// in advance, or replace its I/O resolver, an interface of about 20 methods.
//
// Returns the patched SPIR-V, or the error text.
std::variant<Spirv, std::string> assign_sdl_gpu_layout(const Spirv& spirv,
                                                       const ShaderStage stage)
{
	const spirv_cross::Compiler compiler(spirv);
	const auto resources = compiler.get_shader_resources();

	// We only patch combined samplers (e.g. `sampler2D`) and one uniform
	// block. Any other resource would stay in set 0 and fail only when
	// SDL GPU creates the pipeline, so reject it here.
	const auto unsupported = {&resources.separate_images,
	                          &resources.separate_samplers,
	                          &resources.storage_buffers,
	                          &resources.storage_images,
	                          &resources.push_constant_buffers,
	                          &resources.subpass_inputs,
	                          &resources.atomic_counters,
	                          &resources.acceleration_structures,
	                          &resources.gl_plain_uniforms,
	                          &resources.tensors,
	                          &resources.shader_record_buffers};

	if (std::ranges::any_of(unsupported,
	                        [](const auto list) { return !list->empty(); })) {
		return "Only combined samplers and one uniform block are supported";
	}
	if (resources.uniform_buffers.size() > 1) {
		return "Only one uniform block is supported";
	}

	auto patched = spirv;

	// Overwrites the value of `decoration` on `resource`. Returns false if
	// the resource doesn't have that decoration.
	auto patch = [&](const spirv_cross::Resource& resource,
	                 const spv::Decoration decoration,
	                 const uint32_t value) {
		uint32_t word_offset = 0;
		if (!compiler.get_binary_offset_for_decoration(resource.id,
		                                               decoration,
		                                               word_offset)) {
			return false;
		}
		patched[word_offset] = value;
		return true;
	};

	// Gives `resource` its set and binding. Returns the error text, or
	// nothing on success.
	auto assign = [&](const spirv_cross::Resource& resource,
	                  const uint32_t set,
	                  const uint32_t binding) -> std::optional<std::string> {
		// SDL GPU binds one texture or uniform buffer per binding
		if (!compiler.get_type(resource.type_id).array.empty()) {
			return "'" + resource.name + "': arrays are not supported";
		}

		// glslang always writes both, so this is only a safeguard
		if (!patch(resource, spv::DecorationDescriptorSet, set) ||
		    !patch(resource, spv::DecorationBinding, binding)) {
			return "'" + resource.name + "' has no set or binding";
		}
		return {};
	};

	// Number the samplers in the order SPIRV-Cross lists them. That's not
	// always the order they're declared in, so the renderer must bind the
	// textures by the names step 4 records, which are in the same order.
	uint32_t binding = 0;
	for (const auto& sampler : resources.sampled_images) {
		if (const auto error = assign(sampler, get_sampler_set(stage), binding)) {
			return "Sampler " + *error;
		}
		++binding;
	}

	// The one uniform block is binding 0 of its set
	for (const auto& block : resources.uniform_buffers) {
		if (const auto error = assign(block, get_uniform_set(stage), 0)) {
			return "Uniform block " + *error;
		}
	}
	return patched;
}

// Returns the GLSL spelling of a uniform block member's type, e.g. "float",
// "vec2", "mat4" or "float[4]", for the reflection data
std::string get_type_name(const spirv_cross::SPIRType& type)
{
	using BaseType = spirv_cross::SPIRType::BaseType;

	std::string name = {};

	// SPIRV-Cross describes a type by its base type (float, int, ...), its
	// number of components (`vecsize`), its number of columns (more than 1
	// for matrices) and its array sizes
	if (type.columns > 1) {
		// Matrices are always float. GLSL writes a square matrix as
		// `matN`, others as `matCxR`: columns by rows.
		name = "mat" + std::to_string(type.columns);
		if (type.columns != type.vecsize) {
			name += "x" + std::to_string(type.vecsize);
		}
	} else {
		// Vectors are `vecN` for float, `ivecN`, `uvecN` and `bvecN`
		// for the others
		auto prefix = std::string{};
		auto scalar = std::string{};

		switch (type.basetype) {
		case BaseType::Float: scalar = "float"; break;
		case BaseType::Int:
			scalar = "int";
			prefix = "i";
			break;
		case BaseType::UInt:
			scalar = "uint";
			prefix = "u";
			break;
		case BaseType::Boolean:
			scalar = "bool";
			prefix = "b";
			break;
		default: scalar = "unknown"; break;
		}
		name = (type.vecsize > 1)
		             ? prefix + "vec" + std::to_string(type.vecsize)
		             : scalar;
	}

	for (const auto size : type.array) {
		name += "[" + std::to_string(size) + "]";
	}
	return name;
}

// What step 4 reads from one stage
struct StageResult {
	ShaderStageReflection stage = {};

	std::string uniform_block_name      = {};
	int uniform_block_size_bytes        = 0;
	std::vector<ShaderUniform> uniforms = {};
};

// Step 4, for one stage: reads the names of its samplers, and the name,
// size and members of its uniform block, if it has one
StageResult reflect_stage(const Spirv& spirv)
{
	const spirv_cross::Compiler compiler(spirv);
	const auto resources = compiler.get_shader_resources();

	StageResult result = {};

	// Same order as the bindings from step 3
	for (const auto& sampler : resources.sampled_images) {
		result.stage.samplers.push_back(compiler.get_name(sampler.id));
	}

	for (const auto& block : resources.uniform_buffers) {
		// In `uniform Params { float FOO; } params;`, the block's
		// struct type is `Params` and the variable is `params`. OpenGL
		// finds a block by its type name, so that's the name we record.
		const auto& type = compiler.get_type(block.base_type_id);

		result.stage.uses_uniform_block = true;

		result.uniform_block_name = compiler.get_name(block.base_type_id);
		result.uniform_block_size_bytes = static_cast<int>(
		        compiler.get_declared_struct_size(type));

		// Vulkan GLSL lays uniform blocks out by the std140 rules, and
		// the SPIR-V records each member's offset. SPIRV-Cross reads
		// them back for us.
		for (uint32_t i = 0; i < type.member_types.size(); ++i) {
			const auto& member_type = compiler.get_type(
			        type.member_types[i]);

			const auto offset_bytes = static_cast<int>(
			        compiler.type_struct_member_offset(type, i));

			const auto size_bytes = static_cast<int>(
			        compiler.get_declared_struct_member_size(type, i));

			result.uniforms.push_back(
			        {compiler.get_member_name(block.base_type_id, i),
			         get_type_name(member_type),
			         offset_bytes,
			         size_bytes});
		}
	}
	return result;
}

bool are_same_uniforms(const std::vector<ShaderUniform>& a,
                       const std::vector<ShaderUniform>& b)
{
	if (a.size() != b.size()) {
		return false;
	}
	for (size_t i = 0; i < a.size(); ++i) {
		if (a[i].name != b[i].name || a[i].type != b[i].type ||
		    a[i].offset_bytes != b[i].offset_bytes ||
		    a[i].size_bytes != b[i].size_bytes) {
			return false;
		}
	}
	return true;
}

bool are_same_blocks(const StageResult& a, const StageResult& b)
{
	return (a.uniform_block_name == b.uniform_block_name) &&
	       (a.uniform_block_size_bytes == b.uniform_block_size_bytes) &&
	       are_same_uniforms(a.uniforms, b.uniforms);
}

// Step 4: reads the samplers and the uniform block of both stages, and
// checks that the stages share one block.
//
// The renderer sets a shader parameter once, by name, in one buffer, and
// gives that same buffer to both stages. So if both stages have a uniform
// block, it must be the same block, which is the case when the source
// declares it once, outside the `#if defined(VERTEX)` and
// `#elif defined(FRAGMENT)` parts.
//
// Returns the reflection data, or the error text.
std::variant<ShaderReflection, std::string> reflect(const SpirvProgram& spirv)
{
	const auto vertex   = reflect_stage(spirv.vertex);
	const auto fragment = reflect_stage(spirv.fragment);

	const auto both_stages_have_block = vertex.stage.uses_uniform_block &&
	                                    fragment.stage.uses_uniform_block;

	if (both_stages_have_block && !are_same_blocks(vertex, fragment)) {
		return "The vertex and fragment stages must share one uniform "
		       "block; declare it once, before '#if defined(VERTEX)'";
	}

	// Take the block from whichever stage has one. A block declared before
	// `#if defined(VERTEX)` is in both stages, even in one that doesn't
	// read it; a block declared inside one stage's part is only in that
	// stage.
	const auto& block = vertex.stage.uses_uniform_block ? vertex : fragment;

	ShaderReflection reflection = {};

	reflection.uniform_block_name       = block.uniform_block_name;
	reflection.uniform_block_size_bytes = block.uniform_block_size_bytes;
	reflection.uniforms                 = block.uniforms;

	reflection.vertex   = vertex.stage;
	reflection.fragment = fragment.stage;

	return reflection;
}

// Returns the SPIR-V words as bytes, least significant byte first
// (little-endian), whatever the byte order of the computer running this.
// SDL GPU takes SPIR-V as bytes in this order.
std::vector<uint8_t> to_bytes(const Spirv& spirv)
{
	std::vector<uint8_t> bytes = {};
	bytes.reserve(spirv.size() * sizeof(uint32_t));

	for (const auto word : spirv) {
		bytes.push_back(static_cast<uint8_t>(word & 0xff));
		bytes.push_back(static_cast<uint8_t>((word >> 8) & 0xff));
		bytes.push_back(static_cast<uint8_t>((word >> 16) & 0xff));
		bytes.push_back(static_cast<uint8_t>((word >> 24) & 0xff));
	}
	return bytes;
}

std::vector<uint8_t> to_bytes(const std::string& text)
{
	return {text.begin(), text.end()};
}

// Step 5 for OpenGL: translates one stage's SPIR-V into GLSL 330 source
std::string to_glsl330(const Spirv& spirv)
{
	// `CompilerGLSL` is SPIRV-Cross' translator to GLSL
	spirv_cross::CompilerGLSL glsl(spirv);

	auto options    = glsl.get_common_options();
	options.version = 330;

	// Desktop GLSL, not GLSL ES
	options.es = false;

	// Write OpenGL GLSL, not Vulkan GLSL: no descriptor sets
	options.vulkan_semantics = false;

	// Don't write `layout(binding = N)` on samplers and uniform blocks.
	// That needs GLSL 4.20 or the GL_ARB_shading_language_420pack
	// extension, and OpenGL on macOS stops at 4.1. Instead, the OpenGL
	// renderer binds the samplers and the uniform block by name.
	options.enable_420pack_extension = false;

	glsl.set_common_options(options);

	return glsl.compile();
}

// Step 5 for Direct3D 12: translates one stage's SPIR-V into HLSL source.
//
// SPIRV-Cross turns a descriptor set into a register space and a binding
// into a register number, e.g. `register(t0, space2)` for the first fragment
// sampler. That's where SDL GPU binds resources on Direct3D 12.
std::string to_hlsl(const Spirv& spirv)
{
	spirv_cross::CompilerHLSL hlsl(spirv);

	// Shader model 6.0: the oldest DXC compiles to DXIL
	auto options         = hlsl.get_hlsl_options();
	options.shader_model = 60;
	hlsl.set_hlsl_options(options);

	return hlsl.compile();
}

struct MslStage {
	std::string source      = {};
	std::string entry_point = {};
};

// Step 5 for Metal: translates one stage's SPIR-V into MSL source.
//
// Metal has no descriptor sets. Each resource kind has its own numbered
// slots instead: `[[texture(n)]]`, `[[sampler(n)]]` and `[[buffer(n)]]`.
//
// We tell SPIRV-Cross which slot each set and binding goes to, following
// SDL GPU's order: the samplers' textures and samplers from slot 0 in
// binding order, the uniform block in buffer slot 0.
MslStage to_msl(const Spirv& spirv, const ShaderStage stage)
{
	spirv_cross::CompilerMSL msl(spirv);

	// MSL 2.4 for macOS: supported from macOS 12, the oldest version the
	// `.metallib` files are built for
	auto options     = msl.get_msl_options();
	options.platform = spirv_cross::CompilerMSL::Options::macOS;

	options.set_msl_version(2, 4);

	msl.set_msl_options(options);

	const auto model = (stage == ShaderStage::Vertex)
	                         ? spv::ExecutionModelVertex
	                         : spv::ExecutionModelFragment;

	const auto resources = msl.get_shader_resources();

	uint32_t index = 0;
	for (const auto& sampler : resources.sampled_images) {
		spirv_cross::MSLResourceBinding binding = {};

		binding.stage = model;

		binding.desc_set = msl.get_decoration(sampler.id,
		                                      spv::DecorationDescriptorSet);

		binding.binding = msl.get_decoration(sampler.id,
		                                     spv::DecorationBinding);

		binding.count       = 1;
		binding.msl_texture = index;
		binding.msl_sampler = index;

		msl.add_msl_resource_binding(binding);
		++index;
	}
	for (const auto& block : resources.uniform_buffers) {
		spirv_cross::MSLResourceBinding binding = {};

		binding.stage = model;

		binding.desc_set = msl.get_decoration(block.id,
		                                      spv::DecorationDescriptorSet);

		binding.binding = msl.get_decoration(block.id, spv::DecorationBinding);
		binding.count      = 1;
		binding.msl_buffer = 0;

		msl.add_msl_resource_binding(binding);
	}

	auto source = msl.compile();

	// MSL is based on C++, where `main` is reserved, so SPIRV-Cross renames
	// the entry function (to `main0`); ask it for the new name
	return {std::move(source), msl.get_cleansed_entry_point_name("main", model)};
}

} // namespace

ShaderCompiler::ShaderCompiler()  = default;
ShaderCompiler::~ShaderCompiler() = default;

std::variant<CompiledShader, std::string> ShaderCompiler::Compile(
        const std::string_view source, const ShaderTarget target)
{
	try {
		return CompileSteps(source, target);
	} catch (const spirv_cross::CompilerError& error) {
		return std::string("SPIRV-Cross: ") + error.what();
	}
}

std::variant<CompiledShader, std::string> ShaderCompiler::CompileSteps(
        const std::string_view source, const ShaderTarget target)
{
	// Each step returns either its result or the error text; on an error,
	// stop and return the text

	// Step 1
	const auto spirv = compile_to_spirv(source);
	if (const auto error = std::get_if<std::string>(&spirv)) {
		return *error;
	}
	const auto& program = std::get<SpirvProgram>(spirv);

	// Step 2
	if (const auto error = check_stage_names_match(program)) {
		return *error;
	}

	// Step 3
	const auto vertex_layout = assign_sdl_gpu_layout(program.vertex,
	                                                 ShaderStage::Vertex);
	if (const auto error = std::get_if<std::string>(&vertex_layout)) {
		return "Vertex stage: " + *error;
	}
	const auto fragment_layout = assign_sdl_gpu_layout(program.fragment,
	                                                   ShaderStage::Fragment);
	if (const auto error = std::get_if<std::string>(&fragment_layout)) {
		return "Fragment stage: " + *error;
	}
	const auto& vertex   = std::get<Spirv>(vertex_layout);
	const auto& fragment = std::get<Spirv>(fragment_layout);

	// Step 4, on the patched SPIR-V
	const auto reflection = reflect({vertex, fragment});
	if (const auto error = std::get_if<std::string>(&reflection)) {
		return *error;
	}

	CompiledShader shader = {};
	shader.reflection     = std::get<ShaderReflection>(reflection);

	// Steps 5 and 6
	switch (target) {
	case ShaderTarget::Spirv:
		// Vulkan runs the SPIR-V as it is
		shader.vertex   = {to_bytes(vertex), "main"};
		shader.fragment = {to_bytes(fragment), "main"};
		break;

	case ShaderTarget::Glsl330:
		shader.vertex   = {to_bytes(to_glsl330(vertex)), "main"};
		shader.fragment = {to_bytes(to_glsl330(fragment)), "main"};
		break;

	case ShaderTarget::Msl: {
		const auto msl_vertex = to_msl(vertex, ShaderStage::Vertex);
		const auto msl_fragment = to_msl(fragment, ShaderStage::Fragment);

		shader.vertex = {to_bytes(msl_vertex.source), msl_vertex.entry_point};
		shader.fragment = {to_bytes(msl_fragment.source),
		                   msl_fragment.entry_point};
	} break;

	case ShaderTarget::Dxil: {
		if (!dxc) {
			auto loaded = DxcLibrary::Load();
			if (const auto error = std::get_if<std::string>(&loaded)) {
				return *error;
			}
			dxc = std::move(std::get<std::unique_ptr<DxcLibrary>>(loaded));
		}

		const auto dxil_vertex = dxc->CompileToDxil(to_hlsl(vertex),
		                                            ShaderStage::Vertex);
		if (const auto error = std::get_if<std::string>(&dxil_vertex)) {
			return "Vertex stage: " + *error;
		}
		const auto dxil_fragment = dxc->CompileToDxil(to_hlsl(fragment),
		                                              ShaderStage::Fragment);
		if (const auto error = std::get_if<std::string>(&dxil_fragment)) {
			return "Fragment stage: " + *error;
		}
		shader.vertex = {std::get<std::vector<uint8_t>>(dxil_vertex), "main"};
		shader.fragment = {std::get<std::vector<uint8_t>>(dxil_fragment),
		                   "main"};
	} break;
	}

	return shader;
}
