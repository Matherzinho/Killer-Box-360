#version 450
// Sharp bilinear: each game pixel stays solid, and only the last screen pixel towards its neighbour blends. Takes a linear sampler.
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_texture;
layout(push_constant) uniform Look { vec4 k; } look;

void main()
{
	const vec2 size = vec2(320.0, 240.0);
	// Three screen pixels to a game pixel: solid out to a third of it either side of its centre.
	vec2 p = v_uv * size;
	vec2 cell = floor(p);
	vec2 from_centre = p - cell - vec2(0.5);
	vec2 past = from_centre - clamp(from_centre, vec2(-0.33333, -0.33333), vec2(0.33333, 0.33333));
	vec3 c = texture(u_texture, (cell + vec2(0.5) + past * 3.0) / size).rgb;
	// k.x how dark the lines, k.y how strong the mask. Both from the pixel's own row and column, three to a game pixel at 720,
	// not from the picture's coordinate: exact down to the last row, and a smooth curve, so the TV's stretch to 1080 can't
	// turn them into lines of uneven thickness.
	float last_row = 0.5 + 0.5 * cos(6.2831853 * (fract(gl_FragCoord.y / 3.0) - 0.8333));
	float stripe = fract(gl_FragCoord.x / 3.0);
	float red = 1.0 - step(0.3333, stripe);
	float blue = step(0.6667, stripe);
	vec3 mask = vec3(1.0 - look.k.y) + look.k.y * vec3(red, 1.0 - red - blue, blue);
	o_color = vec4(c * (1.0 - look.k.x * last_row) * mask, 1.0);
}
