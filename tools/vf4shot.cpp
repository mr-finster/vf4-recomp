// Headless screenshots: boots the board like vf4run, draws the frames with the CPU renderer and writes the image
// every K fields as PPM (P6).
//
//   vf4shot --game ~/Downloads/vf4evoct.zip --fields 3000 --every 600 --out build/shots [--threads 4]
//           [--script FILE] [--all] [--first N]
//
// Frames are drawn only near the fields that are written (the last frame drawn before field N is the one shown at
// N), unless --all draws every frame (for timing). Field numbers count from power-on, as the reference's shots.
#include <ctime>
#include "../src/naomi2/board.h"
#include "../src/naomi2/render.h"
#include "../src/naomi2/render_scene.h"
#include "../src/naomi2/vf4_patch.h"
#include "../src/naomi2/vf4_settings.h"
#include "../src/naomi2/romset.h"
#include "../src/naomi2/state_io.h"
#include "../src/naomi2/naomi_eeprom.h"
#include "../src/rec/sh4_rec.h"
#include "../src/host/unlocks.h"
#include "../src/host/out_level.h"

#include <cmath>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

using namespace naomi2;

namespace {

// The host's blurred widescreen sides (vf4play: Renderer::smear_sides, vf4_stage_select_up), as it draws them: the
// picture's 4:3 middle made 24 x 18 and drawn over the whole width, darker (170/255), shown only in the sides
std::vector<uint32_t> blurred_sides(const std::vector<uint32_t> &img, int w, int h)
{
	std::vector<uint32_t> out = img;
	const int cw = h * 4 / 3, x0 = (w - cw) / 2;
	if (x0 <= 0) return out;
	constexpr int SW = 24, SH = 18;
	float small[SH][SW][3] = {};
	for (int sy = 0; sy < SH; sy++)
		for (int sx = 0; sx < SW; sx++)
		{
			const int ya = sy * h / SH, yb = (sy + 1) * h / SH, xa = x0 + sx * cw / SW, xb = x0 + (sx + 1) * cw / SW;
			double t[3] = {0, 0, 0};
			for (int y = ya; y < yb; y++)
				for (int x = xa; x < xb; x++)
					for (int c = 0; c < 3; c++) t[c] += (img[size_t(y) * w + x] >> (8 * c)) & 255;
			const double n = double(yb - ya) * (xb - xa);
			for (int c = 0; c < 3; c++) small[sy][sx][c] = float(t[c] / n);
		}
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
		{
			if (x >= x0 && x < x0 + cw) continue;
			const float fx = std::clamp((x + 0.5f) * SW / w - 0.5f, 0.f, SW - 1.f), fy = std::clamp((y + 0.5f) * SH / h - 0.5f, 0.f, SH - 1.f);
			const int ix = std::min(int(fx), SW - 2), iy = std::min(int(fy), SH - 2);
			const float ax = fx - ix, ay = fy - iy;
			uint32_t px = 0xFF000000u;
			for (int c = 0; c < 3; c++)
			{
				const float v = (small[iy][ix][c] * (1 - ax) + small[iy][ix + 1][c] * ax) * (1 - ay) + (small[iy + 1][ix][c] * (1 - ax) + small[iy + 1][ix + 1][c] * ax) * ay;
				px |= uint32_t(std::clamp(v * 170.f / 255.f, 0.f, 255.f)) << (8 * c);
			}
			out[size_t(y) * w + x] = px;
		}
	return out;
}

bool write_ppm(const std::string &path, const std::vector<uint32_t> &img, int w, int h)
{
	FILE *f = fopen(path.c_str(), "wb");
	if (!f) return false;
	fprintf(f, "P6\n%d %d\n255\n", w, h);
	std::vector<uint8_t> row(w * 3);
	for (int y = 0; y < h; y++)
	{
		for (int x = 0; x < w; x++)
		{
			uint32_t c = img[y * w + x];
			row[x * 3] = c & 255;
			row[x * 3 + 1] = (c >> 8) & 255;
			row[x * 3 + 2] = (c >> 16) & 255;
		}
		fwrite(row.data(), 1, row.size(), f);
	}
	fclose(f);
	return true;
}

// Input scripts: lines "first last P1 P2" (fields, buttons joined by commas, "-" for none); '#' starts a comment
struct Press { uint32_t first, last, p[2]; };
uint32_t button_bits(const std::string &s)
{
	uint32_t b = 0;
	size_t i = 0;
	while (i < s.size())
	{
		size_t j = s.find(',', i);
		std::string n = s.substr(i, j == std::string::npos ? std::string::npos : j - i);
		if (n == "START") b |= NAOMI_START;
		else if (n == "SERVICE") b |= NAOMI_SERVICE;
		else if (n == "TEST") b |= NAOMI_TEST;
		else if (n == "COIN") b |= NAOMI_COIN;
		else if (n == "U") b |= NAOMI_UP;
		else if (n == "D") b |= NAOMI_DOWN;
		else if (n == "L") b |= NAOMI_LEFT;
		else if (n == "R") b |= NAOMI_RIGHT;
		else if (n == "P") b |= NAOMI_BTN0;
		else if (n == "K") b |= NAOMI_BTN1;
		else if (n == "G") b |= NAOMI_BTN2;
		if (j == std::string::npos) break;
		i = j + 1;
	}
	return b;
}
std::vector<Press> read_script(const std::string &path)
{
	std::vector<Press> v;
	FILE *f = fopen(path.c_str(), "r");
	if (!f) { fprintf(stderr, "vf4shot: cannot read %s\n", path.c_str()); exit(2); }
	char line[512];
	while (fgets(line, sizeof line, f))
	{
		if (line[0] == '#') continue;
		unsigned a, b;
		char p1[128] = "-", p2[128] = "-";
		int n = sscanf(line, "%u %u %127s %127s", &a, &b, p1, p2);
		if (n < 3) continue;
		v.push_back({a, b, {button_bits(p1), button_bits(p2)}});
	}
	fclose(f);
	return v;
}

} // namespace

int main(int argc, char **argv)
{
	if (getenv("VF4_SOFT")) naomi2::rend::soft_highlights = true;   // (Display > Quality > Highlights: Soft)
	std::string game, out = "build/shots", script;
	uint32_t fields = 3000, every = 600, first = 0;
	int threads = 1;
	bool all = false, no_mv = false, ws = false, use_rec = false, metal = false, sdlgpu = false;
	int shape = SHAPE_4_3;   // (--shape; --widescreen: 16:9)
	int scale = 1;
	std::string dump;           // --dump FILE: the last frame drawn (registers, streams, video RAM), for vf4frame
	std::string video;          // --video PREFIX: every field from --from to --fields as PREFIX.rgb + PREFIX.pcm
	std::string audio_out;      // --audio FILE: the sound alone, from --from (16-bit stereo, 44.1 kHz, no header)
	uint32_t vfrom = 0;
	for (int i = 1; i < argc; i++)
	{
		std::string a = argv[i];
		auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
		if (a == "--game") game = next();
		else if (a == "--fields") fields = strtoul(next().c_str(), nullptr, 10);
		else if (a == "--every") every = strtoul(next().c_str(), nullptr, 10);
		else if (a == "--first") first = strtoul(next().c_str(), nullptr, 10);
		else if (a == "--out") out = next();
		else if (a == "--threads") threads = atoi(next().c_str());
		else if (a == "--script") script = next();
		else if (a == "--all") all = true;
		else if (a == "--no-modvols") no_mv = true;
		else if (a == "--widescreen") ws = true;
		else if (a == "--shape" && i + 1 < argc)   // 4:3 16:10 16:9 21:9
		{
			const std::string n = argv[++i];
			for (int s = 0; s < SHAPE_COUNT; s++) if (n == shape_name(s)) shape = s;
			ws = shape != SHAPE_4_3;
		}
		else if (a == "--rec") use_rec = true;
		else if (a == "--metal") metal = true;
		else if (a == "--sdlgpu") metal = sdlgpu = true;   // SDL's GPU API (Vulkan; Metal through SDL on a Mac)
		else if (a == "--scale") scale = atoi(next().c_str());
		else if (a == "--dump") dump = next();
		else if (a == "--video") video = next();
		else if (a == "--audio") audio_out = next();   // the sound alone: 16-bit stereo at 44.1 kHz, no header
		else if (a == "--from") vfrom = strtoul(next().c_str(), nullptr, 10);
		else { fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
	}
	if (game.empty() || every == 0)
	{
		fprintf(stderr, "usage: vf4shot --game vf4evoct.zip [--fields N] [--every K] [--first N] [--out DIR] [--threads T] [--script FILE] [--all]\n");
		return 2;
	}
	RomSet roms;
	if (!roms.load(game)) { fprintf(stderr, "vf4shot: %s\n", roms.error.c_str()); return 3; }
	// fsca's hardware table, where a local copy exists (outside the repo; see sh4.h), so scripted runs made against
	// the reference play out as they did there
	if (const char *t = getenv("VF4_FSCA"))
		if (!sh4::load_fsca_table(t))
			fprintf(stderr, "vf4shot: could not read %s\n", t);
	Board board(roms.bios, roms.serial, roms.eeprom);
	if (!board.cart.load(game)) { fprintf(stderr, "vf4shot: %s\n", board.cart.error.c_str()); return 3; }
	if (roms.fit_region(board.cart.rom))
		board.bios = roms.bios;
	if (const char *rg = getenv("VF4_REGION"))   // japan, usa, export: as Game > Region
		for (int r = 0; r < RomSet::REGIONS; r++)
			if (std::string(rg) == region_name(r) && roms.set_region(board.cart.rom, r)) board.bios = roms.bios;
	// VF4_CLOCK=YYYY-MM-DD[-HH-MM]: the board's clock at power-on that date (the reference's 1970-01-01 otherwise), to
	// see what the game takes from it (the one-player game's opponents and stages)
	if (const char *ck = getenv("VF4_CLOCK"))
	{
		int y = 0, mo = 0, d = 0, h = 12, mi = 0;
		if (sscanf(ck, "%d-%d-%d-%d-%d", &y, &mo, &d, &h, &mi) >= 3 && y >= 1970)
		{
			struct tm t = {};
			t.tm_year = y - 1900, t.tm_mon = mo - 1, t.tm_mday = d, t.tm_hour = h, t.tm_min = mi;
			board.aica.rtc_start = naomi2::Aica::RTC_FIXED + (u32)timegm(&t);
			fprintf(stderr, "vf4shot: the clock at %04d-%02d-%02d %02d:%02d\n", y, mo, d, h, mi);
		}
	}
	board.reset();
	// VF4_ROMDUMP=FILE: the cart's ROM as loaded (game data: keep it out of the repo), for finding its files
	if (const char *rd = getenv("VF4_ROMDUMP"))
		if (FILE *fp = fopen(rd, "wb")) { fwrite(board.cart.rom.data(), 1, board.cart.rom.size(), fp); fclose(fp); }
	// VF4_NVLOAD=PREFIX: start with this EEPROM and battery RAM (PREFIX.eeprom, PREFIX.sram), as the player's saves
	if (const char *nv = getenv("VF4_NVLOAD"))
	{
		if (FILE *f = fopen((std::string(nv) + ".eeprom").c_str(), "rb")) { if (fread(board.maple.eeprom, 1, 128, f) != 128) {} fclose(f); }
		if (FILE *f = fopen((std::string(nv) + ".sram").c_str(), "rb")) { if (fread(board.sram, 1, sizeof board.sram, f) != sizeof board.sram) {} fclose(f); }
	}
	// VF4_FREE_PLAY=1: free play, as vf4play's Play style PC (naomi_eeprom_free_play), after any VF4_NVLOAD
	if (getenv("VF4_FREE_PLAY")) naomi_eeprom_free_play(board.maple.eeprom, board.cart.rom, true);

	// the recompiler's map for this version (a disc's, else the Evolution cart's)
	const sh4rec::Map *rec_map = sh4rec::disc_map(game.substr(game.find_last_of('/') + 1, game.size() - game.find_last_of('/') - 5));
	sh4rec::Rec rec(rec_map ? *rec_map : sh4rec::vf4_map);
	if (board.cart.rom.size() >= 0x424) { u32 e; memcpy(&e, &board.cart.rom[0x420], 4); rec.game_entry = e; }   // (the header's entry point)
	std::string mk = "mkdir -p '" + out + "'";
	if (system(mk.c_str()) != 0) { fprintf(stderr, "vf4shot: cannot make %s\n", out.c_str()); return 3; }

	std::vector<Press> presses;
	if (!script.empty())
		presses = read_script(script);

	if (!dump.empty()) remove(dump.c_str());
	std::vector<std::vector<uint8_t>> dumps;
	FILE *vrgb = nullptr, *vpcm = nullptr;
	std::vector<int16_t> samples;
	// VF4_CARD=FILE[,FILE2]: a card in player 1's (and 2's) reader from VF4_CARD_AT (a field); written back as played
	std::string card_file[2];
	if (const char *c = getenv("VF4_CARD"))
	{
		std::string s = c;
		const size_t comma = s.find(',');
		card_file[0] = s.substr(0, comma);
		if (comma != std::string::npos) card_file[1] = s.substr(comma + 1);
	}
	const u32 card_at = getenv("VF4_CARD_AT") ? (u32)atoi(getenv("VF4_CARD_AT")) : 0;
	board.maple.card_written = [&](int p) {
		if (card_file[p].empty()) return;
		if (FILE *f = fopen(card_file[p].c_str(), "wb")) { fwrite(board.maple.card[p].data, 1, 128, f); fclose(f); }
	};
	// VF4_MUSIC=PERCENT, VF4_EFFECTS=PERCENT: Sound > Music and Effects for --audio and --video (100: as made)
	board.aica.sound.music_base = vf4_music_base(board);
	if (const char *v = getenv("VF4_OUT_GAIN"))   // (the output level, 256 as made: Aica::out_gain; "player": the player's for this version, out_level.h)
	{
		std::string set = game.substr(game.find_last_of("/\\") + 1);
		set = set.substr(0, set.find('.'));
		board.aica.out_gain = strcmp(v, "player") == 0 ? vf4_out_level(set) : atoi(v);
	}
	if (const char *v = getenv("VF4_MUSIC")) board.aica.music_gain = atoi(v) * 256 / 100;
	if (const char *v = getenv("VF4_EFFECTS")) board.aica.effects_gain = atoi(v) * 256 / 100;
	FILE *apcm = nullptr;
	if (!audio_out.empty())
	{
		apcm = fopen(audio_out.c_str(), "wb");
		if (!apcm) { fprintf(stderr, "vf4shot: cannot write %s\n", audio_out.c_str()); return 3; }
		board.aica.audio = &samples;
	}
	if (!video.empty())
	{
		vrgb = fopen((video + ".rgb").c_str(), "wb");
		vpcm = fopen((video + ".pcm").c_str(), "wb");
		if (!vrgb || !vpcm) { fprintf(stderr, "vf4shot: cannot write %s\n", video.c_str()); return 3; }
		board.aica.audio = &samples;
		all = true;
	}
	if (use_rec)
		board.cpu.rec = &rec;
	Renderer rend;
	rend.threads = threads;
	if (const char *lt = getenv("VF4_LIT_THREADS")) rend.lit_threads = std::max(1, atoi(lt));   // (tests: the geometry and lighting on so many, as the host gives a small machine)
	rend.modifier_volumes = !no_mv;
	rend.hide_2d = getenv("VF4SHOT_NO_HUD") != nullptr;   // (Display > HUD off: the bars, timer, names and calls left out of the 3D's frames)
	rend.hide_2d_all = rend.hide_2d && atoi(getenv("VF4SHOT_NO_HUD")) == 2;   // (=2: the big calls, Round 1, K.O., too)
	if (ws && shape == SHAPE_4_3) shape = SHAPE_16_9;
	rend.shape = ws && !getenv("VF4_VIEW43") ? shape : SHAPE_4_3;
	// VF4SHOT_VIEW=X,Y,Z: every picture seen with the camera moved so far from the game's (view space, VF4's units about a
	// meter), as the free camera's: a close look at a face or a long hair
	if (const char *vw = getenv("VF4SHOT_VIEW"))
		if (float x, y, z; sscanf(vw, "%f,%f,%f", &x, &y, &z) == 3) rend.free_view.on = true, rend.free_view.m[12] = -x, rend.free_view.m[13] = -y, rend.free_view.m[14] = -z;
	rend.scale = scale;
	if (const char *aa = getenv("VF4_AA")) rend.aa = atoi(aa);   // (VF4_AA=2 or 3: --sdlgpu's antialiasing)
	rend.gpu = metal;
	rend.sdl_gpu = sdlgpu;
	if (const char *l = getenv("VF4_LIGHTING")) rend.gpu_lighting = strcmp(l, "cpu") != 0;   // (Display > Quality > Lighting: gpu, or cpu)
	uint32_t field = 0;
	uint64_t frames = 0;
	double total_ms = 0, max_ms = 0, build_ms = 0, gpu_total = 0;
	bool drawn = false;
	board.ta.capture = true;
	// VF4SHOT_OFF=K: write at fields K past each multiple of --every (comparing with shots a field apart); named by
	// the multiple
	const uint32_t shot_off = getenv("VF4SHOT_OFF") ? (uint32_t)atoi(getenv("VF4SHOT_OFF")) % every : 0;
	bool fblog = getenv("VF4SHOT_FB") != nullptr;
	const float mid_t = getenv("VF4_MID") ? (float)atof(getenv("VF4_MID")) : 1.f;
	std::vector<uint32_t> mid_img;
	int mid_w = 0, mid_h = 0;
	// VF4_BOOK=swatches.txt (Customize's, src/host/swatches.h): each part's colour as made, own colours on textured
	// parts shifted from it (vf4_custom_made)
	if (const char *bk = getenv("VF4_BOOK"))
		if (FILE *bf = fopen(bk, "r"))
		{
			char line[4096];
			int per = 16;
			while (fgets(line, sizeof line, bf))
			{
				if (sscanf(line, "colours %d", &per) == 1) continue;
				std::vector<std::string> t;
				for (char *w = strtok(line, " \t\r\n"); w; w = strtok(nullptr, " \t\r\n")) t.push_back(w);
				if (t.size() < size_t(2 + 4 * per)) continue;
				const int f = atoi(t[0].c_str()), c = atoi(t[1].c_str());
				for (int k = 0; k < 4; k++)
				{
					const std::string &v = t[size_t(2 + k * per)];
					vf4_custom_made(f, c, k, v == "-" ? -1 : int32_t(strtoul(v.c_str(), nullptr, 16)));
				}
			}
			fclose(bf);
		}
	// VF4SHOT_MIDS=N: with --video, smooth motion's N in-betweens before each frame (at 1/(N+1), 2/(N+1), ...), so the
	// video runs at (N+1) x 60 pictures a second (its sound as ever, a field's at each frame): slow motion made smooth
	const int mids = video.empty() ? 0 : std::clamp(getenv("VF4SHOT_MIDS") ? atoi(getenv("VF4SHOT_MIDS")) : 0, 0, 15);
	int mids_written = 0;   // (this field's)
	// (the video's size: 480 lines at --scale, as wide as the shape asked for; a picture of another height, one drawn
	// at the board's own size, brought to it; a narrower one, a 2D one kept 4:3 among widescreen 3D, centred in black)
	const int vh = 480 * scale, vw = shape_width(rend.shape) * scale;
	auto write_rgb = [&](const std::vector<uint32_t> &img, int w, int h) {
		std::vector<uint8_t> row(size_t(vw) * vh * 3, 0);
		const int sw = h == vh ? w : w * vh / h;   // (its width at the video's height)
		const int ox = (vw - sw) / 2;
		for (int Y = 0; Y < vh; Y++)
		{
			const int y = h == vh ? Y : Y * h / vh;
			for (int X = std::max(0, ox); X < std::min(vw, ox + sw); X++)
			{
				const int x = sw == w ? X - ox : (X - ox) * w / sw;
				const uint32_t c = img[size_t(y) * w + x];
				uint8_t *o = &row[(size_t(Y) * vw + X) * 3];
				o[0] = c & 255, o[1] = c >> 8 & 255, o[2] = c >> 16 & 255;
			}
		}
		fwrite(row.data(), 1, row.size(), vrgb);
	};
	static u32 probe_renders = 0;   // (VF4_PROBE: renders started this field)
	static u32 fl_screen = 0, fl_rtt = 0;      // (VF4SHOT_FIELDLOG's)
	static size_t fl_elan = 0, fl_ta = 0;
	board.ta.on_render = [&](const Ta::Frame &f) {
		probe_renders++;
		(f.pvr[0x60 / 4] & 0x1000000 ? fl_rtt : fl_screen)++;
		fl_elan += f.elan.size(), fl_ta += f.ta.size();
		if (fblog)
			printf("render field %u: FB_W_SOF1 %06x CTRL %08x STRIDE %x XCLIP %08x YCLIP %08x SCALER %08x FB_R_SOF1 %06x\n",
			       field, f.pvr[0x60 / 4], f.pvr[0x48 / 4], f.pvr[0x4C / 4], f.pvr[0x68 / 4], f.pvr[0x6C / 4],
			       f.pvr[0xF4 / 4], f.pvr[0x50 / 4]);
		// draw only the frames that can be the one shown at a written field
		uint32_t to_next = (every - (field + every - shot_off) % every) % every;
		if (vrgb && field + 2 < vfrom)
			return;
		if (field < first || (!all && to_next > 4))
			return;
		// VF4_MID=T: smooth motion's in-between picture T of the way from the frame before, drawn first and written
		// beside each shot as fNNNNNNm.ppm (with --all, so the frame before is drawn too)
		// (VF4SHOT_DEFER=1: as the player draws, the in-between not waited for while the frame is made)
		// (=2: as the player since: copied out and handed over by the GPU's own thread, waited for here)
		static const bool defer = getenv("VF4SHOT_DEFER") != nullptr;
		static const bool async = defer && atoi(getenv("VF4SHOT_DEFER")) == 2;
		static std::mutex am;
		static std::condition_variable acv;
		static uint64_t asked = 0, got = 0;
		rend.defer = defer;
		rend.async = async;
		if (async && !rend.done)
			rend.done = [](uint64_t) { std::lock_guard<std::mutex> g(am); got++; acv.notify_all(); };
		static const bool matchdbg = getenv("VF4_MATCHDBG") != nullptr;
		if (matchdbg) fprintf(stderr, "field %u\n", field);   // (VF4_MATCHDBG's lines, by field)
		if (mid_t < 1)
		{
			rend.blend = mid_t;
			rend.render(f, board.vram.data(), board.eram.data());
			rend.blend = 1;
			if (rend.last_async) asked++;
			if (!rend.last_rtt)
			{
				mid_w = rend.width, mid_h = rend.height;
				mid_img.swap(rend.image);   // (its buffer kept while it's drawn)
				rend.image.resize(mid_img.size());
			}
		}
		for (int k = 1; k <= mids && vrgb && field >= vfrom && mids_written < mids; k++)
		{
			rend.blend = float(k) / float(mids + 1);
			rend.render(f, board.vram.data(), board.eram.data());
			rend.blend = 1;
			while (rend.in_flight() > 0) rend.finish_one();
			if (rend.last_rtt) break;   // (a picture drawn to a texture: no in-betweens)
			write_rgb(rend.image, rend.width, rend.height);
			mids_written++;
		}
		rend.render(f, board.vram.data(), board.eram.data());
		if (rend.last_async) asked++;
		while (rend.in_flight() > 0) rend.finish_one();
		{
			std::unique_lock<std::mutex> g(am);
			acv.wait(g, [] { return got == asked; });
		}
		// VF4SHOT_SWING=FIELD:PICTURES:DEGREES:DISTANCE (with --video): at that field the game held still and its frame
		// seen from a camera swung round a point DISTANCE in front (view space, VF4's units about a meter), DEGREES each
		// way and back, over PICTURES pictures, as the free camera shows a paused fight; silence under them, so the
		// sound keeps its place
		if (const char *sw = getenv("VF4SHOT_SWING"); sw && vrgb && field >= vfrom && !rend.last_rtt)
		{
			unsigned at = 0, n = 0;
			float deg = 40, dist = 5;
			if (sscanf(sw, "%u:%u:%f:%f", &at, &n, &deg, &dist) >= 2 && field == at)
			{
				const double per_pic = 44100.0 / (59.76 * (mids + 1));
				double owed = 0;
				for (unsigned i = 1; i <= n; i++)
				{
					const float u = float(i) / float(n + 1), th = deg * 3.14159265f / 180.f * std::sin(2 * 3.14159265f * u);
					const float c = std::cos(th), sn = std::sin(th);
					float *m = rend.free_view.m;
					const float M[16] = {c, 0, -sn, 0, 0, 1, 0, 0, sn, 0, c, 0, dist * sn, 0, -dist + dist * c, 1};
					memcpy(m, M, sizeof M);
					rend.free_view.on = true;
					rend.render(f, board.vram.data(), board.eram.data());
					while (rend.in_flight() > 0) rend.finish_one();
					write_rgb(rend.image, rend.width, rend.height);
					owed += per_pic;
					const size_t frames = size_t(owed);
					owed -= double(frames);
					static std::vector<int16_t> quiet;
					quiet.assign(frames * 2, 0);
					fwrite(quiet.data(), 2, quiet.size(), vpcm);
				}
				rend.free_view.on = false;
				rend.render(f, board.vram.data(), board.eram.data());   // (the frame again from the game's camera: smooth motion goes on from it)
				while (rend.in_flight() > 0) rend.finish_one();
			}
		}
		if (!dump.empty())   // the last few renders, kept and written at the end, in order
		{
			std::vector<uint8_t> d;
			uint64_t n[3] = {f.ta.size(), f.elan.size(), board.vram.size()};
			auto put = [&d](const void *p, size_t len) { d.insert(d.end(), (const uint8_t *)p, (const uint8_t *)p + len); };
			put(n, sizeof n);
			put(f.pvr, 4 * 0x2000);
			put(f.ta.data(), n[0]);
			put(f.elan.data(), n[1]);
			put(board.vram.data(), n[2]);
			dumps.push_back(std::move(d));
			if (dumps.size() > 4) dumps.erase(dumps.begin());
		}
		if (getenv("VF4SHOT_PASSES"))
			fprintf(stderr, "pass %s %dx%d: build %.2f raster %.2f gpu %.2f ms, %llu tris\n", rend.last_rtt ? "rtt" : "screen", rend.last_rtt ? 0 : rend.width,
			        rend.last_rtt ? 0 : rend.height, rend.stats.build_ms, rend.stats.raster_ms, rend.stats.gpu_ms,
			        (unsigned long long)(rend.stats.tris_op + rend.stats.tris_pt + rend.stats.tris_tr));
		drawn = true;
		frames++;
		double ms = rend.stats.build_ms + rend.stats.raster_ms;
		total_ms += ms;
		gpu_total += rend.stats.gpu_ms;
		build_ms += rend.stats.build_ms;
		max_ms = std::max(max_ms, ms);
		if (ms > 60 && getenv("VF4SHOT_SLOW"))
			fprintf(stderr, "slow frame at field %u: %.1f ms (build %.1f)\n", field, ms, rend.stats.build_ms);
	};
	// VF4_POKE=OFF=VALUE,...: 32-bit values written into main RAM (hex offsets) every field, for trying game patches
	std::vector<std::pair<u32, u32>> pokes;
	if (const char *pk = getenv("VF4_POKE"))
		for (const char *q = pk; *q;)
		{
			char *e;
			u32 off = (u32)strtoul(q, &e, 16);
			if (*e != '=') break;
			u32 val = (u32)strtoul(e + 1, &e, 16);
			pokes.push_back({off & 0x1FFFFFC, val});
			q = *e == ',' ? e + 1 : e;
		}
	// VF4_POKE8=OFF=VALUE,...: the same a byte at a time (OFF as the RAM dump has it, a byte address)
	std::vector<std::pair<u32, u8>> pokes8;
	if (const char *pk = getenv("VF4_POKE8"))
		for (const char *q = pk; *q;)
		{
			char *e;
			u32 off = (u32)strtoul(q, &e, 16);
			if (*e != '=') break;
			u32 val = (u32)strtoul(e + 1, &e, 16);
			pokes8.push_back({off & 0x1FFFFFF, u8(val)});
			q = *e == ',' ? e + 1 : e;
		}
	// VF4_RAMDUMP=F1,F2,...: main RAM written to OUT/ram_F.bin at those fields (for finding game variables; the
	// files hold game data, so keep them out of the repo)
	std::vector<u32> ramdumps;
	if (const char *rd = getenv("VF4_RAMDUMP"))
		for (const char *q = rd; *q;)
		{
			char *e;
			ramdumps.push_back((u32)strtoul(q, &e, 10));
			q = *e == ',' ? e + 1 : e;
			if (e == q && *e != ',') break;
		}
	// VF4_TRACE=FROM:TO:ADDR,ADDR,...: fields FROM to TO run on the interpreter, each time the game reaches one of
	// the addresses its registers printed (r0, r4-r7, pr, the field): for finding out what the game's code does
	static std::vector<u32> trace_at;
	static u32 trace_from = 0, trace_to = 0, trace_field = 0;
	if (const char *tr = getenv("VF4_TRACE"))
	{
		char *e;
		trace_from = (u32)strtoul(tr, &e, 10);
		trace_to = (u32)strtoul(e + 1, &e, 10);
		for (const char *q = e + 1; *q;)
		{
			trace_at.push_back((u32)strtoul(q, &e, 16) & 0x1FFFFFFF);
			q = *e == ',' ? e + 1 : e;
			if (e == q && *e != ',') break;
		}
	}
	auto trace_hook = [](void *, const sh4::State &st, u32 pc, u16) {
		for (u32 a : trace_at)
			if ((pc & 0x1FFFFFFF) == a)
				fprintf(stderr, "trace %u %08X r0=%08X r4=%08X r5=%08X r6=%08X r7=%08X pr=%08X\n", trace_field, pc, st.r[0], st.r[4], st.r[5],
				        st.r[6], st.r[7], st.pr);
	};
	// VF4_RWATCH=FROM,TO,LO,HI (fields, then hex addresses): each load or store in LO..HI from field FROM to TO, by the
	// interpreter, printed once for each place in the code and address ("rwatch FIELD PC ADDR size r/w value"): for
	// finding which code reads a record
	static u32 rw_from = 0, rw_to = 0, rw_lo = 0, rw_hi = 0;
	if (const char *w = getenv("VF4_RWATCH"))
		sscanf(w, "%u,%u,%x,%x", &rw_from, &rw_to, &rw_lo, &rw_hi);
	static sh4::Cpu *rw_cpu = &board.cpu;
	auto rwatch_hook = [](void *, u32 a, u32 size, bool write, u32 v) {
		const u32 p = a & 0x1FFFFFFF;
		if (p < (rw_lo & 0x1FFFFFFF) || p > (rw_hi & 0x1FFFFFFF)) return;
		static std::vector<uint64_t> seen;
		const uint64_t key = uint64_t(rw_cpu->s.pc) << 32 | p << 1 | write;
		if (std::find(seen.begin(), seen.end(), key) != seen.end()) return;
		seen.push_back(key);
		fprintf(stderr, "rwatch %u %08X %08X %u %c %08X\n", trace_field, rw_cpu->s.pc, a, size, write ? 'w' : 'r', v);
	};
	static double sound_secs = 0;
	static const u32 sound_time = getenv("VF4SHOT_SOUNDTIME") ? (u32)atoi(getenv("VF4SHOT_SOUNDTIME")) : 0;
	board.on_field = [&] {
		field++;
		trace_field = field;
		if (rw_to && field == rw_from) { board.cpu.rec = nullptr; board.cpu.watch = rwatch_hook; }
		if (rw_to && field == rw_to) { board.cpu.watch = nullptr; if (use_rec) board.cpu.rec = &rec; }
		// VF4_SCREEN=1: the card panels' screen as vf4_screen_read has it, each time it changes ("screen FIELD ...")
		if (getenv("VF4_SCREEN"))
		{
			static std::string last;
			Vf4Screen sc;
			char b[96] = "none";
			if (vf4_screen_read(board, sc))
				snprintf(b, sizeof b, "%d%s human %d%d fighters %d %d", sc.screen, sc.round_start ? " round start" : "", sc.human[0], sc.human[1], sc.fighter[0], sc.fighter[1]);
			if (last != b) { last = b; fprintf(stderr, "screen %u %s\n", field, b); }
		}
		// VF4_SETTING=N,V[;N,V]: Arcade settings (vf4_settings.h's Setting N set to V) in the battery RAM, once it holds
		// the record (with VF4_NVLOAD's saves, at the start)
		if (const char *sv = getenv("VF4_SETTING"))
		{
			static bool done = false;
			int v[SETTING_COUNT];
			if (!done && vf4_settings_read(board, v))
			{
				for (const char *q = sv; *q;)
				{
					int n = 0, x = 0, used = 0;
					if (sscanf(q, "%d,%d%n", &n, &x, &used) != 2) break;
					if (n >= 0 && n < SETTING_COUNT) v[n] = x;
					q += used;
					if (*q == ';') q++;
				}
				vf4_settings_write(board, v);
				done = true;
			}
		}
		// VF4_KEYON=1: each channel that starts playing, or starts from another sample, that field ("keyon FIELD ch N sa X h HASH")
		if (getenv("VF4_KEYON"))
		{
			static uint32_t last_sa[64];
			static bool last_on[64];
			for (int n = 0; n < 64; n++)
			{
				uint32_t sa;
				const bool on = board.aica.sound.channel_on(n, sa);
				if (on && (!last_on[n] || sa != last_sa[n])) 
				{
					// (and a hash of the sample's first 512 bytes: the same sound at another address, another stage's bank)
					uint32_t h = 2166136261u;
					for (u32 b = 0; b < 512; b++) h = (h ^ board.aram[(sa + b) & (board.aram.size() - 1)]) * 16777619u;
					// (its level (TL: 0 the loudest), what it sends straight out (0-F, 0 none) and to the effects, its pan, its filter)
					auto r = [&](uint32_t o) { return board.aica.sound.channel_reg(n, o); };
					fprintf(stderr, "keyon %u ch %d sa %06X h %08X fmt %u pitch %04X tl %02X out %X fx %X pan %02X lpf %s q %u flv %04X %04X len %u\n", field, n, sa, h,
					        (r(0) >> 7) & 3, r(0x18), r(0x28) >> 8, (r(0x24) >> 8) & 15, (r(0x20) >> 4) & 15, r(0x24) & 31, r(0x28) & 0x20 ? "off" : "on", r(0x28) & 31, r(0x2C), r(0x30), r(0xC));
				}
				last_on[n] = on, last_sa[n] = sa;
			}
		}
		// VF4_WATCH=1: Progress's own count of each match's end (unlocks::Watch, as vf4play runs it): "watch FIELD
		// player P fighter F won|lost vs person|computer" for each player at the keys, and the running wins and losses
		if (getenv("VF4_WATCH"))
		{
			static unlocks::Watch watch;
			static std::vector<unlocks::Watch::Result> ended;
			static int wins[2], losses[2];
			Vf4Fight f;
			if (vf4_fight_read(board, f) && watch.field(f, ended))
				for (const unlocks::Watch::Result &r : ended)
				{
					(r.won ? wins : losses)[r.player]++;
					fprintf(stderr, "watch %u player %d fighter %d %s vs %s (P1 %d-%d, P2 %d-%d)\n", field, r.player + 1, r.fighter,
					        r.won ? "won" : "lost", r.vs_person ? "person" : "computer", wins[0], losses[0], wins[1], losses[1]);
				}
		}
		// VF4_FIGHT=1: vf4_fight_read's phase, rounds, keys and fighters, each time they change ("fight FIELD ...": what
		// unlocks::Watch counts a match's end from)
		if (getenv("VF4_FIGHT"))
		{
			static std::string last;
			Vf4Fight f;
			char b[160] = "none";
			if (vf4_fight_read(board, f))
			{
				const uint8_t *k0 = board.maple.card[0].data + 0x14, *k1 = board.maple.card[1].data + 0x14;
				snprintf(b, sizeof b, "phase %u rounds %d %d human %d%d fighters %d %d cards f%u %u-%u f%u %u-%u", f.phase, f.rounds[0], f.rounds[1], f.human[0], f.human[1], f.fighter[0], f.fighter[1],
				         k0[3], k0[5] | k0[6] << 8, k0[7] | k0[8] << 8, k1[3], k1[5] | k1[6] << 8, k1[7] | k1[8] << 8);
			}
			if (last != b) { last = b; fprintf(stderr, "fight %u %s\n", field, b); }
		}
		// VF4_PROBE=1: what's running, each field it changes (to stderr): where the CPU is (BIOS, RAM, other), whether
		// the game's program is in place (its header's first load, as vf4play's game_loaded), the fight phase, and a
		// hash of the main program's start (0x0C020000) and of the test program's area (0x0C110000): to tell the test
		// menu (the BIOS's own, then the game's test program) from the game
		static const bool probe = getenv("VF4_PROBE") != nullptr;
		// (and the instructions run from the boot ROM this field, the interpreter's: a reboot's mark, perhaps)
		static u64 rom_exec = 0;
		// (and each time the BIOS's program starts again from its beginning, 0x0C020000: the system menu's start, a reboot)
		static u64 entry_hits = 0;
		if (probe && !board.cpu.on_exec)
			board.cpu.on_exec = [](void *, u32 pc, u16) {
				const u32 a = pc & 0x1FFFFFFF;
				if (a < 0x00200000) rom_exec++;
				if (a >= 0x0C020000 && a < 0x0C020040) entry_hits++;
			};
		if (probe && entry_hits) { fprintf(stderr, "entry %u %llu\n", field, (unsigned long long)entry_hits); entry_hits = 0; }
		if (probe)
		{
			const u32 pc = board.cpu.s.pc & 0x1FFFFFFF;
			const char *where = pc < 0x00200000 ? "BIOS" : (pc >> 24) == 0x0C || (pc >> 24) == 0x0D ? "RAM" : "other";
			const std::vector<uint8_t> &rom = board.cart.rom;
			bool loaded = false;
			if (rom.size() >= 0x36C)
			{
				u32 off, ram, len;
				memcpy(&off, &rom[0x360], 4);
				memcpy(&ram, &rom[0x364], 4);
				memcpy(&len, &rom[0x368], 4);
				off &= 0x1FFFFFFF;
				ram &= 0x1FFFFFF;
				const u32 n = std::min<u32>(256, len);
				loaded = off + n <= rom.size() && ram + n <= board.ram.size() && memcmp(&board.ram[ram], &rom[off], n) == 0;
			}
			auto h = [&](u32 at) { u64 x = 0xCBF29CE484222325ull; for (u32 i = 0; i < 4096 && at + i < board.ram.size(); i++) x = (x ^ board.ram[at + i]) * 0x100000001B3ull; return unsigned(x & 0xFFFFFF); };
			char sig[160];
			snprintf(sig, sizeof sig, "%s loaded=%d phase=%u main=%06X test=%06X rom=%s", where, int(loaded), unsigned(vf4_fight_phase(board)), h(0x020000), h(0x110000),
			         rom_exec == 0 ? "0" : rom_exec < 1000 ? "few" : "many");
			if (rom_exec) fprintf(stderr, "rom %u %llu\n", field, (unsigned long long)rom_exec);
			rom_exec = 0;
			// (the display's own settings, as the video chip is told them, and the renders a field: each field they change)
			{
				const u32 *P = board.holly.pvr;
				char d[200];
				snprintf(d, sizeof d, "FB_R_CTRL=%08X FB_R_SOF1=%06X FB_R_SIZE=%08X VO_CONTROL=%08X SPG_CONTROL=%08X BORDER=%06X renders=%s",
				         P[0x44 / 4], P[0x50 / 4] & 0xFFFFFF, P[0x5C / 4], P[0xE8 / 4], P[0xD0 / 4], P[0x40 / 4] & 0xFFFFFF,
				         probe_renders == 0 ? "0" : probe_renders == 1 ? "1" : "2+");
				probe_renders = 0;
				static std::string dwas;
				if (dwas != d) { fprintf(stderr, "display %u %s\n", field, d); dwas = d; }
			}
			static std::string was;
			static u32 since = 0;
			if (was != sig) { fprintf(stderr, "probe %u (%u fields after the last) pc=%08X %s\n", field, field - since, pc, sig); was = sig; since = field; }
		}
		if (!trace_at.empty() && field == trace_from) { board.cpu.rec = nullptr; board.cpu.trace = trace_hook; }
		if (!trace_at.empty() && field == trace_to) { board.cpu.trace = nullptr; if (use_rec) board.cpu.rec = &rec; }
		for (u32 f : ramdumps)
			if (f == field)
				if (FILE *fp = fopen((out + "/ram_" + std::to_string(f) + ".bin").c_str(), "wb"))
				{
					fwrite(board.ram.data(), 1, board.ram.size(), fp);
					fclose(fp);
				}
		if (!getenv("VF4_NO_NET_PATCH"))
			vf4_network_patch(board);
		if (!getenv("VF4_NO_CARD_PATCH"))
			vf4_card_patch(board);
		// VF4_VRAM_SWAP=FIND,REPLACE[;...]: a texture's bytes as the game has them (FIND, a file) swapped for others of
		// the same size (REPLACE) wherever they are in video RAM, looked for every 10 fields (for trying the game's own
		// text in another language: the renderer takes textures by their content)
		if (const char *vs = getenv("VF4_VRAM_SWAP"); vs && field % 10 == 0)
		{
			static std::vector<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>> swaps;
			static bool read = false;
			auto slurp = [](const std::string &f) { std::vector<uint8_t> v; if (FILE *fp = fopen(f.c_str(), "rb")) { int c; while ((c = fgetc(fp)) != EOF) v.push_back(uint8_t(c)); fclose(fp); } return v; };
			if (!read)
			{
				read = true;
				for (std::string all = std::string(vs) + ";"; all.find(';') != std::string::npos; all.erase(0, all.find(';') + 1))
				{
					const std::string one = all.substr(0, all.find(';'));
					const size_t c = one.find(',');
					if (c == std::string::npos) continue;
					auto f = slurp(one.substr(0, c)), r = slurp(one.substr(c + 1));
					if (!f.empty() && f.size() == r.size()) swaps.push_back({f, r});
				}
			}
			for (auto &sw : swaps)
				for (size_t at = 0; at + sw.first.size() <= board.vram.size(); )
				{
					auto it = std::search(board.vram.begin() + at, board.vram.end(), sw.first.begin(), sw.first.end());
					if (it == board.vram.end()) break;
					const size_t off = size_t(it - board.vram.begin());
					board.poke_vram(u32(off), sw.second.data(), sw.second.size());
					fprintf(stderr, "vram swap %u at 0x%zX\n", field, off);
					at = off + sw.first.size();
				}
		}
		// VF4_CARDS=NAME,TEAM,EMBLEM,FIGHTER,FOLLOW[;the same for player 2]: Final Tuned's own card panels (vf4_cards_patch),
		// each fighter's level, wins and losses made up from their number (level 5+f, wins 10f+3, losses f; VF4_CARDS_PROMOTE:
		// each a win from going up)
		if (const char *cs = getenv("VF4_CARDS"))
		{
			static Vf4Card cards[2];
			static bool made = false;
			if (!made)
			{
				made = true;
				std::string all = cs;
				for (int p = 0; p < 2 && !all.empty(); p++)
				{
					const size_t semi = all.find(';');
					std::string one = all.substr(0, semi);
					all = semi == std::string::npos ? "" : all.substr(semi + 1);
					std::vector<std::string> v;
					for (size_t at = 0;;) { const size_t c = one.find(',', at); v.push_back(one.substr(at, c - at)); if (c == std::string::npos) break; at = c + 1; }
					v.resize(5);
					Vf4Card &c = cards[p];
					c.on = true, c.name = v[0], c.team = v[1], c.emblem = atoi(v[2].c_str()), c.fighter = atoi(v[3].c_str()), c.follow = atoi(v[4].c_str()) != 0;
					for (int f = 0; f < VF4_FIGHTERS; f++) c.fighters[size_t(f)] = {5 + f, 10 * f + 3, f, getenv("VF4_CARDS_PROMOTE") != nullptr};
					if (const char *g = getenv("VF4_CARDS_GAMES"))   // (VF4_CARDS_GAMES=N: a fresh card, N games played, all fighter 0's wins)
						for (int f = 0; f < VF4_FIGHTERS; f++) c.fighters[size_t(f)] = {0, f == 0 ? atoi(g) : 0, 0, false};
					if (const char *ts = getenv("VF4_TITLE_SHOW")) c.title_show = atoi(ts);   // (Progress > Title: -1 the highest, -2 none, 0-6 a kind)
					// (VF4_TITLES=L0,...,L7[,GAMES]: each fighter's title levels, player 2's one kind on)
					if (const char *tl = getenv("VF4_TITLES"))
						for (int f = 0; f < VF4_FIGHTERS; f++)
						{
							Vf4CardTitles &t = c.titles[size_t(f)];
							int v[9] = {}, n = sscanf(tl, "%d,%d,%d,%d,%d,%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8]);
							for (int i = 0; i < 8 && i < n; i++) t.level[i] = uint8_t(p ? v[(i + 3) % 8] : v[i]);
							t.games = uint8_t(v[8]);
						}
				}
			}
			// VF4_CARD_ITEMS=1: the cards carry their items and coins and the game's own awards are read back, as offline
			// (Vf4Card::items); =F:I,I,...[:C][;F:...]: each player's fighter F owning those items (and C coins); with
			// VF4_MISSIONS=1 arcade missions and treasure on (vf4_missions_patch). Each award printed ("award FIELD ...")
			static bool items_read = false;
			if (const char *ci = getenv("VF4_CARD_ITEMS"); ci && !items_read)
			{
				items_read = true;
				for (int p = 0; p < 2; p++) cards[p].items = true, cards[p].profile = cards[p].made_profile = p;
				for (const char *q = ci; *q;)
				{
					char *e;
					const long f = strtol(q, &e, 10);
					if (*e != ':') break;
					q = e + 1;
					while (*q && *q != ';' && *q != ':')
					{
						const long it = strtol(q, &e, 10);
						if (e == q) break;
						if (f >= 0 && f < VF4_FIGHTERS && it > 0 && it < 256) for (int p = 0; p < 2; p++) cards[p].owned[size_t(f)].set(size_t(it));
						q = *e == ',' ? e + 1 : e;
					}
					if (*q == ':') { const long cn = strtol(q + 1, &e, 10); if (f >= 0 && f < VF4_FIGHTERS) for (int p = 0; p < 2; p++) cards[p].coins[size_t(f)] = uint8_t(cn & 3); q = e; }
					if (*q == ';') q++;
				}
			}
			if (getenv("VF4_MISSIONS")) vf4_missions_patch(board, true);
			// VF4_CARD_RESET=FIELD: at that field player 1's profile reset (Progress > Reset progress: its items and coins
			// gone, its epoch on); VF4_CARD_SWAP=FROM,TO: player 1 on another profile (7, owning Akira's 32 and 161) from
			// FROM to TO, as Start + Left / Right at a continue's select, then back
			if (const char *cr = getenv("VF4_CARD_RESET"); cr && field == (u32)atoi(cr))
			{
				cards[0].owned = {}, cards[0].coins = {}, cards[0].epoch++;
				fprintf(stderr, "card reset %u\n", field);
			}
			if (const char *cw = getenv("VF4_CARD_SWAP"))
			{
				static std::array<std::bitset<256>, VF4_FIGHTERS> mine;
				static std::array<uint8_t, VF4_FIGHTERS> mine_coins;
				static int mine_profile = 0;
				u32 from = 0, to = 0;
				sscanf(cw, "%u,%u", &from, &to);
				if (field == from)
				{
					mine = cards[0].owned, mine_coins = cards[0].coins, mine_profile = cards[0].profile;
					cards[0].profile = 7, cards[0].owned = {}, cards[0].coins = {};
					cards[0].owned[0].set(32), cards[0].owned[0].set(161);
					fprintf(stderr, "card swap %u to profile 7\n", field);
				}
				if (field == to)
				{
					cards[0].profile = mine_profile, cards[0].owned = mine, cards[0].coins = mine_coins;
					fprintf(stderr, "card swap %u back\n", field);
				}
			}
			if (const char *cm = getenv("VF4_COMMENTS"))   // VF4_COMMENTS=P1's;P2's: the cards' comments
			{
				const std::string all = cm;
				cards[0].comment = all.substr(0, all.find(';'));
				cards[1].comment = all.find(';') == std::string::npos ? "" : all.substr(all.find(';') + 1);
			}
			vf4_cards_patch(board, cards, getenv("VF4_CARD_JP") == nullptr);   // (VF4_CARD_JP=1: the first VF4's panel in its own words)
			// VF4_CARD_TEXT=1: the card screens' small text in English (vf4_card_text); =FIELD,0: turned off again at FIELD;
			// =+FIELD: turned on at FIELD
			if (const char *ct = getenv("VF4_CARD_TEXT"))
			{
				static Vf4CardText text;
				const char *off = strchr(ct, ',');
				const bool on = ct[0] == '+' ? field >= (u32)atoi(ct + 1) : !(off && field >= (u32)atoi(ct));
				vf4_card_text(board, text, on, -1, vf4_card_text_lang(getenv("VF4_CARD_LANG")));   // (VF4_CARD_LANG=de, es, fr ...: its language)
				// (tests) VF4_TEST_BAR_MSG=ID:SLOTS:TABLE:FROM (hex addresses: the bar's slots and the card messages' table, Final
				// Tuned 43137C:187B74, Evolution 40D810:16E4DC): message ID held in both players' slots of the fight's bottom bar
				// from field FROM, and once the text is in, where the table's 26, 28, 29 and 30 point and what's there
				if (const char *bm = getenv("VF4_TEST_BAR_MSG"))
				{
					unsigned id = 0, slots = 0, table = 0, from = 0;
					if (sscanf(bm, "%u:%x:%x:%u", &id, &slots, &table, &from) == 4 && slots + 16 < board.ram.size() && table + 20 * 34 < board.ram.size())
					{
						static bool said = false;
						if (text.msgs && !said)
						{
							said = true;
							for (unsigned m : {26u, 28u, 29u, 30u})
							{
								uint32_t ptr;
								memcpy(&ptr, board.ram.data() + table + 20 * m + 8, 4);
								const uint32_t o = ptr & 0xFFFFFF;
								std::string hex;
								for (uint32_t k = o; k < board.ram.size() && board.ram[k] && k < o + 40; k++) { char h[4]; snprintf(h, sizeof h, "%02X", board.ram[k]); hex += h; }
								fprintf(stderr, "(test) card message %u at %06X: %s\n", m, o, hex.c_str());
							}
						}
						if (field >= from)
							for (unsigned pl = 0; pl < 2; pl++)
							{
								board.ram[slots + 8 * pl] = uint8_t(id);
								const uint16_t hold = 2;
								memcpy(board.ram.data() + slots + 8 * pl + 2, &hold, 2);
							}
					}
				}
			}
			for (int p = 0; p < 2; p++)
				if (cards[p].award_new)
				{
					cards[p].award_new = false;
					fprintf(stderr, "award %u player %d fighter %d: items", field, p + 1, cards[p].award_fighter);
					for (uint8_t it : cards[p].award_items) fprintf(stderr, " %d", it);
					fprintf(stderr, " coins %d money %d profile %d%s\n", cards[p].award_coins, cards[p].award_money, cards[p].made_profile,
					        cards[p].made_epoch != cards[p].epoch ? " (dropped: reset since)" : "");
				}
			for (int p = 0; p < 2; p++)
				if (cards[p].titles_new)
				{
					cards[p].titles_new = false;
					const Vf4CardTitles &t = cards[p].titles_out;
					fprintf(stderr, "titles %u player %d fighter %d: games %d levels %d %d %d %d %d %d %d %d god %d\n", field, p + 1, cards[p].titles_fighter, t.games,
					        t.level[0], t.level[1], t.level[2], t.level[3], t.level[4], t.level[5], t.level[6], t.level[7], int(t.god));
					cards[p].titles[size_t(cards[p].titles_fighter)] = t;
				}
		}
		vf4_region_patch(board);
		// VF4SHOT_JAPANESE=1: as the player's with a Japanese menu, the challenger's prompt in Japanese
		if (static const bool ja = getenv("VF4SHOT_JAPANESE") != nullptr; ja) vf4_challenger_prompt_patch(board, true);
		// VF4_CHLG_TEXT=1: Challenge mode's text in English (vf4_challenge_text, as Display > Card text has it offline)
		if (getenv("VF4_CHLG_TEXT")) { static Vf4ChallengeText chlg; vf4_challenge_text(board, chlg, true); }
		if (ws && !getenv("VF4_NO_WS_PATCH"))
			// (VF4_VIEW43=1 with --widescreen: the game patched to the shape, the picture 4:3, as a 4:3 player sees an
			// online match with a widescreen one)
			{
				static const bool view43 = getenv("VF4_VIEW43") != nullptr;
				const int game_shape = rend.shape == SHAPE_4_3 && view43 ? shape : rend.shape;
				rend.widescreen_patched = vf4_shape_patch(board, game_shape);
				rend.patched_aspect = view43 ? shape_aspect(game_shape) : 0;
			}
		for (auto &pk : pokes)
			if (field >= (getenv("VF4_POKE_FROM") ? (u32)atoi(getenv("VF4_POKE_FROM")) : 1100u))   // the game is in place by 1100
		{
			u32 old;
			memcpy(&old, board.ram.data() + pk.first, 4);
			if (old != pk.second)
			{
				memcpy(board.ram.data() + pk.first, &pk.second, 4);
				if (board.cpu.rec) board.cpu.rec->code_written(pk.first, 4);
			}
		}
		// VF4_CHAMP=SIDE,WINS: a Rooms 2 room's run of wins put in the fight, as Adapter::champion_patch does online (Final
		// Tuned: once, at the first round's Ready of a versus fight whose count is still 0), to see the game show it
		if (const char *ch = getenv("VF4_CHAMP"))
		{
			int side = 0, wins = 0;
			Vf4Fight f;
			u32 n;
			memcpy(&n, board.ram.data() + 0x2925DC, 4);
			if (sscanf(ch, "%d,%d", &side, &wins) == 2 && n == 0 && vf4_fight_read(board, f) && f.phase == 9 && f.rounds[0] == 0 &&
			    f.rounds[1] == 0 && f.human[0] && f.human[1])
			{
				const u32 s = u32(side & 1), w = u32(wins);
				memcpy(board.ram.data() + 0x2925D4, &s, 4);
				memcpy(board.ram.data() + 0x2925DC, &w, 4);
				fprintf(stderr, "champ put in at field %u\n", field);
			}
		}
		for (auto &pk : pokes8)
			if (field >= (getenv("VF4_POKE_FROM") ? (u32)atoi(getenv("VF4_POKE_FROM")) : 1100u) && board.ram[pk.first] != pk.second)
			{
				board.ram[pk.first] = pk.second;
				if (board.cpu.rec) board.cpu.rec->code_written(pk.first & ~3u, 4);
			}
		// VF4_PEEK=OFF:LEN,...: those bytes of main RAM (hex offsets and lengths) to stderr each field they change, as
		// "peek FIELD OFF: hex" (the select's cursors and slot list, to see what it does)
		{
			static std::vector<std::pair<u32, u32>> peeks;
			static std::vector<std::vector<u8>> peeked;
			static bool peek_read = false;
			if (!peek_read)
			{
				peek_read = true;
				if (const char *pk = getenv("VF4_PEEK"))
					for (const char *q = pk; *q;)
					{
						char *e;
						const u32 off = (u32)strtoul(q, &e, 16);
						if (*e != ':') break;
						const u32 len = (u32)strtoul(e + 1, &e, 16);
						if (off + len <= board.ram.size() && len <= 0x400) peeks.push_back({off, len});
						q = *e == ',' ? e + 1 : e;
					}
				peeked.resize(peeks.size());
			}
			for (size_t k = 0; k < peeks.size(); k++)
			{
				const u8 *b = board.ram.data() + peeks[k].first;
				if (peeked[k].size() == peeks[k].second && memcmp(peeked[k].data(), b, peeks[k].second) == 0) continue;
				peeked[k].assign(b, b + peeks[k].second);
				fprintf(stderr, "peek %u %06X:", field, peeks[k].first);
				for (u32 i = 0; i < peeks[k].second; i++) fprintf(stderr, "%s%02X", i % 12 ? "" : " ", b[i]);
				fprintf(stderr, "\n");
			}
		}
		for (int p = 0; p < 2; p++) board.maple.buttons[p] = 0;
		for (const Press &pr : presses)
			if (field >= pr.first && field <= pr.last)
				for (int p = 0; p < 2; p++) board.maple.buttons[p] |= pr.p[p];
		for (int p = 0; p < 2; p++)
			if (!card_file[p].empty() && field == card_at)
			{
				Maple::Card &c = board.maple.card[p];
				memset(c.data, 0, 128);
				if (FILE *f = fopen(card_file[p].c_str(), "rb")) { fread(c.data, 1, 128, f); fclose(f); }
				c.inserted = true;
			}
		vf4_first_mode_patch(board, !getenv("VF4_NO_FIRST_MODE"));
		// (VF4_MEM_OPS=fast or slow: the CPU's count of memory instructions kept from wrapping, or kept wrapped, each costing 2
		// cycles more: whether a scene's frames still fit their fields either way)
		if (static const char *mo = getenv("VF4_MEM_OPS"); mo) board.cpu.s.mem_ops = *mo == 's' ? INT32_MIN + 16 : 16;
		if (getenv("VF4_DURAL")) vf4_dural_patch(board, atoi(getenv("VF4_DURAL")) & 3);   // (Cheats > Dural: 1 player 1, 2 player 2, 3 both)
		if (const char *rf = getenv("VF4_RED_FACE")) vf4_red_face_patch(board, atoi(rf) != 0);   // (Game > Shun's red face)
		if (const char *dl = getenv("VF4_DETAIL_LOW")) vf4_detail_patch(board, atoi(dl) != 0);   // (Display > Quality > Background detail)
		// VF4_TRAINING=T,E: Cheats > Infinite time (T 1) and Infinite energy (E: bit 0 player 1, bit 1 player 2)
		if (const char *rk = getenv("VF4_RANKING")) vf4_ranking_patch(board, atoi(rk));   // VF4_RANKING=0|1|2: a room's ranking matches (vf4_ranking_patch)
		if (const char *tg = getenv("VF4_TRAINING"))
		{
			static Vf4Training tt;
			int tm = 0, en = 0;
			sscanf(tg, "%d,%d", &tm, &en);
			vf4_training_patch(board, tt, tm != 0, en);
		}
		// VF4_LOOK=F:I1,I2,I3,I4,C1,C2,C3,C4,HAIR,EYES[:vf1][:mN][;F:...]: Game > Customise's looks, fighter F's (vf4_custom_patch)
		if (const char *lk = getenv("VF4_LOOK"))
		{
			static Vf4Look looks[VF4_FIGHTERS];
			static bool read = false;
			if (!read)
			{
				read = true;
				for (const char *q = lk; *q;)
				{
					int f, v[10];
					int used = 0;
					if (sscanf(q, "%d:%d,%d,%d,%d,%d,%d,%d,%d,%d,%d%n", &f, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9], &used) != 11 || f < 0 || f >= VF4_FIGHTERS) break;
					for (int k = 0; k < 4; k++) looks[f].item[k] = uint8_t(v[k]), looks[f].colour[k] = uint8_t(v[4 + k]);
					looks[f].hair = uint8_t(v[8]);
					looks[f].eye = uint8_t(v[9]);
					q += used;
					if (strncmp(q, ":vf1", 4) == 0) looks[f].vf1 = true, q += 4;   // (Final Tuned's VF1 model)
					if (strncmp(q, ":m", 2) == 0 && q[2] >= '0' && q[2] <= '3') looks[f].moves = uint8_t(q[2] - '0'), q += 3;   // (its change moves)
					if (strncmp(q, ":rgb=", 5) == 0)   // (own colours, a part each: ":rgb=RRGGBB,-,FF0000,-")
					{
						q += 5;
						for (int k = 0; k < 4 && *q && *q != ';'; k++)
						{
							if (*q != '-') looks[f].rgb[k] = 0x01000000u | uint32_t(strtoul(q, nullptr, 16) & 0xFFFFFF);
							while (*q && *q != ',' && *q != ';' && *q != ':') q++;   // (':': costume B's own after it, below; 22 Dec: it was skipped over, B dressed as A)
							if (*q == ',') q++;
							else if (*q == ':') break;
						}
					}
					if (strncmp(q, ":B=", 3) == 0)   // (costume B's own: ":B=I0,I1,I2,I3,C0,C1,C2,C3,HAIR,EYE")
					{
						int w[10], n2 = 0;
						if (sscanf(q + 3, "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d%n", &w[0], &w[1], &w[2], &w[3], &w[4], &w[5], &w[6], &w[7], &w[8], &w[9], &n2) == 10)
						{
							for (int k = 0; k < 4; k++) looks[f].b.item[k] = uint8_t(w[k]), looks[f].b.colour[k] = uint8_t(w[4 + k]);
							looks[f].b.hair = uint8_t(w[8]), looks[f].b.eye = uint8_t(w[9]), looks[f].b_own = true;
							q += 3 + n2;
						}
					}
					if (*q == ';') q++;
				}
			}
			vf4_custom_patch(board, looks, false, nullptr, false, true, !getenv("VF4_NO_VF1_KEPT"));
		}
		// VF4SHOT_TRACK=FILE: where the fighters stand, each field, and the game's camera: "FIELD X1 Y1 Z1 X2 Y2 Z2 EX EY EZ
		// AX AY AZ TX TY TZ FOV" (the eye, the point looked at, the eye on its way: vf4_camera_get's). The fight's
		// choreography, the same whatever the camera, so long as it shows each fighter on the side of the screen the
		// game's would: a camera planned from it, VF4SHOT_CAM's W keys
		if (const char *tf = getenv("VF4SHOT_TRACK"))
		{
			static FILE *track = fopen(tf, "w");
			float a[3], b[3], e[3] = {}, l[3] = {}, to[3] = {}, fov = 0;
			if (track && vf4_fighter_pos(board, 0, a) && vf4_fighter_pos(board, 1, b))
			{
				vf4_camera_get(board, e, l, to, &fov);   // (and the game's camera: the side of the screen it shows each on)
				fprintf(track, "%u %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.3f\n", field, a[0], a[1], a[2], b[0], b[1], b[2],
				        e[0], e[1], e[2], l[0], l[1], l[2], to[0], to[1], to[2], fov);
			}
		}
		// VF4SHOT_CAM=FILE: the fight's camera, keyframed: lines "FIELD TARGET YAW DIST HEIGHT LOOK FOV" (TARGET m the
		// fighters' middle, 1 or 2 a fighter; YAW in degrees in player 1's frame, 0 from the side as the game, 90 from in
		// front of them; DIST across the floor; HEIGHT the eye's and LOOK the point looked at's above the floor; FOV the
		// view's height in degrees), eased between; or "FIELD W EX EY EZ AX AY AZ FOV [TX TY TZ]", the eye and the point
		// looked at in the world (and the eye on its way there, as VF4SHOT_TRACK has the game's; else the eye),
		// straight between W keys (a camera planned field by field); from the first to the last key, the game's own
		// turn held
		if (const char *cf = getenv("VF4SHOT_CAM"))
		{
			struct Key { uint32_t field; char target; float yaw, dist, height, look, fov; float eye[3], at[3], eased[3]; bool has_eased; };
			static std::vector<Key> keys;
			static bool read = false, held = false;
			if (!read)
			{
				read = true;
				if (FILE *kf = fopen(cf, "r"))
				{
					char line[256];
					while (fgets(line, sizeof line, kf))
					{
						Key k{};
						if (line[0] == '#') continue;
						const int got = sscanf(line, "%u W %f %f %f %f %f %f %f %f %f %f", &k.field, &k.eye[0], &k.eye[1], &k.eye[2], &k.at[0], &k.at[1], &k.at[2], &k.fov,
						                       &k.eased[0], &k.eased[1], &k.eased[2]);
						if (got == 8 || got == 11)
							k.target = 'W', k.has_eased = got == 11, keys.push_back(k);
						else if (sscanf(line, "%u %c %f %f %f %f %f", &k.field, &k.target, &k.yaw, &k.dist, &k.height, &k.look, &k.fov) == 7)
							keys.push_back(k);
					}
					fclose(kf);
				}
			}
			float p1[3], p2[3];
			const bool on = !keys.empty() && field >= keys.front().field && field <= keys.back().field &&
			                vf4_fighter_pos(board, 0, p1) && vf4_fighter_pos(board, 1, p2);
			if (on)
			{
				size_t i = 0;
				while (i + 1 < keys.size() && keys[i + 1].field <= field) i++;
				const Key &a0 = keys[i], &b0 = keys[std::min(i + 1, keys.size() - 1)];
				float t = b0.field > a0.field ? float(field - a0.field) / float(b0.field - a0.field) : 0;
				if (a0.target == 'W')
				{
					const Key &b1 = b0.target == 'W' ? b0 : a0;
					float eye[3], at[3], eased[3];
					for (int k = 0; k < 3; k++)
					{
						eye[k] = a0.eye[k] + (b1.eye[k] - a0.eye[k]) * t, at[k] = a0.at[k] + (b1.at[k] - a0.at[k]) * t;
						const float e0 = a0.has_eased ? a0.eased[k] : a0.eye[k], e1 = b1.has_eased ? b1.eased[k] : b1.eye[k];
						eased[k] = e0 + (e1 - e0) * t;
					}
					if (!held) vf4_camera_hold(board, true), held = true;
					vf4_camera_set(board, eye, at, a0.fov + (b1.fov - a0.fov) * t, eased);
					goto cam_done;
				}
				t = t * t * (3 - 2 * t);
				auto mix = [t](float x, float y) { return x + (y - x) * t; };
				float fx = p2[0] - p1[0], fz = p2[2] - p1[2];
				const float apart = std::sqrt(fx * fx + fz * fz);
				if (apart < 0.1f) fx = 1, fz = 0;
				else fx /= apart, fz /= apart;
				auto point = [&](char c, int k) { return c == '1' ? p1[k] : c == '2' ? p2[k] : (p1[k] + p2[k]) / 2; };
				const float tx = mix(point(a0.target, 0), point(b0.target, 0)), tz = mix(point(a0.target, 2), point(b0.target, 2));
				const float floor_y = std::min(p1[1], p2[1]);
				const float yaw = mix(a0.yaw, b0.yaw) * 3.14159265f / 180, d = mix(a0.dist, b0.dist);
				const float bx = d * std::sin(yaw), bz = d * std::cos(yaw);   // (player 1's frame: forward toward player 2, then the side)
				const float eye[3] = {tx + bx * fx - bz * fz, floor_y + mix(a0.height, b0.height), tz + bx * fz + bz * fx};
				const float at[3] = {tx, floor_y + mix(a0.look, b0.look), tz};
				if (!held) vf4_camera_hold(board, true), held = true;
				vf4_camera_set(board, eye, at, mix(a0.fov, b0.fov));
			}
			else if (held)
				vf4_camera_hold(board, false), held = false;
		cam_done:;
		}
		// VF4_PICK=F: player 1 picks fighter F (the select's slot under their cursor made F's, as the Customize preview
		// does), from VF4_PICK_FROM (else 900) to VF4_PICK_TO (else 944)
		if (const char *pk = getenv("VF4_PICK"))
		{
			uint32_t slots = 0, cursors = 0;
			const uint32_t from = getenv("VF4_PICK_FROM") ? (u32)atoi(getenv("VF4_PICK_FROM")) : 900u, to = getenv("VF4_PICK_TO") ? (u32)atoi(getenv("VF4_PICK_TO")) : 944u;
			if (field >= from && field <= to && vf4_select_at(board, slots, cursors))
				board.ram[slots + 12u * board.ram[cursors] + 1] = uint8_t(atoi(pk));
		}
		// VF4_STAGE=N: the fight's stage (vf4_stages' numbers), written each field from the pick (VF4_STAGE_FROM, else 946) on
		if (const char *st = getenv("VF4_STAGE"))
			if (const uint32_t at = vf4_stage_at(board); at && field >= (getenv("VF4_STAGE_FROM") ? (u32)atoi(getenv("VF4_STAGE_FROM")) : 946u))
			{
				const int32_t v = atoi(st);
				memcpy(&board.ram[at], &v, 4);
			}
		if (apcm && !vrgb)
		{
			if (field >= vfrom) fwrite(samples.data(), 2, samples.size(), apcm);
			samples.clear();
		}
		if (vrgb)
		{
			if (field >= vfrom)
			{
				for (; mids_written < mids; mids_written++) write_rgb(rend.image, rend.width, rend.height);   // (a field drawn no in-betweens: its frame again, the pace kept)
				write_rgb(rend.image, rend.width, rend.height);
				fwrite(samples.data(), 2, samples.size(), vpcm);
			}
			mids_written = 0;
			samples.clear();
		}
		if ((field + every - shot_off) % every == 0 && field >= first)
		{
			char name[64];
			snprintf(name, sizeof name, "/f%06u.ppm", shot_off > every / 2 ? field + (every - shot_off) : field - shot_off);
			if (drawn)
			{
				if (((rend.smear_sides && !vf4_select_up(board)) || vf4_stage_select_up(board)) && !getenv("VF4_NO_BLUR_SIDES"))
				{
					write_ppm(out + name, blurred_sides(rend.image, rend.width, rend.height), rend.width, rend.height);
					fprintf(stderr, "blurred sides %s\n", name + 1);
				}
				else
					write_ppm(out + name, rend.image, rend.width, rend.height);
				if (!mid_img.empty())
				{
					std::string m = out + name;
					m.insert(m.size() - 4, "m");
					write_ppm(m, mid_img, mid_w, mid_h);
				}
			}
			const auto &s = rend.stats;
			printf("field %u: %s polys %llu tris op %llu pt %llu tr %llu mv %llu (elan %llu ta %llu) tex decoded %llu, "
			       "build %.2f ms raster %.2f ms\n",
			       field, drawn ? name + 1 : "(no frame)", (unsigned long long)s.polys, (unsigned long long)s.tris_op,
			       (unsigned long long)s.tris_pt, (unsigned long long)s.tris_tr, (unsigned long long)s.mv_tris,
			       (unsigned long long)s.elan_polys, (unsigned long long)s.ta_polys,
			       (unsigned long long)s.textures_decoded, s.build_ms, s.raster_ms);
			fflush(stdout);
		}
		// VF4SHOT_STATEHASH=N: every N fields the whole save state hashed, and its sound part (sound RAM, the AICA's
		// registers, channels, DSP and ARM7) on its own: "state FIELD ALL SOUND" (two builds' runs compared)
		static const u32 hash_every = getenv("VF4SHOT_STATEHASH") ? (u32)atoi(getenv("VF4SHOT_STATEHASH")) : 0;
		if (hash_every && field % hash_every == 0)
		{
			static std::vector<u8> st, snd;
			st.clear();
			board.save_state(st);
			snd.clear();
			StateWriter w(snd, nullptr, true);
			board.aica.state_io(w);
			printf("state %u %016llx %016llx %016llx\n", field,
			       (unsigned long long)state_hash(st.data() + Board::STATE_HEADER, st.size() - Board::STATE_HEADER),
			       (unsigned long long)state_hash(board.aram.data(), board.aram.size()),
			       (unsigned long long)state_hash(snd.data(), snd.size()));
		}
		// VF4SHOT_FIELDLOG=N: from field N on, a line a field: "fieldlog FIELD RUN_MS SCREEN_DRAWINGS TEXTURE_DRAWINGS
		// ELAN_BYTES TA_BYTES" (the game's own pace: how often it draws, and what a field costs)
		static const u32 flog = getenv("VF4SHOT_FIELDLOG") ? (u32)atoi(getenv("VF4SHOT_FIELDLOG")) : 0;
		if (flog)
		{
			static auto was = std::chrono::steady_clock::now();
			const auto now = std::chrono::steady_clock::now();
			if (field >= flog)
				printf("fieldlog %u %.2f %u %u %zu %zu\n", field, std::chrono::duration<double>(now - was).count() * 1000, fl_screen, fl_rtt, fl_elan, fl_ta);
			was = now, fl_screen = fl_rtt = 0, fl_elan = fl_ta = 0;
		}
		// VF4SHOT_SOUNDTIME=N: every N fields the time the run and the sound chip (the AICA's sample step and its
		// ARM7) took over them: "soundtime FIELD RUN_MS SOUND_MS" (ms a field)
		if (sound_time && field % sound_time == 0)
		{
			static auto was = std::chrono::steady_clock::now();
			static double sound_was = 0;
			const auto now = std::chrono::steady_clock::now();
			printf("soundtime %u %.3f %.3f\n", field, std::chrono::duration<double>(now - was).count() * 1000 / sound_time,
			       (sound_secs - sound_was) * 1000 / sound_time);
			was = now, sound_was = sound_secs;
		}
		if (field >= fields)
			board.cpu.stop();
	};
	// (the sound chip timed: VF4SHOT_SOUNDTIME)
	if (sound_time)
		board.sched.set_callback(S_AICA, [&board](int, int) {
			const auto a = std::chrono::steady_clock::now();
			const int r = board.aica.tick();
			sound_secs += std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count();
			return r;
		});
	auto t0 = std::chrono::steady_clock::now();
	while (field < fields)
		board.cpu.run();
	// VF4SHOT_RAMDUMP=FILE: main RAM at the end (for finding game variables; stays outside the repo)
	if (const char *rd = getenv("VF4SHOT_RAMDUMP"))
		if (FILE *f = fopen(rd, "wb")) { fwrite(board.ram.data(), 1, board.ram.size(), f); fclose(f); }
	if (!dump.empty())
		if (FILE *d = fopen(dump.c_str(), "wb"))
		{
			for (auto &x : dumps) fwrite(x.data(), 1, x.size(), d);
			fclose(d);
		}
	if (vrgb) { fclose(vrgb); fclose(vpcm); }
	if (apcm) fclose(apcm);
	double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
	if (frames && gpu_total > 0) printf("GPU time %.2f ms a frame drawn\n", gpu_total / frames);
	sh4rec::print_profile(stdout);   // (VF4_REC_PROFILE=1: what the native code left to the interpreter)
	printf("%u fields in %.1f s; %llu frames drawn, mean %.2f ms (build %.2f), max %.2f ms\n", field, secs,
	       (unsigned long long)frames, frames ? total_ms / frames : 0, frames ? build_ms / frames : 0, max_ms);
	if (sound_time)
		printf("sound %.1f s, %.3f ms a field (%.1f%% of the run)\n", sound_secs, field ? sound_secs * 1000 / field : 0,
		       secs > 0 ? sound_secs * 100 / secs : 0);
	// VF4_NVDUMP=PREFIX: the EEPROM and battery RAM as the run left them (PREFIX.eeprom, PREFIX.sram), for finding
	// where a game keeps a setting (game data: keep the files out of the repo)
	if (const char *nv = getenv("VF4_NVDUMP"))
	{
		if (FILE *f = fopen((std::string(nv) + ".eeprom").c_str(), "wb")) { fwrite(board.maple.eeprom, 1, 128, f); fclose(f); }
		if (FILE *f = fopen((std::string(nv) + ".sram").c_str(), "wb")) { fwrite(board.sram, 1, sizeof board.sram, f); fclose(f); }
	}
	return 0;
}
