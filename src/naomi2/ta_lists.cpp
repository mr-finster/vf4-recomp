// The TA's parameter parser for drawing: polygon and sprite headers, vertices, modifier volumes, list starts and
// ends, the user tile clip. Turns strips into screen-space triangles in the Scene.
#include "render_scene.h"

#include <algorithm>
#include <cmath>

namespace naomi2::rend {

namespace {

enum { P_END_OF_LIST = 0, P_USER_TILE_CLIP = 1, P_OBJECT_LIST_SET = 2, P_POLYGON = 4, P_SPRITE = 5, P_VERTEX = 7 };

constexpr u32 INVALID = 0xFFFFFFFF;

// The vertex type (0-14) an object-control byte selects, from the PowerVR2's documented table
u32 vertex_type(u32 oc)
{
	bool uv16 = oc & 1, tex = oc & 8, vol = oc & 0x40;
	u32 col = (oc >> 4) & 3;
	if (tex)
	{
		if (!vol)
			return col == 0 ? (uv16 ? 4 : 3) : col == 1 ? (uv16 ? 6 : 5) : (uv16 ? 8 : 7);
		return col == 0 ? (uv16 ? 12 : 11) : col == 1 ? INVALID : (uv16 ? 14 : 13);
	}
	if (!vol)
		return col == 0 ? 0 : col == 1 ? 1 : 2;
	return col == 0 ? 9 : col == 1 ? INVALID : 10;
}
bool header64(u32 oc)
{
	bool tex = oc & 8, offs = oc & 4, vol = oc & 0x40;
	u32 col = (oc >> 4) & 3;
	if (!vol)
		return col == 2 && tex && offs;
	return col == 2;
}
bool vertex64(u32 vt) { return vt == 5 || vt == 6 || (vt >= 11 && vt <= 14); }

float sat(float f) { return f != f ? 1.f : std::min(1.f, std::max(0.f, f)); }

void packed(float *to, u32 c)
{
	to[0] = ((c >> 16) & 255) / 255.f;
	to[1] = ((c >> 8) & 255) / 255.f;
	to[2] = (c & 255) / 255.f;
	to[3] = (c >> 24) / 255.f;
}
void floats(float *to, const u8 *argb)   // A, R, G, B floats
{
	to[3] = sat(rdf(argb));
	to[0] = sat(rdf(argb + 4));
	to[1] = sat(rdf(argb + 8));
	to[2] = sat(rdf(argb + 12));
}
// Intensity: the face colour times the (saturated) intensity, alpha from the face colour
void intensity(float *to, const float *face, float i)
{
	float s = std::floor(sat(i) * 255.f) / 256.f;
	to[0] = face[0] * s;
	to[1] = face[1] * s;
	to[2] = face[2] * s;
	to[3] = face[3];
}
float f16(u32 v16) { u32 v = v16 << 16; float f; memcpy(&f, &v, 4); return f; }

} // namespace

u32 SceneBuilder::add_poly(const Poly &p)
{
	sc.polys.push_back(p);
	return (u32)sc.polys.size() - 1;
}

void SceneBuilder::emit_tri(u32 a, u32 b, u32 c, u32 poly, int list)
{
	if (a == b || b == c || a == c || list < 0 || list > 4 || (list & 1))
		return;
	const Vert &A = sc.verts[a], &B = sc.verts[b], &C = sc.verts[c];
	Tri t;
	t.v[0] = a; t.v[1] = b; t.v[2] = c;
	t.poly = poly;
	t.zkey = tri_zkey(A.z, B.z, C.z);
	sc.tris[list].push_back(t);
}

void SceneBuilder::end_strip()
{
	if (cur_poly >= 0 && strip.size() >= 3)
	{
		int list = sc.polys[cur_poly].list;
		for (size_t k = 0; k + 2 < strip.size(); k++)
		{
			if (k & 1)
				emit_tri(strip[k + 1], strip[k], strip[k + 2], (u32)cur_poly, list);
			else
				emit_tri(strip[k], strip[k + 1], strip[k + 2], (u32)cur_poly, list);
		}
	}
	strip.clear();
}

void SceneBuilder::end_list()
{
	end_strip();
	cur_list = -1;
	cur_poly = -1;
	cur_mv = -1;
	vtx_type = 0;
	sprite = modvol = false;
}

void SceneBuilder::ta_stream(const u8 *data, size_t size)
{
	for (size_t i = 0; i + 32 <= size; i += 32)
		block(data + i);
}

void SceneBuilder::block(const u8 *b)
{
	if (pend_need)
	{
		memcpy(pend + 32, b, 32);
		int what = pend_need;
		pend_need = 0;
		param64(pend, what);
		return;
	}
	u32 pcw = rd32(b);
	switch (pcw >> 29)
	{
	case P_END_OF_LIST:
		end_list();
		break;
	case P_USER_TILE_CLIP:
		tileclip = (tileclip & 0xF0000000) | (rd32(b + 16) & 63) | (rd32(b + 24) & 63) << 6 | (rd32(b + 20) & 31) << 12
			| (rd32(b + 28) & 31) << 17;
		break;
	case P_OBJECT_LIST_SET:
		break;
	case P_POLYGON:
	{
		end_strip();
		tileclip = (tileclip & ~0xF0000000u) | ((pcw >> 16) & 3) << 28;
		if (cur_list == -1)
		{
			u32 l = (pcw >> 24) & 7;
			if (l > 4)
				break;
			cur_list = (int)l;
		}
		if (cur_list & 1)
		{
			// a modifier volume
			ModVol mvp;
			mvp.isp = rd32(b + 4);
			mvp.last = (pcw >> 6) & 1;
			mvp.first = (u32)sc.mvtris.size();
			sc.mvols[cur_list == 1 ? 0 : 1].push_back(mvp);
			cur_mv = (int)sc.mvols[cur_list == 1 ? 0 : 1].size() - 1;
			modvol = true;
			sprite = false;
			break;
		}
		u32 vt = vertex_type(pcw & 0xFF);
		if (vt == INVALID)
		{
			cur_poly = -1;
			break;
		}
		if (header64(pcw & 0xFF))
		{
			memcpy(pend, b, 32);
			pend_need = 1;
		}
		else
			poly_header(b);
		break;
	}
	case P_SPRITE:
	{
		end_strip();
		tileclip = (tileclip & ~0xF0000000u) | ((pcw >> 16) & 3) << 28;
		if (cur_list == -1)
		{
			u32 l = (pcw >> 24) & 7;
			if (l > 4)
				break;
			cur_list = (int)l;
		}
		Poly p;
		p.isp = rd32(b + 4) ^ (1u << 27);   // the strip order below flips the winding
		p.tsp = rd32(b + 8);
		p.tcw = rd32(b + 12);
		p.texture = (pcw >> 3) & 1;
		p.offset = (pcw >> 2) & 1;
		p.gouraud = (pcw >> 1) & 1;
		p.shadow = (pcw >> 7) & 1;
		p.tileclip = tileclip;
		p.list = (u8)cur_list;
		spr_base = rd32(b + 16);
		spr_offs = rd32(b + 20);
		cur_poly = (int)add_poly(p);
		sprite = true;
		modvol = false;
		ta_polys++;
		break;
	}
	case P_VERTEX:
		if (modvol)
		{
			memcpy(pend, b, 32);
			pend_need = 4;
		}
		else if (sprite)
		{
			memcpy(pend, b, 32);
			pend_need = 3;
		}
		else if (cur_poly >= 0)
		{
			if (vertex64(vtx_type))
			{
				memcpy(pend, b, 32);
				pend_need = 2;
			}
			else
				vertex(b);
		}
		break;
	default:
		break;
	}
}

void SceneBuilder::param64(const u8 *p, int what)
{
	switch (what)
	{
	case 1: poly_header(p); break;
	case 2: vertex(p); break;
	case 3: sprite_vertex(p); break;
	case 4: modvol_tri(p); break;
	}
}

void SceneBuilder::poly_header(const u8 *b)
{
	u32 pcw = rd32(b);
	u32 oc = pcw & 0xFF;
	Poly p;
	p.isp = rd32(b + 4);
	p.tsp = rd32(b + 8);
	p.tcw = rd32(b + 12);
	p.texture = (pcw >> 3) & 1;
	p.offset = (pcw >> 2) & 1;
	p.gouraud = (pcw >> 1) & 1;
	p.shadow = (pcw >> 7) & 1;
	p.two_volume = (pcw >> 6) & 1;
	p.tileclip = tileclip;
	p.list = (u8)cur_list;
	vtx_type = vertex_type(oc);
	u32 col = (oc >> 4) & 3;
	bool vol = oc & 0x40;
	if (vol)
	{
		p.tsp1 = rd32(b + 16);
		p.tcw1 = rd32(b + 20);
		if (col == 2)
		{
			floats(face_base, b + 32);
			floats(face_base1, b + 48);
		}
	}
	else if (col == 2)
	{
		if (header64(oc))
		{
			floats(face_base, b + 32);
			floats(face_offs, b + 48);
		}
		else
			floats(face_base, b + 16);
	}
	cur_poly = (int)add_poly(p);
	sprite = modvol = false;
	ta_polys++;
}

void SceneBuilder::vertex(const u8 *b)
{
	Vert v{};
	v.x = rdf(b + 4);
	v.y = rdf(b + 8);
	v.z = rdf(b + 12);
	v.col[0] = v.col[1] = v.col[2] = v.col[3] = 1;
	auto uv16 = [](u32 w, float &u, float &vv) { u = f16(w >> 16); vv = f16(w & 0xFFFF); };
	switch (vtx_type)
	{
	case 0: packed(v.col, rd32(b + 24)); break;
	case 1: floats(v.col, b + 16); break;
	case 2: intensity(v.col, face_base, rdf(b + 24)); break;
	case 3:
		v.u = rdf(b + 16); v.v = rdf(b + 20);
		packed(v.col, rd32(b + 24)); packed(v.spc, rd32(b + 28));
		break;
	case 4:
		uv16(rd32(b + 16), v.u, v.v);
		packed(v.col, rd32(b + 24)); packed(v.spc, rd32(b + 28));
		break;
	case 5:
		v.u = rdf(b + 16); v.v = rdf(b + 20);
		floats(v.col, b + 32); floats(v.spc, b + 48);
		break;
	case 6:
		uv16(rd32(b + 16), v.u, v.v);
		floats(v.col, b + 32); floats(v.spc, b + 48);
		break;
	case 7:
		v.u = rdf(b + 16); v.v = rdf(b + 20);
		intensity(v.col, face_base, rdf(b + 24)); intensity(v.spc, face_offs, rdf(b + 28));
		break;
	case 8:
		uv16(rd32(b + 16), v.u, v.v);
		intensity(v.col, face_base, rdf(b + 24)); intensity(v.spc, face_offs, rdf(b + 28));
		break;
	case 9:
		packed(v.col, rd32(b + 16));
		break;
	case 10:
		intensity(v.col, face_base, rdf(b + 16));
		break;
	case 11:
		v.u = rdf(b + 16); v.v = rdf(b + 20);
		packed(v.col, rd32(b + 24)); packed(v.spc, rd32(b + 28));
		break;
	case 12:
		uv16(rd32(b + 16), v.u, v.v);
		packed(v.col, rd32(b + 24)); packed(v.spc, rd32(b + 28));
		break;
	case 13:
		v.u = rdf(b + 16); v.v = rdf(b + 20);
		intensity(v.col, face_base, rdf(b + 24)); intensity(v.spc, face_offs, rdf(b + 28));
		break;
	case 14:
		uv16(rd32(b + 16), v.u, v.v);
		intensity(v.col, face_base, rdf(b + 24)); intensity(v.spc, face_offs, rdf(b + 28));
		break;
	}
	sc.verts.push_back(v);
	strip.push_back((u32)sc.verts.size() - 1);
	if ((rd32(b) >> 28) & 1)
		end_strip();
}

// A sprite: four corners A B C and D (D's z and uv from the plane through the others)
void SceneBuilder::sprite_vertex(const u8 *b)
{
	if (cur_poly < 0)
		return;
	Vert c[4]{};   // 0 = D, 1 = C, 2 = A, 3 = B (the reference's strip order)
	for (auto &v : c)
	{
		packed(v.col, spr_base);
		packed(v.spc, spr_offs);
	}
	c[2].x = rdf(b + 4); c[2].y = rdf(b + 8); c[2].z = rdf(b + 12);
	c[3].x = rdf(b + 16); c[3].y = rdf(b + 20); c[3].z = rdf(b + 24);
	c[1].x = rdf(b + 28); c[1].y = rdf(b + 32); c[1].z = rdf(b + 36);
	c[0].x = rdf(b + 40); c[0].y = rdf(b + 44);
	auto uv = [&](Vert &v, u32 w) { v.u = f16(w >> 16); v.v = f16(w & 0xFFFF); };
	uv(c[2], rd32(b + 52));
	uv(c[3], rd32(b + 56));
	uv(c[1], rd32(b + 60));
	// D on the plane of A, B, C
	const Vert &A = c[2], &B = c[3], &C = c[1];
	Vert &P = c[0];
	float acx = C.x - A.x, acy = C.y - A.y, acz = C.z - A.z;
	float abx = B.x - A.x, aby = B.y - A.y, abz = B.z - A.z;
	float apx = P.x - A.x, apy = P.y - A.y;
	float k3 = acx * aby - acy * abx;
	float k2 = k3 != 0 ? (apx * aby - apy * abx) / k3 : 0;
	float k1 = abx == 0 ? (aby != 0 ? (P.y - A.y - k2 * acy) / aby : 0) : (P.x - A.x - k2 * acx) / abx;
	P.z = A.z + k1 * abz + k2 * acz;
	P.u = A.u + k1 * (B.u - A.u) + k2 * (C.u - A.u);
	P.v = A.v + k1 * (B.v - A.v) + k2 * (C.v - A.v);
	u32 base = (u32)sc.verts.size();
	for (auto &v : c)
		sc.verts.push_back(v);
	strip = {base, base + 1, base + 2, base + 3};
	end_strip();
}

void SceneBuilder::modvol_tri(const u8 *b)
{
	if (cur_mv < 0 || cur_list < 0)
		return;
	MvTri t;
	for (int k = 0; k < 3; k++)
	{
		t.x[k] = rdf(b + 4 + k * 12);
		t.y[k] = rdf(b + 8 + k * 12);
		t.z[k] = rdf(b + 12 + k * 12);
	}
	sc.mvtris.push_back(t);
	sc.mvols[cur_list == 1 ? 0 : 1][cur_mv].count++;
}

} // namespace naomi2::rend
