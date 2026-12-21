// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

// Compiles the bundled Vulkan GLSL shaders ahead of time for every output.
// Run by the `Compile shaders` workflow on the `vv/sdl-gpu-shader-build`
// branch after changing a bundled shader. The workflow also compiles the MSL
// to metallib on macOS; its output, without the MSL, is checked in.
//
//   shader_compiler <shaders dir> <output dir>
//
// Every `.glsl` file under <shaders dir> with `#pragma dialect vulkan` is
// compiled; other files are skipped. For `crt/crt-hyllian.glsl`, the output
// is:
//
//   <output dir>/crt/crt-hyllian.vert.spv       SPIR-V (Vulkan)
//   <output dir>/crt/crt-hyllian.vert.msl       MSL (Metal, for metallib)
//   <output dir>/crt/crt-hyllian.vert.dxil      DXIL (Direct3D 12)
//   <output dir>/crt/crt-hyllian.vert.glsl330   GLSL 330 (OpenGL)
//   <output dir>/crt/crt-hyllian.frag.*         the same for the fragment stage
//   <output dir>/crt/crt-hyllian.json           reflection data
//
// Needs every compiler, so it runs on Windows only (DXC).

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "json/json.h"

#include "private/shader_compiler.h"
#include "utils/checks.h"

CHECK_NARROWING();

namespace {

namespace fs = std::filesystem;

struct TargetInfo {
	ShaderTarget target   = {};
	std::string name      = {};
	std::string extension = {};
};

const std::vector<TargetInfo> Targets = {
        {  ShaderTarget::Spirv,   "spirv",     "spv"},
        {    ShaderTarget::Msl,     "msl",     "msl"},
        {   ShaderTarget::Dxil,    "dxil",    "dxil"},
        {ShaderTarget::Glsl330, "glsl330", "glsl330"},
};

struct FileCloser {
	void operator()(std::FILE* file) const
	{
		std::fclose(file);
	}
};

using File = std::unique_ptr<std::FILE, FileCloser>;

std::optional<std::string> read_file(const fs::path& path)
{
	const File file(std::fopen(path.string().c_str(), "rb"));
	if (!file) {
		return {};
	}

	std::string contents = {};
	char buffer[4096]    = {};

	size_t bytes_read = 0;
	while ((bytes_read = std::fread(buffer, 1, sizeof(buffer), file.get())) > 0) {
		contents.append(buffer, bytes_read);
	}
	return contents;
}

bool write_file(const fs::path& path, const std::vector<uint8_t>& contents)
{
	File file(std::fopen(path.string().c_str(), "wb"));
	if (!file) {
		return false;
	}
	const auto is_written = std::fwrite(contents.data(),
	                                    1,
	                                    contents.size(),
	                                    file.get()) == contents.size();

	return (std::fclose(file.release()) == 0) && is_written;
}

std::vector<std::string_view> split_words(const std::string_view line)
{
	auto is_space = [](const char c) {
		return c == ' ' || c == '\t' || c == '\r';
	};

	std::vector<std::string_view> words = {};

	size_t pos = 0;
	while (pos < line.size()) {
		while (pos < line.size() && is_space(line[pos])) {
			++pos;
		}
		const auto start = pos;
		while (pos < line.size() && !is_space(line[pos])) {
			++pos;
		}
		if (pos > start) {
			words.push_back(line.substr(start, pos - start));
		}
	}
	return words;
}

bool is_vulkan_glsl(const std::string_view source)
{
	size_t pos = 0;
	while (pos < source.size()) {
		auto end = source.find('\n', pos);
		if (end == std::string_view::npos) {
			end = source.size();
		}
		const auto words = split_words(source.substr(pos, end - pos));
		if (words.size() == 3 && words[0] == "#pragma" &&
		    words[1] == "dialect" && words[2] == "vulkan") {
			return true;
		}
		pos = end + 1;
	}
	return false;
}

nlohmann::ordered_json stage_to_json(const ShaderStageReflection& stage)
{
	return {
	        {          "samplers",           stage.samplers},
	        {"uses_uniform_block", stage.uses_uniform_block}
        };
}

nlohmann::ordered_json reflection_to_json(const ShaderReflection& reflection,
                                          const nlohmann::ordered_json& entry_points)
{
	auto uniforms = nlohmann::ordered_json::array();
	for (const auto& uniform : reflection.uniforms) {
		uniforms.push_back({
		        {        "name",         uniform.name},
		        {        "type",         uniform.type},
		        {"offset_bytes", uniform.offset_bytes},
		        {  "size_bytes",   uniform.size_bytes}
                });
	}

	return {
	        {"uniform_block",
	         {{"name", reflection.uniform_block_name},
                 {"size_bytes", reflection.uniform_block_size_bytes},
                 {"uniforms", uniforms}}                            },
	        {       "vertex",   stage_to_json(reflection.vertex)},
	        {     "fragment", stage_to_json(reflection.fragment)},
	        { "entry_points",                       entry_points}
        };
}

std::optional<std::string> compile_shader(ShaderCompiler& compiler,
                                          const std::string& source,
                                          const fs::path& output_stem)
{
	std::error_code ec = {};
	fs::create_directories(output_stem.parent_path(), ec);
	if (ec) {
		return "Cannot create '" + output_stem.parent_path().string() + "'";
	}

	auto entry_points = nlohmann::ordered_json::object();

	std::optional<ShaderReflection> reflection = {};

	for (const auto& target : Targets) {
		const auto result = compiler.Compile(source, target.target);
		if (const auto error = std::get_if<std::string>(&result)) {
			return target.name + ": " + *error;
		}
		const auto& shader = std::get<CompiledShader>(result);

		const auto write_stage = [&](const CompiledStage& stage,
		                             const std::string& stage_name) {
			auto path = output_stem;
			path += "." + stage_name + "." + target.extension;
			return write_file(path, stage.code);
		};

		if (!write_stage(shader.vertex, "vert") ||
		    !write_stage(shader.fragment, "frag")) {
			return "Cannot write the " + target.name + " output";
		}

		entry_points[target.name] = {
		        {  "vertex",   shader.vertex.entry_point},
		        {"fragment", shader.fragment.entry_point}
                };

		reflection = shader.reflection;
	}

	const auto json = reflection_to_json(*reflection, entry_points).dump(2) + "\n";

	auto json_path = output_stem;
	json_path += ".json";

	if (!write_file(json_path, {json.begin(), json.end()})) {
		return "Cannot write '" + json_path.string() + "'";
	}
	return {};
}

} // namespace

int main(int argc, char* argv[])
{
	if (argc != 3) {
		std::fprintf(stderr,
		             "Usage: shader_compiler <shaders dir> <output dir>\n");
		return 1;
	}

	const fs::path shaders_dir = argv[1];
	const fs::path output_dir  = argv[2];

	std::error_code ec = {};

	std::vector<fs::path> sources = {};
	for (const auto& entry : fs::recursive_directory_iterator(shaders_dir, ec)) {
		if (entry.is_regular_file() && entry.path().extension() == ".glsl") {
			sources.push_back(entry.path());
		}
	}
	if (ec) {
		std::fprintf(stderr,
		             "Cannot read '%s'\n",
		             shaders_dir.string().c_str());
		return 1;
	}
	std::ranges::sort(sources);

	ShaderCompiler compiler = {};

	auto num_compiled = 0;
	auto num_failed   = 0;

	for (const auto& path : sources) {
		const auto relative_path = path.lexically_relative(shaders_dir);
		const auto name          = relative_path.generic_string();

		const auto source = read_file(path);
		if (!source) {
			std::fprintf(stderr, "%s: cannot read\n", name.c_str());
			++num_failed;
			continue;
		}
		if (!is_vulkan_glsl(*source)) {
			std::printf("%s: skipped (OpenGL GLSL)\n", name.c_str());
			continue;
		}

		auto output_stem = output_dir / relative_path;
		output_stem.replace_extension();

		if (const auto error = compile_shader(compiler, *source, output_stem)) {
			std::fprintf(stderr, "%s: %s\n", name.c_str(), error->c_str());
			++num_failed;
			continue;
		}
		std::printf("%s: compiled\n", name.c_str());
		++num_compiled;
	}

	std::printf("%d compiled, %d failed\n", num_compiled, num_failed);

	return num_failed == 0 ? 0 : 1;
}
