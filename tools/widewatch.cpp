// A watcher's own wider picture, tried: three boards on the same inputs. T the match as its players have it (16:9), as a
// watcher runs it and checks it; R the same match played at 21:9 from its boot, what the wider picture should be; W
// joined from T's state every JOIN frames and run on at 21:9 from there, as a watcher's second board would be. Said: how
// many of W's pixels aren't R's, by the frames since the join; whether W's fight ever goes another way than T's; what a
// join and a frame cost. (docs/SHAPE-ONLINE.md)
//   build/bin/widewatch --game ZIP [--frames N] [--join N] [--seed S] [--shots DIR]
#include "../src/host/vf4_netplay.h"
#include "../src/naomi2/board.h"
#include "../src/naomi2/render.h"
#include "../src/naomi2/shapes.h"
#include "../src/naomi2/romset.h"
#include "../src/naomi2/vf4_patch.h"
#include "../src/rec/sh4_rec.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>
using namespace naomi2;
namespace {
double now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
struct Side
{
	RomSet roms; std::unique_ptr<Board> board; std::unique_ptr<sh4rec::Rec> rec; std::unique_ptr<vf4net::Adapter> adapter;
	Renderer ren; bool draw = false, drawn = false; std::vector<uint32_t> img; int w = 0, h = 0; double run_ms = 0, draw_ms = 0;
	bool ws = false; std::string set;
	bool load(const std::string &game)
	{
		if (!roms.load(game)) return false;
		board = std::make_unique<Board>(roms.bios, roms.serial, roms.eeprom);
		if (!board->cart.load(game)) return false;
		if (roms.fit_region(board->cart.rom)) board->bios = roms.bios;
		board->reset();
		set = game.substr(game.find_last_of('/') + 1, game.size() - game.find_last_of('/') - 5);
		adapter = std::make_unique<vf4net::Adapter>(*board);
		adapter->fresh_rec = [this] { fresh(); };
		adapter->rec_build = [this] { if (rec) rec->ensure(board->cpu); };
		adapter->rec_hurry = [this] { if (rec) rec->hurry(board->cpu); };
		adapter->rec_in_game = [this] { if (rec) rec->resume_game(); };
		adapter->run = [this](bool) {
			board->on_field = [this] { ws = adapter->field_patches(); board->cpu.stop(); };
			board->cpu.run();
		};
		board->ta.capture = true;
		board->ta.on_render = [this](const Ta::Frame &f) {
			if (!draw) return;
			const double t = now_ms();
			ren.shape = SHAPE_21_9, ren.widescreen_patched = ws;
			ren.render(f, board->vram.data(), board->eram.data());
			while (ren.in_flight() > 0) ren.finish_one();
			if (!ren.last_rtt) img = ren.image, w = ren.width, h = ren.height, drawn = true;
			draw_ms += now_ms() - t;
		};
		return true;
	}
	void fresh()
	{
		const sh4rec::Map *map = sh4rec::disc_map(set);
		rec = std::make_unique<sh4rec::Rec>(map ? *map : sh4rec::vf4_map);
		if (board->cart.rom.size() >= 0x424) { uint32_t e; memcpy(&e, &board->cart.rom[0x420], 4); rec->game_entry = e; }
		board->cpu.rec = rec.get();
	}
};
struct Player   // (vf4net's)
{
	std::mt19937 rng; uint32_t held = 0; int left = 0;
	explicit Player(uint32_t s) : rng(s) {}
	uint16_t next(uint32_t f)
	{
		if (--left <= 0)
		{
			static const uint32_t D[] = {0, NAOMI_UP, NAOMI_DOWN, NAOMI_LEFT, NAOMI_RIGHT, NAOMI_DOWN | NAOMI_LEFT, NAOMI_DOWN | NAOMI_RIGHT, NAOMI_UP | NAOMI_RIGHT};
			held = D[rng() % 8]; const uint32_t b = rng() % 8;
			if (b & 1) held |= NAOMI_BTN0;
			if (b & 2) held |= NAOMI_BTN1;
			if ((b & 4) && rng() % 3 == 0) held |= NAOMI_BTN2;
			left = 4 + int(rng() % 17);
		}
		uint32_t in = held;
		if (f % 240 < 5) in |= NAOMI_START;
		return vf4net::pack(in);
	}
};
void ppm(const std::string &path, const std::vector<uint32_t> &img, int w, int h)
{
	FILE *f = fopen(path.c_str(), "wb"); if (!f) return;
	fprintf(f, "P6\n%d %d\n255\n", w, h);
	for (int i = 0; i < w * h; i++) { const uint8_t c[3] = {uint8_t(img[size_t(i)]), uint8_t(img[size_t(i)] >> 8), uint8_t(img[size_t(i)] >> 16)}; fwrite(c, 1, 3, f); }
	fclose(f);
}
}
int main(int argc, char **argv)
{
	std::string game, shots; long frames = 6000, join = 600; uint32_t seed = 1;
	for (int i = 1; i + 1 < argc; i += 2)
	{
		const std::string a = argv[i], v = argv[i + 1];
		if (a == "--game") game = v; else if (a == "--frames") frames = atol(v.c_str()); else if (a == "--join") join = atol(v.c_str());
		else if (a == "--seed") seed = uint32_t(atoi(v.c_str())); else if (a == "--shots") shots = v;
	}
	Side T, R, W;
	if (!T.load(game) || !R.load(game) || !W.load(game)) { fprintf(stderr, "can't load %s\n", game.c_str()); return 3; }
	const auto blob = vf4net::Adapter::make_blob(*T.board, SHAPE_16_9), wide = vf4net::Adapter::make_blob(*T.board, SHAPE_21_9);
	T.adapter->begin(blob); R.adapter->begin(wide);
	W.fresh(); W.adapter->shape = SHAPE_21_9;
	printf("shapes: T %d R %d\n", T.adapter->shape, R.adapter->shape);
	Player a(seed * 2 + 1), b(seed * 2 + 2);
	struct Sum { long n = 0, same = 0; double diff = 0, worst = 0; };
	std::map<int, Sum> by; const int MARKS[] = {0, 1, 2, 3, 4, 6, 10, 20, 60, 300, 1 << 30};
	long fights = 0, rounds = 0; uint32_t was_phase = 0;
	std::vector<uint8_t> st; long since = -1, apart_w = 0, apart_r = 0, joins = 0, first_apart = -1; double join_ms = 0, save_ms = 0; int shot = 0;
	for (long f = 0; f < frames; f++)
	{
		if (f >= 60 && f % join == 60)
		{
			double t = now_ms(); T.adapter->save(st); save_ms += now_ms() - t;
			t = now_ms();
			W.adapter->dural = T.adapter->dural, W.adapter->red_face = T.adapter->red_face;
			if (!W.adapter->load(st)) { printf("the join failed\n"); return 1; }
			if (W.rec) W.rec->resume_game();
			join_ms += now_ms() - t; joins++; since = 0;
		}
		const uint16_t in[2] = {a.next(uint32_t(f)), b.next(uint32_t(f))};
		const bool look = since >= 0 && (since < 12 || since % 20 == 0);
		T.draw = false; R.draw = W.draw = look || (since >= 0 && since % 20 > 16);
		for (Side *s : {&T, &R, &W})
		{
			if (s == &W && since < 0) continue;
			s->drawn = false; const double d0 = s->draw_ms, t = now_ms(); s->adapter->advance(in, false); s->run_ms += now_ms() - t - (s->draw_ms - d0);
		}
		Vf4Fight ft, fr, fw;
		const bool rt = vf4_fight_read(*T.board, ft), rr = vf4_fight_read(*R.board, fr);
		auto same = [](const Vf4Fight &x, const Vf4Fight &y) { return x.phase == y.phase && !memcmp(x.fighter, y.fighter, sizeof x.fighter) && !memcmp(x.rounds, y.rounds, sizeof x.rounds); };
		if (rt && ft.phase >= 8 && ft.phase < 0x100) fights++;
		if (rt && ft.phase == 8 && was_phase != 8) rounds++;
		was_phase = rt ? ft.phase : 0;
		if (rt != rr || (rt && !same(ft, fr))) apart_r++;
		if (since >= 0)
		{
			const bool rw = vf4_fight_read(*W.board, fw);
			if (rt != rw || (rt && !same(ft, fw))) { if (first_apart < 0) first_apart = f; apart_w++; }
			if (look && R.drawn && W.drawn && R.w == W.w && R.h == W.h)
			{
				long d = 0; const size_t n = size_t(R.w) * R.h;
				for (size_t i = 0; i < n; i++)
					for (int c = 0; c < 24; c += 8) if (std::abs(int(R.img[i] >> c & 255) - int(W.img[i] >> c & 255)) > 16) { d++; break; }
				int m = 0; while (since >= MARKS[m + 1]) m++;
				Sum &s = by[m]; const double p = 100.0 * double(d) / double(n); s.n++; s.diff += p; s.worst = std::max(s.worst, p); s.same += d == 0;
				if (!shots.empty() && p > 2 && shot < 12) { const std::string k = shots + "/f" + std::to_string(f) + "-s" + std::to_string(since); ppm(k + "-right.ppm", R.img, R.w, R.h); ppm(k + "-joined.ppm", W.img, W.w, W.h); shot++; }
			}
			since++;
		}
	}
	for (auto &[m, s] : by) printf("%4d to %d frames after a join: %ld pictures, %ld the same; pixels off %.2f%% on average, %.2f%% the worst\n", MARKS[m], MARKS[m + 1] - 1, s.n, s.same, s.diff / double(s.n), s.worst);
	printf("in a fight %ld frames, %ld rounds begun\n", fights, rounds);
	printf("the fight another way than the match's: W %ld frames of %ld (the first %ld), R %ld\n", apart_w, frames, first_apart, apart_r);
	printf("a frame: T %.2f ms, R %.2f, W %.2f; %ld joins, a save %.1f ms, a load %.1f ms\n", T.run_ms / double(frames), R.run_ms / double(frames), W.run_ms / double(frames), joins, save_ms / double(joins), join_ms / double(joins));
	return 0;
}
