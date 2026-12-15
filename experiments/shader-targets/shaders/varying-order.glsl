#version 330 core

// Synthetic test: the stages declare their varyings in different orders,
// so only name-based matching gives them the same locations.

#if defined(VERTEX)

layout (location = 0) in vec2 a_position;

out vec2 v_first;
out vec3 v_second;
out float v_third;

void main()
{
	gl_Position = vec4(a_position, 0.0, 1.0);
	v_first     = a_position;
	v_second    = vec3(a_position, 1.0);
	v_third     = a_position.x;
}

#elif defined(FRAGMENT)

in float v_third;
in vec3 v_second;
in vec2 v_first;

out vec4 FragColor;

void main()
{
	FragColor = vec4(v_first, v_second.z, v_third);
}

#endif
