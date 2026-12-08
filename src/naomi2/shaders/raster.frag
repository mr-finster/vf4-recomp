#version 450
// The polygons' fragment shader (sdlgpu_raster.cpp; metal_raster.mm's fs_main, pvr_raster.cpp's per-pixel work):
// shading instruction, texture (point or the CPU's 8-bit bilinear, mip level by the same rule), offset colour, fog,
// colour clamp, alpha test, depth. Blending is fixed-function: every PowerVR blend instruction is a standard factor.
layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 col_in;
layout(location = 2) in vec4 spc_in;
layout(location = 3) flat in vec4 colf;
layout(location = 4) flat in vec4 spcf;
layout(location = 5) noperspective in float z;
layout(location = 6) noperspective in vec2 uvz;

layout(set = 2, binding = 0) uniform usampler2D tex;

layout(set = 3, binding = 0) uniform Poly
{
	uint flags;
	int shad_instr, fog_ctrl, src_instr, dst_instr, levels, pass;
	float lod_bias, tw, th;
	int cx0, cy0, cx1, cy1;   // mode 3 clip: no drawing inside
} p;
layout(set = 3, binding = 1) uniform FUni
{
	vec4 tab[64];   // the fog table: 128 pairs
	vec4 ram, vert, clamp_min, clamp_max;
	float density, pt_ref;
	uint clamp_on, pad;
} f;

layout(location = 0) out vec4 out_col;

const uint F_TEX = 1u, F_OFFSET = 2u, F_GOURAUD = 4u, F_USE_ALPHA = 8u, F_IGNORE_TEX_A = 16u, F_BILINEAR = 32u,
	F_CLAMP_U = 64u, F_CLAMP_V = 128u, F_FLIP_U = 256u, F_FLIP_V = 512u, F_COLOR_CLAMP = 1024u, F_CLIP_OUT = 2048u;

float tab_at(int i) { return f.tab[i >> 2][i & 3]; }

float fog_lookup(float invw)
{
	float zz = min(255.9999, max(1.0, f.density * invw));
	int e;
	float m = frexp(zz, e);
	e -= 1;
	float mm = (2.0 * m) * 16.0 - 16.0;
	int fi = int(mm);
	float fr = mm - float(fi);
	int idx = min(127, max(0, fi + e * 16));
	return tab_at(idx * 2) * (1.0 - fr) + tab_at(idx * 2 + 1) * fr;
}

int wrapc(int i, int n, bool cl, bool flip)
{
	if (cl)
		return i < 0 ? 0 : i >= n ? n - 1 : i;
	if (flip)
	{
		int q = i & (2 * n - 1);
		return q < n ? q : 2 * n - 1 - q;
	}
	return i & (n - 1);
}

vec4 sample_tex(int level, float u, float v)
{
	ivec2 sz = textureSize(tex, level);
	int w = sz.x, h = sz.y;
	bool cu = (p.flags & F_CLAMP_U) != 0u, cv = (p.flags & F_CLAMP_V) != 0u;
	bool fu = (p.flags & F_FLIP_U) != 0u, fv = (p.flags & F_FLIP_V) != 0u;
	if ((p.flags & F_BILINEAR) == 0u)
	{
		int x = wrapc(int(floor(u * float(w))), w, cu, fu);
		int y = wrapc(int(floor(v * float(h))), h, cv, fv);
		return vec4(texelFetch(tex, ivec2(x, y), level)) * (1.0 / 255.0);
	}
	float s = u * float(w) - 0.5, t = v * float(h) - 0.5;
	float fs = floor(s), ft = floor(t);
	int x0 = int(fs), y0 = int(ft);
	uint ax = uint((s - fs) * 256.0), ay = uint((t - ft) * 256.0);
	int xa = wrapc(x0, w, cu, fu), xb = wrapc(x0 + 1, w, cu, fu);
	int ya = wrapc(y0, h, cv, fv), yb = wrapc(y0 + 1, h, cv, fv);
	uvec4 c00 = texelFetch(tex, ivec2(xa, ya), level), c10 = texelFetch(tex, ivec2(xb, ya), level);
	uvec4 c01 = texelFetch(tex, ivec2(xa, yb), level), c11 = texelFetch(tex, ivec2(xb, yb), level);
	uvec4 top = (c00 * (256u - ax) + c10 * ax) >> 8, bot = (c01 * (256u - ax) + c11 * ax) >> 8;
	uvec4 c = (top * (256u - ay) + bot * ay) >> 8;
	return vec4(c) * (1.0 / 255.0);
}

// pvr_raster.cpp's quick log2, so the mip level is picked the same way
float fast_log2(float x)
{
	uint b = floatBitsToUint(x);
	float e = float(int(b >> 23) - 127);
	float m = uintBitsToFloat((b & 0x7FFFFFu) | 0x3F800000u);
	return e + (m - 1.0) * (1.34 - 0.34 * (m - 1.0));
}

void main()
{
	// d(u)/dx from the planes of u/w and 1/w, as pvr_raster.cpp (both are linear on screen, so exact)
	vec2 gx = dFdx(uvz), gy = dFdy(uvz);
	float zx = dFdx(z), zy = dFdy(z);
	float iw = 1.0 / z;
	vec2 tsz = vec2(p.tw, p.th);
	vec2 duvx = (gx - uv * zx) * iw * tsz, duvy = (gy - uv * zy) * iw * tsz;
	if ((p.flags & F_CLIP_OUT) != 0u)
	{
		int x = int(gl_FragCoord.x), y = int(gl_FragCoord.y);
		if (x >= p.cx0 && x < p.cx1 && y >= p.cy0 && y < p.cy1)
			discard;
	}
	vec4 col, offs;
	if ((p.flags & F_GOURAUD) != 0u) { col = col_in; offs = spc_in; }
	else { col = colf; offs = spcf; }
	if ((p.flags & F_USE_ALPHA) == 0u)
		col.a = 1.0;
	if (p.fog_ctrl == 3)
	{
		col.rgb = f.ram.rgb;
		col.a = fog_lookup(z);
	}
	if ((p.flags & F_TEX) != 0u)
	{
		int level = 0;
		if (p.levels > 1)
		{
			float r2 = max(dot(duvx, duvx), dot(duvy, duvy));
			float lod = r2 > 0.0 ? 0.5 * fast_log2(r2) + p.lod_bias : 0.0;
			if (lod > 0.5)
				level = min(p.levels - 1, int(lod + 0.5));
		}
		vec4 tc = sample_tex(level, uv.x, uv.y);
		if ((p.flags & F_IGNORE_TEX_A) != 0u)
			tc.a = 1.0;
		if (p.shad_instr == 0) col = tc;
		else if (p.shad_instr == 1) { col.rgb *= tc.rgb; col.a = tc.a; }
		else if (p.shad_instr == 2) col.rgb = col.rgb + (tc.rgb - col.rgb) * tc.a;
		else col *= tc;
		if ((p.flags & F_OFFSET) != 0u)
			col.rgb += offs.rgb;
	}
	if ((p.flags & F_COLOR_CLAMP) != 0u && f.clamp_on != 0u)
		col = min(f.clamp_max, max(f.clamp_min, col));
	if (p.fog_ctrl == 0)
	{
		float fg = fog_lookup(z);
		col.rgb = col.rgb + (f.ram.rgb - col.rgb) * fg;
	}
	else if (p.fog_ctrl == 1 && (p.flags & F_OFFSET) != 0u)
		col.rgb = col.rgb + (f.vert.rgb - col.rgb) * offs.a;
	if (p.pass == 1)
	{
		float a = floor(clamp(col.a, 0.0, 1.0) * 255.0 + 0.5) / 255.0;
		if (f.pt_ref > a)
			discard;
		col.a = 1.0;
	}
	out_col = clamp(col, 0.0, 1.0);
	// 1/w into [0, 1], keeping its order (the CPU compares 1/w itself); 1/w from the position's w, which is 1/w at
	// every pixel (z, interpolated linearly, went wrong at the screen's corners on Mesa's software Vulkan)
	float zw = gl_FragCoord.w;
	gl_FragDepth = zw / (1.0 + zw);
}
