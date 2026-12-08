// The rasterizer: draws a Scene's triangles the way the PowerVR2 (as the reference's GL renderer shows it) would:
// opaque list, punch-through list (alpha test), opaque modifier volumes (intensity shadows), then the translucent
// list sorted back to front. Depth is 1/w ("greater" is nearer). Perspective-correct texture coordinates and
// colours, bilinear sampling with mipmaps or point sampling, shading instructions, offset colour, table and vertex fog,
// blending. The screen is cut into bands of rows that threads draw independently.
#include "render_scene.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace naomi2::rend {

namespace {

constexpr int BAND = 16;   // rows per band

inline float u8f(u32 v) { return (float)v * (1.f / 255.f); }

struct Fog
{
	float density = 0;
	float tab[128][2];   // [i][0] = high byte (start of the step), [1] = low byte
	float ram[3], vert[3];
	float clamp_min[4], clamp_max[4];
	bool clamp_on = false;
	float lookup(float invw) const
	{
		float z = std::min(255.9999f, std::max(1.f, density * invw));
		int e;
		float m = std::frexp(z, &e);   // z = m * 2^e, m in [0.5, 1)
		e -= 1;                        // z = (2m) * 2^e
		float mm = (2 * m) * 16.f - 16.f;
		int fi = (int)mm;
		float fr = mm - (float)fi;
		int idx = std::min(127, std::max(0, fi + e * 16));
		return tab[idx][0] * (1 - fr) + tab[idx][1] * fr;
	}
};

// A polygon's state, decoded once per frame
struct PState
{
	const Texture *tex = nullptr;
	bool texture, offset, gouraud, use_alpha, ignore_tex_a, bilinear, clamp_u, clamp_v, flip_u, flip_v;
	bool color_clamp, zwrite, shadow, punch, translucent;
	int shad_instr, fog_ctrl, src_instr, dst_instr, depth_mode, cull;
	float lod_bias;
	int clip_mode;   // 0 none, 2 draw inside rect, 3 draw outside rect
	int cx0, cy0, cx1, cy1;
	bool blend_plain;   // one x src + zero x dst
};

struct Ctx
{
	const Scene *sc;
	const u32 *pvr;
	std::vector<PState> ps;
	Fog fog;
	float pt_ref;
	float shad_scale;
	bool shad_intensity;
	u32 *color;
	float *depth;
	u8 *stencil;
	int width, height;
	int cull_flip;
	double cull_small;   // FPU_CULL_VAL in the frame's pixels: a triangle whose |det| is under it is culled
	bool modvols;
	// triangles per band, per pass: 0 opaque (with background), 1 punch-through, 2 translucent (sorted)
	std::vector<std::vector<u32>> bins[3];
	std::vector<u32> mvbins_dummy;
	const std::vector<Tri> *lists[3];
	std::vector<Tri> sorted_tr;
};

inline int wrap(int i, int n, bool clamp, bool flip)
{
	if (clamp)
		return i < 0 ? 0 : i >= n ? n - 1 : i;
	if (flip)
	{
		int p = i & (2 * n - 1);
		return p < n ? p : 2 * n - 1 - p;
	}
	return i & (n - 1);
}

// Samples a texture level: returns RGBA 0..1
inline void sample(const PState &st, int level, float u, float v, float *out)
{
	const Texture *t = st.tex;
	int w = (int)t->lw[level], h = (int)t->lh[level];
	const u32 *tx = &t->texels[t->offs[level]];
	if (!st.bilinear)
	{
		int x = wrap((int)std::floor(u * w), w, st.clamp_u, st.flip_u);
		int y = wrap((int)std::floor(v * h), h, st.clamp_v, st.flip_v);
		u32 c = tx[y * w + x];
		out[0] = u8f(c & 255); out[1] = u8f((c >> 8) & 255); out[2] = u8f((c >> 16) & 255); out[3] = u8f(c >> 24);
		return;
	}
	float s = u * w - 0.5f, tt = v * h - 0.5f;
	float fs = std::floor(s), ft = std::floor(tt);
	int x0 = (int)fs, y0 = (int)ft;
	u32 ax = (u32)((s - fs) * 256.f), ay = (u32)((tt - ft) * 256.f);
	int xa = wrap(x0, w, st.clamp_u, st.flip_u), xb = wrap(x0 + 1, w, st.clamp_u, st.flip_u);
	int ya = wrap(y0, h, st.clamp_v, st.flip_v), yb = wrap(y0 + 1, h, st.clamp_v, st.flip_v);
	u32 c00 = tx[ya * w + xa], c10 = tx[ya * w + xb], c01 = tx[yb * w + xa], c11 = tx[yb * w + xb];
	// two channels at a time (16-bit lanes)
	auto lerp2 = [](u32 a, u32 b, u32 f) {
		u32 a0 = a & 0x00FF00FF, a1 = (a >> 8) & 0x00FF00FF;
		u32 b0 = b & 0x00FF00FF, b1 = (b >> 8) & 0x00FF00FF;
		u32 r0 = ((a0 * (256 - f) + b0 * f) >> 8) & 0x00FF00FF;
		u32 r1 = ((a1 * (256 - f) + b1 * f) >> 8) & 0x00FF00FF;
		return r0 | (r1 << 8);
	};
	u32 top = lerp2(c00, c10, ax), bot = lerp2(c01, c11, ax);
	u32 c = lerp2(top, bot, ay);
	out[0] = u8f(c & 255); out[1] = u8f((c >> 8) & 255); out[2] = u8f((c >> 16) & 255); out[3] = u8f(c >> 24);
}

inline float fast_log2(float x)
{
	u32 b;
	memcpy(&b, &x, 4);
	float e = (float)((int)(b >> 23) - 127);
	u32 mb = (b & 0x7FFFFF) | 0x3F800000;
	float m;
	memcpy(&m, &mb, 4);
	return e + (m - 1.f) * (1.34f - 0.34f * (m - 1.f));   // close enough for picking a level
}

struct Plane
{
	float c, dx, dy;   // value at (x0, y0) of the first vertex, and steps
};

inline bool depth_pass(int mode, float z, float d)
{
	switch (mode)
	{
	case 0: return false;
	case 1: return z < d;
	case 2: return z == d;
	case 3: return z <= d;
	case 4: return z > d;
	case 5: return z != d;
	case 6: return z >= d;
	default: return true;
	}
}

inline float factor(int instr, bool src, const float *s, const float *d, int ch)
{
	switch (instr)
	{
	case 0: return 0;
	case 1: return 1;
	case 2: return src ? d[ch] : s[ch];
	case 3: return 1 - (src ? d[ch] : s[ch]);
	case 4: return s[3];
	case 5: return 1 - s[3];
	case 6: return d[3];
	default: return 1 - d[3];
	}
}

inline u32 pack(const float *c)
{
	auto q = [](float f) { return (u32)(std::min(1.f, std::max(0.f, f)) * 255.f + 0.5f); };
	return q(c[0]) | q(c[1]) << 8 | q(c[2]) << 16 | q(c[3]) << 24;
}

// Draws one triangle into rows [by0, by1) of the frame. pass: 0 opaque, 1 punch-through, 2 translucent
void draw_tri(Ctx &cx, const Tri &t, int pass, int by0, int by1)
{
	const Scene &sc = *cx.sc;
	const PState &st = cx.ps[t.poly];
	const Vert *v[3] = {&sc.verts[t.v[0]], &sc.verts[t.v[1]], &sc.verts[t.v[2]]};
	double x0 = v[0]->x, y0 = v[0]->y;
	double det = ((double)v[1]->x - x0) * ((double)v[2]->y - y0) - ((double)v[2]->x - x0) * ((double)v[1]->y - y0);
	if (!(det == det) || det == 0)
		return;
	// Culling: modes 1-3 cull a triangle with |det| under FPU_CULL_VAL ("cull if small"); 2 and 3 also cull one
	// winding each
	if (st.cull >= 1 && std::fabs(det) < cx.cull_small)
		return;
	if (st.cull >= 2)
	{
		bool neg = det < 0;
		if ((st.cull == 2) == (neg != (bool)cx.cull_flip))
			return;
	}
	float ymn = std::min(v[0]->y, std::min(v[1]->y, v[2]->y)), ymx = std::max(v[0]->y, std::max(v[1]->y, v[2]->y));
	float xmn = std::min(v[0]->x, std::min(v[1]->x, v[2]->x)), xmx = std::max(v[0]->x, std::max(v[1]->x, v[2]->x));
	int ry0 = std::max(by0, (int)std::ceil(ymn - 0.5f)), ry1 = std::min(by1 - 1, (int)std::floor(ymx - 0.5f));
	int rx0 = std::max(0, (int)std::ceil(xmn - 0.5f)), rx1 = std::min(cx.width - 1, (int)std::floor(xmx - 0.5f));
	if (st.clip_mode == 2)
	{
		ry0 = std::max(ry0, st.cy0); ry1 = std::min(ry1, st.cy1 - 1);
		rx0 = std::max(rx0, st.cx0); rx1 = std::min(rx1, st.cx1 - 1);
	}
	if (ry0 > ry1 || rx0 > rx1)
		return;

	// Edges, computed from canonically ordered endpoints so shared edges split pixels exactly
	struct Edge { double a, b, c; bool incl; } e[3];
	{
		int o[3] = {0, 1, 2};
		if (det < 0) std::swap(o[1], o[2]);   // make the inside positive
		for (int k = 0; k < 3; k++)
		{
			const Vert *p = v[o[k]], *q = v[o[(k + 1) % 3]];
			bool rev = (p->y > q->y) || (p->y == q->y && p->x > q->x);
			const Vert *P = rev ? q : p, *Q = rev ? p : q;
			double a = (double)P->y - Q->y, b = (double)Q->x - P->x;
			double c = -(a * P->x + b * P->y);
			if (rev) { a = -a; b = -b; c = -c; }
			e[k] = {a, b, c, a > 0 || (a == 0 && b < 0)};
		}
	}

	// Attribute planes: slopes worked out in double, values taken at the first pixel centre this call draws (not at
	// vertex 0, which can be far off screen: a vertex just in front of the near plane projects to millions of pixels
	// away, and evaluating from there in float loses every digit of the value on screen)
	const double ox = rx0 + 0.5, oy = ry0 + 0.5;
	const double dx1 = (double)v[1]->x - x0, dy1 = (double)v[1]->y - y0, dx2 = (double)v[2]->x - x0, dy2 = (double)v[2]->y - y0;
	const double idet = 1.0 / det;
	auto plane = [&](float f0, float f1, float f2) {
		double d1 = (double)f1 - f0, d2 = (double)f2 - f0;
		double pdx = (d1 * dy2 - d2 * dy1) * idet, pdy = (d2 * dx1 - d1 * dx2) * idet;
		Plane p;
		p.dx = (float)pdx;
		p.dy = (float)pdy;
		p.c = (float)(f0 + pdx * (ox - x0) + pdy * (oy - y0));
		return p;
	};
	Plane pz = plane(v[0]->z, v[1]->z, v[2]->z);
	Plane pu{}, pv{};
	if (st.texture)
	{
		pu = plane(v[0]->u * v[0]->z, v[1]->u * v[1]->z, v[2]->u * v[2]->z);
		pv = plane(v[0]->v * v[0]->z, v[1]->v * v[1]->z, v[2]->v * v[2]->z);
	}
	Plane pc[8];
	float flat[8];
	bool need_offs = (st.texture && st.offset) || st.fog_ctrl == 1;
	int ncol = need_offs ? 8 : 4;
	if (st.gouraud)
	{
		for (int k = 0; k < 4; k++)
			pc[k] = plane(v[0]->col[k] * v[0]->z, v[1]->col[k] * v[1]->z, v[2]->col[k] * v[2]->z);
		if (need_offs)
			for (int k = 0; k < 4; k++)
				pc[4 + k] = plane(v[0]->spc[k] * v[0]->z, v[1]->spc[k] * v[1]->z, v[2]->spc[k] * v[2]->z);
	}
	else
	{
		for (int k = 0; k < 4; k++) { flat[k] = v[2]->col[k]; flat[4 + k] = v[2]->spc[k]; }
	}
	int level_count = st.tex ? st.tex->levels : 1;
	// Point sampling reads the full-size image, as the reference does (its GL renderer gives a point-sampled texture
	// no mipmaps): the fine weave on Akira's gi and other cloth is a point-sampled overlay that mips would smooth away
	if (!st.bilinear)
		level_count = 1;
	float tw = st.tex ? (float)st.tex->w : 1, th = st.tex ? (float)st.tex->h : 1;

	const Fog &fog = cx.fog;
	for (int y = ry0; y <= ry1; y++)
	{
		double yc = y + 0.5;
		double xl = rx0, xr = rx1;
		bool empty = false;
		for (int k = 0; k < 3 && !empty; k++)
		{
			double a = e[k].a, r = e[k].b * yc + e[k].c;   // a * xc + r >= 0
			if (a == 0)
			{
				if (r < 0 || (r == 0 && !e[k].incl)) empty = true;
				continue;
			}
			double tcut = -r / a - 0.5;   // pixel x where xc reaches the edge
			if (a > 0)
				xl = std::max(xl, e[k].incl ? std::ceil(tcut) : std::floor(tcut) + 1);
			else
				xr = std::min(xr, e[k].incl ? std::floor(tcut) : std::ceil(tcut) - 1);
		}
		if (empty || xl > xr)
			continue;
		int xa = (int)xl, xb = (int)xr;
		u32 *crow = cx.color + (size_t)y * cx.width;
		float *drow = cx.depth + (size_t)y * cx.width;
		u8 *srow = cx.stencil + (size_t)y * cx.width;
		float fy = (float)(y - ry0);
		for (int x = xa; x <= xb; x++)
		{
			if (st.clip_mode == 3 && x >= st.cx0 && x < st.cx1 && y >= st.cy0 && y < st.cy1)
				continue;
			float fx = (float)(x - rx0);
			float z = pz.c + pz.dx * fx + pz.dy * fy;
			float &dz = drow[x];
			int dmode = pass == 0 ? st.depth_mode : 6;
			if (!depth_pass(dmode, z, dz))
				continue;
			float w = 1.f / z;
			float col[4], offs[4] = {0, 0, 0, 0};
			if (st.gouraud)
			{
				for (int k = 0; k < 4; k++)
					col[k] = (pc[k].c + pc[k].dx * fx + pc[k].dy * fy) * w;
				if (need_offs)
					for (int k = 0; k < 4; k++)
						offs[k] = (pc[4 + k].c + pc[4 + k].dx * fx + pc[4 + k].dy * fy) * w;
			}
			else
			{
				for (int k = 0; k < 4; k++) col[k] = flat[k];
				if (need_offs)
					for (int k = 0; k < 4; k++) offs[k] = flat[4 + k];
			}
			(void)ncol;
			if (!st.use_alpha)
				col[3] = 1;
			if (st.fog_ctrl == 3)
			{
				col[0] = fog.ram[0]; col[1] = fog.ram[1]; col[2] = fog.ram[2];
				col[3] = fog.lookup(z);
			}
			if (st.texture && st.tex)
			{
				float uz = pu.c + pu.dx * fx + pu.dy * fy, vz = pv.c + pv.dx * fx + pv.dy * fy;
				float u = uz * w, vv = vz * w;
				int level = 0;
				if (level_count > 1)
				{
					float dudx = (pu.dx - u * pz.dx) * w * tw, dvdx = (pv.dx - vv * pz.dx) * w * th;
					float dudy = (pu.dy - u * pz.dy) * w * tw, dvdy = (pv.dy - vv * pz.dy) * w * th;
					float r2 = std::max(dudx * dudx + dvdx * dvdx, dudy * dudy + dvdy * dvdy);
					float lod = r2 > 0 ? 0.5f * fast_log2(r2) + st.lod_bias : 0;
					if (lod > 0.5f)
						level = std::min(level_count - 1, (int)(lod + 0.5f));
				}
				float tc[4];
				sample(st, level, u, vv, tc);
				if (st.ignore_tex_a)
					tc[3] = 1;
				switch (st.shad_instr)
				{
				case 0:
					col[0] = tc[0]; col[1] = tc[1]; col[2] = tc[2]; col[3] = tc[3];
					break;
				case 1:
					col[0] *= tc[0]; col[1] *= tc[1]; col[2] *= tc[2]; col[3] = tc[3];
					break;
				case 2:
					for (int k = 0; k < 3; k++) col[k] = col[k] + (tc[k] - col[k]) * tc[3];
					break;
				default:
					col[0] *= tc[0]; col[1] *= tc[1]; col[2] *= tc[2]; col[3] *= tc[3];
					break;
				}
				if (st.offset)
				{
					col[0] += offs[0]; col[1] += offs[1]; col[2] += offs[2];
				}
			}
			if (st.color_clamp && fog.clamp_on)
				for (int k = 0; k < 4; k++) col[k] = std::min(fog.clamp_max[k], std::max(fog.clamp_min[k], col[k]));
			if (st.fog_ctrl == 0)
			{
				float f = fog.lookup(z);
				for (int k = 0; k < 3; k++) col[k] = col[k] + (fog.ram[k] - col[k]) * f;
			}
			else if (st.fog_ctrl == 1 && st.offset)
			{
				float f = offs[3];
				for (int k = 0; k < 3; k++) col[k] = col[k] + (fog.vert[k] - col[k]) * f;
			}
			if (pass == 1)
			{
				float a = std::floor(std::min(1.f, std::max(0.f, col[3])) * 255.f + 0.5f) / 255.f;
				if (cx.pt_ref > a)
					continue;
				col[3] = 1;
			}
			for (int k = 0; k < 4; k++) col[k] = std::min(1.f, std::max(0.f, col[k]));
			if (!st.blend_plain)
			{
				u32 dc = crow[x];
				float d[4] = {u8f(dc & 255), u8f((dc >> 8) & 255), u8f((dc >> 16) & 255), u8f(dc >> 24)};
				float o[4];
				for (int k = 0; k < 4; k++)
					o[k] = col[k] * factor(st.src_instr, true, col, d, k) + d[k] * factor(st.dst_instr, false, col, d, k);
				crow[x] = pack(o);
			}
			else
				crow[x] = pack(col);
			if (pass != 2)
			{
				if (pass == 1 || st.zwrite)
					dz = z;
				srow[x] = (u8)((srow[x] & 0x7F) | (st.shadow ? 0x80 : 0));
			}
		}
	}
}

// One modifier volume triangle over rows [by0, by1): toggles (xor) or sets (or) the volume bit where the triangle
// is in front of the stored depth
void mv_tri(Ctx &cx, const MvTri &t, bool or_mode, int cull, int by0, int by1, bool sum_pass, int sum_mode)
{
	double x0 = t.x[0], y0 = t.y[0];
	double det = ((double)t.x[1] - x0) * ((double)t.y[2] - y0) - ((double)t.x[2] - x0) * ((double)t.y[1] - y0);
	if (!(det == det) || det == 0)
		return;
	if (!sum_pass && cull >= 2)
	{
		bool neg = det < 0;
		if ((cull == 2) == (neg != (bool)cx.cull_flip))
			return;
	}
	float ymn = std::min(t.y[0], std::min(t.y[1], t.y[2])), ymx = std::max(t.y[0], std::max(t.y[1], t.y[2]));
	float xmn = std::min(t.x[0], std::min(t.x[1], t.x[2])), xmx = std::max(t.x[0], std::max(t.x[1], t.x[2]));
	int ry0 = std::max(by0, (int)std::ceil(ymn - 0.5f)), ry1 = std::min(by1 - 1, (int)std::floor(ymx - 0.5f));
	int rx0 = std::max(0, (int)std::ceil(xmn - 0.5f)), rx1 = std::min(cx.width - 1, (int)std::floor(xmx - 0.5f));
	if (ry0 > ry1 || rx0 > rx1)
		return;
	struct Edge { double a, b, c; bool incl; } e[3];
	int o[3] = {0, 1, 2};
	if (det < 0) std::swap(o[1], o[2]);
	for (int k = 0; k < 3; k++)
	{
		int p = o[k], q = o[(k + 1) % 3];
		bool rev = (t.y[p] > t.y[q]) || (t.y[p] == t.y[q] && t.x[p] > t.x[q]);
		int P = rev ? q : p, Q = rev ? p : q;
		double a = (double)t.y[P] - t.y[Q], b = (double)t.x[Q] - t.x[P];
		double c = -(a * t.x[P] + b * t.y[P]);
		if (rev) { a = -a; b = -b; c = -c; }
		e[k] = {a, b, c, a > 0 || (a == 0 && b < 0)};
	}
	// the depth plane as draw_tri's: double slopes, the value at the first pixel centre drawn
	const double dx1 = (double)t.x[1] - x0, dy1 = (double)t.y[1] - y0, dx2 = (double)t.x[2] - x0, dy2 = (double)t.y[2] - y0;
	const double idet = 1.0 / det;
	const double d1 = (double)t.z[1] - t.z[0], d2 = (double)t.z[2] - t.z[0];
	const double zdxd = (d1 * dy2 - d2 * dy1) * idet, zdyd = (d2 * dx1 - d1 * dx2) * idet;
	const float zdx = (float)zdxd, zdy = (float)zdyd;
	const float zc = (float)(t.z[0] + zdxd * (rx0 + 0.5 - x0) + zdyd * (ry0 + 0.5 - y0));
	for (int y = ry0; y <= ry1; y++)
	{
		double yc = y + 0.5;
		double xl = rx0, xr = rx1;
		bool empty = false;
		for (int k = 0; k < 3 && !empty; k++)
		{
			double a = e[k].a, r = e[k].b * yc + e[k].c;
			if (a == 0)
			{
				if (r < 0 || (r == 0 && !e[k].incl)) empty = true;
				continue;
			}
			double tcut = -r / a - 0.5;
			if (a > 0)
				xl = std::max(xl, e[k].incl ? std::ceil(tcut) : std::floor(tcut) + 1);
			else
				xr = std::min(xr, e[k].incl ? std::floor(tcut) : std::ceil(tcut) - 1);
		}
		if (empty || xl > xr)
			continue;
		u8 *srow = cx.stencil + (size_t)y * cx.width;
		float *drow = cx.depth + (size_t)y * cx.width;
		float fy = (float)(y - ry0);
		for (int x = (int)xl; x <= (int)xr; x++)
		{
			u8 &s = srow[x];
			if (sum_pass)
			{
				// inclusion: summary |= volume; exclusion: summary &= !volume; then clear the volume bit
				bool vol = s & 2, sum = s & 1;
				bool r = sum_mode == 1 ? (vol || sum) : (sum && !vol);
				s = (u8)((s & 0xFC) | (r ? 1 : 0));
				continue;
			}
			float z = zc + zdx * (float)(x - rx0) + zdy * fy;
			if (!(z > drow[x]))
				continue;
			if (or_mode)
				s |= 2;
			else
				s ^= 2;
		}
	}
}

void draw_band(Ctx &cx, int band)
{
	int by0 = band * BAND, by1 = std::min(cx.height, by0 + BAND);
	for (u32 i : cx.bins[0][band])
		draw_tri(cx, (*cx.lists[0])[i], 0, by0, by1);
	for (u32 i : cx.bins[1][band])
		draw_tri(cx, (*cx.lists[1])[i], 1, by0, by1);
	// Opaque modifier volumes: intensity shadows on the polygons that take them
	const Scene &sc = *cx.sc;
	if (cx.modvols && !sc.mvols[0].empty())
	{
		int mod_base = -1;
		for (const ModVol &mv : sc.mvols[0])
		{
			int mode = (mv.isp >> 29) & 7;
			int cull = (mv.isp >> 27) & 3;
			if (mv.count == 0)
				continue;
			if (mod_base < 0)
				mod_base = (int)mv.first;
			bool or_mode = !mv.last && mode > 0;
			for (u32 k = 0; k < mv.count; k++)
				mv_tri(cx, sc.mvtris[mv.first + k], or_mode, cull, by0, by1, false, 0);
			if (mode == 1 || mode == 2)
			{
				for (u32 k = (u32)mod_base; k < mv.first + mv.count; k++)
					mv_tri(cx, sc.mvtris[k], false, 0, by0, by1, true, mode);
				mod_base = -1;
			}
		}
		float f = cx.shad_scale;
		for (int y = by0; y < by1; y++)
		{
			u32 *crow = cx.color + (size_t)y * cx.width;
			u8 *srow = cx.stencil + (size_t)y * cx.width;
			for (int x = 0; x < cx.width; x++)
			{
				if ((srow[x] & 0x81) == 0x81)
				{
					u32 c = crow[x];
					u32 r = (u32)((c & 255) * f), g = (u32)(((c >> 8) & 255) * f), b = (u32)(((c >> 16) & 255) * f);
					crow[x] = r | g << 8 | b << 16 | (c & 0xFF000000);
				}
				srow[x] &= 0x80;
			}
		}
	}
	for (u32 i : cx.bins[2][band])
		draw_tri(cx, (*cx.lists[2])[i], 2, by0, by1);
}

void bin(Ctx &cx, int pass, const std::vector<Tri> &tris, int nbands)
{
	auto &b = cx.bins[pass];
	b.assign(nbands, {});
	const Scene &sc = *cx.sc;
	for (u32 i = 0; i < tris.size(); i++)
	{
		const Tri &t = tris[i];
		const Vert &a = sc.verts[t.v[0]], &bb = sc.verts[t.v[1]], &c = sc.verts[t.v[2]];
		float ymn = std::min(a.y, std::min(bb.y, c.y)), ymx = std::max(a.y, std::max(bb.y, c.y));
		float xmn = std::min(a.x, std::min(bb.x, c.x)), xmx = std::max(a.x, std::max(bb.x, c.x));
		if (!(ymx >= 0 && ymn < cx.height && xmx >= 0 && xmn < cx.width))
			continue;   // off screen or NaN
		if (!(a.z > 0 && bb.z > 0 && c.z > 0) || !(std::fabs(a.x) < 1e25f && std::fabs(bb.x) < 1e25f && std::fabs(c.x) < 1e25f))
			continue;
		int b0 = std::max(0, (int)std::floor(ymn) / BAND), b1 = std::min(nbands - 1, (int)std::ceil(ymx) / BAND);
		for (int k = b0; k <= b1; k++)
			b[k].push_back(i);
	}
}

} // namespace

void raster(const Scene &sc, const u32 *pvr, const u8 *vram, TexCache &tex, u32 *image, int width, int height,
            const RasterOptions &opt)
{
	static thread_local std::vector<float> depth;
	static thread_local std::vector<u8> stencil;
	depth.assign((size_t)width * height, 0.f);
	stencil.assign((size_t)width * height, 0);
	Ctx cx;
	cx.sc = &sc;
	cx.pvr = pvr;
	cx.color = image;
	cx.depth = depth.data();
	cx.stencil = stencil.data();
	cx.width = width;
	cx.height = height;
	cx.modvols = opt.modvols;
	cx.cull_flip = false;
	auto P = [&](u32 off) { return pvr[off / 4]; };
	{
		u32 cv = P(R_FPU_CULL_VAL);
		float f;
		memcpy(&f, &cv, 4);
		cx.cull_small = f == f ? std::fabs((double)f) * opt.scale * opt.scale : 0;
	}

	// Fog, alpha reference, shadow scale
	{
		u32 d = P(R_FOG_DENSITY);
		cx.fog.density = (float)((d >> 8) & 255) / 128.f * std::ldexp(1.f, (int8_t)(d & 255));
		for (int i = 0; i < 128; i++)
		{
			u32 e = P(R_FOG_TABLE + i * 4);
			cx.fog.tab[i][0] = ((e >> 8) & 255) / 255.f;
			cx.fog.tab[i][1] = (e & 255) / 255.f;
		}
		u32 c = P(R_FOG_COL_RAM);
		cx.fog.ram[0] = ((c >> 16) & 255) / 255.f; cx.fog.ram[1] = ((c >> 8) & 255) / 255.f; cx.fog.ram[2] = (c & 255) / 255.f;
		c = P(R_FOG_COL_VERT);
		cx.fog.vert[0] = ((c >> 16) & 255) / 255.f; cx.fog.vert[1] = ((c >> 8) & 255) / 255.f; cx.fog.vert[2] = (c & 255) / 255.f;
		u32 mn = P(R_FOG_CLAMP_MIN), mx = P(R_FOG_CLAMP_MAX);
		cx.fog.clamp_on = mn != 0 || mx != 0xFFFFFFFF;
		auto unp = [](float *to, u32 v) {
			to[0] = ((v >> 16) & 255) / 255.f; to[1] = ((v >> 8) & 255) / 255.f; to[2] = (v & 255) / 255.f; to[3] = (v >> 24) / 255.f;
		};
		unp(cx.fog.clamp_min, mn);
		unp(cx.fog.clamp_max, mx);
		cx.pt_ref = (P(R_PT_ALPHA_REF) & 255) / 255.f;
		cx.shad_scale = (P(R_FPU_SHAD_SCALE) & 255) / 256.f;
		cx.shad_intensity = (P(R_FPU_SHAD_SCALE) >> 8) & 1;
	}

	// Polygon states and their textures
	tex.new_frame();
	cx.ps.resize(sc.polys.size());
	static const float lod_bias[16] = {0, -4, -2, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
	for (size_t i = 0; i < sc.polys.size(); i++)
	{
		const Poly &p = sc.polys[i];
		PState &s = cx.ps[i];
		u32 tsp = p.tsp, isp = p.isp;
		s.texture = p.texture;
		s.offset = p.offset;
		s.gouraud = p.gouraud;
		s.shad_instr = (tsp >> 6) & 3;
		s.bilinear = ((tsp >> 13) & 3) != 0;
		s.clamp_v = (tsp >> 15) & 1;
		s.clamp_u = (tsp >> 16) & 1;
		s.flip_v = (tsp >> 17) & 1;
		s.flip_u = (tsp >> 18) & 1;
		s.ignore_tex_a = (tsp >> 19) & 1;
		s.use_alpha = (tsp >> 20) & 1;
		s.color_clamp = (tsp >> 21) & 1;
		s.fog_ctrl = (tsp >> 22) & 3;
		s.dst_instr = (tsp >> 26) & 7;
		s.src_instr = (tsp >> 29) & 7;
		s.lod_bias = lod_bias[(tsp >> 8) & 15];
		s.depth_mode = (isp >> 29) & 7;
		s.cull = (isp >> 27) & 3;
		s.zwrite = !((isp >> 26) & 1);
		s.shadow = p.shadow;
		s.punch = p.list == L_PUNCH;
		s.translucent = p.list == L_TRANS;
		s.blend_plain = s.src_instr == 1 && s.dst_instr == 0;
		s.tex = s.texture ? tex.get(p.tcw, tsp, vram, pvr) : nullptr;
		u32 tc = p.tileclip;
		s.clip_mode = (int)(tc >> 28) < 2 ? 0 : (int)(tc >> 28) & 1 ? 3 : 2;
		s.cx0 = (int)(tc & 63) * 32;
		s.cx1 = (int)(((tc >> 6) & 63) + 1) * 32;
		s.cy0 = (int)((tc >> 12) & 31) * 32;
		s.cy1 = (int)(((tc >> 17) & 31) + 1) * 32;
		if (s.clip_mode && s.cx0 == 0 && s.cy0 == 0 && s.cx1 >= width / opt.scale - 2 * opt.x_offset
		    && s.cy1 >= height / opt.scale)
			s.clip_mode = 0;
		s.cx0 = (s.cx0 + opt.x_offset) * opt.scale;
		s.cx1 = (s.cx1 + opt.x_offset) * opt.scale;
		s.cy0 *= opt.scale;
		s.cy1 *= opt.scale;
	}

	// Translucent triangles back to front (smallest 1/w first), stable
	cx.sorted_tr = sc.tris[L_TRANS];
	std::stable_sort(cx.sorted_tr.begin(), cx.sorted_tr.end(), [](const Tri &a, const Tri &b) { return a.zkey < b.zkey; });
	cx.lists[0] = &sc.tris[L_OPAQUE];
	cx.lists[1] = &sc.tris[L_PUNCH];
	cx.lists[2] = &cx.sorted_tr;
	int nbands = (height + BAND - 1) / BAND;
	for (int p = 0; p < 3; p++)
		bin(cx, p, *cx.lists[p], nbands);

	int nthreads = std::max(1, opt.threads);
	if (nthreads == 1)
	{
		for (int b = 0; b < nbands; b++)
			draw_band(cx, b);
		return;
	}
	std::atomic<int> next{0};
	std::vector<std::thread> pool;
	for (int t = 0; t < nthreads; t++)
		pool.emplace_back([&] {
			for (int b; (b = next.fetch_add(1)) < nbands;)
				draw_band(cx, b);
		});
	for (auto &th : pool)
		th.join();
}

} // namespace naomi2::rend
