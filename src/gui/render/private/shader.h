// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DOSBOX_SHADER_H
#define DOSBOX_SHADER_H

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "shader_common.h"
#include "shader_compiler.h"

#include "glad/gl.h"

struct Shader {
	ShaderInfo info       = {};
	GLuint program_object = 0;

	// Only for shaders built by `BuildCompiledShaderProgram()` that have a
	// uniform block: the buffer with the block's values, and the
	// name, offset and size of each member
	GLuint uniform_buffer               = 0;
	std::vector<ShaderUniform> uniforms = {};

	// Builds `program_object` from an OpenGL GLSL source with both stages
	// inside their `VERTEX` and `FRAGMENT` preprocessor definitions.
	// Returns false on error.
	bool BuildShaderProgram(const std::string& shader_source);

	// Builds `program_object` from the compiled GLSL 330 of both stages,
	// and `uniform_buffer` if `reflection` has a uniform block. Returns
	// false on error.
	bool BuildCompiledShaderProgram(const std::string& vertex_source,
	                                const std::string& fragment_source,
	                                const ShaderReflection& reflection);

	// Makes this the current program, with its uniform buffer bound
	void Use() const;

	// Deletes the program and the uniform buffer
	void Delete();

	// Sets a parameter or sampler by name: a member of the uniform block if
	// there's one of that name, otherwise a loose uniform. Does nothing if
	// the shader has neither.
	void SetUniform1i(const std::string& name, const int val) const;

	void SetUniform1f(const std::string& name, const float val) const;

	void SetUniform2f(const std::string& name, const float val1,
	                  const float val2) const;

	void SetUniform3f(const std::string& name, const float val1,
	                  const float val2, const float val3) const;

private:
	// Compiles both stages and links them into `program_object`. Logs the
	// errors and returns false on failure.
	bool LinkProgram(const std::string& vertex_source,
	                 const std::string& fragment_source);

	// Compiles one stage (`type` is `GL_VERTEX_SHADER` or
	// `GL_FRAGMENT_SHADER`). Logs the errors and returns nothing on
	// failure.
	std::optional<GLuint> BuildShader(const GLenum type,
	                                  const std::string& source) const;

	// Writes `value` into the uniform buffer at the offset of the member
	// called `name`. Returns false if there's no uniform buffer or no such
	// member.
	bool WriteUniformBlock(const std::string& name,
	                       std::span<const std::byte> value) const;

	GLint GetUniformLocation(const std::string& name) const;
};

#endif // DOSBOX_SHADER_H
