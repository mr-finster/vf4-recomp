#include <chrono>
// The NAOMI 2 Elan's geometry, done on the CPU: instance and projection matrices, lights and light models, global
// material parameters, models, and ICH polygon lists (transform, lighting, near-plane clipping, projection to the
// screen-space triangles the TA would get). Elan modifier volumes become projected volume triangles.
#include "../naomi2/ta.h"
#include "render_scene.h"

#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#if defined(__APPLE__)
#include <pthread.h>
#include <sys/qos.h>
#elif defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#undef near
#undef far
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace naomi2::rend {

std::atomic<bool> soft_highlights{false};

namespace {

struct V3 { float x, y, z; };
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 normalize(V3 a)
{
	float l = std::sqrt(dot(a, a));
	return l > 0 ? V3{a.x / l, a.y / l, a.z / l} : a;
}

void unpack(float *to, u32 c)   // ARGB word to RGBA 0..1
{
	to[0] = ((c >> 16) & 255) / 255.f;
	to[1] = ((c >> 8) & 255) / 255.f;
	to[2] = (c & 255) / 255.f;
	to[3] = (c >> 24) / 255.f;
}
float clamp01(float f) { return std::min(1.f, std::max(0.f, f)); }
// Highlights: Soft (soft_highlights): up to 0.8 as it is, then a curve that meets white only far past it
float soft01(float f)
{
	if (f <= 0.8f) return std::max(0.f, f);
	return 0.8f + 0.2f * (1 - std::exp(-(f - 0.8f) / 0.2f));
}
float f16f(u16 v) { u32 z = (u32)v << 16; float f; memcpy(&f, &z, 4); return f; }
float dir_comp(u32 hi8, u32 lo4) { return (float)(((int)(int8_t)hi8 << 4) | (int)lo4) / 2047.f; }

// The Elan's light set as the reference's shader sees it
struct N2Light
{
	bool parallel = true;
	float col[3] = {};
	V3 dir{}, pos{};
	V3 ndir{};   // dir normalised (parallel lights), once per light rather than per vertex
	int routing = 0, dmode = 0, smode = 0;
	bool diffuse[2] = {}, specular[2] = {};
	float dist_a = 1, dist_b = 0, ang_a = 1, ang_b = 0;
	int dattn = 0;
};
struct N2Model
{
	N2Light lights[16];
	int count = 0;
	float amb_base[2][3] = {}, amb_offs[2][3] = {};
	bool amb_mat_base[2] = {}, amb_mat_offs[2] = {};
	bool base_over = false;
};

// One vertex of an ICH list on its way: view space position, normal, colours, uv
struct EV
{
	float vx, vy, vz;
	float nx, ny, nz;
	float u, v;
	float col[4], spc[4];
};

} // namespace

struct SceneBuilder::LightSet
{
	N2Model m;
};

void SceneBuilder::elan_reset()
{
	have_matrix = false;
	gmp = nullptr;
	light_model = nullptr;
	for (auto &l : lights) l = nullptr;
	lights_dirty = true;
}

void SceneBuilder::build_lights()
{
	if (light_cache.size() != sizeof(LightSet))
		light_cache.assign(sizeof(LightSet), 0);
	N2Model &m = reinterpret_cast<LightSet *>(light_cache.data())->m;
	m = N2Model{};
	lights_dirty = false;
	struct Snap { SceneBuilder *b; N2Model &m; ~Snap() {   // kept for the deferred lighting (finish)
		size_t at = b->models.size();
		b->models.resize(at + sizeof(N2Model));
		memcpy(b->models.data() + at, &m, sizeof(N2Model));
		b->model_no = (int)(at / sizeof(N2Model));
	} } snap{this, m};
	if (!light_model)
		return;   // the reference then uses an all-zero light model
	const u8 *lm = light_model;
	u32 w = rd32(lm + 4);
	m.amb_mat_base[0] = (w >> 5) & 1;
	m.amb_mat_offs[0] = (w >> 6) & 1;
	m.amb_mat_base[1] = (w >> 7) & 1;
	m.amb_mat_offs[1] = (w >> 8) & 1;
	m.base_over = (w >> 9) & 1;
	u16 dmask[2] = {(u16)rd32(lm + 8), (u16)rd32(lm + 20)};
	u16 smask[2] = {(u16)(rd32(lm + 8) >> 16), (u16)(rd32(lm + 20) >> 16)};
	float tmp[4];
	unpack(tmp, rd32(lm + 12)); memcpy(m.amb_base[0], tmp, 12);
	unpack(tmp, rd32(lm + 16)); memcpy(m.amb_offs[0], tmp, 12);
	unpack(tmp, rd32(lm + 24)); memcpy(m.amb_base[1], tmp, 12);
	unpack(tmp, rd32(lm + 28)); memcpy(m.amb_offs[1], tmp, 12);
	for (int i = 0; i < 16; i++)
	{
		N2Light L;
		for (int vol = 0; vol < 2; vol++)
		{
			L.diffuse[vol] = (dmask[vol] >> i) & 1;
			L.specular[vol] = (smask[vol] >> i) & 1;
		}
		if (!L.diffuse[0] && !L.specular[0] && !L.diffuse[1] && !L.specular[1])
			continue;
		const u8 *p = lights[i];
		if (!p)
			continue;
		u32 pcw = rd32(p), w1 = rd32(p + 4), w2 = rd32(p + 8);
		L.col[0] = ((w1 >> 24) & 255) / 255.f;
		L.col[1] = ((w1 >> 16) & 255) / 255.f;
		L.col[2] = ((w1 >> 8) & 255) / 255.f;
		L.routing = (w2 >> 24) & 15;
		// direction, negated (toward the light)
		V3 d{dir_comp((w2 >> 16) & 255, (pcw >> 16) & 15), dir_comp((w2 >> 8) & 255, (pcw >> 4) & 15),
		     dir_comp(w2 & 255, pcw & 15)};
		L.dir = {-d.x, -d.y, -d.z};
		if (view_fix)   // (the free camera: the lights stay where they were in the world)
		{
			const float *F = view_fix;
			const V3 o = L.dir;
			L.dir = {F[0] * o.x + F[4] * o.y + F[8] * o.z, F[1] * o.x + F[5] * o.y + F[9] * o.z, F[2] * o.x + F[6] * o.y + F[10] * o.z};
		}
		L.ndir = normalize(L.dir);
		if ((pcw >> 20) & 1)
		{
			L.parallel = true;
			L.dmode = (w2 >> 28) & 3;
			L.smode = 0;
		}
		else
		{
			L.dmode = (w1 >> 5) & 7;
			L.smode = (w2 >> 28) & 3;
			float px = rdf(p + 12), py = rdf(p + 16), pz = rdf(p + 20);
			u16 da = (u16)rd32(p + 24), db = (u16)(rd32(p + 24) >> 16);
			u16 aa = (u16)rd32(p + 28), ab = (u16)(rd32(p + 28) >> 16);
			if (px == 0 && py == 0 && pz == 0 && da == 0 && db == 0 && aa == 0 && ab == 0)
				L.parallel = true;
			else
			{
				L.parallel = false;
				L.pos = {px, py, pz};
				if (view_fix)
				{
					const float *F = view_fix;
					L.pos = {F[0] * px + F[4] * py + F[8] * pz + F[12], F[1] * px + F[5] * py + F[9] * pz + F[13], F[2] * px + F[6] * py + F[10] * pz + F[14]};
				}
				L.dattn = (w2 >> 31) & 1;
				L.dist_a = f16f(da);
				L.dist_b = f16f(db);
				L.ang_a = f16f(aa);
				L.ang_b = f16f(ab);
			}
		}
		m.lights[m.count++] = L;
	}
}

namespace {

// The reference's per-vertex lighting (its Naomi 2 vertex shader), for one volume
// (one copy, called from both the build and the deferred lighting: the same sums, rounded the same, either way)
__attribute__((noinline)) void light_vertex(const N2Model &m, float *base, float *offs, int vol, V3 pos, V3 n, float gloss)
{
	V3 diffuse{0, 0, 0}, specular{0, 0, 0};
	float dalpha = 0, salpha = 0;
	const bool soft = soft_highlights.load(std::memory_order_relaxed);
	const float shine = soft ? 0.5f : 1.f;   // (Highlights: Soft halves the lights' shine)
	V3 pn = normalize(pos);
	float dn = dot(pn, n);
	V3 refl{pn.x - 2 * dn * n.x, pn.y - 2 * dn * n.y, pn.z - 2 * dn * n.z};
	for (int i = 0; i < m.count; i++)
	{
		const N2Light &L = m.lights[i];
		if (!L.diffuse[vol] && !L.specular[vol])
			continue;   // lights nothing on this volume
		V3 ldir;
		float lc[3] = {L.col[0], L.col[1], L.col[2]};
		if (L.parallel)
			ldir = L.ndir;
		else
		{
			V3 tl = L.pos - pos;
			ldir = normalize(tl);
			if (L.dist_a != 1 || L.dist_b != 0)
			{
				float dist = std::sqrt(dot(tl, tl));
				if (L.dattn == 0)
					dist = 1 / dist;
				float k = clamp01(L.dist_b * dist + L.dist_a);
				lc[0] *= k; lc[1] *= k; lc[2] *= k;
			}
			if (L.ang_a != 1 || L.ang_b != 0)
			{
				// (past 90 degrees too, c to 2: the first VF4's dojo has a lamp in its sunny rounds, 5.28 - 3.09 c, aimed up,
				// dark in the 45 degrees under it and full from 67 on. Held at 1 there, as the reference has it, it lit the
				// floor under it as well, near white where the arcade's is wood (GitHub issue 22, 16 Dec))
				float c = 1 - dot(ldir, L.dir);
				float k = clamp01(c * L.ang_b + L.ang_a);
				lc[0] *= k; lc[1] *= k; lc[2] *= k;
			}
		}
		if (L.diffuse[vol])
		{
			float f = (L.routing & 8) ? -2.f : 2.f;
			if (L.dmode == 0)
				f *= std::max(dot(n, ldir), 0.f);
			else if (L.dmode == 1)
				f *= std::fabs(dot(n, ldir));
			if (L.routing & 4)
				dalpha += lc[0] * f;
			else if ((L.routing & 2) == 0)
			{
				diffuse.x += lc[0] * f * base[0]; diffuse.y += lc[1] * f * base[1]; diffuse.z += lc[2] * f * base[2];
			}
			else
			{
				specular.x += lc[0] * f * base[0]; specular.y += lc[1] * f * base[1]; specular.z += lc[2] * f * base[2];
			}
		}
		if (L.specular[vol])
		{
			float f = (L.routing & 8) ? -2.f : 2.f;
			// pow(0, g) is 0 for g > 0: most vertices face away from a light, so skip the pow there
			auto spow = [gloss](float b) { return b == 0 && gloss > 0 ? 0.f : clamp01(std::pow(b, gloss)); };
			if (L.smode == 0)
				f *= spow(std::max(dot(ldir, refl), 0.f));
			else if (L.smode == 1)
				f *= spow(std::fabs(dot(ldir, refl)));
			if (L.routing & 4)
				salpha += lc[0] * f;
			else if ((L.routing & 1) == 0)
			{
				diffuse.x += lc[0] * f * offs[0]; diffuse.y += lc[1] * f * offs[1]; diffuse.z += lc[2] * f * offs[2];
			}
			else
			{
				f *= shine;
				specular.x += lc[0] * f * offs[0]; specular.y += lc[1] * f * offs[1]; specular.z += lc[2] * f * offs[2];
			}
		}
	}
	const float *ab = m.amb_base[vol], *ao = m.amb_offs[vol];
	if (m.amb_mat_base[vol])
		diffuse.x += ab[0] * base[0], diffuse.y += ab[1] * base[1], diffuse.z += ab[2] * base[2];
	else
		diffuse.x += ab[0], diffuse.y += ab[1], diffuse.z += ab[2];
	if (m.amb_mat_offs[vol])
		specular.x += ao[0] * offs[0], specular.y += ao[1] * offs[1], specular.z += ao[2] * offs[2];
	else
		specular.x += ao[0], specular.y += ao[1], specular.z += ao[2];
	base[0] = diffuse.x; base[1] = diffuse.y; base[2] = diffuse.z;
	offs[0] = specular.x; offs[1] = specular.y; offs[2] = specular.z;
	base[3] += dalpha;
	offs[3] += salpha;
	if (m.base_over)
		for (int k = 0; k < 4; k++)
			offs[k] += std::max(base[k] - 1.f, 0.f) * (k < 3 ? shine : 1.f);
	for (int k = 0; k < 4; k++)
	{
		base[k] = soft && k < 3 ? soft01(base[k]) : clamp01(base[k]);
		offs[k] = clamp01(offs[k]);
	}
}

float gloss_coef(u32 frac, u32 exp) { return std::pow(2.f, (float)exp - 1.f) * (1 + (float)frac / 32); }

// A light set as shaders/raster.vert reads it (LIGHT_SET_FLOATS): the first volume's lights only (the second isn't
// drawn), in the order light_vertex goes through them
void pack_light_set(const N2Model &m, float *o)
{
	std::fill(o, o + LIGHT_SET_FLOATS, 0.f);
	int n = 0;
	for (int i = 0; i < m.count; i++)
	{
		const N2Light &L = m.lights[i];
		if (!L.diffuse[0] && !L.specular[0]) continue;
		float *q = o + 16 + 20 * n++;
		q[0] = L.col[0], q[1] = L.col[1], q[2] = L.col[2], q[3] = (float)L.routing;
		q[4] = L.ndir.x, q[5] = L.ndir.y, q[6] = L.ndir.z, q[7] = (float)L.dmode;
		q[8] = L.pos.x, q[9] = L.pos.y, q[10] = L.pos.z, q[11] = (float)L.smode;
		q[12] = L.dir.x, q[13] = L.dir.y, q[14] = L.dir.z;
		q[15] = (float)((L.parallel ? 1 : 0) | (L.diffuse[0] ? 2 : 0) | (L.specular[0] ? 4 : 0) | (L.dattn ? 8 : 0));
		q[16] = L.dist_a, q[17] = L.dist_b, q[18] = L.ang_a, q[19] = L.ang_b;
	}
	o[0] = (float)n, o[1] = m.base_over ? 1.f : 0.f, o[2] = m.amb_mat_base[0] ? 1.f : 0.f, o[3] = m.amb_mat_offs[0] ? 1.f : 0.f;
	o[4] = m.amb_base[0][0], o[5] = m.amb_base[0][1], o[6] = m.amb_base[0][2];
	o[8] = m.amb_offs[0][0], o[9] = m.amb_offs[0][1], o[10] = m.amb_offs[0][2];
}

// The deferred lighting's helpers: threads kept from frame to frame (starting three a frame cost more than some
// frames' lighting), one set for each thread that draws (the player's, the Customize preview's: never shared)
class Pool
{
public:
	~Pool()
	{
		{
			std::lock_guard<std::mutex> g(m);
			quit = true;
		}
		wake.notify_all();
		for (std::thread &t : th) t.join();
	}
	// The helpers ended now, by the thread they're for, before it ends (thread_pool_end below); run() starts them again
	void end()
	{
		{
			std::lock_guard<std::mutex> g(m);
			quit = true;
		}
		wake.notify_all();
		for (std::thread &t : th) t.join();
		th.clear();
		std::lock_guard<std::mutex> g(m);
		quit = false;
	}
	// f over [0, n) by `parts` threads (the calling thread one of them); returns when all is done. The work is cut in
	// small slices taken in turn, the calling thread taking them too, so a helper slow to wake or kept off a core (a
	// busy computer) costs a slice at most, not a quarter of the frame's lighting waited for
	void run(int parts, size_t n, const std::function<void(size_t, size_t)> &f, int want_slices = 0)
	{
		while ((int)th.size() < parts - 1) th.emplace_back([this] { loop(); });
#ifdef _WIN32
		const int as = GetThreadPriority(GetCurrentThread());   // (the helpers at the priority of the thread they're for: it waits for them)
#endif
		std::unique_lock<std::mutex> g(m);
#ifdef _WIN32
		priority = as;
#endif
		work = &f;
		count = n;
		slices = want_slices > 0 ? want_slices : (int)std::min<size_t>((size_t)parts * 4, std::max<size_t>((size_t)parts, n / 512));
		next = 0;
		left = slices;
		gen++;
		g.unlock();
		wake.notify_all();
		g.lock();
		take(g);
		finished.wait(g, [this] { return left == 0; });
		work = nullptr;
	}

private:
	std::vector<std::thread> th;
	std::mutex m;
	std::condition_variable wake, finished;
	const std::function<void(size_t, size_t)> *work = nullptr;
	size_t count = 0;
	int slices = 0, next = 0, left = 0;
	unsigned long long gen = 0;
	bool quit = false;
#ifdef _WIN32
	int priority = 0;
#endif
	void loop()
	{
#if defined(__APPLE__)
		pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);   // (as the drawing thread: the fast cores)
#endif
		unsigned long long seen = 0;
		std::unique_lock<std::mutex> g(m);
		for (;;)
		{
			wake.wait(g, [&] { return quit || gen != seen; });
			if (quit) return;
			seen = gen;
#ifdef _WIN32
			if (static thread_local int mine = 0; mine != priority) SetThreadPriority(GetCurrentThread(), mine = priority);
#endif
			take(g);
		}
	}
	// (the slices not taken yet, one at a time; m held)
	void take(std::unique_lock<std::mutex> &g)
	{
		while (next < slices)
		{
			const int i = next++;
			const auto *f = work;
			const size_t n = count, parts = (size_t)slices;
			g.unlock();
			(*f)(n * (size_t)i / parts, n * (size_t)(i + 1) / parts);
			g.lock();
			if (--left == 0) finished.notify_all();
		}
	}
};

// The helpers, kept from frame to frame: one set for each thread that draws (the player's, the Customize preview's)
Pool &pool_here()
{
	static thread_local Pool pool;
	return pool;
}

} // namespace

// A drawing thread's helpers ended before the thread itself ends. Left to the thread's own end they are joined by a
// thread_local's destructor, which on Windows runs while the thread is being taken down, and there waiting for
// another thread to end never returns: a Customize board's thread never ended, and the game froze at the next thing
// that needed what it held (rc3 and rc4 on Windows: "Not Responding" after Customize, with nothing in the log;
// reproduced under Wine, 14 Dec: "preview end: drained", then nothing)
void thread_pool_end() { pool_here().end(); }
void helpers_run(int threads, size_t n, const std::function<void(size_t, size_t)> &f, int slices) { pool_here().run(threads, n, f, slices); }

// A model's vertex list made into vertices and triangles (ich's batch): what it takes from the Elan's state then,
// and what it makes, numbered from 0 (joined in run_batches)
struct SceneBuilder::Batch
{
	const u8 *vtx;
	u32 vsz, count, flags;
	bool has_uv, has_rgb, need_clip, bump, env_any, env[2], constant[2];
	bool have_matrix, has_M, has_fix, gmp, two_volume, texture, tweened;
	float gloss[2], M[16], nm[9], fix[16], env_u, env_v, near_plane, proj[4], gd0[4], gs0[4];
	u32 sel, model, poly;
	u16 proj_no;
	int list;
	const float *from;
	size_t rec;      // (smooth motion: where its vertices are kept in record's, SIZE_MAX none)
	size_t at;       // its triangles' place in sc.tris[list]
	std::vector<Vert> verts;
	std::vector<Tri> tris;
	std::vector<LightJob> jobs;
	std::vector<Tween::V> tween;
};

std::vector<SceneBuilder::Batch> &SceneBuilder::batch_list()
{
	static thread_local std::vector<Batch> v;
	return v;
}

// The batches' lists, kept from frame to frame emptied (a fight's frame makes hundreds of batches: their lists were
// allocated and freed every frame, about a sixth of the helpers' time)
namespace {
template <class B> struct BatchBufs
{
	decltype(B::verts) verts;
	decltype(B::tris) tris;
	decltype(B::jobs) jobs;
	decltype(B::tween) tween;
};
template <class T> std::vector<T> &spare_buffers()   // (named from SceneBuilder's own: its Batch is private)
{
	static thread_local std::vector<T> v;
	return v;
}
} // namespace

void SceneBuilder::batch_buffers(Batch &b)
{
	auto &sp = spare_buffers<BatchBufs<Batch>>();
	if (sp.empty()) return;
	auto &f = sp.back();
	b.verts = std::move(f.verts), b.tris = std::move(f.tris), b.jobs = std::move(f.jobs), b.tween = std::move(f.tween);
	sp.pop_back();
}

void SceneBuilder::drop_batches()
{
	auto &sp = spare_buffers<BatchBufs<Batch>>();
	for (Batch &b : batch_list())
	{
		b.verts.clear(), b.tris.clear(), b.jobs.clear(), b.tween.clear();
		sp.push_back({std::move(b.verts), std::move(b.tris), std::move(b.jobs), std::move(b.tween)});
	}
	batch_list().clear();
}

// The stream's batches run (on the helpers when there are many) and joined: their vertices after the scene's, and
// their triangles each in its place among the plain TA's in its list
void SceneBuilder::run_batches()
{
	std::vector<Batch> &bs = batch_list();
	if (bs.empty()) return;
	auto run = [&](size_t a, size_t b) { for (size_t i = a; i < b; i++) run_batch(bs[i]); };
	if (bs.size() < 16 || threads < 2) run(0, bs.size());
	else pool_here().run(threads, bs.size(), run, (int)std::min<size_t>(64, bs.size() / 4));
	// where each batch's vertices, lighting jobs, in-between vertices and triangles go; then copied there, on the
	// helpers too
	struct At { u32 vert; size_t job, tw, tri; };
	static thread_local std::vector<At> at_kept;
	std::vector<At> &at = at_kept;   // (a reference: the helpers' lambda must see this thread's, not their own)
	at.resize(bs.size());
	size_t nv = sc.verts.size(), nj = jobs.size(), nt = tween ? tween->verts.size() : 0;
	size_t added[5] = {}, tris_before[5];
	for (int l = 0; l < 5; l++) tris_before[l] = sc.tris[l].size();
	for (size_t i = 0; i < bs.size(); i++)
	{
		const Batch &b = bs[i];
		at[i] = {(u32)nv, nj, nt, b.at + added[b.list]};
		nv += b.verts.size(), nj += b.jobs.size(), nt += b.tween.size();
		added[b.list] += b.tris.size();
	}
	// (the plain TA's triangles moved up past the batches' put before them, from the end down)
	for (int l = 0; l < 5; l++)
	{
		if (!added[l]) continue;
		std::vector<Tri> &dst = sc.tris[l];
		dst.resize(tris_before[l] + added[l]);
		// (a plain triangle k goes after the batches placed at k or before it: from the end down, the batches placed
		// after k taken off its shift as k passes them)
		size_t shift = added[l], i = bs.size();
		for (size_t k = tris_before[l]; k-- > 0 && shift;)
		{
			while (i > 0 && (bs[i - 1].list != l || bs[i - 1].at > k))
			{
				if (bs[i - 1].list == l) shift -= bs[i - 1].tris.size();
				i--;
			}
			dst[k + shift] = dst[k];
		}
	}
	sc.elan_from = (u32)sc.verts.size(), sc.elan_to = (u32)nv;   // (the TA's own are all in by now: the stream's end)
	sc.verts.resize(nv);
	jobs.resize(nj);
	if (tween) tween->verts.resize(nt);
	auto copy = [&](size_t a, size_t e) {
		for (size_t i = a; i < e; i++)
		{
			const Batch &b = bs[i];
			const At &o = at[i];
			std::copy(b.verts.begin(), b.verts.end(), sc.verts.begin() + o.vert);
			for (size_t k = 0; k < b.jobs.size(); k++) { LightJob j = b.jobs[k]; j.vert += o.vert; jobs[o.job + k] = j; }
			if (tween)
				for (size_t k = 0; k < b.tween.size(); k++) { Tween::V v = b.tween[k]; v.vert += o.vert; tween->verts[o.tw + k] = v; }
			Tri *t = sc.tris[b.list].data() + o.tri;
			for (Tri x : b.tris) { x.v[0] += o.vert, x.v[1] += o.vert, x.v[2] += o.vert; *t++ = x; }
		}
	};
	if (bs.size() < 16 || threads < 2) copy(0, bs.size());
	else pool_here().run(threads, bs.size(), copy, (int)std::min<size_t>(64, bs.size() / 4));
	drop_batches();
}

void SceneBuilder::elan_stream(const u8 *data, size_t size)
{
	drop_batches();
	elan_reset();
	size_t i = 0;
	while (i + 5 <= size)
	{
		u8 kind = data[i];
		u32 n = rd32(data + i + 1);
		const u8 *p = data + i + 5;
		i += 5 + n;
		if (i > size)
			break;
		bool port = kind & Ta::E_FROM_PORT;
		switch (kind & 0x7F)
		{
		case Ta::E_TA:
			ta_stream(p, n);
			break;
		case Ta::E_COMMAND:
			elan_command(p, n, port);
			break;
		case Ta::E_MODEL_BEGIN:
		{
			u32 pcw = rd32(p), param = rd32(p + 4);
			cull_reversed = ((param >> 27) & 1) == 0;
			tileclip = (tileclip & 0x0FFFFFFF) | ((pcw >> 16) & 3) << 28;
			open_volume = (param >> 28) & 1;
			shadowed_volume = (pcw >> 7) & 1;
			model_tsp = rd32(p + 8);
			break;
		}
		case Ta::E_MODEL_END:
			cull_reversed = false;
			open_volume = false;
			shadowed_volume = false;
			model_tsp = 0;
			break;
		}
	}
	run_batches();
}

void SceneBuilder::elan_command(const u8 *p, u32 n, bool port)
{
	if (n < 32)
		return;
	u32 pcw = rd32(p);
	switch ((pcw >> 8) & 0xF)
	{
	case 3:   // projection
		persist.proj[0] = rdf(p + 8);
		persist.proj[1] = rdf(p + 12);
		persist.proj[2] = rdf(p + 16);
		persist.proj[3] = rdf(p + 20);
		break;
	case 4:   // instance matrix, light model or light
	{
		u32 id1 = rd32(p + 4), id2 = rd32(p + 8);
		if (id1 == 0xF && id2 == 0x7F)
		{
			if (port || n < 160)
			{
				have_matrix = false;   // the reference keeps no state for commands sent through the port
				break;
			}
			auto f = [&](int off) { return rdf(p + off); };
			float tm00 = f(104), tm01 = f(108), tm02 = f(112), tm10 = f(116), tm11 = f(120), tm12 = f(124);
			float tm20 = f(128), tm21 = f(132), tm22 = f(136), tm30 = f(140), tm31 = f(144), tm32 = f(148);
			float m[16] = {-tm00, tm01, -tm02, 0, -tm10, tm11, -tm12, 0, -tm20, tm21, -tm22, 0, -tm30, tm31, -tm32, 1};
			memcpy(mv, m, sizeof m);
			float lm00 = f(40), lm10 = f(44), lm20 = f(48), lm01 = f(52), lm11 = f(56), lm21 = f(60);
			float lm02 = f(64), lm12 = f(68), lm22 = f(72);
			float q[9] = {lm00, lm01, lm02, lm10, lm11, lm12, lm20, lm21, lm22};
			memcpy(nm, q, sizeof q);
			if (view_fix)
			{
				const float *F = view_fix;
				float a[16], b[9];
				for (int c = 0; c < 4; c++)
					for (int r = 0; r < 4; r++)
						a[c * 4 + r] = F[r] * mv[c * 4] + F[4 + r] * mv[c * 4 + 1] + F[8 + r] * mv[c * 4 + 2] + F[12 + r] * mv[c * 4 + 3];
				for (int c = 0; c < 3; c++)
					for (int r = 0; r < 3; r++)
						b[c * 3 + r] = F[r] * nm[c * 3] + F[4 + r] * nm[c * 3 + 1] + F[8 + r] * nm[c * 3 + 2];
				memcpy(mv, a, sizeof a);
				memcpy(nm, b, sizeof b);
			}
			near_plane = f(100);
			far_plane = f(152);
			env_u = f(36);
			env_v = f(76);
			have_matrix = true;
			break;
		}
		lights_dirty = true;
		if (id1 & 0x10)
			light_model = port ? nullptr : p;
		else
			lights[id1 & 15] = port ? nullptr : p;
		break;
	}
	case 5:   // global material parameters
		gmp = (port || n < 64) ? nullptr : p;
		break;
	case 7:
		ich(p, n);
		break;
	case 0xE:   // register wait: the end of a list resets the Elan's state
	{
		u32 off = rd32(p + 4), mask = rd32(p + 12);
		if (off != 0xFFFFFFFF && (mask == 0x80 || mask == 0x100 || mask == 0x200 || mask == 0x400 || mask == 0x200000))
			elan_reset();
		break;
	}
	default:
		break;
	}
}


void SceneBuilder::ich(const u8 *p, u32 n)
{
	u32 pcw = rd32(p), flags = rd32(p + 24), count = rd32(p + 28);
	u32 vsz = flags == 0x02 ? 16 : flags == 0x0A ? 24 : flags == 0x0E ? 40 : flags == 0x42 ? 24 : flags == 0x4A ? 32
		: flags == 0x10A ? 40 : 0;
	if (vsz == 0 || flags == 0x0E || 32 + (u64)vsz * count > n || count == 0)
		return;
	const u8 *vtx = p + 32;
	bool has_uv = flags == 0x0A || flags == 0x4A || flags == 0x10A;
	bool has_rgb = flags == 0x42 || flags == 0x4A;
	// (no stage behind them: no breath in its cold either, the snowy stages' puff at the mouth; the owner's word, 25 Dec. One
	// square card, with the same words for every fighter in Evolution and Final Tuned, that nothing they wear has)
	if (hide.on && hide.alone && count == 4 && rd32(p + 8) == 0x9400246D && rd32(p + 4) == 0x93800000) return;
	if (hide.on && have_matrix)   // (left out where it stands: a small list's box's middle, across the floor in view space)
	{
		float mn[3] = {1e38f, 1e38f, 1e38f}, mx[3] = {-1e38f, -1e38f, -1e38f};
		for (u32 i = 0; i < count; i++)
			for (int k = 0; k < 3; k++)
			{
				const float c = rdf(vtx + i * vsz + 4 + k * 4);
				mn[k] = std::min(mn[k], c);
				mx[k] = std::max(mx[k], c);
			}
		const float x = (mn[0] + mx[0]) / 2, y = (mn[1] + mx[1]) / 2, z = (mn[2] + mx[2]) / 2;
		const float vx = mv[0] * x + mv[4] * y + mv[8] * z + mv[12], vz = mv[2] * x + mv[6] * y + mv[10] * z + mv[14];
		const float size = std::max(mx[0] - mn[0], std::max(mx[1] - mn[1], mx[2] - mn[2]));
		if (size < hide.r && (vx - hide.x) * (vx - hide.x) + (vz - hide.z) * (vz - hide.z) < hide.r * hide.r) return;   // (a body's parts: the floor's pieces are bigger)
		if (hide.alone && (size > 2.2f || (vx - hide.x1) * (vx - hide.x1) + (vz - hide.z1) * (vz - hide.z1) > 1.3f * 1.3f)) return;
	}
	if (flags == 0x02 || flags == 0x0A)
	{
		int lt = cur_list != -1 ? cur_list : (int)((pcw >> 24) & 7);
		if (lt & 1)
		{
			ich_modvol(p, vsz, count);
			return;
		}
	}
	// (smooth motion: the list's key, counted before any culling so the lists alike keep their places; and a second
	// key without the texture's address and palette, tried when the first finds nothing: a texture animated by
	// stepping through pictures, as Final Tuned's forest pond's water every 2 fields, is still the same list. With
	// only the first, every step left the water unmatched, so that in-between drew it where it is now while the
	// banks were halfway: the pond jumped against its banks every other picture, a flicker at its edges.)
	u64 list_key = 0, list_key2 = 0, list_base = 0;
	if (record || blend_from)
	{
		list_key = 0xCBF29CE484222325ull;
		list_key2 = 0x9CE484222325CBF2ull;
		for (u32 w : {count, flags, pcw, rd32(p + 4), rd32(p + 8), rd32(p + 12)})
			list_key = (list_key ^ w) * 0x100000001B3ull;
		for (u32 w : {count, flags, pcw, rd32(p + 4), rd32(p + 8), rd32(p + 12) & 0xF8000000u})
			list_key2 = (list_key2 ^ w) * 0x100000001B3ull;
		list_base = list_key;
		list_key = (list_key ^ list_seen[list_key]++) * 0x100000001B3ull;
		list_key2 = (list_key2 ^ list_seen[list_key2]++) * 0x100000001B3ull;
	}
	const float *M = have_matrix ? mv : view_fix;
	auto to_view = [&](float x, float y, float z, float &vx, float &vy, float &vz) {
		if (!M) { vx = x; vy = y; vz = z; return; }
		vx = M[0] * x + M[4] * y + M[8] * z + M[12];
		vy = M[1] * x + M[5] * y + M[9] * z + M[13];
		vz = M[2] * x + M[6] * y + M[10] * z + M[14];
	};
	// Near and far test on the list's bounding box, as the reference does
	float mn[3] = {1e38f, 1e38f, 1e38f}, mx[3] = {-1e38f, -1e38f, -1e38f};
	for (u32 i = 0; i < count; i++)
	{
		const u8 *v = vtx + i * vsz;
		for (int k = 0; k < 3; k++)
		{
			float c = rdf(v + 4 + k * 4);
			mn[k] = std::min(mn[k], c);
			mx[k] = std::max(mx[k], c);
		}
	}
	float ctr[3], ext[3];
	for (int k = 0; k < 3; k++) { ctr[k] = (mn[k] + mx[k]) / 2; ext[k] = mx[k] - ctr[k]; }
	float cz, cx, cy;
	to_view(ctr[0], ctr[1], ctr[2], cx, cy, cz);
	float ez = M ? std::fabs(M[2] * ext[0]) + std::fabs(M[6] * ext[1]) + std::fabs(M[10] * ext[2]) : ext[2];
	float zmin = cz - ez, zmax = cz + ez;
	if (zmin > -near_plane || (!view_fix && zmax < -far_plane) || std::isnan(cz))
	{
		elan_culled++;
		return;
	}
	bool need_clip = zmax > -near_plane;

	// The polygon state
	Poly pp;
	bool shadow = (pcw >> 7) & 1, volume = (pcw >> 6) & 1;
	pp.isp = rd32(p + 4);
	pp.tsp = rd32(p + 8);
	pp.tcw = rd32(p + 12);
	pp.tsp1 = rd32(p + 16);
	pp.tcw1 = rd32(p + 20);
	pp.texture = flags == 0x10A ? true : has_uv ? ((pcw >> 3) & 1) : false;
	pp.offset = flags == 0x10A ? true : (bool)((pcw >> 2) & 1);
	pp.gouraud = (pcw >> 1) & 1;
	if (lights_dirty)
		build_lights();
	bool env[2] = {false, false}, constant[2] = {false, false};
	float gloss[2] = {0, 0};
	u32 sel = 0;
	if (gmp)
	{
		u32 g = rd32(gmp + 4);
		sel = rd32(gmp + 8);
		gloss[0] = gloss_coef(g & 31, (g >> 5) & 7);
		gloss[1] = gloss_coef((g >> 8) & 31, (g >> 13) & 7);
		constant[0] = (sel >> 9) & 1;
		constant[1] = (sel >> 10) & 1;
		if ((sel >> 11) & 1)
		{
			pp.texture = true;
			pp.offset = false;
			pp.tsp = (pp.tsp | 1u << 20) & ~(1u << 19);   // use alpha, don't ignore texture alpha
			env[0] = true;
		}
		if ((sel >> 12) & 1)
		{
			pp.texture = true;
			pp.offset = false;
			pp.tsp1 = (pp.tsp1 | 1u << 20) & ~(1u << 19);
			env[1] = true;
		}
	}
	pp.tsp ^= model_tsp;
	pp.tsp1 ^= model_tsp;
	bool proj_flip = std::signbit(-persist.proj[0]) == std::signbit(persist.proj[2]);
	pp.isp ^= ((u32)cull_reversed ^ (u32)proj_flip) << 27;
	shadow ^= shadowed_volume;
	pp.shadow = shadow;
	pp.two_volume = shadow && volume;
	if (!(shadow && volume))
	{
		pp.tsp1 = pp.tcw1 = 0xFFFFFFFF;
		gloss[1] = 0;
		constant[1] = false;
	}
	pp.tileclip = tileclip;
	if (cur_list == -1)
		cur_list = 0;
	if (cur_list & 1)
		return;
	pp.list = (u8)cur_list;
	bool env_any = env[0] || env[1];
	bool bump = pp.texture && ((pp.tcw >> 27) & 7) == 4;

	// The vertices: view space, lit
	float gd0[4] = {}, gs0[4] = {};
	if (gmp)
	{
		unpack(gd0, rd32(gmp + 12)); unpack(gs0, rd32(gmp + 16));
	}
	// Smooth motion: this list's key, and its match in the last frame drawn whole
	const float *from = nullptr;
	float *rec = nullptr;
	if (record || blend_from)
	{
		const u64 key = list_key;
		if (record)
		{
			record->index.emplace(key, (u32)record->lists.size());
			record->index.emplace(list_key2, (u32)record->lists.size());
			record->alike.emplace(list_base, (u32)record->lists.size());
			record->lists.push_back({key, (u32)(record->verts.size() / 6), count});
			record->verts.resize(record->verts.size() + 6 * (size_t)count);
			rec = record->verts.data() + record->verts.size() - 6 * (size_t)count;
		}
		// (VF4_MATCHDBG=hex address: how each list textured from there was matched for the in-betweens, to stderr:
		// by its own key, by the second key, or not at all; moved how far against its size)
		static const char *mdbg_env = getenv("VF4_MATCHDBG");
		static const u32 mdbg = mdbg_env ? (u32)strtoul(mdbg_env, nullptr, 16) & 0xFFFFFF : 0xFFFFFFFF;
		const bool mlog = mdbg_env && blend_from && (t < 1 || tween) && (mdbg_env[0] == '*' || ((pp.tcw & 0x1FFFFF) << 3) - mdbg < 0x40000u);   // ("*": every list)   // (anywhere in the 256 KB from there)
		// Lists in the same place as one already matched this frame (layers drawn over each other: the harbour's
		// water, its pale base and the reflection on it) take that one's match, so an in-between moves them alike.
		// Each found its own (by its own key, the second or the nearest alike) and they could differ: the two layers
		// were placed a little apart, the reflection fell behind the base and the depth test hid it, the water pale
		// for that picture whenever the camera moved (the harbour's flicker, turning round in Customize and in fights)
		// (its vertices now, worked out once: the snow of the first VF4's castle, thousands of lists alike, each measured
		// against every other one of the last frame, had them again each time, three times the frame's building with a
		// burst of it on the screen (issue 33, 24 Dec))
		static thread_local std::vector<float> now;
		u64 place = 0;
		bool placed = false;
		if (blend_from && (t < 1 || tween))
		{
			place = 0x6A09E667F3BCC908ull ^ count;
			now.resize(3 * (size_t)count);
			for (u32 i = 0; i < count; i++)
			{
				const u8 *v = vtx + i * vsz;
				float &x = now[3 * i], &y = now[3 * i + 1], &z = now[3 * i + 2];
				to_view(rdf(v + 4), rdf(v + 8), rdf(v + 12), x, y, z);
				for (float c : {x, y, z})
				{
					u32 bits;
					memcpy(&bits, &c, 4);
					place = (place ^ bits) * 0x100000001B3ull;
				}
			}
			if (const auto sp = same_place.find(place); sp != same_place.end())
			{
				from = sp->second;
				placed = true;
				if (mlog) fprintf(stderr, "match tex %06X count %u: in the place of a list before it\n", (pp.tcw & 0x1FFFFF) << 3, count);
			}
		}
		if (blend_from && (t < 1 || tween) && !placed)   // (tween: found for the in-betweens, the frame itself not blended)
		{
			// How far a list of the last frame drawn whole is from this one (the most any vertex moved, squared) and
			// its size
			float depth = 0;   // (the list's distance from the eye now: its vertices' mean -z)
			// (and how far its vertices moved apart from their mean move, squared: a list moved as one piece, a face as the
			// camera swings, ~0; one of particles each born again elsewhere, the Great Wall's rain splashes, as far as they moved:
			// worked out for the match taken, if it moved far)
			auto spread_of = [&](const Motion::List &l) {
				static thread_local std::vector<float> dv;
				dv.resize(3 * (size_t)count);
				const float *f0 = blend_from->verts.data() + 6 * (size_t)l.first;
				float mean[3] = {0, 0, 0}, spread = 0;
				for (u32 i = 0; i < count; i++)
				{
					const float *f = f0 + 6 * i;
					const float dx = now[3 * i] - f[0], dy = now[3 * i + 1] - f[1], dz = now[3 * i + 2] - f[2];
					dv[3 * i] = dx, dv[3 * i + 1] = dy, dv[3 * i + 2] = dz;
					mean[0] += dx / (float)count, mean[1] += dy / (float)count, mean[2] += dz / (float)count;
				}
				for (u32 i = 0; i < count; i++)
				{
					const float ex = dv[3 * i] - mean[0], ey = dv[3 * i + 1] - mean[1], ez = dv[3 * i + 2] - mean[2];
					spread = std::max(spread, ex * ex + ey * ey + ez * ez);
				}
				return spread;
			};
			for (u32 i = 0; i < count; i++) depth += std::fabs(now[3 * i + 2]) / (float)count;
			auto size_of = [&](const Motion::List &l) {
				if (l.size >= 0) return l.size;
				const float *f = blend_from->verts.data() + 6 * (size_t)l.first;
				float lo[3] = {1e38f, 1e38f, 1e38f}, hi[3] = {-1e38f, -1e38f, -1e38f};
				for (u32 i = 0; i < l.count; i++, f += 6)
					for (int k = 0; k < 3; k++) lo[k] = std::min(lo[k], f[k]), hi[k] = std::max(hi[k], f[k]);
				return l.size = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]});
			};
			// (false: some vertex moved further than `most_at_all`, or as far as `under`: not measured to the end)
			auto measure = [&](const Motion::List &l, float &most, float most_at_all = 1e38f, float under = 1e38f) {
				const float *f0 = blend_from->verts.data() + 6 * (size_t)l.first;
				most = 0;
				for (u32 i = 0; i < count; i++)
				{
					const float *f = f0 + 6 * i;
					const float dx = now[3 * i] - f[0], dy = now[3 * i + 1] - f[1], dz = now[3 * i + 2] - f[2];
					most = std::max(most, dx * dx + dy * dy + dz * dz);
					if (most > most_at_all || most >= under) return false;
				}
				return true;
			};
			// (a small list's size for whether it's still itself: at least a tenth of its distance from the eye, 3 Dec.
			// Eyes, eyelids and teeth in a close-up moved three times their own tiny size between frames as the camera
			// swung, weren't blended, and an in-between drew them where they are now while the face around was drawn
			// between: the eyeballs out of their lids for a picture (oneframekill, foops). A cut is told as before)
			auto kept = [&](float size) { return std::max(size, 0.1f * depth); };
			const auto far_from = [](float size) { return size * size * 0.5625f + 1e-6f; };
			const auto far = [&](float most, float size) { return most > far_from(size); };
			int got = -1;
			float most = 0, size = 0;
			auto it = blend_from->index.find(key);
			if (it == blend_from->index.end()) it = blend_from->index.find(list_key2);
			if (it != blend_from->index.end() && blend_from->lists[it->second].count == count)
			{
				got = (int)it->second;
				size = size_of(blend_from->lists[got]);
				measure(blend_from->lists[got], most);
			}
			// Found by its place among the lists alike but moved further than 3/4 of its size, or not found: the
			// nearest of the lists alike, if one is near. The game leaves out lists it judges out of view (the
			// harbour's sea, in patches all alike), and one left out shifted every later one's place: each matched
			// its neighbour of the frame before, and the in-between drew the sea torn between them, the reflection
			// gone to the sky behind for that picture.
			// (its own match moved too far: counted as jumped for telling a cut whatever it takes below, so a camera
			// cut is still told as before; the nearest alike only places it between cuts. Counted as blended, a cut's
			// sea patches each found an alike near enough, the cut went untold, and its in-between drew the sea torn
			// between the two views: caughtagain.mov, 3'34"00)
			const bool own_far = got >= 0 && far(most, size);
			// A stage's piece among others alike that's moved a quarter of its size is looked at too: the Cave's water is
			// tiles 24 apart, 33 across as the camera turns, and those out of view are left out, so one just come into view
			// had its neighbor's place, 24 away and under 3/4 of its size, and was drawn halfway to it for a picture, its
			// edge and the dark under it showing (issue 45). A pillar of the Great Wall's the same, up close for a picture.
			// (Not a fighter's, 2.2 across at most: a kick's shin moves so far, and the other shin's alike. The vote for a cut
			// is as it was)
			const bool stage_piece = got >= 0 && count > 4 && size > 2.2f && size >= 0.1f * depth && most > 0.0625f * size * size;
			std::vector<Motion::Near> *twins = nullptr;
			if (count && (got < 0 || stage_piece || far(most, kept(size))))
			{
				const bool own_near = got >= 0 && !far(most, kept(size));
				const auto [near_at, fresh] = blend_from->near_of.try_emplace(list_base);
				std::vector<Motion::Near> &near = near_at->second;
				twins = &near;
				if (fresh)
				{
					const auto range = blend_from->alike.equal_range(list_base);
					for (auto a = range.first; a != range.second; ++a)
					{
						const Motion::List &l = blend_from->lists[a->second];
						if (l.count != count) continue;
						const float *f = blend_from->verts.data() + 6 * (size_t)l.first;
						near.push_back({f[0], f[1], f[2], size_of(l), a->second});
					}
				}
				int best = -1;
				float best_most = 0, best_size = 0;
				for (const Motion::Near &a : near)
				{
					// (its first vertex alone too far already: most of them)
					const float dx = now[0] - a.x, dy = now[1] - a.y, dz = now[2] - a.z, one = dx * dx + dy * dy + dz * dz, limit = far_from(kept(a.size));
					if (one > 1.0001f * std::min(limit, best < 0 ? 1e37f : best_most) || (int)a.list == got) continue;
					float m;
					if (measure(blend_from->lists[a.list], m, limit, best < 0 ? 1e38f : best_most)) best = (int)a.list, best_most = m, best_size = a.size;
				}
				if (best >= 0 && (!own_near || best_most < most)) got = best, most = best_most, size = best_size;
			}
			// (its nearest now still as far as half the way to the next one alike: another one's, its own not in the last
			// frame. Layers of one piece, in one place, aren't another)
			bool others = false;
			if (twins && got >= 0 && count > 4 && size > 2.2f && size >= 0.1f * depth && most > 0.0625f * size * size)
			{
				const float *const f = blend_from->verts.data() + 6 * (size_t)blend_from->lists[got].first;
				float apart = 1e38f;
				for (const Motion::Near &a : *twins)
				{
					const float dx = f[0] - a.x, dy = f[1] - a.y, dz = f[2] - a.z, one = dx * dx + dy * dy + dz * dz;
					if ((int)a.list != got && one > 0.0625f * size * size) apart = std::min(apart, one);
				}
				others = most > 0.25f * apart;
			}
			if (mlog) fprintf(stderr, "match tex %06X count %u: %s\n", (pp.tcw & 0x1FFFFF) << 3, count,
			                  got < 0 ? "none" : blend_from->index.count(key) && blend_from->index.find(key)->second == (u32)got ? "own key" : "nearest alike or second key");
			if (got >= 0)
			{
				from = blend_from->verts.data() + 6 * (size_t)blend_from->lists[got].first;
				// moved further than 3/4 of its size: counted (CutVotes, render_scene.h); further
				// than three times it (a list that's another now): not blended
				// (a list of 4 vertices or fewer, a particle (the Snow Castle's falling snow, 1,300 of its 3,000 lists): no vote,
				// its flakes each another now were half the frames' "cuts", smooth motion stuttering there on a fast screen)
				if (count > 4)
				{
					const bool jump = own_far || far(most, size), big = size >= 0.1f * depth;
					(jump ? votes.jumped : votes.blended)++;
					if (big) (jump ? votes.big_jumped : votes.big_blended)++;
				}
				if (others || most > kept(size) * kept(size) * 9 + 1e-6f) from = nullptr;
				// (its vertices moved apart further than 3/4 of its size: particles, each another now, not blended: an in-between
				// drew each partway to an unrelated one, a speckle of the Great Wall's rain splashes over the floor)
				else if (const float spread = far(most, size) ? spread_of(blend_from->lists[got]) : 0; far(most, size) && far(spread, size) && spread > 0.95f * most) from = nullptr;   // (as far apart as the most moved: no piece moves so, a limb swung fast turning about its joint, a body at a step)
				if (mlog) fprintf(stderr, "  moved %.2f, size %.2f, depth %.2f%s\n", std::sqrt(most), size, depth, from ? "" : " (not blended)");
			}
		}
		if (blend_from && (t < 1 || tween) && !placed)
			same_place.emplace(place, from);
	}
	// The rest (the vertices, the strips, the near plane's clipping: most of the scene's building) is a batch, run with
	// the others on the helper threads at the stream's end (elan_stream: run_batches) into its own vertices and
	// triangles, joined then in order: the triangles where they'd have been in each list, so the picture is the same
	Batch &bt = batch_list().emplace_back();
	batch_buffers(bt);
	bt.vtx = vtx, bt.vsz = vsz, bt.count = count, bt.flags = flags;
	bt.has_uv = has_uv, bt.has_rgb = has_rgb, bt.need_clip = need_clip, bt.bump = bump, bt.env_any = env_any;
	bt.env[0] = env[0], bt.env[1] = env[1], bt.constant[0] = constant[0], bt.constant[1] = constant[1];
	bt.gloss[0] = gloss[0], bt.gloss[1] = gloss[1];
	bt.have_matrix = have_matrix, bt.has_M = M != nullptr, bt.has_fix = view_fix != nullptr;
	if (M) memcpy(bt.M, M, sizeof bt.M);
	memcpy(bt.nm, nm, sizeof bt.nm);
	if (view_fix) memcpy(bt.fix, view_fix, sizeof bt.fix);
	bt.env_u = env_u, bt.env_v = env_v, bt.near_plane = near_plane;
	memcpy(bt.proj, persist.proj, sizeof bt.proj);
	bt.gmp = gmp != nullptr, bt.sel = sel;
	memcpy(bt.gd0, gd0, sizeof gd0), memcpy(bt.gs0, gs0, sizeof gs0);
	bt.from = from;
	bt.rec = rec ? (size_t)(rec - record->verts.data()) : SIZE_MAX;
	bt.two_volume = pp.two_volume, bt.texture = pp.texture;
	bt.model = (u32)model_no;
	bt.proj_no = tween ? tween->proj_of(persist.proj) : 0;
	bt.tweened = tween != nullptr;
	pp.elan3d = true;
	bt.poly = add_poly(pp);
	elan_polys++;
	bt.list = pp.list;
	bt.at = sc.tris[pp.list].size();
	// A big list (a stage's ground: tens of thousands of vertices, most of a frame's) cut into pieces at its strips'
	// ends, for the helpers to share: no triangle spans two strips (their joins are degenerate, left out) and each
	// strip starts at an even place, so the pieces make the same triangles, in the same order
	constexpr u32 PIECE = 2048;
	if (count > 2 * PIECE)
	{
		std::vector<Batch> &bs = batch_list();
		const Batch whole = bs.back();
		bs.pop_back();
		u32 first = 0;
		for (u32 i = 0; i < count; i++)
		{
			const bool end = rd32(vtx + i * vsz) >> 31;
			if ((end && i + 1 - first >= PIECE) || i + 1 == count)
			{
				Batch &pc = bs.emplace_back(whole);
				batch_buffers(pc);
				pc.vtx = vtx + (size_t)first * vsz;
				pc.count = i + 1 - first;
				if (whole.from) pc.from = whole.from + 6 * (size_t)first;
				if (whole.rec != SIZE_MAX) pc.rec = whole.rec + 6 * (size_t)first;
				first = i + 1;
			}
		}
	}
}

void SceneBuilder::run_batch(Batch &bt) const
{
	const u8 *vtx = bt.vtx;
	const u32 vsz = bt.vsz, count = bt.count, flags = bt.flags;
	const bool has_uv = bt.has_uv, has_rgb = bt.has_rgb, need_clip = bt.need_clip, bump = bt.bump, env_any = bt.env_any;
	const bool *env = bt.env, *constant = bt.constant;
	const float *gloss = bt.gloss, *nm = bt.nm, *gd0 = bt.gd0, *gs0 = bt.gs0;
	const bool have_matrix = bt.have_matrix;
	const float *M = bt.has_M ? bt.M : nullptr, *view_fix = bt.has_fix ? bt.fix : nullptr;
	const float env_u = bt.env_u, env_v = bt.env_v, near_plane = bt.near_plane;
	const bool gmp = bt.gmp;
	const u32 sel = bt.sel;
	const float *from = bt.from;
	float *rec = bt.rec != SIZE_MAX ? record->verts.data() + bt.rec : nullptr;
	const u32 poly = bt.poly;
	const int list = bt.list;
	std::vector<Vert> &verts = bt.verts;
	auto to_view = [&](float x, float y, float z, float &vx, float &vy, float &vz) {
		if (!M) { vx = x; vy = y; vz = z; return; }
		vx = M[0] * x + M[4] * y + M[8] * z + M[12];
		vy = M[1] * x + M[5] * y + M[9] * z + M[13];
		vz = M[2] * x + M[6] * y + M[10] * z + M[14];
	};
	auto emit = [&](u32 a, u32 b, u32 c) {
		if (a == b || b == c || a == c || list < 0 || list > 4 || (list & 1))
			return;
		Tri tr;
		tr.v[0] = a; tr.v[1] = b; tr.v[2] = c;
		tr.poly = poly;
		tr.zkey = tri_zkey(verts[a].z, verts[b].z, verts[c].z);
		bt.tris.push_back(tr);
	};
	static thread_local std::vector<EV> ev;
	ev.resize(count);
	for (u32 i = 0; i < count; i++)
	{
		const u8 *v = vtx + i * vsz;
		EV &e = ev[i];
		u32 hdr = rd32(v);
		float x = rdf(v + 4), y = rdf(v + 8), z = rdf(v + 12);
		to_view(x, y, z, e.vx, e.vy, e.vz);
		float nx = (int8_t)(hdr & 255) / 127.f, ny = (int8_t)((hdr >> 8) & 255) / 127.f, nz = (int8_t)((hdr >> 16) & 255) / 127.f;
		V3 nv;
		if (have_matrix)
			nv = {nm[0] * nx + nm[3] * ny + nm[6] * nz, nm[1] * nx + nm[4] * ny + nm[7] * nz, nm[2] * nx + nm[5] * ny + nm[8] * nz};
		else if (view_fix)
			nv = {view_fix[0] * nx + view_fix[4] * ny + view_fix[8] * nz, view_fix[1] * nx + view_fix[5] * ny + view_fix[9] * nz, view_fix[2] * nx + view_fix[6] * ny + view_fix[10] * nz};
		else
			nv = {nx, ny, nz};
		nv = normalize(nv);
		if (rec)
		{
			float *r = rec + 6 * i;
			r[0] = e.vx; r[1] = e.vy; r[2] = e.vz; r[3] = nv.x; r[4] = nv.y; r[5] = nv.z;
		}
		if (from && t < 1)
		{
			const float *f = from + 6 * i;
			e.vx = f[0] + (e.vx - f[0]) * t;
			e.vy = f[1] + (e.vy - f[1]) * t;
			e.vz = f[2] + (e.vz - f[2]) * t;
			// (the normal blended only when it faces the way it did: a match facing away, a two-sided flag's other side
			// in the same place, turned the normal through nothing and lit that picture as the other side, the Great
			// Wall's flags flashing gold and black in turn under smooth motion)
			if (f[3] * nv.x + f[4] * nv.y + f[5] * nv.z > 0)
				nv = normalize(V3{f[3] + (nv.x - f[3]) * t, f[4] + (nv.y - f[4]) * t, f[5] + (nv.z - f[5]) * t});
		}
		e.nx = nv.x; e.ny = nv.y; e.nz = nv.z;
		if (env_any)
			e.u = env_u, e.v = env_v;
		else if (has_uv)
			e.u = rdf(v + 16), e.v = rdf(v + 20);
		else
			e.u = e.v = 0;
		for (int k = 0; k < 4; k++)
		{
			e.col[k] = 1;
			e.spc[k] = 0;
		}
		if (has_rgb)
		{
			int off = flags == 0x42 ? 16 : 24;
			unpack(e.col, rd32(v + off));
		}
		if (gmp)
		{
			if (sel & 1) memcpy(e.col, gd0, 16);
			if (sel & 2) memcpy(e.spc, gs0, 16);
		}
		// (lit later, on the vertices the strips use, and on those the near plane makes: finish)
		if (env[0])
		{
			e.u = clamp01(e.u + nv.x / 2 + 0.5f);
			e.v = clamp01(e.v + nv.y / 2 + 0.5f);
		}
	}

	// The reference's output strip: strips joined by degenerate triangles, fans turned into strip triangles
	static thread_local std::vector<u32> outs;
	outs.clear();
	bool start = true;
	u32 center = 0, last = 0;
	for (u32 i = 0; i < count; i++)
	{
		u32 hdr = rd32(vtx + i * vsz);
		bool fan = ((hdr >> 29) & 3) == 2;   // strip bit clear, fan bit set
		if (start)
		{
			center = i;
			if (!outs.empty())
			{
				outs.push_back(last);
				outs.push_back(i);
				if (outs.size() & 1)
					outs.push_back(i);
			}
			start = false;
		}
		else if (fan)
		{
			outs.push_back(last);
			outs.push_back(center);
			if (outs.size() & 1)
				outs.push_back(center);
			outs.push_back(center);
			outs.push_back(last);
		}
		outs.push_back(i);
		last = i;
		if (hdr >> 31)
			start = true;
	}

	// Project the vertices in front of the near plane once; clip the triangles that cross it
	const float fx = bt.proj[0], tx = bt.proj[1], fy = bt.proj[2], ty = bt.proj[3];
	auto project = [&](const EV &e, Vert &o) {
		float iw = -1.f / e.vz;
		o.x = -fx * e.vx * iw + tx;
		o.y = fy * e.vy * iw + ty;
		o.z = iw;
		o.u = e.u;
		o.v = e.v;
		memcpy(o.col, e.col, 16);
		memcpy(o.spc, e.spc, 16);
	};
	static thread_local std::vector<u32> vidx;
	vidx.assign(count, 0xFFFFFFFF);
	// Every vertex is lit later, on its own threads (finish), from its position and normal: a vertex the near plane
	// makes too, from the position, normal and colours carried there unlit, as the reference lights the vertices it
	// clips (specular isn't linear, so carrying lit colours left a floor that runs under the camera duller)
	auto light_later = [&](const EV &e, u32 vert) {
		if (bump)
			return;
		LightJob j;
		j.vert = vert;
		j.model = bt.model;
		j.pos[0] = e.vx; j.pos[1] = e.vy; j.pos[2] = e.vz;
		j.n[0] = e.nx; j.n[1] = e.ny; j.n[2] = e.nz;
		j.gloss[0] = gloss[0]; j.gloss[1] = gloss[1];
		j.two = bt.two_volume; j.c0 = constant[0]; j.c1 = constant[1]; j.tex = bt.texture;
		bt.jobs.push_back(j);
	};
	// (tween: a vertex made from the list's i and j, k of the way, as it is now and as it was)
	const u16 proj_no = bt.proj_no;
	auto tween_vert = [&](u32 vert, u32 i, u32 j, float k, bool env_uv) {
		Tween::V tv;
		tv.vert = vert;
		tv.proj = proj_no;
		tv.prev_ok = from != nullptr;
		tv.env = env_uv && env[0];
		tv.eu = env_u, tv.ev = env_v;
		const EV &a = ev[i], &b = ev[j];
		const float na[6] = {a.vx, a.vy, a.vz, a.nx, a.ny, a.nz}, nb[6] = {b.vx, b.vy, b.vz, b.nx, b.ny, b.nz};
		for (int c = 0; c < 6; c++)
		{
			tv.now[c] = na[c] + (nb[c] - na[c]) * k;
			tv.prev[c] = from ? from[6 * i + c] + (from[6 * j + c] - from[6 * i + c]) * k : tv.now[c];
		}
		// (a normal facing away from the one it was matched to: lit as it is now, not turned through nothing, as above)
		if (tv.prev[3] * tv.now[3] + tv.prev[4] * tv.now[4] + tv.prev[5] * tv.now[5] <= 0)
			for (int c = 3; c < 6; c++) tv.prev[c] = tv.now[c];
		bt.tween.push_back(tv);
	};
	auto vert_of = [&](u32 i) {
		if (vidx[i] == 0xFFFFFFFF)
		{
			Vert o{};
			project(ev[i], o);
			verts.push_back(o);
			vidx[i] = (u32)verts.size() - 1;
			light_later(ev[i], vidx[i]);
			if (bt.tweened) tween_vert(vidx[i], i, i, 0, true);
		}
		return vidx[i];
	};
	auto lerp = [](const EV &a, const EV &b, float t) {
		EV r;
		const float *pa = &a.vx, *pb = &b.vx;
		float *pr = &r.vx;
		for (size_t k = 0; k < sizeof(EV) / sizeof(float); k++)
			pr[k] = pa[k] + (pb[k] - pa[k]) * t;
		const V3 n = normalize(V3{r.nx, r.ny, r.nz});   // (the reference's shader normalizes the carried normal)
		r.nx = n.x; r.ny = n.y; r.nz = n.z;
		return r;
	};
	for (size_t k = 0; k + 2 < outs.size(); k++)
	{
		u32 a = outs[k], b = outs[k + 1], c = outs[k + 2];
		if (k & 1)
			std::swap(a, b);
		if (a == b || b == c || a == c)
			continue;
		if (!need_clip)
		{
			emit(vert_of(a), vert_of(b), vert_of(c));
			continue;
		}
		const EV *t3[3] = {&ev[a], &ev[b], &ev[c]};
		const u32 i3[3] = {a, b, c};
		float d[3];
		int inside = 0;
		for (int j = 0; j < 3; j++)
		{
			d[j] = -t3[j]->vz - near_plane;
			inside += d[j] >= 0;
		}
		if (inside == 0)
			continue;
		if (inside == 3)
		{
			emit(vert_of(a), vert_of(b), vert_of(c));
			continue;
		}
		// Clip the triangle to the near plane (keeps winding)
		EV poly_v[4];
		u32 src_i[4], src_j[4];
		float src_k[4];
		int pn = 0;
		for (int j = 0; j < 3; j++)
		{
			int j2 = (j + 1) % 3;
			if (d[j] >= 0)
				src_i[pn] = src_j[pn] = i3[j], src_k[pn] = 0, poly_v[pn++] = *t3[j];
			if ((d[j] >= 0) != (d[j2] >= 0))
			{
				const float k = d[j] / (d[j] - d[j2]);
				src_i[pn] = i3[j], src_j[pn] = i3[j2], src_k[pn] = k;
				poly_v[pn++] = lerp(*t3[j], *t3[j2], k);
			}
		}
		u32 base = (u32)verts.size();
		for (int j = 0; j < pn; j++)
		{
			Vert o{};
			project(poly_v[j], o);
			verts.push_back(o);
			light_later(poly_v[j], base + (u32)j);
			if (bt.tweened) tween_vert(base + (u32)j, src_i[j], src_j[j], src_k[j], false);
		}
		for (int j = 1; j + 1 < pn; j++)
			emit(base, base + j, base + j + 1);
	}
}


// An Elan modifier volume: triangles of the strips, transformed and projected (z kept in front of the eye)
void SceneBuilder::ich_modvol(const u8 *p, u32 vsz, u32 count)
{
	u32 pcw = rd32(p);
	if (cur_list == -1)
		cur_list = (int)((pcw >> 24) & 7);
	if (!(cur_list & 1))
		return;
	ModVol mvp;
	mvp.isp = rd32(p + 4);
	if (!open_volume)
		mvp.isp &= ~(3u << 27);
	mvp.last = (pcw >> 6) & 1;
	mvp.isp = (mvp.isp & ~(7u << 29)) | (((mvp.isp >> 29) & 3) << 29);
	mvp.first = (u32)sc.mvtris.size();
	const float *M = have_matrix ? mv : view_fix;
	const float fx = persist.proj[0], tx = persist.proj[1], fy = persist.proj[2], ty = persist.proj[3];
	// each vertex in view space once (smooth motion: kept, and blended as a polygon list's are)
	static thread_local std::vector<float> vv;
	vv.resize(3 * (size_t)count);
	const float *mf = nullptr;   // (tween: the list as the last frame drawn whole had it, where it's to be blended)
	for (u32 i = 0; i < count; i++)
	{
		const u8 *v = p + 32 + i * vsz;
		float x = rdf(v + 4), y = rdf(v + 8), z = rdf(v + 12), vx = x, vy = y, vz = z;
		if (M)
		{
			vx = M[0] * x + M[4] * y + M[8] * z + M[12];
			vy = M[1] * x + M[5] * y + M[9] * z + M[13];
			vz = M[2] * x + M[6] * y + M[10] * z + M[14];
		}
		vv[3 * i] = vx; vv[3 * i + 1] = vy; vv[3 * i + 2] = vz;
	}
	if (record || blend_from)
	{
		u64 key = 0x84222325CBF29CE4ull;   // (another start than the polygon lists')
		for (u32 w : {count, pcw, rd32(p + 4)})
			key = (key ^ w) * 0x100000001B3ull;
		key = (key ^ list_seen[key]++) * 0x100000001B3ull;
		if (record)
		{
			record->index.emplace(key, (u32)record->lists.size());
			record->lists.push_back({key, (u32)(record->verts.size() / 6), count});
			for (u32 i = 0; i < count; i++)
				record->verts.insert(record->verts.end(), {vv[3 * i], vv[3 * i + 1], vv[3 * i + 2], 0.f, 0.f, 0.f});
		}
		if (blend_from && (t < 1 || tween))
			if (auto it = blend_from->index.find(key); it != blend_from->index.end() && blend_from->lists[it->second].count == count)
			{
				const float *f = blend_from->verts.data() + 6 * (size_t)blend_from->lists[it->second].first;
				float lo[3] = {1e38f, 1e38f, 1e38f}, hi[3] = {-1e38f, -1e38f, -1e38f}, most = 0;
				for (u32 i = 0; i < count; i++)
					for (int k = 0; k < 3; k++)
					{
						lo[k] = std::min(lo[k], f[6 * i + k]), hi[k] = std::max(hi[k], f[6 * i + k]);
						const float d = vv[3 * i + k] - f[6 * i + k];
						most = std::max(most, d * d);
					}
				const float size = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]});
				if (most * 3 <= size * size * 9 + 1e-6f)   // (moved no more than three times its size)
				{
					mf = f;
					if (t < 1)
						for (u32 i = 0; i < count; i++)
							for (int k = 0; k < 3; k++)
								vv[3 * i + k] = f[6 * i + k] + (vv[3 * i + k] - f[6 * i + k]) * t;
				}
			}
	}
	auto proj = [&](u32 i, float &sx, float &sy, float &sz) {
		const float vx = vv[3 * i], vy = vv[3 * i + 1], vz = std::min(vv[3 * i + 2], -0.001f);
		float iw = -1.f / vz;
		sx = -fx * vx * iw + tx;
		sy = fy * vy * iw + ty;
		sz = iw;
	};
	u32 strip_start = 0;
	for (u32 i = 0; i < count; i++)
	{
		const u8 *v = p + 32 + i * vsz;
		u32 ti = i - strip_start;
		if (ti >= 2)
		{
			u32 i0 = i - 2, i1 = i - 1;
			if (ti & 1)
				std::swap(i0, i1);
			MvTri tr;
			proj(i0, tr.x[0], tr.y[0], tr.z[0]);
			proj(i1, tr.x[1], tr.y[1], tr.z[1]);
			proj(i, tr.x[2], tr.y[2], tr.z[2]);
			if (tween)
			{
				Tween::M m;
				m.tri = (u32)sc.mvtris.size();
				m.proj = tween->proj_of(persist.proj);
				m.prev_ok = mf != nullptr;
				const u32 c3[3] = {i0, i1, i};
				for (int c = 0; c < 3; c++)
					for (int k = 0; k < 3; k++)
					{
						m.now[3 * c + k] = vv[3 * c3[c] + k];
						m.prev[3 * c + k] = mf ? mf[6 * c3[c] + k] : vv[3 * c3[c] + k];
					}
				tween->mvs.push_back(m);
			}
			sc.mvtris.push_back(tr);
		}
		if (rd32(v) >> 31)
			strip_start = i + 1;
	}
	mvp.count = (u32)sc.mvtris.size() - mvp.first;
	const int set = cur_list == 1 ? 0 : 1;
	sc.mvols[set].push_back(mvp);
	if (hide.on && count)   // (each list's middle: hide_shadows)
	{
		ShadowPart q;
		q.set = set, q.at = (u32)sc.mvols[set].size() - 1, q.closes = mvp.last;
		for (u32 i = 0; i < count; i++)   // (not a vertex with no place: a NaN, or far off)
			if (const float *v = &vv[3 * i]; std::fabs(v[0]) < 1e4f && std::fabs(v[1]) < 1e4f && std::fabs(v[2]) < 1e4f)
				q.p[0] += v[0], q.p[1] += v[1], q.p[2] += v[2], q.n++;
		for (float &v : q.p) v /= float(std::max(q.n, 1u));
		shadows.push_back(q);
	}
}

// The customize preview's opponent's shadows left out. For each light the game
// sends player 1's body part by part, then player 2's, then a list with no place in the world. All of them fall the same
// way, so player 2's lie from player 1's as player 2 stands from player 1: the place in the list where the one ends and
// the other begins is the one that fits that best, whichever way and however far the shadows fall. (Each volume used to be
// told alone, by the line it lay on: a hand held out to the opponent was theirs for some frames, the shadow of a fighter's
// forearm coming and going in Customize, and on three stages the upper body's never drawn; issue 36, 25 Dec.) They keep
// their places, with no triangles, so a volume both have a part in still closes
void SceneBuilder::hide_shadows()
{
	if (shadows.empty()) return;
	if (hide.on)
	{
		const float at[2][2] = {{hide.x1, hide.z1}, {hide.x, hide.z}};   // (each one's place across the floor)
		for (size_t from = 0, to; from < shadows.size(); from = to + 1)
		{
			for (to = from; to < shadows.size() && shadows[to].n; to++) {}
			// (the parts of the light's from `from` to `to`, that one not; a volume's closing triangle goes with the part before)
			struct Sum { double n = 0, x = 0, z = 0, sq = 0; } all, one;
			auto add = [](Sum &s, double x, double z) { s.n++, s.x += x, s.z += z, s.sq += x * x + z * z; };
			// (each part from where player 2 stands, and those before the place looked at from where player 1 does)
			auto place = [&](size_t i, double &x, double &z) { x = shadows[i].p[0], z = shadows[i].p[2]; };
			auto part = [&](size_t i) { return !shadows[i].closes; };
			for (size_t i = from; i < to; i++)
				if (double x, z; part(i)) place(i, x, z), add(all, x - at[1][0], z - at[1][1]);
			double best = 1e300;
			size_t split = to;
			for (size_t i = from; i <= to; i++)
			{
				if (i < to && !part(i)) continue;
				// (how far they all are from their own fighter's, one way for all of them: least squares)
				const double n = all.n + one.n, x = all.x + one.x, z = all.z + one.z, off = n > 0 ? all.sq + one.sq - (x * x + z * z) / n : 0;
				if (off < best - 1e-6 || (i == to && off <= best + 1e-6)) best = off, split = i;
				if (i == to) break;
				double px, pz;
				place(i, px, pz);
				const double bx = px - at[1][0], bz = pz - at[1][1];
				all.n--, all.x -= bx, all.z -= bz, all.sq -= bx * bx + bz * bz;
				add(one, px - at[0][0], pz - at[0][1]);
			}
			for (size_t i = from; i < to; i++)
				if (i >= split) sc.mvols[shadows[i].set][shadows[i].at].count = 0;
			if (static const bool say = getenv("VF4_SHADOW_LOG") != nullptr; say)
				fprintf(stderr, "shadows: %zu parts, player 2's from %zu, off by %.2f\n", to - from, split - from, std::sqrt(best / std::max(1.0, all.n + one.n)));
		}
	}
	shadows.clear();
}

thread_local double light_ms = 0;

void SceneBuilder::finish(int threads)
{
	struct LT { std::chrono::steady_clock::time_point t; ~LT() { light_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } };
	hide_shadows();
	if (tween)
	{
		tween->votes = votes;
		tween->models = models;
		tween->jobs.assign((const u8 *)jobs.data(), (const u8 *)(jobs.data() + jobs.size()));
		tween->unlit.resize(jobs.size());
		for (size_t i = 0; i < jobs.size(); i++)
		{
			const Vert &o = sc.verts[jobs[i].vert];
			Tween::Unlit &u = tween->unlit[i];
			memcpy(u.col, o.col, 16), memcpy(u.spc, o.spc, 16);
		}
	}
	if (jobs.empty())
		return;
	LT lt{std::chrono::steady_clock::now()};
	if (sc.gpu_lit)   // (Lighting GPU: what the vertex shader needs, the colours left as they are)
	{
		const size_t sets = models.size() / sizeof(N2Model), first = sc.light_sets.size() / LIGHT_SET_FLOATS;
		sc.light_sets.resize((first + sets) * LIGHT_SET_FLOATS);
		for (size_t k = 0; k < sets; k++)
			pack_light_set(*reinterpret_cast<const N2Model *>(models.data() + k * sizeof(N2Model)), &sc.light_sets[(first + k) * LIGHT_SET_FLOATS]);
		sc.cpu_sets.insert(sc.cpu_sets.end(), models.begin(), models.end());
		sc.lit.resize(sc.verts.size(), LitV{{0, 0, 0}, {0, 0, 0}, LIT_NONE, 0});
		for (const LightJob &j : jobs)
		{
			if (j.c0)   // (a constant material: its colours as they are)
			{
				if (!j.tex)
				{
					Vert &o = sc.verts[j.vert];
					for (int k = 0; k < 4; k++) o.col[k] += o.spc[k];
				}
				continue;
			}
			sc.lit[j.vert] = LitV{{j.pos[0], j.pos[1], j.pos[2]}, {j.n[0], j.n[1], j.n[2]}, (u32)(first + j.model) | (j.tex ? LIT_TEX : 0u), j.gloss[0]};
		}
		jobs.clear();
		return;
	}
	auto run = [this](size_t a, size_t b) {
		for (size_t i = a; i < b; i++)
		{
			const LightJob &j = jobs[i];
			const N2Model &m = *reinterpret_cast<const N2Model *>(models.data() + (size_t)j.model * sizeof(N2Model));
			Vert &o = sc.verts[j.vert];
			const V3 pos{j.pos[0], j.pos[1], j.pos[2]}, n{j.n[0], j.n[1], j.n[2]};
			// (the second volume isn't kept or lit: no drawer uses it, shadows being an intensity scale)
			if (!j.c0)
				light_vertex(m, o.col, o.spc, 0, pos, n, j.gloss[0]);
			if (!j.tex)
				for (int k = 0; k < 4; k++) o.col[k] += o.spc[k];
		}
	};
	const size_t n = jobs.size();
	int t = std::max(1, std::min(threads, (int)(n / 2048)));
	if (t == 1)
		run(0, n);
	else
	{
		pool_here().run(t, n, run);
	}
	jobs.clear();
}


// An in-between from its frame built whole: the Elan's vertices placed t of the way from where the last frame drawn
// whole had them (their lists matched there) to here, projected and lit again; everything else as the frame has it
void SceneBuilder::between(const Scene &whole, const Tween &tw, float t, Scene &out, int threads)
{
	// (copied here: on the helpers it was slower on Windows, 0.25 ms a field and more processor time, 25 Dec)
	out.verts = whole.verts;
	out.elan_from = whole.elan_from, out.elan_to = whole.elan_to;
	out.polys = whole.polys;
	for (int l = 0; l < 5; l++) out.tris[l] = whole.tris[l];
	out.mvtris = whole.mvtris;
	out.mvols[0] = whole.mvols[0];
	out.mvols[1] = whole.mvols[1];
	out.gpu_lit = whole.gpu_lit;   // (Lighting GPU: the frame's records, moved below with their vertices)
	out.lit = whole.lit;
	out.light_sets = whole.light_sets;
	out.cpu_sets = whole.cpu_sets;
	if (t >= 1)
		return;
	// each vertex's place and normal, for the lighting
	// (both kept from picture to picture: made new each time they were a few MB fresh from the system, which Windows hands
	// over a page at a time. And the vertices moved on the helpers, as the frame's own are made: on this thread alone it
	// was a third of the drawing's time with smooth motion on a full stage (issue 33, 23 Dec). Each is moved on its own,
	// so the picture's the same whatever the count)
	static thread_local std::vector<u32> at_kept;
	static thread_local std::vector<float> pn_kept;
	std::vector<u32> &at = at_kept;   // (Scene::verts index: tw.verts index; references: the helpers' lambdas must see this thread's)
	std::vector<float> &pn = pn_kept;
	at.assign(out.verts.size(), 0xFFFFFFFF);
	pn.resize(6 * tw.verts.size());
	static const bool one_thread = getenv("VF4_BETWEEN_ONE") != nullptr;   // (VF4_BETWEEN_ONE=1: on this thread alone, as before)
	auto spread = [&](size_t n, const std::function<void(size_t, size_t)> &f) {
		const int th = one_thread ? 1 : std::max(1, std::min(threads, (int)(n / 2048)));
		if (th == 1) f(0, n);
		else pool_here().run(th, n, f);
	};
	spread(tw.verts.size(), [&](size_t a, size_t b) {
	for (size_t i = a; i < b; i++)
	{
		const Tween::V &v = tw.verts[i];
		float *q = &pn[6 * i];
		for (int c = 0; c < 6; c++) q[c] = v.prev_ok ? v.prev[c] + (v.now[c] - v.prev[c]) * t : v.now[c];
		const V3 n = normalize(V3{q[3], q[4], q[5]});
		q[3] = n.x, q[4] = n.y, q[5] = n.z;
		if (!v.prev_ok) continue;
		at[v.vert] = (u32)i;
		const auto &P = tw.projs[v.proj];
		Vert &o = out.verts[v.vert];
		const float iw = -1.f / std::min(q[2], -1e-4f);
		o.x = -P[0] * q[0] * iw + P[1];
		o.y = P[2] * q[1] * iw + P[3];
		o.z = iw;
		if (v.env)
		{
			o.u = clamp01(v.eu + n.x / 2 + 0.5f);
			o.v = clamp01(v.ev + n.y / 2 + 0.5f);
		}
	}
	});
	for (const Tween::M &m : tw.mvs)
	{
		if (!m.prev_ok) continue;
		const auto &P = tw.projs[m.proj];
		MvTri &tr = out.mvtris[m.tri];
		for (int c = 0; c < 3; c++)
		{
			float q[3];
			for (int k = 0; k < 3; k++) q[k] = m.prev[3 * c + k] + (m.now[3 * c + k] - m.prev[3 * c + k]) * t;
			const float iw = -1.f / std::min(q[2], -0.001f);
			tr.x[c] = -P[0] * q[0] * iw + P[1];
			tr.y[c] = P[2] * q[1] * iw + P[3];
			tr.z[c] = iw;
		}
	}
	// lit again where they've moved, from their colours before lighting
	const auto lt1 = std::chrono::steady_clock::now();
	struct LT { std::chrono::steady_clock::time_point t; ~LT() { light_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } } lt{lt1};
	auto zkeys = [&] {
		for (auto &list : out.tris)
			spread(list.size(), [&](size_t a, size_t b) {
				for (size_t i = a; i < b; i++)
				{
					Tri &tr = list[i];
					tr.zkey = tri_zkey(out.verts[tr.v[0]].z, out.verts[tr.v[1]].z, out.verts[tr.v[2]].z);
				}
			});
	};
	if (whole.gpu_lit)   // (Lighting GPU: the frame's records, each moved vertex's point and normal where it is now)
	{
		spread(tw.verts.size(), [&](size_t a, size_t b) {
		for (size_t i = a; i < b; i++)
		{
			const Tween::V &v = tw.verts[i];
			if (!v.prev_ok || v.vert >= out.lit.size() || out.lit[v.vert].set == LIT_NONE) continue;
			const float *q = &pn[6 * i];
			LitV &l = out.lit[v.vert];
			l.pos[0] = q[0], l.pos[1] = q[1], l.pos[2] = q[2], l.n[0] = q[3], l.n[1] = q[4], l.n[2] = q[5];
		}
		});
		zkeys();
		return;
	}
	const LightJob *jobs = (const LightJob *)tw.jobs.data();
	const size_t n = tw.jobs.size() / sizeof(LightJob);
	auto run = [&](size_t a, size_t b) {
		for (size_t i = a; i < b; i++)
		{
			const LightJob &j = jobs[i];
			const u32 k = at[j.vert];
			if (k == 0xFFFFFFFF) continue;
			const N2Model &m = *reinterpret_cast<const N2Model *>(tw.models.data() + (size_t)j.model * sizeof(N2Model));
			Vert &o = out.verts[j.vert];
			const Tween::Unlit &u = tw.unlit[i];
			memcpy(o.col, u.col, 16), memcpy(o.spc, u.spc, 16);
			const float *q = &pn[6 * k];
			const V3 pos{q[0], q[1], q[2]}, nv{q[3], q[4], q[5]};
			// (the second volume isn't kept or lit: no drawer uses it, shadows being an intensity scale)
			if (!j.c0)
				light_vertex(m, o.col, o.spc, 0, pos, nv, j.gloss[0]);
			if (!j.tex)
				for (int c = 0; c < 4; c++) o.col[c] += o.spc[c];
		}
	};
	const int th = std::max(1, std::min(threads, (int)(n / 2048)));
	if (th == 1)
		run(0, n);
	else
	{
		pool_here().run(th, n, run);
	}
	zkeys();
}

void lit_colours(const Scene &sc, u32 v, float col[4], float spc[4])
{
	const Vert &o = sc.verts[v];
	memcpy(col, o.col, 16), memcpy(spc, o.spc, 16);
	if (!sc.gpu_lit || v >= sc.lit.size() || sc.lit[v].set == LIT_NONE) return;
	const LitV &l = sc.lit[v];
	const N2Model &m = *reinterpret_cast<const N2Model *>(sc.cpu_sets.data() + (size_t)(l.set & ~LIT_TEX) * sizeof(N2Model));
	light_vertex(m, col, spc, 0, V3{l.pos[0], l.pos[1], l.pos[2]}, V3{l.n[0], l.n[1], l.n[2]}, l.gloss);
	if (!(l.set & LIT_TEX))
		for (int k = 0; k < 4; k++) col[k] += spc[k];
}
void light_cpu(Scene &sc)
{
	if (!sc.gpu_lit) return;
	const size_t n = std::min(sc.lit.size(), sc.verts.size());
	for (size_t i = 0; i < n; i++)
	{
		const LitV &l = sc.lit[i];
		if (l.set == LIT_NONE) continue;
		const N2Model &m = *reinterpret_cast<const N2Model *>(sc.cpu_sets.data() + (size_t)(l.set & ~LIT_TEX) * sizeof(N2Model));
		Vert &o = sc.verts[i];
		light_vertex(m, o.col, o.spc, 0, V3{l.pos[0], l.pos[1], l.pos[2]}, V3{l.n[0], l.n[1], l.n[2]}, l.gloss);
		if (!(l.set & LIT_TEX))
			for (int k = 0; k < 4; k++) o.col[k] += o.spc[k];
	}
	sc.gpu_lit = false;
	sc.lit.clear();
}

} // namespace naomi2::rend
