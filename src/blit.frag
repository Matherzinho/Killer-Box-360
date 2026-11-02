#version 450
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_texture;
layout(push_constant) uniform Look { vec4 k; } look;

void main()
{
	// k.x how dark the lines, k.y how strong the mask. Both from the pixel's own row and column, three to a game pixel at 720,
	// not from the picture's coordinate: exact down to the last row, and a smooth curve, so the TV's stretch to 1080 can't
	// turn them into lines of uneven thickness.
	float last_row = 0.5 + 0.5 * cos(6.2831853 * (fract(gl_FragCoord.y / 3.0) - 0.8333));
	float stripe = fract(gl_FragCoord.x / 3.0);
	float red = 1.0 - step(0.3333, stripe);
	float blue = step(0.6667, stripe);
	vec3 mask = vec3(1.0 - look.k.y) + look.k.y * vec3(red, 1.0 - red - blue, blue);
	o_color = vec4(texture(u_texture, v_uv).rgb * (1.0 - look.k.x * last_row) * mask, 1.0);
}
