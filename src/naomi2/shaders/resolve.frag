#version 450
// Antialiasing (RasterOptions::aa): each pixel the average of the k x k drawn for it
layout(set = 2, binding = 0) uniform sampler2D src;
layout(set = 3, binding = 0) uniform RUni { int k; } u;
layout(location = 0) out vec4 out_col;
void main()
{
	ivec2 p = ivec2(gl_FragCoord.xy) * u.k;
	vec4 s = vec4(0.0);
	for (int y = 0; y < u.k; y++)
		for (int x = 0; x < u.k; x++)
			s += texelFetch(src, p + ivec2(x, y), 0);
	out_col = s / float(u.k * u.k);
}
