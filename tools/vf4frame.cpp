// Draws one frame saved by vf4shot --dump, for working on the renderer without running the game:
//
//   vf4frame FRAME OUT.ppm [--widescreen] [--threads N]
#include "../src/naomi2/render.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace naomi2;

int main(int argc, char **argv)
{
	if (argc < 3) { fprintf(stderr, "usage: vf4frame FRAME OUT.ppm [--widescreen | --shape S] [--scale S] [--threads N] [--metal | --sdlgpu]\n"); return 2; }
	Renderer rend;
	for (int i = 3; i < argc; i++)
	{
		std::string a = argv[i];
		if (a == "--widescreen") rend.shape = SHAPE_16_9;
		else if (a == "--shape" && i + 1 < argc)   // 4:3 16:10 16:9 21:9 (as the frame was saved: the game's own
		{                                          // aspect patch is in what it drew)
			const std::string n = argv[++i];
			for (int k = 0; k < SHAPE_COUNT; k++) if (n == shape_name(k)) rend.shape = k;
		}
		else if (a == "--scale" && i + 1 < argc) rend.scale = atoi(argv[++i]);
		else if (a == "--metal") rend.gpu = true;
		else if (a == "--sdlgpu") rend.gpu = rend.sdl_gpu = true;
		else if (a == "--no-modvols") rend.modifier_volumes = false;
		else if (a == "--threads" && i + 1 < argc) rend.threads = atoi(argv[++i]);
	}
	int repeat = getenv("VF4FRAME_REPEAT") ? atoi(getenv("VF4FRAME_REPEAT")) : 1;   // for profiling
	// the file holds one or more renders in order (vf4shot --dump); all are drawn, the last shown one is written
	int renders = 0;
	for (int rep = 0; rep < repeat; rep++) {
	renders = 0;
	FILE *f = fopen(argv[1], "rb");
	if (!f) { fprintf(stderr, "vf4frame: cannot read %s\n", argv[1]); return 3; }
	auto fr = std::make_unique<Ta::Frame>();
	std::vector<u8> vram;
	for (;;)
	{
		uint64_t n[3];
		if (fread(n, 8, 3, f) != 3) break;
		bool ok = fread(fr->pvr, 4, 0x2000, f) == 0x2000;
		fr->ta.resize(n[0]);
		fr->elan.resize(n[1]);
		vram.resize(n[2]);
		ok = ok && fread(fr->ta.data(), 1, n[0], f) == n[0] && fread(fr->elan.data(), 1, n[1], f) == n[1]
			&& fread(vram.data(), 1, n[2], f) == n[2];
		if (!ok) { fprintf(stderr, "vf4frame: %s is short\n", argv[1]); return 3; }
		rend.render(*fr, vram.data(), nullptr);
		printf("render %d: %s, FB_W_SOF1 %08x\n", renders++, rend.last_rtt ? "to a texture" : "to the screen", fr->pvr[0x60 / 4]);
	}
	fclose(f);
	}
	if (!renders) return 3;
	FILE *o = fopen(argv[2], "wb");
	if (!o) return 3;
	fprintf(o, "P6\n%d %d\n255\n", rend.width, rend.height);
	for (uint32_t c : rend.image)
	{
		uint8_t rgb[3] = {(uint8_t)c, (uint8_t)(c >> 8), (uint8_t)(c >> 16)};
		fwrite(rgb, 1, 3, o);
	}
	fclose(o);
	const auto &s = rend.stats;
	printf("polys %llu (elan %llu ta %llu), build %.2f ms, raster %.2f ms, gpu %.2f ms\n", (unsigned long long)s.polys,
	       (unsigned long long)s.elan_polys, (unsigned long long)s.ta_polys, s.build_ms, s.raster_ms, s.gpu_ms);
	return 0;
}
