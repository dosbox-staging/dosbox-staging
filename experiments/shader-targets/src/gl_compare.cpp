// Experiment 3, point 6: renders a test image through the original
// crt-hyllian (loose uniforms, set like src/gui/render/shader.cpp does) and
// through the converted shader's GLSL 330 (uniform block filled at reflected
// offsets, sampler and block bound by name), then compares the pixels.
//
// Usage: gl_compare <shaders dir> <output dir>

#include "compiler.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <regex>
#include <string>
#include <vector>

#define SDL_OPENGL_1_NO_PROTOTYPES
#define SDL_OPENGL_1_FUNCTION_TYPEDEFS
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

namespace {

#define GL_FUNCTIONS(X) \
	X(PFNGLGETSTRINGPROC, GetString) \
	X(PFNGLGETSTRINGIPROC, GetStringi) \
	X(PFNGLGETINTEGERVPROC, GetIntegerv) \
	X(PFNGLGETERRORPROC, GetError) \
	X(PFNGLVIEWPORTPROC, Viewport) \
	X(PFNGLCLEARCOLORPROC, ClearColor) \
	X(PFNGLCLEARPROC, Clear) \
	X(PFNGLREADPIXELSPROC, ReadPixels) \
	X(PFNGLPIXELSTOREIPROC, PixelStorei) \
	X(PFNGLFINISHPROC, Finish) \
	X(PFNGLGENTEXTURESPROC, GenTextures) \
	X(PFNGLBINDTEXTUREPROC, BindTexture) \
	X(PFNGLTEXIMAGE2DPROC, TexImage2D) \
	X(PFNGLTEXPARAMETERIPROC, TexParameteri) \
	X(PFNGLACTIVETEXTUREPROC, ActiveTexture) \
	X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) \
	X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) \
	X(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D) \
	X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, CheckFramebufferStatus) \
	X(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays) \
	X(PFNGLBINDVERTEXARRAYPROC, BindVertexArray) \
	X(PFNGLGENBUFFERSPROC, GenBuffers) \
	X(PFNGLBINDBUFFERPROC, BindBuffer) \
	X(PFNGLBUFFERDATAPROC, BufferData) \
	X(PFNGLBINDBUFFERBASEPROC, BindBufferBase) \
	X(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray) \
	X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer) \
	X(PFNGLDRAWARRAYSPROC, DrawArrays) \
	X(PFNGLCREATESHADERPROC, CreateShader) \
	X(PFNGLSHADERSOURCEPROC, ShaderSource) \
	X(PFNGLCOMPILESHADERPROC, CompileShader) \
	X(PFNGLGETSHADERIVPROC, GetShaderiv) \
	X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) \
	X(PFNGLDELETESHADERPROC, DeleteShader) \
	X(PFNGLCREATEPROGRAMPROC, CreateProgram) \
	X(PFNGLATTACHSHADERPROC, AttachShader) \
	X(PFNGLLINKPROGRAMPROC, LinkProgram) \
	X(PFNGLGETPROGRAMIVPROC, GetProgramiv) \
	X(PFNGLGETPROGRAMINFOLOGPROC, GetProgramInfoLog) \
	X(PFNGLUSEPROGRAMPROC, UseProgram) \
	X(PFNGLDELETEPROGRAMPROC, DeleteProgram) \
	X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) \
	X(PFNGLUNIFORM1IPROC, Uniform1i) \
	X(PFNGLUNIFORM1FPROC, Uniform1f) \
	X(PFNGLUNIFORM2FPROC, Uniform2f) \
	X(PFNGLGETUNIFORMBLOCKINDEXPROC, GetUniformBlockIndex) \
	X(PFNGLUNIFORMBLOCKBINDINGPROC, UniformBlockBinding) \
	X(PFNGLGETACTIVEUNIFORMBLOCKIVPROC, GetActiveUniformBlockiv) \
	X(PFNGLGETACTIVEUNIFORMBLOCKNAMEPROC, GetActiveUniformBlockName) \
	X(PFNGLGETACTIVEUNIFORMSIVPROC, GetActiveUniformsiv) \
	X(PFNGLGETACTIVEUNIFORMNAMEPROC, GetActiveUniformName)

struct Gl {
#define DECLARE(type, name) type name = nullptr;
	GL_FUNCTIONS(DECLARE)
#undef DECLARE
} gl;

bool load_gl()
{
	auto ok = true;
#define LOAD(type, name) \
	gl.name = reinterpret_cast<type>(SDL_GL_GetProcAddress("gl" #name)); \
	if (!gl.name) { \
		printf("  missing gl" #name "\n"); \
		ok = false; \
	}
	GL_FUNCTIONS(LOAD)
#undef LOAD
	return ok;
}

constexpr int InputWidth   = 320;
constexpr int InputHeight  = 200;
constexpr int OutputWidth  = 1280;
constexpr int OutputHeight = 800;

using Image = std::vector<uint8_t>;

Image make_test_image()
{
	Image image(InputWidth * InputHeight * 4);
	const uint8_t bars[8][3] = {{255, 255, 255}, {255, 255, 0}, {0, 255, 255},
	                            {0, 255, 0},     {255, 0, 255}, {255, 0, 0},
	                            {0, 0, 255},     {0, 0, 0}};
	for (int y = 0; y < InputHeight; ++y) {
		for (int x = 0; x < InputWidth; ++x) {
			auto* p = &image[(y * InputWidth + x) * 4];
			if (y < 70) {
				const auto* c = bars[x * 8 / InputWidth];
				p[0] = c[0];
				p[1] = c[1];
				p[2] = c[2];
			} else if (y < 130) {
				const auto v = static_cast<uint8_t>(x * 255 / (InputWidth - 1));
				p[0] = (y < 90) ? v : 0;
				p[1] = (y >= 90 && y < 110) ? v : 0;
				p[2] = (y >= 110) ? v : 0;
			} else {
				const auto fine   = ((x ^ y) & 1) ? 255 : 0;
				const auto coarse = (((x / 4) ^ (y / 4)) & 1) ? 200 : 40;
				const auto line   = ((x + y) % 13 == 0) ? 255 : 0;
				p[0] = static_cast<uint8_t>(x < 160 ? fine : coarse);
				p[1] = static_cast<uint8_t>(std::max(x < 160 ? fine : coarse, line));
				p[2] = static_cast<uint8_t>(x < 160 ? fine : line);
			}
			p[3] = 255;
		}
	}
	return image;
}

void write_ppm(const std::string& path, const Image& rgba)
{
	std::string data = "P6\n" + std::to_string(OutputWidth) + " " +
	                   std::to_string(OutputHeight) + "\n255\n";
	// glReadPixels rows are bottom-up
	for (int y = OutputHeight - 1; y >= 0; --y) {
		for (int x = 0; x < OutputWidth; ++x) {
			const auto* p = &rgba[(y * OutputWidth + x) * 4];
			data.append(reinterpret_cast<const char*>(p), 3);
		}
	}
	WriteFile(path, data);
}

std::optional<GLuint> compile_shader(const GLenum type, const std::string& source,
                                     const char* what)
{
	const auto shader = gl.CreateShader(type);
	const char* ptr   = source.c_str();
	gl.ShaderSource(shader, 1, &ptr, nullptr);
	gl.CompileShader(shader);

	GLint ok = 0;
	gl.GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	char log[4096] = {};
	gl.GetShaderInfoLog(shader, sizeof(log), nullptr, log);
	if (log[0]) {
		printf("    %s compile log: %s\n", what, log);
	}
	if (!ok) {
		printf("    %s: COMPILE FAILED\n", what);
		gl.DeleteShader(shader);
		return {};
	}
	return shader;
}

std::optional<GLuint> link_program(const std::string& vs_source,
                                   const std::string& fs_source)
{
	const auto vs = compile_shader(GL_VERTEX_SHADER, vs_source, "vs");
	const auto fs = compile_shader(GL_FRAGMENT_SHADER, fs_source, "fs");
	if (!vs || !fs) {
		return {};
	}
	const auto program = gl.CreateProgram();
	gl.AttachShader(program, *vs);
	gl.AttachShader(program, *fs);
	gl.LinkProgram(program);
	gl.DeleteShader(*vs);
	gl.DeleteShader(*fs);

	GLint ok = 0;
	gl.GetProgramiv(program, GL_LINK_STATUS, &ok);
	char log[4096] = {};
	gl.GetProgramInfoLog(program, sizeof(log), nullptr, log);
	if (log[0]) {
		printf("    link log: %s\n", log);
	}
	if (!ok) {
		printf("    LINK FAILED\n");
		gl.DeleteProgram(program);
		return {};
	}
	return program;
}

// Parameter values: pragma defaults plus the values shader.cpp sets
using Values = std::map<std::string, std::vector<float>>;

Values default_values(const std::string& source)
{
	Values values = {};
	const std::regex re("#pragma\\s+parameter\\s+(\\w+)\\s+\"[^\"]*\"\\s+([-0-9.]+)");
	for (std::sregex_iterator it(source.begin(), source.end(), re), end;
	     it != end;
	     ++it) {
		values[(*it)[1].str()] = {std::stof((*it)[2].str())};
	}
	values["INPUT_SIZE_0"] = {static_cast<float>(InputWidth),
	                          static_cast<float>(InputHeight)};
	values["OUTPUT_START_OFFSET"] = {0.0f, 0.0f};
	return values;
}

struct Scene {
	GLuint input_texture = 0;
	GLuint fbo           = 0;
	GLuint vao           = 0;
};

Scene make_scene()
{
	Scene scene = {};

	const auto image = make_test_image();
	gl.GenTextures(1, &scene.input_texture);
	gl.BindTexture(GL_TEXTURE_2D, scene.input_texture);
	gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
	gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, InputWidth, InputHeight, 0,
	              GL_RGBA, GL_UNSIGNED_BYTE, image.data());
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	GLuint target = 0;
	gl.GenTextures(1, &target);
	gl.BindTexture(GL_TEXTURE_2D, target);
	gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, OutputWidth, OutputHeight, 0,
	              GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

	gl.GenFramebuffers(1, &scene.fbo);
	gl.BindFramebuffer(GL_FRAMEBUFFER, scene.fbo);
	gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
	                        GL_TEXTURE_2D, target, 0);
	if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
		printf("  FBO incomplete\n");
		exit(1);
	}

	const float quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
	GLuint vbo         = 0;
	gl.GenVertexArrays(1, &scene.vao);
	gl.BindVertexArray(scene.vao);
	gl.GenBuffers(1, &vbo);
	gl.BindBuffer(GL_ARRAY_BUFFER, vbo);
	gl.BufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
	gl.EnableVertexAttribArray(0);
	gl.VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
	return scene;
}

Image render(const Scene& scene, const GLuint program)
{
	gl.BindFramebuffer(GL_FRAMEBUFFER, scene.fbo);
	gl.Viewport(0, 0, OutputWidth, OutputHeight);
	gl.ClearColor(1, 0, 1, 1);
	gl.Clear(GL_COLOR_BUFFER_BIT);
	gl.UseProgram(program);
	gl.ActiveTexture(GL_TEXTURE0);
	gl.BindTexture(GL_TEXTURE_2D, scene.input_texture);
	gl.BindVertexArray(scene.vao);
	gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	gl.Finish();

	Image pixels(OutputWidth * OutputHeight * 4);
	gl.PixelStorei(GL_PACK_ALIGNMENT, 1);
	gl.ReadPixels(0, 0, OutputWidth, OutputHeight, GL_RGBA, GL_UNSIGNED_BYTE,
	              pixels.data());
	const auto error = gl.GetError();
	if (error != GL_NO_ERROR) {
		printf("    GL error 0x%x\n", error);
	}
	return pixels;
}

void compare(const Image& a, const Image& b, const std::string& diff_path)
{
	int differing = 0;
	int above_2   = 0;
	int max_diff  = 0;
	std::vector<int> rows_differing(OutputHeight, 0);
	Image diff(a.size(), 255);

	for (int i = 0; i < OutputWidth * OutputHeight; ++i) {
		int pixel_max = 0;
		for (int c = 0; c < 3; ++c) {
			const auto d = std::abs(a[i * 4 + c] - b[i * 4 + c]);
			pixel_max    = std::max(pixel_max, d);
			diff[i * 4 + c] = static_cast<uint8_t>(std::min(255, d * 16));
		}
		if (pixel_max > 0) {
			++differing;
			++rows_differing[i / OutputWidth];
		}
		if (pixel_max > 2) {
			++above_2;
		}
		max_diff = std::max(max_diff, pixel_max);
	}
	const auto rows = std::count_if(rows_differing.begin(),
	                                rows_differing.end(),
	                                [](const int n) { return n > 0; });
	printf("    pixels compared: %d; differing: %d (%.3f%%); diff > 2: %d; "
	       "max channel diff: %d; rows with differences: %d of %d\n",
	       OutputWidth * OutputHeight,
	       differing,
	       100.0 * differing / (OutputWidth * OutputHeight),
	       above_2,
	       max_diff,
	       static_cast<int>(rows),
	       OutputHeight);
	printf("    RESULT: %s\n",
	       differing == 0 ? "IDENTICAL"
	       : above_2 == 0 ? "near-identical (rounding only)"
	                      : "DIFFERENT");
	if (differing > 0 && !diff_path.empty()) {
		write_ppm(diff_path, diff);
	}
}

std::string with_define(const std::string& source, const char* define)
{
	const auto pos = source.find('\n', source.find("#version")) + 1;
	return source.substr(0, pos) + define + source.substr(pos);
}

std::optional<Image> run_original(const Scene& scene, const std::string& source,
                                  const Values& values)
{
	printf("\n  original crt-hyllian (loose uniforms):\n");
	const auto program = link_program(with_define(source, "#define VERTEX 1\n"),
	                                  with_define(source, "#define FRAGMENT 1\n"));
	if (!program) {
		return {};
	}
	gl.UseProgram(*program);
	gl.Uniform1i(gl.GetUniformLocation(*program, "INPUT_TEXTURE_0"), 0);
	for (const auto& [name, v] : values) {
		const auto location = gl.GetUniformLocation(*program, name.c_str());
		if (v.size() == 1) {
			gl.Uniform1f(location, v[0]);
		} else {
			gl.Uniform2f(location, v[0], v[1]);
		}
	}
	return render(scene, *program);
}

struct Variant {
	std::string name    = {};
	GlslOptions options = {};
	bool strip_origin   = false;
};

// Fills one uniform buffer per active GL block, laid out from the reflection
// of the stage whose block has that name; returns false on a mismatch
bool bind_blocks(const GLuint program, const Reflection& vs, const Reflection& fs,
                 const std::string& vs_suffix, const std::string& fs_suffix,
                 const Values& values)
{
	GLint block_count = 0;
	gl.GetProgramiv(program, GL_ACTIVE_UNIFORM_BLOCKS, &block_count);
	printf("    active uniform blocks: %d\n", block_count);

	auto ok = true;
	for (GLint index = 0; index < block_count; ++index) {
		char name[256] = {};
		gl.GetActiveUniformBlockName(program, index, sizeof(name), nullptr, name);

		// Same name in both stages: GL merges them, the fragment one is
		// the superset here
		const auto vs_name = vs.block_name + vs_suffix;
		const auto is_vs   = (name == vs_name) &&
		                   (vs_name != fs.block_name + fs_suffix);
		const auto& reflection = is_vs ? vs : fs;

		GLint gl_size = 0;
		gl.GetActiveUniformBlockiv(program, index, GL_UNIFORM_BLOCK_DATA_SIZE, &gl_size);
		printf("    block '%s': GL data size %d, reflected size %d (%s stage)\n",
		       name,
		       gl_size,
		       reflection.block_size,
		       &reflection == &vs ? "vs" : "fs");

		// GL's own offsets must match the reflected ones
		GLint member_count = 0;
		gl.GetActiveUniformBlockiv(program, index, GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS, &member_count);
		std::vector<GLint> indices(member_count);
		gl.GetActiveUniformBlockiv(program, index,
		                           GL_UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES,
		                           indices.data());
		int checked    = 0;
		int mismatches = 0;
		for (const auto i : indices) {
			const auto u = static_cast<GLuint>(i);
			char member_name[256] = {};
			gl.GetActiveUniformName(program, u, sizeof(member_name), nullptr, member_name);
			GLint gl_offset = 0;
			gl.GetActiveUniformsiv(program, 1, &u, GL_UNIFORM_OFFSET, &gl_offset);

			std::string short_name = member_name;
			short_name = short_name.substr(short_name.find('.') + 1);
			const auto m = std::find_if(reflection.members.begin(),
			                            reflection.members.end(),
			                            [&](const BlockMember& bm) {
				                            return bm.name == short_name;
			                            });
			++checked;
			if (m == reflection.members.end() || m->offset != gl_offset) {
				++mismatches;
				printf("      MISMATCH '%s' GL offset %d\n", member_name, gl_offset);
			}
		}
		printf("    GL member offsets vs reflection: %d checked, %d mismatches\n",
		       checked,
		       mismatches);
		ok = ok && mismatches == 0;

		std::vector<uint8_t> data(std::max(gl_size, reflection.block_size), 0);
		for (const auto& m : reflection.members) {
			const auto v = values.find(m.name);
			if (v == values.end()) {
				printf("      no value for '%s'\n", m.name.c_str());
				continue;
			}
			std::memcpy(&data[m.offset], v->second.data(),
			            std::min<size_t>(m.size, v->second.size() * sizeof(float)));
		}
		GLuint buffer = 0;
		gl.GenBuffers(1, &buffer);
		gl.BindBuffer(GL_UNIFORM_BUFFER, buffer);
		gl.BufferData(GL_UNIFORM_BUFFER, static_cast<GLsizeiptr>(data.size()),
		              data.data(), GL_STATIC_DRAW);
		gl.UniformBlockBinding(program, static_cast<GLuint>(index), static_cast<GLuint>(index));
		gl.BindBufferBase(GL_UNIFORM_BUFFER, static_cast<GLuint>(index), buffer);
	}
	return ok;
}

void compare_converted(const Scene& scene, const Image& original,
                       const std::string& converted_source, const Values& values,
                       const std::string& out_dir, bool write_images);

std::string strip_origin_line(const std::string& glsl)
{
	return std::regex_replace(glsl, std::regex("layout\\(origin_upper_left\\) in vec4 gl_FragCoord;\\n?"), "");
}

} // namespace

int main(int argc, char** argv)
{
	setvbuf(stdout, nullptr, _IONBF, 0);

	if (argc < 3) {
		printf("usage: gl_compare <shaders dir> <output dir>\n");
		return 1;
	}
	const std::string shaders_dir = argv[1];
	const std::string out_dir     = argv[2];

	printf("==== 6. OpenGL visual check ====\n");

	if (!SDL_Init(SDL_INIT_VIDEO)) {
		printf("SKIPPED: SDL_Init failed: %s\n", SDL_GetError());
		return 0;
	}
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#if defined(__APPLE__)
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
	auto* window = SDL_CreateWindow("gl_compare", 64, 64,
	                                SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
	if (!window) {
		printf("SKIPPED: no GL window: %s\n", SDL_GetError());
		return 0;
	}
	const auto context = SDL_GL_CreateContext(window);
	if (!context) {
		printf("SKIPPED: no OpenGL 3.3 core context: %s\n", SDL_GetError());
		return 0;
	}
	if (!load_gl()) {
		printf("SKIPPED: GL functions missing\n");
		return 0;
	}

	auto gl_string = [](const GLenum e) {
		const auto s = gl.GetString(e);
		return s ? reinterpret_cast<const char*>(s) : "?";
	};
	printf("  GL_VERSION:  %s\n", gl_string(GL_VERSION));
	printf("  GL_RENDERER: %s\n", gl_string(GL_RENDERER));
	printf("  GLSL:        %s\n", gl_string(GL_SHADING_LANGUAGE_VERSION));

	GLint extension_count = 0;
	gl.GetIntegerv(GL_NUM_EXTENSIONS, &extension_count);
	auto has_420pack = false;
	for (GLint i = 0; i < extension_count; ++i) {
		const auto ext = reinterpret_cast<const char*>(
		        gl.GetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
		if (ext && std::string(ext) == "GL_ARB_shading_language_420pack") {
			has_420pack = true;
		}
	}
	printf("  GL_ARB_shading_language_420pack: %s\n", has_420pack ? "yes" : "NO");

	const auto scene = make_scene();

	const auto original_source = ReadFile(shaders_dir + "/crt-hyllian-original.glsl");
	const auto values = default_values(original_source);

	const auto original = run_original(scene, original_source, values);
	if (!original) {
		printf("  original shader failed: cannot compare\n");
		return 1;
	}
	write_ppm(out_dir + "/original.ppm", *original);

	for (const auto* file : {"crt-hyllian.glsl", "crt-hyllian-per-stage-names.glsl"}) {
		printf("\n  ---- converted shader: %s ----\n", file);
		compare_converted(scene, *original, ReadFile(shaders_dir + "/" + file),
		                  values, out_dir, file == std::string("crt-hyllian.glsl"));
	}

	SDL_GL_DestroyContext(context);
	SDL_DestroyWindow(window);
	SDL_Quit();
	return 0;
}

namespace {

void compare_converted(const Scene& scene, const Image& original,
                       const std::string& converted_source, const Values& values,
                       const std::string& out_dir, const bool write_images)
{
	auto compiled = CompileToSpirv(converted_source, IoMapper::Glsl);
	if (!compiled.program) {
		printf("  glslang failed:\n%s\n", compiled.log.c_str());
		return;
	}
	auto spirv = *compiled.program;
	AssignSdlGpuLayout(spirv.vs, Stage::Vertex);
	AssignSdlGpuLayout(spirv.fs, Stage::Fragment);
	const auto vs_reflection = Reflect(spirv.vs);
	const auto fs_reflection = Reflect(spirv.fs);

	std::vector<Variant> variants = {
	        {"A: as generated (420pack on, same block name in both stages)", {true, false, ""}},
	        {"B: 420pack off (macOS path everywhere)", {false, false, ""}},
	        {"C: 420pack off, per-stage block names (_vs/_fs)", {false, false, "_suffix"}},
	        {"D: 420pack off, active interface variables only", {false, true, ""}},
	};
	const auto probe = ToGlsl330(spirv.fs, {});
	if (probe.find("origin_upper_left") != std::string::npos) {
		printf("  NOTE: generated fragment GLSL declares layout(origin_upper_left) gl_FragCoord\n");
		variants.push_back({"E: as C, origin_upper_left line removed", {false, false, "_suffix"}, true});
	} else {
		printf("  generated fragment GLSL has no origin_upper_left\n");
	}

	auto first = write_images;
	for (const auto& variant : variants) {
		printf("\n  converted, %s:\n", variant.name.c_str());

		auto vs_options = variant.options;
		auto fs_options = variant.options;
		if (!variant.options.block_suffix.empty()) {
			vs_options.block_suffix = "_vs";
			fs_options.block_suffix = "_fs";
		}
		const auto vs = ToGlsl330(spirv.vs, vs_options);
		auto fs       = ToGlsl330(spirv.fs, fs_options);
		if (variant.strip_origin) {
			fs = strip_origin_line(fs);
		}
		const auto program = link_program(vs, fs);
		if (!program) {
			continue;
		}
		const auto sampler = gl.GetUniformLocation(*program, "INPUT_TEXTURE_0");
		printf("    sampler 'INPUT_TEXTURE_0' location: %d\n", sampler);
		gl.UseProgram(*program);
		gl.Uniform1i(sampler, 0);
		bind_blocks(*program, vs_reflection, fs_reflection,
		            vs_options.block_suffix, fs_options.block_suffix, values);

		const auto converted = render(scene, *program);
		const auto tag       = variant.name.substr(0, 1);
		if (first) {
			write_ppm(out_dir + "/converted-" + tag + ".ppm", converted);
			first = false;
		}
		compare(original, converted,
		        write_images ? out_dir + "/diff-" + tag + ".ppm" : std::string());
	}
}

} // namespace
