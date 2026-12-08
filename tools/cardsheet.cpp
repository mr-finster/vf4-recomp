// cardsheet: the card panels' graphics (src/host/card_art.h) on one sheet, to check every glyph: each of the 31 ranks
// on its Round 1 band, 1P at the left and 2P at the right, with a record that uses every digit; then at 4x every
// digit and % and two records over a red line at their common bottom. No window; the game
// image is the decrypted one vf4shot writes with VF4_ROMDUMP (nothing from it is kept).
//   cardsheet GAME.img OUT.png [CLOSEUP.png]   (the 4x strip on its own too)
#include "../src/host/card_art.h"

#include <cstdio>
#include <vector>

int main(int argc, char **argv)
{
	if (argc < 3) { fprintf(stderr, "usage: cardsheet GAME.img OUT.png\n"); return 2; }
	FILE *f = fopen(argv[1], "rb");
	if (!f) { fprintf(stderr, "cardsheet: can't read %s\n", argv[1]); return 1; }
	std::vector<uint8_t> rom;
	uint8_t buf[1 << 16];
	for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) rom.insert(rom.end(), buf, buf + n);
	fclose(f);
	constexpr int RANKS = 31, TILE = 76, TOP = 368, CLOSE = 4, STRIP = 3 * 20 * CLOSE;   // (each rank: the game's rows 368-443; then a strip at 4x)
	SDL_Surface *su = SDL_CreateSurface(640, TILE * RANKS + STRIP, SDL_PIXELFORMAT_RGBA32);
	SDL_Renderer *ren = su ? SDL_CreateSoftwareRenderer(su) : nullptr;
	if (!ren) { fprintf(stderr, "cardsheet: %s\n", SDL_GetError()); return 1; }
	card_art::Art art;
	if (!art.load(ren, rom)) { fprintf(stderr, "cardsheet: the card graphics aren't in %s\n", argv[1]); return 1; }
	SDL_SetRenderDrawColor(ren, 60, 66, 60, 255);
	SDL_RenderClear(ren);
	for (int r = 0; r < RANKS; r++)
	{
		const SDL_Rect clip{0, r * TILE, 640, TILE};
		SDL_SetRenderClipRect(ren, &clip);
		SDL_SetRenderDrawColor(ren, r % 2 ? 70 : 52, r % 2 ? 76 : 58, 64, 255);
		const SDL_FRect bg{0, float(r * TILE), 640, TILE};
		SDL_RenderFillRect(ren, &bg);
		card_art::Panel p[2];
		for (int i = 0; i < 2; i++)
		{
			p[i].on = true;
			p[i].rank = r;
			p[i].wins = i ? 6789 : 12345, p[i].losses = i ? 4321 : 6789 - r;   // (every digit, and rates that change)
		}
		const SDL_FRect game{0, float(r * TILE - TOP), 640, 480};
		art.draw(ren, 2, true, p, game, true, true);
	}
	// the close-up: every digit and %, then two records, at 4x, a red line at the common bottom
	SDL_SetRenderClipRect(ren, nullptr);
	const char *lines[3] = {"0123456789%", "M19120 12345W 6775L R65%", "M10 4W 6L R40%"};
	for (int i = 0; i < 3; i++)
	{
		const float y0 = float(TILE * RANKS + i * 20 * CLOSE);
		SDL_SetRenderDrawColor(ren, 40, 40, 48, 255);
		const SDL_FRect bg{0, y0, 640, 20 * CLOSE};
		SDL_RenderFillRect(ren, &bg);
		SDL_SetRenderDrawColor(ren, 255, 60, 60, 255);
		SDL_RenderLine(ren, 0, y0 + (3 + 14) * CLOSE, 640, y0 + (3 + 14) * CLOSE);
		const SDL_FRect g{0, y0, 640.0f * CLOSE, 480.0f * CLOSE};
		art.record_text(ren, lines[i], 4, 3, 15, CLOSE, g);
	}
	SDL_RenderPresent(ren);
	bool ok = SDL_SavePNG(su, argv[2]);
	if (ok && argc > 3)
		if (SDL_Surface *strip = SDL_CreateSurface(640, STRIP, SDL_PIXELFORMAT_RGBA32))
		{
			const SDL_Rect from{0, TILE * RANKS, 640, STRIP};
			ok = SDL_BlitSurface(su, &from, strip, nullptr) && SDL_SavePNG(strip, argv[3]);
			SDL_DestroySurface(strip);
		}
	if (!ok) fprintf(stderr, "cardsheet: %s\n", SDL_GetError());
	SDL_DestroyRenderer(ren);
	SDL_DestroySurface(su);
	return ok ? 0 : 1;
}
