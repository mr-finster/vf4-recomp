// The rasterizer: draws a Scene's triangles the way the PowerVR2 (as the reference's GL renderer shows it) would:
// opaque list, punch-through list (alpha test), opaque modifier volumes (intensity shadows), then the translucent
// list sorted back to front. Depth is 1/w ("greater" is nearer). Perspective-correct texture coordinates and
// colours, bilinear sampling with mipmaps or point sampling, shading instructions, offset colour, table and vertex fog,
// blending. The screen is cut into bands of rows that threads draw independently.
#include "render_scene.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <chrono>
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
	bool fog_shadows = false;   // (fog_over_shadows: the fog's part kept, below)
	u32 *fogged = nullptr;      // each pixel's fog colour x fog, 8 bits a colour
	// triangles per band, per pass: 0 opaque (with background), 1 punch-through, 2 translucent (sorted)
	std::vector<std::vector<u32>> bins[3];
	std::vector<u32> mvbins_dummy;
	const std::vector<Tri> *lists[3];
	std::vector<Tri> sorted_tr, sort_tmp;
	size_t solid = 0;   // (so many of sorted_tr are solid, at its start: solid_first)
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

// Translucent pixels kept to be put in order of depth pixel by pixel, as the board's own sort does (VF4_PIXEL_SORT=1,
// a trial: the triangle sort draws a long hair's strands over one another in the wrong order where they cross)
struct Frag { u32 pix; float z; u32 seq; float col[4]; u8 src, dst; bool plain; };
static thread_local std::vector<Frag> *frag_out = nullptr;
static thread_local u32 frag_seq = 0;

// Draws one triangle into rows [by0, by1) of the frame. pass: 0 opaque, 1 punch-through, 2 translucent
// solid: one of pass 2 that hides what it covers, its depth written (solid_first)
void draw_tri(Ctx &cx, const Tri &t, int pass, int by0, int by1, bool solid = false)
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
	// VF4_PICK_AT=X,Y (tests): every triangle over that pixel of the picture, as it's drawn: its pass, its polygon's list
	// and words, its corners' depth and alpha (what a piece of a picture is made of). (It was VF4_PICK for a day:
	// vf4shot's own word for player 1's fighter, and a number alone there was read again at every triangle, by every
	// drawing thread at once. Read once now, as the thread-safe start of a static.)
	{
		static const struct PickAt
		{
			int x = -1, y = -1;
			PickAt() { if (const char *p = getenv("VF4_PICK_AT")) if (sscanf(p, "%d,%d", &x, &y) != 2) x = y = -1; }
		} pick_at;
		const int pkx = pick_at.x, pky = pick_at.y;
		if (pkx >= rx0 && pkx <= rx1 && pky >= ry0 && pky <= ry1)
		{
			const double px = pkx + 0.5, py = pky + 0.5;
			bool in = true;
			for (int k = 0; k < 3; k++)
			{
				const Vert *a = v[k], *b = v[(k + 1) % 3];
				const double c = ((double)b->x - a->x) * (py - a->y) - ((double)b->y - a->y) * (px - a->x);
				if (c * det < 0) in = false;
			}
			if (in)
			{
				const Poly &po = sc.polys[t.poly];
				fprintf(stderr, "pick: pass %d list %d isp %08X tsp %08X tcw %08X tex %d z %.5f %.5f %.5f alpha %.2f %.2f %.2f rgb %.2f %.2f %.2f uv %.3f,%.3f %.3f,%.3f %.3f,%.3f at %.1f,%.1f %.1f,%.1f %.1f,%.1f\n",
				        pass, po.list, po.isp, po.tsp, po.tcw, int(po.texture), v[0]->z, v[1]->z, v[2]->z, v[0]->col[3], v[1]->col[3], v[2]->col[3],
				        v[0]->col[0], v[0]->col[1], v[0]->col[2], v[0]->u, v[0]->v, v[1]->u, v[1]->v, v[2]->u, v[2]->v,
				        v[0]->x, v[0]->y, v[1]->x, v[1]->y, v[2]->x, v[2]->y);
			}
		}
	}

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
			u32 fogged = 0;
			if (st.color_clamp && fog.clamp_on)
				for (int k = 0; k < 4; k++) col[k] = std::min(fog.clamp_max[k], std::max(fog.clamp_min[k], col[k]));
			if (st.fog_ctrl == 0)
			{
				float f = fog.lookup(z);
				for (int k = 0; k < 3; k++) col[k] = col[k] + (fog.ram[k] - col[k]) * f;
				if (cx.fog_shadows && pass != 2)
					for (int k = 0; k < 3; k++) fogged |= (u32)(fog.ram[k] * f * 255.f + 0.5f) << (8 * k);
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
			if (pass == 2 && frag_out)
			{
				Frag f;
				f.pix = (u32)((size_t)y * cx.width + x); f.z = z; f.seq = frag_seq;
				for (int k = 0; k < 4; k++) f.col[k] = col[k];
				f.src = (u8)st.src_instr; f.dst = (u8)st.dst_instr; f.plain = st.blend_plain;
				frag_out->push_back(f);
				continue;
			}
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
				if (cx.fog_shadows) cx.fogged[(size_t)y * cx.width + x] = fogged;
			}
			else if (solid)
				dz = z;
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
					if (cx.fog_shadows)   // (the fog over it, not darkened)
					{
						const u32 g8 = cx.fogged[(size_t)y * cx.width + x];
						r = std::min(255u, r + (u32)((g8 & 255) * (1 - f) + 0.5f));
						g = std::min(255u, g + (u32)((g8 >> 8 & 255) * (1 - f) + 0.5f));
						b = std::min(255u, b + (u32)((g8 >> 16 & 255) * (1 - f) + 0.5f));
					}
					crow[x] = r | g << 8 | b << 16 | (c & 0xFF000000);
				}
				srow[x] &= 0x80;
			}
		}
	}
	static const bool pixel_sort = getenv("VF4_PIXEL_SORT") != nullptr;
	if (pixel_sort)
	{
		// each pixel's translucent pieces from the farthest to the nearest, the list's own order where depths are equal
		static thread_local std::vector<Frag> frags;
		frags.clear();
		frag_out = &frags;
		for (u32 i : cx.bins[2][band])
		{
			frag_seq = i;
			draw_tri(cx, (*cx.lists[2])[i], 2, by0, by1);
		}
		frag_out = nullptr;
		std::sort(frags.begin(), frags.end(), [](const Frag &a, const Frag &b) {
			if (a.pix != b.pix) return a.pix < b.pix;
			if (a.z != b.z) return a.z < b.z;
			return a.seq < b.seq;
		});
		if (getenv("VF4_PIXEL_SORT")[0] == '2')   // (how deep the layers go: the most on one pixel, and how many pixels hold over 4, 8)
		{
			static std::atomic<u32> most{0};
			u32 run = 0, over4 = 0, over8 = 0, last = ~0u, m = 0;
			for (const Frag &f : frags)
			{
				run = f.pix == last ? run + 1 : 1;
				last = f.pix;
				if (run == 5) over4++;
				if (run == 9) over8++;
				m = std::max(m, run);
			}
			u32 was = most.load();
			if (m > was && most.compare_exchange_strong(was, m))
				fprintf(stderr, "pixel sort: %u layers on one pixel (band %d: %zu pieces, %u pixels over 4, %u over 8)\n", m, band, frags.size(), over4, over8);
		}
		for (const Frag &f : frags)
		{
			u32 &px = cx.color[f.pix];
			if (f.plain) { px = pack(f.col); continue; }
			u32 dc = px;
			float d[4] = {u8f(dc & 255), u8f((dc >> 8) & 255), u8f((dc >> 16) & 255), u8f(dc >> 24)};
			float o[4];
			for (int k = 0; k < 4; k++)
				o[k] = f.col[k] * factor(f.src, true, f.col, d, k) + d[k] * factor(f.dst, false, f.col, d, k);
			px = pack(o);
		}
		return;
	}
	for (u32 i : cx.bins[2][band])
		draw_tri(cx, (*cx.lists[2])[i], 2, by0, by1, i < cx.solid);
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

std::atomic<bool> trans_order_on{true}, trans_order_light{false};
std::atomic<int64_t> trans_order_ns{0};
static void order_translucent_do(const Scene &sc, std::vector<Tri> &tris, int width, int height, int cell, double cull_small, int mode, int threads, size_t from);
// A vertex's alpha as it's drawn: its own, and where the GPU lights it (Scene::gpu_lit) with what its lights add or take,
// as shaders/raster.vert's light() has it: the game fades a stage's near fence with such a light, so the vertex alone
// says 1 for one all but gone
static float drawn_alpha(const Scene &sc, u32 v)
{
	const float a = sc.verts[v].col[3];
	if (!sc.gpu_lit || v >= sc.lit.size()) return a;
	const LitV &l = sc.lit[v];
	if (l.set == LIT_NONE) return a;
	const size_t at = (size_t)(l.set & ~LIT_TEX) * LIGHT_SET_FLOATS;
	if (at + LIGHT_SET_FLOATS > sc.light_sets.size()) return 0;
	const float *const h = &sc.light_sets[at];
	float add = 0;
	for (int i = 0; i < (int)h[0]; i++)
	{
		const float *const q = h + 16 + 20 * i;
		const int routing = (int)q[3], fl = (int)q[15], dmode = (int)q[7];
		if (!(fl & 2) || !(routing & 4)) continue;   // (none of the alpha's)
		float c = q[0], d[3] = {q[4], q[5], q[6]};
		if (!(fl & 1))
		{
			const float t[3] = {q[8] - l.pos[0], q[9] - l.pos[1], q[10] - l.pos[2]};
			const float far = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
			for (int k = 0; k < 3; k++) d[k] = far > 0 ? t[k] / far : t[k];
			if (q[16] != 1 || q[17] != 0) c *= std::clamp(q[17] * ((fl & 8) ? far : 1 / far) + q[16], 0.f, 1.f);
			if (q[18] != 1 || q[19] != 0) c *= std::clamp((1 - (d[0] * q[12] + d[1] * q[13] + d[2] * q[14])) * q[19] + q[18], 0.f, 1.f);
		}
		float f = (routing & 8) ? -2.f : 2.f;
		const float dn = l.n[0] * d[0] + l.n[1] * d[1] + l.n[2] * d[2];
		if (dmode == 0) f *= std::max(dn, 0.f);
		else if (dmode == 1) f *= std::fabs(dn);
		add += c * f;
	}
	return a + add;
}
// A polygon of the see-through list that hides what it covers but for its corners' alpha
static bool hides(const Poly &p)
{
	const u32 tsp = p.tsp, src = tsp >> 29, dst = tsp >> 26 & 7, format = p.tcw >> 27 & 7;
	return p.elan3d && ((src == 4 && dst == 5) || (src == 1 && dst == 0)) && !(tsp >> 24 & 3)   // (alpha over what's there, or plain; no second buffer)
		&& (tsp >> 22 & 3) != 3 && !(tsp >> 21 & 1)                                            // (not the fog's alpha, nor a clamped one)
		&& (!p.texture || (tsp >> 19 & 1) || format == 1 || format == 3);                      // (its texture's alpha not used, or none: 565, YUV)
}
// One laid over what's behind it by its alpha, wherever that comes from: hair too
static bool lays_over(const Poly &p)
{
	const u32 tsp = p.tsp;
	return p.elan3d && p.gouraud && tsp >> 29 == 4 && (tsp >> 26 & 7) == 5 && !(tsp >> 24 & 3);
}
static thread_local bool cuts_made = false;   // (this thread's picture has pieces cut: CutCrossings to its end)
CutCrossings::CutCrossings(Scene &sc, int width, int height, int scale, int threads, bool close) : sc(sc)
{
	static const int mode = getenv("VF4_CUT_CROSSINGS") ? atoi(getenv("VF4_CUT_CROSSINGS")) : 1;
	static const bool exact = getenv("VF4_PIXEL_SORT") != nullptr;
	if (!mode || exact || !trans_order_on.load(std::memory_order_relaxed)) return;   // (left out with the ordering, where the computer can't keep up)
	const auto t0 = std::chrono::steady_clock::now();
	struct Took   // (its time with the ordering's, by which that's decided)
	{
		std::chrono::steady_clock::time_point t;
		~Took() { trans_order_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t).count(), std::memory_order_relaxed); }
	} took{t0};
	std::vector<Tri> &tris = sc.tris[L_TRANS];
	// The faded pieces on the screen: where, and how their depth (1/w, straight across the screen) goes
	struct Piece { Tri t; u32 from; double x0, y0, x1, y1, area, za, zx, zy; };   // (depth: za + zx x + zy y)
	std::vector<Piece> ps;
	const double least = (trans_order_light.load(std::memory_order_relaxed) ? 4 : 0.5) * scale * scale;   // (smaller than half of one of the game's pixels: not looked at)
	auto set_up = [&](Piece &p) {
		const Vert &a = sc.verts[p.t.v[0]], &b = sc.verts[p.t.v[1]], &c = sc.verts[p.t.v[2]];
		const double det = ((double)b.x - a.x) * ((double)c.y - a.y) - ((double)c.x - a.x) * ((double)b.y - a.y);
		p.area = std::fabs(det) / 2;
		if (!(p.area >= least)) return false;
		p.x0 = std::min({a.x, b.x, c.x}), p.x1 = std::max({a.x, b.x, c.x}), p.y0 = std::min({a.y, b.y, c.y}), p.y1 = std::max({a.y, b.y, c.y});
		if (!(p.x1 > 0 && p.x0 < width && p.y1 > 0 && p.y0 < height)) return false;
		p.zx = (((double)b.z - a.z) * ((double)c.y - a.y) - ((double)c.z - a.z) * ((double)b.y - a.y)) / det;
		p.zy = (((double)c.z - a.z) * ((double)b.x - a.x) - ((double)b.z - a.z) * ((double)c.x - a.x)) / det;
		p.za = a.z - p.zx * a.x - p.zy * a.y;
		const int cull = (sc.polys[p.t.poly].isp >> 27) & 3;
		return !(cull >= 2 && (cull == 2) == (det < 0));
	};
	u32 last = ~0u;
	bool kind = false, whole_ones = false;
	for (u32 i = 0; i < tris.size(); i++)
	{
		const Tri &t = tris[i];
		if (t.poly != last) last = t.poly, kind = lays_over(sc.polys[t.poly]), whole_ones = hides(sc.polys[t.poly]);
		if (!kind) continue;
		const Vert &a = sc.verts[t.v[0]], &b = sc.verts[t.v[1]], &c = sc.verts[t.v[2]];
		if (!(a.z > 0 && b.z > 0 && c.z > 0) || !(std::fabs(a.x) < 1e6f && std::fabs(b.x) < 1e6f && std::fabs(c.x) < 1e6f && std::fabs(a.y) < 1e6f && std::fabs(b.y) < 1e6f && std::fabs(c.y) < 1e6f)) continue;
		// (hair and such only close up, from nearer than a fight's camera: at a fight's distance there's nothing of it to see,
		// and its couple of thousand slivers took 1.2 ms a picture)
		if (!whole_ones && std::max({a.z, b.z, c.z}) < (close ? 0.08f : 0.35f)) continue;
		Piece p;
		p.t = t, p.from = i;
		if (!set_up(p) || (!whole_ones && p.area < 16 * least)) continue;   // (nor its slivers close up)
		if (whole_ones)   // (solid: solid_first's; or nothing to see)
		{
			const float al[3] = {drawn_alpha(sc, t.v[0]), drawn_alpha(sc, t.v[1]), drawn_alpha(sc, t.v[2])};
			if (std::min({al[0], al[1], al[2]}) >= 0.999f || std::max({al[0], al[1], al[2]}) <= 0.004f) continue;
		}
		ps.push_back(p);
	}
	if (ps.size() < 2 || ps.size() > 3000) return;
	const double found = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	// Where two overlap on the screen, which is in front, and whether it's the one here and the other there
	struct P2 { double x, y; };
	// (first, whether each one's corners lie to both sides of the other's plane: nearly none do)
	auto apart = [&](const Piece &a, const Piece &b) {
		int up = 0, down = 0;
		for (int k = 0; k < 3; k++)
		{
			const Vert &v = sc.verts[a.t.v[k]];
			const double g = v.z - (b.za + b.zx * v.x + b.zy * v.y), e = 1e-5 * v.z;
			up += g > e, down += g < -e;
		}
		return !up || !down;
	};
	auto crossing = [&](const Piece &a, const Piece &b) {
		if (apart(a, b) || apart(b, a)) return false;
		P2 poly[2][16];
		int n = 3, now = 0;
		for (int k = 0; k < 3; k++) poly[0][k] = {sc.verts[a.t.v[k]].x, sc.verts[a.t.v[k]].y};
		const double bx[3] = {sc.verts[b.t.v[0]].x, sc.verts[b.t.v[1]].x, sc.verts[b.t.v[2]].x}, by[3] = {sc.verts[b.t.v[0]].y, sc.verts[b.t.v[1]].y, sc.verts[b.t.v[2]].y};
		const double way = (bx[1] - bx[0]) * (by[2] - by[0]) - (bx[2] - bx[0]) * (by[1] - by[0]) > 0 ? 1 : -1;
		auto clip = [&](auto side) {   // (the part where side >= 0)
			const P2 *in = poly[now];
			P2 *out = poly[now ^ 1];
			int m = 0;
			for (int k = 0; k < n; k++)
			{
				const P2 &p = in[k], &q = in[(k + 1) % n];
				const double sp = side(p), sq = side(q);
				if (sp >= 0) out[m++] = p;
				if ((sp >= 0) != (sq >= 0)) { const double t = sp / (sp - sq); out[m++] = {p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t}; }
			}
			n = m, now ^= 1;
		};
		auto area = [&] {
			double s = 0;
			for (int k = 1; k + 1 < n; k++) s += (poly[now][k].x - poly[now][0].x) * (poly[now][k + 1].y - poly[now][0].y) - (poly[now][k + 1].x - poly[now][0].x) * (poly[now][k].y - poly[now][0].y);
			return std::fabs(s) / 2;
		};
		for (int e = 0; e < 3 && n >= 3; e++)
		{
			const double ex = bx[e], ey = by[e], dx = bx[(e + 1) % 3] - ex, dy = by[(e + 1) % 3] - ey;
			clip([&](const P2 &p) { return way * (dx * (p.y - ey) - dy * (p.x - ex)); });
		}
		if (n < 3) return false;
		const double all = area();
		if (all < 2 * least) return false;
		const double g0 = a.za - b.za, gx = a.zx - b.zx, gy = a.zy - b.zy;
		clip([&](const P2 &p) { return g0 + gx * p.x + gy * p.y; });
		const double front = n >= 3 ? area() : 0;
		return front >= least && all - front >= least;
	};
	struct Lit { float col[4], spc[4]; };
	std::unordered_map<u32, Lit> lit_was;   // (a corner's colors, worked out once: a strip's are in several)
	auto lit_of = [&](u32 v) {
		const auto [it, fresh] = lit_was.try_emplace(v);
		if (fresh) lit_colours(sc, v, it->second.col, it->second.spc);
		return it->second;
	};
	// A new corner on an edge, as the picture has it there (all but the depth follow the depth)
	auto corner = [&](u32 v0, u32 v1, double g_0, double g_1) {
		if (const Vert &a = sc.verts[v0], &b = sc.verts[v1]; a.x > b.x || (a.x == b.x && a.y > b.y)) std::swap(v0, v1), std::swap(g_0, g_1);   // (the same whichever way round: a neighbor's too)
		const float t = (float)(g_0 / (g_0 - g_1));
		const Lit l0 = lit_of(v0), l1 = lit_of(v1);
		const float *const c0 = l0.col, *const s0 = l0.spc, *const c1 = l1.col, *const s1 = l1.spc;
		const Vert &a = sc.verts[v0], &b = sc.verts[v1];
		Vert o;
		o.x = a.x + (b.x - a.x) * t, o.y = a.y + (b.y - a.y) * t, o.z = a.z + (b.z - a.z) * t;
		const float k1 = b.z * t / o.z, k0 = 1 - k1;
		o.u = a.u * k0 + b.u * k1, o.v = a.v * k0 + b.v * k1;
		for (int k = 0; k < 4; k++) o.col[k] = c0[k] * k0 + c1[k] * k1, o.spc[k] = s0[k] * k0 + s1[k] * k1;
		sc.verts.push_back(o);
		return (u32)sc.verts.size() - 1;
	};
	verts = sc.verts.size(), lit = sc.lit.size();
	const size_t whole = ps.size(), most = whole + 4000;
	std::vector<u32> order(whole);   // (by their left edges, so only those that may meet are looked at)
	for (u32 i = 0; i < whole; i++) order[i] = i;
	std::sort(order.begin(), order.end(), [&](u32 a, u32 b) { return ps[a].x0 < ps[b].x0; });
	std::vector<std::vector<u32>> parts(whole);   // (each one's parts now: places in ps; none: it's whole)
	std::vector<bool> split(whole);
	struct Box { float x0, y0, x1, y1, z0, z1; };   // (theirs, in that order, side by side: looked at a few hundred thousand times a picture)
	std::vector<Box> boxes(whole);
	std::vector<float> areas(whole);
	for (u32 i = 0; i < whole; i++) { const Piece &p = ps[order[i]]; areas[i] = (float)p.area, boxes[i] = {(float)p.x0, (float)p.y0, (float)p.x1, (float)p.y1, std::min({sc.verts[p.t.v[0]].z, sc.verts[p.t.v[1]].z, sc.verts[p.t.v[2]].z}), std::max({sc.verts[p.t.v[0]].z, sc.verts[p.t.v[1]].z, sc.verts[p.t.v[2]].z})}; }
	// Which pass through each other as they are, on the drawing's helpers; then the cutting, on this thread. (The parts of a
	// cut one against the rest: only those it crossed whole)
	size_t cuts = 0;
	std::vector<std::pair<u32, u32>> meet;   // (places in that order)
	{
		const size_t slices = threads > 1 && whole >= 200 ? (size_t)threads * 3 : 1;
		std::vector<std::vector<std::pair<u32, u32>>> found_by(slices);
		auto look = [&](size_t a, size_t b) {
			for (size_t slice = a; slice < b; slice++)
				for (size_t i = slice; i < whole; i += slices)   // (every so many: the work alike in each)
				{
					const Box ba = boxes[i];
					for (size_t j = i + 1; j < whole; j++)
					{
						const Box &bb = boxes[j];
						if (bb.x0 >= ba.x1) break;
						if (bb.y0 >= ba.y1 || bb.y1 <= ba.y0 || bb.z0 >= ba.z1 || bb.z1 <= ba.z0) continue;
						if (crossing(ps[order[i]], ps[order[j]])) found_by[slice].push_back({(u32)i, (u32)j});
					}
				}
		};
		if (slices == 1) look(0, 1);
		else helpers_run(threads, slices, look, (int)slices);
		for (const auto &f : found_by) meet.insert(meet.end(), f.begin(), f.end());
		if (slices > 1) std::sort(meet.begin(), meet.end());   // (the same cuts however many helpers)
	}
	for (const auto &[i, j] : meet)
		{
			if (ps.size() >= most) break;
			const u32 ia = order[i], ib = order[j];
			// (the smaller of the two is cut, all its parts, where the other's plane is)
			const bool first = areas[i] <= areas[j];
			const u32 small = first ? ia : ib, big = first ? ib : ia;
			if (parts[small].empty()) parts[small] = {small};
			if (parts[big].empty()) parts[big] = {big};
			for (size_t k = 0, n = parts[small].size(); k < n; k++)
				for (size_t l = 0; l < parts[big].size(); l++)
				{
					const Piece p = ps[parts[small][k]], q = ps[parts[big][l]];
					if (q.x0 >= p.x1 || q.x1 <= p.x0 || q.y0 >= p.y1 || q.y1 <= p.y0 || !crossing(p, q)) continue;
					double g[3];
					for (int c = 0; c < 3; c++)
					{
						const Vert &v = sc.verts[p.t.v[c]];
						const double b = q.za + q.zx * v.x + q.zy * v.y;
						g[c] = v.z - b;
						if (std::fabs(g[c]) < 1e-5 * v.z) g[c] = 0;
					}
					std::vector<u32> side[2];
					for (int c = 0; c < 3; c++)
					{
						const int d = (c + 1) % 3;
						if (g[c] >= 0) side[0].push_back(p.t.v[c]);
						if (g[c] <= 0) side[1].push_back(p.t.v[c]);
						if ((g[c] > 0 && g[d] < 0) || (g[c] < 0 && g[d] > 0))
						{
							const u32 v = corner(p.t.v[c], p.t.v[d], g[c], g[d]);
							side[0].push_back(v), side[1].push_back(v);
						}
					}
					if (side[0].size() < 3 || side[1].size() < 3) continue;
					cuts++, split[small] = true;
					bool put = false;
					for (const auto &s : side)
						for (size_t c = 1; c + 1 < s.size(); c++)
						{
							Piece part = p;
							part.t.v[0] = s[0], part.t.v[1] = s[c], part.t.v[2] = s[c + 1];
							part.t.zkey = tri_zkey(sc.verts[s[0]].z, sc.verts[s[c]].z, sc.verts[s[c + 1]].z);
							if (!set_up(part)) part.x0 = part.x1 = part.y0 = part.y1 = 1e30;   // (too small to look at again, still drawn)
							if (!put) ps[parts[small][k]] = part, put = true;
							else parts[small].push_back((u32)ps.size()), ps.push_back(part);
						}
					n = parts[small].size();
					l = (size_t)-1;   // (what's left of it against all of the other's again)
					if (ps.size() >= most) break;
				}
		}
	if (!cuts) { sc.verts.resize(verts); return; }
	cut = cuts_made = true;
	was = tris;
	std::vector<u32> of(tris.size(), ~0u);
	for (u32 i = 0; i < whole; i++) if (split[i]) of[ps[i].from] = i;
	tris.clear();
	for (u32 i = 0; i < was.size(); i++)
		if (of[i] == ~0u) tris.push_back(was[i]);
		else for (u32 k : parts[of[i]]) tris.push_back(ps[k].t);
	if (sc.gpu_lit) sc.lit.resize(std::max(sc.lit.size(), verts), LitV{{0, 0, 0}, {0, 0, 0}, LIT_NONE, 0}), sc.lit.resize(sc.verts.size(), LitV{{0, 0, 0}, {0, 0, 0}, LIT_NONE, 0});
	if (mode >= 2) fprintf(stderr, "crossings: %zu faded pieces, %zu cuts, %zu triangles more, %.2f ms to find them, %.2f ms\n", whole, cuts, tris.size() - was.size(), found, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}
CutCrossings::~CutCrossings()
{
	if (!cut) return;
	cuts_made = false;
	sc.tris[L_TRANS] = std::move(was);
	sc.verts.resize(verts);
	if (sc.gpu_lit) sc.lit.resize(lit);
}
size_t solid_first(const Scene &sc, std::vector<Tri> &tris, std::vector<Tri> &tmp)
{
	static const bool on = !getenv("VF4_SOLID_FIRST") || atoi(getenv("VF4_SOLID_FIRST"));
	if (!on) return 0;
	// (a polygon's words asked once for a run of its triangles)
	u32 last = ~0u;
	bool solid = false;
	size_t n = 0;
	tmp.clear();
	for (size_t i = 0; i < tris.size(); i++)
	{
		const Tri &t = tris[i];
		if (t.poly != last)
		{
			last = t.poly;
			solid = hides(sc.polys[t.poly]);
		}
		if (solid && drawn_alpha(sc, t.v[0]) >= 0.999f && drawn_alpha(sc, t.v[1]) >= 0.999f && drawn_alpha(sc, t.v[2]) >= 0.999f)
			tris[n++] = t;
		else
			tmp.push_back(t);
	}
	std::copy(tmp.begin(), tmp.end(), tris.begin() + (std::ptrdiff_t)n);
	return n;
}
void order_translucent(const Scene &sc, std::vector<Tri> &tris, int width, int height, int cell, double cull_small, int threads, size_t from)
{
	static const int mode = getenv("VF4_TRANS_ORDER") ? atoi(getenv("VF4_TRANS_ORDER")) : 1;
	if (!mode || !trans_order_on.load(std::memory_order_relaxed) || tris.size() < from + 2 || cell < 1) return;
	const auto t0 = std::chrono::steady_clock::now();
	order_translucent_do(sc, tris, width, height, cell, cull_small, mode, threads, from);
	const auto took = std::chrono::steady_clock::now() - t0;
	trans_order_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(took).count(), std::memory_order_relaxed);
	if (mode < 2) return;
	const double ms = std::chrono::duration<double, std::milli>(took).count();
	static double sum = 0, worst = 0;
	static int calls = 0;
	sum += ms; worst = std::max(worst, ms);
	if (++calls % 200 == 0) fprintf(stderr, "trans order: %d frames, %.2f ms each on average, %.2f the worst\n", calls, sum / calls, worst);
}

static void order_translucent_do(const Scene &sc, std::vector<Tri> &tris, int width, int height, int cell, double cull_small, int mode, int threads, size_t from)
{
	const auto t0 = std::chrono::steady_clock::now();
	struct F { float z; u32 k, next; };   // (next: the one behind it at its pixel, one more; 0 none)
	struct Pair { u64 key; u32 count; };
	// The pairs, each once, with how many pixels want it: a table (slots: a place in uniq, one more; 0 free. A power of
	// two, at most half full), the same pair at the next pixel most often
	struct Pairs
	{
		std::vector<u32> slots;
		std::vector<Pair> uniq;
		u32 last[2] = {};   // (the last two pairs' places, one more)
		void clear()
		{
			uniq.clear();
			if (slots.size() < 4096) slots.resize(4096);
			std::fill(slots.begin(), slots.end(), 0);
			last[0] = last[1] = 0;
		}
		size_t slot_of(u64 key) const
		{
			size_t at = size_t(key * 0x9E3779B97F4A7C15ull >> 32) & (slots.size() - 1);
			while (slots[at] && uniq[slots[at] - 1].key != key) at = (at + 1) & (slots.size() - 1);
			return at;
		}
		void want(u64 key, u32 count)
		{
			for (u32 l : last)
				if (l && uniq[l - 1].key == key) { uniq[l - 1].count += count; return; }
			size_t at = slot_of(key);
			if (!slots[at])
			{
				if ((uniq.size() + 1) * 2 > slots.size())
				{
					slots.assign(slots.size() * 2, 0);
					for (u32 i = 0; i < uniq.size(); i++) slots[slot_of(uniq[i].key)] = i + 1;
					at = slot_of(key);
				}
				uniq.push_back({key, 0});
				slots[at] = (u32)uniq.size();
			}
			uniq[slots[at] - 1].count += count;
			last[1] = last[0], last[0] = slots[at];
		}
	};
	// A triangle ready to be looked at: the game's pixels it's over, its edges and how its depth goes
	struct Set { int i0, i1, step; bool slim, large; double ea[3], eb[3], ec[3], zdx, zdy; float az, ax, ay; };
	struct Rows { int j0, j1; };   // (its rows: looked through by every band, so apart from the rest; none: j1 -1)
	// Rows of the picture looked at by one thread (the pixels are each their own: the same whoever does them)
	struct Band
	{
		std::vector<F> fr;
		std::vector<u32> over;   // (the pixels with two or more)
		Pairs pairs;
		size_t pieces = 0, wrong = 0;
	};
	// (kept from picture to picture, a thread its own; found once here: each use of a thread's own variable is a call on
	// Windows, and these are used a few hundred thousand times a picture)
	struct Work
	{
		std::vector<u32> ids, head, indeg, first, out, after, before, waiting, fill, weight, seen, lowest, group, held;
		std::vector<int> gain;
		std::vector<std::pair<int, u32>> best;
		std::vector<u64> edges;
		std::vector<Tri> moved;
		std::vector<Set> sets;
		std::vector<Rows> rows;
		std::vector<Band> bands;
		std::vector<u32> large, slim;
		Pairs all;
	};
	static thread_local Work work;
	Work &w = work;
	auto &[ids, head, indeg, first, out, after, before, waiting, fill, weight, seen, lowest, group, held, gain, best, edges, moved, sets, rows, bands, large, slim, all] = w;
	ids.clear();
	// (the larger a triangle, the sparser it's looked at: over 1000 of the game's pixels, a stage's water or glass, on
	// every fourth each way; over 60 on every second; hair's are smaller, on every one. All on every one took a frame's
	// ordering to 6 ms; large ones left out, Evolution's sea kept its layers in the key's order, wrong)
	static const double big_env = getenv("VF4_TRANS_ORDER_BIG") ? atof(getenv("VF4_TRANS_ORDER_BIG")) : 1000;
	static const double mid_env = getenv("VF4_TRANS_ORDER_MID") ? atof(getenv("VF4_TRANS_ORDER_MID")) : 60;
	const double big = big_env * 2.0 * cell * cell, mid = mid_env * 2.0 * cell * cell;
	// (a computer that can't keep up: every triangle on every second pixel each way at most, a quarter of the looking.
	// VF4_TRANS_ORDER_LEAST=2: so always, a test)
	static const int least_env = getenv("VF4_TRANS_ORDER_LEAST") ? std::clamp(atoi(getenv("VF4_TRANS_ORDER_LEAST")), 1, 4) : 1;
	const bool crossings_cut = cuts_made;
	const int least = std::max(least_env, trans_order_light.load(std::memory_order_relaxed) ? 2 : 1);
	for (u32 i = (u32)from; i < tris.size(); i++)
		if (sc.polys[tris[i].poly].elan3d) ids.push_back(i);
	const u32 n = (u32)ids.size();
	if (n < 2) return;
	const int gw = (width + cell - 1) / cell, gh = (height + cell - 1) / cell;
	// each triangle's depth at the game's pixel centres it covers (as the rasterizers reject and cull), put in its place
	// among its pixel's as it comes, nearest first: they come in the key's order, the farthest first, so it's nearly
	// always the first
	head.assign((size_t)gw * gh, 0);
	// (as std::ceil and std::floor of a number held to what an int takes: calls into the C library on x86, several a row)
	auto up = [](double v) { v = std::clamp(v, -1e6, 1e6); const int i = (int)v; return i + (i < v); };
	auto down = [](double v) { v = std::clamp(v, -1e6, 1e6); const int i = (int)v; return i - (i > v); };
	const double half = cell * 0.5;
	// (on the drawing's helpers, as what follows: a third of the drawing thread's time was this, 23 Dec.
	// VF4_TRANS_ORDER_ONE=1: all on this one)
	static const bool one = getenv("VF4_TRANS_ORDER_ONE") != nullptr;
	const bool many = !one && threads > 1 && n >= 256;
	if (sets.size() < n) sets.resize(n);
	rows.resize(n);
	constexpr int LARGE_STEP = 4;       // (the step a large one's looked at with)
	constexpr double SLIM_AREA = 12;    // (of the game's pixels: smaller, nobody sees)
	constexpr float SLIM_LONG = 16;     // (but as long as this it's a line, however thin: issue 38's last, 41 by half a pixel)
	static const bool no_slim = getenv("VF4_TRANS_ORDER_SLIM") && atoi(getenv("VF4_TRANS_ORDER_SLIM")) == 0;   // (tests: 0, as before)
	auto set_up = [&](size_t from, size_t to) {
	for (size_t k = from; k < to; k++)
	{
		rows[k] = {0, -1};
		sets[k].slim = sets[k].large = false;
		const Tri &t = tris[ids[k]];
		const Vert &a = sc.verts[t.v[0]], &b = sc.verts[t.v[1]], &c = sc.verts[t.v[2]];
		if (!(a.z > 0 && b.z > 0 && c.z > 0) || !(std::fabs(a.x) < 1e25f && std::fabs(b.x) < 1e25f && std::fabs(c.x) < 1e25f))
			continue;
		const double det = ((double)b.x - a.x) * ((double)c.y - a.y) - ((double)c.x - a.x) * ((double)b.y - a.y);
		if (!(det == det) || det == 0) continue;
		const int cull = (sc.polys[t.poly].isp >> 27) & 3;
		if (cull >= 1 && std::fabs(det) < cull_small) continue;
		if (cull >= 2 && (cull == 2) == (det < 0)) continue;
		const float xmn = std::min(a.x, std::min(b.x, c.x)), xmx = std::max(a.x, std::max(b.x, c.x));
		const float ymn = std::min(a.y, std::min(b.y, c.y)), ymx = std::max(a.y, std::max(b.y, c.y));
		if (!(ymx >= 0 && ymn < height && xmx >= 0 && xmn < width)) continue;
		// (held to the grid before they're whole numbers: a corner far off the screen is too big for one, and x86 and ARM
		// make different ones of it)
		const int i0 = std::clamp(up((xmn - half) / cell), 0, gw), i1 = std::clamp(down((xmx - half) / cell), -1, gw - 1);
		const int j0 = std::clamp(up((ymn - half) / cell), 0, gh), j1 = std::clamp(down((ymx - half) / cell), -1, gh - 1);
		const bool on_grid = i0 <= i1 && j0 <= j1, seen_size = !no_slim && (std::fabs(det) >= SLIM_AREA * 2 * cell * cell || std::max(xmx - xmn, ymx - ymn) >= SLIM_LONG * cell);
		if (!on_grid && !seen_size) continue;
		if (on_grid) rows[k] = {j0, j1};
		Set &q = sets[k];
		q.i0 = i0, q.i1 = i1;
		// (a faded fence's pieces closer, where any's been cut: they lie along each other a pixel apart then. CutCrossings)
		q.step = std::max(least, crossings_cut && hides(sc.polys[t.poly]) ? (std::fabs(det) > big ? 2 : 1) : std::fabs(det) > big ? 4 : std::fabs(det) > mid ? 2 : 1);
		// (each row's span from the three edges, then the depth stepped along it)
		const double idet = 1.0 / det;
		q.zdx = (((double)b.z - a.z) * ((double)c.y - a.y) - ((double)c.z - a.z) * ((double)b.y - a.y)) * idet;
		q.zdy = (((double)c.z - a.z) * ((double)b.x - a.x) - ((double)b.z - a.z) * ((double)c.x - a.x)) * idet;
		q.az = a.z, q.ax = a.x, q.ay = a.y;
		const Vert *vv[3] = {&a, &b, &c};
		for (int e = 0; e < 3; e++)
		{
			const Vert &p1 = *vv[e], &p2 = *vv[(e + 1) % 3];
			q.ea[e] = (double)p1.y - p2.y; q.eb[e] = (double)p2.x - p1.x; q.ec[e] = -(q.ea[e] * p1.x + q.eb[e] * p1.y);
			if (det < 0) { q.ea[e] = -q.ea[e]; q.eb[e] = -q.eb[e]; q.ec[e] = -q.ec[e]; }
		}
		// (one big enough to see that's on none of the pixels the large ones are looked at on, a rail seen nearly from its
		// end, or a large one with only its edge in the picture: no pair says which is in front. Looked at against them by
		// itself, below)
		q.large = q.step == LARGE_STEP;
		q.slim = false;
		if (seen_size)
		{
			bool met = false;
			for (int j = (j0 + LARGE_STEP - 1) / LARGE_STEP * LARGE_STEP; j <= j1 && !met; j += LARGE_STEP)
			{
				const double py = j * (double)cell + half;
				double xl = i0 * (double)cell + half, xr = i1 * (double)cell + half;
				bool empty = false;
				for (int e = 0; e < 3 && !empty; e++)
				{
					const double at = q.eb[e] * py + q.ec[e];
					if (q.ea[e] == 0) { if (at < 0) empty = true; continue; }
					const double cut = -at / q.ea[e];
					if (q.ea[e] > 0) xl = std::max(xl, cut); else xr = std::min(xr, cut);
				}
				if (empty || xl > xr) continue;
				met = (std::max(i0, up((xl - half) / cell)) + LARGE_STEP - 1) / LARGE_STEP * LARGE_STEP <= std::min(i1, down((xr - half) / cell));
			}
			q.slim = !met;
		}
	}
	};
	if (many) helpers_run(threads, n, set_up, threads * 2);
	else set_up(0, n);
	// The rows in bands, three a thread (what's see-through is most often in some of them only)
	const int nbands = many ? std::min(threads * 3, gh) : 1;
	if ((int)bands.size() < nbands) bands.resize(nbands);
	auto look = [&](Band &bd, int row0, int row1) {   // (rows row0 to row1, that one not)
		std::vector<F> &fr = bd.fr;
		std::vector<u32> &over = bd.over;
		u32 pieces = 0;
		over.clear();
		for (u32 k = 0; k < n; k++)
		{
			const auto [j0, j1] = rows[k];
			if (j1 < row0 || j0 >= row1) continue;
			const Set &q = sets[k];
			const int step = q.step, i0 = q.i0, i1 = q.i1, je = std::min(j1, row1 - 1);
			const float zstep = (float)(q.zdx * cell * step);
			for (int j = (std::max(j0, row0) + step - 1) / step * step; j <= je; j += step)
			{
				const double py = j * (double)cell + half;
				double xl = i0 * (double)cell + half, xr = i1 * (double)cell + half;
				bool empty = false;
				for (int e = 0; e < 3 && !empty; e++)
				{
					const double r = q.eb[e] * py + q.ec[e];   // ea * x + r >= 0
					if (q.ea[e] == 0) { if (r < 0) empty = true; continue; }
					const double cut = -r / q.ea[e];
					if (q.ea[e] > 0) xl = std::max(xl, cut); else xr = std::min(xr, cut);
				}
				if (empty || xl > xr) continue;
				const int ia = (std::max(i0, up((xl - half) / cell)) + step - 1) / step * step, ib = std::min(i1, down((xr - half) / cell));
				if (ia > ib) continue;
				float z = (float)(q.az + q.zdx * (ia * (double)cell + half - q.ax) + q.zdy * (py - q.ay));
				const size_t more = pieces + size_t(ib - ia) / step + 1;
				if (more > fr.size()) fr.resize(std::max(more, fr.size() * 2 + 16384));
				F *const fp = fr.data() - 1;   // (a piece's number is its place, one more)
				u32 *const hp = head.data();
				size_t cidx = (size_t)j * gw + ia;
				for (int i = ia; i <= ib; i += step, cidx += (size_t)step, z += zstep)
				{
					const u32 f = hp[cidx], me = ++pieces;
					fp[me] = {z, k, f};
					if (!f) { hp[cidx] = me; continue; }
					if (!fp[f].next) over.push_back((u32)cidx);
					if (!(fp[f].z > z)) { hp[cidx] = me; continue; }
					u32 b = f;   // (behind the last that's nearer; as deep as another: nearer than it, the key's order)
					while (fp[b].next && fp[fp[b].next].z > z) b = fp[b].next;
					fp[me].next = fp[b].next;
					fp[b].next = me;
				}
			}
		}
		bd.pieces = pieces;
		// every neighbouring pair at a pixel is an order two triangles must have
		// (each pair once, with how many pixels want it. Kept one a pixel and sorted, a frame's took 2 to 4 ms, and slower
		// PCs dropped pictures on rc6)
		bd.pairs.clear();
		size_t wrong = 0;
		for (u32 cidx : over)
			for (u32 at = head[cidx]; fr[at - 1].next; at = fr[at - 1].next)
			{
				const F &near = fr[at - 1], &far = fr[near.next - 1];
				const u32 ka = far.k, kb = near.k;
				if (ka == kb) continue;
				// (as good as one depth, a layer laid on another: the list's order, which the key's order kept, is
				// kept here too, as a pair of its own, or moving one of them for another pair's sake could swap them)
				if (near.z - far.z <= near.z * 1e-6f)
					bd.pairs.want((u64)std::min(ka, kb) << 32 | std::max(ka, kb), 1);
				else
				{
					bd.pairs.want((u64)ka << 32 | kb, 1);
					wrong += ka > kb;
				}
			}
		bd.wrong = wrong;
	};
	if (nbands == 1) look(bands[0], 0, gh);
	else
		helpers_run(threads, (size_t)nbands, [&](size_t a, size_t b) {
			for (size_t i = a; i < b; i++) look(bands[i], int((size_t)gh * i / nbands), int((size_t)gh * (i + 1) / nbands));
		}, nbands);
	size_t wrong = 0, twoway = 0, pieces = 0;
	for (int i = 0; i < nbands; i++) wrong += bands[i].wrong, pieces += bands[i].pieces;
	// those the large ones' pixels all missed, against the large ones
	large.clear(), slim.clear();
	for (u32 k = 0; k < n; k++)
	{
		if (sets[k].slim) slim.push_back(k);
		if (sets[k].large) large.push_back(k);
	}
	Pairs &first_pairs = bands[0].pairs;
	for (const u32 k : slim)
	{
		const Set &q = sets[k];
		const Tri &t = tris[ids[k]];
		const Vert &a = sc.verts[t.v[0]], &b = sc.verts[t.v[1]], &c = sc.verts[t.v[2]];
		const double y0 = std::max(0.0f, std::min(a.y, std::min(b.y, c.y))), y1 = std::min((float)height, std::max(a.y, std::max(b.y, c.y)));
		for (int at = 0; at < 9; at++)
		{
			// (three rows of what's of it in the picture, three places along each)
			const double y = y0 + (y1 - y0) * (1 + at / 3 * 2) / 6;
			double xl = 0, xr = width;
			for (int e = 0; e < 3; e++)
			{
				const double r = q.eb[e] * y + q.ec[e];
				if (q.ea[e] == 0) { if (r < 0) xr = -1; continue; }
				const double cut = -r / q.ea[e];
				if (q.ea[e] > 0) xl = std::max(xl, cut); else xr = std::min(xr, cut);
			}
			if (!(xl <= xr)) continue;
			if (at % 3 != 1 && xr - xl < LARGE_STEP * cell) continue;   // (narrow there: its middle does)
			const double x = xl + (xr - xl) * (1 + at % 3 * 2) / 6;
			const float z = (float)(q.az + q.zdx * (x - q.ax) + q.zdy * (y - q.ay));
			for (const u32 l : large)
			{
				const Set &g = sets[l];
				if (l == k) continue;
				if (g.ea[0] * x + g.eb[0] * y + g.ec[0] < 0 || g.ea[1] * x + g.eb[1] * y + g.ec[1] < 0 || g.ea[2] * x + g.eb[2] * y + g.ec[2] < 0) continue;
				const float lz = (float)(g.az + g.zdx * (x - g.ax) + g.zdy * (y - g.ay));
				if (std::fabs(z - lz) <= std::max(z, lz) * 1e-6f) continue;
				const u32 far = z < lz ? k : l, near = z < lz ? l : k;
				first_pairs.want((u64)far << 32 | near, 1);
				wrong += far > near;
			}
		}
	}
	if (!wrong) return;   // (the key's order already draws every pixel seen in order)
	if (nbands > 1)   // (the bands' pairs together; what comes below is the same whatever order they come in)
	{
		all.clear();
		for (int i = 0; i < nbands; i++)
			for (const Pair &p : bands[i].pairs.uniq) all.want(p.key, p.count);
	}
	const Pairs &pairs = nbands > 1 ? all : bands[0].pairs;
	edges.clear();
	weight.clear();
	// (two triangles that pass through each other are in front of one another at different pixels: the order most
	// of their pixels want is kept, the other dropped; as many each way, the key's)
	for (const Pair &p : pairs.uniq)
	{
		const u64 e = p.key;
		if (const u32 at = pairs.slots[pairs.slot_of(e << 32 | e >> 32)])
		{
			const u32 other = pairs.uniq[at - 1].count;
			if (p.count < other || (p.count == other && (e >> 32) > (u32)e)) { twoway++; continue; }
		}
		edges.push_back(e);
		weight.push_back(p.count);
	}
	// the triangles in an order that keeps every pair: the key's, each one's that must come before it brought forward to
	// just before it (and theirs before them). Not the other way, one that has to wait put off till they've come: those
	// after it went ahead of it meanwhile, with nothing to say they shouldn't, a large one being looked at on every
	// fourth pixel only. A light behind a head waited for the wall behind it, and bits of the head's beard and hair,
	// seen in no pair with it, were drawn first and the light over them: holes (two testers, rc7 and rc8).
	// Those that go round in a ring, or rings in rings (locks of a beard through one another), come out together
	// (Tarjan's strongly connected components, which come in just this order), among themselves in the one that puts
	// the fewest of their pixels wrong as near as a greedy choice gets: the most pixels over others, the fewest under
	first.assign(n + 1, 0);
	for (u64 e : edges) first[(e >> 32) + 1]++;
	for (u32 i = 1; i <= n; i++) first[i] += first[i - 1];
	after.resize(edges.size());   // (by the one that comes first, so each one's list below is in the key's order)
	fill.assign(first.begin(), first.end());
	for (size_t i = 0; i < edges.size(); i++) after[fill[edges[i] >> 32]++] = (u32)i;
	indeg.assign(n + 1, 0);   // (where each one's list of those before it starts)
	for (u64 e : edges) indeg[(u32)e + 1]++;
	for (u32 i = 1; i <= n; i++) indeg[i] += indeg[i - 1];
	before.resize(edges.size());
	fill.assign(indeg.begin(), indeg.end());
	for (u32 k = 0; k < n; k++)
		for (u32 e = first[k]; e < first[k + 1]; e++) before[fill[(u32)edges[after[e]]]++] = k;
	seen.assign(n, 0);   // (when each was come to, one more; 0 not yet, ~0 out)
	lowest.assign(n, 0);
	group.assign(n, 0);
	gain.resize(n);
	fill.assign(indeg.begin(), indeg.end());   // (how far each one's list is seen to)
	out.clear();
	held.clear();
	u32 forced = 0, when = 0;
	for (u32 k = 0; k < n; k++)
	{
		if (seen[k]) continue;
		if (indeg[k] == indeg[k + 1]) { seen[k] = ~0u; out.push_back(k); continue; }   // (nothing it waits for: most of them)
		waiting.assign(1, k);
		held.push_back(k);
		seen[k] = lowest[k] = ++when;
		while (!waiting.empty())
		{
			const u32 at = waiting.back();
			if (fill[at] < indeg[at + 1])
			{
				const u32 b = before[fill[at]++];
				if (!seen[b]) { seen[b] = lowest[b] = ++when; waiting.push_back(b); held.push_back(b); }
				else if (seen[b] != ~0u) lowest[at] = std::min(lowest[at], seen[b]);
				continue;
			}
			waiting.pop_back();
			if (!waiting.empty()) lowest[waiting.back()] = std::min(lowest[waiting.back()], lowest[at]);
			if (lowest[at] != seen[at]) continue;
			size_t from = held.size();
			do from--; while (held[from] != at);
			if (held.size() - from == 1) { seen[at] = ~0u; out.push_back(at); held.pop_back(); continue; }
			// (a ring: each one's pixels over the others left less those under them, the most first)
			const u32 ring = at + 1;
			forced += (u32)(held.size() - from);
			for (size_t i = from; i < held.size(); i++) group[held[i]] = ring;
			best.clear();
			for (size_t i = from; i < held.size(); i++) gain[held[i]] = 0;
			for (size_t i = from; i < held.size(); i++)
				for (u32 e = first[held[i]]; e < first[held[i] + 1]; e++)
					if (const u32 to = (u32)edges[after[e]]; group[to] == ring)
						gain[held[i]] += (int)weight[after[e]], gain[to] -= (int)weight[after[e]];
			auto less = [](const std::pair<int, u32> &a, const std::pair<int, u32> &b) { return a.first != b.first ? a.first < b.first : a.second > b.second; };
			for (size_t i = from; i < held.size(); i++) best.push_back({gain[held[i]], held[i]});
			std::make_heap(best.begin(), best.end(), less);
			while (!best.empty())
			{
				std::pop_heap(best.begin(), best.end(), less);
				const auto [g, v] = best.back();
				best.pop_back();
				if (group[v] != ring || gain[v] != g) continue;   // (out, or its count changed since)
				group[v] = 0;
				seen[v] = ~0u;
				out.push_back(v);
				for (u32 e = first[v]; e < first[v + 1]; e++)   // (those over it have one fewer to wait for)
					if (const u32 to = (u32)edges[after[e]]; group[to] == ring)
						gain[to] += (int)weight[after[e]], best.push_back({gain[to], to}), std::push_heap(best.begin(), best.end(), less);
			}
			held.resize(from);
		}
	}
	moved.resize(n);
	for (u32 i = 0; i < n; i++) moved[i] = tris[ids[out[i]]];
	for (u32 i = 0; i < n; i++) tris[ids[i]] = moved[i];
	if (mode >= 2)
	{
		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		static double worst = 0;
		if (ms > worst || mode >= 3)
		{
			worst = std::max(worst, ms);
			fprintf(stderr, "trans order: %u triangles, %zu pieces, %zu pairs, %zu pieces out of order, %zu pairs both ways, %u forced (rings), %zu slim by %zu large, %.2f ms\n", n, pieces, edges.size(), wrong, twoway, forced, slim.size(), large.size(), ms);
		}
	}
}

bool fog_over_shadows(const Scene &sc, const u32 *pvr)
{
	static const bool off = getenv("VF4_NO_FOG_OVER_SHADOW") != nullptr;
	if (off || sc.mvols[0].empty() || !(pvr[R_FOG_COL_RAM / 4] & 0xFFFFFF)) return false;
	u32 any = 0;
	for (int i = 0; i < 128; i++) any |= pvr[R_FOG_TABLE / 4 + i] & 0xFFFF;
	if (!any) return false;
	for (const Poly &p : sc.polys)
		if (p.shadow && p.list != L_TRANS && ((p.tsp >> 22) & 3) == 0) return true;
	return false;
}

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
	cx.fog_shadows = opt.modvols && fog_over_shadows(sc, pvr);
	static thread_local std::vector<u32> fogged;
	if (cx.fog_shadows) { fogged.assign((size_t)width * height, 0); cx.fogged = fogged.data(); }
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
	sort_by_zkey(cx.sorted_tr, cx.sort_tmp);
	cx.solid = getenv("VF4_PIXEL_SORT") ? 0 : solid_first(sc, cx.sorted_tr, cx.sort_tmp);
	order_translucent(sc, cx.sorted_tr, width, height, opt.scale, cx.cull_small, opt.threads, cx.solid);
	cx.lists[0] = &sc.tris[L_OPAQUE];
	cx.lists[1] = &sc.tris[L_PUNCH];
	cx.lists[2] = getenv("VF4_PIXEL_SORT") ? &sc.tris[L_TRANS] : &cx.sorted_tr;   // (sorted per pixel: the list's own order)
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
