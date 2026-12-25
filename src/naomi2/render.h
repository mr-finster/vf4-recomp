// The CPU renderer: draws one frame from what the game sent the TA and the Elan since TA_LIST_INIT (Ta::Frame),
// with the video core's registers and video RAM as they are at STARTRENDER. Output is an RGBA image the host
// shows; video RAM is not written (as the reference with its default options), so drawing never changes the
// machine state the lockstep checks compare.
#pragma once
#include "ta.h"
#include "shapes.h"
#include "recolour.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>
#include <atomic>

namespace naomi2 {

namespace rend { struct State; }

class Renderer
{
public:
	Renderer();
	~Renderer();

	// The image: width x height pixels, 0xAABBGGRR (R in the low byte)
	int width = 640, height = 480;
	std::vector<uint32_t> image = std::vector<uint32_t>(640 * 480);

	// Options
	int threads = 1;               // threads drawing bands of rows
	int lit_threads = 4;           // threads for the scene's deferred lighting (the host sets it from the machine)
	bool modifier_volumes = true;  // shadows
	int scale = 1;                 // drawing resolution: 2 = 1280 x 960 (or 1708 x 960 in 16:9), etc.
	int aa = 1;                    // antialiasing on the GPU (SDL's GPU API): drawn aa x aa larger and averaged (1: off)
	int shape = 0;                 // shapes.h: wider than 4:3, 480 lines at its width (16:9: 854), the game's 640-wide screen in the middle and its 3D wider
	bool gpu = false;              // draw on the GPU (Metal on macOS, SDL's GPU API, Vulkan, elsewhere), the CPU rasterizer where there's none
	bool sdl_gpu = false;          // (with gpu) SDL's GPU API on macOS too, for checking it
	bool gpu_lighting = true;      // Display > Quality > Lighting: GPU, where the GPU draws (and its drawer can: Scene::lit)
	// (with gpu) the window's SDL_GPUDevice: SDL's GPU API drawn on it, and with target_for each picture put in a
	// texture of the window's (target_for(width, height): an SDL_GPUTexture, or nullptr for `image` as before);
	// last_target: the last picture went there, `image` not touched
	void *gpu_device = nullptr;
	std::function<void *(int, int)> target_for;
	bool last_target = false;
	bool gpu_unavailable = false;  // (set) gpu asked for, but no GPU renderer would start: drawing on the CPU
	bool widescreen_patched = false;
	float patched_aspect = 0;          // (the aspect the frame's 3D was squeezed for, if not the shape's now: Fit's window resized since)   // the game's aspect is the shape's (vf4_patch.h): its 3D is widened to match (16:9: by 4/3)
	bool hide_2d = false;          // Display > HUD off: in a frame with 3D, the 2D the game puts over it isn't drawn
	bool gourd_below_plate = false;   // the first VF4: Shun's drink count moved below a card's name plate it lands on
	// smooth motion's record of a frame drawn whole (each list's vertices, by key) made only while in-betweens are being
	// drawn: three map entries and a copy of every list's vertices each frame, on the drawing thread, for nothing with
	// smooth motion off (an independent performance audit, 18 Dec). The host's to set
	bool keep_motion = true;
	// (smooth motion's in-between pictures drawn, and of them how many blended toward the frame before, not drawn as the
	// frame itself (a cut, or no frame kept to blend from): the host's stat line says them)
	std::atomic<unsigned long long> tweens{0}, tweens_blended{0};
	bool hide_2d_all = false;      // (with it, vf4shot's: a frame's 2D over its 3D left out even where it covers most of it)
	// Left out of the 3D: what stands within r across the floor of (x, z) in view space (the customize preview's
	// opponent, where its own camera puts them)
	struct { bool on = false; float x = 0, z = 0, r = 0, x1 = 0, z1 = 0; bool alone = false; } hide_near;   // (SceneBuilder::Hide: x1, z1 the fighter kept; alone: on a plain backdrop, no stage)
	float backdrop[3] = {14 / 255.f, 20 / 255.f, 44 / 255.f};   // (alone's: RGB)
	float backdrop_light[3] = {30 / 255.f, 45 / 255.f, 88 / 255.f}, backdrop_at = 0;   // (and a soft light on it behind the fighter, added: at most this; how far across the picture's half-width)
	// Smooth motion: 1 draws the frame (and keeps its 3D for the next in-between); below 1, an in-between picture:
	// the 3D `blend` of the way from the last frame drawn whole to this one (each model, the fighters vertex by vertex,
	// the camera), the 2D as this frame has it. Draw a frame's in-betweens first, then the frame at 1.
	float blend = 1;
	bool again = false;   // (this one's the frame drawn last, once more, the free camera moved: nothing's aged by it)
	// The free camera (a paused picture flown around): on, view space moved by `m` (column-major 4x4, rigid) before
	// it's projected; the game's 2D over its 3D left out meanwhile
	struct { bool on = false; float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; } free_view;

	// Textures recoloured a pixel at a time as they're decoded (recolour.h: the player's own hair and eye colours)
	TexRecolours recolours;
	// tap: each texture the frames draw kept (the last of each texture word's), for finding which a look changes;
	// tapped() a copy, untap() forgets them
	bool tap = false;
	std::unordered_map<uint64_t, TappedTex> tapped();
	void untap();
	// Draws the frame. vram: 16 MB video RAM; eram: 32 MB Elan RAM.
	void render(const Ta::Frame &frame, const uint8_t *vram, const uint8_t *eram);
	// (set before a render, for that one alone: vram is a copy that knows its pages, rend::TexCache::set_pages; the
	// marks' 4096 words must outlive the call)
	const uint32_t *vram_page_gen = nullptr;
	uint32_t vram_epoch = 0;
	uint64_t vram_source = 0;
	// The GPU renderer started now, before the first frame (gpu and its options set as they will be)
	void prepare();
	// What drawing frames leaves for the next (the Elan's lasting state, smooth motion's last frame) forgotten, as
	// before any frame was drawn; what's made for the GPU (targets, pipelines) and the textures are kept
	void forget();
	// Smooth motion, a frame none of whose pictures is the frame itself (each drawn between it and the one before, or
	// none drawn at all): taken as drawn whole, so the next frame's in-betweens start from it, nothing drawn
	void advance(const Ta::Frame &frame, const uint8_t *eram);
	// (set) widescreen: the last picture's sides carried a detailed picture's edge out (its texels varying down the
	// edge: a photo, not a bar or a fade), which shows smeared; the host draws its sides blurred instead (vf4play)
	bool smear_sides = false;
	bool last_rtt = false;   // the last render went to a texture (FB_W_SOF1 bit 24): nothing to show, image unchanged
	// On the GPU: a picture not waited for (render returns with `image` still being drawn: the caller keeps its
	// buffer, and finish_one() copies the oldest in; in_flight() how many). The next picture is made meanwhile.
	bool defer = false;
	void finish_one();
	int in_flight() const;
	// Or not waited for at all: with `async` and `done` set, a picture on the GPU is copied into `image` (the
	// caller keeps its buffer) by the GPU's own thread when it's drawn, then done(tag) is called there
	// (last_async: the last picture went that way; otherwise it's ready as render returns). drain(): all done.
	bool async = false;
	std::function<void(uint64_t)> done;
	uint64_t tag = 0;
	bool last_async = false;
	void drain();
	// (the calling thread's drawing helpers ended: called by a thread that has drawn, as the last thing before it ends)
	static void thread_end();
	// The GPU renderer let go (drained first), before SDL is shut down: its device is SDL's (the next frame on the
	// GPU starts it again)
	void release_gpu();

	// What the last frame held and cost
	struct Stats
	{
		uint64_t polys = 0, tris_op = 0, tris_pt = 0, tris_tr = 0, verts = 0, mv_tris = 0, elan_polys = 0, ta_polys = 0;
		uint64_t textures_decoded = 0, rtt = 0;
		double build_ms = 0, raster_ms = 0, gpu_ms = 0, light_ms = 0;
	} stats;

private:
	std::unique_ptr<rend::State> st;
	void render_to_texture(const Ta::Frame &frame, const uint8_t *vram, const uint8_t *tv);
	void finish_rtt();
};

} // namespace naomi2
