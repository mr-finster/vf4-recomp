// Game > Customise's preview (src/host/vf4_preview.h), without the player: shows what it draws.
//   vf4preview GAME.zip OUTDIR FIGHTER:COSTUME[:I1,I2,I3,I4,C1,C2,C3,C4,HAIR,EYES][:vf1][:rgb=RRGGBB,...][:hair=RRGGBB][:eye=RRGGBB][@STAGE] [...]
// For each request in turn: how long it took to show, and pictures 0.5 s apart over 4 s (OUTDIR/rN_K.ppm; VF4PREVIEW_SHOTS=N
// for N of them, VF4PREVIEW_EVERY_MS=T apart, VF4PREVIEW_FIRST=1 only the first, OUTDIR/rN.ppm (with VF4PREVIEW_THUMBS=1
// the first request bare and the rest cropped to where they differ from it: item thumbnails); VF4PREVIEW_CAMERA=yaw,distance,height the camera; VF4PREVIEW_STAGE=N, or @N on a request, stage N (vf4_stages' numbers); VF4PREVIEW_SCALE=K and VF4PREVIEW_SHAPE=16:9 the picture's size; VF4PREVIEW_LIST=1 each fighter's items; VF4PREVIEW_BOOK=swatches.txt the parts' colours as made (own colours on textured parts); VF4PREVIEW_SWATCHES=1 the color swatches made
// for each FIGHTER:COSTUME instead, into OUTDIR/swatches.txt, src/host/swatches.h; VF4PREVIEW_COLOURS=20 Final Tuned's)
#include "../src/host/vf4_preview.h"
#include "../src/host/swatches.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

int main(int argc, char **argv)
{
	if (argc < 4)
	{
		fprintf(stderr, "usage: vf4preview GAME.zip OUTDIR FIGHTER:COSTUME[:I1,I2,I3,I4,C1,C2,C3,C4,HAIR,EYES] ...\n");
		return 2;
	}
	using clk = std::chrono::steady_clock;
	const std::string out = argv[2];
	if (getenv("VF4PREVIEW_SWATCHES"))   // (the swatches made for each FIGHTER:COSTUME, into OUTDIR/swatches.txt, and timed)
	{
		if (system(("mkdir -p '" + out + "'").c_str()) != 0) return 3;
		swatches::Book book(argv[1], out + "/swatches.txt", getenv("VF4PREVIEW_COLOURS") ? atoi(getenv("VF4PREVIEW_COLOURS")) : 16);
		for (int a = 3; a < argc; a++)
		{
			int f = 0, c = 0;
			if (sscanf(argv[a], "%d:%d", &f, &c) < 2) return 2;
			const auto t = clk::now();
			swatches::Set s;
			while (!book.get(f, c, s) || s.partial) std::this_thread::sleep_for(std::chrono::milliseconds(50));
			printf("%d:%d made in %.1f s; color 1:", f, c, std::chrono::duration<double>(clk::now() - t).count());
			for (int32_t v : s.colour[0]) printf(" %06X", unsigned(v) & 0xFFFFFF);
			printf("\n");
			fflush(stdout);
		}
		return 0;
	}
	if (system(("mkdir -p '" + out + "'").c_str()) != 0) return 3;
	// (VF4PREVIEW_BOOK=swatches.txt: the parts' colours as made, for own colours on textured parts; VF4PREVIEW_COLOURS
	// as the file was made with)
	std::unique_ptr<swatches::Book> book;
	if (const char *b = getenv("VF4PREVIEW_BOOK"))
		book = std::make_unique<swatches::Book>(argv[1], b, getenv("VF4PREVIEW_COLOURS") ? atoi(getenv("VF4PREVIEW_COLOURS")) : 16);
	vf4preview::Preview pv;
	if (getenv("VF4PREVIEW_CPU")) pv.gpu = false;   // (the CPU rasterizer, not Metal)
	if (const char *s = getenv("VF4PREVIEW_PICTURES")) pv.pictures(atoi(s));   // (smooth motion: pictures a field, as the player's)
	if (const char *s = getenv("VF4PREVIEW_SCALE")) pv.scale = std::clamp(atoi(s), 1, 12);   // (drawing resolution: 9 is 4320 lines)
	if (const char *s = getenv("VF4PREVIEW_SHAPE"))   // (4:3 16:10 16:9 21:9: wider with the game's widescreen patch)
		for (int k = 0; k < naomi2::SHAPE_COUNT; k++) if (std::string(s) == naomi2::shape_name(k)) pv.shape = k;
	std::string err;
	auto t0 = clk::now();
	if (!pv.open(argv[1], err)) { fprintf(stderr, "vf4preview: %s\n", err.c_str()); return 3; }
	if (const char *c = getenv("VF4PREVIEW_CAMERA"))   // yaw,distance,height
	{
		float y = 0, dd = 2.8f, h = 0;
		sscanf(c, "%f,%f,%f", &y, &dd, &h);
		pv.camera(y, dd, h);
	}
	if (const char *x = getenv("VF4PREVIEW_ACROSS")) pv.across(float(atof(x)));   // (the fighter off the middle, as Customize has them: -1 to 1 of the half-width)
	if (getenv("VF4PREVIEW_ALONE")) pv.alone(true);   // (no stage behind the fighter)
	if (const char *s = getenv("VF4PREVIEW_STAGE")) pv.stage(atoi(s));   // (a stage's number, vf4_stages')
	for (int a = 3; a < argc; a++)
	{
		int f = 0, c = 0, v[10] = {};
		const int n = sscanf(argv[a], "%d:%d:%d,%d,%d,%d,%d,%d,%d,%d,%d,%d", &f, &c, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9]);
		if (n < 2) { fprintf(stderr, "vf4preview: %s?\n", argv[a]); return 2; }
		naomi2::Vf4Look look;
		for (int k = 0; k < 4; k++) look.item[k] = uint8_t(v[k]), look.colour[k] = uint8_t(v[4 + k]);
		look.hair = uint8_t(v[8]);
		look.eye = uint8_t(v[9]);
		look.vf1 = strstr(argv[a], ":vf1") != nullptr;   // (Final Tuned's VF1 model: ":vf1" at the end)
		if (const char *rg = strstr(argv[a], ":rgb="))   // (own colours, a part each: ":rgb=RRGGBB,-,FF0000,-")
			for (int k = 0, i = 5; k < 4 && rg[i]; k++)
			{
				if (rg[i] != '-') look.rgb[k] = 0x01000000u | uint32_t(strtoul(rg + i, nullptr, 16) & 0xFFFFFF);
				while (rg[i] && rg[i] != ',') i++;
				if (rg[i] == ',') i++;
			}
		if (const char *e = strstr(argv[a], ":eye="))   // (an eye colour of the player's own: ":eye=RRGGBB", Final Tuned's)
			look.eye_rgb = 0x01000000u | uint32_t(strtoul(e + 5, nullptr, 16) & 0xFFFFFF), look.eye = 1;
		if (const char *e = strstr(argv[a], ":hair="))   // (and a hair colour: ":hair=RRGGBB")
			look.hair_rgb = 0x01000000u | uint32_t(strtoul(e + 6, nullptr, 16) & 0xFFFFFF), look.hair = 1;
		// (own colours: the swatches first, as Customize has them by then; own hair or eyes, the masks its items need too)
		if (book && (look.rgb[0] || look.rgb[1] || look.rgb[2] || look.rgb[3] || look.hair_rgb || look.eye_rgb))
		{
			const auto tm = clk::now();
			swatches::Set warm;
			while (!book->get(f, c, warm) || ((look.hair_rgb || look.eye_rgb) && !book->want_under(f, c, look)))
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
			printf("request %d: its items' masks in %.1f s\n", a - 3, std::chrono::duration<double>(clk::now() - tm).count());
		}
		auto t1 = clk::now();
		if (const char *at = strchr(argv[a], '@')) pv.stage(atoi(at + 1));   // ("@N" at the end: on stage N, vf4_stages')
		// (VF4PREVIEW_CUT=MS: a look with colours asked for as Customize's quick switching does: the fighter plain, and MS later, that
		// one perhaps not there yet, the look: tools/mac/customize-switch.sh)
		if (const char *cut = getenv("VF4PREVIEW_CUT"); cut && look.colour[0] + look.colour[1] + look.colour[2] + look.colour[3])
			pv.want(f, c, naomi2::Vf4Look{}), std::this_thread::sleep_for(std::chrono::milliseconds(atoi(cut)));
		const uint64_t gen = pv.want(f, c, look);
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		while (pv.state() != vf4preview::Preview::State::showing && pv.state() != vf4preview::Preview::State::failed)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		printf("request %d (%s): %s after %.2f s (%.2f s since the start)\n", a - 3, argv[a],
		       pv.state() == vf4preview::Preview::State::showing ? "showing" : "failed",
		       std::chrono::duration<double>(clk::now() - t1).count(), std::chrono::duration<double>(clk::now() - t0).count());
		fflush(stdout);
		if (pv.state() == vf4preview::Preview::State::failed) continue;
		if (getenv("VF4PREVIEW_NOT_ON") && a == 3)   // (each fighter's items a costume has no model for: Preview::items_not_on)
			for (int f = 0; f < 16; f++)
			{
				size_t all = 0;
				for (int k = 0; k < 4; k++) all += pv.items(f, k).size();
				for (int c = 0; c < 2; c++)
				{
					const std::vector<uint8_t> no = pv.items_not_on(f, c);
					printf("fighter %d costume %c: %zu of %zu items not on it:", f, 'A' + c, no.size(), all);
					for (size_t i = 0; i < no.size() && i < 14; i++) printf(" %d", no[i]);
					printf("%s\n", no.size() > 14 ? " ..." : "");
				}
			}
		if (getenv("VF4PREVIEW_TAPS"))   // (the textures this look draws, and which the request before didn't: their content hashes)
		{
			static std::unordered_map<uint64_t, naomi2::TappedTex> before;
			pv.tap(true);
			pv.untap();
			std::this_thread::sleep_for(std::chrono::milliseconds(400));
			std::unordered_map<uint64_t, naomi2::TappedTex> now;
			for (auto &kv : pv.tapped()) now[kv.second.content] = kv.second;
			for (auto &kv : now) if (a > 3 && !before.count(kv.first)) printf("  new %016llx %ux%u\n", (unsigned long long)kv.first, kv.second.w, kv.second.h);
			for (auto &kv : before) if (!now.count(kv.first)) printf("  gone %016llx %ux%u\n", (unsigned long long)kv.first, kv.second.w, kv.second.h);
			before = now;
		}
		if (const char *ls = getenv("VF4PREVIEW_LIST"))   // (the fighter's items in each place, by the game's numbers; "all": every fighter's)
			for (int ff = 0; ff < 16; ff++)
			{
				if (ff != f && strcmp(ls, "all") != 0) continue;
				for (int k = 0; k < 4; k++)
				{
					printf("items %d place %d:", ff, k);
					for (uint8_t it : pv.items(ff, k)) printf(" %d", it);
					printf("\n");
				}
				printf("awards %d:", ff);   // (Final Tuned's own: vf4_card_awards)
				for (uint8_t it : pv.awards(ff)) printf(" %d", it);
				printf("\n");
			}
		if (getenv("VF4PREVIEW_FIRST"))   // (only the first picture: the same moment for every look)
		{
			std::vector<uint32_t> px;
			int w = 0, h = 0;
			while (!pv.first_picture_of(gen, px, w, h)) std::this_thread::sleep_for(std::chrono::milliseconds(2));
			// VF4PREVIEW_THUMBS=1: the first request is the bare fighter; each later one is written cropped to where it
			// differs from that (the item), a square with room round it, and its size printed ("thumb N pixels x y side")
			int cx = 0, cy = 0, cw = w, ch = h;
			static std::vector<uint32_t> bare;
			if (getenv("VF4PREVIEW_THUMBS"))
			{
				if (bare.empty()) { bare = px; continue; }
				constexpr int B = 4;   // (blocks of 4 x 4, one counted with 4 pixels changed: no stray specks)
				int x0 = w, y0 = h, x1 = -1, y1 = -1;
				long changed = 0;
				for (int by = 0; by + B <= h; by += B)
					for (int bx = 0; bx + B <= w; bx += B)
					{
						int n = 0;
						for (int yy = by; yy < by + B; yy++)
							for (int xx = bx; xx < bx + B; xx++)
							{
								const uint32_t p0 = bare[size_t(yy) * w + xx], p1 = px[size_t(yy) * w + xx];
								int dmax = 0;
								for (int sh = 0; sh < 24; sh += 8) dmax = std::max(dmax, std::abs(int(p0 >> sh & 255) - int(p1 >> sh & 255)));
								n += dmax > 30;
							}
						if (n < 4) continue;
						changed += n;
						x0 = std::min(x0, bx), y0 = std::min(y0, by), x1 = std::max(x1, bx + B), y1 = std::max(y1, by + B);
					}
				if (x1 < 0) { printf("thumb %d 0\n", a - 3); fflush(stdout); x0 = 0, y0 = 0, x1 = w, y1 = h; }
				const int side = std::min(std::min(w, h), std::max(h / 4, int(std::max(x1 - x0, y1 - y0) * 1.3f)));
				cx = std::clamp((x0 + x1) / 2 - side / 2, 0, w - side);
				cy = std::clamp((y0 + y1) / 2 - side / 2, 0, h - side);
				cw = ch = side;
				if (x1 >= 0 && changed) { printf("thumb %d %ld %d %d %d\n", a - 3, changed, cx, cy, side); fflush(stdout); }
			}
			char name[512];
			snprintf(name, sizeof name, "%s/r%d.ppm", out.c_str(), a - 3);
			if (FILE *fp = fopen(name, "wb"))
			{
				fprintf(fp, "P6\n%d %d\n255\n", cw, ch);
				std::vector<uint8_t> rgb(size_t(cw) * ch * 3);
				for (int yy = 0; yy < ch; yy++)
					for (int xx = 0; xx < cw; xx++)
					{
						const uint32_t p = px[size_t(cy + yy) * w + cx + xx];
						uint8_t *o = &rgb[(size_t(yy) * cw + xx) * 3];
						o[0] = p & 255, o[1] = p >> 8 & 255, o[2] = p >> 16 & 255;
					}
				fwrite(rgb.data(), 1, rgb.size(), fp);
				fclose(fp);
			}
			continue;
		}
		static uint64_t seq = 0;   // (across requests: the last one's pictures aren't taken for this one's)
		std::vector<uint32_t> px;
		int w = 0, h = 0;
		const int shots = getenv("VF4PREVIEW_SHOTS") ? atoi(getenv("VF4PREVIEW_SHOTS")) : 8;
		for (int k = 0; k < shots; k++)
		{
			static const int every = getenv("VF4PREVIEW_EVERY_MS") ? atoi(getenv("VF4PREVIEW_EVERY_MS")) : 500;
			std::this_thread::sleep_for(std::chrono::milliseconds(every));
			if (!pv.picture(px, w, h, seq)) continue;
			char name[512];
			snprintf(name, sizeof name, "%s/r%d_%d.ppm", out.c_str(), a - 3, k);
			if (FILE *fp = fopen(name, "wb"))
			{
				fprintf(fp, "P6\n%d %d\n255\n", w, h);
				std::vector<uint8_t> rgb(size_t(w) * h * 3);
				for (size_t i = 0; i < size_t(w) * h; i++)
					rgb[3 * i] = px[i] & 255, rgb[3 * i + 1] = px[i] >> 8 & 255, rgb[3 * i + 2] = px[i] >> 16 & 255;
				fwrite(rgb.data(), 1, rgb.size(), fp);
				fclose(fp);
			}
		}
	}
	return 0;
}
