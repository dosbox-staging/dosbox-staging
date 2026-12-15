// Throwaway prototype of the planned ShaderCompiler (experiment 3).

#include "compiler.h"

#include <chrono>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <glslang/SPIRV/GlslangToSpv.h>
#include <spirv-tools/libspirv.hpp>
#include <spirv_cross/spirv_glsl.hpp>
#include <spirv_cross/spirv_hlsl.hpp>
#include <spirv_cross/spirv_msl.hpp>

namespace {

void ensure_glslang_initialised()
{
	static const bool initialised = glslang::InitializeProcess();
	if (!initialised) {
		throw std::runtime_error("glslang::InitializeProcess failed");
	}
}

int sampler_set(const Stage stage)
{
	return stage == Stage::Vertex ? 0 : 2;
}

int uniform_set(const Stage stage)
{
	return stage == Stage::Vertex ? 1 : 3;
}

std::string type_name(const spirv_cross::SPIRType& type)
{
	using BaseType = spirv_cross::SPIRType::BaseType;

	std::string base = {};
	switch (type.basetype) {
	case BaseType::Float: base = "float"; break;
	case BaseType::Int: base = "int"; break;
	case BaseType::UInt: base = "uint"; break;
	case BaseType::Boolean: base = "bool"; break;
	default: base = "other"; break;
	}
	if (type.columns > 1) {
		return "mat" + std::to_string(type.columns) + "x" +
		       std::to_string(type.vecsize);
	}
	if (type.vecsize > 1) {
		const auto prefix = (base == "float") ? std::string("vec")
		                                      : base.substr(0, 1) + "vec";
		return prefix + std::to_string(type.vecsize);
	}
	return base;
}

} // namespace

double NowMs()
{
	using namespace std::chrono;
	return duration<double, std::milli>(steady_clock::now().time_since_epoch())
	        .count();
}

CompileResult CompileToSpirv(const std::string& source, const IoMapper mapper,
                             CompileTimes* times)
{
	CompileTimes local_times = {};
	if (!times) {
		times = &local_times;
	}
	auto t0 = NowMs();
	ensure_glslang_initialised();
	times->init_ms = NowMs() - t0;

	CompileResult result = {};

	const char* source_ptr = source.c_str();

	glslang::TShader vs(EShLangVertex);
	glslang::TShader fs(EShLangFragment);

	auto setup = [&](glslang::TShader& shader,
	                 const EShLanguage language,
	                 const char* preamble) {
		shader.setStrings(&source_ptr, 1);
		shader.setPreamble(preamble);
		shader.setEnvInput(glslang::EShSourceGlsl,
		                   language,
		                   glslang::EShClientVulkan,
		                   100);
		shader.setEnvClient(glslang::EShClientVulkan,
		                    glslang::EShTargetVulkan_1_0);
		shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);
		shader.setAutoMapBindings(true);
		shader.setAutoMapLocations(true);
	};
	setup(vs, EShLangVertex, "#define VERTEX 1\n");
	setup(fs, EShLangFragment, "#define FRAGMENT 1\n");

	const auto messages = static_cast<EShMessages>(EShMsgSpvRules |
	                                               EShMsgVulkanRules);

	auto append_log = [&](const char* what, const char* log) {
		if (log && *log) {
			result.log += std::string(what) + ": " + log;
		}
	};

	t0 = NowMs();
	const auto vs_ok = vs.parse(GetDefaultResources(), 100, false, messages);
	append_log("vertex parse", vs.getInfoLog());
	const auto fs_ok = fs.parse(GetDefaultResources(), 100, false, messages);
	append_log("fragment parse", fs.getInfoLog());
	times->parse_ms = NowMs() - t0;
	if (!vs_ok || !fs_ok) {
		return result;
	}

	glslang::TProgram program;
	program.addShader(&vs);
	program.addShader(&fs);

	t0                 = NowMs();
	const auto link_ok = program.link(messages);
	times->link_ms     = NowMs() - t0;
	append_log("link", program.getInfoLog());
	if (!link_ok) {
		return result;
	}

	t0          = NowMs();
	bool map_ok = false;
	if (mapper == IoMapper::Glsl) {
		// The resolver must be passed in: with nullptr, TGlslIoMapper keeps
		// a pointer to a resolver local to addStage() and doMap() crashes
		std::unique_ptr<glslang::TIoMapper> io_mapper(glslang::GetGlslIoMapper());
		std::unique_ptr<glslang::TIoMapResolver> resolver(
		        program.getGlslIoResolver(EShLangVertex));
		map_ok = program.mapIO(resolver.get(), io_mapper.get());
	} else {
		map_ok = program.mapIO();
	}
	times->map_ms = NowMs() - t0;
	append_log("mapIO", program.getInfoLog());
	if (!map_ok) {
		result.log += "mapIO failed\n";
		return result;
	}

	glslang::SpvOptions spv_options = {};
	spv_options.disableOptimizer    = true;

	t0                 = NowMs();
	SpirvProgram spirv = {};
	glslang::GlslangToSpv(*program.getIntermediate(EShLangVertex),
	                      spirv.vs,
	                      &spv_options);
	glslang::GlslangToSpv(*program.getIntermediate(EShLangFragment),
	                      spirv.fs,
	                      &spv_options);

	times->spirv_ms = NowMs() - t0;

	result.program = std::move(spirv);
	return result;
}

std::optional<std::string> AssignSdlGpuLayout(Spirv& spirv, const Stage stage)
{
	const spirv_cross::Compiler compiler(spirv);
	const auto resources = compiler.get_shader_resources();

	if (resources.uniform_buffers.size() > 1) {
		return "more than one uniform block";
	}
	if (!resources.separate_images.empty() ||
	    !resources.separate_samplers.empty() ||
	    !resources.storage_buffers.empty() ||
	    !resources.storage_images.empty()) {
		return "unsupported resource kind";
	}

	auto patch = [&](const spirv_cross::ID id,
	                 const spv::Decoration decoration,
	                 const int value) {
		uint32_t word_offset = 0;
		if (!compiler.get_binary_offset_for_decoration(id, decoration, word_offset)) {
			return false;
		}
		spirv[word_offset] = static_cast<uint32_t>(value);
		return true;
	};

	auto binding = 0;
	for (const auto& sampler : resources.sampled_images) {
		if (!patch(sampler.id, spv::DecorationDescriptorSet, sampler_set(stage)) ||
		    !patch(sampler.id, spv::DecorationBinding, binding)) {
			return "sampler '" + sampler.name + "' has no set/binding decoration";
		}
		++binding;
	}
	for (const auto& block : resources.uniform_buffers) {
		if (!patch(block.id, spv::DecorationDescriptorSet, uniform_set(stage)) ||
		    !patch(block.id, spv::DecorationBinding, 0)) {
			return "uniform block '" + block.name +
			       "' has no set/binding decoration";
		}
	}
	return {};
}

Reflection Reflect(const Spirv& spirv)
{
	const spirv_cross::Compiler compiler(spirv);
	const auto resources = compiler.get_shader_resources();

	Reflection reflection = {};

	for (const auto& block : resources.uniform_buffers) {
		const auto& type      = compiler.get_type(block.base_type_id);
		reflection.block_name = compiler.get_name(block.base_type_id);
		reflection.block_set  = static_cast<int>(
                        compiler.get_decoration(block.id, spv::DecorationDescriptorSet));
		reflection.block_binding = static_cast<int>(
		        compiler.get_decoration(block.id, spv::DecorationBinding));
		reflection.block_size = static_cast<int>(
		        compiler.get_declared_struct_size(type));

		for (uint32_t i = 0; i < type.member_types.size(); ++i) {
			BlockMember member = {};
			member.name = compiler.get_member_name(block.base_type_id, i);
			member.type = type_name(compiler.get_type(type.member_types[i]));
			member.offset = static_cast<int>(
			        compiler.type_struct_member_offset(type, i));
			member.size = static_cast<int>(
			        compiler.get_declared_struct_member_size(type, i));
			reflection.members.push_back(member);
		}
	}
	for (const auto& sampler : resources.sampled_images) {
		reflection.samplers.push_back(
		        {compiler.get_name(sampler.id),
		         static_cast<int>(compiler.get_decoration(
		                 sampler.id, spv::DecorationDescriptorSet)),
		         static_cast<int>(compiler.get_decoration(
		                 sampler.id, spv::DecorationBinding))});
	}
	auto varyings = [&](const auto& list, std::vector<Varying>& out) {
		for (const auto& v : list) {
			out.push_back({compiler.get_name(v.id),
			               static_cast<int>(compiler.get_decoration(
			                       v.id, spv::DecorationLocation))});
		}
	};
	varyings(resources.stage_inputs, reflection.inputs);
	varyings(resources.stage_outputs, reflection.outputs);

	reflection.origin_upper_left = compiler.get_execution_mode_bitset().get(
	        spv::ExecutionModeOriginUpperLeft);

	return reflection;
}

std::string ToGlsl330(const Spirv& spirv, const GlslOptions& options)
{
	spirv_cross::CompilerGLSL glsl(spirv);

	auto common                     = glsl.get_common_options();
	common.version                  = 330;
	common.es                       = false;
	common.vulkan_semantics         = false;
	common.enable_420pack_extension = options.enable_420pack;
	glsl.set_common_options(common);

	if (options.active_only) {
		glsl.set_enabled_interface_variables(
		        glsl.get_active_interface_variables());
	}
	if (!options.block_suffix.empty()) {
		for (const auto& block : glsl.get_shader_resources().uniform_buffers) {
			glsl.set_name(block.base_type_id,
			              glsl.get_name(block.base_type_id) +
			                      options.block_suffix);
		}
	}
	return glsl.compile();
}

std::string ToHlsl60(const Spirv& spirv)
{
	spirv_cross::CompilerHLSL hlsl(spirv);

	auto options         = hlsl.get_hlsl_options();
	options.shader_model = 60;
	hlsl.set_hlsl_options(options);

	return hlsl.compile();
}

std::string ToMsl24(const Spirv& spirv, const Stage stage)
{
	spirv_cross::CompilerMSL msl(spirv);

	auto options     = msl.get_msl_options();
	options.platform = spirv_cross::CompilerMSL::Options::macOS;
	options.set_msl_version(2, 4);
	msl.set_msl_options(options);

	const auto model = (stage == Stage::Vertex) ? spv::ExecutionModelVertex
	                                            : spv::ExecutionModelFragment;

	const auto resources = msl.get_shader_resources();

	uint32_t index = 0;
	for (const auto& sampler : resources.sampled_images) {
		spirv_cross::MSLResourceBinding binding = {};
		binding.stage    = model;
		binding.desc_set = msl.get_decoration(sampler.id,
		                                      spv::DecorationDescriptorSet);
		binding.binding  = msl.get_decoration(sampler.id, spv::DecorationBinding);
		binding.count       = 1;
		binding.msl_texture = index;
		binding.msl_sampler = index;
		msl.add_msl_resource_binding(binding);
		++index;
	}
	for (const auto& block : resources.uniform_buffers) {
		spirv_cross::MSLResourceBinding binding = {};
		binding.stage    = model;
		binding.desc_set = msl.get_decoration(block.id,
		                                      spv::DecorationDescriptorSet);
		binding.binding    = msl.get_decoration(block.id, spv::DecorationBinding);
		binding.count      = 1;
		binding.msl_buffer = 0;
		msl.add_msl_resource_binding(binding);
	}
	return msl.compile();
}

std::optional<std::string> ValidateSpirv(const Spirv& spirv)
{
	spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_0);

	std::string messages = {};
	tools.SetMessageConsumer([&](spv_message_level_t, const char*,
	                             const spv_position_t& position,
	                             const char* message) {
		messages += "word " + std::to_string(position.index) + ": " +
		            message + "\n";
	});
	if (tools.Validate(spirv)) {
		return {};
	}
	return messages.empty() ? std::string("invalid") : messages;
}

std::string DisassembleSpirv(const Spirv& spirv)
{
	const spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_0);
	std::string text = {};
	tools.Disassemble(spirv,
	                  &text,
	                  SPV_BINARY_TO_TEXT_OPTION_FRIENDLY_NAMES |
	                          SPV_BINARY_TO_TEXT_OPTION_INDENT);
	return text;
}

std::string ReadFile(const std::string& path)
{
	std::ifstream file(path, std::ios::binary);
	if (!file) {
		throw std::runtime_error("cannot read " + path);
	}
	std::stringstream ss;
	ss << file.rdbuf();
	return ss.str();
}

void WriteFile(const std::string& path, const std::string& text)
{
	std::ofstream file(path, std::ios::binary);
	file << text;
}
