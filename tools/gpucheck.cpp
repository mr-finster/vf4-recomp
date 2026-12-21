// gpucheck: a graphics driver's first questions, with no game: what SDL's GPU API runs on here (SDL_GPU_DRIVER names
// one: direct3d12, vulkan, metal), whether the 3D drawn on it is the 3D drawn on the CPU, and whether the picture goes
// through Display > Upscaling's Sharp shader on SDL's renderer. For a Windows machine with no graphics card, where
// Direct3D 12 is Microsoft's own software driver (WARP, "Microsoft Basic Render Driver"): Direct3D 12's rules are the
// runtime's, the same there as on a card (the rule GitHub issue 25 broke: a pipeline's two shaders matched by name).
// crttest asks the same of the CRT colours' shader. Exit 0: all as on the CPU.
//   SDL_GPU_DRIVER=direct3d12 gpucheck [OUT.bmp]     (OUT.bmp: the upscaled picture as read back, to look at)
#include "../src/naomi2/metal_raster.h"
#include "../src/naomi2/render.h"
#include "../src/naomi2/render_scene.h"
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace naomi2::rend;

// A made-up scene (vf4play's own first look, draws_3d, and a second quad of another colour over its right half), on the
// device and on the CPU: the pixels drawn, and those the two don't agree on
static bool scene_3d(SDL_GPUDevice *gd)
{
	auto gpu = make_sdlgpu_raster(gd);
	if (!gpu) { printf("3D: BAD  no raster on this device (%s)\n", SDL_GetError()); return false; }
	Scene sc;
	Poly py;
	py.isp = 7u << 29;   // (depth: always)
	py.tsp = 1u << 29;   // (blend: one, zero)
	py.list = L_OPAQUE;
	py.gouraud = false;
	sc.polys.push_back(py);
	const float q[8][2] = {{0, 0}, {640, 0}, {640, 480}, {0, 480}, {320, 0}, {640, 0}, {640, 480}, {320, 480}};
	for (int n = 0; n < 8; n++)
	{
		Vert v{};
		v.x = q[n][0], v.y = q[n][1], v.z = 1;
		for (int i = 0; i < 4; i++) v.col[i] = 1;
		if (n >= 4) v.col[1] = 0.5f, v.col[2] = 0.25f;   // (whichever of the four is alpha stays 1)
		sc.verts.push_back(v);
	}
	sc.tris[L_OPAQUE].push_back({{0, 1, 2}, 0, 1});
	sc.tris[L_OPAQUE].push_back({{0, 2, 3}, 0, 1});
	sc.tris[L_OPAQUE].push_back({{4, 5, 6}, 0, 1});
	sc.tris[L_OPAQUE].push_back({{4, 6, 7}, 0, 1});
	std::vector<uint32_t> pvr(0x2000, 0);
	std::vector<uint8_t> vram(8 << 20, 0);
	const int W = 640, H = 480;
	std::vector<uint32_t> gp(size_t(W) * H, 0), cp(size_t(W) * H, 0);
	RasterOptions opt;
	TexCache tex_g, tex_c;
	gpu->raster(sc, pvr.data(), vram.data(), tex_g, gp.data(), W, H, opt);
	gpu->drain();
	raster(sc, pvr.data(), vram.data(), tex_c, cp.data(), W, H, opt);
	long long cpu_drawn = 0, gpu_drawn = 0, unlike = 0;
	for (size_t i = 0; i < cp.size(); i++)
	{
		cpu_drawn += (cp[i] & 0xFFFFFF) != 0, gpu_drawn += (gp[i] & 0xFFFFFF) != 0;
		for (int s = 0; s < 24; s += 8)
			if (std::abs(int(cp[i] >> s & 255) - int(gp[i] >> s & 255)) > 2) { unlike++; break; }
	}
	const long long px = (long long)cp.size();
	const bool ok = cpu_drawn > px * 99 / 100 && gpu_drawn > px * 99 / 100 && unlike < px / 100;
	printf("3D: %s %lld of %lld pixels drawn on the CPU, %lld on the GPU, %lld unlike (left %06X / %06X, right %06X / %06X)\n", ok ? "ok  " : "BAD ",
	       cpu_drawn, px, gpu_drawn, unlike, cp[size_t(240) * W + 160] & 0xFFFFFF, gp[size_t(240) * W + 160] & 0xFFFFFF,
	       cp[size_t(240) * W + 480] & 0xFFFFFF, gp[size_t(240) * W + 480] & 0xFFFFFF);
	return ok;
}

// A picture of four flat colours through the Sharp upscaler (vf4play's Upscaler, as it makes it) to four times its
// size: each quarter's middle is its colour still (a flat field through a filter is itself), and nothing is black
static bool upscale(SDL_Renderer *ren, SDL_GPUDevice *gd, const char *out)
{
	SDL_GPUShaderCreateInfo ci{};
	size_t n = 0;
	ci.format = upscale_shader(SDL_GetGPUShaderFormats(gd), &ci.code, &n);
	ci.code_size = n;
	SDL_GPUShader *shader = nullptr;
	if (ci.format)
	{
		ci.entrypoint = ci.format == SDL_GPU_SHADERFORMAT_MSL ? "main0" : "main";
		ci.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
		ci.num_samplers = 1;
		ci.num_uniform_buffers = 1;
		shader = SDL_CreateGPUShader(gd, &ci);
	}
	SDL_GPURenderStateCreateInfo si{};
	si.fragment_shader = shader;
	SDL_GPURenderState *state = shader ? SDL_CreateGPURenderState(ren, &si) : nullptr;
	if (!state) { printf("upscaling: BAD  no render state (%s)\n", SDL_GetError()); return false; }
	const int w = 64, h = 48, S = 4;
	const uint8_t cols[4][3] = {{200, 40, 40}, {40, 200, 40}, {40, 40, 200}, {220, 220, 220}};
	std::vector<uint8_t> px(size_t(w) * h * 4);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
		{
			const uint8_t *c = cols[(y >= h / 2) * 2 + (x >= w / 2)];
			uint8_t *p = &px[(size_t(y) * w + x) * 4];
			p[0] = c[0], p[1] = c[1], p[2] = c[2], p[3] = 255;
		}
	SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
	if (!t) { printf("upscaling: BAD  no texture (%s)\n", SDL_GetError()); return false; }
	SDL_UpdateTexture(t, nullptr, px.data(), w * 4);
	SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);
	SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
	SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
	SDL_RenderClear(ren);
	const SDL_FRect dst{0, 0, float(w * S), float(h * S)};
	const float u[8] = {(float)w, (float)h, 1.f / w, 1.f / h, 0.5f, 1.f, 0, 0};
	SDL_SetGPURenderStateFragmentUniforms(state, 0, u, sizeof u);
	SDL_SetGPURenderState(ren, state);
	SDL_RenderTexture(ren, t, nullptr, &dst);
	SDL_SetGPURenderState(ren, nullptr);
	const SDL_Rect area{0, 0, w * S, h * S};
	SDL_Surface *s = SDL_RenderReadPixels(ren, &area);
	SDL_Surface *r = s ? SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32) : nullptr;
	if (!r) { printf("upscaling: BAD  no read back (%s)\n", SDL_GetError()); return false; }
	if (out) SDL_SaveBMP(r, out);
	int worst = 0;
	uint8_t got_at[4][3] = {};
	for (int k = 0; k < 4; k++)
	{
		const int x = (k % 2) * (w * S / 2) + w * S / 4, y = (k / 2) * (h * S / 2) + h * S / 4;
		const uint8_t *got = (const uint8_t *)r->pixels + size_t(y) * r->pitch + x * 4;
		for (int c = 0; c < 3; c++) got_at[k][c] = got[c], worst = std::max(worst, std::abs(int(got[c]) - int(cols[k][c])));
	}
	const bool ok = worst <= 3;
	printf("upscaling: %s each quarter's middle within %d of its colour (top left %d,%d,%d for %d,%d,%d; bottom right %d,%d,%d for %d,%d,%d)\n",
	       ok ? "ok  " : "BAD ", worst, got_at[0][0], got_at[0][1], got_at[0][2], cols[0][0], cols[0][1], cols[0][2],
	       got_at[3][0], got_at[3][1], got_at[3][2], cols[3][0], cols[3][1], cols[3][2]);
	SDL_DestroySurface(r);
	SDL_DestroySurface(s);
	SDL_RenderPresent(ren);
	SDL_DestroyTexture(t);
	SDL_DestroyGPURenderState(state);
	SDL_ReleaseGPUShader(gd, shader);
	return ok;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	if (!SDL_Init(SDL_INIT_VIDEO)) { printf("SDL_Init: %s\n", SDL_GetError()); return 2; }
	SDL_Window *win = SDL_CreateWindow("gpucheck", 512, 384, SDL_WINDOW_HIDDEN);
	if (!win) { printf("no window: %s\n", SDL_GetError()); return 2; }
	// (the device and the renderer on it as vf4play makes them)
	SDL_GPUShaderFormat fmts = SDL_GPU_SHADERFORMAT_MSL | SDL_GPU_SHADERFORMAT_SPIRV;
#ifdef _WIN32
	fmts |= SDL_GPU_SHADERFORMAT_DXIL;
#endif
	SDL_GPUDevice *gd = SDL_CreateGPUDevice(fmts, getenv("GPUCHECK_DEBUG") != nullptr, nullptr);
	if (!gd) { printf("no GPU device: %s\n", SDL_GetError()); return 2; }
	const SDL_PropertiesID gp = SDL_GetGPUDeviceProperties(gd);
	const char *gname = gp ? SDL_GetStringProperty(gp, SDL_PROP_GPU_DEVICE_NAME_STRING, nullptr) : nullptr;
	const char *gver = gp ? SDL_GetStringProperty(gp, SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING, nullptr) : nullptr;
	printf("the GPU's driver: %s, on %s, driver %s\n", SDL_GetGPUDeviceDriver(gd), gname ? gname : "?", gver ? gver : "?");
	SDL_PropertiesID p = SDL_CreateProperties();
	SDL_SetPointerProperty(p, SDL_PROP_RENDERER_CREATE_WINDOW_POINTER, win);
	SDL_SetStringProperty(p, SDL_PROP_RENDERER_CREATE_NAME_STRING, "gpu");
	SDL_SetPointerProperty(p, SDL_PROP_RENDERER_CREATE_GPU_DEVICE_POINTER, gd);
	SDL_Renderer *ren = SDL_CreateRendererWithProperties(p);
	SDL_DestroyProperties(p);
	if (!ren) { printf("no renderer on the device: %s\n", SDL_GetError()); return 2; }
	int bad = 0;
	bad += !scene_3d(gd);
	bad += !upscale(ren, gd, argc > 1 ? argv[1] : nullptr);
	SDL_DestroyRenderer(ren);
	SDL_DestroyGPUDevice(gd);
	SDL_DestroyWindow(win);
	SDL_Quit();
	printf("%s\n", bad ? "FAILED" : "all ok");
	return bad ? 1 : 0;
}
