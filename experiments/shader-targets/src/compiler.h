// Throwaway prototype of the planned ShaderCompiler (experiment 3).

#ifndef SHADER_TARGETS_COMPILER_H
#define SHADER_TARGETS_COMPILER_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

using Spirv = std::vector<uint32_t>;

enum class Stage { Vertex, Fragment };

enum class IoMapper {
	// TProgram::mapIO() with no arguments: per-stage default resolver
	Default,
	// TProgram::mapIO(getGlslIoResolver(), GetGlslIoMapper()): cross-stage
	// GLSL mapper
	Glsl,
};

struct SpirvProgram {
	Spirv vs = {};
	Spirv fs = {};
};

struct CompileResult {
	std::optional<SpirvProgram> program = {};
	std::string log                     = {};
};

struct CompileTimes {
	double init_ms  = 0.0;
	double parse_ms = 0.0;
	double link_ms  = 0.0;
	double map_ms   = 0.0;
	double spirv_ms = 0.0;
};

double NowMs();

// Both stages in one glslang program, Vulkan rules, auto-mapped bindings and
// locations.
CompileResult CompileToSpirv(const std::string& source, IoMapper mapper,
                             CompileTimes* times = nullptr);

// Moves samplers and the uniform block into SDL GPU's descriptor sets
// (vertex: samplers set 0, uniforms set 1; fragment: samplers set 2,
// uniforms set 3) by patching the SPIR-V decorations in place. Returns an
// error message on failure.
std::optional<std::string> AssignSdlGpuLayout(Spirv& spirv, Stage stage);

struct BlockMember {
	std::string name = {};
	std::string type = {};
	int offset       = 0;
	int size         = 0;
};

struct Resource {
	std::string name = {};
	int set          = 0;
	int binding      = 0;
};

struct Varying {
	std::string name = {};
	int location     = 0;
};

struct Reflection {
	std::string block_name           = {};
	int block_set                    = -1;
	int block_binding                = -1;
	int block_size                   = 0;
	std::vector<BlockMember> members = {};
	std::vector<Resource> samplers   = {};
	std::vector<Varying> inputs      = {};
	std::vector<Varying> outputs     = {};
	bool origin_upper_left           = false;
};

Reflection Reflect(const Spirv& spirv);

struct GlslOptions {
	bool enable_420pack = true;
	bool active_only    = false;
	// Appended to the uniform block's name, e.g. "_vs"; empty keeps it
	std::string block_suffix = {};
};

std::string ToGlsl330(const Spirv& spirv, const GlslOptions& options);
std::string ToHlsl60(const Spirv& spirv);
std::string ToMsl24(const Spirv& spirv, Stage stage);

// spirv-val with Vulkan 1.0 rules; returns the messages (empty if valid)
std::optional<std::string> ValidateSpirv(const Spirv& spirv);
std::string DisassembleSpirv(const Spirv& spirv);

std::string ReadFile(const std::string& path);
void WriteFile(const std::string& path, const std::string& text);

#endif
