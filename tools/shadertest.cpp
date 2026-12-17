// The fragment shaders the game hands SDL's GPU renderer (the CRT colours', the sharp upscaling's), their DXIL's inputs
// against what the renderer's own vertex shader gives: TEXCOORD0 (the colour) in register 0, TEXCOORD1 (the texture's
// coordinate) in 1. Direct3D 12 matches the two by name: one of another makes no pipeline and what it draws isn't there,
// the game's picture black under the menu (GitHub issue 25, 17 Dec). Nothing else here sees it: Vulkan and Metal go by
// place, and Wine on a Mac has no Direct3D 12 for SDL.
#include "../src/host/crt_colours.h"
#include "../src/naomi2/sdlgpu_shaders.inc"
#include <cstring>
#include <string>

static std::string inputs(const unsigned char *b, size_t n)
{
	auto u = [&](size_t at) { uint32_t v = 0; if (at + 4 <= n) memcpy(&v, b + at, 4); return v; };
	if (n < 32 || memcmp(b, "DXBC", 4)) return "not a DXIL container";
	std::string out;
	for (uint32_t i = 0; i < u(28); i++)
	{
		const size_t part = u(32 + 4 * i), d = part + 8;
		if (part + 8 > n || memcmp(b + part, "ISG1", 4)) continue;
		for (uint32_t k = 0; k < u(d); k++)
		{
			const size_t e = d + 8 + 32 * k;
			out += (out.empty() ? "" : " ") + std::string(reinterpret_cast<const char *>(b + d + u(e + 4))) + std::to_string(u(e + 8)) + "@" + std::to_string(u(e + 20));
		}
	}
	return out;
}

int main()
{
	const std::string want = "TEXCOORD0@0 TEXCOORD1@1";
	int bad = 0;
	auto check = [&](const char *name, const std::string &got) {
		if (got == want) return;
		printf("FAIL: %s's Direct3D 12 inputs are %s, SDL's renderer gives %s\n", name, got.c_str(), want.c_str());
		bad++;
	};
	check("the CRT colours' shader", inputs(crt::crt_colour_dxil, sizeof crt::crt_colour_dxil));
	check("the sharp upscaling's shader", inputs(upscale_frag_dxil, sizeof upscale_frag_dxil));
	printf("shadertest: 2 shaders, %d failed\n", bad);
	return bad ? 1 : 0;
}
