#version 450
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_texture;
layout(push_constant) uniform Look { vec4 k; } look;

void main()
{
	// k.x how dark each game line's last row, k.y how strong the mask, k.z the mask's stripes across the picture.
	float last_row = step(0.6667, fract(v_uv.y * 240.0));
	float stripe = fract(v_uv.x * look.k.z);
	float red = 1.0 - step(0.3333, stripe);
	float blue = step(0.6667, stripe);
	vec3 mask = vec3(1.0 - look.k.y) + look.k.y * vec3(red, 1.0 - red - blue, blue);
	o_color = vec4(texture(u_texture, v_uv).rgb * (1.0 - look.k.x * last_row) * mask, 1.0);
}
