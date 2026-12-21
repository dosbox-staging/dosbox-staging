// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "private/shader.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <regex>
#include <span>
#include <string>
#include <string_view>

#if C_OPENGL

namespace {

// OpenGL connects a program's uniform block to a buffer through a numbered
// binding point: the program's block is assigned a binding point, and a
// buffer is bound to that point. Our shaders have at most one block, so they
// all use binding point 0.
constexpr GLuint UniformBlockBinding = 0;

// A shader file contains both the vertex and the fragment stage, separated by
// `#if defined(VERTEX)` and `#elif defined(FRAGMENT)`. To compile one stage,
// we add `#define VERTEX 1` or `#define FRAGMENT 1` to a copy of the source,
// depending on `type`, and return the copy.
//
// The define goes right after the `#version` line, because GLSL requires
// `#version` to be first. If there's no `#version` line, the define goes at
// the start.
std::string make_stage_source(const std::string& source, const GLenum type)
{
	const std::string define = (type == GL_VERTEX_SHADER)
	                                 ? "#define VERTEX 1\n"
	                                 : "#define FRAGMENT 1\n";

	// A `#version` line; GLSL allows spaces and tabs around the `#`
	static const std::regex version_line(R"((^|\n)[ \t]*#[ \t]*version[ \t][^\n]*)");

	std::smatch match = {};
	if (!std::regex_search(source, match, version_line)) {
		return define + source;
	}

	const auto line_end = static_cast<size_t>(match.position() + match.length());
	if (line_end == source.size()) {
		return source + "\n" + define;
	}

	const auto body_start = line_end + 1;
	return source.substr(0, body_start) + define + source.substr(body_start);
}

} // namespace

bool Shader::BuildShaderProgram(const std::string& shader_source)
{
	if (shader_source.empty()) {
		LOG_ERR("OPENGL: No shader source present");
		return false;
	}

	return LinkProgram(make_stage_source(shader_source, GL_VERTEX_SHADER),
	                   make_stage_source(shader_source, GL_FRAGMENT_SHADER));
}

bool Shader::BuildCompiledShaderProgram(const std::string& vertex_source,
                                        const std::string& fragment_source,
                                        const ShaderReflection& reflection)
{
	// Compile both stages and link them into the program
	if (!LinkProgram(vertex_source, fragment_source)) {
		return false;
	}

	// Set up the buffer for the shader's parameters

	// A shader without parameters has no uniform block, so it needs no buffer
	if (reflection.uniform_block_name.empty()) {
		return true;
	}

	// A Vulkan GLSL shader keeps its parameters in a uniform block, which
	// OpenGL reads from a buffer we provide, instead of in loose uniforms
	// set one by one with `glUniform*()`. Set that up in three steps.

	// 1. Assign the block our binding point. GLSL 330 can't do this in the
	//    shader itself, so we look up the block by name and do it here.
	const auto block_index = glGetUniformBlockIndex(
	        program_object, reflection.uniform_block_name.c_str());

	if (block_index == GL_INVALID_INDEX) {
		LOG_ERR("OPENGL: Uniform block '%s' not found",
		        reflection.uniform_block_name.c_str());
		Delete();
		return false;
	}
	glUniformBlockBinding(program_object, block_index, UniformBlockBinding);

	// 2. Create the buffer, filled with zeroes. Ask OpenGL for the block's
	//    size: it can be larger than the reflected size, as OpenGL may add
	//    padding at the end.
	GLint block_size_bytes = 0;
	glGetActiveUniformBlockiv(program_object,
	                          block_index,
	                          GL_UNIFORM_BLOCK_DATA_SIZE,
	                          &block_size_bytes);

	const std::vector<uint8_t> zeroes(static_cast<size_t>(block_size_bytes));

	glGenBuffers(1, &uniform_buffer);
	glBindBuffer(GL_UNIFORM_BUFFER, uniform_buffer);

	glBufferData(GL_UNIFORM_BUFFER,
	             check_cast<GLsizeiptr>(zeroes.size()),
	             zeroes.data(),
	             GL_DYNAMIC_DRAW);

	glBindBuffer(GL_UNIFORM_BUFFER, 0);

	// 3. Keep the name, offset and size of each member, so `SetUniform*()`
	//    can write a parameter into the buffer by name. The offsets follow
	//    the std140 layout rules, which OpenGL uses for this block too.
	uniforms = reflection.uniforms;
	return true;
}

void Shader::Use() const
{
	glUseProgram(program_object);

	// Every shader uses binding point 0, so bind our buffer to it each time
	if (uniform_buffer != 0) {
		glBindBufferBase(GL_UNIFORM_BUFFER, UniformBlockBinding, uniform_buffer);
	}
}

void Shader::Delete()
{
	glDeleteProgram(program_object);
	glDeleteBuffers(1, &uniform_buffer);

	program_object = 0;
	uniform_buffer = 0;
}

bool Shader::LinkProgram(const std::string& vertex_source,
                         const std::string& fragment_source)
{
	const auto maybe_vertex_shader = BuildShader(GL_VERTEX_SHADER, vertex_source);
	if (!maybe_vertex_shader) {
		LOG_ERR("OPENGL: Error compiling vertex shader");
		return false;
	}
	const auto vertex_shader = *maybe_vertex_shader;

	const auto maybe_fragment_shader = BuildShader(GL_FRAGMENT_SHADER,
	                                               fragment_source);
	if (!maybe_fragment_shader) {
		LOG_ERR("OPENGL: Error compiling fragment shader");
		glDeleteShader(vertex_shader);
		return false;
	}
	const auto fragment_shader = *maybe_fragment_shader;

	const GLuint shader_program = glCreateProgram();

	if (!shader_program) {
		LOG_ERR("OPENGL: Error creating shader program");
		glDeleteShader(vertex_shader);
		glDeleteShader(fragment_shader);
		return false;
	}

	glAttachShader(shader_program, vertex_shader);
	glAttachShader(shader_program, fragment_shader);

	glLinkProgram(shader_program);

	glDeleteShader(vertex_shader);
	glDeleteShader(fragment_shader);

	// Check the link status
	GLint is_program_linked = GL_FALSE;
	glGetProgramiv(shader_program, GL_LINK_STATUS, &is_program_linked);

	// The info log might contain warnings and info messages even if the
	// linking was successful, so we'll always log it if it's non-empty.
	GLint log_length_bytes = 0;
	glGetProgramiv(shader_program, GL_INFO_LOG_LENGTH, &log_length_bytes);

	// The returned length includes the null termination character
	if (log_length_bytes > 1) {
		std::vector<GLchar> info_log(static_cast<size_t>(log_length_bytes));

		glGetProgramInfoLog(shader_program,
		                    log_length_bytes,
		                    nullptr,
		                    info_log.data());

		if (is_program_linked) {
			LOG_WARNING("OPENGL: Program info log:\n %s",
			            info_log.data());
		} else {
			LOG_ERR("OPENGL: Error linking shader program:\n %s",
			        info_log.data());
		}
	}

	if (!is_program_linked) {
		glDeleteProgram(shader_program);
		return false;
	}

	program_object = shader_program;
	return true;
}

std::optional<GLuint> Shader::BuildShader(const GLenum type,
                                          const std::string& source) const
{
	assert(!source.empty());

	const auto shader = glCreateShader(type);
	if (shader == 0) {
		return {};
	}

	const GLchar* source_ptr = source.c_str();
	const auto source_length = check_cast<GLint>(source.size());

	glShaderSource(shader, 1, &source_ptr, &source_length);

	// Compile the shader
	glCompileShader(shader);

	// Check the compile status
	GLint is_shader_compiled = 0;

	glGetShaderiv(shader, GL_COMPILE_STATUS, &is_shader_compiled);

	// The info log might contain warnings and info messages even if the
	// compilation was successful, so we'll always log it if it's non-empty.
	GLint log_length_bytes = 0;
	glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &log_length_bytes);

	// The returned length includes the null termination character
	if (log_length_bytes > 1) {
		std::vector<GLchar> info_log(log_length_bytes);
		glGetShaderInfoLog(shader, log_length_bytes, nullptr, info_log.data());

		if (is_shader_compiled) {
			LOG_WARNING("OPENGL: Shader info log: %s", info_log.data());
		} else {
			LOG_ERR("OPENGL: Error compiling shader: %s",
			        info_log.data());
		}
	}

	if (!is_shader_compiled) {
		glDeleteShader(shader);
		return {};
	}

	return shader;
}

bool Shader::WriteUniformBlock(const std::string& name,
                               const std::span<const std::byte> value) const
{
	if (uniform_buffer == 0) {
		return false;
	}

	const auto it = std::ranges::find(uniforms, name, &ShaderUniform::name);
	if (it == uniforms.end()) {
		return false;
	}
	assert(check_cast<int>(value.size()) <= it->size_bytes);

	glBindBuffer(GL_UNIFORM_BUFFER, uniform_buffer);
	glBufferSubData(GL_UNIFORM_BUFFER,
	                it->offset_bytes,
	                check_cast<GLsizeiptr>(value.size()),
	                value.data());
	glBindBuffer(GL_UNIFORM_BUFFER, 0);

	return true;
}

GLint Shader::GetUniformLocation(const std::string& name) const
{
	const auto location = glGetUniformLocation(program_object, name.c_str());
#ifdef DEBUG_OPENGL
	if (location == -1) {
		LOG_DEBUG("OPENGL: Error retrieving location of '%s' uniform",
		          name.c_str());
	}
#endif
	return location;
}

void Shader::SetUniform1i(const std::string& name, const int val) const
{
	const auto value = check_cast<GLint>(val);
	if (WriteUniformBlock(name, std::as_bytes(std::span(&value, 1)))) {
		return;
	}
	const auto location = GetUniformLocation(name);
	if (location != -1) {
		glUniform1i(location, val);
	}
}

void Shader::SetUniform1f(const std::string& name, const float val) const
{
	if (WriteUniformBlock(name, std::as_bytes(std::span(&val, 1)))) {
		return;
	}
	const auto location = GetUniformLocation(name);
	if (location != -1) {
		glUniform1f(location, val);
	}
}

void Shader::SetUniform2f(const std::string& name, const float val1,
                          const float val2) const
{
	const std::array<float, 2> values = {val1, val2};
	if (WriteUniformBlock(name, std::as_bytes(std::span(values)))) {
		return;
	}
	const auto location = GetUniformLocation(name);
	if (location != -1) {
		glUniform2f(location, val1, val2);
	}
}

void Shader::SetUniform3f(const std::string& name, const float val1,
                          const float val2, const float val3) const
{
	const std::array<float, 3> values = {val1, val2, val3};
	if (WriteUniformBlock(name, std::as_bytes(std::span(values)))) {
		return;
	}
	const auto location = GetUniformLocation(name);
	if (location != -1) {
		glUniform3f(location, val1, val2, val3);
	}
}

#endif
