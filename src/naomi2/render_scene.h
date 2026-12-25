// The renderer's inside: what a frame turns into before drawing (screen-space triangles with their polygon
// state), the builder that makes it from the TA and Elan streams, and the rasterizer that draws it.
#pragma once
#include <functional>
#include "recolour.h"

#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <array>
#include <atomic>
#include <vector>

namespace naomi2::rend {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;

inline u32 rd32(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }

// Display > Quality > Highlights (elan_geom.cpp, light_vertex): false the arcade's lighting, light past full cut off at
// white with its overflow added to the shine; true Soft, past 0.8 rolled gently toward white and the lights' shine and
// the overflow halved. Only the picture: nothing the game reads, so both players of a match may differ
extern std::atomic<bool> soft_highlights;
// (timings: the per-vertex lighting's time on the thread that draws, added up; render.cpp reads it for stats.light_ms)
extern thread_local double light_ms;
inline float rdf(const u8 *p) { float v; memcpy(&v, p, 4); return v; }

// PowerVR register offsets used here (index into Frame::pvr is offset / 4)
enum : u32
{
	R_PARAM_BASE = 0x20, R_REGION_BASE = 0x2C, R_VO_BORDER_COL = 0x40, R_FB_X_CLIP = 0x68, R_FB_Y_CLIP = 0x6C,
	R_FPU_SHAD_SCALE = 0x74, R_FPU_CULL_VAL = 0x78, R_FPU_PARAM_CFG = 0x7C, R_ISP_BACKGND_D = 0x88,
	R_ISP_BACKGND_T = 0x8C, R_ISP_FEED_CFG = 0x98, R_FOG_COL_RAM = 0xB0, R_FOG_COL_VERT = 0xB4,
	R_FOG_DENSITY = 0xB8, R_FOG_CLAMP_MAX = 0xBC, R_FOG_CLAMP_MIN = 0xC0, R_TEXT_CONTROL = 0xE4,
	R_SCALER_CTL = 0xF4, R_PAL_RAM_CTRL = 0x108, R_PT_ALPHA_REF = 0x11C, R_TA_GLOB_TILE_CLIP = 0x13C,
	R_FOG_TABLE = 0x200, R_PALETTE = 0x1000,
};

// List types
enum { L_OPAQUE = 0, L_OPAQUE_MOD = 1, L_TRANS = 2, L_TRANS_MOD = 3, L_PUNCH = 4 };

// A vertex after the TA (or the Elan's transform): screen x, y, z = 1/w; colours 0..1 (RGBA)
struct Vert
{
	float x, y, z;
	float u, v;
	float col[4], spc[4];
	// (the second volume's uv and colours, for two-volume polygons' shadowed area, aren't kept: no drawer uses
	// them, shadows being an intensity scale; 40 of a vertex's 92 bytes written and sent to the GPU for nothing)
};

// One polygon's drawing state (a TA polygon or sprite header, or an Elan ICH list)
struct Poly
{
	u32 isp = 0, tsp = 0, tcw = 0, tsp1 = 0, tcw1 = 0;
	u32 tileclip = 0;
	u8 list = 0;
	bool texture = false, offset = false, gouraud = true, shadow = false, two_volume = false;
	bool elan3d = false;   // projected by the Elan (3D), not 2D sent to the TA
};

struct Tri
{
	u32 v[3];
	u32 poly;
	float zkey;   // translucent sort key (smallest 1/w)
};

// A triangle's translucent sort key from its vertices' 1/w. One with no place (a vertex NaN: the Elan's polygons
// that project to nothing, the mountain temple's) sorts first, a key like any other: a NaN in the sort broke its
// order, and the in-betweens, shuffled differently from their frames, drew the temple's glare over the fence for a
// picture (the fence flashing with smooth motion on, 7 Dec)
inline float tri_zkey(float a, float b, float c)
{
	const float z = a < b ? (a < c ? a : c) : (b < c ? b : c);
	return (a == a && b == b && c == c) ? z : -1e30f;
}

// The translucent triangles in key order, ties kept in list order: the order std::stable_sort by zkey gives, in
// three radix passes of 11 bits instead of a merge sort (about a tenth of the GPU path's time in a fight). The keys
// are never NaN (tri_zkey), and -0 and +0, equal to the merge sort, are made one key here, so the orders match.
inline void sort_by_zkey(std::vector<Tri> &v, std::vector<Tri> &tmp)
{
	const size_t n = v.size();
	if (n < 2) return;
	auto key = [](float f) {
		u32 b;
		std::memcpy(&b, &f, 4);
		if ((b & 0x7FFFFFFFu) == 0) b = 0;
		return (b & 0x80000000u) ? ~b : b | 0x80000000u;
	};
	static thread_local u32 cnt[3][2048];
	std::memset(cnt, 0, sizeof cnt);
	for (const Tri &t : v)
	{
		const u32 k = key(t.zkey);
		cnt[0][k & 2047]++;
		cnt[1][(k >> 11) & 2047]++;
		cnt[2][k >> 22]++;
	}
	tmp.resize(n);
	Tri *src = v.data(), *dst = tmp.data();
	for (int p = 0; p < 3; p++)
	{
		const int sh = p * 11;
		u32 *c = cnt[p];
		if (c[key(src[0].zkey) >> sh & 2047] == n) continue;   // (one bucket: the pass changes nothing)
		u32 sum = 0;
		for (int b = 0; b < 2048; b++) { const u32 x = c[b]; c[b] = sum; sum += x; }
		for (size_t i = 0; i < n; i++) dst[c[key(src[i].zkey) >> sh & 2047]++] = src[i];
		std::swap(src, dst);
	}
	if (src != v.data()) std::memcpy(v.data(), src, n * sizeof(Tri));
}

struct Scene;
// The sorted translucent triangles put right where the key (a triangle's farthest corner) says the wrong thing: long
// hair's strands cross one another, and a strand whose far end is behind another's was drawn under it along its
// whole length (GitHub issue 15: patches in a long hair). The board sorts pixel by pixel; this finds, at each of the
// game's own pixels, which 3D triangle is in front of which, and moves triangles so that every pair it saw is in
// that order (where three or more go round in a ring, or two pass through each other, the key's order is kept).
// One order for every rasterizer. cell: the picture's pixels to one of the game's; cull_small as the rasterizers'.
// VF4_TRANS_ORDER=0 without, =2 says what it did.
extern std::atomic<bool> trans_order_on;   // (false: left out for now, the computer can't keep up: vf4play's)
extern std::atomic<bool> trans_order_light;   // (true: a quarter of the looking, before it's left out: vf4play's)
extern std::atomic<int64_t> trans_order_ns;   // (how long it took since last asked, every picture's together: vf4play's)
// from: the triangles before it left as they are (solid_first's)
void order_translucent(const Scene &sc, std::vector<Tri> &sorted, int width, int height, int cell, double cull_small, int threads, size_t from = 0);
// The sorted translucent list's 3D triangles that hide all they cover (every corner's alpha 1, nothing in the texture
// to see through) moved to its start, in the order they had; how many. They're drawn with their depth written, so what's
// in front of what is right at every pixel, two passing through each other too, and what's really see-through goes over
// them. The dojo's fence is such pieces, in this list so the game can fade those by the camera: its rails and posts go
// through one another, no order of whole triangles is right, and bits of them came and went (issue 36).
// VF4_SOLID_FIRST=0 (tests): none
size_t solid_first(const Scene &sc, std::vector<Tri> &sorted, std::vector<Tri> &tmp);
// The same pieces while they're faded (the dojo's fence by the camera, partly see-through): two that pass through each
// other have no right order either, and the ends of its posts and the edges of its rails jumped about (issue 36, again).
// One of the two is cut where they cross, and each part has its place. For the length of a drawing: made before a scene
// is given to a rasterizer, whichever, it's as it was when this goes. Hair seen close up too (Wolf's ponytail's locks run
// through each other), close: from any distance (Customize's pictures). scale: the picture's pixels to one of the game's.
// VF4_CUT_CROSSINGS=0 without, =2 says what it did
class CutCrossings
{
public:
	CutCrossings(Scene &sc, int width, int height, int scale, int threads, bool close);
	~CutCrossings();
	CutCrossings(const CutCrossings &) = delete;
	CutCrossings &operator=(const CutCrossings &) = delete;
private:
	Scene &sc;
	bool cut = false;
	size_t verts = 0, lit = 0;
	std::vector<Tri> was;
};
// (a vertex's colors with the lights the GPU would add: elan_geom.cpp)
void lit_colours(const Scene &sc, u32 v, float col[4], float spc[4]);

// Modifier volume triangle, already projected
struct MvTri
{
	float x[3], y[3], z[3];
};
struct ModVol
{
	u32 isp = 0;          // DepthMode bits 29-31: 0 triangle, 1 inclusion (last), 2 exclusion (last); CullMode 27-28
	bool last = false;    // closes a volume
	u32 first = 0, count = 0;   // triangles in Scene::mvtris
};

// Display > Quality > Lighting, GPU: an Elan vertex's lighting left to the GPU's vertex shader (shaders/raster.vert),
// what it needs beside the vertex (Scene::lit, by the same index as Scene::verts): the point lit and its normal in
// view space, its light set (Scene::light_sets) with LIT_TEX for a textured polygon's (offset not added to the
// base), and the material's specular power. LIT_NONE: a vertex whose colours are final (the TA's, a constant
// material's, a bump-mapped one's)
struct LitV
{
	float pos[3], n[3];
	u32 set;
	float gloss;
};
constexpr u32 LIT_NONE = 0xFFFFFFFFu, LIT_TEX = 0x80000000u;
constexpr size_t LIGHT_SET_FLOATS = 84 * 4;   // a light set as the shader reads it (elan_geom.cpp, pack_light_set)

struct Scene
{
	std::vector<Vert> verts;
	std::vector<Poly> polys;
	std::vector<Tri> tris[5];          // per list (modifier volume lists unused here)
	std::vector<MvTri> mvtris;
	std::vector<ModVol> mvols[2];      // opaque, translucent
	// GPU lighting (set before a build by the renderer: on only when the GPU draws this scene). lit may be shorter
	// than verts (vertices added after the Elan's: LIT_NONE); light_cpu (elan_geom.cpp) lights it all on the CPU
	// instead, for a scene that ends up drawn there
	bool gpu_lit = false;
	std::vector<LitV> lit;
	std::vector<float> light_sets;
	std::vector<u8> cpu_sets;   // the same light sets as the CPU lights them (elan_geom.cpp's N2Model)
	u32 elan_from = 0, elan_to = 0;   // (verts from and up to here: the Elan's, all of them and no other's: run_batches)
	void clear()
	{
		elan_from = elan_to = 0;
		verts.clear();
		polys.clear();
		for (auto &t : tris) t.clear();
		mvtris.clear();
		mvols[0].clear();
		mvols[1].clear();
		lit.clear();
		light_sets.clear();
		cpu_sets.clear();
	}
};
// A scene built for the GPU's lighting, lit on the CPU (drawn there after all): its colours as light_vertex makes them
void light_cpu(Scene &sc);
void helpers_run(int threads, size_t n, const std::function<void(size_t, size_t)> &f, int slices);   // (elan_geom.cpp: f over [0, n) on this thread and its lighting helpers, in so many slices)
void thread_pool_end();   // (elan_geom.cpp: this thread's lighting helpers ended, before the thread ends)

// The Elan's state that lasts between frames
struct ElanPersist
{
	float proj[4] = {579.411194f, -320.f, -579.411194f, -240.f};   // fx, tx, fy, ty
};

// Smooth motion: each Elan polygon list's view-space vertices (position and normal) as the last frame drawn whole
// had them, for in-between pictures. A list is known by its vertex count, format, polygon words and which of the
// lists alike it is in the frame (the game sends the same lists in the same order each frame, fighters too).
struct Motion
{
	struct List { u64 key; u32 first, count; mutable float size = -1; };   // (size: across, the most of its three ways; worked out when first asked for)
	std::vector<List> lists;
	std::vector<float> verts;                    // 6 floats a vertex: x, y, z, nx, ny, nz
	std::unordered_map<u64, u32> index;          // key: lists index
	std::unordered_multimap<u64, u32> alike;     // the lists alike (the key before its place among them): lists indices
	// (alike's, side by side for looking through: each one's first vertex and its size; made for a key when first asked for)
	struct Near { float x, y, z, size; u32 list; };
	mutable std::unordered_map<u64, std::vector<Near>> near_of;
	void clear() { lists.clear(); verts.clear(); index.clear(); alike.clear(); near_of.clear(); }
};

// Smooth motion: whether the camera cut between two frames, by the lists found in both: blended, or jumped (moved too far
// for their size). A quarter of them jumped is a cut, as long as a quarter of the big ones have (a tenth of their distance
// from the eye across, or more: the stage, the bodies), or three fifths of all. The small ones alone jump all the time where
// they're particles, each another now: the snow of the Snow Castle, a floor's broken pieces, a landing's dust. Counted alike
// with the rest they made a "cut" of up to a quarter of a stage's in-betweens, each drawn as the frame itself, smooth
// motion gone at every knockdown there (issue 33, 23 Dec)
struct CutVotes
{
	u64 blended = 0, jumped = 0, big_blended = 0, big_jumped = 0;
	bool cut() const
	{
		return jumped > 0 && jumped * 4 >= blended + jumped &&
		       (big_jumped * 4 >= big_blended + big_jumped || jumped * 5 >= (blended + jumped) * 3);
	}
};

// Smooth motion: what an in-between needs of its frame built whole, to be made from it (SceneBuilder::between)
// rather than built again: each of the Elan's vertices in Scene::verts, with its view-space position and normal
// now and, where its list was matched, in the last frame drawn whole; its projection; its colours before lighting
// and its lighting; the shadow volumes' corners likewise
struct Tween
{
	struct V { u32 vert; u16 proj; u8 prev_ok, env; float now[6], prev[6]; float eu, ev; };
	struct M { u32 tri; u16 proj; u8 prev_ok; float now[9], prev[9]; };   // (a shadow volume's triangle's corners)
	struct Unlit { float col[4], spc[4]; };
	std::vector<V> verts;
	std::vector<M> mvs;
	std::vector<std::array<float, 4>> projs;
	std::vector<u8> jobs;        // the lighting (SceneBuilder's, opaque)
	std::vector<Unlit> unlit;    // each job's vertex's colours before it
	std::vector<u8> models;
	CutVotes votes;
	u16 proj_of(const float p[4])
	{
		if (projs.empty() || memcmp(projs.back().data(), p, 16) != 0) projs.push_back({p[0], p[1], p[2], p[3]});
		return u16(projs.size() - 1);
	}
	void clear() { verts.clear(); mvs.clear(); projs.clear(); jobs.clear(); unlit.clear(); models.clear(); votes = {}; }
};

// Builds a Scene from a frame's TA and Elan streams (ta_lists.cpp and elan_geom.cpp)
class SceneBuilder
{
public:
	// (its working lists' memory kept from frame to frame, per thread: grown again from nothing every frame, the
	// lighting's jobs and the matching's maps cost a frame's copying and rehashing as they doubled)
	SceneBuilder(Scene &scene, ElanPersist &persist, const u8 *eram) : sc(scene), persist(persist), eram(eram)
	{
		auto &pool = kept_pool();
		if (!pool.empty())
		{
			Kept &k = pool.back();
			shadows.swap(k.shadows), same_place.swap(k.same_place), strip.swap(k.strip), models.swap(k.models);
			jobs.swap(k.jobs), list_seen.swap(k.list_seen);
			pool.pop_back();
		}
	}
	~SceneBuilder()
	{
		Kept k;
		shadows.clear(), same_place.clear(), strip.clear(), models.clear(), jobs.clear(), list_seen.clear();
		k.shadows.swap(shadows), k.same_place.swap(same_place), k.strip.swap(strip), k.models.swap(models);
		k.jobs.swap(jobs), k.list_seen.swap(list_seen);
		auto &pool = kept_pool();
		if (pool.size() < 4) pool.push_back(std::move(k));
	}
	SceneBuilder(const SceneBuilder &) = delete;
	SceneBuilder &operator=(const SceneBuilder &) = delete;
	void ta_stream(const u8 *data, size_t size);   // plain TA parameters (any length, 32-byte blocks)
	void elan_stream(const u8 *data, size_t size); // the Elan's records
	// Runs the lighting left for later (vertices of polygon lists the near plane doesn't cut), on `threads` threads;
	// call once the streams are in. The results are the same as lighting each vertex where it was made.
	void finish(int threads);
	int threads = 4;   // (the batches' own: the host's count, fewer on a small machine)
	u64 elan_polys = 0, elan_culled = 0, ta_polys = 0;
	// Smooth motion: record, the lists' vertices kept (a frame drawn whole); blend_from with t below 1, each list
	// placed t of the way from its match there to here (one that's moved further than its size, as at a cut, isn't)
	Motion *record = nullptr;
	const Motion *blend_from = nullptr;
	float t = 1;
	CutVotes votes;
	// Smooth motion: tween, what the frame's in-betweens are made from (with blend_from, the last frame drawn
	// whole, and t 1); between() makes one, t of the way from that frame to this, into `out`
	Tween *tween = nullptr;
	static void between(const Scene &whole, const Tween &tw, float t, Scene &out, int threads);
	// Lists left out (and their shadows): those smaller than r whose middle, in view space, lies within r across the
	// floor of (x, z) (the customize preview's opponent, player 2); and their shadows (hide_shadows)
	// (alone: everything else left out too but what stands at (x1, z1), the fighter: the stage, the sky, the 2D)
	struct Hide { bool on = false; float x = 0, z = 0, r = 0, x1 = 0, z1 = 0; bool alone = false; } hide;
	// The free camera (a paused picture seen from elsewhere): a rigid move of view space, column-major 4x4, put
	// before every instance matrix (and on the lights, and on lists sent without one); nullptr: the game's camera
	const float *view_fix = nullptr;

private:
	// (hide: each shadow list's middle in view space, how many vertices with a place it has, and which of Scene::mvols[set] it is)
	struct ShadowPart { float p[3] = {}; u32 n = 0; int set = 0; u32 at = 0; bool closes = false; };
	std::vector<ShadowPart> shadows;
	void hide_shadows();
	std::unordered_map<u64, const float *> same_place;   // (smooth motion: each place's match, by the list's vertices in view space)
	Scene &sc;
	ElanPersist &persist;
	const u8 *eram;

	// TA parser state
	int cur_list = -1;
	int cur_poly = -1;
	u32 vtx_type = 0;
	bool sprite = false, modvol = false;
	u32 tileclip = (0u) | (39u << 6) | (0u << 12) | (14u << 17);
	float face_base[4] = {1, 1, 1, 1}, face_offs[4] = {1, 1, 1, 1}, face_base1[4] = {1, 1, 1, 1}, face_offs1[4] = {1, 1, 1, 1};
	u32 spr_base = 0, spr_offs = 0;
	std::vector<u32> strip;
	u8 pend[64];
	int pend_need = 0;          // 0: none; else what the 64-byte parameter is: 1 poly header, 2 vertex, 3 sprite, 4 modvol
	int cur_mv = -1;            // ModVol index being filled
	void block(const u8 *b);
	void param64(const u8 *p, int what);
	void poly_header(const u8 *p);
	void vertex(const u8 *p);
	void sprite_vertex(const u8 *p);
	void modvol_tri(const u8 *p);
	void end_strip();
	void start_list(u32 l) { if (cur_list == -1 && l <= 4) cur_list = (int)l; }
	void end_list();

public:
	// shared with the Elan side
	void emit_tri(u32 a, u32 b, u32 c, u32 poly, int list);
	u32 add_poly(const Poly &p);

private:
	// Elan state (reset at each register wait)
	struct Light;
	void elan_reset();
	void elan_command(const u8 *p, u32 n, bool port);
	void ich(const u8 *p, u32 n);
	void ich_modvol(const u8 *p, u32 vsz, u32 count);
	struct Batch;
	static std::vector<Batch> &batch_list();
	static void batch_buffers(Batch &b);   // (a new batch's lists: last frame's, emptied)
	static void drop_batches();
	void run_batch(Batch &b) const;
	void run_batches();
	bool have_matrix = false;
	float mv[16];       // model-view, column-major 4x4 (as the reference builds it)
	float nm[9];        // normal matrix, 3x3 column-major
	float near_plane = 0.001f, far_plane = 100000.f, env_u = 0, env_v = 0;
	const u8 *gmp = nullptr;
	const u8 *light_model = nullptr;
	const u8 *lights[16] = {};
	// the model command in force
	bool cull_reversed = false, open_volume = false, shadowed_volume = false;
	u32 model_tsp = 0;
	int model_depth = 0;
	bool lights_dirty = true;
	struct LightSet;
	void build_lights();
	std::vector<u8> light_cache;   // built light set (opaque storage, see elan_geom.cpp)
	std::vector<u8> models;        // every light set built this frame, in order (opaque, see elan_geom.cpp)
	int model_no = -1;             // the one in force
	struct LightJob
	{
		u32 vert;                  // Scene::verts index
		u32 model;
		float pos[3], n[3], gloss[2];
		u8 two, c0, c1, tex;       // two volumes, volume 0/1 constant, textured
	};
	std::vector<LightJob> jobs;
	std::unordered_map<u64, u32> list_seen;   // (smooth motion: lists alike so far this frame)
	struct Kept
	{
		std::vector<ShadowPart> shadows;
		std::unordered_map<u64, const float *> same_place;
		std::vector<u32> strip;
		std::vector<u8> models;
		std::vector<LightJob> jobs;
		std::unordered_map<u64, u32> list_seen;
	};
	static std::vector<Kept> &kept_pool() { static thread_local std::vector<Kept> pool; return pool; }
};

// Textures: decoded RGBA8 levels, cached across frames and checked against video RAM by a hash
struct Texture
{
	u32 w = 0, h = 0;
	int levels = 1;                 // mip levels (level 0 = full size)
	u32 offs[11] = {};              // texel offset of each level (level 0 = full size), sizes w>>l x h>>l
	u32 lw[11] = {}, lh[11] = {};
	std::vector<u32> texels;
	u64 hash = 0;
	u64 content = 0;                // (its video RAM's hash alone, wherever it is: recolour.h)
	// (its bytes' hash before the palette's, and the copy of video RAM it was last taken from: TexCache::set_pages)
	u64 raw = 0, seen_source = 0;
	u32 seen_epoch = 0;
	u32 stamp = 0;
	u64 version = 0;                // unique per decode (the GPU's copy is keyed by it)
};

class TexCache
{
public:
	const Texture *get(u32 tcw, u32 tsp, const u8 *vram, const u32 *pvr);
	// Textures made by the host, not read from video RAM (the Evolution title's widescreen sides): a polygon whose
	// texture word has MADE set and is a key of `made` is drawn with it, on every renderer (each reads textures here)
	static constexpr u32 MADE = 1u << 24;   // (a bit of the texture word the hardware leaves reserved)
	std::unordered_map<u32, Texture> made;
	// Render-to-texture results laid over video RAM: a texture that overlaps one is read from `scratch` (a
	// 16 MB buffer), into which its bytes are copied from video RAM with the overlays applied
	struct Overlay { u32 addr; const std::vector<u8> *data; };
	std::vector<Overlay> overlays;
	std::vector<u8> scratch;
	void new_frame() { frame++; checked.clear(); last = nullptr; }
	// (before a picture's build looks at textures itself, the wide sides' choices: what the last picture found at a place
	// isn't taken for what's there now)
	void look_again() { checked.clear(); last = nullptr; }
	// The video RAM a frame is drawn from, if it's a copy that knows its pages (VramPages): base, each 4 KB page's mark
	// as the copy was taken, the copy's own epoch and its tracker's id. A texture whose bytes were hashed from an
	// earlier copy of the same tracker, none of its pages marked since, has the same bytes: the hash kept, not worked
	// out again (every texture's bytes were hashed every frame: half a ms of a fight's). Only for `base` itself (not
	// the overlays' scratch), and never back in time. None (base null): every texture hashed, as ever
	void set_pages(const u8 *base, const u32 *gen, u32 epoch, u64 source) { pg_base = base, pg_gen = gen, pg_epoch = epoch, pg_source = source; }
	u64 hashed = 0, kept = 0;   // (textures hashed and not, for tests)
	u64 decoded = 0;
	// Recoloured as decoded (recolour.h): set before a frame; a change decodes every texture again
	void set_recolours(const TexRecolours &r) { if (r != recolours) { recolours = r; recolour_gen++; } }
	// The textures each frame uses, kept by their texture words while `tap`'s on (Renderer::tapped)
	bool tap = false;
	std::mutex tap_m;
	std::unordered_map<u64, TappedTex> tapped;
private:
	TexRecolours recolours;
	u64 recolour_gen = 0;
	void tap_one(u64 key, u32 tcw, u32 tsp, const Texture &t);
	void recolour(Texture &t);
	std::unordered_map<u64, Texture> map;
	std::unordered_map<u64, const Texture *> checked;   // already validated this frame
	u64 last_key = 0;                    // the last one asked for, this frame (polygons in a row often share one)
	const Texture *last = nullptr;
	std::vector<u32> twx, twy;   // (decoding: a level's twiddled index parts)
	const u8 *pg_base = nullptr;
	const u32 *pg_gen = nullptr;
	u32 pg_epoch = 0;
	u64 pg_source = 0;
	u32 frame = 0, swept = 0;
};

// Draws a Scene into an RGBA image (pvr_raster.cpp)
struct RasterOptions
{
	int threads = 1;
	bool modvols = true;
	int x_offset = 0;     // widescreen: where the game's 640-wide screen starts in the image (game pixels)
	int scale = 1;        // drawing resolution: the game's pixels are scale x scale image pixels
	int aa = 1;           // (the GPU's) antialiasing: drawn aa x aa times larger and averaged down (1: off)
	u32 border = 0;       // what shows where nothing is drawn (the GPU clears to it)
	// (the GPU's only) the picture made opaque as it's copied out, and the sides past the game's 640-wide screen
	// (x_offset) filled with the border; and `defer`: not waited for, the copy out at GpuRaster::finish_one
	bool opaque = false, fill_sides = false, defer = false;
	bool async = false;   // (the GPU's) copied out when drawn, by the GPU's thread: GpuRaster::done
	// (GpuRaster::can_target) an SDL_GPUTexture of the image's size the picture goes to instead of `image` (opaque
	// and its sides filled as asked), for the window to show as it is: no copy to the CPU and back
	void *target = nullptr;

};
void raster(const Scene &sc, const u32 *pvr, const u8 *vram, TexCache &tex, u32 *image, int width, int height,
            const RasterOptions &opt);

// Fog goes over a shadow: the board darkens a polygon's colours where a volume covers it, then fogs it. The rasterizers
// darken the finished pixel, fog and all, so a picture faded out by its fog kept its shadows (the first VF4's Game Over:
// white fog over everything, the loser's shadow left on the words; issue 6). What's lost is the fog's own part,
// fog colour x fog x (1 - shadow scale), and they add it back. Whether a frame has any to add: table fog that isn't
// nothing, over a polygon that takes shadows. VF4_NO_FOG_OVER_SHADOW=1: as before.
bool fog_over_shadows(const Scene &sc, const u32 *pvr);

} // namespace naomi2::rend
