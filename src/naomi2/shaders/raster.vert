#version 450
// The polygons' vertex shader (sdlgpu_raster.cpp; metal_raster.mm's vs_main): screen x, y and 1/w in, clip position
// with w = 1/(1/w), so attributes are interpolated perspective-correct as the CPU interpolates attr/w.
// Display > Quality > Lighting, GPU: an Elan vertex's lighting worked out here by the sums of elan_geom.cpp's
// light_vertex (the first volume; the second isn't drawn). in_lmodel: its light set in the storage buffer, or
// LIT_NONE for a vertex lit already or not at all; bit 31: a textured polygon's, whose offset isn't added to its base
layout(location = 0) in vec3 in_pos;   // x, y (game pixels at the drawing scale), 1/w
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_col;
layout(location = 3) in vec4 in_spc;
layout(location = 4) in vec3 in_lpos;   // view space: the point lit
layout(location = 5) in vec3 in_lnrm;   // and its normal (unit length)
layout(location = 6) in uint in_lmodel;
layout(location = 7) in float in_gloss;

layout(set = 1, binding = 0) uniform VUni { vec4 u; };   // 2/width, 2/height, (unused), Highlights: 1 Soft, 0 Arcade
// A light set (elan_geom.cpp, pack_light_set): 4 vec4s (the lights' count, base over full, the ambient light from the
// material's base, from its offset; the ambient base; the ambient offset; unused), then 5 a light (colour and
// routing; unit direction and diffuse mode; position and specular mode; direction and flags: 1 parallel, 2 diffuse,
// 4 specular, 8 distance not inverted; distance attenuation a, b, angle attenuation a, b)
layout(std430, set = 0, binding = 0) readonly buffer LightSets { vec4 ls[]; };

layout(location = 0) out vec2 uv;
layout(location = 1) out vec4 col;
layout(location = 2) out vec4 spc;
layout(location = 3) flat out vec4 colf;
layout(location = 4) flat out vec4 spcf;
layout(location = 5) noperspective out float z;
layout(location = 6) noperspective out vec2 uvz;   // u/w, v/w: linear on screen, for the mip level (as the CPU)

const uint LIT_NONE = 0xFFFFFFFFu, LIT_TEX = 0x80000000u;
const int SET_VEC4S = 84;

vec3 unit(vec3 a)
{
	float l = sqrt(dot(a, a));
	return l > 0.0 ? a / l : a;
}

float soft01(float f)
{
	if (f <= 0.8) return max(0.0, f);
	return 0.8 + 0.2 * (1.0 - exp(-(f - 0.8) / 0.2));
}

void light(inout vec4 base, inout vec4 offs, vec3 pos, vec3 n, int b, float gloss)
{
	vec3 diffuse = vec3(0.0), specular = vec3(0.0);
	float dalpha = 0.0, salpha = 0.0;
	bool soft = u.w != 0.0;
	float shine = soft ? 0.5 : 1.0;
	vec3 pn = unit(pos);
	float dn = dot(pn, n);
	vec3 refl = pn - 2.0 * dn * n;
	vec4 h = ls[b];
	int count = int(h.x);
	for (int i = 0; i < count; i++)
	{
		int L = b + 4 + 5 * i;
		vec4 c = ls[L], nd = ls[L + 1], lp = ls[L + 2], dr = ls[L + 3], at = ls[L + 4];
		uint fl = uint(dr.w);
		int routing = int(c.w);
		vec3 lc = c.rgb;
		vec3 ldir;
		if ((fl & 1u) != 0u)
			ldir = nd.xyz;
		else
		{
			vec3 tl = lp.xyz - pos;
			ldir = unit(tl);
			if (at.x != 1.0 || at.y != 0.0)
			{
				float dist = sqrt(dot(tl, tl));
				if ((fl & 8u) == 0u)
					dist = 1.0 / dist;
				lc *= clamp(at.y * dist + at.x, 0.0, 1.0);
			}
			if (at.z != 1.0 || at.w != 0.0)
			{
				float cc = 1.0 - dot(ldir, dr.xyz);   // (past 90 degrees too: elan_geom.cpp, light_vertex)
				lc *= clamp(cc * at.w + at.z, 0.0, 1.0);
			}
		}
		if ((fl & 2u) != 0u)
		{
			float f = (routing & 8) != 0 ? -2.0 : 2.0;
			int dmode = int(nd.w);
			if (dmode == 0)
				f *= max(dot(n, ldir), 0.0);
			else if (dmode == 1)
				f *= abs(dot(n, ldir));
			if ((routing & 4) != 0)
				dalpha += lc.r * f;
			else if ((routing & 2) == 0)
				diffuse += lc * f * base.rgb;
			else
				specular += lc * f * base.rgb;
		}
		if ((fl & 4u) != 0u)
		{
			float f = (routing & 8) != 0 ? -2.0 : 2.0;
			int smode = int(lp.w);
			float bb = smode == 0 ? max(dot(ldir, refl), 0.0) : smode == 1 ? abs(dot(ldir, refl)) : -1.0;
			if (bb >= 0.0)   // (pow(0, g) is 0 for g > 0 and 1 for g = 0, as the CPU's std::pow; GLSL leaves pow(0, 0) undefined)
				f *= gloss == 0.0 ? 1.0 : (bb == 0.0 && gloss > 0.0) ? 0.0 : clamp(pow(bb, gloss), 0.0, 1.0);
			if ((routing & 4) != 0)
				salpha += lc.r * f;
			else if ((routing & 1) == 0)
				diffuse += lc * f * offs.rgb;
			else
				specular += lc * (f * shine) * offs.rgb;
		}
	}
	vec3 ab = ls[b + 1].rgb, ao = ls[b + 2].rgb;
	diffuse += h.z != 0.0 ? ab * base.rgb : ab;
	specular += h.w != 0.0 ? ao * offs.rgb : ao;
	base = vec4(diffuse, base.a + dalpha);
	offs = vec4(specular, offs.a + salpha);
	if (h.y != 0.0)
	{
		offs.rgb += max(base.rgb - 1.0, vec3(0.0)) * shine;
		offs.a += max(base.a - 1.0, 0.0);
	}
	base = vec4(soft ? vec3(soft01(base.r), soft01(base.g), soft01(base.b)) : clamp(base.rgb, 0.0, 1.0), clamp(base.a, 0.0, 1.0));
	offs = clamp(offs, 0.0, 1.0);
}

void main()
{
	float w = 1.0 / in_pos.z;
	gl_Position = vec4((in_pos.x * u.x - 1.0) * w, (1.0 - in_pos.y * u.y) * w, 0.5 * w, w);
	uv = in_uv;
	vec4 c = in_col, s = in_spc;
	if (in_lmodel != LIT_NONE)
	{
		light(c, s, in_lpos, in_lnrm, int(in_lmodel & 0x7FFFFFFFu) * SET_VEC4S, in_gloss);
		if ((in_lmodel & LIT_TEX) == 0u)
			c += s;
	}
	col = c;
	spc = s;
	colf = c;
	spcf = s;
	z = in_pos.z;
	uvz = in_uv * in_pos.z;
}
