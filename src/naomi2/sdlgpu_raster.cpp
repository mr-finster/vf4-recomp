// The SDL GPU rasterizer (metal_raster.h's GpuRaster, through SDL3's GPU API: Vulkan on Windows and Linux; Metal on a
// Mac, where it is checked). The same passes and per-pixel work as metal_raster.mm, in one render pass: the opaque
// list, the punch-through list (alpha test), the opaque modifier volumes (stencil) and their shadow, then the
// translucent list sorted back to front. Where Metal reads the pixel being drawn over in the shader, this blends
// fixed-function: each PowerVR blend instruction is a standard blend factor (src: zero, one, the other's colour and
// its inverse, src alpha and its inverse, dst alpha and its inverse; dst the same with the source's colour), so the
// result is the CPU's but for the last bit of rounding.
//
// Depth is 1/w as on the CPU, written by the shader as 1/w / (1 + 1/w) (same order); attributes are interpolated
// perspective-correct. Culling, the off-screen and bad-vertex tests and the translucent sort are done here on the
// CPU, as in metal_raster.mm. The shaders are src/naomi2/shaders (tools/shaders/build.sh). As Metal's: up to three
// pictures in flight, each read back into its own buffer (the targets cycle, so the next is drawn meanwhile), waited
// for at finish_one (opt.defer) or, with opt.async, copied out and handed over by a thread of its own (done).
#include "metal_raster.h"

#include <cctype>
#include <string>
#include <atomic>
#include <chrono>
#include <SDL3/SDL.h>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#undef near
#undef far
#endif

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace naomi2::rend {

static std::atomic<bool> g_gpu_lost{false};
bool gpu_lost() { return g_gpu_lost.load(std::memory_order_relaxed); }
void gpu_lost_note(const char *error)
{
	if (!error || g_gpu_lost.load()) return;
	std::string e = error;
	for (char &c : e) c = char(toupper((unsigned char)c));
	if (e.find("DEVICE_LOST") == std::string::npos && e.find("DEVICE_REMOVED") == std::string::npos && e.find("DEVICE_HUNG") == std::string::npos &&
	    e.find("DEVICE_RESET") == std::string::npos && e.find("DEVICE LOST") == std::string::npos && e.find("DEVICE REMOVED") == std::string::npos)
		return;
	g_gpu_lost.store(true);
	fprintf(stderr, "sdl gpu: the GPU's device is lost (%s): nothing more drawn on it\n", error);
}

namespace {

#include "sdlgpu_shaders.inc"

struct GPoly
{
	uint32_t flags;
	int32_t shad_instr, fog_ctrl, src_instr, dst_instr, levels, pass;
	float lod_bias, tw, th;
	int32_t cx0, cy0, cx1, cy1;
	int32_t pad;
};
enum : uint32_t
{
	F_TEX = 1, F_OFFSET = 2, F_GOURAUD = 4, F_USE_ALPHA = 8, F_IGNORE_TEX_A = 16, F_BILINEAR = 32, F_CLAMP_U = 64,
	F_CLAMP_V = 128, F_FLIP_U = 256, F_FLIP_V = 512, F_COLOR_CLAMP = 1024, F_CLIP_OUT = 2048,
};
struct FUni
{
	float tab[256];
	float ram[4], vert[4], clamp_min[4], clamp_max[4];
	float density, pt_ref;
	uint32_t clamp_on, pad;
};
struct VUni { float sx, sy, zk, pad; };

struct PS
{
	GPoly g;
	const Texture *tex;
	int depth_mode, cull, clip_mode, sx0, sy0, sx1, sy1;
	bool zwrite, shadow, blend_plain;
};
struct Run { u32 first, count, poly; bool solid = false; };   // (solid: solid_first's, the depth written)
// (two polygons drawn as one run: everything a run's draw takes from its polygon the same, byte for byte, the pass apart
// (set as it's drawn). A run broke at every polygon, so a model of many polygons with one material was a draw each:
// an independent performance audit, 18 Dec. The run's draw uses its first polygon's, the same, so the picture is too)
static bool same_draw(const PS &a, const PS &b)
{
	if (a.tex != b.tex || a.depth_mode != b.depth_mode || a.zwrite != b.zwrite || a.shadow != b.shadow ||
	    a.blend_plain != b.blend_plain || a.clip_mode != b.clip_mode)
		return false;
	if (a.clip_mode == 2 && (a.sx0 != b.sx0 || a.sy0 != b.sy0 || a.sx1 != b.sx1 || a.sy1 != b.sy1))
		return false;
	GPoly x = a.g, y = b.g;
	x.pass = y.pass = 0;
	return memcmp(&x, &y, sizeof x) == 0;
}

enum Stencil { S_SHADOW_WRITE, S_NONE, S_MV_XOR, S_MV_OR, S_SUM_INCL, S_SUM_EXCL, S_CLEARVOL, S_SHADOW_APPLY, S_SHADOW_FOG };
enum Kind { K_POLY, K_MV, K_SHADOW };

// A device of a rasterizer's own, kept when the rasterizer goes and taken again by the next that wants one. Customize's
// two boards (the preview's, the swatches') each draw on their own device, and each board let go destroyed its: on
// Vulkan, from a thread that isn't the window's, with the game's own device drawing meanwhile. rc3's and rc4's logs
// of a game that ended with no line at all (Windows and Linux, NVIDIA's Vulkan; Windows' own record once a hang) all
// stop where the swatches' board was about to be let go, its "let go" line never written (14 Dec). A device with
// its pipelines, textures and buffers released holds little; made twice at the most now, destroyed never (the
// process's end takes them).
std::mutex g_spare_m;
std::vector<SDL_GPUDevice *> g_spare;
SDL_GPUDevice *spare_device()
{
	std::lock_guard<std::mutex> g(g_spare_m);
	if (g_spare.empty()) return nullptr;
	SDL_GPUDevice *d = g_spare.back();
	g_spare.pop_back();
	return d;
}

class SdlGpuRaster : public GpuRaster
{
public:
	~SdlGpuRaster() override
	{
		static const bool say = getenv("VF4_TEST_GPU_END") != nullptr;
		if (say) fprintf(stderr, "gpu end: begin (own device %d)\n", int(own_dev));
		if (worker.joinable())
		{
			drain();
			if (say) fprintf(stderr, "gpu end: drained\n");
			{
				std::lock_guard<std::mutex> lk(sm);
				stop = true;
			}
			scv.notify_all();
			worker.join();
			if (say) fprintf(stderr, "gpu end: worker joined\n");
		}
		if (!dev)
		{
			if (own_video) SDL_QuitSubSystem(SDL_INIT_VIDEO);
			return;
		}
		// (the window's device: never made to wait here, its game draws on it from another thread. This one's own pictures
		// are done, drained above, and SDL lets go of each thing once the card's finished with it)
		if (own_dev) SDL_WaitForGPUIdle(dev);
		if (say) fprintf(stderr, "gpu end: idle\n");
		for (auto &kv : pipes) SDL_ReleaseGPUGraphicsPipeline(dev, kv.second);
		if (resolve_pipe) SDL_ReleaseGPUGraphicsPipeline(dev, resolve_pipe);
		if (small) SDL_ReleaseGPUTexture(dev, small);
		for (auto &kv : texs) SDL_ReleaseGPUTexture(dev, kv.second.t);
		for (SDL_GPUShader *s : {vs_main, fs_main, vs_mv, fs_mv, vs_full, fs_zero, fs_resolve})
			if (s) SDL_ReleaseGPUShader(dev, s);
		if (dummy) SDL_ReleaseGPUTexture(dev, dummy);
		if (sampler) SDL_ReleaseGPUSampler(dev, sampler);
		for (Target &t : targets)
		{
			if (t.color) SDL_ReleaseGPUTexture(dev, t.color);
			if (t.ds) SDL_ReleaseGPUTexture(dev, t.ds);
		}
		for (SDL_GPUBuffer *b : {vbuf, ibuf, mvbuf, lbuf, sbuf})
			if (b) SDL_ReleaseGPUBuffer(dev, b);
		if (up) SDL_ReleaseGPUTransferBuffer(dev, up);
		for (Slot &sl : slots)
			if (sl.down) SDL_ReleaseGPUTransferBuffer(dev, sl.down);
		if (own_dev)
		{
			// (kept for the next rasterizer, above; a lost one isn't worth keeping, nor safe to destroy with the game's drawing: left)
			if (say) fprintf(stderr, "gpu end: released\n");
			SDL_WaitForGPUIdle(dev);
			if (say) fprintf(stderr, "gpu end: idle again\n");
			if (!g_gpu_lost.load())
			{
				std::lock_guard<std::mutex> g(g_spare_m);
				g_spare.push_back(dev);
			}
		}
		if (own_video) SDL_QuitSubSystem(SDL_INIT_VIDEO);
	}

	bool can_target() const override { return !own_dev; }

	bool init(SDL_GPUDevice *shared)
	{
		if (shared) dev = shared, own_dev = false;
		// SDL's GPU devices need its video (the game has it; the headless tools start it, off screen where there's no
		// display)
		if (!dev && !SDL_WasInit(SDL_INIT_VIDEO))
		{
			if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
			{
				SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
				if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
				{
					fprintf(stderr, "sdl gpu: %s\n", SDL_GetError());
					return false;
				}
			}
			own_video = true;
		}
		// SPIR-V for Vulkan; MSL too where SDL's Metal backend is the one there is (a Mac), DXIL for Direct3D 12
		// (Windows: Vulkan first, Direct3D 12 when Vulkan won't start or draws no 3D, as VF1-VF3 Recomp's)
		SDL_GPUShaderFormat fmts = SDL_GPU_SHADERFORMAT_SPIRV;
#ifdef __APPLE__
		fmts |= SDL_GPU_SHADERFORMAT_MSL;
#endif
#ifdef _WIN32
		fmts |= SDL_GPU_SHADERFORMAT_DXIL;
#endif
		if (!dev) dev = spare_device();   // (one a rasterizer before this left)
		if (!dev) dev = SDL_CreateGPUDevice(fmts, getenv("VF4_GPU_DEBUG") != nullptr, nullptr);
		if (!dev)
		{
			fprintf(stderr, "sdl gpu: %s\n", SDL_GetError());
			return false;
		}
		// (the device's driver decides: Direct3D 12 takes DXIL, Vulkan SPIR-V, Metal MSL)
		const char *drv = SDL_GetGPUDeviceDriver(dev);
		const SDL_GPUShaderFormat have = SDL_GetGPUShaderFormats(dev);
		const bool dxil = drv && !strcmp(drv, "direct3d12") && (have & SDL_GPU_SHADERFORMAT_DXIL);
		msl = !dxil && !(have & SDL_GPU_SHADERFORMAT_SPIRV);
		auto shader = [&](const unsigned char *spv, size_t spv_len, const unsigned char *dx, size_t dx_len, const char *src,
		                  bool frag, int samplers, int ubufs, int sbufs = 0) {
			SDL_GPUShaderCreateInfo ci{};
			ci.num_storage_buffers = (Uint32)sbufs;
			if (dxil)
			{
				ci.code = dx;
				ci.code_size = dx_len;
				ci.format = SDL_GPU_SHADERFORMAT_DXIL;
				ci.entrypoint = "main";
			}
			else if (msl)
			{
				ci.code = (const Uint8 *)src;
				ci.code_size = strlen(src);
				ci.format = SDL_GPU_SHADERFORMAT_MSL;
				ci.entrypoint = "main0";
			}
			else
			{
				ci.code = spv;
				ci.code_size = spv_len;
				ci.format = SDL_GPU_SHADERFORMAT_SPIRV;
				ci.entrypoint = "main";
			}
			ci.stage = frag ? SDL_GPU_SHADERSTAGE_FRAGMENT : SDL_GPU_SHADERSTAGE_VERTEX;
			ci.num_samplers = (Uint32)samplers;
			ci.num_uniform_buffers = (Uint32)ubufs;
			SDL_GPUShader *s = SDL_CreateGPUShader(dev, &ci);
			if (!s)
				fprintf(stderr, "sdl gpu: shader: %s\n", SDL_GetError());
			return s;
		};
		vs_main = shader(raster_vert_spv, sizeof raster_vert_spv, raster_vert_dxil, sizeof raster_vert_dxil, raster_vert_msl, false, 0, 1, 1);
		fs_main = shader(raster_frag_spv, sizeof raster_frag_spv, raster_frag_dxil, sizeof raster_frag_dxil, raster_frag_msl, true, 1, 2);
		vs_mv = shader(mv_vert_spv, sizeof mv_vert_spv, mv_vert_dxil, sizeof mv_vert_dxil, mv_vert_msl, false, 0, 1);
		fs_mv = shader(mv_frag_spv, sizeof mv_frag_spv, mv_frag_dxil, sizeof mv_frag_dxil, mv_frag_msl, true, 0, 0);
		vs_full = shader(full_vert_spv, sizeof full_vert_spv, full_vert_dxil, sizeof full_vert_dxil, full_vert_msl, false, 0, 0);
		fs_zero = shader(zero_frag_spv, sizeof zero_frag_spv, zero_frag_dxil, sizeof zero_frag_dxil, zero_frag_msl, true, 0, 0);
		fs_resolve = shader(resolve_frag_spv, sizeof resolve_frag_spv, resolve_frag_dxil, sizeof resolve_frag_dxil, resolve_frag_msl, true, 1, 1);
		if (!vs_main || !fs_main || !vs_mv || !fs_mv || !vs_full || !fs_zero || !fs_resolve)
			return false;
		// depth and stencil: 32-bit float depth where there is one (as Metal), else 24-bit
		ds_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT;
		if (!SDL_GPUTextureSupportsFormat(dev, ds_format, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET))
			ds_format = SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT;
		if (!SDL_GPUTextureSupportsFormat(dev, ds_format, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET))
		{
			fprintf(stderr, "sdl gpu: no depth and stencil format\n");
			return false;
		}
		SDL_GPUSamplerCreateInfo sci{};
		sci.min_filter = sci.mag_filter = SDL_GPU_FILTER_NEAREST;
		sci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
		sci.address_mode_u = sci.address_mode_v = sci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		sampler = SDL_CreateGPUSampler(dev, &sci);
		SDL_GPUTextureCreateInfo tci{};
		tci.type = SDL_GPU_TEXTURETYPE_2D;
		tci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UINT;
		tci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
		tci.width = tci.height = 1;
		tci.layer_count_or_depth = 1;
		tci.num_levels = 1;
		dummy = SDL_CreateGPUTexture(dev, &tci);
		if (!sampler || !dummy)
			return false;
		// (the solid see-through pieces' pipelines made now, not at a fight's first: some stages have none made for a cut-out
		// piece by then, and a driver that takes its time over one would hold that picture up)
		for (const bool lit : {false, true})
		{
			lit_now = lit;
			pipeline(K_POLY, 1, 0, true, 6, true, S_SHADOW_WRITE);
		}
		lit_now = false;
		fprintf(stderr, "sdl gpu: %s\n", SDL_GetGPUDeviceDriver(dev));
		return true;
	}

	void raster(const Scene &sc, const u32 *pvr, const u8 *vram, TexCache &tex, u32 *image, int width, int height,
	            const RasterOptions &opt) override
	{
		drew = false;   // (true once it's submitted)
		draw(sc, pvr, vram, tex, image, width, height, opt);
	}
	void finish_one() override
	{
		if (flight.empty()) return;
		const int i = flight.front();
		flight.pop_front();
		complete(slots[i]);
	}
	int in_flight() const override { return (int)flight.size(); }
	bool flight_done() override
	{
		for (const int i : flight)
			if (slots[i].fence && !SDL_QueryGPUFence(dev, slots[i].fence)) return false;
		return true;
	}
	bool lights() const override { return true; }
	void drain() override
	{
		static const bool say = getenv("VF4_TEST_GPU_END") != nullptr;
		if (say) fprintf(stderr, "gpu drain: %zu in flight\n", flight.size());
		while (!flight.empty()) finish_one();
		std::unique_lock<std::mutex> lk(sm);
		if (say) fprintf(stderr, "gpu drain: busy %d %d %d, queue %zu, worker %d, fences %d %d %d\n", int(slots[0].busy), int(slots[1].busy), int(slots[2].busy), out_queue.size(), int(worker.joinable()), int(slots[0].fence != nullptr), int(slots[1].fence != nullptr), int(slots[2].fence != nullptr));
		scv.wait(lk, [&] { return !slots[0].busy && !slots[1].busy && !slots[2].busy && (!telling || DONE_NOT_WAITED); });
		if (say) fprintf(stderr, "gpu drain: done\n");
	}

private:
	SDL_GPUDevice *dev = nullptr;
	bool msl = false, own_video = false, own_dev = true;
	SDL_GPUShader *vs_main = nullptr, *fs_main = nullptr, *vs_mv = nullptr, *fs_mv = nullptr, *vs_full = nullptr, *fs_zero = nullptr, *fs_resolve = nullptr;
	// (antialiasing) the picture averaged down to its own size: the target, its pipeline
	SDL_GPUTexture *small = nullptr;
	int sw_ = 0, sh_ = 0;
	SDL_GPUGraphicsPipeline *resolve_pipe = nullptr;
	SDL_GPUTextureFormat ds_format = SDL_GPU_TEXTUREFORMAT_INVALID;
	SDL_GPUSampler *sampler = nullptr;
	SDL_GPUTexture *dummy = nullptr, *color = nullptr, *ds = nullptr;   // (this picture's: one of targets)
	// The colour and depth targets, one pair for each size drawn lately, as metal_raster.mm's: a stage with a render to a texture draws it
	// (its own small size) and the screen (the scale's) each frame, and one pair made again at each change of size
	// was most of a frame's time at 5x and 6x (about 90 MB of textures freed and made twice a frame)
	struct Target { SDL_GPUTexture *color = nullptr, *ds = nullptr; int w = 0, h = 0; uint64_t used = 0; };
	Target targets[3];
	uint64_t target_uses = 0;
	SDL_GPUBuffer *vbuf = nullptr, *ibuf = nullptr, *mvbuf = nullptr;
	u32 vcap = 0, icap = 0, mvcap = 0;
	// Lighting GPU: each vertex's LitV (a second vertex buffer; one LIT_NONE read for every vertex, by instance, for a
	// scene lit already) and the light sets (the vertex shader's storage buffer)
	SDL_GPUBuffer *lbuf = nullptr, *sbuf = nullptr;
	u32 lcap = 0, scap = 0;
	bool lit_now = false;   // (the scene being drawn has GPU lighting: the pipelines' second buffer read per vertex)
	SDL_GPUTransferBuffer *up = nullptr;
	u32 upcap = 0;
	// A picture in flight: its readback buffer, its fence, and where it's copied out to
	struct Slot
	{
		SDL_GPUTransferBuffer *down = nullptr;
		u32 downcap = 0;
		SDL_GPUFence *fence = nullptr;
		u32 *image = nullptr;
		int width = 0, height = 0;
		RasterOptions opt;
		uint64_t tag = 0;
		Uint64 t0 = 0;
		bool busy = false;   // (in flight or being copied out: under sm)
	};
	Slot slots[3];
	std::deque<int> flight;     // (opt.defer, not async: oldest first, this thread's)
	std::mutex sm;              // (slots' busy, the copy-out queue)
	std::condition_variable scv;
	std::deque<int> out_queue;  // (opt.async: for the copy-out thread)
	std::function<void(uint64_t)> out_done;
	std::thread worker;
	bool stop = false;
	int telling = 0;            // (done(tag) being called, its slot free already: drain() waits for it too. metal_raster.h)

	// A picture waited for and copied out: made opaque, its sides filled, as asked
	void copy_out(Slot &sl)
	{
		static const bool say = getenv("VF4_TEST_GPU_END") != nullptr;
		if (say) fprintf(stderr, "gpu copy: waiting (fence %d)\n", int(sl.fence != nullptr));
		SDL_WaitForGPUFences(dev, true, &sl.fence, 1);
		if (say) fprintf(stderr, "gpu copy: its fence signalled\n");
		SDL_ReleaseGPUFence(dev, sl.fence);
		sl.fence = nullptr;
		gpu_ms = (SDL_GetTicksNS() - sl.t0) / 1e6;
		if (sl.opt.target) return;   // (drawn into the window's texture: nothing to copy)
		const int width = sl.width, height = sl.height;
		const RasterOptions &opt = sl.opt;
		u32 *image = sl.image;
		const u32 *src = (const u32 *)SDL_MapGPUTransferBuffer(dev, sl.down, false);
		if (src)
		{
			const size_t n = (size_t)width * height;
			if (opt.opaque)
				for (size_t i = 0; i < n; i++) image[i] = src[i] | 0xFF000000u;
			else
				memcpy(image, src, n * 4);
			SDL_UnmapGPUTransferBuffer(dev, sl.down);
		}
		if (opt.fill_sides)
		{
			const int l = std::min(width, opt.x_offset * opt.scale), r = std::min(width, (opt.x_offset + 640) * opt.scale);
			const u32 b = opt.border | (opt.opaque ? 0xFF000000u : 0);
			for (int y = 0; y < height; y++)
			{
				u32 *row = image + (size_t)y * width;
				std::fill(row, row + l, b);
				std::fill(row + r, row + width, b);
			}
		}
	}
	void complete(Slot &sl)
	{
		copy_out(sl);
		{
			std::lock_guard<std::mutex> lk(sm);
			sl.busy = false;
		}
		scv.notify_all();
	}
	// The copy-out thread (opt.async): each picture as its fence signals, in order, then done(tag)
	void work()
	{
		for (;;)
		{
			int i;
			std::function<void(uint64_t)> d;
			{
				std::unique_lock<std::mutex> lk(sm);
				scv.wait(lk, [&] { return stop || !out_queue.empty(); });
				if (out_queue.empty()) return;
				i = out_queue.front();
				out_queue.pop_front();
				d = out_done;
			}
			Slot &sl = slots[i];
			copy_out(sl);
			const uint64_t t = sl.tag;
			{
				std::lock_guard<std::mutex> lk(sm);
				sl.busy = false;   // (its slot free for the next picture from here on)
				if (d) telling++;
			}
			scv.notify_all();
			if (!d) continue;
			if (LATE_DONE_MS) std::this_thread::sleep_for(std::chrono::milliseconds(LATE_DONE_MS));
			d(t);
			std::lock_guard<std::mutex> lk(sm);   // (told under the lock: drain() ends, and all this may be gone, only after)
			telling--;
			scv.notify_all();
		}
	}
	std::unordered_map<u64, SDL_GPUGraphicsPipeline *> pipes;
	struct TexEntry { SDL_GPUTexture *t; u32 used; };
	std::unordered_map<u64, TexEntry> texs;
	u32 frame = 0, swept = 0;
	std::vector<PS> ps;
	std::vector<u32> idx;
	std::vector<Run> runs[3];
	std::vector<Tri> sorted, sort_tmp;
	std::vector<float> mvdata;
	// textures made this frame, uploaded in its copy pass
	struct Pending { SDL_GPUTexture *t; const Texture *src; u64 version; };
	std::vector<Pending> pending;

	SDL_GPUBuffer *ensure(SDL_GPUBuffer *b, u32 &cap, u32 bytes, SDL_GPUBufferUsageFlags usage)
	{
		if (b && cap >= bytes)
			return b;
		if (b) SDL_ReleaseGPUBuffer(dev, b);
		cap = std::max<u32>(bytes + bytes / 2, 4096);
		SDL_GPUBufferCreateInfo ci{};
		ci.usage = usage;
		ci.size = cap;
		return SDL_CreateGPUBuffer(dev, &ci);
	}
	SDL_GPUTransferBuffer *ensure_tb(SDL_GPUTransferBuffer *b, u32 &cap, u32 bytes, SDL_GPUTransferBufferUsage usage)
	{
		if (b && cap >= bytes)
			return b;
		if (b) SDL_ReleaseGPUTransferBuffer(dev, b);
		cap = std::max<u32>(bytes + bytes / 2, 65536);
		SDL_GPUTransferBufferCreateInfo ci{};
		ci.usage = usage;
		ci.size = cap;
		return SDL_CreateGPUTransferBuffer(dev, &ci);
	}

	// A pipeline for a kind of draw: blend (the PowerVR's instructions), depth test and write, stencil use
	SDL_GPUGraphicsPipeline *pipeline(Kind kind, int src, int dst, bool plain, int depth_mode, bool zwrite, Stencil s)
	{
		const u64 key = (u64)kind | (u64)src << 2 | (u64)dst << 5 | (u64)plain << 8 | (u64)depth_mode << 9 |
		                (u64)zwrite << 12 | (u64)s << 13 | (u64)(kind == K_POLY && lit_now) << 24;
		auto it = pipes.find(key);
		if (it != pipes.end())
			return it->second;
		SDL_GPUGraphicsPipelineCreateInfo ci{};
		SDL_GPUVertexBufferDescription vbs[2]{};
		SDL_GPUVertexBufferDescription &vb = vbs[0];
		SDL_GPUVertexAttribute va[8]{};
		int nvb = 1;
		vb.slot = 0;
		vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
		if (kind == K_POLY)
		{
			ci.vertex_shader = vs_main;
			ci.fragment_shader = fs_main;
			vb.pitch = sizeof(Vert);
			va[0] = {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, (Uint32)offsetof(Vert, x)};
			va[1] = {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, (Uint32)offsetof(Vert, u)};
			va[2] = {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, (Uint32)offsetof(Vert, col)};
			va[3] = {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, (Uint32)offsetof(Vert, spc)};
			vbs[1].slot = 1;
			vbs[1].pitch = sizeof(LitV);
			vbs[1].input_rate = lit_now ? SDL_GPU_VERTEXINPUTRATE_VERTEX : SDL_GPU_VERTEXINPUTRATE_INSTANCE;
			va[4] = {4, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, (Uint32)offsetof(LitV, pos)};
			va[5] = {5, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, (Uint32)offsetof(LitV, n)};
			va[6] = {6, 1, SDL_GPU_VERTEXELEMENTFORMAT_UINT, (Uint32)offsetof(LitV, set)};
			va[7] = {7, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT, (Uint32)offsetof(LitV, gloss)};
			nvb = 2;
			ci.vertex_input_state.num_vertex_attributes = 8;
		}
		else if (kind == K_MV)
		{
			ci.vertex_shader = vs_mv;
			ci.fragment_shader = fs_mv;
			vb.pitch = 12;
			va[0] = {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0};
			ci.vertex_input_state.num_vertex_attributes = 1;
		}
		else
		{
			ci.vertex_shader = vs_full;
			ci.fragment_shader = fs_zero;
		}
		if (kind != K_SHADOW)
		{
			ci.vertex_input_state.vertex_buffer_descriptions = vbs;
			ci.vertex_input_state.num_vertex_buffers = (Uint32)nvb;
			ci.vertex_input_state.vertex_attributes = va;
		}
		ci.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		ci.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
		ci.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		ci.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
		ci.rasterizer_state.enable_depth_clip = false;   // (clamped, as Metal's depth clip mode)

		SDL_GPUColorTargetDescription ct{};
		ct.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		SDL_GPUColorTargetBlendState &b = ct.blend_state;
		if (kind == K_POLY && !plain)
		{
			static const SDL_GPUBlendFactor sf[8] = {SDL_GPU_BLENDFACTOR_ZERO, SDL_GPU_BLENDFACTOR_ONE,
				SDL_GPU_BLENDFACTOR_DST_COLOR, SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR, SDL_GPU_BLENDFACTOR_SRC_ALPHA,
				SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_GPU_BLENDFACTOR_DST_ALPHA, SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA};
			static const SDL_GPUBlendFactor df[8] = {SDL_GPU_BLENDFACTOR_ZERO, SDL_GPU_BLENDFACTOR_ONE,
				SDL_GPU_BLENDFACTOR_SRC_COLOR, SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR, SDL_GPU_BLENDFACTOR_SRC_ALPHA,
				SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_GPU_BLENDFACTOR_DST_ALPHA, SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA};
			b.enable_blend = true;
			b.src_color_blendfactor = b.src_alpha_blendfactor = sf[src & 7];
			b.dst_color_blendfactor = b.dst_alpha_blendfactor = df[dst & 7];
			b.color_blend_op = b.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
		}
		else if (kind == K_MV)
		{
			b.enable_color_write_mask = true;
			b.color_write_mask = 0;
		}
		else if (kind == K_SHADOW)   // colour x shadow scale (the blend constant), alpha kept
		{
			b.enable_blend = true;
			b.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
			b.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_CONSTANT_COLOR;
			b.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
			b.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			b.color_blend_op = b.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
		}
		ci.target_info.color_target_descriptions = &ct;
		ci.target_info.num_color_targets = 1;
		ci.target_info.has_depth_stencil_target = true;
		ci.target_info.depth_stencil_format = ds_format;

		static const SDL_GPUCompareOp cmp[8] = {SDL_GPU_COMPAREOP_NEVER, SDL_GPU_COMPAREOP_LESS, SDL_GPU_COMPAREOP_EQUAL,
			SDL_GPU_COMPAREOP_LESS_OR_EQUAL, SDL_GPU_COMPAREOP_GREATER, SDL_GPU_COMPAREOP_NOT_EQUAL,
			SDL_GPU_COMPAREOP_GREATER_OR_EQUAL, SDL_GPU_COMPAREOP_ALWAYS};
		SDL_GPUDepthStencilState &d = ci.depth_stencil_state;
		d.enable_depth_test = true;
		d.compare_op = cmp[depth_mode & 7];
		d.enable_depth_write = zwrite;
		if (s != S_NONE)
		{
			d.enable_stencil_test = true;
			SDL_GPUStencilOpState st{};
			st.fail_op = SDL_GPU_STENCILOP_KEEP;
			st.depth_fail_op = SDL_GPU_STENCILOP_KEEP;
			st.compare_op = SDL_GPU_COMPAREOP_ALWAYS;
			Uint8 rmask = 0xFF, wmask = 0;
			switch (s)
			{
			case S_SHADOW_WRITE:   // bit 7: the polygon takes shadows (reference 0x80 or 0)
				st.pass_op = SDL_GPU_STENCILOP_REPLACE; wmask = 0x80; break;
			case S_MV_XOR:
				st.pass_op = SDL_GPU_STENCILOP_INVERT; wmask = 0x02; break;
			case S_MV_OR:   // reference 0x02
				st.pass_op = SDL_GPU_STENCILOP_REPLACE; wmask = 0x02; break;
			case S_SUM_INCL:   // where the volume bit is set, set the summary bit (reference 0x03)
				st.compare_op = SDL_GPU_COMPAREOP_EQUAL; rmask = 0x02; st.pass_op = SDL_GPU_STENCILOP_REPLACE; wmask = 0x01; break;
			case S_SUM_EXCL:   // where the volume bit is set, clear the summary bit (reference 0x02)
				st.compare_op = SDL_GPU_COMPAREOP_EQUAL; rmask = 0x02; st.pass_op = SDL_GPU_STENCILOP_ZERO; wmask = 0x01; break;
			case S_CLEARVOL:
				st.pass_op = SDL_GPU_STENCILOP_ZERO; wmask = 0x02; break;
			case S_SHADOW_APPLY:   // reference 0x81: takes shadows and is in a volume
				st.compare_op = SDL_GPU_COMPAREOP_EQUAL; rmask = 0x81; st.pass_op = SDL_GPU_STENCILOP_KEEP; wmask = 0; break;
			case S_SHADOW_FOG:   // the same pixels, each once (its summary bit cleared)
				st.compare_op = SDL_GPU_COMPAREOP_EQUAL; rmask = 0x81; st.pass_op = SDL_GPU_STENCILOP_ZERO; wmask = 0x01; break;
			default: break;
			}
			d.front_stencil_state = d.back_stencil_state = st;
			d.compare_mask = rmask;
			d.write_mask = wmask;
		}
		// (timed: a pipeline made while a frame's drawn holds that frame up, 5-50 ms on some drivers; one that takes 2 ms
		// or more says so in the log, with how many have been made, so a tester's log shows whether these are hitches
		// worth making ahead; VF4_PIPE_LOG: every one)
		const Uint64 pt0 = SDL_GetTicksNS();
		SDL_GPUGraphicsPipeline *p = SDL_CreateGPUGraphicsPipeline(dev, &ci);
		const double pms = double(SDL_GetTicksNS() - pt0) / 1e6;
		static const bool pipe_log = getenv("VF4_PIPE_LOG") != nullptr;
		if (pms >= 2 || pipe_log)
			fprintf(stderr, "sdl gpu: pipeline %zu made in %.1f ms\n", pipes.size() + 1, pms);
		if (!p)
			fprintf(stderr, "sdl gpu: pipeline: %s\n", SDL_GetError());
		pipes[key] = p;
		return p;
	}

	SDL_GPUTexture *texture(const Texture *t)
	{
		auto it = texs.find(t->version);
		if (it != texs.end())
		{
			it->second.used = frame;
			return it->second.t;
		}
		SDL_GPUTextureCreateInfo ci{};
		ci.type = SDL_GPU_TEXTURETYPE_2D;
		ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UINT;
		ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
		ci.width = (Uint32)t->w;
		ci.height = (Uint32)t->h;
		ci.layer_count_or_depth = 1;
		ci.num_levels = (Uint32)t->levels;
		SDL_GPUTexture *g = SDL_CreateGPUTexture(dev, &ci);
		if (!g)
			return dummy;
		texs[t->version] = {g, frame};
		pending.push_back({g, t, t->version});
		return g;
	}

	// (antialiasing) the averaged picture's target at w x h and its pipeline, made when first needed
	bool resolve_target(int w, int h)
	{
		if (!small || sw_ != w || sh_ != h)
		{
			if (small) SDL_ReleaseGPUTexture(dev, small);
			SDL_GPUTextureCreateInfo ci{};
			ci.type = SDL_GPU_TEXTURETYPE_2D;
			ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
			ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
			ci.width = (Uint32)w;
			ci.height = (Uint32)h;
			ci.layer_count_or_depth = 1;
			ci.num_levels = 1;
			small = SDL_CreateGPUTexture(dev, &ci);
			sw_ = small ? w : 0;
			sh_ = h;
		}
		if (!resolve_pipe)
		{
			SDL_GPUGraphicsPipelineCreateInfo ci{};
			ci.vertex_shader = vs_full;
			ci.fragment_shader = fs_resolve;
			ci.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			SDL_GPUColorTargetDescription ct{};
			ct.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
			ci.target_info.color_target_descriptions = &ct;
			ci.target_info.num_color_targets = 1;
			resolve_pipe = SDL_CreateGPUGraphicsPipeline(dev, &ci);
			if (!resolve_pipe) fprintf(stderr, "sdl gpu: antialiasing: %s\n", SDL_GetError());
		}
		return small && resolve_pipe;
	}

	void draw(const Scene &sc, const u32 *pvr, const u8 *vram, TexCache &tc, u32 *image, int out_w, int out_h,
	          const RasterOptions &out_opt)
	{
		frame++;
		// antialiasing: everything drawn aa times larger each way (the scale too), then averaged down to out_w x out_h
		int A = std::clamp(out_opt.aa, 1, 3);
		while (A > 1 && (out_w * A > 16384 || out_h * A > 16384)) A--;   // (the largest texture a GPU must allow)
		RasterOptions opt = out_opt;
		opt.scale *= A;
		const int width = out_w * A, height = out_h * A;
		auto P = [&](u32 off) { return pvr[off / 4]; };

		// Fog, alpha reference, shadow scale: as pvr_raster.cpp
		FUni fu{};
		{
			u32 d = P(R_FOG_DENSITY);
			fu.density = (float)((d >> 8) & 255) / 128.f * std::ldexp(1.f, (int8_t)(d & 255));
			for (int i = 0; i < 128; i++)
			{
				u32 e = P(R_FOG_TABLE + i * 4);
				fu.tab[i * 2] = ((e >> 8) & 255) / 255.f;
				fu.tab[i * 2 + 1] = (e & 255) / 255.f;
			}
			auto unp = [](float *to, u32 v, bool alpha) {
				to[0] = ((v >> 16) & 255) / 255.f; to[1] = ((v >> 8) & 255) / 255.f; to[2] = (v & 255) / 255.f;
				to[3] = alpha ? (v >> 24) / 255.f : 0;
			};
			unp(fu.ram, P(R_FOG_COL_RAM), false);
			unp(fu.vert, P(R_FOG_COL_VERT), false);
			u32 mn = P(R_FOG_CLAMP_MIN), mx = P(R_FOG_CLAMP_MAX);
			fu.clamp_on = mn != 0 || mx != 0xFFFFFFFF;
			unp(fu.clamp_min, mn, true);
			unp(fu.clamp_max, mx, true);
			fu.pt_ref = (P(R_PT_ALPHA_REF) & 255) / 255.f;
		}
		float shad_scale = (P(R_FPU_SHAD_SCALE) & 255) / 256.f;
		double cull_small = 0;   // FPU_CULL_VAL in the frame's pixels ("cull if small", as pvr_raster.cpp)
		{
			u32 cv = P(R_FPU_CULL_VAL);
			float f;
			memcpy(&f, &cv, 4);
			if (f == f)
				cull_small = std::fabs((double)f) * out_opt.scale * out_opt.scale;   // (the vertices are in the picture's own pixels)
		}

		// Polygon states and textures (metal_raster.mm's)
		tc.new_frame();
		for (const Pending &pd : pending)   // (made for a picture given up before their texels were sent: not kept, they'd show whatever was in the card's memory)
			if (auto it = texs.find(pd.version); it != texs.end() && it->second.t == pd.t) { SDL_ReleaseGPUTexture(dev, pd.t); texs.erase(it); }
		pending.clear();
		ps.resize(sc.polys.size());
		static const float lod_bias[16] = {0, -4, -2, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
		for (size_t i = 0; i < sc.polys.size(); i++)
		{
			const Poly &p = sc.polys[i];
			PS &s = ps[i];
			u32 tsp = p.tsp, isp = p.isp;
			GPoly &g = s.g;
			g = {};
			s.tex = p.texture ? tc.get(p.tcw, tsp, vram, pvr) : nullptr;
			g.flags = (s.tex ? F_TEX : 0) | (p.offset ? F_OFFSET : 0) | (p.gouraud ? F_GOURAUD : 0)
			        | (((tsp >> 20) & 1) ? F_USE_ALPHA : 0) | (((tsp >> 19) & 1) ? F_IGNORE_TEX_A : 0)
			        | (((tsp >> 13) & 3) ? F_BILINEAR : 0) | (((tsp >> 16) & 1) ? F_CLAMP_U : 0)
			        | (((tsp >> 15) & 1) ? F_CLAMP_V : 0) | (((tsp >> 18) & 1) ? F_FLIP_U : 0)
			        | (((tsp >> 17) & 1) ? F_FLIP_V : 0) | (((tsp >> 21) & 1) ? F_COLOR_CLAMP : 0);
			g.shad_instr = (tsp >> 6) & 3;
			g.fog_ctrl = (tsp >> 22) & 3;
			g.dst_instr = (tsp >> 26) & 7;
			g.src_instr = (tsp >> 29) & 7;
			g.lod_bias = lod_bias[(tsp >> 8) & 15];
			g.levels = s.tex && ((tsp >> 13) & 3) ? s.tex->levels : 1;   // point sampling: the full-size image
			g.tw = s.tex ? (float)s.tex->w : 1;
			g.th = s.tex ? (float)s.tex->h : 1;
			s.depth_mode = (isp >> 29) & 7;
			s.cull = (isp >> 27) & 3;
			s.zwrite = !((isp >> 26) & 1);
			s.shadow = p.shadow;
			s.blend_plain = g.src_instr == 1 && g.dst_instr == 0;
			u32 tcl = p.tileclip;
			s.clip_mode = (int)(tcl >> 28) < 2 ? 0 : (int)(tcl >> 28) & 1 ? 3 : 2;
			int cx0 = (int)(tcl & 63) * 32, cx1 = (int)(((tcl >> 6) & 63) + 1) * 32;
			int cy0 = (int)((tcl >> 12) & 31) * 32, cy1 = (int)(((tcl >> 17) & 31) + 1) * 32;
			if (s.clip_mode && cx0 == 0 && cy0 == 0 && cx1 >= width / opt.scale - 2 * opt.x_offset && cy1 >= height / opt.scale)
				s.clip_mode = 0;
			s.sx0 = (cx0 + opt.x_offset) * opt.scale;
			s.sx1 = (cx1 + opt.x_offset) * opt.scale;
			s.sy0 = cy0 * opt.scale;
			s.sy1 = cy1 * opt.scale;
			if (s.clip_mode == 3)
			{
				g.flags |= F_CLIP_OUT;
				g.cx0 = s.sx0; g.cx1 = s.sx1; g.cy0 = s.sy0; g.cy1 = s.sy1;
			}
		}

		// Triangles per pass, as the CPU bins them (metal_raster.mm's); each from its third vertex (flat shading
		// takes the third vertex's colours, and the first vertex is the provoking one here)
		sorted = sc.tris[L_TRANS];
		sort_by_zkey(sorted, sort_tmp);
		const size_t solid = solid_first(sc, sorted, sort_tmp);
		order_translucent(sc, sorted, out_w, out_h, out_opt.scale, cull_small, out_opt.threads, solid);   // (the vertices are in the picture's own pixels)
		const std::vector<Tri> *lists[3] = {&sc.tris[L_OPAQUE], &sc.tris[L_PUNCH], &sorted};
		idx.clear();
		for (int pass = 0; pass < 3; pass++)
		{
			auto &rs = runs[pass];
			rs.clear();
			static const bool per_poly = getenv("VF4_GPU_RUN_PER_POLY") != nullptr;   // (test: a run a polygon, as before)
			u32 joined = ~0u;   // (the polygon last joined to the run: its other triangles aren't compared again)
			for (const Tri &t : *lists[pass])
			{
				const Vert &a = sc.verts[t.v[0]], &b = sc.verts[t.v[1]], &c = sc.verts[t.v[2]];
				float ymn = std::min(a.y, std::min(b.y, c.y)), ymx = std::max(a.y, std::max(b.y, c.y));
				float xmn = std::min(a.x, std::min(b.x, c.x)), xmx = std::max(a.x, std::max(b.x, c.x));
				if (!(ymx >= 0 && ymn < out_h && xmx >= 0 && xmn < out_w))
					continue;
				if (!(a.z > 0 && b.z > 0 && c.z > 0) || !(std::fabs(a.x) < 1e25f && std::fabs(b.x) < 1e25f && std::fabs(c.x) < 1e25f))
					continue;
				const PS &s = ps[t.poly];
				double det = ((double)b.x - a.x) * ((double)c.y - a.y) - ((double)c.x - a.x) * ((double)b.y - a.y);
				if (!(det == det) || det == 0)
					continue;
				if (s.cull >= 1 && std::fabs(det) < cull_small)
					continue;
				if (s.cull >= 2 && (s.cull == 2) == (det < 0))
					continue;
				if (s.clip_mode == 2 && (s.sx0 >= std::min(s.sx1, width) || s.sy0 >= std::min(s.sy1, height)))
					continue;
				const bool hides = pass == 2 && size_t(&t - lists[pass]->data()) < solid;
				if (!rs.empty() && rs.back().solid == hides && rs.back().first + rs.back().count == idx.size() &&
				    (rs.back().poly == t.poly || t.poly == joined || (!per_poly && same_draw(ps[rs.back().poly], ps[t.poly]))))
				{
					rs.back().count += 3;
					if (rs.back().poly != t.poly) joined = t.poly;
				}
				else
				{
					rs.push_back({(u32)idx.size(), 3, t.poly, hides});
					joined = ~0u;
				}
				idx.push_back(t.v[2]);
				idx.push_back(t.v[0]);
				idx.push_back(t.v[1]);
			}
		}
		mvdata.resize(sc.mvtris.size() * 9);
		for (size_t i = 0; i < sc.mvtris.size(); i++)
		{
			const MvTri &m = sc.mvtris[i];
			for (int k = 0; k < 3; k++)
			{
				mvdata[i * 9 + k * 3] = m.x[k];
				mvdata[i * 9 + k * 3 + 1] = m.y[k];
				mvdata[i * 9 + k * 3 + 2] = m.z[k];
			}
		}
		VUni vu{2.f / out_w, 2.f / out_h, 1.f, soft_highlights.load(std::memory_order_relaxed) ? 1.f : 0.f};   // (the vertices in the picture's own pixels, over the whole target)

		// Textures first (so the uploads know their sizes), then the buffers
		for (const auto &rs : runs)
			for (const Run &r : rs)
				if (ps[r.poly].tex) texture(ps[r.poly].tex);
		const u32 vbytes = (u32)std::max<size_t>(sc.verts.size() * sizeof(Vert), 16);
		const u32 ibytes = (u32)std::max<size_t>(idx.size() * 4, 16);
		const u32 mbytes = (u32)std::max<size_t>(mvdata.size() * 4, 16);
		lit_now = sc.gpu_lit;
		const u32 lbytes = (u32)((lit_now ? std::max<size_t>(sc.verts.size(), 1) : 1) * sizeof(LitV));
		const u32 sbytes = (u32)(std::max<size_t>(sc.light_sets.size(), LIGHT_SET_FLOATS) * 4);
		u32 tbytes = 0;
		for (const Pending &pd : pending)
			for (int l = 0; l < pd.src->levels; l++) tbytes += (u32)(pd.src->lw[l] * pd.src->lh[l] * 4);
		vbuf = ensure(vbuf, vcap, vbytes, SDL_GPU_BUFFERUSAGE_VERTEX);
		ibuf = ensure(ibuf, icap, ibytes, SDL_GPU_BUFFERUSAGE_INDEX);
		mvbuf = ensure(mvbuf, mvcap, mbytes, SDL_GPU_BUFFERUSAGE_VERTEX);
		lbuf = ensure(lbuf, lcap, lbytes, SDL_GPU_BUFFERUSAGE_VERTEX);
		sbuf = ensure(sbuf, scap, sbytes, SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ);
		const u32 upbytes = vbytes + ibytes + mbytes + lbytes + sbytes + tbytes;
		up = ensure_tb(up, upcap, upbytes, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD);
		// A slot not in flight (the oldest finished if all are)
		int si = -1;
		for (;;)
		{
			{
				std::unique_lock<std::mutex> lk(sm);
				for (int i = 0; i < 3 && si < 0; i++)
					if (!slots[i].busy) si = i;
				if (si < 0 && flight.empty())   // (all with the copy-out thread: till one's copied out)
				{
					scv.wait(lk, [&] { return !slots[0].busy || !slots[1].busy || !slots[2].busy; });
					continue;
				}
			}
			if (si >= 0) break;
			finish_one();
		}
		Slot &sl = slots[si];
		const u32 dbytes = (u32)out_w * out_h * 4;
		// (the picture's way back to the CPU only where it goes back: drawn into the window's texture it never does, and the
		// three slots' buffers were the picture's size each, 60 MB at 4x: an independent performance audit, 18 Dec)
		if (!opt.target) sl.down = ensure_tb(sl.down, sl.downcap, dbytes, SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD);
		if (!vbuf || !ibuf || !mvbuf || !lbuf || !sbuf || !up || (!opt.target && !sl.down))
		{
			fprintf(stderr, "sdl gpu: buffers: %s\n", SDL_GetError());
			return;
		}
		Target *tg = nullptr;
		for (Target &t : targets)
			if (t.color && t.ds && t.w == width && t.h == height) tg = &t;
		if (!tg)   // (a size not drawn lately: the pair used longest ago (or none yet) made again at it)
		{
			tg = &targets[0];
			for (Target &t : targets)
				if (!t.color || t.used < tg->used) tg = &t;
			if (tg->color) SDL_ReleaseGPUTexture(dev, tg->color);
			if (tg->ds) SDL_ReleaseGPUTexture(dev, tg->ds);
			*tg = Target{};
			SDL_GPUTextureCreateInfo ci{};
			ci.type = SDL_GPU_TEXTURETYPE_2D;
			ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
			ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;   // (sampled: blitted to opt.target)
			ci.width = (Uint32)width;
			ci.height = (Uint32)height;
			ci.layer_count_or_depth = 1;
			ci.num_levels = 1;
			const SDL_GPUTextureCreateInfo col = ci;
			ci.format = ds_format;
			ci.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
			// (tests: VF4_TEST_GPU_NO_TARGET=N: no memory for the Nth pair of these made, as a card with little says)
			static const int test_none = getenv("VF4_TEST_GPU_NO_TARGET") ? atoi(getenv("VF4_TEST_GPU_NO_TARGET")) : 0;
			static int test_made = 0;
			const bool none = test_none && ++test_made == test_none;
			for (int tries = 0; tries < 2 && !none; tries++)
			{
				tg->color = SDL_CreateGPUTexture(dev, &col);
				tg->ds = SDL_CreateGPUTexture(dev, &ci);
				if ((tg->color && tg->ds) || tries) break;
				// (the graphics card's memory full, as at 21:9 and 4x: the sizes drawn before let go, and once more)
				if (tg->color) SDL_ReleaseGPUTexture(dev, tg->color);
				if (tg->ds) SDL_ReleaseGPUTexture(dev, tg->ds);
				for (Target &t : targets)
				{
					if (&t == tg) continue;
					if (t.color) SDL_ReleaseGPUTexture(dev, t.color);
					if (t.ds) SDL_ReleaseGPUTexture(dev, t.ds);
					t = Target{};
				}
				*tg = Target{};
				SDL_WaitForGPUIdle(dev);
			}
			if (!tg->color || !tg->ds)
			{
				fprintf(stderr, "sdl gpu: targets: %s\n", SDL_GetError());
				if (tg->color) SDL_ReleaseGPUTexture(dev, tg->color);
				if (tg->ds) SDL_ReleaseGPUTexture(dev, tg->ds);
				*tg = Target{};
				color = ds = nullptr;
				return;
			}
			tg->w = width;
			tg->h = height;
		}
		tg->used = ++target_uses;
		color = tg->color;
		ds = tg->ds;

		u8 *m = (u8 *)SDL_MapGPUTransferBuffer(dev, up, true);
		if (!m)
			return;
		u32 off = 0;
		const u32 voff = off;
		if (!sc.verts.empty()) memcpy(m + off, sc.verts.data(), sc.verts.size() * sizeof(Vert));
		off += vbytes;
		const u32 ioff = off;
		if (!idx.empty()) memcpy(m + off, idx.data(), idx.size() * 4);
		off += ibytes;
		const u32 moff = off;
		if (!mvdata.empty()) memcpy(m + off, mvdata.data(), mvdata.size() * 4);
		off += mbytes;
		const u32 loff = off;
		{
			LitV *lv = (LitV *)(m + off);
			const size_t n = lbytes / sizeof(LitV), have = lit_now ? std::min(sc.lit.size(), n) : 0;
			if (have) memcpy(lv, sc.lit.data(), have * sizeof(LitV));
			for (size_t i = have; i < n; i++) lv[i] = LitV{{0, 0, 0}, {0, 0, 0}, LIT_NONE, 0};
		}
		off += lbytes;
		const u32 soff = off;
		if (!sc.light_sets.empty()) memcpy(m + off, sc.light_sets.data(), sc.light_sets.size() * 4);
		off += sbytes;
		const u32 toff = off;
		for (const Pending &pd : pending)
			for (int l = 0; l < pd.src->levels; l++)
			{
				const u32 n = (u32)(pd.src->lw[l] * pd.src->lh[l] * 4);
				memcpy(m + off, &pd.src->texels[pd.src->offs[l]], n);
				off += n;
			}
		SDL_UnmapGPUTransferBuffer(dev, up);

		// (tests: VF4_TEST_GPU_LOST=N: the device taken as lost at this raster's Nth picture)
		static const long long test_lost = getenv("VF4_TEST_GPU_LOST") ? atoll(getenv("VF4_TEST_GPU_LOST")) : 0;
		if (test_lost > 0 && (long long)frame == test_lost) gpu_lost_note("test: VK_ERROR_DEVICE_LOST");
		if (gpu_lost()) return;
		SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(dev);
		if (!cb)
		{
			gpu_lost_note(SDL_GetError());
			return;
		}
		{
			SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
			auto upload = [&](SDL_GPUBuffer *b, u32 from, u32 n) {
				SDL_GPUTransferBufferLocation src{up, from};
				SDL_GPUBufferRegion dst{b, 0, n};
				SDL_UploadToGPUBuffer(cp, &src, &dst, true);
			};
			upload(vbuf, voff, vbytes);
			upload(ibuf, ioff, ibytes);
			upload(mvbuf, moff, mbytes);
			upload(lbuf, loff, lbytes);
			upload(sbuf, soff, sbytes);
			u32 o = toff;
			for (const Pending &pd : pending)
				for (int l = 0; l < pd.src->levels; l++)
				{
					SDL_GPUTextureTransferInfo src{};
					src.transfer_buffer = up;
					src.offset = o;
					src.pixels_per_row = (Uint32)pd.src->lw[l];
					src.rows_per_layer = (Uint32)pd.src->lh[l];
					SDL_GPUTextureRegion dst{};
					dst.texture = pd.t;
					dst.mip_level = (Uint32)l;
					dst.w = (Uint32)pd.src->lw[l];
					dst.h = (Uint32)pd.src->lh[l];
					dst.d = 1;
					SDL_UploadToGPUTexture(cp, &src, &dst, false);
					o += (u32)(pd.src->lw[l] * pd.src->lh[l] * 4);
				}
			SDL_EndGPUCopyPass(cp);
			pending.clear();
		}

		SDL_GPUColorTargetInfo cti{};
		const u32 bc = opt.border;
		cti.texture = color;
		cti.clear_color = {(bc & 255) / 255.f, ((bc >> 8) & 255) / 255.f, ((bc >> 16) & 255) / 255.f, (bc >> 24) / 255.f};
		cti.load_op = SDL_GPU_LOADOP_CLEAR;
		cti.store_op = SDL_GPU_STOREOP_STORE;
		cti.cycle = true;   // (a picture still in flight keeps its own)
		SDL_GPUDepthStencilTargetInfo dti{};
		dti.texture = ds;
		dti.clear_depth = 0;
		dti.clear_stencil = 0;
		dti.load_op = dti.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
		dti.store_op = dti.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		dti.cycle = true;
		SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cb, &cti, 1, &dti);
		const SDL_Rect full{0, 0, width, height};
		SDL_SetGPUScissor(rp, &full);
		SDL_PushGPUVertexUniformData(cb, 0, &vu, sizeof vu);
		SDL_PushGPUFragmentUniformData(cb, 1, &fu, sizeof fu);
		const SDL_GPUBufferBinding vbind{vbuf, 0}, mvbind{mvbuf, 0}, ibind{ibuf, 0};

		auto draw_pass = [&](int pass) {
			SDL_GPUGraphicsPipeline *cur = nullptr;
			bool scissored = false;
			const SDL_GPUBufferBinding binds[2] = {vbind, {lbuf, 0}};
			SDL_BindGPUVertexBuffers(rp, 0, binds, 2);
			SDL_BindGPUVertexStorageBuffers(rp, 0, &sbuf, 1);
			SDL_BindGPUIndexBuffer(rp, &ibind, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			for (const Run &r : runs[pass])
			{
				PS &s = ps[r.poly];
				s.g.pass = pass;
				// (a solid one as a cut-out one's drawn, plain with its depth written: a pipeline most fights have made already.
				// Its shadow bit, written too, is read by nothing after this)
				SDL_GPUGraphicsPipeline *want = r.solid ? pipeline(K_POLY, 1, 0, true, 6, true, S_SHADOW_WRITE) : pass == 2
					? pipeline(K_POLY, s.g.src_instr, s.g.dst_instr, s.blend_plain, 6, false, S_NONE)
					: pipeline(K_POLY, s.g.src_instr, s.g.dst_instr, s.blend_plain, pass == 0 ? s.depth_mode : 6,
					           pass == 1 || s.zwrite, S_SHADOW_WRITE);
				if (!want)
					continue;
				if (want != cur) { SDL_BindGPUGraphicsPipeline(rp, want); cur = want; }
				if (pass != 2 || r.solid)
					SDL_SetGPUStencilReference(rp, s.shadow ? 0x80 : 0);
				if (s.clip_mode == 2)
				{
					int x0 = std::max(0, s.sx0), y0 = std::max(0, s.sy0);
					int x1 = std::min(width, s.sx1), y1 = std::min(height, s.sy1);
					const SDL_Rect sr{x0, y0, x1 - x0, y1 - y0};
					SDL_SetGPUScissor(rp, &sr);
					scissored = true;
				}
				else if (scissored)
				{
					SDL_SetGPUScissor(rp, &full);
					scissored = false;
				}
				SDL_PushGPUFragmentUniformData(cb, 0, &s.g, sizeof s.g);
				const SDL_GPUTextureSamplerBinding tb{s.tex ? texture(s.tex) : dummy, sampler};
				SDL_BindGPUFragmentSamplers(rp, 0, &tb, 1);
				SDL_DrawGPUIndexedPrimitives(rp, r.count, 1, r.first, 0, 0);
			}
			if (scissored)
				SDL_SetGPUScissor(rp, &full);
		};
		draw_pass(0);
		draw_pass(1);

		// Opaque modifier volumes, as pvr_raster.cpp's draw_band
		if (opt.modvols && !sc.mvols[0].empty())
		{
			SDL_BindGPUVertexBuffers(rp, 0, &mvbind, 1);
			std::vector<u32> tris;
			auto draw_mv = [&](u32 first, u32 count, int cull) {
				for (u32 k = first; k < first + count; k++)
				{
					const MvTri &t = sc.mvtris[k];
					double det = ((double)t.x[1] - t.x[0]) * ((double)t.y[2] - t.y[0]) - ((double)t.x[2] - t.x[0]) * ((double)t.y[1] - t.y[0]);
					if (!(det == det) || det == 0)
						continue;
					if (cull >= 2 && (cull == 2) == (det < 0))
						continue;
					tris.push_back(k);
				}
				for (size_t i = 0; i < tris.size();)
				{
					size_t j = i + 1;
					while (j < tris.size() && tris[j] == tris[j - 1] + 1) j++;
					SDL_DrawGPUPrimitives(rp, (Uint32)(j - i) * 3, 1, tris[i] * 3, 0);
					i = j;
				}
				tris.clear();
			};
			auto bind = [&](SDL_GPUGraphicsPipeline *p) { if (p) SDL_BindGPUGraphicsPipeline(rp, p); return p != nullptr; };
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
				if (bind(pipeline(K_MV, 0, 0, true, 4, false, or_mode ? S_MV_OR : S_MV_XOR)))
				{
					SDL_SetGPUStencilReference(rp, 0x02);
					draw_mv(mv.first, mv.count, cull);
				}
				if (mode == 1 || mode == 2)
				{
					u32 n = mv.first + mv.count - (u32)mod_base;
					if (bind(pipeline(K_MV, 0, 0, true, 7, false, mode == 1 ? S_SUM_INCL : S_SUM_EXCL)))
					{
						SDL_SetGPUStencilReference(rp, mode == 1 ? 0x03 : 0x02);
						draw_mv((u32)mod_base, n, 0);
					}
					if (bind(pipeline(K_MV, 0, 0, true, 7, false, S_CLEARVOL)))
						draw_mv((u32)mod_base, n, 0);
					mod_base = -1;
				}
			}
			if (bind(pipeline(K_SHADOW, 0, 0, true, 7, false, S_SHADOW_APPLY)))
			{
				SDL_SetGPUStencilReference(rp, 0x81);
				SDL_SetGPUBlendConstants(rp, SDL_FColor{shad_scale, shad_scale, shad_scale, 1});
				SDL_DrawGPUPrimitives(rp, 3, 1, 0, 0);
			}
			// the fog's part put back over the shadows (metal_raster.mm's)
			if (fog_over_shadows(sc, pvr) && bind(pipeline(K_POLY, 4, 1, false, 2, false, S_SHADOW_FOG)))
			{
				const SDL_GPUBufferBinding binds[2] = {vbind, {lbuf, 0}};
				SDL_BindGPUVertexBuffers(rp, 0, binds, 2);
				SDL_BindGPUVertexStorageBuffers(rp, 0, &sbuf, 1);
				SDL_BindGPUIndexBuffer(rp, &ibind, SDL_GPU_INDEXELEMENTSIZE_32BIT);
				SDL_SetGPUStencilReference(rp, 0x81);
				const SDL_GPUTextureSamplerBinding tb{dummy, sampler};
				SDL_BindGPUFragmentSamplers(rp, 0, &tb, 1);
				FUni fs = fu;
				for (int k = 0; k < 3; k++) fs.ram[k] *= 1 - shad_scale;
				SDL_PushGPUFragmentUniformData(cb, 1, &fs, sizeof fs);
				for (int pass = 0; pass < 2; pass++)
					for (const Run &r : runs[pass])
					{
						const PS &s = ps[r.poly];
						if (!s.shadow || s.g.fog_ctrl != 0) continue;
						GPoly g = s.g;
						g.flags &= F_CLIP_OUT;
						g.fog_ctrl = 3, g.src_instr = 4, g.dst_instr = 1, g.pass = 0;
						SDL_PushGPUFragmentUniformData(cb, 0, &g, sizeof g);
						SDL_DrawGPUIndexedPrimitives(rp, r.count, 1, r.first, 0, 0);
					}
				SDL_PushGPUFragmentUniformData(cb, 1, &fu, sizeof fu);
			}
		}
		draw_pass(2);
		SDL_EndGPURenderPass(rp);

		SDL_GPUTexture *pic = color;   // (the picture at its own size)
		if (A > 1 && resolve_target(out_w, out_h))
		{
			SDL_GPUColorTargetInfo rti{};
			rti.texture = small;
			rti.load_op = SDL_GPU_LOADOP_DONT_CARE;
			rti.store_op = SDL_GPU_STOREOP_STORE;
			rti.cycle = true;
			SDL_GPURenderPass *rr = SDL_BeginGPURenderPass(cb, &rti, 1, nullptr);
			SDL_BindGPUGraphicsPipeline(rr, resolve_pipe);
			const SDL_GPUTextureSamplerBinding tsb{color, sampler};
			SDL_BindGPUFragmentSamplers(rr, 0, &tsb, 1);
			const int32_t k[4] = {A, 0, 0, 0};
			SDL_PushGPUFragmentUniformData(cb, 0, k, sizeof k);
			SDL_DrawGPUPrimitives(rr, 3, 1, 0, 0);
			SDL_EndGPURenderPass(rr);
			pic = small;
		}

		if (opt.target)
		{   // (the window's texture: cleared to the border, opaque, and the picture blitted in, all of it or between
			// the sides)
			const int l = out_opt.fill_sides ? std::min(out_w, out_opt.x_offset * out_opt.scale) : 0;
			const int r = out_opt.fill_sides ? std::min(out_w, (out_opt.x_offset + 640) * out_opt.scale) : out_w;
			SDL_GPUBlitInfo bi{};
			bi.source.texture = pic;
			bi.source.x = (Uint32)l;
			bi.source.w = (Uint32)std::max(0, r - l);
			bi.source.h = (Uint32)out_h;
			bi.destination = bi.source;
			bi.destination.texture = (SDL_GPUTexture *)opt.target;
			const u32 b = opt.border;
			bi.load_op = SDL_GPU_LOADOP_CLEAR;
			bi.clear_color = SDL_FColor{(b & 255) / 255.f, (b >> 8 & 255) / 255.f, (b >> 16 & 255) / 255.f, 1};
			bi.filter = SDL_GPU_FILTER_NEAREST;
			if (bi.source.w) SDL_BlitGPUTexture(cb, &bi);
		}
		else
		{
			SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
			SDL_GPUTextureRegion src{};
			src.texture = pic;
			src.w = (Uint32)out_w;
			src.h = (Uint32)out_h;
			src.d = 1;
			SDL_GPUTextureTransferInfo dst{};
			dst.transfer_buffer = sl.down;
			dst.pixels_per_row = (Uint32)out_w;
			dst.rows_per_layer = (Uint32)out_h;
			SDL_DownloadFromGPUTexture(cp, &src, &dst);
			SDL_EndGPUCopyPass(cp);
		}
		sl.t0 = SDL_GetTicksNS();
		sl.fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cb);
		if (!sl.fence)
		{
			fprintf(stderr, "sdl gpu: submit: %s\n", SDL_GetError());
			gpu_lost_note(SDL_GetError());
			return;
		}
		drew = true;
		sl.image = image;
		sl.width = out_w;
		sl.height = out_h;
		sl.opt = out_opt;
		sl.tag = tag;
		{
			std::lock_guard<std::mutex> lk(sm);
			sl.busy = true;
		}
		if (opt.async && done)
		{
			if (!worker.joinable())
			{
#ifdef _WIN32
				// (at the drawing thread's priority: every picture goes through it on its way to the screen)
				const int as = GetThreadPriority(GetCurrentThread());
				worker = std::thread([this, as] { SetThreadPriority(GetCurrentThread(), as); work(); });
#else
				worker = std::thread([this] { work(); });
#endif
			}
			{
				std::lock_guard<std::mutex> lk(sm);
				out_done = done;
				out_queue.push_back(si);
			}
			scv.notify_all();
		}
		else if (opt.defer)
			flight.push_back(si);
		else
			complete(sl);

		// Textures not used for a while
		// (and, every ten seconds, those not drawn for a minute, however few there are: only past 2048 were any let
		// go, and a stage's are up to 4 MB each: through an attract or a long sitting the program grew a hundred MB
		// a minute, 1.1 GB in half an hour's soak, 13 Dec)
		// (past 512 of them, those not drawn for four seconds: a scene that changes a texture every field made a new
		// one each time, 3600 in the minute, 900 MB: the soak again)
		if (const u32 old = texs.size() > 512 ? 240 : 3600; texs.size() > 512 || frame - swept > 600)
		{
			swept = frame;
			for (auto it = texs.begin(); it != texs.end();)
			{
				if (frame - it->second.used > old)
				{
					SDL_ReleaseGPUTexture(dev, it->second.t);
					it = texs.erase(it);
				}
				else
					++it;
			}
		}
	}
};

} // namespace

unsigned upscale_shader(unsigned have, const unsigned char **code, size_t *size)
{
	if (have & SDL_GPU_SHADERFORMAT_SPIRV) { *code = upscale_frag_spv; *size = sizeof upscale_frag_spv; return SDL_GPU_SHADERFORMAT_SPIRV; }
	if (have & SDL_GPU_SHADERFORMAT_DXIL) { *code = upscale_frag_dxil; *size = sizeof upscale_frag_dxil; return SDL_GPU_SHADERFORMAT_DXIL; }
	if (have & SDL_GPU_SHADERFORMAT_MSL) { *code = (const unsigned char *)upscale_frag_msl; *size = strlen(upscale_frag_msl); return SDL_GPU_SHADERFORMAT_MSL; }
	return 0;
}

std::unique_ptr<GpuRaster> make_sdlgpu_raster(void *shared_device)
{
	auto r = std::make_unique<SdlGpuRaster>();
	if (!r->init((SDL_GPUDevice *)shared_device))
		return nullptr;
	return r;
}

} // namespace naomi2::rend
