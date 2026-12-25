// The GPU rasterizers: draw a Scene on the GPU the way pvr_raster.cpp draws it on the CPU (same passes, depth rule,
// shading, fog, blending and shadow volumes), into the same RGBA image. Metal on macOS (metal_raster.mm); SDL3's GPU
// API elsewhere (sdlgpu_raster.cpp: Vulkan, Direct3D 12). The CPU rasterizer stays the reference they're checked against
// (tools/vf4shot --metal or --sdlgpu against the CPU).
#pragma once
#include "render_scene.h"

#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>

namespace naomi2::rend {

// The GPU's device lost under the game (Windows reset its driver: a submit answered VK_ERROR_DEVICE_LOST, Direct3D's
// device removed or hung). Nothing more is drawn on it from then: a tester's game went on, and crashed inside the
// driver, 13 Dec. The player's program says so and closes (vf4play). (sdlgpu_raster.cpp's)
bool gpu_lost();
void gpu_lost_note(const char *error);   // (an SDL GPU error: taken as the device's loss if it says so)

// (tests: VF4_TEST_LATE_DONE_MS=N: each done(tag) called N ms after its slot's free, the moment above made wide;
// VF4_TEST_NO_DONE_WAIT=1: drain() doesn't wait for it, as before: the canary)
inline const int LATE_DONE_MS = getenv("VF4_TEST_LATE_DONE_MS") ? atoi(getenv("VF4_TEST_LATE_DONE_MS")) : 0;
inline const bool DONE_NOT_WAITED = getenv("VF4_TEST_NO_DONE_WAIT") != nullptr;

class GpuRaster
{
public:
	virtual ~GpuRaster() = default;
	// As raster() (pvr_raster.cpp); `image` is filled with opt.border where nothing is drawn
	virtual void raster(const Scene &sc, const u32 *pvr, const u8 *vram, TexCache &tex, u32 *image, int width,
	                    int height, const RasterOptions &opt) = 0;
	double gpu_ms = 0;   // the last frame's GPU time
	// The last raster's picture is on its way (or drawn). False: it couldn't be (no memory for the target, a submit refused):
	// nothing in `image`, no done(tag) to come: the caller draws it another way
	bool drew = true;
	// Pictures drawn with opt.defer: the oldest waited for and copied out (none in flight: nothing); how many are
	// in flight. (A picture can be in flight while the next is built, so the CPU and the GPU work together.)
	virtual void finish_one() = 0;
	virtual int in_flight() const = 0;
	// (every picture in flight drawn already: finish_one wouldn't wait. Unknown: true, waited for as before)
	virtual bool flight_done() { return true; }
	// Pictures drawn with opt.async: copied out by the GPU's own thread as each is drawn, then done(tag) called
	// there (tag: as set before the raster). drain(): every picture drawn and copied out, and every done(tag) back: what
	// it fills may go after. (Till rc6 the last done could still be on its way: a slot is free before it's called. One of
	// Customize's boards ended in between had its list written to after it was gone: "std::bad_array_new_length" as
	// Customize closed, seen on arm64 Linux, 16 Dec; Windows and Linux draw through the same code)
	std::function<void(uint64_t)> done;
	uint64_t tag = 0;
	virtual void drain() = 0;
	virtual bool can_async() const { return true; }
	virtual bool lights() const { return false; }   // (its vertex shader does the Elan's lighting: Scene::lit)   // (false: every picture drawn and copied out in raster())
	// (SDL's GPU API on the window's own device) opt.target: the picture put in that texture on the GPU, never copied out
	virtual bool can_target() const { return false; }
};

// nullptr where there is no Metal device (or the shaders fail to build)
std::unique_ptr<GpuRaster> make_metal_raster();
// nullptr where SDL has no GPU device (no Vulkan driver, say)
// shared_device: an SDL_GPUDevice of the caller's (the window's renderer's) to draw on, kept when this goes; else its own
std::unique_ptr<GpuRaster> make_sdlgpu_raster(void *shared_device = nullptr);
// Display > Quality > Upscaling, Sharp: shaders/upscale.frag in the form `have` (SDL_GPUShaderFormat bits) can take:
// SPIR-V, then DXIL, then MSL. Its format bit, or 0 when none fits
unsigned upscale_shader(unsigned have, const unsigned char **code, size_t *size);

} // namespace naomi2::rend
