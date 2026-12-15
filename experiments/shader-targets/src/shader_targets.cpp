// Experiment 3: crt-hyllian through glslang, SPIRV-Cross and the native
// compilers. Prints a report; writes the generated code to the output folder.
//
// Usage: shader_targets <shaders dir> <output dir>

#include "compiler.h"
#include "native.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::string shaders_dir = {};
std::string out_dir     = {};

struct PipelineRun {
	CompileTimes compile = {};
	double layout_ms     = 0.0;
	double validate_ms   = 0.0;
	double glsl_ms       = 0.0;
	double hlsl_ms       = 0.0;
	double msl_ms        = 0.0;
	NativeTimes native   = {};
	SpirvProgram spirv   = {};
	std::string glsl_vs  = {};
	std::string glsl_fs  = {};
	std::string hlsl_vs  = {};
	std::string hlsl_fs  = {};
	std::string msl_vs   = {};
	std::string msl_fs   = {};
};

void section(const char* title)
{
	printf("\n==== %s ====\n", title);
}

PipelineRun run_pipeline(const std::string& source, std::string& native_report)
{
	PipelineRun run = {};

	auto compiled = CompileToSpirv(source, IoMapper::Glsl, &run.compile);
	if (!compiled.program) {
		printf("glslang failed:\n%s\n", compiled.log.c_str());
		exit(1);
	}
	run.spirv = *compiled.program;

	auto t0 = NowMs();
	if (const auto error = AssignSdlGpuLayout(run.spirv.vs, Stage::Vertex)) {
		printf("layout failed (vs): %s\n", error->c_str());
		exit(1);
	}
	if (const auto error = AssignSdlGpuLayout(run.spirv.fs, Stage::Fragment)) {
		printf("layout failed (fs): %s\n", error->c_str());
		exit(1);
	}
	run.layout_ms = NowMs() - t0;

	t0 = NowMs();
	ValidateSpirv(run.spirv.vs);
	ValidateSpirv(run.spirv.fs);
	run.validate_ms = NowMs() - t0;

	t0           = NowMs();
	run.glsl_vs  = ToGlsl330(run.spirv.vs, {});
	run.glsl_fs  = ToGlsl330(run.spirv.fs, {});
	run.glsl_ms  = NowMs() - t0;
	t0           = NowMs();
	run.hlsl_vs  = ToHlsl60(run.spirv.vs);
	run.hlsl_fs  = ToHlsl60(run.spirv.fs);
	run.hlsl_ms  = NowMs() - t0;
	t0           = NowMs();
	run.msl_vs   = ToMsl24(run.spirv.vs, Stage::Vertex);
	run.msl_fs   = ToMsl24(run.spirv.fs, Stage::Fragment);
	run.msl_ms   = NowMs() - t0;

#if defined(_WIN32)
	run.native = NativeCompile(run.hlsl_vs, run.hlsl_fs, native_report);
#elif defined(__APPLE__)
	run.native = NativeCompile(run.msl_vs, run.msl_fs, native_report);
#else
	run.native = NativeCompile({}, {}, native_report);
#endif
	return run;
}

double median(std::vector<double> values)
{
	std::sort(values.begin(), values.end());
	return values[values.size() / 2];
}

void print_timings(const PipelineRun& cold, const std::vector<PipelineRun>& warm)
{
	section("5. Timings (ms; crt-hyllian, both stages; Release, in-process)");

	struct Row {
		const char* name;
		double (*get)(const PipelineRun&);
	};
	const std::vector<Row> rows = {
	        {"glslang InitializeProcess", [](const PipelineRun& r) { return r.compile.init_ms; }},
	        {"glslang parse (vs+fs)", [](const PipelineRun& r) { return r.compile.parse_ms; }},
	        {"glslang link", [](const PipelineRun& r) { return r.compile.link_ms; }},
	        {"glslang mapIO", [](const PipelineRun& r) { return r.compile.map_ms; }},
	        {"glslang -> SPIR-V (vs+fs)", [](const PipelineRun& r) { return r.compile.spirv_ms; }},
	        {"set/binding patch (vs+fs)", [](const PipelineRun& r) { return r.layout_ms; }},
	        {"spirv-val (vs+fs, not needed at runtime)", [](const PipelineRun& r) { return r.validate_ms; }},
	        {"SPIRV-Cross GLSL 330 (vs+fs)", [](const PipelineRun& r) { return r.glsl_ms; }},
	        {"SPIRV-Cross HLSL 6.0 (vs+fs)", [](const PipelineRun& r) { return r.hlsl_ms; }},
	        {"SPIRV-Cross MSL 2.4 (vs+fs)", [](const PipelineRun& r) { return r.msl_ms; }},
	        {"native: load", [](const PipelineRun& r) { return r.native.load_ms; }},
	        {"native: vs compile", [](const PipelineRun& r) { return r.native.vs_ms; }},
	        {"native: fs compile", [](const PipelineRun& r) { return r.native.fs_ms; }},
	};

	printf("native compiler: %s\n\n", NativeCompilerName());
	printf("| %-42s | %9s | %12s |\n", "step", "cold", "warm median");
	printf("|%s|%s|%s|\n",
	       std::string(44, '-').c_str(),
	       std::string(11, '-').c_str(),
	       std::string(14, '-').c_str());

	auto total = [](const PipelineRun& r, const bool with_gl, const bool with_hlsl,
	                const bool with_msl, const bool with_native) {
		auto t = r.compile.init_ms + r.compile.parse_ms + r.compile.link_ms +
		         r.compile.map_ms + r.compile.spirv_ms + r.layout_ms;
		if (with_gl) {
			t += r.glsl_ms;
		}
		if (with_hlsl) {
			t += r.hlsl_ms;
		}
		if (with_msl) {
			t += r.msl_ms;
		}
		if (with_native) {
			t += r.native.load_ms + r.native.vs_ms + r.native.fs_ms;
		}
		return t;
	};

	for (const auto& row : rows) {
		std::vector<double> values = {};
		for (const auto& r : warm) {
			values.push_back(row.get(r));
		}
		printf("| %-42s | %9.2f | %12.2f |\n", row.name, row.get(cold), median(values));
	}

	struct Target {
		const char* name;
		bool gl, hlsl, msl, native;
	};
	const std::vector<Target> targets = {
	        {"TOTAL Vulkan (SPIR-V)", false, false, false, false},
	        {"TOTAL OpenGL (GLSL 330)", true, false, false, false},
#if defined(_WIN32)
	        {"TOTAL D3D12 (HLSL + DXC)", false, true, false, true},
#elif defined(__APPLE__)
	        {"TOTAL Metal (MSL + newLibraryWithSource)", false, false, true, true},
#endif
	};
	for (const auto& t : targets) {
		std::vector<double> values = {};
		for (const auto& r : warm) {
			values.push_back(total(r, t.gl, t.hlsl, t.msl, t.native));
		}
		printf("| %-42s | %9.2f | %12.2f |\n",
		       t.name,
		       total(cold, t.gl, t.hlsl, t.msl, t.native),
		       median(values));
	}
}

void print_lines_matching(const std::string& text, const std::regex& re,
                          const char* indent = "    ")
{
	std::istringstream in(text);
	std::string line = {};
	while (std::getline(in, line)) {
		if (std::regex_search(line, re)) {
			printf("%s%s\n", indent, line.c_str());
		}
	}
}

void print_reflection(const char* what, const Reflection& r)
{
	printf("  %s:\n", what);
	if (!r.block_name.empty()) {
		printf("    uniform block '%s' set %d binding %d, size %d bytes\n",
		       r.block_name.c_str(),
		       r.block_set,
		       r.block_binding,
		       r.block_size);
		for (const auto& m : r.members) {
			printf("      %-20s offset %3d size %2d %s\n",
			       m.name.c_str(),
			       m.offset,
			       m.size,
			       m.type.c_str());
		}
	}
	for (const auto& s : r.samplers) {
		printf("    sampler '%s' set %d binding %d\n", s.name.c_str(), s.set, s.binding);
	}
	for (const auto& v : r.inputs) {
		printf("    in  '%s' location %d\n", v.name.c_str(), v.location);
	}
	for (const auto& v : r.outputs) {
		printf("    out '%s' location %d\n", v.name.c_str(), v.location);
	}
	printf("    OriginUpperLeft: %s\n", r.origin_upper_left ? "yes" : "no");
}

void check_varying_matching()
{
	section("1b. Cross-stage varying locations (varying-order.glsl)");

	const auto source = ReadFile(shaders_dir + "/varying-order.glsl");

	for (const auto mapper : {IoMapper::Default, IoMapper::Glsl}) {
		const auto name = (mapper == IoMapper::Default)
		                        ? "mapIO() (default resolver)"
		                        : "mapIO(getGlslIoResolver(), GetGlslIoMapper())";
		const auto compiled = CompileToSpirv(source, mapper);
		if (!compiled.program) {
			printf("  %s: FAILED\n%s\n", name, compiled.log.c_str());
			continue;
		}
		const auto vs = Reflect(compiled.program->vs);
		const auto fs = Reflect(compiled.program->fs);

		auto all_match = true;
		std::string details = {};
		for (const auto& out : vs.outputs) {
			const auto in = std::find_if(fs.inputs.begin(),
			                             fs.inputs.end(),
			                             [&](const Varying& v) {
				                             return v.name == out.name;
			                             });
			const auto fs_location = (in == fs.inputs.end()) ? -1 : in->location;
			const auto match = (fs_location == out.location);
			all_match        = all_match && match;
			details += "    " + out.name + ": vs out " +
			           std::to_string(out.location) + ", fs in " +
			           std::to_string(fs_location) +
			           (match ? "" : "  <-- MISMATCH") + "\n";
		}
		printf("  %s: %s\n%s",
		       name,
		       all_match ? "locations match by name" : "LOCATIONS DIFFER",
		       details.c_str());

		if (mapper == IoMapper::Glsl) {
			auto spirv = *compiled.program;
			AssignSdlGpuLayout(spirv.vs, Stage::Vertex);
			AssignSdlGpuLayout(spirv.fs, Stage::Fragment);
			const std::regex re(
			        "TEXCOORD|\\[\\[user|locn|layout\\(location|^(in|out) ");
			printf("  HLSL vs:\n");
			print_lines_matching(ToHlsl60(spirv.vs), re, "      ");
			printf("  HLSL ps:\n");
			print_lines_matching(ToHlsl60(spirv.fs), re, "      ");
			printf("  MSL vs:\n");
			print_lines_matching(ToMsl24(spirv.vs, Stage::Vertex), re, "      ");
			printf("  MSL fs:\n");
			print_lines_matching(ToMsl24(spirv.fs, Stage::Fragment), re, "      ");
			printf("  GLSL 330 vs:\n");
			print_lines_matching(ToGlsl330(spirv.vs, {}), re, "      ");
			printf("  GLSL 330 fs:\n");
			print_lines_matching(ToGlsl330(spirv.fs, {}), re, "      ");
		}
	}
}

void check_glslang(const std::string& source)
{
	section("1a. glslang: crt-hyllian (Vulkan GLSL) in one program");

	// Three ways to write the uniform block conversion
	for (const auto* file : {"crt-hyllian.glsl",
	                         "crt-hyllian-per-stage-names.glsl",
	                         "crt-hyllian-same-block-name.glsl"}) {
		const auto text = ReadFile(shaders_dir + "/" + file);
		for (const auto mapper : {IoMapper::Default, IoMapper::Glsl}) {
			const auto compiled = CompileToSpirv(text, mapper);
			printf("  %s, %s: %s\n",
			       file,
			       mapper == IoMapper::Default ? "mapIO()" : "mapIO(GlslIoMapper)",
			       compiled.program ? "OK" : "FAILED");
			if (!compiled.log.empty()) {
				printf("    log: %s\n", compiled.log.c_str());
			}
		}
	}

	const auto compiled = CompileToSpirv(source, IoMapper::Glsl);
	if (!compiled.program) {
		exit(1);
	}
	auto spirv = *compiled.program;

	section("1c. Descriptor sets: glslang auto-map vs SDL GPU layout");
	printf(" glslang auto-map only:\n");
	print_reflection("vs", Reflect(spirv.vs));
	print_reflection("fs", Reflect(spirv.fs));

	auto print_validation = [](const char* what, const Spirv& s) {
		const auto messages = ValidateSpirv(s);
		printf("  spirv-val %s: %s\n", what, messages ? messages->c_str() : "valid");
	};
	print_validation("vs (before patch)", spirv.vs);
	print_validation("fs (before patch)", spirv.fs);

	AssignSdlGpuLayout(spirv.vs, Stage::Vertex);
	AssignSdlGpuLayout(spirv.fs, Stage::Fragment);

	printf(" after AssignSdlGpuLayout (SPIR-V words patched):\n");
	print_reflection("vs", Reflect(spirv.vs));
	print_reflection("fs", Reflect(spirv.fs));
	print_validation("vs (after patch)", spirv.vs);
	print_validation("fs (after patch)", spirv.fs);

	const auto vs_asm = DisassembleSpirv(spirv.vs);
	const auto fs_asm = DisassembleSpirv(spirv.fs);
	WriteFile(out_dir + "/crt-hyllian.vert.spvasm", vs_asm);
	WriteFile(out_dir + "/crt-hyllian.frag.spvasm", fs_asm);

	const std::regex re("OpDecorate.*(DescriptorSet|Binding|Location)|OpExecutionMode");
	printf("  vs decorations:\n");
	print_lines_matching(vs_asm, re);
	printf("  fs decorations:\n");
	print_lines_matching(fs_asm, re);
}

void check_pragmas(const std::string& source)
{
	section("2. Pragmas");

	// Same regex as ShaderPragma::Parse (shader_pragma_parser.cpp); the
	// dispatch below mirrors it. It also sees pragmas inside comments.
	const std::regex re("\\s*#pragma\\s+(.+)");
	printf("  lines ShaderPragma::Parse would see in crt-hyllian.glsl:\n");
	for (std::sregex_iterator it(source.begin(), source.end(), re), end;
	     it != end;
	     ++it) {
		auto pragma = (*it)[1].str();
		pragma.erase(pragma.find_last_not_of(" \r\t") + 1);

		std::string verdict = "handled";
		if (!(pragma.starts_with("parameter") || pragma.starts_with("name") ||
		      pragma.starts_with("input") || pragma.starts_with("output_size") ||
		      pragma.starts_with("wrap_mode"))) {
			static const std::vector<std::string> settings = {
			        "force_single_scan",
			        "force_no_pixel_doubling",
			        "linear_filtering",
			        "float_output"};
			const auto name = pragma.substr(0, pragma.find(' '));
			if (std::find(settings.begin(), settings.end(), name) ==
			    settings.end()) {
				verdict = "REJECTED: 'Invalid shader setting pragma', Parse() fails";
			}
		}
		printf("    #pragma %-62s %s\n", pragma.c_str(), verdict.c_str());
	}

	const auto live = ReadFile(shaders_dir + "/pragmas-live.glsl");
	const auto compiled = CompileToSpirv(live, IoMapper::Glsl);
	printf("  glslang with live custom #pragma lines (pragmas-live.glsl): %s\n",
	       compiled.program ? "OK" : "FAILED");
	printf("  glslang log: %s\n",
	       compiled.log.empty() ? "(empty: no warnings)" : compiled.log.c_str());
}

void check_cross_compile(const PipelineRun& run)
{
	section("3. SPIRV-Cross outputs (files in output folder)");

	auto write = [](const char* name, const std::string& text) {
		WriteFile(out_dir + "/" + name, text);
	};
	write("crt-hyllian.vert.330.glsl", run.glsl_vs);
	write("crt-hyllian.frag.330.glsl", run.glsl_fs);
	write("crt-hyllian.vert.hlsl", run.hlsl_vs);
	write("crt-hyllian.frag.hlsl", run.hlsl_fs);
	write("crt-hyllian.vert.metal", run.msl_vs);
	write("crt-hyllian.frag.metal", run.msl_fs);

	const auto no420_vs = ToGlsl330(run.spirv.vs, {false});
	const auto no420_fs = ToGlsl330(run.spirv.fs, {false});
	write("crt-hyllian.vert.330-no420pack.glsl", no420_vs);
	write("crt-hyllian.frag.330-no420pack.glsl", no420_fs);

	const std::regex glsl_re(
	        "#version|#extension|#ifdef|#endif|#else|layout|uniform|^in |^out |origin|\\} _");
	printf("  GLSL 330 vs (420pack enabled):\n");
	print_lines_matching(run.glsl_vs, glsl_re);
	printf("  GLSL 330 fs (420pack enabled):\n");
	print_lines_matching(run.glsl_fs, glsl_re);
	printf("  GLSL 330 fs (enable_420pack_extension = false):\n");
	print_lines_matching(no420_fs, glsl_re);

	const std::regex hlsl_re("register\\(|cbuffer|: (TEXCOORD|SV_)|static .*gl_FragCoord|gl_FragCoord =");
	printf("  HLSL 6.0 vs:\n");
	print_lines_matching(run.hlsl_vs, hlsl_re);
	printf("  HLSL 6.0 ps:\n");
	print_lines_matching(run.hlsl_fs, hlsl_re);

	const std::regex msl_re("\\[\\[(buffer|texture|sampler|attribute|user|position|color)");
	printf("  MSL 2.4 vs:\n");
	print_lines_matching(run.msl_vs, msl_re);
	printf("  MSL 2.4 fs:\n");
	print_lines_matching(run.msl_fs, msl_re);

	printf("  Reflection (from the patched SPIR-V):\n");
	print_reflection("vs", Reflect(run.spirv.vs));
	print_reflection("fs", Reflect(run.spirv.fs));
}

} // namespace

int main(int argc, char** argv)
{
	setvbuf(stdout, nullptr, _IONBF, 0);

	if (argc < 3) {
		printf("usage: shader_targets <shaders dir> <output dir>\n");
		return 1;
	}
	shaders_dir = argv[1];
	out_dir     = argv[2];

	const auto source = ReadFile(shaders_dir + "/crt-hyllian.glsl");

	// Cold first: nothing else may touch glslang, SPIRV-Cross or the native
	// compiler before this run
	std::string native_report = {};
	printf("cold run...\n");
	const auto cold = run_pipeline(source, native_report);

	std::vector<PipelineRun> warm = {};
	for (int i = 0; i < 20; ++i) {
		std::string ignored = {};
		warm.push_back(run_pipeline(source, ignored));
	}

	printf("warm runs done\n");
	check_glslang(source);
	check_varying_matching();
	check_pragmas(source);
	check_cross_compile(cold);

	section("4. Native compiler");
	printf("  %s\n%s", NativeCompilerName(), native_report.c_str());
	printf("  compiled: %s\n", cold.native.ok ? "yes" : "no");
	NativePipelineCheck(native_report = {});
	printf("%s", native_report.c_str());

	print_timings(cold, warm);
	return 0;
}
