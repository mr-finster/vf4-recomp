// The renderer's frame: builds the scene from the TA and Elan streams, adds the background plane, draws.
#include "render.h"

#include <future>
#include <optional>
#include "render_scene.h"
#include "metal_raster.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#if defined(__x86_64__) || defined(_M_X64)
#include <xmmintrin.h>
#endif
#include <cstdio>
#include <cstdlib>

// The debug and test switches below are read once: several sit on the per-frame widescreen path.
#define ENV_ONCE(n) ([]() -> const char * { static const char *const v = getenv(n); return v; }())

namespace naomi2 {

namespace rend {

struct State
{
	Scene scene;
	ElanPersist persist;
	TexCache tex;
	// (the Evolution title's made sides: the picture they were made for, one found no vignette, and the made
	// textures' versions, each renderer its own as its texture cache is)
	u64 made_key = 0, not_key = 0, made_versions = 1ull << 62;
	// Render-to-texture results, as the board would have written them to video RAM. Drawing never writes the
	// real video RAM (the lockstep checks compare it), so they are laid over a copy of it for the textures; one is
	// dropped once the game writes its own data there.
	// (orig: the bytes it covers as video RAM had them when it was drawn; age: frames shown since)
	struct Rtt { u32 addr; std::vector<u8> data; std::vector<u8> orig; u32 age = 0; };
	std::vector<Rtt> rtts;
	size_t rtt_had = 0;   // (VF4_RTTLOG: the render(s) to a texture the last picture had laid over)
	std::vector<u32> rtt_image;
	// A render to a texture not waited for (Renderer::defer): its bytes in video RAM as they were, its picture
	// packed into them once it's drawn (finish_rtt), before anything else is drawn
	struct RttPending { bool on = false; int w = 0, h = 0; u32 ctrl = 0, stride = 0; Rtt r; } rtt_pending;
	int after_rtt = 0;   // (pictures put in flight after the pending render to a texture: finish_rtt leaves them)
	Motion motion, motion_next;   // smooth motion: the last frame drawn whole's 3D, and the one being drawn
	bool motion_ok = false;
	// Smooth motion: a frame's own scene, built whole at its first in-between, which is made from it (tween), as
	// are the others, and drawn itself after them
	Scene pre_scene;
	ElanPersist pre_persist;
	Tween tween;
	const void *pre_frame = nullptr;
	size_t pre_mv_ta = 0;
	u64 pre_elan_polys = 0, pre_ta_polys = 0;
	std::unique_ptr<GpuRaster> gpu;
	bool gpu_tried = false;
};

constexpr u32 VRAM_BYTES = 0x1000000;

u64 hash_range(const u8 *p, size_t n)
{
	u64 h = 0x9E3779B97F4A7C15ull;
	size_t i = 0;
	for (; i + 8 <= n; i += 8)
	{
		u64 w;
		memcpy(&w, p + i, 8);
		h = (h ^ w) * 0x100000001B3ull;
		h ^= h >> 29;
	}
	for (; i < n; i++)
		h = (h ^ p[i]) * 0x100000001B3ull;
	return h;
}

// One pixel (0xAABBGGRR) in the framebuffer's 16-bit format (FB_W_CTRL: pack mode, K value, alpha threshold)
u16 pack_pixel(u32 c, u32 ctrl)
{
	u32 r = c & 255, g = (c >> 8) & 255, b = (c >> 16) & 255, a = c >> 24;
	switch (ctrl & 7)
	{
	case 1: return (u16)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
	case 2: return (u16)((a >> 4) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | (b >> 4));
	case 3: return (u16)((a >= ((ctrl >> 16) & 255) ? 0x8000 : 0) | (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3));
	default: return (u16)((((ctrl >> 8) & 0x80) << 8) | (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3));
	}
}

namespace {

// Video RAM through the 32-bit path (where the ISP/TSP parameters live): the two banks interleaved every 32 bits
u32 vram32(const u8 *vram, u32 addr)
{
	addr &= 0x7FFFFC;
	u32 bank = (addr >> 22) & 1;
	u32 off = (addr & 0x3FFFFC) * 2 + bank * 4;
	u32 v;
	memcpy(&v, vram + off, 4);
	return v;
}
float vram32f(const u8 *vram, u32 addr)
{
	u32 v = vram32(vram, addr);
	float f;
	memcpy(&f, &v, 4);
	return f;
}

// The background plane: three vertices in the ISP parameter area (ISP_BACKGND_T), drawn at ISP_BACKGND_D over
// the whole screen before the lists
void add_background(Scene &sc, const u32 *pvr, const u8 *vram)
{
	u32 bgt = pvr[R_ISP_BACKGND_T / 4];
	u32 param_base = pvr[R_PARAM_BASE / 4] & 0xF00000;
	u32 strip_base = (param_base + ((bgt >> 3) & 0x1FFFFF) * 4) & 0xFFFFFF;
	u32 skip = (bgt >> 24) & 7;
	bool shadow = (bgt >> 27) & 1;
	u32 vs = 3 + skip;
	if (((pvr[R_FPU_SHAD_SCALE / 4] >> 8) & 1) && shadow)
		vs += skip;
	vs *= 4;
	u32 ptr = (bgt & 7) * vs + strip_base + 12;
	Poly p;
	p.isp = vram32(vram, strip_base);
	p.tsp = vram32(vram, strip_base + 4);
	p.tcw = vram32(vram, strip_base + 8);
	p.isp = (p.isp & ~(7u << 29) & ~(3u << 27)) | (7u << 29);   // depth always, no culling
	p.texture = (p.isp >> 25) & 1;
	p.offset = (p.isp >> 24) & 1;
	p.gouraud = (p.isp >> 23) & 1;
	p.shadow = shadow;
	p.list = L_OPAQUE;
	bool uv16 = (p.isp >> 22) & 1;
	Vert cv[4]{};
	for (int i = 0; i < 3; i++)
	{
		Vert &v = cv[i];
		u32 a = ptr;
		v.x = vram32f(vram, a); a += 4;
		v.y = vram32f(vram, a); a += 4;
		a += 4;   // z
		if (p.texture)
		{
			if (uv16)
			{
				u32 uv = vram32(vram, a); a += 4;
				u32 hi = uv & 0xFFFF0000, lo = uv << 16;
				memcpy(&v.v, &hi, 4);
				memcpy(&v.u, &lo, 4);
			}
			else
			{
				v.u = vram32f(vram, a); a += 4;
				v.v = vram32f(vram, a); a += 4;
			}
		}
		u32 c = vram32(vram, a); a += 4;
		v.col[0] = ((c >> 16) & 255) / 255.f; v.col[1] = ((c >> 8) & 255) / 255.f;
		v.col[2] = (c & 255) / 255.f; v.col[3] = (c >> 24) / 255.f;
		if (p.offset)
		{
			u32 o = vram32(vram, a);
			v.spc[0] = ((o >> 16) & 255) / 255.f; v.spc[1] = ((o >> 8) & 255) / 255.f;
			v.spc[2] = (o & 255) / 255.f; v.spc[3] = (o >> 24) / 255.f;
		}
		ptr += vs;
	}
	float d;
	u32 dv = pvr[R_ISP_BACKGND_D / 4];
	memcpy(&d, &dv, 4);
	d = std::max(d - 1e-6f, 1e-11f);
	if (!(d == d)) d = 1e-11f;
	for (auto &v : cv) v.z = d;
	if (!p.texture)
	{
		cv[0].x = -256.f; cv[0].y = 0;
		cv[1].x = 896.f; cv[1].y = 0;
		cv[2].x = -256.f; cv[2].y = 480.f;
		cv[3] = cv[2];
		cv[3].x = 896.f;
	}
	else
	{
		if (cv[2].x == cv[1].x) { cv[2].x = cv[0].x; cv[2].u = cv[0].u; }
		float du = (cv[1].u - cv[0].u) * 0.4f;
		cv[0].x -= 256.f; cv[0].u -= du;
		cv[1].x += 256.f; cv[1].u += du;
		cv[2].x -= 256.f; cv[2].u -= du;
		cv[3] = cv[2];
		cv[3].x = cv[1].x;
		cv[3].u = cv[1].u;
	}
	sc.polys.push_back(p);
	u32 pi = (u32)sc.polys.size() - 1;
	u32 base = (u32)sc.verts.size();
	for (auto &v : cv) sc.verts.push_back(v);
	// strip 0 1 2 3 as two triangles, at the front of the opaque list
	Tri t0{{base, base + 1, base + 2}, pi, d}, t1{{base + 2, base + 1, base + 3}, pi, d};
	auto &op = sc.tris[L_OPAQUE];
	op.insert(op.begin(), {t0, t1});
}

} // namespace

} // namespace rend

Renderer::Renderer() : st(std::make_unique<rend::State>()) {}
Renderer::~Renderer() = default;

namespace {
// The host's floating point as it starts (round to nearest, no flushing) while a frame's drawn: a renderer called on
// the core's own thread (vf4shot's, the Customize preview's) would otherwise do its sums in the SH-4's mode, which
// the core sets there (round to zero; sh4.cpp), and the helpers it shares the lighting with in the host's: the same
// frame lit two ways. Put back as it was after.
struct HostFloat
{
#if defined(__aarch64__)
	unsigned long long was = 0;
	HostFloat()
	{
		asm volatile("mrs %0, fpcr" : "=r"(was));
		const unsigned long long plain = 0;
		asm volatile("msr fpcr, %0" : : "r"(plain));
	}
	~HostFloat() { asm volatile("msr fpcr, %0" : : "r"(was)); }
#elif defined(__x86_64__) || defined(_M_X64)
	unsigned was = 0;
	HostFloat() { was = _mm_getcsr(); _mm_setcsr(0x1F80); }   // (round to nearest, no flushing, exceptions masked)
	~HostFloat() { _mm_setcsr(was); }
#endif
};
} // namespace

// The GPU renderer started, if it's to draw and hasn't been tried (the first frame drawn starts it otherwise: its
// shaders compiled there, a first picture late by as much as 200 ms)
void Renderer::prepare()
{
	if (!gpu || st->gpu_tried)
		return;
	st->gpu_tried = true;
#if VF4_METAL
	if (!sdl_gpu && !gpu_device)
	{
		st->gpu = rend::make_metal_raster();
		if (!st->gpu)
			fprintf(stderr, "Metal is not available: drawing on the CPU\n");
	}
	else
#endif
	{
		st->gpu = rend::make_sdlgpu_raster(gpu_device);
		if (!st->gpu)
			fprintf(stderr, "No GPU (Vulkan) device: drawing on the CPU\n");
	}
	gpu_unavailable = !st->gpu;
}

void Renderer::forget()
{
	st->persist = {};
	st->pre_persist = {};
	st->motion = {};
	st->motion_next = {};
	st->motion_ok = false;
	st->pre_frame = nullptr;
	st->scene.clear();
	st->pre_scene.clear();
}

void Renderer::advance(const Ta::Frame &frame, const uint8_t *eram)
{
	if (frame.pvr[0x60 / 4] & 0x1000000)   // (a render to a texture: never an in-between)
		return;
	if (st->pre_frame == &frame)   // (its in-betweens drawn: the frame built whole for them, kept as it's drawn)
	{
		st->persist = st->pre_persist;
		std::swap(st->motion, st->motion_next);
		st->motion_ok = true;
		st->pre_frame = nullptr;
	}
	else   // (nothing drawn of it: built whole to keep its 3D and the Elan's lasting state, as it would be)
	{
		const HostFloat host_float;
		rend::Scene &sc = st->pre_scene;
		sc.clear();
		sc.gpu_lit = true;   // (never drawn: its lighting not worked out at all)
		rend::SceneBuilder b(sc, st->persist, eram);
		b.threads = lit_threads;
		st->motion_next.clear();
		b.record = &st->motion_next;
		b.view_fix = free_view.on ? free_view.m : nullptr;
		b.hide = {hide_near.on, hide_near.x, hide_near.z, hide_near.r, hide_near.x1, hide_near.z1, hide_near.alone};
		if (!frame.ta.empty())
			b.ta_stream(frame.ta.data(), frame.ta.size());
		if (!frame.elan.empty())
			b.elan_stream(frame.elan.data(), frame.elan.size());
		b.finish(lit_threads);
		std::swap(st->motion, st->motion_next);
		st->motion_ok = true;
		st->pre_frame = nullptr;
	}
	for (auto &r : st->rtts) r.age++;   // (as a frame drawn whole counts them)
}

void Renderer::render(const Ta::Frame &frame, const uint8_t *vram, const uint8_t *eram)
{
	const HostFloat host_float;
	using clock = std::chrono::steady_clock;
	auto t0 = clock::now();
	rend::light_ms = 0;
	st->tex.set_pages(vram_page_gen ? vram : nullptr, vram_page_gen, vram_epoch, vram_source);
	vram_page_gen = nullptr;   // (this render's only)
	st->tex.look_again();
	rend::Scene &sc = st->scene;
	const u32 sof1 = frame.pvr[0x60 / 4];
	last_rtt = (sof1 & 0x1000000) != 0;
	smear_sides = false;
	last_async = false;
	// (smooth motion: this frame's own scene already built, for its in-betweens)
	const bool prebuilt = blend >= 1 && !last_rtt && st->pre_frame == &frame;
	if (prebuilt) std::swap(st->scene, st->pre_scene);
	else sc.clear();
	// (Lighting GPU: the scenes built from here on lit by the vertex shader, where it draws them)
	prepare();   // (the GPU's drawer started first, if it's to draw: whether it lights is asked of it)
	const bool gpu_lights = gpu_lighting && gpu && st->gpu && st->gpu->lights();
	if (!prebuilt) sc.gpu_lit = gpu_lights;
	if (blend >= 1 || last_rtt) st->pre_frame = nullptr;

	// Video RAM as the textures see it: with earlier render-to-texture results laid over it
	// (only the drawing reads them: a render to a texture still on the GPU is waited for there, so the scene is
	// built meanwhile)
	const u8 *tv = vram;
	// (VF4_RTTLOG=1: to the log, each time a picture is drawn without the render to a texture the one before had laid
	// over video RAM, and why: the harbour's reflection gone for one picture)
	static const bool rtt_log = getenv("VF4_RTTLOG") != nullptr;
	// (may_lag: a screen's; its render to a texture not drawn on the GPU yet, with one drawn before at the same place: that
	// one used for this picture (a frame late, as good as the same) rather than waiting for the GPU, so the next picture
	// is built while the GPU draws: at 6x, the wait was most of the drawing thread's time on the reflection stages.
	// VF4_RTT_WAIT=1: waited for as before)
	auto overlays = [&](bool may_lag) {
		const bool pending = st->rtt_pending.on;
		static const bool rtt_wait = getenv("VF4_RTT_WAIT") && atoi(getenv("VF4_RTT_WAIT")) != 0;
		bool lag = may_lag && pending && !rtt_wait && gpu && st->gpu && !st->gpu->flight_done();
		if (lag)
		{
			lag = false;
			const auto &pd = st->rtt_pending;
			for (const auto &r : st->rtts)
				if (r.addr == pd.r.addr && r.data.size() == pd.r.data.size()) lag = true;
		}
		if (!lag) finish_rtt();
		auto &rt = st->rtts;
		for (size_t i = 0; i < rt.size();)
		{
			auto &r = rt[i];
			if (r.addr + r.data.size() > rend::VRAM_BYTES)
			{
				rt.erase(rt.begin() + i);
				continue;
			}
			// (the bytes compared, not hashed: the same test, exact, and several times faster on the harbour's every field)
			if (r.orig.size() != r.data.size() || memcmp(vram + r.addr, r.orig.data(), r.orig.size()) != 0)
			{
				// The game wrote video RAM under it since it was drawn. All of it, or much (a new stage's textures where
				// a reflection was): dropped, the game's own data seen. A little, while it's still being drawn every
				// frame (the harbour's reflection, every field): kept, the game's few bytes as good as drawn over by the
				// next one (every one dropped, the harbour's reflection went for that picture, the water's pale
				// under-color showing: caughtwater2.mov's 41"95). But only while it's drawn again: once it's older
				// than two frames, anything of the game's under it drops it. (Kept for good, with what was under it
				// taken as new each time, the harbour's reflection was laid over the next stage's textures: Sarah
				// ink blue on the beach after the harbour.)
				size_t changed = 0, first = SIZE_MAX;
				const size_t n = std::min(r.orig.size(), r.data.size());
				for (size_t q = 0; q < n; q++)
					if (vram[r.addr + q] != r.orig[q]) { changed++; if (first == SIZE_MAX) first = q; }
				const bool keep = r.age <= 2 && changed * 16 < n;
				if (rtt_log)
					fprintf(stderr, "rttlog: video RAM under the render to a texture at %06X changed: %zu of %zu bytes, first at +%zX, %u frame(s) after it was drawn (blend %.2f): %s\n",
					        r.addr, changed, n, first == SIZE_MAX ? 0 : first, r.age, blend, keep ? "kept" : "dropped");
				if (!keep)
				{
					rt.erase(rt.begin() + i);
					continue;
				}
				// (r.orig stays what was there as it was drawn, not what's there now: so a kept one is checked each
				// picture till it's drawn again or dropped)
			}
			i++;
		}
		if (!last_rtt && blend >= 1 && !again)   // (the paused picture drawn again from the free camera: no older for it)
			for (auto &r : rt) r.age++;
		st->tex.overlays.clear();
		for (const auto &r : rt)
			st->tex.overlays.push_back({r.addr, &r.data});
		if (rtt_log)
		{
			if (!last_rtt && st->rtt_had > rt.size())
				fprintf(stderr, "rttlog: a picture (blend %.2f) drawn with %zu render(s) to a texture laid over, the one before with %zu%s\n",
				        blend, rt.size(), st->rtt_had, pending ? "" : " (none was waiting to be finished)");
			if (!last_rtt) st->rtt_had = rt.size();
		}
	};
	// Smooth motion (a screen, not a render to a texture): a frame drawn whole keeps its 3D; an in-between blends
	// with the last one kept and leaves the Elan's lasting state (the projection) as it found it. One across
	// a camera cut (CutVotes) is drawn again as this frame, nothing blended.
	bool between = blend < 1 && !last_rtt && st->motion_ok;
	const rend::ElanPersist kept = st->persist;
	size_t mv_ta = 0;   // shadow volumes after this are the Elan's (3D)
	auto build = [&](rend::SceneBuilder &b) {
		b.threads = lit_threads;
		if (!last_rtt && blend >= 1 && keep_motion)   // (not kept with no in-betweens to make: Renderer::keep_motion)
		{
			st->motion_next.clear();
			b.record = &st->motion_next;
		}
		else if (between)
		{
			b.blend_from = &st->motion;
			b.t = std::max(0.f, blend);
		}
		b.view_fix = free_view.on ? free_view.m : nullptr;
		// (test, VF4_HIDE_RTT=0: nothing left out of a render to a texture, the harbour's reflection)
		static const bool hide_rtt = !getenv("VF4_HIDE_RTT") || atoi(getenv("VF4_HIDE_RTT")) != 0;
		b.hide = {hide_near.on && (hide_rtt || !last_rtt), hide_near.x, hide_near.z, hide_near.r, hide_near.x1, hide_near.z1, hide_near.alone};
		if (!frame.ta.empty())
			b.ta_stream(frame.ta.data(), frame.ta.size());
		mv_ta = sc.mvtris.size();
		if (!frame.elan.empty())
			b.elan_stream(frame.elan.data(), frame.elan.size());
		b.finish(lit_threads);   // the deferred lighting, on lit_threads (4, or fewer on a smaller machine)
	};
	// An in-between: the frame built whole first (from the same lasting state; once, for each of its in-betweens and
	// the call that draws it), and the in-between made from it: its 3D moved back toward the last frame drawn whole
	const bool tweened = blend < 1 && !last_rtt;
	if (tweened && st->pre_frame != &frame)
	{
		st->pre_persist = kept;
		st->pre_scene.clear();
		st->pre_scene.gpu_lit = gpu_lights;
		rend::SceneBuilder b2(st->pre_scene, st->pre_persist, eram);
		st->motion_next.clear();
		b2.record = &st->motion_next;
		st->tween.clear();
		b2.tween = &st->tween;
		if (st->motion_ok) b2.blend_from = &st->motion;
		b2.view_fix = free_view.on ? free_view.m : nullptr;
		b2.hide = {hide_near.on, hide_near.x, hide_near.z, hide_near.r, hide_near.x1, hide_near.z1, hide_near.alone};
		if (!frame.ta.empty())
			b2.ta_stream(frame.ta.data(), frame.ta.size());
		st->pre_mv_ta = st->pre_scene.mvtris.size();
		if (!frame.elan.empty())
			b2.elan_stream(frame.elan.data(), frame.elan.size());
		b2.finish(lit_threads);
		st->pre_elan_polys = b2.elan_polys;
		st->pre_ta_polys = b2.ta_polys;
		st->pre_frame = &frame;
	}
	u64 elan_polys = 0, ta_polys = 0;
	bool recorded = false;
	if (tweened)
	{
		// (a camera cut: the frame itself)
		const rend::Tween &tw = st->tween;
		if (between && tw.votes.cut()) between = false;
		tweens++;
		if (between) tweens_blended++;
		rend::SceneBuilder::between(st->pre_scene, tw, between ? std::max(0.f, blend) : 1.f, sc, lit_threads);
		mv_ta = st->pre_mv_ta;
		elan_polys = st->pre_elan_polys;
		ta_polys = st->pre_ta_polys;
	}
	else if (prebuilt)
	{
		st->persist = st->pre_persist;
		mv_ta = st->pre_mv_ta;
		elan_polys = st->pre_elan_polys;
		ta_polys = st->pre_ta_polys;
		recorded = true;
	}
	else
	{
		std::optional<rend::SceneBuilder> built;
		built.emplace(sc, st->persist, eram);
		build(*built);
		if (between && built->votes.cut())
		{
			between = false;
			sc.clear();
			st->persist = kept;
			built.emplace(sc, st->persist, eram);
			build(*built);
		}
		elan_polys = built->elan_polys;
		ta_polys = built->ta_polys;
		recorded = built->record != nullptr;
	}
	if (recorded)
	{
		std::swap(st->motion, st->motion_next);
		st->motion_ok = true;
	}
	else if (!last_rtt && blend >= 1 && !keep_motion)
		st->motion_ok = false;   // (none kept of this frame: the next in-between, if they're turned on, blends from nothing old)
	if (blend < 1 && !last_rtt)
		st->persist = kept;
	const size_t bg_first = sc.polys.size();   // (the background plane's polygon, after the game's)
	rend::add_background(sc, frame.pvr, vram);
	// (the fighter alone: what the TA drew, the sky and any 2D, left out, and the background plane the backdrop's colour)
	if (hide_near.on && hide_near.alone && !last_rtt)
	{
		for (auto &list : sc.tris)
			list.erase(std::remove_if(list.begin(), list.end(), [&](const rend::Tri &t) {
				if (t.poly >= bg_first)
					for (u32 vi : t.v)
					{
						rend::Vert &v = sc.verts[vi];
						for (int k = 0; k < 3; k++) v.col[k] = backdrop[k], v.spc[k] = 0;
						v.col[3] = 1, v.spc[3] = 0;
					}
				return t.poly < bg_first && !sc.polys[t.poly].elan3d;
			}), list.end());
		for (size_t i = bg_first; i < sc.polys.size(); i++) sc.polys[i].texture = sc.polys[i].offset = false;
	}
	// The 2D's pieces drawn finer than the game's own lines: a filtered piece's texture edges pulled in, so its last
	// pictures' pixels read its last texel's middle and no further. A piece is cut from a texture with a margin
	// round it (a logo's from several textures side by side, each with a blank texel at its edge): at 1x a pixel's
	// middle is a texel's middle and the margin's never read, at 3x the pixels by the edge read a third of the way
	// into it, a line where two pieces meet (the title's seams, a GitHub report; 13 Dec). Rectangles only: a piece
	// whose every corner is a corner of its texture span and of its place on screen. VF4_NO_2D_INSET=1: as before.
	if (const int fine = std::max(1, scale); fine > 1 && !ENV_ONCE("VF4_NO_2D_INSET"))
	{
		// (the 2D's own vertices alone are looked at: a fight's scene is 85,000 vertices, its 2D a few hundred)
		struct Box { float u0 = 1e30f, u1 = -1e30f, v0 = 1e30f, v1 = -1e30f, x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f; u32 poly = ~0u; bool ok = true; };
		static thread_local std::vector<u32> root, slot, mine;   // (per vertex: its piece's first vertex; that one's box; the 2D's vertices)
		static thread_local std::vector<Box> boxes;
		static thread_local std::vector<rend::Tri> pieces;   // (their triangles)
		pieces.clear();
		auto wanted = [&](const rend::Tri &t) {
			if (t.poly >= bg_first) return false;
			const rend::Poly &p = sc.polys[t.poly];
			return !p.elan3d && p.texture && ((p.tsp >> 13) & 3) != 0;
		};
		const u32 NONE = ~0u;
		if (root.size() < sc.verts.size()) root.resize(sc.verts.size(), NONE), slot.resize(sc.verts.size(), NONE);
		mine.clear();
		boxes.clear();
		auto find = [&](u32 v) { while (root[v] != v) v = root[v] = root[root[v]]; return v; };
		for (const auto &list : sc.tris)
			for (const rend::Tri &t : list)
				if (wanted(t))
				{
					pieces.push_back(t);
					for (u32 vi : t.v)
						if (root[vi] == NONE) root[vi] = vi, mine.push_back(vi);
					const u32 r = find(t.v[0]);
					root[find(t.v[1])] = r;
					root[find(t.v[2])] = r;
				}
		if (!mine.empty())
		{
			for (const rend::Tri &t : pieces)
			{
				const u32 r = find(t.v[0]);
				if (slot[r] == NONE) slot[r] = u32(boxes.size()), boxes.emplace_back();
				Box &b = boxes[slot[r]];
				if (b.poly == ~0u) b.poly = t.poly;
				else if (b.poly != t.poly) b.ok = false;
				for (u32 vi : t.v)
				{
					const rend::Vert &v = sc.verts[vi];
					if (!(v.u == v.u && v.v == v.v && v.x == v.x && v.y == v.y)) { b.ok = false; continue; }
					b.u0 = std::min(b.u0, v.u), b.u1 = std::max(b.u1, v.u), b.v0 = std::min(b.v0, v.v), b.v1 = std::max(b.v1, v.v);
					b.x0 = std::min(b.x0, v.x), b.x1 = std::max(b.x1, v.x), b.y0 = std::min(b.y0, v.y), b.y1 = std::max(b.y1, v.y);
				}
			}
			for (u32 vi : mine)
			{
				Box &b = boxes[slot[find(vi)]];
				const rend::Vert &v = sc.verts[vi];
				const float eu = (b.u1 - b.u0) * 1e-3f, ev = (b.v1 - b.v0) * 1e-3f, ex = 0.01f;
				if (!((std::fabs(v.u - b.u0) <= eu || std::fabs(v.u - b.u1) <= eu) && (std::fabs(v.v - b.v0) <= ev || std::fabs(v.v - b.v1) <= ev) &&
				      (std::fabs(v.x - b.x0) <= ex || std::fabs(v.x - b.x1) <= ex) && (std::fabs(v.y - b.y0) <= ex || std::fabs(v.y - b.y1) <= ex)))
					b.ok = false;
			}
			// Two big see-through pieces of one picture, from two textures, laid over each other by a pixel of the
			// game's: that pixel painted twice, a faint line at 1x and a plain one drawn finer (Final Tuned's title
			// through the d of Tuned, issue 6 again on rc5). One piece's edge is cut back to the other's.
			// (Not letters: those share their font's texture.) VF4_NO_2D_TRIM=1: as before.
			struct Cut { size_t box; int side; float by; };   // (side: 0 left, 1 right, 2 top, 3 bottom)
			static thread_local std::vector<size_t> big;
			static thread_local std::vector<Cut> cuts;
			big.clear();
			cuts.clear();
			// (a side's place in the texture: a piece may lie turned in it, so which of u and v stays the same along it)
			struct Side { bool along_u = true; float edge = 0, other = 0; };
			auto side_of = [&](size_t box, int side) {
				const Box &b = boxes[box];
				const bool across = side < 2;
				const float at = side == 0 ? b.x0 : side == 1 ? b.x1 : side == 2 ? b.y0 : b.y1;
				auto on = [&](const rend::Vert &v) { return std::fabs((across ? v.x : v.y) - at) <= 0.01f; };
				float ua = 1e30f, uz = -1e30f;
				for (u32 vi : mine)
					if (const rend::Vert &v = sc.verts[vi]; slot[find(vi)] == box && on(v)) ua = std::min(ua, v.u), uz = std::max(uz, v.u);
				Side r;
				r.along_u = uz - ua < (b.u1 - b.u0) / 2;
				for (u32 vi : mine)
					if (const rend::Vert &v = sc.verts[vi]; slot[find(vi)] == box) (on(v) ? r.edge : r.other) = r.along_u ? v.u : v.v;
				return r;
			};
			// (how a piece ends on a side: 2 solid, the texels by it as opaque as those two further in; 0 in an empty
			// line, -1 with nothing in it at all; 1 in between, where two faint lines laid over each other are the join: cut, they'd leave a gap)
			auto ends = [&](size_t box, int side) {
				const Box &b = boxes[box];
				const rend::Poly &p = sc.polys[b.poly];
				const rend::Texture *tx = st->tex.get(p.tcw, p.tsp, vram, frame.pvr);
				if (!tx || tx->texels.empty() || !tx->lw[0] || !tx->lh[0]) return 1;
				const Side sd = side_of(box, side);
				const int W = int(tx->lw[0]), H = int(tx->lh[0]), N = 32;
				const float step = (sd.other > sd.edge ? 1.f : -1.f) / float(sd.along_u ? W : H);
				int sum[2] = {};
				for (int k = 0; k < 2; k++)
					for (int i = 0; i < N; i++)
					{
						const float in = sd.edge + step * (k ? 2.5f : 0.5f), al = (i + 0.5f) / N;
						const float u = sd.along_u ? in : b.u0 + (b.u1 - b.u0) * al, v = sd.along_u ? b.v0 + (b.v1 - b.v0) * al : in;
						const int x = std::clamp(int(u * W), 0, W - 1), y = std::clamp(int(v * H), 0, H - 1);
						sum[k] += int(tx->texels[tx->offs[0] + size_t(y) * W + x] >> 24);
					}
				return sum[1] == 0 ? 1 : sum[0] == 0 ? -1 : sum[0] * 10 >= sum[1] * 9 ? 2 : sum[0] * 20 <= sum[1] ? 0 : 1;
			};
			if (!ENV_ONCE("VF4_NO_2D_TRIM"))
				for (size_t i = 0; i < boxes.size(); i++)
				{
					const Box &b = boxes[i];
					if (b.ok && b.x1 - b.x0 >= 24 && b.y1 - b.y0 >= 24 && (sc.polys[b.poly].tsp >> 26) != 0x08) big.push_back(i);   // (0x08: opaque)
				}
			if (big.size() <= 64)
				for (size_t i : big)
					for (size_t j : big)
					{
						const Box &a = boxes[i], &b = boxes[j];
						if (i >= j || a.poly == b.poly) continue;
						const rend::Poly &pa = sc.polys[a.poly], &pb = sc.polys[b.poly];
						if (pa.tcw == pb.tcw || pa.tsp != pb.tsp || pa.list != pb.list || (b.poly > a.poly ? b.poly - a.poly : a.poly - b.poly) > 8) continue;
						auto cut = [&](float a0, float a1, float b0, float b1, float c0, float c1, float d0, float d1, int lo) {
							// (a and b along the overlap; c and d across it: the one inside the other gives way)
							const bool first = a0 < b0;
							const float over = first ? a1 - b0 : b1 - a0;
							if (over < 0.2f || over > 1.6f) return;
							const float both = std::min(c1, d1) - std::max(c0, d0);
							if (both < 8) return;
							const int ea = ends(i, lo + (first ? 1 : 0)), eb = ends(j, lo + (first ? 0 : 1));
							auto add = [&](bool cut_a) {
								const Cut c{cut_a ? i : j, lo + (cut_a == first ? 1 : 0), over};
								for (Cut &o : cuts)   // (a picture laid down twice finds its other copy's pieces too: each edge cut once)
									if (o.box == c.box && o.side == c.side) { o.by = std::max(o.by, c.by); return; }
								cuts.push_back(c);
							};
							// (one ends in an empty line, the blank margin of a picture's tile, over something of the other's:
							// nothing's lost without it, however the two lie; kept, the tile's edge fades into it when drawn finer,
							// the cross behind the 4 on Final Tuned's red title: issue 6 on rc6)
							if ((ea == -1) != (eb == -1)) { add(ea == -1); return; }
							// (lined up at either end: a row of like panels, the select's portraits, whose shadows fall on
							// the next one on purpose; a picture's pieces are cut to its shape, no two alike)
							if (std::fabs(c0 - d0) < 0.5f || std::fabs(c1 - d1) < 0.5f) return;
							if (both < 0.6f * std::min(c1 - c0, d1 - d0)) return;
							// (the piece cut: the shorter, when the other's solid to its edge; or the one that ends in an
							// empty line over a solid one)
							const bool short_a = c1 - c0 <= d1 - d0;
							if (!((short_a ? eb : ea) == 2 || (ea <= 0 && eb == 2) || (eb <= 0 && ea == 2))) return;
							add((short_a ? eb : ea) == 2 ? short_a : ea <= 0);
						};
						cut(a.x0, a.x1, b.x0, b.x1, a.y0, a.y1, b.y0, b.y1, 0);
						cut(a.y0, a.y1, b.y0, b.y1, a.x0, a.x1, b.x0, b.x1, 2);
					}
			for (const Cut &c : cuts)
			{
				Box &b = boxes[c.box];
				const bool across = c.side < 2, far = c.side & 1;
				float &lo = across ? b.x0 : b.y0, &hi = across ? b.x1 : b.y1;
				const float at = far ? hi : lo, to = far ? hi - c.by : lo + c.by, part = c.by / (hi - lo);
				const Side sd = side_of(c.box, c.side);
				const bool along_u = sd.along_u;
				const float edge = sd.edge, other = sd.other;
				const float tex = edge + (other - edge) * part;
				for (u32 vi : mine)
					if (&boxes[slot[find(vi)]] == &b)
					{
						rend::Vert &v = sc.verts[vi];
						float &pos = across ? v.x : v.y;
						if (std::fabs(pos - at) <= 0.01f) pos = to, (along_u ? v.u : v.v) = tex;
					}
				(far ? hi : lo) = to;
				float &t0 = along_u ? b.u0 : b.v0, &t1 = along_u ? b.u1 : b.v1;
				t0 = std::min(tex, other), t1 = std::max(tex, other);
			}
			for (u32 vi : mine)
			{
				const Box &b = boxes[slot[find(vi)]];
				if (!b.ok) continue;
				const u32 tsp = sc.polys[b.poly].tsp;
				const float tw = float(8u << ((tsp >> 3) & 7)), th = float(8u << (tsp & 7));
				const float sx = b.x1 - b.x0, sy = b.y1 - b.y0, nu = (b.u1 - b.u0) * tw, nv = (b.v1 - b.v0) * th;   // (the piece on screen, and in texels)
				if (sx < 1 || sy < 1 || nu < 2 || nv < 2) continue;
				// (a pixel's middle by the edge is half a fine pixel in: nu / sx / fine / 2 texels; half a texel's wanted)
				const float au = std::max(0.f, 0.5f - 0.5f * nu / sx / float(fine)) / tw, av = std::max(0.f, 0.5f - 0.5f * nv / sy / float(fine)) / th;
				rend::Vert &v = sc.verts[vi];
				v.u += v.u < (b.u0 + b.u1) / 2 ? au : -au;
				v.v += v.v < (b.v0 + b.v1) / 2 ? av : -av;
			}
			for (u32 vi : mine) root[vi] = NONE, slot[vi] = NONE;   // (as found, for the next scene)
		}
	}
	// (tests: VF4_LIST2D=1, each textured 2D polygon of each frame drawn: its texture's address, its box on the screen,
	// and the texture's place at the box's top left and bottom right corners (u,v: a sprite's source, flipped or not).
	// VF4_LIST2D=X0,Y0,X1,Y1: only those wholly inside that box of the game's 640 x 480, untextured ones too)
	if (static const char *list2d = getenv("VF4_LIST2D"); list2d && !last_rtt)
	{
		static float in[4] = {-1e30f, -1e30f, 1e30f, 1e30f};
		static const bool boxed = sscanf(list2d, "%f,%f,%f,%f", &in[0], &in[1], &in[2], &in[3]) == 4;
		std::vector<float> bx(sc.polys.size() * 4);
		std::vector<u32> tl(sc.polys.size(), 0), br(sc.polys.size(), 0);   // (the vertices nearest the box's two corners)
		for (size_t i = 0; i < sc.polys.size(); i++) bx[i * 4] = bx[i * 4 + 1] = 1e30f, bx[i * 4 + 2] = bx[i * 4 + 3] = -1e30f;
		for (const auto &list : sc.tris)
			for (const rend::Tri &t : list)
				for (u32 vi : t.v)
				{
					float *q = &bx[t.poly * 4];
					q[0] = std::min(q[0], sc.verts[vi].x), q[1] = std::min(q[1], sc.verts[vi].y);
					q[2] = std::max(q[2], sc.verts[vi].x), q[3] = std::max(q[3], sc.verts[vi].y);
				}
		for (const auto &list : sc.tris)
			for (const rend::Tri &t : list)
				for (u32 vi : t.v)
				{
					const float *q = &bx[t.poly * 4];
					auto d = [&](u32 v, float x, float y) { return std::fabs(sc.verts[v].x - x) + std::fabs(sc.verts[v].y - y); };
					if (!tl[t.poly] || d(vi, q[0], q[1]) < d(tl[t.poly] - 1, q[0], q[1])) tl[t.poly] = vi + 1;
					if (!br[t.poly] || d(vi, q[2], q[3]) < d(br[t.poly] - 1, q[2], q[3])) br[t.poly] = vi + 1;
				}
		for (size_t i = 0; i < sc.polys.size(); i++)
		{
			const rend::Poly &p = sc.polys[i];
			if (p.elan3d || (!p.texture && !boxed) || bx[i * 4] > 1e29f) continue;
			if (boxed && (bx[i * 4] < in[0] || bx[i * 4 + 1] < in[1] || bx[i * 4 + 2] > in[2] || bx[i * 4 + 3] > in[3])) continue;
			const rend::Vert &a = sc.verts[tl[i] - 1], &b = sc.verts[br[i] - 1];
			fprintf(stderr, "2d %zu list %u tex %06X tcw %08X tsp %08X box %.1f,%.1f-%.1f,%.1f uv %.4f,%.4f-%.4f,%.4f a %.2f\n", i, unsigned(p.list),
			        p.texture ? (p.tcw & 0x1FFFFF) << 3 : 0u, p.tcw, p.tsp, bx[i * 4], bx[i * 4 + 1], bx[i * 4 + 2], bx[i * 4 + 3], a.u, a.v, b.u, b.v, a.col[3]);
		}
	}
	// The first VF4 with a card in: Shun's drink count (the gourd, then its "x N" in the HUD's font) is drawn where the
	// card's name plate goes, over "PLAYER 1" and its RING NAME bar (a tester, issue 6; the later versions put the plate
	// elsewhere). The gourd and the count's pieces moved down to just below the plate, in that frame's 2D only.
	// (The gourd's sheet is loaded after the stage's own, 32 KB steps apart: 10148000 on nine stages, 10150000 on the
	// Harbor, the Cave, the Noh Stage and the Great Wall, 10158000 on another. By the first alone, the count stayed on the
	// plate on those five: issue 44. So by its piece of that sheet, 16 x 16 on the screen, the font's count right after it)
	if (gourd_below_plate && !last_rtt)
	{
		constexpr u32 GOURD = 0x10100000, GOURD_AT = 0x000F8000, FONT = 0x40143100, PLATE_BAR = 0x10127100;
		auto is_gourd = [&](u32 poly, float x0, float y0, float x1, float y1) {
			if (std::fabs(x1 - x0 - 16) > 0.5f || std::fabs(y1 - y0 - 16) > 0.5f) return false;
			if (poly + 1 >= sc.polys.size() || sc.polys[poly + 1].elan3d || sc.polys[poly + 1].tcw != FONT) return false;
			float u0 = 1e30f, v0 = 1e30f, u1 = -1e30f, v1 = -1e30f;
			for (const auto &list : sc.tris)
				for (const rend::Tri &t : list)
					if (t.poly == poly)
						for (u32 vi : t.v)
							u0 = std::min(u0, sc.verts[vi].u), v0 = std::min(v0, sc.verts[vi].v), u1 = std::max(u1, sc.verts[vi].u), v1 = std::max(v1, sc.verts[vi].v);
			return std::fabs(u0 - 0.90625f) < 0.01f && std::fabs(u1 - 0.96875f) < 0.01f && std::fabs(v0 - 0.5f) < 0.01f && std::fabs(v1 - 0.625f) < 0.01f;
		};
		auto box = [&](u32 poly, float &x0, float &y0, float &x1, float &y1) {
			x0 = y0 = 1e30f, x1 = y1 = -1e30f;
			for (const auto &list : sc.tris)
				for (const rend::Tri &t : list)
					if (t.poly == poly)
						for (u32 vi : t.v)
							x0 = std::min(x0, sc.verts[vi].x), y0 = std::min(y0, sc.verts[vi].y), x1 = std::max(x1, sc.verts[vi].x), y1 = std::max(y1, sc.verts[vi].y);
			return x0 < 1e29f;
		};
		for (u32 g = 0; g < sc.polys.size(); g++)
		{
			const rend::Poly &pg = sc.polys[g];
			float gx0, gy0, gx1, gy1;
			if (pg.elan3d || !pg.texture || (pg.tcw & ~GOURD_AT) != GOURD || !box(g, gx0, gy0, gx1, gy1) || !is_gourd(g, gx0, gy0, gx1, gy1)) continue;
			float below = -1;   // (the plate's bottom, where one of its bars covers the gourd)
			for (u32 q = 0; q < sc.polys.size(); q++)
			{
				float x0, y0, x1, y1;
				if (sc.polys[q].elan3d || sc.polys[q].tcw != PLATE_BAR || !box(q, x0, y0, x1, y1)) continue;
				if (x0 < gx1 && x1 > gx0 && y0 < gy1 && y1 > gy0) below = std::max(below, y1);
			}
			if (below < 0) continue;
			const float dy = below + 4 - gy0;
			std::vector<u32> moved{g};   // (the count: the font's pieces just after it, on its row, beside it)
			for (u32 q = g + 1; q < sc.polys.size() && q <= g + 12; q++)
			{
				float x0, y0, x1, y1;
				if (sc.polys[q].elan3d || sc.polys[q].tcw != FONT || !box(q, x0, y0, x1, y1)) break;
				if (y0 < gy0 - 4 || y1 > gy1 + 4 || x0 < gx0 || x1 > gx1 + 48) break;
				moved.push_back(q);
			}
			std::vector<u32> vs;
			for (const auto &list : sc.tris)
				for (const rend::Tri &t : list)
					if (std::find(moved.begin(), moved.end(), t.poly) != moved.end()) vs.insert(vs.end(), t.v, t.v + 3);
			std::sort(vs.begin(), vs.end());
			vs.erase(std::unique(vs.begin(), vs.end()), vs.end());
			for (u32 vi : vs) sc.verts[vi].y += dy;
		}
	}
	// HUD off: in a frame with the Elan's 3D, the TA's textured 2D (the energy bars, timer, names, round calls) left
	// out; 2D across the whole width (fades, letterbox bars), untextured 2D, the 3D, its shadows and the background
	// plane drawn as ever. Frames of 2D only (menus, selects) as they are.
	if ((hide_2d || free_view.on) && !last_rtt && std::any_of(sc.polys.begin(), sc.polys.end(), [](const rend::Poly &p) { return p.elan3d; }))
	{
		static thread_local std::vector<float> span;   // each polygon's leftmost and rightmost x
		span.assign(sc.polys.size() * 2, 0);
		for (size_t i = 0; i < sc.polys.size(); i++) span[i * 2] = 1e30f, span[i * 2 + 1] = -1e30f;
		for (const auto &list : sc.tris)
			for (const rend::Tri &t : list)
				for (u32 vi : t.v)
				{
					span[t.poly * 2] = std::min(span[t.poly * 2], sc.verts[vi].x);
					span[t.poly * 2 + 1] = std::max(span[t.poly * 2 + 1], sc.verts[vi].x);
				}
		auto hud = [&](const rend::Tri &t) {
			const rend::Poly &p = sc.polys[t.poly];
			const bool full_width = span[t.poly * 2] <= 0.5f && span[t.poly * 2 + 1] >= 639.5f;
			return t.poly < bg_first && !p.elan3d && p.texture && !full_width;
		};
		// a 2D picture over most of the screen (the title over its stage, a ranking) is a screen of its own, not
		// the HUD: kept. 16 x 16 cells, a cell counted if any of it is covered.
		u8 cells[40 * 30] = {};
		for (const auto &list : sc.tris)
			for (const rend::Tri &t : list)
				if (hud(t))
				{
					float y0 = 1e30f, y1 = -1e30f;
					for (u32 vi : t.v) y0 = std::min(y0, sc.verts[vi].y), y1 = std::max(y1, sc.verts[vi].y);
					const int cx0 = std::clamp(int(span[t.poly * 2] / 16), 0, 39), cx1 = std::clamp(int(span[t.poly * 2 + 1] / 16), 0, 39);
					const int cy0 = std::clamp(int(y0 / 16), 0, 29), cy1 = std::clamp(int(y1 / 16), 0, 29);
					for (int cy = cy0; cy <= cy1; cy++)
						for (int cx = cx0; cx <= cx1; cx++) cells[cy * 40 + cx] = 1;
				}
		if (hide_2d_all || free_view.on || std::count(cells, cells + 40 * 30, (u8)1) < 40 * 30 * 4 / 10)
			for (auto &list : sc.tris)
				list.erase(std::remove_if(list.begin(), list.end(), hud), list.end());
	}

	if (last_rtt)
	{
		if (hide_near.on && hide_near.alone) return;   // (a stage's reflection, with no stage)
		overlays(false);
		render_to_texture(frame, vram, tv);
		return;
	}

	// (tests: VF4_ELAN_RANGE_CHECK=1: the 3D's vertices are those the scene says, and no 2D's is among them)
	if (ENV_ONCE("VF4_ELAN_RANGE_CHECK"))
		for (const auto &list : sc.tris)
			for (const rend::Tri &t : list)
				for (u32 vi : t.v)
					if (sc.polys[t.poly].elan3d != (vi >= sc.elan_from && vi < sc.elan_to))
						fprintf(stderr, "render: vertex %u of a %s polygon, the Elan's %u to %u\n", vi, sc.polys[t.poly].elan3d ? "3D" : "2D", sc.elan_from, sc.elan_to), abort();

	// Widescreen: the Elan's 3D is projected as for 640 wide and simply shows further out at the sides; 2D stays
	// in the middle, except full-width fades and strips, which are stretched (below)
	int W = shape_width(shape), xo = (W - 640) / 2, S = std::max(1, scale);
	bool full_picture = false;   // widescreen: an opaque 2D picture covers the 4:3 screen
	bool edges_carried = false;  // (a full picture's edges carried to the sides: they show it, not the plane)
	bool verts_scaled = false;   // (the vertices in the picture's own pixels already)
	float picture_z = 1e30f;     // (its furthest depth: what's further back is hidden by it)
	if (width != W * S || height != 480 * S)
	{
		width = W * S;
		height = 480 * S;
		image.assign((size_t)width * height, 0);
	}
	if (xo)
	{
		// each 2D polygon's extent: full-width ones are stretched if untextured (fades) or a strip under half the
		// screen tall (letterbox bars, banners); full-screen 2D pictures keep their shape
		static thread_local std::vector<float> ext;
		ext.assign(sc.polys.size() * 4, 0);
		for (size_t i = 0; i < sc.polys.size(); i++)
			ext[i * 4] = ext[i * 4 + 2] = 1e30f, ext[i * 4 + 1] = ext[i * 4 + 3] = -1e30f;
		const int lists[3] = {rend::L_OPAQUE, rend::L_PUNCH, rend::L_TRANS};
		// (only the 2D's: nothing below reads a 3D polygon's, and the 3D is most of the triangles. Kept, in the lists' order,
		// for the looks below: each went through the whole scene again for its few hundred)
		static thread_local std::vector<rend::Tri> flat;
		flat.clear();
		for (int l : lists)
			for (const rend::Tri &t : sc.tris[l])
			{
				if (sc.polys[t.poly].elan3d) continue;
				flat.push_back(t);
				float *e = &ext[t.poly * 4];
				for (u32 vi : t.v)
				{
					const rend::Vert &v = sc.verts[vi];
					e[0] = std::min(e[0], v.x); e[1] = std::max(e[1], v.x);
					e[2] = std::min(e[2], v.y); e[3] = std::max(e[3], v.y);
				}
			}
		// A piece the game keeps just off the 4:3 screen's edge stays off the wider one's. The game draws a few
		// untextured ones a pixel wide at x -1 to 0, the top two lines (every screen: its lists' first polygons), where
		// an arcade monitor never showed them; the wider picture shows that strip, and there was a dot at the top
		// left, one game pixel, plain over a white screen (a GitHub report, 12 Dec). Untextured, wholly outside the
		// 4:3 width and no more than 2 pixels wide: moved out by the strip's width. VF4_WS_KEEP_DOT=1: as before.
		if (!ENV_ONCE("VF4_WS_KEEP_DOT"))
		{
			static thread_local std::vector<u8> moved;
			moved.assign(sc.verts.size(), 0);
			for (const rend::Tri &t : flat)
			{
				const rend::Poly &p = sc.polys[t.poly];
				const float *e = &ext[t.poly * 4];
				if (p.texture || e[0] > 1e29f || e[1] - e[0] > 2.f) continue;
				const bool left = e[1] <= 0.f, right = e[0] >= 640.f;
				if (!left && !right) continue;
				for (u32 vi : t.v)
				{
					if (moved[vi]) continue;
					moved[vi] = 1;
					sc.verts[vi].x += left ? -(float)xo : (float)xo;
				}
			}
		}
		// a translucent picture added onto what's behind it (destination factor one: a glow, a flash) hides nothing:
		// not counted as covering the screen; its edges are carried to the sides instead (below), so they glow with it
		auto additive = [&](const rend::Poly &p) { return p.list == rend::L_TRANS && ((p.tsp >> 26) & 7) == 1; };
		// (a glow: one over the 4:3 screen's whole width, more than half its height)
		auto is_glow = [&](const rend::Poly &p, const float *e) {
			return !p.elan3d && p.texture && additive(p) && e[0] <= 0.5f && e[1] >= 639.5f && e[3] - e[2] > 240.f;
		};
		// a strip drawn in pieces side by side (VF4's game over bars, in halves): the pieces at the same rows that
		// together run the 4:3 width are stretched as one. VF4_WS_NOROWS=1 turns it off.
		static thread_local std::vector<u8> row_full;
		row_full.assign(sc.polys.size(), 0);
		if (!ENV_ONCE("VF4_WS_NOROWS"))
		{
			std::vector<size_t> ps;
			for (size_t i = 0; i < sc.polys.size(); i++)
			{
				const float *e = &ext[i * 4];
				if (!sc.polys[i].elan3d && sc.polys[i].texture && e[0] < 1e29f && e[3] - e[2] <= 80.f && e[1] - e[0] >= 16.f) ps.push_back(i);   // (bars: not the selects' backdrop bands)
			}
			for (size_t a : ps)
			{
				const float *ea = &ext[a * 4];
				if (ea[0] > 0.5f || ea[1] >= 639.5f) continue;   // (from the left edge, not already across)
				float reach = ea[1];
				std::vector<size_t> row{a};
				for (bool grew = true; grew && reach < 639.5f;)
				{
					grew = false;
					for (size_t b : ps)
					{
						const float *eb = &ext[b * 4];
						if (std::fabs(eb[2] - ea[2]) > 0.5f || std::fabs(eb[3] - ea[3]) > 0.5f) continue;
						if (eb[0] <= reach + 0.5f && eb[1] > reach) { reach = eb[1], row.push_back(b), grew = true; }
					}
				}
				if (reach >= 639.5f && row.size() <= 2)   // (halves: a band in many tiles is carried as an edge panel, below)
				{
					// (and any other piece at those rows within the width: a second layer of the same bar, as one)
					for (size_t b : ps)
					{
						const float *eb = &ext[b * 4];
						if (std::fabs(eb[2] - ea[2]) <= 0.5f && std::fabs(eb[3] - ea[3]) <= 0.5f && eb[0] >= -0.5f && eb[1] <= 640.5f &&
						    std::find(row.begin(), row.end(), b) == row.end())
							row.push_back(b);
					}
					for (size_t b : row)
					{
						row_full[b] = 1;
						if (ENV_ONCE("VF4_WSDBG")) fprintf(stderr, "ws: a strip in pieces: %zu, x %.0f..%.0f, y %.0f..%.0f\n", b, ext[b * 4], ext[b * 4 + 1], ext[b * 4 + 2], ext[b * 4 + 3]);
					}
				}
			}
		}
		bool glow = false;
		static thread_local std::vector<u8> seen;
		seen.assign(sc.verts.size(), 0);
		u8 cells[40 * 30] = {};
		float area[40 * 30] = {};
		static thread_local std::vector<u8> counted;   // (a polygon's area once, not once a triangle)
		counted.assign(sc.polys.size(), 0);
		for (const rend::Tri &t : flat)   // (the 2D's only, as below)
			{
				const rend::Poly &p = sc.polys[t.poly];
				const float *e = &ext[t.poly * 4];
				const bool first = !counted[t.poly];
				counted[t.poly] = 1;
				// 2D pictures: if together they cover the 4:3 screen (the title, built from tiles), what's behind them
				// was never meant to show, so the frame stays 4:3 (below); 16 x 16 cells, a cell covered whole by
				// the pictures together (by area: tiles whose seams don't fall on the cells' edges, as the Evolution
				// stage fly-in's overhead picture, still cover it)
				if (first && !p.elan3d && p.texture && additive(p))
				{
					glow = glow || is_glow(p, e);
				}
				else if (first && !p.elan3d && p.texture && e[1] - e[0] >= 16.f && e[3] - e[2] >= 16.f)
				{
					picture_z = std::min(picture_z, sc.verts[t.v[0]].z);
					const int cx0 = std::max(0, (int)(e[0] / 16)), cx1 = std::min(39, (int)((e[1] - 0.01f) / 16));
					const int cy0 = std::max(0, (int)(e[2] / 16)), cy1 = std::min(29, (int)((e[3] - 0.01f) / 16));
					for (int cy = cy0; cy <= cy1; cy++)
						for (int cx = cx0; cx <= cx1; cx++)
						{
							const float ox = std::min(e[1], cx * 16.f + 16) - std::max(e[0], cx * 16.f);
							const float oy = std::min(e[3], cy * 16.f + 16) - std::max(e[2], cy * 16.f);
							if (ox > 0 && oy > 0) area[cy * 40 + cx] += ox * oy;
						}
				}
				if (!row_full[t.poly] && (p.elan3d || e[0] > 0.5f || e[1] < 639.5f || (p.texture && e[3] - e[2] > 240.f)))
					continue;
				for (u32 vi : t.v)
				{
					if (seen[vi]) continue;
					seen[vi] = 1;
					float &x = sc.verts[vi].x;
					if (row_full[t.poly]) x = 320.f + (x - 320.f) * (640.f + 2.f * xo) / 640.f;   // (a strip in pieces: widened as one about the middle)
					else if (x <= 0.5f) x = (float)-xo;
					else if (x >= 639.5f) x = 640.f + xo;
				}
			}
		if (const char *d = ENV_ONCE("VF4_WSDBG"); d && atoi(d) >= 2)   // (VF4_WSDBG=2: every 2D polygon's extent too)
			for (size_t i = 0; i < sc.polys.size(); i++)
				if (!sc.polys[i].elan3d && ext[i * 4] < 1e29f)
					fprintf(stderr, "ws: 2D poly %zu list %d tex %d x %.1f..%.1f y %.1f..%.1f\n", i, sc.polys[i].list, sc.polys[i].texture, ext[i * 4], ext[i * 4 + 1], ext[i * 4 + 2], ext[i * 4 + 3]);
		for (int c = 0; c < 40 * 30; c++)
			if (area[c] >= 192.f) cells[c] = 1;   // (three quarters of 16 x 16: a few lines between a letterbox bar
			                                       // and the picture under it, the fly-in's, still covered)
		const int cover = (int)std::count(cells, cells + 40 * 30, (u8)1);
		full_picture = cover == 40 * 30;
		if (ENV_ONCE("VF4_WSDBG")) fprintf(stderr, "ws: 2D cover %d of 1200 cells; background plane %s\n", cover, bg_first < sc.polys.size() && sc.polys[bg_first].texture ? "textured" : "untextured");
		// A 2D screen covering (nearly) all of 4:3 (the character selects): its backdrops, the 2D pictures at one
		// depth that between them span the 4:3 screen's width (the sky, the grid over it, Final Tuned's fire), are
		// widened to 16:9; what's on them (portraits, names, the faces) keeps its shape in the middle. Without a
		// backdrop, a screen covered whole stays 4:3 (full_picture). VF4_WS_NOBACKDROP=1 turns it off.
		if (cover >= 40 * 30 * 9 / 10 && !ENV_ONCE("VF4_WS_NOBACKDROP"))
		{
			struct Layer { float z; uint64_t cols; bool picture; };
			static thread_local std::vector<Layer> layers;
			layers.clear();
			auto layer_of = [&](float z) -> Layer & {
				for (Layer &l : layers)
					if (l.z == z) return l;
				layers.push_back({z, 0, false});
				return layers.back();
			};
			for (int l : lists)
				for (const rend::Tri &t : sc.tris[l])
				{
					const rend::Poly &p = sc.polys[t.poly];
					const float *e = &ext[t.poly * 4];
					if (p.elan3d || !p.texture || e[1] - e[0] < 16.f) continue;
					int cx0 = std::max(0, (int)std::ceil((e[0] - 0.5f) / 16)), cx1 = std::min(40, (int)std::floor((e[1] + 0.5f) / 16));
					Layer &ly = layer_of(sc.verts[t.v[0]].z);
					for (int cx = cx0; cx < cx1; cx++) ly.cols |= 1ull << cx;
					// one picture over most of the screen (a cart's character profile, the portrait in it) keeps its
					// shape: its depth is no backdrop
					if (e[1] - e[0] >= 480.f && e[3] - e[2] >= 360.f) ly.picture = true;
				}
			// the backdrops: the full-width depths behind every other picture (2D depths: further back, smaller)
			const uint64_t all = (1ull << 40) - 1;
			float front = 1e30f;
			for (const Layer &ly : layers)
				if (ly.cols != all || ly.picture) front = std::min(front, ly.z);
			const float k = (float)W / 640.f;
			int widened = 0;
			for (int l : lists)
				for (const rend::Tri &t : sc.tris[l])
				{
					const rend::Poly &p = sc.polys[t.poly];
					const float z = sc.verts[t.v[0]].z;
					if (p.elan3d || z >= front) continue;
					const Layer &ly = layer_of(z);
					if (ly.cols != all || ly.picture) continue;
					widened++;
					for (u32 vi : t.v)
					{
						if (seen[vi]) continue;   // a full-width strip already reaches the edges
						seen[vi] = 3;
						float &x = sc.verts[vi].x;
						x = 320.f + (x - 320.f) * k;
					}
				}
			if (ENV_ONCE("VF4_WSDBG")) fprintf(stderr, "ws: backdrop %d triangles widened (%zu depths)\n", widened, layers.size());
			if (widened)
				full_picture = false;
		}
		// The Evolution title's vignette: a see-through picture over the whole 4:3 screen in a few big tiles at one
		// depth, the logo drawn into it, shading a tilted oval. Carried out, its edge texels made flat stripes in the
		// sides; stretched, the logo stretched with it. Its sides are made instead (once for the picture, kept in the
		// texture cache as made textures, so every renderer draws them): each side texel takes the shade that the oval's
		// shade at its distance out on the oval (an ellipse fitted to the picture), white inside, grey outside, so the
		// oval carries on into the sides. VF4_WS_NOOVAL=1 turns it off.
		bool oval_sides = false;
		if (!ENV_ONCE("VF4_WS_NOOVAL"))
		{
			std::vector<u32> tiles;
			float tz = 0;
			{
				struct Span { float z; std::vector<u8> cells; std::vector<u32> polys; };
				std::vector<Span> spans;
				for (const rend::Tri &t : sc.tris[rend::L_TRANS])
				{
					const rend::Poly &p = sc.polys[t.poly];
					const float *e = &ext[t.poly * 4];
					if (p.elan3d || !p.texture || additive(p) || e[1] - e[0] < 100.f || e[3] - e[2] < 200.f) continue;
					const float z = sc.verts[t.v[0]].z;
					Span *sp = nullptr;
					for (Span &q : spans) if (q.z == z) sp = &q;
					if (!sp) { spans.push_back({z, std::vector<u8>(40 * 30, 0), {}}); sp = &spans.back(); }
					if (std::find(sp->polys.begin(), sp->polys.end(), t.poly) == sp->polys.end()) sp->polys.push_back(t.poly);
					const int cx0 = std::max(0, (int)std::ceil((e[0] - 0.5f) / 16)), cx1 = std::min(40, (int)std::floor((e[1] + 0.5f) / 16));
					const int cy0 = std::max(0, (int)std::ceil((e[2] - 0.5f) / 16)), cy1 = std::min(30, (int)std::floor((e[3] + 0.5f) / 16));
					for (int cy = cy0; cy < cy1; cy++)
						for (int cx = cx0; cx < cx1; cx++) sp->cells[cy * 40 + cx] = 1;
				}
				for (const Span &q : spans)
					if (q.polys.size() <= 8 && std::count(q.cells.begin(), q.cells.end(), (u8)1) == 40 * 30) { tiles = q.polys; tz = q.z; break; }
			}
			// the picture's textures (their bytes' hashes) and the background colour under it: the sides made again
			// only when one changes, or the sides' width
			float bg[3] = {1, 1, 1};
			for (const rend::Tri &t : sc.tris[rend::L_OPAQUE])
				if (t.poly == bg_first) { for (int k = 0; k < 3; k++) bg[k] = sc.verts[t.v[0]].col[k]; break; }
			std::vector<const rend::Texture *> texs;
			u64 key = 0xCBF29CE484222325ull ^ (u64)xo;
			// (the render-to-texture results' places as they are now before the textures are read: the list from the
			// last picture may point at ones since dropped; overlays() itself, which ages them, runs once, later)
			if (!tiles.empty())
			{
				st->tex.overlays.clear();
				for (const auto &r : st->rtts) st->tex.overlays.push_back({r.addr, &r.data});
			}
			for (u32 pi : tiles)
			{
				const rend::Poly &p = sc.polys[pi];
				const rend::Texture *tx = st->tex.get(p.tcw, p.tsp, vram, frame.pvr);
				texs.push_back(tx);
				key = (key ^ (tx ? tx->content : 0)) * 0x100000001B3ull;
				// (what the picture's made from besides: each tile's corners, their uvs and colours, so a fade or a
				// move in the tiles makes them again; not the polygon's number, which other 2D before it moves)
				for (const rend::Tri &t : sc.tris[rend::L_TRANS])
					if (t.poly == pi)
						for (u32 vi : t.v)
						{
							const rend::Vert &v = sc.verts[vi];
							const float q[7] = {v.x, v.y, v.u * 1024.f, v.v * 1024.f, v.col[0] * 64.f, v.col[1] * 64.f, v.col[2] * 64.f};
							for (float f : q) key = (key ^ (u64)(int64_t)std::lround(f)) * 0x100000001B3ull;
						}
			}
			for (int k = 0; k < 3; k++) key = (key ^ (u64)(bg[k] * 255.f)) * 0x100000001B3ull;
			bool usable = !tiles.empty() && std::all_of(texs.begin(), texs.end(), [](const rend::Texture *t) { return t && !t->texels.empty(); });
			u64 &made_key = st->made_key, &not_key = st->not_key;   // (the picture the sides were made for; one found no vignette)
			const int TW = xo <= 128 ? 128 : xo <= 256 ? 256 : xo <= 512 ? 512 : 1024;   // (Fit's widest: 544)
			if (usable && (bg[0] + bg[1] + bg[2] < 2.4f || key == not_key)) usable = false;   // (a vignette is over a light background)
			if (usable && made_key != key)
			{
				// the 4:3 picture as it shows: each tile's texels (nearest), its vertex colour, over the background
				std::vector<float> pic(640 * 480 * 3, 0.f);
				for (int c = 0; c < 640 * 480; c++) for (int k = 0; k < 3; k++) pic[c * 3 + k] = bg[k] * 255.f;
				for (size_t ti = 0; ti < tiles.size(); ti++)
				{
					const rend::Texture &tx = *texs[ti];
					for (const rend::Tri &t : sc.tris[rend::L_TRANS])
					{
						if (t.poly != tiles[ti]) continue;
						const rend::Vert &a = sc.verts[t.v[0]], &b = sc.verts[t.v[1]], &c = sc.verts[t.v[2]];
						const float det = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
						if (std::fabs(det) < 1e-3f) continue;
						const int x0 = std::max(0, (int)std::floor(std::min({a.x, b.x, c.x}))), x1 = std::min(640, (int)std::ceil(std::max({a.x, b.x, c.x})));
						const int y0 = std::max(0, (int)std::floor(std::min({a.y, b.y, c.y}))), y1 = std::min(480, (int)std::ceil(std::max({a.y, b.y, c.y})));
						for (int y = y0; y < y1; y++)
							for (int x = x0; x < x1; x++)
							{
								const float px = x + 0.5f, py = y + 0.5f;
								const float l1 = ((px - a.x) * (c.y - a.y) - (c.x - a.x) * (py - a.y)) / det;
								const float l2 = ((b.x - a.x) * (py - a.y) - (px - a.x) * (b.y - a.y)) / det, l0 = 1 - l1 - l2;
								if (l0 < -1e-4f || l1 < -1e-4f || l2 < -1e-4f) continue;
								const float u = a.u * l0 + b.u * l1 + c.u * l2, v = a.v * l0 + b.v * l1 + c.v * l2;
								const int tx_ = std::clamp((int)std::floor(u * tx.w), 0, (int)tx.w - 1), ty_ = std::clamp((int)std::floor(v * tx.h), 0, (int)tx.h - 1);
								const u32 te = tx.texels[tx.offs[0] + ty_ * tx.w + tx_];
								const float al = (te >> 24) / 255.f;
								for (int k = 0; k < 3; k++)
								{
									const float tc = ((te >> (8 * k)) & 255) * a.col[k];
									float &o = pic[(y * 640 + x) * 3 + k];
									o = al * tc + (1 - al) * o;
								}
							}
					}
				}
				// smoothed (a box 9 across, by a summed table): the shade without the grain
				std::vector<double> sat(641 * 481 * 3, 0.0);
				for (int y = 0; y < 480; y++)
					for (int x = 0; x < 640; x++)
						for (int k = 0; k < 3; k++)
							sat[((y + 1) * 641 + x + 1) * 3 + k] = pic[(y * 640 + x) * 3 + k] + sat[(y * 641 + x + 1) * 3 + k]
								+ sat[((y + 1) * 641 + x) * 3 + k] - sat[(y * 641 + x) * 3 + k];
				auto smooth = [&](int x, int y, int k, int r) {
					const int xa = std::max(0, x - r), xb = std::min(640, x + r + 1), ya = std::max(0, y - r), yb = std::min(480, y + r + 1);
					const double s = sat[(yb * 641 + xb) * 3 + k] - sat[(ya * 641 + xb) * 3 + k] - sat[(yb * 641 + xa) * 3 + k] + sat[(ya * 641 + xa) * 3 + k];
					return (float)(s / ((xb - xa) * (yb - ya)));
				};
				auto lum = [&](int x, int y) { return (smooth(x, y, 0, 6) + smooth(x, y, 1, 6) + smooth(x, y, 2, 6)) / 3; };
				// a vignette: light in the middle, darker toward both side edges (else not this: the VF4 cart's ACCESS
				// ring, also big see-through tiles over the screen, is dark)
				float mid = 0, edges = 0;
				for (int y = 60; y < 420; y += 20) { mid += lum(320, y); edges += (lum(8, y) + lum(631, y)) / 2; }
				mid /= 18, edges /= 18;
				const bool vignette = mid >= 200.f && mid - edges >= 30.f;
				if (ENV_ONCE("VF4_WSDBG")) fprintf(stderr, "ws: big see-through tiles over the screen: middle %.0f, edges %.0f%s\n", mid, edges, vignette ? ", a vignette" : "");
				if (!vignette) not_key = key;
				// the oval itself: a tilted ellipse fitted to where the shade crosses halfway between the middle and the
				// edges (its centre, tilt, width and height the ones that put those crossings on one ellipse), then the
				// picture's shade by how far out on that ellipse each texel is: white inside, the picture's grey outside
				if (vignette)
				{
					std::vector<float> L(640 * 480);
					for (int y = 0; y < 480; y++) for (int x = 0; x < 640; x++) L[y * 640 + x] = lum(x, y);
					const float T = (mid + edges) / 2;
					std::vector<std::pair<float, float>> pts;
					for (int y = 12; y < 468; y += 2)
						for (int x = 8; x < 631; x++)
							if ((L[y * 640 + x] - T) * (L[y * 640 + x + 1] - T) < 0) pts.push_back({x + 1.f, y + 0.5f});
					for (int x = 8; x < 632; x += 2)
						for (int y = 12; y < 467; y++)
							if ((L[y * 640 + x] - T) * (L[(y + 1) * 640 + x] - T) < 0) pts.push_back({x + 0.5f, y + 1.f});
					double wx = 0, wy = 0, ws = 0;
					for (int y = 12; y < 468; y++)
						for (int x = 0; x < 640; x++)
						{
							const double w = std::clamp((L[y * 640 + x] - edges) / std::max(1.f, mid - edges), 0.f, 1.f);
							wx += w * w * x, wy += w * w * y, ws += w * w;
						}
					float ecx = ws > 0 ? (float)(wx / ws) : 320.f, ecy = ws > 0 ? (float)(wy / ws) : 240.f, eth = 0, eq = 1;
					auto spread = [&](float cx, float cy, float th, float q) {
						const float c = std::cos(th), sn = std::sin(th);
						double t = 0, t2 = 0;
						for (const auto &pt : pts)
						{
							const float dx = pt.first - cx, dy = pt.second - cy, u = dx * c + dy * sn, v = (-dx * sn + dy * c) * q;
							const double r = std::sqrt(u * u + v * v);
							t += r, t2 += r * r;
						}
						const double m = t / std::max<size_t>(1, pts.size());
						return std::sqrt(std::max(0.0, t2 / std::max<size_t>(1, pts.size()) - m * m)) / std::max(1e-6, m);
					};
					auto fit_shape = [&]() {
						double bd = 1e30;
						for (int a = 0; a < 90; a++)
							for (int qi = 0; qi <= 60; qi++)
							{
								const float th = a * 3.14159265f / 90, q = 1.f + qi * 0.05f;
								const double d = spread(ecx, ecy, th, q);
								if (d < bd) bd = d, eth = th, eq = q;
							}
					};
					if (pts.size() >= 40)
					{
						fit_shape();
						double bd = 1e30;
						float bx = ecx, by = ecy;
						for (int oy = -60; oy <= 60; oy += 6)
							for (int ox = -90; ox <= 90; ox += 6)
							{
								const double d = spread(ecx + ox, ecy + oy, eth, eq);
								if (d < bd) bd = d, bx = ecx + ox, by = ecy + oy;
							}
						ecx = bx, ecy = by;
						fit_shape();
					}
					const float ec = std::cos(eth), es = std::sin(eth);
					auto erad = [&](float x, float y) {
						const float dx = x - ecx, dy = y - ecy, u = dx * ec + dy * es, v = (-dx * es + dy * ec) * eq;
						return std::sqrt(u * u + v * v);
					};
					// the shade by radius (bins of 2 texels out), from the whole picture but its letterbox rows
					const int NB = 600;
					std::vector<double> prof(NB * 3, 0.0), pn(NB, 0.0);
					for (int y = 12; y < 468; y++)
						for (int x = 0; x < 640; x++)
						{
							const int bi = std::min(NB - 1, (int)(erad(x + 0.5f, y + 0.5f) / 2));
							for (int k = 0; k < 3; k++) prof[bi * 3 + k] += smooth(x, y, k, 4);
							pn[bi] += 1;
						}
					int last = 0;
					for (int bi = 0; bi < NB; bi++) if (pn[bi] >= 20) last = bi;
					std::vector<float> shade(NB * 3);
					for (int bi = 0; bi < NB; bi++)
						for (int k = 0; k < 3; k++)
						{
							double t = 0, n = 0;   // (smoothed over neighbouring bins; past the picture's farthest, its grey held)
							for (int j = std::max(0, std::min(bi, last) - 4); j <= std::min(last, std::min(bi, last) + 4); j++) t += prof[j * 3 + k], n += pn[j];
							shade[bi * 3 + k] = n > 0 ? (float)(t / n) : edges;
						}
					// only darker going out (the picture's far corners have light patches): white inside, grey outside
					for (int bi = 1; bi < NB; bi++)
						if (shade[bi * 3] + shade[bi * 3 + 1] + shade[bi * 3 + 2] > shade[bi * 3 - 3] + shade[bi * 3 - 2] + shade[bi * 3 - 1])
							for (int k = 0; k < 3; k++) shade[bi * 3 + k] = shade[(bi - 1) * 3 + k];
					if (ENV_ONCE("VF4_WSDBG")) fprintf(stderr, "ws: the oval: centre %.0f,%.0f, tilt %.0f, height/width %.2f, %zu crossings, grey %.0f\n", ecx, ecy, eth * 57.3f, 1 / eq, pts.size(), shade[(NB - 1) * 3]);
					for (int side = 0; side < 2; side++)
					{
						const int ex = side ? 637 : 2, in = side ? -1 : 1;
						(void)in;
						rend::Texture &mt = st->tex.made[rend::TexCache::MADE | (u32)side];
						mt.w = TW;
						mt.h = 512;
						mt.levels = 1;
						mt.offs[0] = 0;
						mt.lw[0] = TW;
						mt.lh[0] = 512;
						mt.texels.assign((size_t)TW * 512, 0xFF000000u);
						mt.version = ++st->made_versions;
						std::vector<float> tone((size_t)xo * 480 * 3);
						for (int y = 0; y < 480; y++)
							for (int i = 0; i < xo; i++)
							{
								const float sx = side ? 640.f + i + 0.5f : -xo + i + 0.5f;
								const int bi = std::min(NB - 1, (int)(erad(sx, std::clamp(y, 12, 467) + 0.5f) / 2));
								for (int k = 0; k < 3; k++) tone[((size_t)y * xo + i) * 3 + k] = shade[bi * 3 + k];
							}
						// the column against the picture is the picture's own edge (its shade there): the blur's pinned to it
						std::vector<float> tmp(tone.size());
						const int near = side ? 0 : xo - 1;
						std::vector<float> pin(480 * 3);
						for (int y = 0; y < 480; y++)
							for (int k = 0; k < 3; k++)
							{
								float t = 0; int n = 0;   // (the edge column itself, averaged a little down the edge: no line at the join)
								for (int yy = std::max(12, y - 3); yy <= std::min(467, y + 3); yy++) t += pic[(yy * 640 + (side ? 639 : 0)) * 3 + k], n++;
								pin[y * 3 + k] = n ? t / n : 0.f;
							}
						for (int pass = 0; pass < 3; pass++)
						{
							for (int y = 0; y < 480; y++)
								for (int i = 0; i < xo; i++)
									for (int k = 0; k < 3; k++)
									{
										float t = 0; int n = 0;
										for (int j = std::max(0, i - 6); j <= std::min(xo - 1, i + 6); j++) t += tone[((size_t)y * xo + j) * 3 + k], n++;
										tmp[((size_t)y * xo + i) * 3 + k] = t / n;
									}
							for (int y = 0; y < 480; y++)
								for (int i = 0; i < xo; i++)
									for (int k = 0; k < 3; k++)
									{
										float t = 0; int n = 0;
										for (int yy = std::max(0, y - 6); yy <= std::min(479, y + 6); yy++) t += tmp[((size_t)yy * xo + i) * 3 + k], n++;
										tone[((size_t)y * xo + i) * 3 + k] = t / n;
									}
							for (int y = 0; y < 480; y++) for (int k = 0; k < 3; k++) tone[((size_t)y * xo + near) * 3 + k] = pin[y * 3 + k];
						}
						// the picture's grain beside its edges: how strong (its spread about the smoothed shade), the gentler
						// side's for both (the right edge's measured high where the shade turns fast there)
						auto grain_sd = [&](int sd) {
							double ge = 0;
							int ne = 0;
							for (int y = 20; y < 460; y += 2)
								for (int x = 2; x < 40; x += 2)
								{
									const int ix = sd ? 639 - x : x;
									float d = 0;
									for (int k = 0; k < 3; k++) d += (pic[(y * 640 + ix) * 3 + k] - smooth(ix, y, k, 3)) / 3;
									ge += d * d, ne++;
								}
							return (float)std::sqrt(ge / std::max(1, ne));
						};
						const float gsd = std::min(grain_sd(0), grain_sd(1)) * 0.8f;
						auto hnoise = [](int x, int y, int sd) {
							u32 h = (u32)x * 374761393u + (u32)y * 668265263u + (u32)sd * 2246822519u;
							h = (h ^ (h >> 13)) * 1274126177u;
							return ((h ^ (h >> 16)) & 0xFFFF) / 32767.5f - 1.f;
						};
						auto vnoise = [&](float x, float y, int sd) {
							const int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
							const float fx = x - x0, fy = y - y0;
							const float a = hnoise(x0, y0, sd), b = hnoise(x0 + 1, y0, sd), c = hnoise(x0, y0 + 1, sd), d = hnoise(x0 + 1, y0 + 1, sd);
							return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy;
						};
						auto noise = [&](int x, int y, int sd) { return (hnoise(x, y, sd + 7) * 0.8f + vnoise(x / 3.f, y / 3.f, sd) * 0.9f); };
						for (int y = 0; y < 480; y++)
							for (int i = 0; i < xo; i++)
							{
								// near the picture, blended into its edge's own shade (no line where the side starts)
								const int from = side ? i : xo - 1 - i;
								const float w = std::min(1.f, from / 48.f);
								// grain: made, not copied (copies repeat or fold somewhere): value noise at 1 and 3 texels, as
								// strong as the picture's own beside this edge, the same in each channel (the picture's is grey)
								const float grain = gsd * noise(i, y, side);
								u32 out = 0xFF000000u;
								for (int k = 0; k < 3; k++)
								{
									// (the picture's top and bottom rows, its letterbox bars, carried across as they are)
									const bool bar = y < 12 || y >= 468;
									const float edge_px = pic[(y * 640 + ex) * 3 + k];
									const float tn = bar ? edge_px : tone[((size_t)y * xo + i) * 3 + k] * w + pin[y * 3 + k] * (1 - w);
									out |= (u32)std::clamp((int)std::lround(tn + (bar ? 0.f : grain)), 0, 255) << (8 * k);
								}
								mt.texels[(size_t)y * TW + i] = out;
							}
						// (past the side's own texels, its last column and row repeated: a filtered sample at the join, at 2x
						// and up, reads them, so no dark line there)
						for (int y = 0; y < 480; y++)
							for (int i = xo; i < TW; i++) mt.texels[(size_t)y * TW + i] = mt.texels[(size_t)y * TW + xo - 1];
						for (int y = 480; y < 512; y++)
							std::copy_n(mt.texels.begin() + (ptrdiff_t)479 * TW, TW, mt.texels.begin() + (ptrdiff_t)y * TW);
					}
					made_key = key;
				}
			}
			if (usable && made_key == key && st->tex.made.count(rend::TexCache::MADE) && st->tex.made.count(rend::TexCache::MADE | 1))
			{
				// the tiles' own edges not carried (below): the made sides are drawn instead, at the picture's depth
				for (u32 pi : tiles)
					for (const rend::Tri &t : sc.tris[rend::L_TRANS])
						if (t.poly == pi) for (u32 vi : t.v) if (!seen[vi]) seen[vi] = 4;
				// (copies: the lists below grow, so nothing points into them)
				rend::Tri tt{};
				for (const rend::Tri &t : sc.tris[rend::L_TRANS]) if (t.poly == tiles[0]) { tt = t; break; }
				const rend::Vert tv0 = sc.verts[tt.v[0]], tv1 = sc.verts[tt.v[1]], tv2 = sc.verts[tt.v[2]];
				const bool ccw = (tv1.x - tv0.x) * (tv2.y - tv0.y) - (tv1.y - tv0.y) * (tv2.x - tv0.x) > 0;
				int usz = 0;
				while ((8 << usz) < TW) usz++;
				for (int side = 0; side < 2; side++)
				{
					rend::Poly wp = sc.polys[tiles[0]];
					wp.tcw = rend::TexCache::MADE | (u32)side;
					wp.list = rend::L_TRANS;
					wp.offset = false;
					wp.tsp = (wp.tsp & ~((0x3Fu << 26) | (3u << 17) | 0x3Fu)) | (1u << 29) | (3u << 15) | (1u << 19) | ((u32)usz << 3) | 6u;   // (opaque, clamped, no flip, its size)
					const u32 pi = (u32)sc.polys.size();
					sc.polys.push_back(wp);
					const u32 base = (u32)sc.verts.size();
					const float xa = side ? 640.f : (float)-xo, xb = side ? 640.f + xo : 0.f, uu = (float)xo / TW, vv = 480.f / 512.f;
					const float cs[4][4] = {{xa, 0, 0, 0}, {xb, 0, uu, 0}, {xa, 480, 0, vv}, {xb, 480, uu, vv}};
					for (const auto &c : cs)
					{
						rend::Vert v = tv0;
						v.x = c[0], v.y = c[1], v.z = tz, v.u = c[2], v.v = c[3];
						for (int k = 0; k < 4; k++) v.col[k] = 1.f, v.spc[k] = 0.f;
						sc.verts.push_back(v);
						seen.push_back(4);
					}
					// (wound as the tile's own: tl tr bl, tr br bl, or the other way)
					rend::Tri t1 = tt, t2 = tt;
					t1.poly = t2.poly = pi;
					if (ccw) { t1.v[0] = base, t1.v[1] = base + 1, t1.v[2] = base + 2; t2.v[0] = base + 1, t2.v[1] = base + 3, t2.v[2] = base + 2; }
					else { t1.v[0] = base, t1.v[1] = base + 2, t1.v[2] = base + 1; t2.v[0] = base + 1, t2.v[1] = base + 2, t2.v[2] = base + 3; }
					sc.tris[rend::L_TRANS].push_back(t1);
					sc.tris[rend::L_TRANS].push_back(t2);
					ext.insert(ext.end(), {xa, xb, 0.f, 480.f});
				}
				oval_sides = true;
				if (ENV_ONCE("VF4_WSDBG")) fprintf(stderr, "ws: the title's oval carried into made sides (%zu tiles)\n", tiles.size());
			}
		}
		// On those screens, 2D panels that meet the 4:3 screen's left or right edge (the VF4 select's white frame, the
		// Evolution select's info panel) are carried on to the 16:9 edge, their edge texels repeated, so they still
		// meet the edge. VF4_WS_NOEDGE=1 turns it off.
		// (and on a 2D picture over the whole screen: its own edges carried out, so the sides match it; and on any
		// screen, a glow over the whole width (Final Tuned's silhouette intro, the flash at a camera cut), carried out
		// from its own edges, on or a little past the 4:3 screen's, so the sides glow with the middle)
		// (or 8 in 10 over a flat, untextured background: Evolution's name entry, its watermark in pieces)
		// (no 3D in the frame: a flat plane behind the Elan's 3D isn't a flat background)
		const bool any_3d = std::any_of(std::begin(sc.tris), std::end(sc.tris), [&](const auto &list) {
			return std::any_of(list.begin(), list.end(), [&](const rend::Tri &t) { return sc.polys[t.poly].elan3d; });
		});
		const bool flat_bg = !any_3d && !(bg_first < sc.polys.size() && sc.polys[bg_first].texture);
		const bool panels = cover >= 40 * 30 * 9 / 10 || (flat_bg && cover >= 40 * 30 * 8 / 10 && !ENV_ONCE("VF4_WS_NOFLAT"));
		// (or a 2D picture on the 4:3 screen's edge, or past it: an Evolution attract card zoomed in, its tiles running
		// off the screen and covering only part of it, for the card's sides below)
		bool card_sides = false;   // (an attract card's sides made in its colour, below)
		bool edge_picture = false;
		for (size_t i = 0; i < sc.polys.size() && !edge_picture; i++)
		{
			const float *e = &ext[i * 4];
			edge_picture = !sc.polys[i].elan3d && sc.polys[i].texture && e[0] < 1e29f && e[3] - e[2] >= 40.f &&
			               (e[0] <= 0.5f || e[1] >= 639.5f) && !(e[0] <= 0.5f && e[1] >= 639.5f);
		}
		if ((panels || glow || edge_picture) && !ENV_ONCE("VF4_WS_NOEDGE"))
		{
			static thread_local std::vector<u8> done;
			static thread_local std::vector<rend::Tri> out;
			done.assign(sc.polys.size(), 0);
			int added = 0;
			// A frame's rim on the edge (the Evolution select's white rounded frame left of the timer: on the edge, run
			// past the screen's bottom, with the dark panel and bar inset behind it) isn't carried: its edge texels
			// made a block of white in the side, where the panels behind it now carry on. VF4_WS_RIMS=1 carries it.
			auto rim = [&](u32 pi, int side) {
				const float *e = &ext[pi * 4];
				if (!panels || ENV_ONCE("VF4_WS_RIMS") || e[3] < 496.f || e[2] > 400.f) return false;
				float pz = 0;
				bool have = false;
				for (int l : lists)
					for (const rend::Tri &t : sc.tris[l])
						if (t.poly == pi) { pz = sc.verts[t.v[0]].z; have = true; break; }
				if (!have) return false;
				for (int l : lists)
					for (const rend::Tri &t : sc.tris[l])
					{
						if (t.poly == pi) continue;
						const rend::Poly &q = sc.polys[t.poly];
						const float *f = &ext[t.poly * 4];
						if (q.elan3d || !q.texture || sc.verts[t.v[0]].z >= pz) continue;
						const float own = side ? f[1] : f[0];
						if (!(side ? own >= 639.5f && own <= 656.f : own <= 0.5f && own >= -16.f)) continue;
						if (std::min(f[3], 480.f) - std::max(f[2], e[2]) >= 64.f) return true;   // (a panel behind it, on the edge)
					}
				return false;
			};
			// Evolution's attract cards (a fighter's intro: one flat colour, red or blue, with black silhouettes, faces
			// and the name over it, in a few big tiles): their edge texels carried out made black stripes and bars in the
			// sides wherever a silhouette meets the edge. Their sides take the card's colour instead, flat, and the black
			// stays in the middle. A tile's texture is a card's if, but for dark texels, it's one strong colour.
			// VF4_WS_NOCARD=1 turns it off.
			static thread_local std::vector<u8> card_tile;
			card_tile.assign(sc.polys.size(), 0);
			float card[3] = {0, 0, 0};
			bool have_card = false;
			if (!ENV_ONCE("VF4_WS_NOCARD"))   // (3D may be behind it, hidden; a zoomed card covers only part of the screen)
			{
				struct CardInfo { bool ok; float col[3]; u64 n; bool dark; };
				static thread_local std::unordered_map<u64, CardInfo> seen_tex;   // (by decode: a texture looked at once)
				if (seen_tex.size() > 256) seen_tex.clear();
				st->tex.overlays.clear();
				for (const auto &r : st->rtts) st->tex.overlays.push_back({r.addr, &r.data});
				u64 best_n = 0;
				int tiles = 0, cards = 0;
				for (size_t pi = 0; pi < sc.polys.size(); pi++)
				{
					const rend::Poly &p = sc.polys[pi];
					const float *e = &ext[pi * 4];
					if (p.elan3d || !p.texture || e[0] > 1e29f || e[3] - e[2] < 40.f || (e[0] > 0.5f && e[1] < 639.5f) ||
					    (e[0] <= 0.5f && e[1] >= 639.5f)) continue;   // (across the whole width: stretched above, a letterbox bar)
					const rend::Texture *tx = st->tex.get(p.tcw, p.tsp, vram, frame.pvr);
					if (!tx || tx->texels.empty()) continue;
					tiles++;
					auto it = seen_tex.find(tx->version);
					if (it == seen_tex.end())
					{
						CardInfo ci{false, {0, 0, 0}, 0, false};
						static thread_local std::vector<u32> hist;
						hist.assign(4096, 0);
						u64 dark = 0, all = (u64)tx->w * tx->h;
						for (u64 i = 0; i < all; i++)
						{
							const u32 te = tx->texels[tx->offs[0] + i];
							const int r = te & 255, g = (te >> 8) & 255, b = (te >> 16) & 255;
							if ((te >> 24) < 128 || std::max({r, g, b}) < 64) { dark++; continue; }
							hist[(r >> 4) | (g >> 4) << 4 | (b >> 4) << 8]++;
						}
						const int top = (int)(std::max_element(hist.begin(), hist.end()) - hist.begin());
						const u64 lit = all - dark;
						ci.dark = lit < all / 100;   // (all dark: a letterbox bar above or below it, no part of the card)
						// (the top colour and the bins beside it: its own blend into the black at a silhouette's edge)
						// (and the rest of it the colour's own shades toward black: a silhouette's or a name's blurred edge,
						// the colour's channels alone lit, the others dark)
						const int tc[3] = {(top & 15) * 16 + 8, (top >> 4 & 15) * 16 + 8, (top >> 8 & 15) * 16 + 8};
						u64 fits = 0;
						for (u64 i = 0; i < all; i++)
						{
							const u32 te = tx->texels[tx->offs[0] + i];
							if ((te >> 24) < 128) { fits++; continue; }
							bool ok = true;
							for (int k = 0; k < 3 && ok; k++)
								if (tc[k] < 64 && int((te >> (8 * k)) & 255) >= 64) ok = false;
							fits += ok;
						}
						if (lit >= 256 && hist[top] >= lit / 2 && fits >= all * 97 / 100)
						{
							double s[3] = {0, 0, 0};
							for (u64 i = 0; i < all; i++)
							{
								const u32 te = tx->texels[tx->offs[0] + i];
								const int r = te & 255, g = (te >> 8) & 255, b = (te >> 16) & 255;
								if ((te >> 24) >= 128 && ((r >> 4) | (g >> 4) << 4 | (b >> 4) << 8) == top)
									s[0] += r, s[1] += g, s[2] += b;
							}
							for (int k = 0; k < 3; k++) ci.col[k] = (float)(s[k] / hist[top]);
							// (strong: a red or a blue, not a grey or a white panel)
							ci.ok = std::max({ci.col[0], ci.col[1], ci.col[2]}) - std::min({ci.col[0], ci.col[1], ci.col[2]}) >= 120.f;
							ci.n = hist[top];
						}
						it = seen_tex.emplace(tx->version, ci).first;
					}
					if (it->second.dark) { tiles--, card_tile[pi] = 2; continue; }   // (an all-black piece of it: its side the card's colour too)
					if (!it->second.ok) continue;
					card_tile[pi] = 1;
					cards++;
					if (it->second.n > best_n) { best_n = it->second.n; for (int k = 0; k < 3; k++) card[k] = it->second.col[k]; }
				}
				// (every tile on the edges a card's: a card on its own, not one picture among others)
				have_card = cards > 0 && cards == tiles;
				if (!have_card) std::fill(card_tile.begin(), card_tile.end(), (u8)0);
				else if (ENV_ONCE("VF4_WSDBG")) fprintf(stderr, "ws: card dark pieces %d\n", (int)std::count(card_tile.begin(), card_tile.end(), (u8)2));
				if (ENV_ONCE("VF4_WSDBG") && cards) fprintf(stderr, "ws: card tiles %d of %d on the edges, colour %.0f %.0f %.0f%s\n", cards, tiles, card[0], card[1], card[2], have_card ? "" : " (not a card)");
			}
			for (int l : lists)
			{
				std::vector<rend::Tri> &src = sc.tris[l];
				out.clear();
				size_t copied = 0;   // (how much of the list is in `out`: up to the last side added, the rest at the end; none added: left as it is)
				for (size_t i = 0; i < src.size(); i++)
				{
					const u32 pi = src[i].poly;
					if ((i + 1 < src.size() && src[i + 1].poly == pi) || done[pi])
						continue;   // (after a polygon's last triangle)
					done[pi] = 1;
					const rend::Poly p = sc.polys[pi];   // (a copy: a card's sides add polygons below)
					const float *e = &ext[pi * 4];
					if (p.elan3d || !p.texture || e[3] - e[2] < 4.f || (!panels && !is_glow(p, e)))
						continue;
					u32 vs[12];
					int nv = 0;
					for (size_t j = i + 1; j-- > 0 && src[j].poly == pi && nv <= 9;)
						for (u32 vi : src[j].v)
							if (std::find(vs, vs + nv, vi) == vs + nv) vs[nv++] = vi;
					for (int side = 0; side < 2; side++)
					{
						// a panel: on the 4:3 screen's edge; a glow: on it or a little past it, short of the side's edge
						const bool g = is_glow(p, e);
						// (a panel may run a little past the edge too: the VF4 select's striped bottom band ends 6 past it)
						const float own = side ? e[1] : e[0];
						const bool on = side ? own >= 639.5f && own <= 656.f : own <= 0.5f && own >= -16.f;
						const float edge = g || on ? own : side ? 640.f : 0.f;
						if (g ? (side ? own >= 640.f + xo : own <= -xo) : !on || rim(pi, side))
							continue;
						// its two corners on the edge (left as the game placed them), and the corner across from each
						u32 ev[2], pv[2];
						int ne = 0;
						for (int k = 0; k < nv; k++)
							if (std::fabs(sc.verts[vs[k]].x - edge) <= 0.5f && !seen[vs[k]] && ne < 2) ev[ne++] = vs[k];
						if (ne != 2 || std::fabs(sc.verts[ev[0]].y - sc.verts[ev[1]].y) < 2.f) continue;
						bool ok = true;
						for (int c = 0; c < 2 && ok; c++)
						{
							float best = 0;
							pv[c] = ev[c];
							for (int k = 0; k < nv; k++)
							{
								const rend::Vert &w = sc.verts[vs[k]];
								const float d = std::fabs(w.x - edge);
								if (std::fabs(w.y - sc.verts[ev[c]].y) < 0.5f && d > best) best = d, pv[c] = vs[k];
							}
							ok = best >= 1.f;
						}
						if (!ok) continue;
						// four corners, all sampling half a texel in from the edge
						const u32 base = (u32)sc.verts.size();
						for (int c = 0; c < 2; c++)
						{
							rend::Vert a = sc.verts[ev[c]];
							const rend::Vert &q = sc.verts[pv[c]];
							const float f = 0.5f / std::fabs(q.x - edge);
							a.u += (q.u - a.u) * f, a.v += (q.v - a.v) * f;
							rend::Vert b = a;
							b.x = side ? 640.f + xo : (float)-xo;
							sc.verts.push_back(a);
							sc.verts.push_back(b);
						}
						// (a detailed picture's edge, carried: its texels down the edge vary from one to the next (a photo, a
						// stage's panorama), where a bar, a fill or a fade's barely change. Its sides would show smeared, so the
						// picture is marked for the host's blurred sides: smear_sides. VF4_WS_NOSMEAR=1 leaves them carried)
						if (!smear_sides && !(have_card && card_tile[pi]) && e[3] - e[2] >= 40.f && !ENV_ONCE("VF4_WS_NOSMEAR"))
							if (const rend::Texture *tx = st->tex.get(p.tcw, p.tsp, vram, frame.pvr); tx && !tx->texels.empty() && tx->lw[0] && tx->lh[0])
							{
								const rend::Vert &c0 = sc.verts[base], &c1 = sc.verts[base + 2];
								auto lum = [&](float t) {
									const float u = c0.u + (c1.u - c0.u) * t, v = c0.v + (c1.v - c0.v) * t;
									const u32 x = (u32)std::clamp(int(u * tx->lw[0]), 0, int(tx->lw[0]) - 1), y = (u32)std::clamp(int(v * tx->lh[0]), 0, int(tx->lh[0]) - 1);
									const u32 te = tx->texels[tx->offs[0] + y * tx->lw[0] + x];
									return int(te & 255) * 3 + int((te >> 8) & 255) * 6 + int((te >> 16) & 255);   // (x10)
								};
								constexpr int N = 32;
								int jumps = 0, prev = lum(0.5f / N);
								for (int k = 1; k < N; k++) { const int l = lum((k + 0.5f) / N); if (std::abs(l - prev) >= 200) jumps++; prev = l; }
								// (8 to 22 of the 31: a picture. More is a fine pattern, a dither or a checker (the first VF4's
								// attract profiles' header band: 27), whose carried texels read as the band going on)
								const bool picture = jumps >= 8 && jumps <= 22;
								if (ENV_ONCE("VF4_WSDBG")) fprintf(stderr, "ws: carried edge of poly %u side %d: %d jumps of %d%s; x %.0f..%.0f y %.0f..%.0f tex %ux%u list %d\n", pi, side, jumps, N - 1, picture ? " (a picture: blurred sides)" : "", e[0], e[1], e[2], e[3], tx->w, tx->h, p.list);
								if (picture) smear_sides = true;
								// (a see-through picture over the whole screen whose edge isn't flat, nor a photo: Final Tuned's attract's
								// flash as a silhouette comes on, a coarse glow. Its edge carried showed as bands beside the glow's rings:
								// its side is the picture mirrored about the edge instead, so what's in the middle goes on into it, the owner's, 11 Dec)
								// (its flat side too, when its other side is such an edge: carried, the flat side took the rim's colour,
								// a step at the join beside a side that had none. The other edge's texels, read the same way)
								int far_jumps = 0;
								if (!picture && jumps == 0 && p.list == 2)
								{
									const rend::Vert &q0 = sc.verts[pv[0]], &q1 = sc.verts[pv[1]], &o0 = sc.verts[ev[0]], &o1 = sc.verts[ev[1]];
									const float f0 = 0.5f / std::fabs(q0.x - o0.x), f1 = 0.5f / std::fabs(q1.x - o1.x);
									const float u0 = q0.u + (o0.u - q0.u) * f0, v0 = q0.v + (o0.v - q0.v) * f0, u1 = q1.u + (o1.u - q1.u) * f1, v1 = q1.v + (o1.v - q1.v) * f1;
									auto lum2 = [&](float t) {
										const float u = u0 + (u1 - u0) * t, v = v0 + (v1 - v0) * t;
										const u32 x = (u32)std::clamp(int(u * tx->lw[0]), 0, int(tx->lw[0]) - 1), y = (u32)std::clamp(int(v * tx->lh[0]), 0, int(tx->lh[0]) - 1);
										const u32 te = tx->texels[tx->offs[0] + y * tx->lw[0] + x];
										return int(te & 255) * 3 + int((te >> 8) & 255) * 6 + int((te >> 16) & 255);
									};
									int pr = lum2(0.5f / N);
									for (int k = 1; k < N; k++) { const int l = lum2((k + 0.5f) / N); if (std::abs(l - pr) >= 200) far_jumps++; pr = l; }
									if (far_jumps >= 8) far_jumps = 0;   // (a picture or a pattern there: not this)
								}
								if (!picture && (jumps >= 1 || far_jumps >= 1) && p.list == 2 && e[1] - e[0] >= 630.f && e[3] - e[2] >= 470.f && !ENV_ONCE("VF4_WS_NOMIRROR"))
								{
									// (about the screen's own edge, the picture cut there: the game runs it 4 past, its outermost texels a
									// dark rim never seen at 4:3, a line down the join here)
									const float se = side ? 640.f : 0.f;
									for (int c = 0; c < 2; c++)
									{
										const rend::Vert q = sc.verts[pv[c]];
										rend::Vert &o = sc.verts[ev[c]];
										if (side ? o.x > se : o.x < se)
										{
											const float t = (se - o.x) / (q.x - o.x);
											o.u += (q.u - o.u) * t, o.v += (q.v - o.v) * t, o.x = se;
										}
										rend::Vert &ea = sc.verts[base + 2 * c], &w = sc.verts[base + 2 * c + 1];
										ea.x = o.x, ea.u = o.u, ea.v = o.v;
										const float f = std::min(1.f, std::fabs(w.x - o.x) / std::fabs(q.x - o.x));
										w.u = o.u + (q.u - o.u) * f, w.v = o.v + (q.v - o.v) * f;
									}
									if (ENV_ONCE("VF4_WSDBG")) fprintf(stderr, "ws: poly %u side %d: its side the picture mirrored\n", pi, side);
								}
							}
						// corners: base edge 0, base+1 wing 0, base+2 edge 1, base+3 wing 1; wound as the game's triangle
						auto area = [&](u32 a, u32 b, u32 c) {
							const rend::Vert &A = sc.verts[a], &B = sc.verts[b], &C = sc.verts[c];
							return (B.x - A.x) * (C.y - A.y) - (B.y - A.y) * (C.x - A.x);
						};
						const bool flip = (area(base, base + 2, base + 1) > 0) != (area(src[i].v[0], src[i].v[1], src[i].v[2]) > 0);
						rend::Tri t1 = src[i], t2 = src[i];
						if (have_card && card_tile[pi])
						{
							// (a card's side: the card's colour, flat, untextured; its alpha as the tile's)
							rend::Poly cp = sc.polys[pi];
							cp.texture = false, cp.offset = false;
							sc.polys.push_back(cp);
							t1.poly = t2.poly = (u32)sc.polys.size() - 1;
							for (u32 k = base; k < base + 4; k++)
								for (int c = 0; c < 3; c++) sc.verts[k].col[c] = card[c] / 255.f * sc.verts[k].col[c];
						}
						t1.v[0] = base, t1.v[1] = flip ? base + 1 : base + 2, t1.v[2] = flip ? base + 2 : base + 1;
						t2.v[0] = base + 1, t2.v[1] = flip ? base + 3 : base + 2, t2.v[2] = flip ? base + 2 : base + 3;
						out.insert(out.end(), src.begin() + copied, src.begin() + i + 1);
						copied = i + 1;
						out.push_back(t1);
						out.push_back(t2);
						added++;
					}
				}
				if (!copied) continue;
				out.insert(out.end(), src.begin() + copied, src.end());
				src.swap(out);
			}
			if (ENV_ONCE("VF4_WSDBG")) fprintf(stderr, "ws: %d edge panels carried to the edge\n", added);
			edges_carried = added > 0 || oval_sides;
			// (and over each side, in front, the card's colour: a card zoomed past the 4:3 screen's edge, as the name
			// cards' big letters and the close-ups, has its own black run on into the sides, beyond what was meant to show)
			card_sides = have_card;
			if (have_card)
			{
				float y0 = 1e30f, y1 = -1e30f, zf = -1e30f;
				u32 vt = 0, tp = 0;
				bool any = false;
				for (int l : lists)
					for (const rend::Tri &t : sc.tris[l])
						if (t.poly < card_tile.size() && card_tile[t.poly])
						{
							const float *e = &ext[t.poly * 4];
							y0 = std::min(y0, e[2]), y1 = std::max(y1, e[3]);
							for (u32 vi : t.v)
								if (!any || sc.verts[vi].z > zf) zf = sc.verts[vi].z, vt = vi, tp = t.poly, any = true;
						}
				if (any)
				{
					y0 = std::max(y0, 0.f), y1 = std::min(y1, 480.f);
					rend::Poly cp = sc.polys[tp];
					cp.texture = false, cp.offset = false, cp.list = rend::L_TRANS;
					cp.tsp = (cp.tsp & ~(0x3Fu << 26)) | (1u << 29);   // (source one, destination zero: opaque)
					sc.polys.push_back(cp);
					const u32 pi = (u32)sc.polys.size() - 1;
					for (const float x0 : {(float)-xo, 640.f})
					{
						const u32 base = (u32)sc.verts.size();
						for (const float y : {y0, y1})
							for (const float x : {x0, x0 + xo})
							{
								rend::Vert v = sc.verts[vt];
								v.x = x, v.y = y, v.u = v.v = 0;
								for (int c = 0; c < 3; c++) v.col[c] = card[c] / 255.f;
								v.col[3] = 1;
								sc.verts.push_back(v);
								seen.push_back(1);
							}
						sc.tris[rend::L_TRANS].push_back({{base, base + 1, base + 2}, pi, zf});
						sc.tris[rend::L_TRANS].push_back({{base + 2, base + 1, base + 3}, pi, zf});
					}
				}
			}
		}
		// Evolution's attract cards drawn another way (a fighter's intro, its knockdowns and the name zoomed in): the
		// background plane the card's colour, flat, the figures 3D in black over it. Widened, the 3D ran on into the sides,
		// black over them; the sides take the card's colour over all, as the cards in tiles above, between the letterbox
		// bars. VF4_WS_NOCARD=1 turns it off.
		if (!card_sides && !ENV_ONCE("VF4_WS_NOCARD") && bg_first < sc.polys.size() && !sc.polys[bg_first].texture)
		{
			float bg[3] = {0, 0, 0};
			u32 bv = 0;
			bool have_bg = false;
			for (const rend::Tri &t : sc.tris[rend::L_OPAQUE])
				if (t.poly == bg_first) { bv = t.v[0]; for (int k = 0; k < 3; k++) bg[k] = sc.verts[bv].col[k]; have_bg = true; break; }
			const float hi = std::max({bg[0], bg[1], bg[2]}), lo = std::min({bg[0], bg[1], bg[2]});
			bool dark = true, any3d = false;
			float zf = -1e30f;
			const bool strong = have_bg && hi >= 0.7f && hi - lo >= 0.47f;   // (else no card, and the scene's vertices aren't gone through for it)
			for (int l : lists)
				if (strong) for (const rend::Tri &t : sc.tris[l])
				{
					for (u32 vi : t.v) zf = std::max(zf, sc.verts[vi].z);
					if (!sc.polys[t.poly].elan3d) continue;
					any3d = true;
					for (u32 vi : t.v)
						if (std::max({sc.verts[vi].col[0], sc.verts[vi].col[1], sc.verts[vi].col[2]}) > 0.12f) dark = false;
				}
			const bool card = strong && any3d;
			if (card && !dark && sc.gpu_lit)   // (Lighting GPU: those are the colors before their lights: lit here, on a copy, to tell. Evolution's cards had no sides)
			{
				rend::Scene lit;
				lit.verts = sc.verts, lit.lit = sc.lit, lit.cpu_sets = sc.cpu_sets, lit.gpu_lit = true;
				rend::light_cpu(lit);
				dark = true;
				for (const auto &list : sc.tris)
					for (const auto &t : list)
						if (dark && sc.polys[t.poly].elan3d)
							for (u32 vi : t.v)
								if (std::max({lit.verts[vi].col[0], lit.verts[vi].col[1], lit.verts[vi].col[2]}) > 0.12f) dark = false;
			}
			if (card && dark)
			{
				// (between the letterbox bars: the 2D strips across the whole width at the top and the bottom)
				float y0 = 0, y1 = 480;
				for (size_t i = 0; i < bg_first; i++)
				{
					const float *e = &ext[i * 4];
					if (sc.polys[i].elan3d || e[0] > 0.5f || e[1] < 639.5f || e[3] - e[2] > 80.f) continue;
					if (e[2] <= 0.5f) y0 = std::max(y0, e[3]);
					else if (e[3] >= 479.5f) y1 = std::min(y1, e[2]);
				}
				rend::Poly cp = sc.polys[bg_first];
				cp.list = rend::L_TRANS, cp.shadow = false;
				cp.tsp = (cp.tsp & ~(0x3Fu << 26)) | (1u << 29);   // (source one, destination zero: opaque)
				sc.polys.push_back(cp);
				const u32 pi = (u32)sc.polys.size() - 1;
				for (const float x0 : {(float)-xo, 640.f})
				{
					const u32 base = (u32)sc.verts.size();
					for (const float y : {y0, y1})
						for (const float x : {x0, x0 + xo})
						{
							rend::Vert v = sc.verts[bv];
							v.x = x, v.y = y, v.z = zf;
							sc.verts.push_back(v);
							seen.push_back(1);
						}
					sc.tris[rend::L_TRANS].push_back({{base, base + 1, base + 2}, pi, zf});
					sc.tris[rend::L_TRANS].push_back({{base + 2, base + 1, base + 3}, pi, zf});
				}
				if (ENV_ONCE("VF4_WSDBG")) fprintf(stderr, "ws: a card of 3D figures: its sides %.2f %.2f %.2f, y %.0f..%.0f\n", bg[0], bg[1], bg[2], y0, y1);
			}
		}
		// With the game's aspect patched to the shape's its 3D comes squeezed into 640: widened back about the centre
		// (16:9: by 4/3)
		if (widescreen_patched)
		{
			const float k = (patched_aspect > 0 ? patched_aspect : shape_aspect(shape)) / (4.f / 3.f);
			// (the Elan's vertices, one after another: found through the triangles they were read all over the memory)
			for (u32 vi = sc.elan_from; vi < sc.elan_to; vi++)
			{
				float &x = sc.verts[vi].x;
				x = 320.f + (x - 320.f) * k;
			}
			for (size_t i = mv_ta; i < sc.mvtris.size(); i++)
				for (float &x : sc.mvtris[i].x) x = 320.f + (x - 320.f) * k;
		}
		// (and the picture's scale at once where there's one: a full scene's vertices are 5 MB to go through. VF4_PICK looks between)
		if (S > 1 && !ENV_ONCE("VF4_PICK"))
		{
			for (auto &v : sc.verts) v.x = (v.x + xo) * S, v.y *= S;
			verts_scaled = true;
		}
		else
			for (auto &v : sc.verts) v.x += xo;
		for (auto &m : sc.mvtris)
			for (float &x : m.x) x += xo;
	}
	else if (widescreen_patched && patched_aspect > 4.f / 3.f + 1e-4f)
	{
		// (a 4:3 picture of a game patched wider: an online match with a widescreen player, the game the same on both
		// sides. Its 3D widened back as above, the middle 640 shown: the 4:3 picture as the game draws it unpatched)
		const float k = patched_aspect / (4.f / 3.f);
		for (u32 vi = sc.elan_from; vi < sc.elan_to; vi++) sc.verts[vi].x = 320.f + (sc.verts[vi].x - 320.f) * k;
		for (size_t i = mv_ta; i < sc.mvtris.size(); i++)
			for (float &x : sc.mvtris[i].x) x = 320.f + (x - 320.f) * k;
	}
	// VF4_PICK=x,y lists the triangles over that pixel (a debugging aid)
	if (const char *pk = ENV_ONCE("VF4_PICK"))
	{
		float px = 0, py = 0;
		sscanf(pk, "%f,%f", &px, &py);
		for (int l : {rend::L_OPAQUE, rend::L_PUNCH, rend::L_TRANS})
			for (const rend::Tri &t : sc.tris[l])
			{
				const rend::Vert &a = sc.verts[t.v[0]], &b = sc.verts[t.v[1]], &c = sc.verts[t.v[2]];
				float d = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
				if (d == 0) continue;
				float w0 = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) / d;
				float w1 = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) / d;
				float w2 = 1 - w0 - w1;
				if (w0 < 0 || w1 < 0 || w2 < 0) continue;
				const rend::Poly &p = sc.polys[t.poly];
				fprintf(stderr, "pick list %d poly %u elan %d tex %d off %d tcw %08x tsp %08x isp %08x tcw1 %08x tsp1 %08x two %d "
				        "z %.4g uv (%.3f %.3f) (%.3f %.3f) (%.3f %.3f) col %.2f %.2f %.2f %.2f spc %.2f %.2f %.2f %.2f\n",
				        l, t.poly, p.elan3d, p.texture, p.offset, p.tcw, p.tsp, p.isp, p.tcw1, p.tsp1, p.two_volume,
				        a.z * w0 + b.z * w1 + c.z * w2, a.u, a.v, b.u, b.v, c.u, c.v, a.col[0], a.col[1], a.col[2],
				        a.col[3], a.spc[0], a.spc[1], a.spc[2], a.spc[3]);
				fprintf(stderr, "     verts (%.6g %.6g %.6g) (%.6g %.6g %.6g) (%.6g %.6g %.6g)\n", a.x, a.y, a.z, b.x, b.y, b.z,
				        c.x, c.y, c.z);
				fprintf(stderr, "     spc b %.3f %.3f %.3f c %.3f %.3f %.3f, col b %.3f %.3f %.3f c %.3f %.3f %.3f\n", b.spc[0], b.spc[1],
				        b.spc[2], c.spc[0], c.spc[1], c.spc[2], b.col[0], b.col[1], b.col[2], c.col[0], c.col[1], c.col[2]);
			}
	}
	if (S > 1)
	{
		if (!verts_scaled)
			for (auto &v : sc.verts) v.x *= S, v.y *= S;
		for (auto &m : sc.mvtris)
			for (int k = 0; k < 3; k++) m.x[k] *= S, m.y[k] *= S;
	}
	auto t1 = clock::now();

	overlays(true);
	st->tex.set_recolours(recolours);
	st->tex.tap = tap;
	// The border colour shows where nothing is drawn
	u32 border = frame.pvr[rend::R_VO_BORDER_COL / 4];
	u32 bc = ((border >> 16) & 255) | (border & 0xFF00) | (border & 255) << 16 | 0xFF000000u;
	rend::RasterOptions opt;
	opt.threads = threads;
	opt.modvols = modifier_volumes;
	opt.x_offset = xo;
	opt.scale = S;
	opt.aa = aa;
	opt.border = bc;
	u64 dec0 = st->tex.decoded;
	bool on_gpu = false;
	// As the reference's widescreen: a frame the game clips narrower than the screen (FB_X_CLIP) stays 4:3
	const u32 fx = frame.pvr[rend::R_FB_X_CLIP / 4];
	// A 2D picture over the whole 4:3 screen: the sides show the background plane, as they do on the frames between
	// (the plane runs out to the 16:9 edges), drawn just in front of what the picture hides (the 3D behind the title)
	// and behind what's in front of it (fades, the 3D in front). Filled with the border instead, Final Tuned's
	// silhouette intro flashed pink sides every 6th frame (the frames its backdrop picture isn't sent) and the SEGA
	// screen's sides went from black to white. VF4_WS_BLACK_SIDES=1: filled, as before.
	bool sides_shown = full_picture && edges_carried;
	if (xo && full_picture && !sides_shown && picture_z < 1e29f && bg_first < sc.polys.size() && !ENV_ONCE("VF4_WS_BLACK_SIDES"))
	{
		const rend::Tri *bt = nullptr;
		for (const rend::Tri &t : sc.tris[rend::L_OPAQUE])
			if (t.poly == bg_first) { bt = &t; break; }
		if (bt)
		{
			const rend::Vert a = sc.verts[bt->v[0]], b = sc.verts[bt->v[1]], c = sc.verts[bt->v[2]];
			const float det = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
			if (std::fabs(det) > 1e-3f)
			{
				auto at = [&](float x, float y) {   // (the plane's own values there: it's flat, so they're linear)
					const float l1 = ((x - a.x) * (c.y - a.y) - (c.x - a.x) * (y - a.y)) / det;
					const float l2 = ((b.x - a.x) * (y - a.y) - (x - a.x) * (b.y - a.y)) / det, l0 = 1 - l1 - l2;
					auto mix = [&](float pa, float pb, float pc) { return pa * l0 + pb * l1 + pc * l2; };
					rend::Vert v = a;
					v.x = x;
					v.y = y;
					v.z = picture_z;   // (at the picture's depth, not the plane's: over the 3D in the sides whatever the depth test)
					v.u = mix(a.u, b.u, c.u);
					v.v = mix(a.v, b.v, c.v);
					for (int k = 0; k < 4; k++)
					{
						v.col[k] = mix(a.col[k], b.col[k], c.col[k]);
						v.spc[k] = mix(a.spc[k], b.spc[k], c.spc[k]);
					}
					return v;
				};
				rend::Poly p = sc.polys[bg_first];
				p.list = rend::L_TRANS;
				p.tsp = (p.tsp & ~(0x3Fu << 26)) | (1u << 29);   // (source one, destination zero: opaque)
				p.shadow = false;
				sc.polys.push_back(p);
				const u32 pi = (u32)sc.polys.size() - 1;
				const float key = picture_z * (1 - 1e-5f);   // (drawn after what's further back than the picture)
				const float k = (float)S;   // (the vertices are in the whole picture's pixels by now: moved by xo, then scaled)
				for (const float x0 : {0.f, (640 + xo) * k})
				{
					const u32 base = (u32)sc.verts.size();
					for (const float y : {0.f, 480 * k})
						for (const float x : {x0, x0 + xo * k})
							sc.verts.push_back(at(x, y));
					sc.tris[rend::L_TRANS].push_back({{base, base + 1, base + 2}, pi, key});
					sc.tris[rend::L_TRANS].push_back({{base + 2, base + 1, base + 3}, pi, key});
				}
				sides_shown = true;
				if (ENV_ONCE("VF4_WSDBG")) fprintf(stderr, "ws: sides show the background plane (picture depth %g; plane %08X %08X, colour %.2f %.2f %.2f %.2f)\n", picture_z, p.isp, p.tsp, a.col[0], a.col[1], a.col[2], a.col[3]);
			}
		}
	}
	if (hide_near.on && hide_near.alone && bg_first < sc.polys.size())   // (alone: the light on the backdrop, rings of it round the fighter's middle, drawn just after the plane)
	{
		auto &op = sc.tris[rend::L_OPAQUE];
		const auto after = std::find_if(op.begin(), op.end(), [&](const rend::Tri &t) { return t.poly != bg_first; });
		if (after != op.begin())
		{
			constexpr int ROUND = 48, RINGS = 12;
			const float k = (float)S, cx = (320 + xo + backdrop_at * float(W) / 2) * k, cy = 205 * k, r = 320 * k;
			const u32 base = (u32)sc.verts.size();
			const rend::Vert plane = sc.verts[op.front().v[0]];
			for (int i = 0; i <= RINGS; i++)
				for (int j = 0; j < ROUND; j++)
				{
					const float t = float(i) / RINGS, a = float(j) * 6.2831853f / ROUND, f = (1 - t * t) * (1 - t * t);
					rend::Vert v = plane;
					v.x = cx + std::cos(a) * t * r;
					v.y = cy + std::sin(a) * t * r;
					for (int c = 0; c < 3; c++) v.col[c] = backdrop[c] + backdrop_light[c] * f;
					sc.verts.push_back(v);
				}
			rend::Poly p = sc.polys[bg_first];
			p.gouraud = true;
			p.isp |= 1u << 23;
			sc.polys.push_back(p);
			const u32 pi = (u32)sc.polys.size() - 1;
			std::vector<rend::Tri> light;
			for (u32 i = 0; i < RINGS; i++)
				for (u32 j = 0; j < ROUND; j++)
				{
					const u32 a = base + i * ROUND + j, b = base + i * ROUND + (j + 1) % ROUND, c = a + ROUND, d = b + ROUND;
					light.push_back({{a, b, c}, pi, plane.z});
					light.push_back({{c, b, d}, pi, plane.z});
				}
			op.insert(after, light.begin(), light.end());
		}
	}
	const bool sides = xo && ((full_picture && !sides_shown) || (fx & 0x7FF) > 0 || ((fx >> 16) & 0x7FF) < 639);
	prepare();
	last_target = false;
	const rend::CutCrossings crossings(sc, width, height, S, opt.threads, hide_near.on);
	if (gpu && st->gpu)   // (the sides and the opaque output as it's copied out; not waited for if deferred)
	{
		opt.opaque = true;
		opt.fill_sides = sides;
		opt.defer = defer;
		opt.async = async && done && st->gpu->can_async();
		opt.target = target_for && st->gpu->can_target() ? target_for(width, height) : nullptr;
		st->gpu->done = done;
		st->gpu->tag = tag;
		st->gpu->raster(sc, frame.pvr, tv, st->tex, image.data(), width, height, opt);
		if (st->rtt_pending.on && opt.defer && !opt.async) st->after_rtt++;
		stats.gpu_ms = st->gpu->gpu_ms;
		// (not drawn, the graphics card out of memory: this one on the CPU, below. Taken as on its way, its done(tag) never
		// came: the picture stood still for good, and each after it was kept waiting behind it)
		on_gpu = st->gpu->drew || rend::gpu_lost();
		last_async = on_gpu && opt.async;
		last_target = on_gpu && opt.target != nullptr;
	}
	if (!on_gpu)
	{
		std::fill(image.begin(), image.end(), bc);
		rend::light_cpu(sc);   // (built for the GPU's lighting, drawn here)
		rend::raster(sc, frame.pvr, tv, st->tex, image.data(), width, height, opt);
		if (sides)
			for (int y = 0; y < height; y++)
			{
				u32 *row = image.data() + (size_t)y * width;
				std::fill(row, row + xo * S, bc);
				std::fill(row + (xo + 640) * S, row + width, bc);
			}
		// The output is opaque
		for (auto &p : image) p |= 0xFF000000u;
	}
	auto t2 = clock::now();

	stats.polys = sc.polys.size();
	stats.tris_op = sc.tris[rend::L_OPAQUE].size();
	stats.tris_pt = sc.tris[rend::L_PUNCH].size();
	stats.tris_tr = sc.tris[rend::L_TRANS].size();
	stats.verts = sc.verts.size();
	stats.mv_tris = sc.mvtris.size();
	stats.elan_polys = elan_polys;
	stats.ta_polys = ta_polys;
	stats.textures_decoded = st->tex.decoded - dec0;
	stats.build_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
	stats.light_ms = rend::light_ms;
	stats.raster_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
}

// A render to a texture (FB_W_SOF1 bit 24): drawn at the size the tile and framebuffer clips give, packed in the
// framebuffer's format at FB_W_SOF1 with FB_W_LINESTRIDE between rows, and kept as an overlay for later textures
std::unordered_map<uint64_t, TappedTex> Renderer::tapped()
{
	std::lock_guard<std::mutex> g(st->tex.tap_m);
	return st->tex.tapped;
}

void Renderer::untap()
{
	std::lock_guard<std::mutex> g(st->tex.tap_m);
	st->tex.tapped.clear();
}

void Renderer::finish_one()
{
	if (st && st->rtt_pending.on) { finish_rtt(); return; }   // (always the oldest: nothing's drawn after it till it's done)
	if (st && st->gpu) st->gpu->finish_one();
}

void Renderer::thread_end() { rend::thread_pool_end(); }

void Renderer::drain()
{
	finish_rtt();
	if (st && st->gpu) st->gpu->drain();
}

void Renderer::release_gpu()
{
	if (!st || !st->gpu)
		return;
	drain();
	st->gpu.reset();
	st->gpu_tried = false;
}

int Renderer::in_flight() const
{
	if (st && st->gpu) return st->gpu->in_flight();
	return 0;
}

void Renderer::render_to_texture(const Ta::Frame &frame, const uint8_t *vram, const uint8_t *tv)
{
	const u32 *pvr = frame.pvr;
	u32 tc = pvr[rend::R_TA_GLOB_TILE_CLIP / 4];
	int w = std::min<int>(((tc & 63) + 1) * 32, (int)((pvr[rend::R_FB_X_CLIP / 4] >> 16) & 0x7FF) + 1);
	int h = std::min<int>((((tc >> 16) & 15) + 1) * 32, (int)((pvr[rend::R_FB_Y_CLIP / 4] >> 16) & 0x7FF) + 1);
	if (w <= 0 || h <= 0)
		return;
	if (ENV_ONCE("VF4_RTTDBG")) fprintf(stderr, "rtt %dx%d at %06X\n", w, h, pvr[0x60 / 4] & 0xFFFFFF);
	u32 ctrl = pvr[0x48 / 4], addr = pvr[0x60 / 4] & 0xFFFFFF;
	u32 stride = (pvr[0x4C / 4] & 0x1FF) * 8;
	if (stride == 0) stride = (u32)w * 2;
	size_t bytes = (size_t)stride * (h - 1) + (size_t)w * 2;
	if (addr + bytes > rend::VRAM_BYTES)
		return;
	auto &img = st->rtt_image;
	img.assign((size_t)w * h, 0xFF000000u);
	rend::RasterOptions opt;
	opt.threads = threads;
	opt.modvols = modifier_volumes;
	opt.border = 0xFF000000u;
	auto &pd = st->rtt_pending;
	pd.w = w;
	pd.h = h;
	pd.ctrl = ctrl;
	pd.stride = stride;
	pd.r.addr = addr;
	pd.r.data.assign(vram + addr, vram + addr + bytes);   // (as they are now: the frame's video RAM may be gone by the finish)
	pd.r.orig = pd.r.data;
	pd.r.age = 0;
	if (gpu && st->gpu)   // (on the GPU, as the screen: the CPU's rasterizer was most of a frame's drawing on the stages with reflections)
	{
		opt.defer = defer;
		st->gpu->raster(st->scene, pvr, tv, st->tex, img.data(), w, h, opt);
		pd.on = true;
		st->after_rtt = 0;
		if (!defer) finish_rtt();
		return;
	}
	rend::light_cpu(st->scene);
	rend::raster(st->scene, pvr, tv, st->tex, img.data(), w, h, opt);
	pd.on = true;
	finish_rtt();
}

// A render to a texture drawn: packed into its bytes, laid over video RAM for the textures from now on
void Renderer::finish_rtt()
{
	auto &pd = st->rtt_pending;
	if (!pd.on)
		return;
	pd.on = false;
	if (ENV_ONCE("VF4_RTTLOG") && st->gpu && st->gpu->in_flight() > 1)
		fprintf(stderr, "rttlog: %d of the GPU's in flight as a render to a texture is finished: the oldest taken may not be it\n", st->gpu->in_flight());
	// (its own picture and any before it: not the screens put in flight after it)
	if (st->gpu)   // (whatever draws the next one: Lighting or the 3D switched to the CPU meanwhile)
		while (st->gpu->in_flight() > std::max(0, st->after_rtt)) st->gpu->finish_one();
	st->after_rtt = 0;
	const auto &img = st->rtt_image;
	if (ENV_ONCE("VF4_RTTDBG")) fprintf(stderr, "rtt image %016llx\n", (unsigned long long)rend::hash_range((const u8 *)img.data(), img.size() * 4));
	rend::State::Rtt r = std::move(pd.r);
	const u32 addr = r.addr;
	const size_t bytes = r.data.size();
	for (int y = 0; y < pd.h; y++)
		for (int x = 0; x < pd.w; x++)
		{
			u16 p = rend::pack_pixel(img[(size_t)y * pd.w + x], pd.ctrl);
			memcpy(r.data.data() + (size_t)y * pd.stride + x * 2, &p, 2);
		}
	auto &rt = st->rtts;
	for (size_t i = 0; i < rt.size();)
	{
		bool overlap = rt[i].addr < addr + bytes && addr < rt[i].addr + rt[i].data.size();
		if (overlap) rt.erase(rt.begin() + i); else i++;
	}
	rt.push_back(std::move(r));
	stats.rtt++;
}

} // namespace naomi2
