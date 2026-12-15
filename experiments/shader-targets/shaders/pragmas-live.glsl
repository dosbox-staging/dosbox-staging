#version 330 core

// Our custom pragmas as live lines (not inside a comment), to see whether
// glslang's preprocessor lets them through.

#pragma dialect     vulkan
#pragma name        Main_Pass1
#pragma output_size Viewport
#pragma force_single_scan on
#pragma parameter OUTPUT_GAMMA "OUTPUT GAMMA" 2.0 0.0 5.0 0.1

#if defined(VERTEX)

layout (location = 0) in vec2 a_position;

void main()
{
	gl_Position = vec4(a_position, 0.0, 1.0);
}

#elif defined(FRAGMENT)

out vec4 FragColor;

uniform Params {
	float OUTPUT_GAMMA;
};

void main()
{
	FragColor = vec4(OUTPUT_GAMMA);
}

#endif
