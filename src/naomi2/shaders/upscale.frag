#version 450
// Display > Quality > Upscaling, Sharp (vf4play.cpp, Upscaler): the drawn picture enlarged to the window by a
// Catmull-Rom filter (sharper than the renderer's bilinear) and then sharpened by its local contrast: each pixel
// pushed away from its four neighbours' mean by an amount that shrinks where the contrast is already high, and kept
// within its neighbourhood's darkest and brightest (so no halos or ringing). For a picture drawn below the window's
// size (a lower Resolution on a slower graphics card) to look nearly as crisp as one drawn at it.
// SDL's renderer's own vertex shader in front (as crt_colours.h's): its colour and texture coordinate in.
layout(location = 0) in vec4 v_colour;
layout(location = 1) in vec2 uv;
layout(set = 2, binding = 0) uniform sampler2D pic;
layout(set = 3, binding = 0) uniform Up
{
	vec4 size;   // the picture's width, height, 1 / width, 1 / height (texels)
	vec4 opt;    // x: sharpening, 0 to 1; y: opaque (1: the picture's alpha taken as 1)
};
layout(location = 0) out vec4 out_col;

// Catmull-Rom in 9 bilinear taps (the filter's weights folded so that pairs of texels are one linear fetch)
vec3 catmull_rom(vec2 p)
{
	vec2 s = p * size.xy;
	vec2 c = floor(s - 0.5) + 0.5;
	vec2 f = s - c;
	vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
	vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
	vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
	vec2 w3 = f * f * (-0.5 + 0.5 * f);
	vec2 w12 = w1 + w2;
	vec2 o12 = w2 / w12;
	vec2 t0 = (c - 1.0) * size.zw, t3 = (c + 2.0) * size.zw, t12 = (c + o12) * size.zw;
	vec3 r = vec3(0.0);
	r += texture(pic, vec2(t0.x, t0.y)).rgb * w0.x * w0.y;
	r += texture(pic, vec2(t12.x, t0.y)).rgb * w12.x * w0.y;
	r += texture(pic, vec2(t3.x, t0.y)).rgb * w3.x * w0.y;
	r += texture(pic, vec2(t0.x, t12.y)).rgb * w0.x * w12.y;
	r += texture(pic, vec2(t12.x, t12.y)).rgb * w12.x * w12.y;
	r += texture(pic, vec2(t3.x, t12.y)).rgb * w3.x * w12.y;
	r += texture(pic, vec2(t0.x, t3.y)).rgb * w0.x * w3.y;
	r += texture(pic, vec2(t12.x, t3.y)).rgb * w12.x * w3.y;
	r += texture(pic, vec2(t3.x, t3.y)).rgb * w3.x * w3.y;
	return r;
}

void main()
{
	vec3 c = catmull_rom(uv);
	// the four neighbours a texel away, and the neighbourhood's range
	vec3 n = texture(pic, uv + vec2(0.0, -size.w)).rgb, s = texture(pic, uv + vec2(0.0, size.w)).rgb;
	vec3 e = texture(pic, uv + vec2(size.z, 0.0)).rgb, w = texture(pic, uv + vec2(-size.z, 0.0)).rgb;
	vec3 lo = min(min(min(n, s), min(e, w)), c), hi = max(max(max(n, s), max(e, w)), c);
	c = clamp(c, lo, hi);
	// contrast-adaptive: full strength in flat areas, less where the neighbourhood already spans much
	vec3 amount = sqrt(clamp(min(lo, 1.0 - hi) / max(hi, 1e-4), 0.0, 1.0)) * opt.x;
	vec3 mean = (n + s + e + w) * 0.25;
	c = clamp(c + (c - mean) * amount, lo, hi);
	float a = opt.y > 0.5 ? 1.0 : texture(pic, uv).a;
	out_col = vec4(c, a) * v_colour;
}
