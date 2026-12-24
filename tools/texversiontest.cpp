// A decoded texture's version is its own (render_scene.h's Texture::version): the graphics card's copy is found by it
// alone, and the game's drawing, Customize's preview and the swatches' board decode at once, each on its own thread. Two
// the same within one cache, and one texture is drawn with another's picture (Pai's arms in the shoulder trim's: issue 31).
//   texversiontest [SECONDS] [THREADS]
#include "../src/naomi2/render_scene.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <unordered_set>
#include <vector>

using namespace naomi2;

int main(int argc, char **argv)
{
	const double secs = argc > 1 ? atof(argv[1]) : 3;
	const int n = argc > 2 ? atoi(argv[2]) : 3;
	std::vector<unsigned long long> same(n), made(n);
	std::vector<std::thread> th;
	const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(secs);
	for (int k = 0; k < n; k++)
		th.emplace_back([&, k] {
			rend::TexCache c;
			std::vector<rend::u8> vram(16 << 20);
			std::vector<rend::u32> pvr(0x2000 / 4);
			std::unordered_set<rend::u64> had;
			for (rend::u32 i = 1; std::chrono::steady_clock::now() < end; i++)
			{
				c.new_frame();
				for (rend::u32 t = 0; t < 64; t++)   // (64 textures of 8 x 8, 16-bit, each frame new bytes)
				{
					memcpy(&vram[t * 128], &i, 4);
					const rend::Texture *x = c.get(1u << 27 | t * 128 >> 3, 0, vram.data(), pvr.data());
					made[k]++;
					if (!had.insert(x->version).second) same[k]++;
				}
			}
		});
	for (auto &t : th) t.join();
	unsigned long long s = 0, m = 0;
	for (int k = 0; k < n; k++) s += same[k], m += made[k];
	printf("texversiontest: %llu textures on %d threads, %llu with a version their cache had already: %s\n", m, n, s, s ? "FAILED" : "passed");
	return s ? 1 : 0;
}
