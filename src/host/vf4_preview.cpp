// Game > Customise's preview (vf4_preview.h)
#include "vf4_preview.h"
#include "../naomi2/board.h"
#include "../naomi2/maple.h"
#include "../naomi2/render.h"
#include "../naomi2/romset.h"
#include "../rec/sh4_rec.h"

#include <SDL3/SDL.h>
#include <stdlib.h>   // (__GLIBC__)
#ifdef __GLIBC__
#include <malloc.h>
#endif
#ifdef __APPLE__
#include <pthread.h>
#include <sys/qos.h>
#endif

#include "safe_write.h"
#include <zstd.h>
#include <algorithm>
#include <map>
#include <array>
#include <deque>
#include <set>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace vf4preview {

using namespace naomi2;
using clk = std::chrono::steady_clock;

namespace {
// The way to the select, as tools/scripts/coin-akira.txt (a coin, Start, the cursor to Akira's slot): the same fields
// on every version with this path, the boot being the same each time. The save is made on the select before the pick.
// The first VF4 (cart and disc) boots slower, its attract taking coins from about field 800: all 150 fields later.
constexpr uint32_t COIN_AT = 700, START_AT = 800, RIGHT_AT = 900, UP_AT = 912, SAVE_AT = 930, PICK_AT = 936;
constexpr uint32_t FIRST_VF4_LATER = 150;
// The first VF4's fly-in is ended by its own count (the phase's: the Ready count's word) set to 1 two fields in, not by
// a jump to the entrances: with no start of their own there, a jump leaves the screen white or the fighters not drawn
constexpr uint32_t FIRST_VF4_FLY_IN = 2;
constexpr uint32_t GAVE_UP = 4000;   // (fields past the save with no round by then: the version doesn't go this way)
// The fight's phase while its first round's "Ready" is up: the two fighters standing still in their stance for 2.5 s,
// which the preview shows over and over (the 2D over it not drawn), through its own camera
constexpr uint32_t READY = 9;
// and on the way: the loading (the look's read from its start: a save there serves every look of the same fighter and
// costume), the stage's fly-in (left out: its phase moved on to the entrances'), the entrances (skipped with Start)
constexpr uint32_t LOADING = 0, FLY_IN = 5, ENTRANCES_INIT = 6, ENTRANCES = 7;
constexpr uint32_t CALL_FIELDS = 45;   // (its first fields: the round's call)
// Fields into the loading by which the colours have made all they make (read at its 15th; the costume's textures in
// video RAM done by the 40th, the materials in Elan RAM by the 30th, on Final Tuned's Sarah): a margin past that
constexpr uint32_t MID = 160;   // (the least: later if the loading's own end, measured each load, is)
// (bytes: what colours make differ is 14 KB to 255 in all, for most; or far more, but next to none of it in Elan RAM: the
// textures they recolour, 555 KB of Lau's robe. Anything else, saves out of step. Till 17 Dec the first alone: Lau's and
// Jeffry's every change was tried this way, then loaded whole. And not the second alone: Lei-Fei's shoes' in the first VF4
// moves 18 KB of Elan RAM, right all the same, and loaded whole his robe has swung on and hides them)
constexpr size_t COLOURS_AT_MOST = 256 * 1024, TEXTURES_AT_MOST = 1024 * 1024, TEXTURES_ELAN_AT_MOST = 8 * 1024;
constexpr double FIELD_HZ = 59.76;
constexpr float PI = 3.14159265f;
} // namespace

// A kept state held as the 4 KB pages of it that differ from another's, the select's: the preview's states are that
// one's with a part changed (measured 13 Dec: the loading's 98.6% the same pages, Ready's 72%), and each was a whole
// 88 MB of its own, six of them a board and two boards in Customize. Flat again to be loaded or read.
struct Packed
{
	size_t size = 0;
	std::vector<uint32_t> at;      // (the pages that differ, by number)
	std::vector<u8> pages, tail;   // (those pages; and what's past the last whole page both have)
	bool empty() const { return size == 0; }
	void clear() { size = 0; std::vector<uint32_t>().swap(at); std::vector<u8>().swap(pages); std::vector<u8>().swap(tail); }
	void pack(const std::vector<u8> &flat, const std::vector<u8> &base)
	{
		clear();
		size = flat.size();
		const size_t whole = std::min(flat.size(), base.size()) / 4096;
		for (size_t q = 0; q < whole; q++)
			if (memcmp(&flat[q * 4096], &base[q * 4096], 4096) != 0) at.push_back(uint32_t(q));
		pages.resize(at.size() * 4096);
		for (size_t k = 0; k < at.size(); k++) memcpy(&pages[k * 4096], &flat[size_t(at[k]) * 4096], 4096);
		tail.assign(flat.begin() + ptrdiff_t(whole * 4096), flat.end());
	}
	void unpack(std::vector<u8> &flat, const std::vector<u8> &base) const
	{
		const size_t whole = size - tail.size();
		flat.resize(size);
		memcpy(flat.data(), base.data(), whole);
		for (size_t k = 0; k < at.size(); k++) memcpy(&flat[size_t(at[k]) * 4096], &pages[k * 4096], 4096);
		if (!tail.empty()) memcpy(&flat[whole], tail.data(), tail.size());
	}
};

// The select's save, the same for every board of one version and picture shape: the first to get there boots, the others take
// it, and it's kept, packed, when the last board goes, so Customize opened again doesn't boot (3.5 s on a Mac). Each shape its
// own: the game's 3D is culled to it, in RAM, so a save of another shape's isn't the one this board would have made (the
// fighter's board is the window's shape, the swatches' 4:3). For the program's life: a board's thread may be at it as it quits
// (id: a state's board, in its header: a kept one is no board's)
void no_boards(u8 *state) { memset(state + 8, 0, 4); }
struct Selects
{
	// The loading's save of the fighter last loaded, for the other board: it's after the same one, Customize's two
	struct Load { int fighter = -1, costume = 0; bool vf1 = false; uint32_t at = 0, mid_len = 0; Packed save; };
	// A costume's first fighter's (Impl::Base), its RAM as pages too
	struct Learnt { bool have = false, vf1 = false; int fighter = -1; uint32_t at = 0; Packed save, probe; };
	std::shared_ptr<const Load> load;
	int loading_fighter = -1, loading_costume = 0;   // (a board on its way to one now, and which: only it takes its mark away)
	bool loading_vf1 = false;
	const void *loading_by = nullptr, *booting_by = nullptr;
	Learnt learnt[2];
	std::string file, key;                           // (Preview::keep_file, from the board that has one)
	bool file_due = false, file_tried = false;       // (more to keep than the file has; the file looked at)
	bool from_file = false;                          // (the select held came from the file, not this run's boot)
	std::mutex m;
	std::condition_variable cv;
	std::string zip, booting;        // (the version and shape it's of, "" none yet; and booting to it now, "" none)
	std::weak_ptr<const std::vector<u8>> live;
	std::vector<char> packed;        // (zstd)
	size_t size = 0;
};
// (a vector's memory given back: clear() keeps it)
template <class T> void free_all(std::vector<T> &v) { std::vector<T>().swap(v); }
Selects &selects(const std::string &id)
{
	static std::mutex m;
	static auto *all = new std::map<std::string, std::unique_ptr<Selects>>;
	std::lock_guard<std::mutex> g(m);
	auto &k = (*all)[id];
	if (!k) k = std::make_unique<Selects>();
	return *k;
}
// (the same one: a weak and a strong hold of it)
template <class T> bool same_one(const std::weak_ptr<T> &a, const std::shared_ptr<T> &b) { return b && !a.owner_before(b) && !b.owner_before(a); }

struct Preview::Impl
{
	Preview &p;
	explicit Impl(Preview &pp) : p(pp) {}
	RomSet roms;
	std::unique_ptr<Board> board;
	std::unique_ptr<sh4rec::Rec> rec;
	Renderer ren;
	std::thread th;
	std::mutex m;
	std::condition_variable cv;
	bool quit = false, held = false;
	// asked for
	int want_fighter = 0, want_costume = 0;
	uint64_t want_made = 0;   // (vf4_custom_made_changes as the look was asked for)
	Vf4Look want_look;
	int want_stage = -1;
	uint64_t want_gen = 1, done_gen = 0;
	// shown
	std::vector<uint32_t> pic;
	int pw = 0, ph = 0;
	uint64_t pic_seq = 0;
	// Smooth motion (as the player's: Renderer::blend): a field's in-betweens and its frame, each shown when it's due,
	// 1/k of a field apart (picture() hands them over in order); the buffers handed back for the renderer to draw in.
	// On the GPU a picture isn't waited for: its buffer's filled by the GPU's own thread, which marks it ready (done)
	std::atomic<int> pictures{1};
	const bool test_log = getenv("VF4PLAY_TEST_LOG") != nullptr;
	double render_s = 0, gpu_ms = 0, build_ms = 0;   // (test: the drawing's share)
	struct Due { std::vector<uint32_t> px; int w = 0, h = 0; clk::time_point at; uint64_t tag = 0, gen = 0; float crop = 1; bool ready = false, first = false; std::shared_ptr<void> surf; };
	// (on the window's device: the textures not in use, with their sizes; the one being drawn; the one shown)
	struct Spare { std::shared_ptr<void> s; int w, h; };
	std::vector<Spare> surf_spare;
	std::shared_ptr<void> surf_now, surf_shown;
	std::atomic<bool> front{false};   // (Customize is on the screen: hold(false))
	bool was_front = false;
	uint64_t next_tag = 1;
	// (when the field being run was due: its pictures are shown from 3/4 of a field after, by then drawn, evenly
	// whenever in the field the game happens to draw)
	clk::time_point field_start = clk::now();
	// (a picture now filled in: ready to show, and the request's first kept; under m)
	void filled(Due &d)
	{
		d.ready = true;
		if (d.first && first.empty() && d.gen == done_gen)   // (the request's first picture: only now is it shown, the last one kept till then)
		{
			if (d.surf) first.assign(1, 0);   // (no pixels to keep: that one's made is all that's asked)
			else first = d.px;
			fw = d.w;
			fh = d.h;
			p.state_ = State::showing;
		}
	}
	// (a picture done with: what it was drawn in kept for the next; under m)
	void let_go(Due &d)
	{
		if (d.surf) surf_spare.push_back({std::move(d.surf), d.w, d.h});
		else spare.push_back(std::move(d.px));
	}
	std::deque<Due> due;
	std::vector<uint64_t> early;   // (pictures the GPU finished before they were queued: Due's tag)
	std::vector<std::vector<uint32_t>> spare;
	uint32_t last_whole = 0, last_whole_show = ~0u;   // (the field last drawn whole, and show_from then: in-betweens
	                                                  // only from the field before, never across a jump)
	std::vector<uint32_t> first;   // (first_picture: empty till made)
	int fw = 0, fh = 0;
	std::array<std::array<std::vector<uint8_t>, 4>, VF4_FIGHTERS> lists;   // (items: once a fight's loaded)
	std::array<std::array<std::vector<uint8_t>, 2>, VF4_FIGHTERS> not_on;  // (and those a costume has no model for: vf4_items_not_on)
	std::array<std::vector<uint8_t>, VF4_FIGHTERS> awards;                 // (and those Final Tuned gives itself: vf4_card_awards)
	std::array<std::vector<uint8_t>, VF4_FIGHTERS> sources;                // (and where each comes from: vf4_item_sources)
	bool listed = false;
	// running
	uint32_t field = 0;
	bool field_done = false, draw = false;
	uint32_t show_from = 0;   // (the first field shown after a jump to Ready: the pictures before were made before it)
	uint32_t slots = 0, cursors = 0, ready_count_at = 0, stage_at = 0;
	uint32_t later = 0;   // (the boot's inputs: FIRST_VF4_LATER on the first VF4)
	uint32_t fly_in = 0;   // (fields of the first VF4's fly-in so far)
	uint32_t save_at() const { return SAVE_AT + later; }
	uint32_t pick_at() const { return PICK_AT + later; }
	int stage = -1;   // (the request being shown's)
	// the stage asked for, written each field (the pick sets the game's own, the loading reads it)
	void put_stage()
	{
		if (stage >= 0 && stage_at) { const int32_t v = stage; memcpy(&board->ram[stage_at], &v, 4); }
	}
	std::shared_ptr<const std::vector<u8>> select_held;   // (whole: the others' pages are told from its; every board's the same one)
	const std::vector<u8> &s_select() const { return *select_held; }
	bool take_select(const std::string &zip);      // (true: had, and the board there; false: to be booted to, and given)
	void give_select(const std::string &zip);
	void learnt_to(int c), learnt_from();          // (the costumes' first fighters given to the others and the file, and had from them)
	bool file_read(Selects &k, const std::string &zip);
	void file_write(Selects &k);
	void select_left(const std::string &zip);      // (this board going: packed if it's the last to hold it)
	std::string sel_id;                             // (its version and shape: Selects's)
	void drop_mark();                               // (its own mark of a fighter it's on its way to, taken away)
	Packed s_ready, s_loading;
	// (own colours are written over the game's table in RAM: the words as they were (Board::colour_saved) known again after a
	// save is loaded that has them written over, or a value picked after an own colour stayed that colour)
	std::map<u32, u32> as_made;
	bool load_back(const u8 *p, size_t n)
	{
		as_made.insert(board->colour_saved.begin(), board->colour_saved.end());
		const bool ok = board->load_state(p, n);
		board->colour_saved.clear();
		for (const auto &[a, w] : as_made)
			if (u32 v; size_t(a) + 4 <= board->ram.size() && (memcpy(&v, &board->ram[a], 4), v != w)) board->colour_saved[a] = w;
		return ok;
	}
	void colours_back()   // (before a save other looks, and the other board, start from)
	{
		for (const auto &[a, w] : board->colour_saved) vf4_ram_write(*board, a, &w, 4);
		as_made.insert(board->colour_saved.begin(), board->colour_saved.end());
		board->colour_saved.clear();
	}
	void keep(Packed &k) { std::vector<u8> flat; board->save_state(flat); k.pack(flat, s_select()); }
	void back(const Packed &k) { std::vector<u8> flat; k.unpack(flat, s_select()); load_back(flat.data(), flat.size()); }
	// Another fighter in a costume already loaded: not the way from the pick to the loading again (278 fields: the
	// mode and versus screens), but the costume's first fighter's save at the loading (`save`, at `at`) with what
	// this fighter's pick made otherwise: each byte of main RAM PROBE fields after the pick that differs from the
	// first's then (`probe`), if the first's stayed as it was to the loading. Trusted (`learned`) once it made the
	// second fighter's save there byte for byte; else (`bad`) the whole way each time.
	static constexpr uint32_t PROBE = 4;
	struct Base { Packed save; std::vector<u8> probe; uint32_t at = 0; int fighter = -1; bool vf1 = false, learned = false, bad = false; };
	Base bases[2];
	std::vector<u8> probe;   // (main RAM PROBE fields after the pick, on the whole way)
	bool carry(const Base &b, const std::vector<u8> &ram_then, std::vector<u8> &out) const;
	uint32_t loading_at = 0;
	// The colours alone changed: a save mid_len fields into the loading, by when the colours have made what they make:
	// MID fields, or the loading's end if that's later (most fighters' are made by the 80th field, but not all: Lau's
	// costume A's by about the 100th, his costume B's at the loading's end, past the 130th), and the looks and stage the
	// saves there and at Ready were made with
	uint32_t mid_len = MID;
	std::vector<u8> s_mid;
	uint32_t mid_at = 0;         // (the fields into the loading it's made at: mid_len, or fewer, below)
	// Most fighters' colours are made long before the loading's end (by the 28th field of 160 one part of Akira's, the 44th
	// all four), and a change replayed all of it, 0.28 s. So a way (a part, and from and to which kind of colour: as made, a
	// value or an own one) learns from its first change, done all the way, where its bytes are and the last field they were
	// written in; from then on it stops SETTLED fields past that, those bytes unchanged in the last half of them. Its first
	// CHECKS short ones are done the full way as well and must leave Ready the same byte for byte; else, or still being
	// written, the full way for good. Trusted, every RECHECK-th is checked again (a value of the same kind could write
	// later than those seen). For the costume and items loaded: forgotten with them
	struct Run { bool elan; uint32_t at, n; };
	struct Way { std::vector<Run> where; uint32_t need = 0; int checked = 0, used = 0; bool never = false; };
	std::array<Way, 4 * 9> ways;
	static constexpr int CHECKS = 2, RECHECK = 4;
	// The last few looks' Ready saves of the fighter loaded, the newest first: gone back to at once (an item tried and the
	// one before it, the swatches' same looks seen from another side), not loaded again, 0.45 s. Colours alone aren't kept:
	// they're as quick again
	struct Again { Vf4Look look; int stage; uint32_t field; Packed ready; uint64_t made = 0; };
	uint64_t ready_made = 0;   // (vf4_custom_made_of as the look shown was loaded: a texture's own shift is only read then)
	std::deque<Again> again;
	static constexpr size_t AGAIN = 4;
	static constexpr uint32_t SETTLED = 16;
	Vf4Look mid_look, ready_look;
	int mid_stage = -1, ready_stage = -1;
	uint32_t ready_field = 0;
	// (Ready's save made by the colours' fast way and nothing drawn from it yet: not sure to be a fight that goes on. Lau's
	// Type B in Final Tuned, its first three colours put on together, came to one that never asked for a picture again
	// (24 Dec, in vf4preview every time; the app took the same change well, why isn't known). sure_look: the last look seen drawn)
	bool unsure = false;
	Vf4Look sure_look{};
	uint32_t asked = 0;   // (the pictures the game asked for: Ta::on_render)
	// (a fighter, costume and colour's part, fighter x 8 + costume x 4 + part, whose colour to or from "as made" loads
	// more than colours do: the costume's own texture for "as made", a recoloured copy otherwise, for some fighters)
	std::set<int> from_as_made;
	int loaded_fighter = -1, loaded_costume = -1;   // (s_loading's)
	bool loaded_vf1 = false;
	std::atomic<float> yaw{0}, dist{2.8f}, height{0};   // (camera())
	std::atomic<float> crop{1};   // (the part of the picture to show: aim's)
	float pic_crop = 1;           // (and the newest picture's, handed over with it: under m)
	std::atomic<bool> alone{false};   // (alone())
	std::atomic<int> want_scale{0};   // (detail(): 0 as opened)
	// (a PC that can't keep the pace: the in-betweens go first, then the detail, down to 2x; tried again the next time
	// it's looked at)
	int most_pictures = 4, most_scale = 12;
	int sharp_pictures = 0, sharp_scale = 0, well = 0, tries = 0;   // (what they were before it got lighter, 0 not lighter; the counts in a row on time since; the times tried as before this visit)
	std::atomic<uint32_t> shown_fields{0};   // (fields())
	std::atomic<bool> want_tap{false};   // (tap())
	std::atomic<float> side{0};                           // (across())
	int shape = SHAPE_4_3;
	// Final Tuned asks Normal or Challenge after the pick, on a screen of its own whose number is Ready's (9): P there,
	// and only then on to the fight
	bool mode_screen = false;

	void run_field(uint32_t buttons)
	{
#ifndef __APPLE__
		// (looked at: as any other work, not below it all. Lowest for good, it gave way to whatever else the PC did while
		// it was all there was to see; unseen, booting or held, it still does)
		if (const bool f = front.load(std::memory_order_relaxed); f != was_front)
		{
			was_front = f;
			SDL_SetCurrentThreadPriority(f ? SDL_THREAD_PRIORITY_NORMAL : SDL_THREAD_PRIORITY_LOW);
		}
#endif
		board->maple.buttons[0] = buttons;
		board->maple.buttons[1] = 0;
		field_done = false;
		const bool soft = gentle.load(std::memory_order_relaxed);
		const auto from = soft ? clk::now() : clk::time_point{};
		while (!field_done) board->cpu.run();
		// (beside a game being played: twice as long left to it as this field took. Flat out, a tester's i7-3770 had the
		// game at 8 fields a second beside this board, rc4)
		if (soft) std::this_thread::sleep_for(std::min<clk::duration>(2 * (clk::now() - from), std::chrono::milliseconds(200)));
	}
	std::atomic<bool> gentle{false};   // (Preview::gently)
	// the fight's phase: 5 the stage's fly-in, 6 and 7 the entrances, 8 a round's start, 9 its "Ready", 10 the fight
	uint32_t phase() const { return vf4_fight_phase(*board); }   // (Evolution's numbers on every version)
	// the camera round player 1 (where the stage starts them: on most at x -1 facing along x, floor at 4, though some
	// start them higher up, the other way round or along z: the views below are in player 1's own frame, forward
	// toward player 2): yaw 0 from the side, 90 from in front, distance, height
	static constexpr int HIDE_LAG = 1;
	decltype(Renderer::hide_near) hide_was[4] = {};
	int hide_n = 0;
	void aim()
	{
		float p1[3] = {-1, 4, 0}, p2[3] = {1, 4, 0};
		if (!vf4_fighter_pos(*board, 0, p1) || !vf4_fighter_pos(*board, 1, p2)) p1[0] = -1, p1[1] = 4, p1[2] = 0, p2[0] = 1, p2[1] = 4, p2[2] = 0;
		float fx = p2[0] - p1[0], fz = p2[2] - p1[2];
		const float apart = std::sqrt(fx * fx + fz * fz);
		if (apart < 0.1f) fx = 1, fz = 0;
		else fx /= apart, fz /= apart;
		// (player 1's frame to the world's: forward (1, 0) to (fx, fz), (0, 1) to (-fz, fx))
		auto world_x = [&](float bx, float bz) { return p1[0] + bx * fx - bz * fz; };
		auto world_z = [&](float bx, float bz) { return p1[2] + bx * fz + bz * fx; };
		const float a = yaw.load() * PI / 180, r = dist.load(), h = height.load();
		// (the fighter off the middle: eye and point looked at moved together, along the view's right, (cos a, 0,
		// -sin a), by the half-width seen at their distance: a 45° view, as wide as the shape)
		const float s = -side.load() * r * std::tan(22.5f * PI / 180) * shape_aspect(shape);
		const float rx = std::cos(a) * s, rz = -std::sin(a) * s;
		// (the point looked at: 0.76 above their floor. At the 2.8 the picture starts from, a 45° view shows 1.16 above
		// and below it, so the floor's 0.4 above the picture's foot, the shoes clear of Customize's hints along the
		// bottom, and Wolf's head and the tallest hats still inside the top. Only Final Tuned keeps the heights it's
		// given: the earlier versions set the point looked at a unit above the floor themselves, every field (the first
		// VF4 the eye too), so there the view's made wider, to 0.5 a unit away each way from 0.414, the picture reaching
		// the same 0.4 below the floor, and crop() tells Customize to show only its lower 0.83: the same framing)
		const std::vector<uint8_t> &rom = board->cart.rom;
		const bool tuned = board->cart.gdrom && rom.size() >= 0x138 && memcmp(&rom[0x134], "BHX", 3) == 0;
		// (from r away the 45° view spans 0.76 +- r tan 22.5 over the floor; the point looked at 1 up instead, the view's
		// half-height tan 22.5 + 0.24 / r reaches the same foot, and its lower tan 22.5 / half is the same view: 0.5 and
		// 0.83 at 2.8)
		const float half = tuned ? std::tan(22.5f * PI / 180) : std::tan(22.5f * PI / 180) + 0.24f / std::max(r, 0.5f);
		crop = tuned ? 1 : std::tan(22.5f * PI / 180) / half;
		const float y = p1[1] + (tuned ? 0.76f : 1);
		const float at[3] = {world_x(rx, rz), y, world_z(rx, rz)};
		const float eye[3] = {world_x(rx + r * std::sin(a), rz + r * std::cos(a)), y + h, world_z(rx + r * std::sin(a), rz + r * std::cos(a))};
		vf4_camera_hold(*board, true);   // (the round's own sweep left out: the eye stays ours all through the field)
		vf4_camera_set(*board, eye, at, 2 * std::atan(half) * 180 / PI);
		// the opponent left out of the picture: at a round's start they stand `apart` (2 on most stages) ahead of player
		// 1, so in view space (d cos a, -r + d sin a) across the floor (and as far again the other way as the camera's
		// moved); within 1 of there
		const float dd = apart < 0.1f ? 2.0f : apart;
		// (test, VF4PREVIEW_NOHIDE=1: nothing left out, to see what the hiding takes)
		static const bool no_hide = getenv("VF4PREVIEW_NOHIDE") != nullptr;
		// (and player 1, at (-s, -r): their shadows told apart. The picture a field draws is the game's from the camera
		// of HIDE_LAG fields before: the place worked out for this camera is kept, and the one from then used; with this
		// field's own, turning fast (30 degrees a field and more) showed the opponent, a field out of place)
		static const int lag = getenv("VF4PREVIEW_HIDE_LAG") ? std::clamp(atoi(getenv("VF4PREVIEW_HIDE_LAG")), 0, 3) : HIDE_LAG;
		for (int i = 3; i > 0; i--) hide_was[i] = hide_was[i - 1];
		hide_was[0] = {!no_hide, dd * std::cos(a) - s, -r + dd * std::sin(a), 1.0f, -s, -r, alone.load()};
		if (hide_n < 4) hide_n++;
		ren.hide_near = hide_was[std::min(lag, hide_n - 1)];
		ren.backdrop_at = side.load();
	}
	void loop(const std::string &zip);
	bool load(const std::string &zip, std::string &error);
	void learn(int c, int fighter, bool vf1);
	std::string error;   // (load's, for error())
};

Preview::Preview() : d(std::make_unique<Impl>(*this)) {}

Preview::~Preview()
{
	{
		std::lock_guard<std::mutex> g(d->m);
		d->quit = true;
	}
	d->cv.notify_all();
	if (getenv("VF4_TEST_GPU_END")) fprintf(stderr, "preview end: told\n");
	// (a board whose thread doesn't end is said, once, where the wait itself would say nothing: the freeze after
	// Customize on Windows was this join, never returning, 14 Dec)
	const auto joined = std::make_shared<std::atomic<bool>>(false);
	if (d->th.joinable())
		std::thread([joined] {
			for (int tenths = 0; tenths < 100 && !joined->load(); tenths++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
			if (!joined->load()) { fprintf(stderr, "preview end: the board's thread hasn't ended after 10 s (stuck: whatever waits for it freezes too)\n"); fflush(stderr); }
		}).detach();
	if (d->th.joinable()) d->th.join();
	joined->store(true);
	if (getenv("VF4_TEST_GPU_END")) fprintf(stderr, "preview end: its thread joined\n");
#ifdef __GLIBC__
	// (Linux: what a board held, freed here, stayed the program's: glibc keeps a thread's freed memory for that thread's
	// heap, and each board is a new thread. Six visits to Customize took rc5 to 7.4 GB and an 8 GB machine ended the
	// program, 15 Dec; the Mac and Windows give it back themselves. VF4PLAY_NO_HEAP_TRIM=1: kept, as before)
	if (!getenv("VF4PLAY_NO_HEAP_TRIM"))
	{
		d.reset();
		malloc_trim(0);
	}
#endif
}

// Loads the version and makes the board ready to run (on the preview's own thread: a disc's image takes seconds)
bool Preview::Impl::load(const std::string &zip, std::string &error)
{
	Impl &x = *this;
	if (!x.roms.load(zip)) { error = x.roms.error; return false; }
	x.board = std::make_unique<Board>(x.roms.bios, x.roms.serial, x.roms.eeprom);
	if (!x.board->cart.load(zip)) { error = x.board->cart.error; return false; }
	if (x.roms.fit_region(x.board->cart.rom)) x.board->bios = x.roms.bios;
	x.board->reset();
	if (!vf4_custom_supported(*x.board) || !vf4_select_at(*x.board, x.slots, x.cursors) || !vf4_fight_phase_known(*x.board))
	{
		error = "no preview for this version";
		return false;
	}
	x.ready_count_at = vf4_ready_count_at(*x.board);
	x.stage_at = vf4_stage_at(*x.board);
	x.mode_screen = x.board->cart.rom.size() >= 0x138 && memcmp(&x.board->cart.rom[0x134], "BHX", 4) == 0;
	x.later = x.board->cart.rom.size() >= 0x138 && memcmp(&x.board->cart.rom[0x134], "BDM", 4) == 0 ? FIRST_VF4_LATER : 0;
	const std::string set = zip.substr(zip.find_last_of("/\\") + 1, zip.size() - zip.find_last_of("/\\") - 5);
	const sh4rec::Map *map = sh4rec::disc_map(set);
	x.rec = std::make_unique<sh4rec::Rec>(map ? *map : sh4rec::vf4_map);
	if (x.board->cart.rom.size() >= 0x424) { uint32_t e; memcpy(&e, &x.board->cart.rom[0x420], 4); x.rec->game_entry = e; }
	x.board->cpu.rec = x.rec.get();
	x.board->on_field = [&x] {
		vf4_network_patch(*x.board);   // (as the player's board: the same way through the boot and to the select)
		vf4_card_patch(*x.board);
		vf4_region_patch(*x.board);   // (as the player's: the Evo disc plays as Japanese)
		x.ren.widescreen_patched = vf4_shape_patch(*x.board, x.shape);   // (the 3D as wide as the picture)
		x.field++;
		x.field_done = true;
		x.board->cpu.stop();
	};
	x.ren.scale = p.scale;
	x.shape = p.shape;
	x.ren.shape = p.shape;
	x.ren.gpu = p.gpu;
	// (tests: VF4PLAY_TEST_PREVIEW_SDLGPU=1: a board's pictures drawn through SDL's GPU API on a Mac too, a device of its own, as Windows' and Linux's are)
	if (getenv("VF4PLAY_TEST_PREVIEW_SDLGPU")) x.ren.sdl_gpu = true;
	if (p.gpu_device && p.make_surface && p.texture_of && p.gpu)
	{
		x.ren.gpu_device = p.gpu_device;
		x.ren.target_for = [&x](int w, int h) -> void * {
			std::shared_ptr<void> s;
			{
				std::lock_guard<std::mutex> g(x.m);
				for (auto it = x.surf_spare.begin(); it != x.surf_spare.end();)   // (one nobody holds any more; another size's let go)
					if (it->w != w || it->h != h) it = x.surf_spare.erase(it);
					else if (!s && it->s.use_count() == 1) s = std::move(it->s), it = x.surf_spare.erase(it);
					else ++it;
			}
			if (!s) s = x.p.make_surface(w, h);
			x.surf_now = s;
			return s ? x.p.texture_of(s.get()) : nullptr;
		};
	}
	x.ren.hide_2d = true;   // (the round's name, Ready, the bars: only the 3D)
	x.ren.async = true;     // (on the GPU: not waited for, as the player's drawing)
	x.ren.defer = true;
	x.ren.done = [&x](uint64_t t) {   // (the GPU's thread)
		std::lock_guard<std::mutex> g(x.m);
		for (Due &d : x.due)
			if (d.tag == t) { x.filled(d); return; }
		x.early.push_back(t);   // (drawn before it was queued: filled as it is)
	};
	x.board->ta.capture = true;
	x.board->ta.on_render = [&x](const Ta::Frame &f) {
		x.asked++;
		if (!x.draw || x.phase() != READY) return;   // (the fight's first field, before the loop goes back: not shown)
		if (x.field < x.show_from) return;   // (made before the jump: the game's camera, with its 2D)
		// Smooth motion: k - 1 in-betweens from the frame before (only the field before's, drawn whole since the last
		// jump), then the frame; a render to a texture once, with nothing to show
		const bool rtt = (f.pvr[0x60 / 4] & 0x1000000) != 0;
		const bool follows = x.last_whole_show == x.show_from && x.field == x.last_whole + 1;
		const int k = rtt || !follows ? 1 : std::clamp(x.pictures.load(), 1, x.most_pictures);
		const auto shown_from = x.field_start + std::chrono::nanoseconds((long long)(0.75e9 / FIELD_HZ));
		const auto step = std::chrono::nanoseconds((long long)(1e9 / FIELD_HZ / k));
		for (int i = 1; i <= k; i++)
		{
			x.ren.blend = i == k ? 1.f : float(i) / float(k);
			const uint64_t tag = x.ren.tag = x.next_tag++;
			const auto r0 = clk::now();
			x.ren.recolours = x.board->recolours;   // (own hair and eye colours: recolour.h)
			// (test, VF4PREVIEW_DUMP=DIR: every picture, the in-betweens too, written as DIR/pNNNNNN_iOFk.ppm, each waited for)
			static const char *dump = getenv("VF4PREVIEW_DUMP");
			if (dump) x.ren.async = x.ren.defer = false;
			x.ren.render(f, x.board->vram.data(), x.board->eram.data());
			// (test, VF4PLAY_TEST_PREVIEW_SLOW=MS: each picture that much longer for each step of its detail)
			static const double slow = getenv("VF4PLAY_TEST_PREVIEW_SLOW") ? atof(getenv("VF4PLAY_TEST_PREVIEW_SLOW")) : 0;
			// (MS:S: for the first S seconds of it only, a slow spell that passes)
			static const double slow_for = [] { const char *e = getenv("VF4PLAY_TEST_PREVIEW_SLOW"); const char *c = e ? strchr(e, ':') : nullptr; return c ? atof(c + 1) : 1e9; }();
			static const auto slow_from = clk::now();
			if (slow > 0 && x.p.looked_at && std::chrono::duration<double>(clk::now() - slow_from).count() < slow_for) std::this_thread::sleep_for(std::chrono::microseconds((long long)(slow * 1e3 * x.ren.scale)));
			if (dump && !x.ren.last_rtt)
			{
				static uint32_t dn = 0;
				char name[512];
				snprintf(name, sizeof name, "%s/p%06u_%dof%d.ppm", dump, dn++, i, k);
				if (FILE *fp = fopen(name, "wb"))
				{
					const int w = x.ren.width, h = x.ren.height;
					fprintf(fp, "P6\n%d %d\n255\n", w, h);
					std::vector<uint8_t> rgb(size_t(w) * h * 3);
					for (size_t q = 0; q < size_t(w) * h; q++)
						rgb[3 * q] = x.ren.image[q] & 255, rgb[3 * q + 1] = x.ren.image[q] >> 8 & 255, rgb[3 * q + 2] = x.ren.image[q] >> 16 & 255;
					fwrite(rgb.data(), 1, rgb.size(), fp);
					fclose(fp);
				}
			}
			x.render_s += std::chrono::duration<double>(clk::now() - r0).count();
			x.gpu_ms += x.ren.stats.gpu_ms, x.build_ms += x.ren.stats.build_ms;
			if (x.ren.last_rtt) return;
			std::lock_guard<std::mutex> g(x.m);
			Due d;
			d.w = x.ren.width;
			d.h = x.ren.height;
			d.at = shown_from + step * (i - 1);
			d.tag = tag;
			d.gen = x.done_gen;
			d.crop = x.crop.load();   // (the camera it was drawn from)
			d.first = i == k && x.first.empty();
			if (x.ren.last_target) d.surf = std::move(x.surf_now);
			else
			{
				if (!x.spare.empty()) { d.px = std::move(x.spare.back()); x.spare.pop_back(); }
				d.px.swap(x.ren.image);   // (handed over, not copied, the GPU's thread filling it if async: the renderer draws next into the spare)
				x.ren.image.resize(d.px.size());
			}
			x.due.push_back(std::move(d));
			if (!x.ren.last_async) x.filled(x.due.back());   // (the CPU's: ready now)
			else if (const auto e = std::find(x.early.begin(), x.early.end(), tag); e != x.early.end()) x.early.erase(e), x.filled(x.due.back());
			if (x.early.size() > 64) x.early.erase(x.early.begin(), x.early.end() - 32);
			// (not asked for: four kept, two fields' at the most pictures a field Customize asks for. Eight were, each a
			// picture at full detail, 69 MB: the swatches' board, whose pictures nobody takes, held half a GB of them)
			while (x.due.size() > 4 && x.due.front().ready) { x.let_go(x.due.front()); x.due.pop_front(); }
			while (x.spare.size() > 2) x.spare.pop_back();
		}
		x.last_whole = x.field;
		x.last_whole_show = x.show_from;
	};
	return true;
}

bool Preview::open(const std::string &zip, std::string &)
{
	Impl &x = *d;
	state_ = State::booting;
	x.th = std::thread([&x, zip] {
		background_priority();
		std::string err;
		if (!x.load(zip, err))
		{
			{
				std::lock_guard<std::mutex> g(x.m);
				x.error = err;
			}
			fprintf(stderr, "preview: none (%s)\n", err.c_str());
			x.p.state_ = State::failed;
			return;
		}
		x.sel_id = zip + "|shape " + std::to_string(x.shape);
		x.loop(x.sel_id);
		x.select_left(x.sel_id);
		if (getenv("VF4_TEST_GPU_END")) fprintf(stderr, "preview end: its loop left\n");
		x.ren.drain();   // (nothing left for the GPU's thread to fill)
		if (getenv("VF4_TEST_GPU_END")) fprintf(stderr, "preview end: drained\n");
		// (tests: VF4PLAY_TEST_NO_THREAD_END=1: left to the thread's own end, as rc4: the Windows Customize check's canary,
		// which must then find a board that never ends)
		if (!getenv("VF4PLAY_TEST_NO_THREAD_END")) naomi2::Renderer::thread_end();   // (its lighting helpers, before the thread ends: elan_geom.cpp)
		if (getenv("VF4_TEST_GPU_END")) fprintf(stderr, "preview end: helpers ended\n");
	});
	return true;
}

std::string Preview::error() const
{
	std::lock_guard<std::mutex> g(d->m);
	return d->error;
}

uint64_t Preview::want(int fighter, int costume, const Vf4Look &look)
{
	uint64_t gen;
	{
		std::lock_guard<std::mutex> g(d->m);
		// (a look with colours of the player's own: again once the colours as made they're worked out from have come)
		const bool own = look.rgb[0] || look.rgb[1] || look.rgb[2] || look.rgb[3] || look.hair_rgb || look.eye_rgb;
		const uint64_t made = naomi2::vf4_custom_made_changes();
		if (fighter == d->want_fighter && costume == d->want_costume && look == d->want_look && d->done_gen && (!own || made == d->want_made)) return d->want_gen;
		d->want_fighter = fighter;
		d->want_costume = costume;
		d->want_look = look;
		d->want_made = made;
		gen = ++d->want_gen;
	}
	d->cv.notify_all();
	return gen;
}

uint64_t Preview::stage(int number)
{
	uint64_t gen;
	{
		std::lock_guard<std::mutex> g(d->m);
		if (number == d->want_stage) return d->want_gen;
		d->want_stage = number;
		gen = ++d->want_gen;
	}
	d->cv.notify_all();
	return gen;
}

std::vector<uint8_t> Preview::items_not_on(int fighter, int costume)
{
	std::lock_guard<std::mutex> g(d->m);
	if (!d->listed || fighter < 0 || fighter >= VF4_FIGHTERS || costume < 0 || costume > 1) return {};
	return d->not_on[fighter][costume];
}

std::vector<uint8_t> Preview::items(int fighter, int place)
{
	std::lock_guard<std::mutex> g(d->m);
	if (!d->listed || fighter < 0 || fighter >= VF4_FIGHTERS || place < 0 || place > 3) return {};
	return d->lists[fighter][place];
}

std::vector<uint8_t> Preview::awards(int fighter)
{
	std::lock_guard<std::mutex> g(d->m);
	if (!d->listed || fighter < 0 || fighter >= VF4_FIGHTERS) return {};
	return d->awards[fighter];
}

std::vector<uint8_t> Preview::sources(int fighter)
{
	std::lock_guard<std::mutex> g(d->m);
	if (!d->listed || fighter < 0 || fighter >= VF4_FIGHTERS) return {};
	return d->sources[fighter];
}

void Preview::hold(bool on)
{
	{
		std::lock_guard<std::mutex> g(d->m);
		if (d->held == on) return;
		d->held = on;
		d->front = !on && looked_at;
	}
	d->cv.notify_all();
}

float Preview::crop() const
{
	std::lock_guard<std::mutex> g(d->m);
	return d->pic_crop;
}

uint32_t Preview::fields() const { return d->shown_fields.load(std::memory_order_relaxed); }
void Preview::alone(bool on) { d->alone = on; }
void Preview::detail(int scale) { d->want_scale = std::clamp(scale, 1, 12); }
void Preview::gently(bool on) { d->gentle.store(on, std::memory_order_relaxed); }

void Preview::tap(bool on)
{
	d->want_tap = on;
	if (!on) d->ren.untap();
}

std::unordered_map<uint64_t, naomi2::TappedTex> Preview::tapped() { return d->ren.tapped(); }

void Preview::untap() { d->ren.untap(); }

void Preview::across(float x) { d->side = x; }

void Preview::camera(float yaw, float distance, float height)
{
	d->yaw = yaw;
	d->dist = distance;
	d->height = height;
}

bool Preview::first_picture(std::vector<uint32_t> &px, int &w, int &h)
{
	std::lock_guard<std::mutex> g(d->m);
	if (d->first.empty()) return false;
	px = d->first;
	w = d->fw;
	h = d->fh;
	return true;
}

bool Preview::first_picture_of(uint64_t gen, std::vector<uint32_t> &px, int &w, int &h)
{
	std::lock_guard<std::mutex> g(d->m);
	if (d->done_gen != gen || d->want_gen != gen || d->first.empty()) return false;
	px = d->first;
	w = d->fw;
	h = d->fh;
	return true;
}

void Preview::pictures(int k) { d->pictures = std::clamp(k, 1, 4); }

bool Preview::picture(std::vector<uint32_t> &px, int &w, int &h, uint64_t &seq, std::shared_ptr<void> *surf)
{
	std::lock_guard<std::mutex> g(d->m);
	// (the next picture, one a call and in order, once it's due or nearly, the screen's refreshes and the fields not
	// lined up: a quarter of a field early is fine; more than two due, behind, the older let go)
	const auto now = clk::now(), early = now + std::chrono::nanoseconds((long long)(0.25e9 / FIELD_HZ));
	auto take = [&] {
		if (!d->pic.empty()) d->spare.push_back(std::move(d->pic)), d->pic.clear();
		if (d->surf_shown) d->surf_spare.push_back({std::move(d->surf_shown), d->pw, d->ph});
		d->pic = std::move(d->due.front().px);
		d->surf_shown = std::move(d->due.front().surf);
		d->pw = d->due.front().w;
		d->ph = d->due.front().h;
		d->pic_crop = d->due.front().crop;
		d->pic_seq++;
		d->due.pop_front();
	};
	while (d->due.size() > 2 && d->due[2].ready && d->due[2].at <= now) take();
	if (!d->due.empty() && d->due.front().ready && d->due.front().at <= early) take();
	if (d->pic_seq == seq || (d->pic.empty() && !d->surf_shown)) return false;
	if (surf) *surf = d->surf_shown;
	if (!d->surf_shown) px = d->pic;
	w = d->pw;
	h = d->ph;
	seq = d->pic_seq;
	return true;
}

// The costume's first fighter's save at the loading, made another's: each byte of main RAM another pick left
// different PROBE fields after it (ram_then) put in, if the first's was the same at the loading as then; false if
// one wasn't, or far too many differ (the way's not alike)
bool Preview::Impl::carry(const Base &b, const std::vector<u8> &ram_then, std::vector<u8> &out) const
{
	const size_t H = Board::STATE_HEADER;
	if (ram_then.size() != b.probe.size() || b.save.size < H + ram_then.size()) return false;
	b.save.unpack(out, s_select());
	size_t n = 0;
	for (size_t q = 0; q < ram_then.size(); q += 4096)
	{
		const size_t m = std::min<size_t>(4096, ram_then.size() - q);
		if (!memcmp(&ram_then[q], &b.probe[q], m)) continue;
		for (size_t i = q; i < q + m; i++)
			if (ram_then[i] != b.probe[i])
			{
				if (out[H + i] != b.probe[i] || ++n > 65536) return false;   // (out's is the save's still: each byte written once, after it's read)
				out[H + i] = ram_then[i];
			}
	}
	return true;
}

// The whole way's save at the loading (s_loading): the costume's first kept (Base), and the second checked against
// what carry() makes of the first
void Preview::Impl::learn(int c, int fighter, bool vf1)
{
	Base &b = bases[c];
	if (b.learned || b.bad || probe.size() != board->ram.size()) return;
	if (b.save.empty())
	{
		b.save = s_loading, b.probe = std::move(probe), b.at = loading_at, b.fighter = fighter, b.vf1 = vf1;
		probe.clear();
		return;
	}
	if (fighter == b.fighter || vf1 != b.vf1) return;
	const size_t H = Board::STATE_HEADER;
	std::vector<u8> made, now;
	b.bad = loading_at != b.at || s_loading.size != b.save.size || !carry(b, probe, made);
	if (!b.bad)
	{
		s_loading.unpack(now, s_select());
		b.bad = memcmp(made.data() + H, now.data() + H, made.size() - H) != 0;
	}
	b.learned = !b.bad;
	if (b.learned) learnt_to(c);
	if (b.bad) b.save.clear(), b.probe.clear(), b.probe.shrink_to_fit();
	probe.clear();
	probe.shrink_to_fit();
}

bool Preview::Impl::take_select(const std::string &zip)
{
	Selects &k = selects(sel_id);
	std::unique_lock<std::mutex> lk(k.m);
	if (!p.keep_file.empty()) k.file = p.keep_file, k.key = p.keep_key;
	for (;;)
	{
		if (k.zip == zip)
		{
			if ((select_held = k.live.lock())) break;
			if (!k.packed.empty())
			{
				auto flat = std::make_shared<std::vector<u8>>(k.size);
				const bool ok = ZSTD_decompress(flat->data(), k.size, k.packed.data(), k.packed.size()) == k.size;
				free_all(k.packed);   // (packed again when the last board goes: not held twice meanwhile)
				if (ok) { k.live = select_held = std::move(flat); break; }
			}
		}
		if (k.booting.empty() && !k.file_tried && k.zip.empty() && !k.file.empty())
		{
			k.file_tried = true;
			if (file_read(k, zip)) continue;
		}
		if (k.booting.empty()) { k.booting = zip, k.booting_by = this; return false; }
		k.cv.wait_for(lk, std::chrono::milliseconds(50));
		std::lock_guard<std::mutex> g(m);
		if (quit) return true;   // (select_held empty: loop() ends)
	}
	lk.unlock();
	if (!board->load_state(select_held->data(), select_held->size()))
	{
		// (not this board's kind of save after all: forgotten, the file too, and booted as if there were none)
		fprintf(stderr, "preview: the select's save not taken: booted instead\n");
		lk.lock();
		if (same_one(k.live, select_held)) k.zip.clear(), k.live.reset(), free_all(k.packed), k.load.reset();
		for (auto &l : k.learnt) l = {};
		if (!k.file.empty()) remove(k.file.c_str());
		select_held.reset();
		board->reset();
		field = 0;
		lk.unlock();
		return take_select(zip);   // (from the top: booted by this one, or another's boot taken; never this save again)
	}
	rec->resume_game();        // (the game's own program in RAM from here, as a match's state taken: wide_view.cpp)
	rec->ensure(board->cpu);
	field = save_at();
	learnt_from();
	return true;
}

void Preview::Impl::give_select(const std::string &zip)
{
	auto flat = std::make_shared<std::vector<u8>>();
	board->save_state(*flat);
	no_boards(flat->data());   // (every board's, and the file's)
	select_held = flat;
	Selects &k = selects(sel_id);
	std::lock_guard<std::mutex> g(k.m);
	k.zip = zip, k.live = select_held, k.from_file = false;
	free_all(k.packed);
	if (k.booting_by == this) k.booting.clear(), k.booting_by = nullptr;
	k.load.reset();
	for (auto &l : k.learnt) l = {};
	k.file_due = true;
	k.cv.notify_all();
}

void Preview::Impl::select_left(const std::string &zip)
{
	Selects &k = selects(sel_id);
	std::lock_guard<std::mutex> g(k.m);
	if (k.loading_by == this) k.loading_fighter = -1, k.loading_by = nullptr;
	if (k.booting_by == this) k.booting.clear(), k.booting_by = nullptr;   // (left as it booted: the next one boots)
	k.cv.notify_all();
	if (!select_held) return;
	const bool live = same_one(k.live, select_held);
	if (live && k.packed.empty() && select_held.use_count() == 1)
	{
		const auto t0 = clk::now();
		std::vector<char> z(ZSTD_compressBound(select_held->size()));
		ZSTD_CCtx *cc = ZSTD_createCCtx();
		ZSTD_CCtx_setParameter(cc, ZSTD_c_compressionLevel, 1), ZSTD_CCtx_setParameter(cc, ZSTD_c_checksumFlag, 1);
		const size_t n = ZSTD_compress2(cc, z.data(), z.size(), select_held->data(), select_held->size());
		ZSTD_freeCCtx(cc);
		if (!ZSTD_isError(n)) k.size = select_held->size(), k.packed.assign(z.begin(), z.begin() + ptrdiff_t(n));
		if (test_log) fprintf(stderr, "(test) the select's save kept: %.1f MB of %.1f, %.2f s\n", double(n) / 1e6, double(select_held->size()) / 1e6, std::chrono::duration<double>(clk::now() - t0).count());
	}
	if (live && k.file_due && !k.packed.empty() && select_held.use_count() == 1) file_write(k);
	select_held.reset();
}

void Preview::Impl::drop_mark()
{
	Selects &k = selects(sel_id);
	std::lock_guard<std::mutex> g(k.m);
	if (k.loading_by == this) k.loading_fighter = -1, k.loading_by = nullptr, k.cv.notify_all();
}

void Preview::Impl::learnt_to(int c)
{
	const Base &b = bases[c];
	const size_t H = Board::STATE_HEADER;
	const std::vector<u8> was(s_select().begin() + ptrdiff_t(H), s_select().begin() + ptrdiff_t(H + b.probe.size()));
	Selects::Learnt l;
	l.have = true, l.vf1 = b.vf1, l.fighter = b.fighter, l.at = b.at, l.save = b.save;
	l.probe.pack(b.probe, was);
	Selects &k = selects(sel_id);
	std::lock_guard<std::mutex> g(k.m);
	if (!same_one(k.live, select_held) || k.learnt[c].have) return;
	k.learnt[c] = std::move(l), k.file_due = true;
}

void Preview::Impl::learnt_from()
{
	Selects::Learnt l[2];
	{
		Selects &k = selects(sel_id);
		std::lock_guard<std::mutex> g(k.m);
		for (int c = 0; c < 2; c++) l[c] = k.learnt[c];
	}
	const size_t H = Board::STATE_HEADER;
	std::vector<u8> was;
	for (int c = 0; c < 2; c++)
	{
		if (!l[c].have) continue;
		if (was.empty()) was.assign(s_select().begin() + ptrdiff_t(H), s_select().begin() + ptrdiff_t(H + board->ram.size()));
		Base &b = bases[c];
		b.save = std::move(l[c].save), l[c].probe.unpack(b.probe, was);
		b.at = l[c].at, b.fighter = l[c].fighter, b.vf1 = l[c].vf1, b.learned = true, b.bad = false;
	}
}

// The file: a line of what it's for, its sizes, then the select's save and the costumes' first fighters', each packed (zstd,
// with its check). Anything amiss in it: booted as if there were none, and made again
namespace {
constexpr char FILE_MAGIC[8] = {'V', 'F', '4', 'S', 'E', 'L', '0', '1'};
void put(std::vector<char> &o, const void *p, size_t n) { o.insert(o.end(), (const char *)p, (const char *)p + n); }
void put_packed(std::vector<char> &o, const Packed &k)
{
	const uint64_t n[4] = {k.size, k.at.size(), k.pages.size(), k.tail.size()};
	put(o, n, sizeof n);
	put(o, k.at.data(), k.at.size() * 4), put(o, k.pages.data(), k.pages.size()), put(o, k.tail.data(), k.tail.size());
}
struct Cursor
{
	const std::vector<char> &v;
	size_t at = 0;
	bool get(void *p, size_t n) { if (n > v.size() - at) return false; memcpy(p, v.data() + at, n); at += n; return true; }
	// (one of `size` bytes, unpacked over a base of `base`: its whole pages all within both, each in it once)
	bool packed(Packed &k, size_t size, size_t base)
	{
		uint64_t n[4];
		if (!get(n, sizeof n) || n[0] != size || n[3] > size || (n[0] - n[3]) % 4096 || n[0] - n[3] > base || n[1] > (n[0] - n[3]) / 4096 || n[2] != n[1] * 4096) return false;
		if (n[1] * 4 + n[2] + n[3] > v.size() - at) return false;   // (the bytes there before any's made room for)
		k.size = size_t(n[0]), k.at.resize(size_t(n[1])), k.pages.resize(size_t(n[2])), k.tail.resize(size_t(n[3]));
		if (!get(k.at.data(), k.at.size() * 4) || !get(k.pages.data(), k.pages.size()) || !get(k.tail.data(), k.tail.size())) return false;
		const size_t whole = (k.size - k.tail.size()) / 4096;
		for (size_t i = 0; i < k.at.size(); i++)
			if (k.at[i] >= whole || (i && k.at[i] <= k.at[i - 1])) return false;   // (in order, as pack() makes them)
		return true;
	}
};
} // namespace

bool Preview::Impl::file_read(Selects &k, const std::string &zip)
{
	const size_t fixed = board->fixed_state_size();
	FILE *f = fopen(k.file.c_str(), "rb");
	if (!f) return false;
	std::vector<char> v;
	char buf[65536];
	// (never more than a select's twice: a file that's grown wrong isn't read into memory whole)
	for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0 && v.size() <= fixed * 2;) v.insert(v.end(), buf, buf + n);
	fclose(f);
	if (v.size() > fixed * 2) return false;
	Cursor c{v};
	char magic[8];
	uint64_t n[4];   // (the key's, the select's whole, it packed, the rest's packed)
	if (!c.get(magic, 8) || memcmp(magic, FILE_MAGIC, 8) || !c.get(n, sizeof n) || n[0] > 8192) return false;
	std::string key(size_t(n[0]), '\0');
	if (!c.get(key.data(), key.size()) || key != k.key + "|" + zip || n[2] > v.size() || n[3] > v.size() || c.at + n[2] + n[3] != v.size()) return false;
	if (n[1] < fixed || n[1] > fixed * 2 || ZSTD_getFrameContentSize(v.data() + c.at, size_t(n[2])) != n[1]) return false;
	auto flat = std::make_shared<std::vector<u8>>(size_t(n[1]));
	if (ZSTD_decompress(flat->data(), flat->size(), v.data() + c.at, size_t(n[2])) != flat->size()) return false;
	std::vector<char> rest;
	{
		const unsigned long long whole = ZSTD_getFrameContentSize(v.data() + c.at + n[2], size_t(n[3]));
		if (whole > (256ull << 20)) return false;   // (or not known, or no frame)
		rest.resize(size_t(whole));
		if (ZSTD_decompress(rest.data(), rest.size(), v.data() + c.at + n[2], size_t(n[3])) != rest.size()) return false;
	}
	Selects::Learnt l[2];
	Cursor r{rest};
	for (auto &x : l)
	{
		int32_t w[4];
		if (!r.get(w, sizeof w)) return false;
		if (!(x.have = w[0] != 0)) continue;
		x.vf1 = w[1] != 0, x.fighter = w[2], x.at = uint32_t(w[3]);
		uint64_t size;
		if (x.fighter < 0 || x.fighter >= VF4_FIGHTERS || x.at > save_at() + GAVE_UP) return false;
		if (!r.get(&size, 8) || size < fixed || size > fixed * 2 || !r.packed(x.save, size_t(size), size_t(n[1])) || !r.packed(x.probe, board->ram.size(), board->ram.size())) return false;
	}
	k.zip = zip, k.live = select_held = flat, k.file_due = false, k.from_file = true;
	k.size = flat->size();
	free_all(k.packed);   // (packed again when the last board goes, as a booted one's)
	for (int i = 0; i < 2; i++) k.learnt[i] = std::move(l[i]);
	fprintf(stderr, "customize: the start kept from before, %.1f MB\n", double(v.size()) / 1e6);
	return true;
}

void Preview::Impl::file_write(Selects &k)
{
	if (k.file.empty()) return;
	k.file_due = false;
	std::vector<char> rest;
	for (auto &x : k.learnt)
	{
		const int32_t w[4] = {x.have, x.vf1, x.fighter, int32_t(x.at)};
		put(rest, w, sizeof w);
		if (!x.have) continue;
		if (!x.save.at.empty() && x.save.at[0] == 0) no_boards(x.save.pages.data());
		const uint64_t size = x.save.size;
		put(rest, &size, 8), put_packed(rest, x.save), put_packed(rest, x.probe);
	}
	std::vector<char> z(ZSTD_compressBound(rest.size()));
	ZSTD_CCtx *cc = ZSTD_createCCtx();
	ZSTD_CCtx_setParameter(cc, ZSTD_c_compressionLevel, 1), ZSTD_CCtx_setParameter(cc, ZSTD_c_checksumFlag, 1);
	const size_t zn = ZSTD_compress2(cc, z.data(), z.size(), rest.data(), rest.size());
	ZSTD_freeCCtx(cc);
	const std::string tmp = k.file + ".new";
	FILE *f = ZSTD_isError(zn) ? nullptr : fopen(tmp.c_str(), "wb");
	if (!f) return;
	const std::string key = k.key + "|" + k.zip;   // (the build and files, and the version and shape it's of)
	const uint64_t n[4] = {key.size(), k.size, k.packed.size(), zn};
	fwrite(FILE_MAGIC, 1, 8, f), fwrite(n, 1, sizeof n, f), fwrite(key.data(), 1, key.size(), f);
	fwrite(k.packed.data(), 1, k.packed.size(), f), fwrite(z.data(), 1, zn, f);
	const bool ok = close_and_replace(f, tmp, k.file);
	fprintf(stderr, "customize: the start kept for the next time, %.1f MB%s\n", double(k.packed.size() + zn) / 1e6, ok ? "" : " (not written)");
}

void Preview::Impl::loop(const std::string &zip)
{
	// The boot to the select, unseen and as fast as it goes, then the save
	const auto boot_t0 = clk::now();
	const bool had = take_select(zip);
	if (had && !select_held) return;   // (quit while waiting)
	while (field < save_at())
	{
		{
			std::lock_guard<std::mutex> g(m);
			if (quit) return;
		}
		uint32_t b = 0;
		const uint32_t at = field - std::min(field, later);   // (the field as the path's numbers count it)
		if (field >= later)
		{
			if (at >= COIN_AT && at <= COIN_AT + 5) b |= NAOMI_COIN;
			if (at >= START_AT && at <= START_AT + 6) b |= NAOMI_START;
			if (at >= RIGHT_AT && at <= RIGHT_AT + 3) b |= NAOMI_RIGHT;
			if (at >= UP_AT && at <= UP_AT + 3) b |= NAOMI_UP;
		}
		run_field(b);
	}
	if (!had) give_select(zip);
	if (test_log) fprintf(stderr, "(test) %s: at the select in %.2f s\n", p.looked_at ? "preview" : "swatches", std::chrono::duration<double>(clk::now() - boot_t0).count());
	for (;;)
	{
		int fighter, costume;
		Vf4Look look;
		uint64_t gen;
		{
			std::unique_lock<std::mutex> g(m);
			cv.wait(g, [&] { return quit || want_gen != done_gen; });
			if (quit) return;
			fighter = want_fighter;
			costume = want_costume;
			look = want_look;
			stage = want_stage;
			gen = done_gen = want_gen;
			first.clear();   // (with the request taken: first_picture_of never sees the last look's)
		}
		p.state_ = State::loading;
		std::array<Vf4Look, VF4_FIGHTERS> looks{};
		if (fighter >= 0 && fighter < VF4_FIGHTERS) looks[fighter] = look;
		// From the select: the fighter under the cursor, the pick, the fight's loading and the entrances, unseen and
		// as fast as it goes, to the first round's Ready. The same fighter and costume again (only the look changed):
		// from the save made as the loading began, the look not read before it.
		const bool same = !s_loading.empty() && fighter == loaded_fighter && costume == loaded_costume && look.vf1 == loaded_vf1;   // (the VF1 model chosen at the pick)
		// Only the colours changed (the same fighter, costume, items, hair, eyes and stage as the picture shown): from
		// the loading's save to MID fields in with the new colours, what differs there from a save made at MID with the
		// shown ones (the recoloured textures in video RAM, the materials in Elan RAM: about 30 KB) is copied into the
		// Ready save, and on from that: the rest of the loading and the round's call not replayed (about 0.2 s, not
		// 1.3). The save at MID comes from a replay from the loading's save, as the new colours' run does (the first
		// run, from the select, isn't in step with them byte for byte); none yet: made first, with the shown colours.
		// (own hair and eye colours: the game's told value 1, the rest's the renderer's, recolour.h)
		auto colourless = [](Vf4Look l) { for (uint8_t &c : l.colour) c = 0; for (uint32_t &c : l.rgb) c = 0; if (l.hair_rgb) l.hair = 1; if (l.eye_rgb) l.eye = 1; l.hair_rgb = l.eye_rgb = 0; return l; };
		auto made_up = [](const Vf4Look &l, int k) { return l.colour[k] != 0 || l.rgb[k] != 0; };   // (an own colour: value 1's place)
		bool fast = same && mid_len >= MID && !s_ready.empty() && ready_stage == stage && colourless(look) == colourless(ready_look);
		for (int k = 0; k < 4 && fast; k++)   // (a colour to or from "as made" that's known to make more than colours)
			if (made_up(look, k) != made_up(ready_look, k) && from_as_made.count(fighter * 8 + costume * 4 + k)) fast = false;
		const uint64_t made_now = vf4_custom_made_of(fighter, costume);
		const bool own = look.rgb[0] || look.rgb[1] || look.rgb[2] || look.rgb[3];
		const bool stale = own && look == ready_look && ready_made != made_now;   // (its swatches come since: loaded again, not gone back to)
		if (stale) fast = false;
		draw = false;
		const bool others = same && !s_ready.empty() && !(colourless(look) == colourless(ready_look) && ready_stage == stage);   // (the shown one to be kept)
		if (const auto k = std::find_if(again.begin(), again.end(), [&](const Again &a) { return a.look == look && a.stage == stage && (!own || a.made == made_now); });
		    same && mid_len >= MID && (k != again.end() || (!s_ready.empty() && look == ready_look && stage == ready_stage && !stale)))
		{
			if (k != again.end() && !(look == ready_look && stage == ready_stage && !s_ready.empty()))
			{
				Again a = std::move(*k);
				again.erase(k);
				if (others && !unsure) again.push_front({ready_look, ready_stage, ready_field, std::move(s_ready), ready_made}), ways = {};
				s_ready = std::move(a.ready), ready_field = a.field, ready_look = look, ready_stage = stage, ready_made = a.made;
				unsure = false;
			}
			back(s_ready);
			field = ready_field;
			if (test_log) fprintf(stderr, "(test) %s: a look gone back to\n", p.looked_at ? "preview" : "swatches");
			fast = true;
		}
		else
		{
		if (others && !unsure) again.push_front({ready_look, ready_stage, ready_field, std::move(s_ready), ready_made});
		if (others) s_ready.clear();
		while (again.size() > AGAIN) again.pop_back();
		const auto fast_t0 = clk::now();
		double fast_ms[4] = {};
		auto lap = [&](int i) { fast_ms[i] = std::chrono::duration<double, std::milli>(clk::now() - fast_t0).count(); };
		if (fast)
		{
			// What a run with the new look leaves different, `len` fields into the loading, from one with the look shown: the
			// bytes copied into Ready's save (as rc8, at mid_len; shorter where it's been seen to give the same)
			struct Delta { std::vector<Run> runs; std::vector<u8> bytes; size_t vram = 0, elan = 0; uint32_t len = 0; };
			std::vector<u32> marks;          // (the last replay's: each field's Board::mark)
			std::vector<uint32_t> last_of;   // (and the last field each watched run changed in; 0 none)
			uint32_t last_written = 0;       // (the latest of them)
			auto replay = [&](const Vf4Look &l, uint32_t len, const std::vector<Run> *watch) {
				std::array<Vf4Look, VF4_FIGHTERS> ls{};
				ls[size_t(fighter)] = l;
				back(s_loading);
				marks.clear();
				last_of.assign(watch ? watch->size() : 0, 0);
				last_written = 0;
				std::vector<u8> now, was;
				auto read = [&](std::vector<u8> &out) {
					out.clear();
					for (const Run &q : *watch) { const u8 *at = (q.elan ? board->eram : board->vram).data() + q.at; out.insert(out.end(), at, at + q.n); }
				};
				if (watch) read(was);
				for (field = loading_at; field < loading_at + len;)
				{
					vf4_custom_patch(*board, ls.data());
					put_stage();
					marks.push_back(board->mark());
					run_field(0);
					if (!watch) continue;
					read(now);
					if (now == was) continue;
					last_written = field - loading_at;
					size_t at = 0;
					for (size_t i = 0; i < watch->size(); at += (*watch)[i++].n)
						if (memcmp(&now[at], &was[at], (*watch)[i].n)) last_of[i] = last_written;
					was.swap(now);
				}
			};
			bool at_end = true;   // (the board where the last replay left it: not once same_in_ready's been back to Ready)
			const size_t vram_in = Board::STATE_HEADER + board->ram.size() + board->aram.size(), eram_in = vram_in + board->vram.size();
			auto delta = [&](uint32_t len, const std::vector<Run> *watch, Delta &d) {
				if (s_mid.empty() || mid_look != ready_look || mid_stage != stage || mid_at != len)   // (the look shown's save there)
				{
					replay(ready_look, len, nullptr);
					board->save_state(s_mid);
					mid_look = ready_look, mid_stage = stage, mid_at = len;
				}
				replay(look, len, watch);
				at_end = true;
				d = Delta{};
				d.len = len;
				auto collect = [&](const std::vector<u8> &now, const u8 *was, bool elan) {
					for (size_t q = 0; q < now.size(); q += 4096)
					{
						if (!memcmp(&now[q], was + q, 4096)) continue;
						for (size_t i = q, end = q + 4096; i < end;)
						{
							if (now[i] == was[i]) { i++; continue; }
							size_t j = i;
							while (j < end && now[j] != was[j]) j++;
							d.runs.push_back({elan, uint32_t(i), uint32_t(j - i)});
							d.bytes.insert(d.bytes.end(), now.begin() + ptrdiff_t(i), now.begin() + ptrdiff_t(j));
							(elan ? d.elan : d.vram) += j - i;
							i = j;
						}
					}
				};
				collect(board->vram, s_mid.data() + vram_in, false);
				collect(board->eram, s_mid.data() + eram_in, true);
			};
			// (two Deltas the same in Ready: each put in a copy of its video and Elan RAM)
			auto same_in_ready = [&](const Delta &x, const Delta &y) {
				at_end = false;
				back(s_ready);
				std::vector<u8> vx = board->vram, ex = board->eram, vy = board->vram, ey = board->eram;
				auto put = [](const Delta &d, std::vector<u8> &v, std::vector<u8> &e) {
					size_t at = 0;
					for (const Run &r : d.runs) { memcpy((r.elan ? e : v).data() + r.at, d.bytes.data() + at, r.n); at += r.n; }
				};
				put(x, vx, ex), put(y, vy, ey);
				return vx == vy && ex == ey;
			};
			auto sorted = [](std::vector<Run> &v) {
				std::sort(v.begin(), v.end(), [](const Run &a, const Run &b) { return a.elan != b.elan ? a.elan < b.elan : a.at != b.at ? a.at < b.at : a.n < b.n; });
				v.erase(std::unique(v.begin(), v.end(), [](const Run &a, const Run &b) { return a.elan == b.elan && a.at == b.at && a.n == b.n; }), v.end());
			};
			// the ways this change takes: each part changed, from and to which kind of colour (as made, a value, an own one)
			auto kind = [](const Vf4Look &l, int k) { return l.rgb[k] ? 2 : l.colour[k] ? 1 : 0; };
			std::vector<int> mine;
			for (int k = 0; k < 4; k++)
				if (look.colour[k] != ready_look.colour[k] || look.rgb[k] != ready_look.rgb[k]) mine.push_back(k * 9 + kind(ready_look, k) * 3 + kind(look, k));
			bool known = !mine.empty(), trusted = true;
			uint32_t len = 0;
			std::vector<Run> watched;
			for (int w : mine)
			{
				const Way &x = ways[size_t(w)];
				known = known && !x.never && x.need && x.need < mid_len;
				trusted = trusted && x.checked >= CHECKS;
				len = std::max(len, x.need);
				watched.insert(watched.end(), x.where.begin(), x.where.end());
			}
			sorted(watched);
			bool recheck = false;
			if (known && trusted)
				for (int w : mine) recheck = ++ways[size_t(w)].used % RECHECK == 0 || recheck;
			auto never = [&](const char *why) {
				for (int w : mine) ways[size_t(w)].never = true;
				if (test_log) fprintf(stderr, "(test) colours alone: the short way not for parts %d..: %s\n", mine.empty() ? -1 : mine[0], why);
			};
			Delta d;
			bool done = false;
			if (known)
			{
				delta(len, &watched, d);
				if (last_written + SETTLED / 2 > len) never("still being written");   // (then the full way, below)
				else if (trusted && !recheck) done = true;
				else
				{
					// (not yet seen to give the same as the full way, CHECKS times, or due again: both, and the full way's taken)
					Delta full;
					delta(mid_len, nullptr, full);
					if (same_in_ready(d, full)) { for (int w : mine) ways[size_t(w)].checked++; }
					else never("not the same as the full way");
					d = std::move(full);
					done = true;
				}
			}
			if (!done)
			{
				// the full way; and what it says of where and by when this change's bytes are written, for the next time
				const bool refine = !mine.empty() && std::all_of(mine.begin(), mine.end(), [&](int w) { return !ways[size_t(w)].never && ways[size_t(w)].need >= mid_len; });
				delta(mid_len, refine ? &watched : nullptr, d);
				for (int w : mine)
				{
					Way &x = ways[size_t(w)];
					if (x.never || (x.need && !refine) || d.runs.empty()) continue;
					if (!refine)   // (by the pages written: when each was last, among the fields' marks)
					{
						uint32_t by = 0;
						for (const Run &q : d.runs)
							for (uint32_t o = q.at & ~4095u; o < q.at + q.n; o += 4096)
							{
								const u32 g = q.elan ? board->eram_page_at(o) : board->vram_page_at(o);
								by = std::max(by, uint32_t(std::upper_bound(marks.begin(), marks.end(), g - 1) - marks.begin()));
							}
						x.where = d.runs, x.need = by + SETTLED;   // (past the loading's end: watched byte by byte next time)
					}
					else   // (by the bytes: those that go on changing to its end, a light's, left out; none left, never)
					{
						std::vector<Run> still;
						uint32_t by = 0;
						for (size_t i = 0; i < watched.size(); i++)
							if (last_of[i] && last_of[i] + 4 <= mid_len) still.push_back(watched[i]), by = std::max(by, last_of[i]);
						if (still.empty() || by + SETTLED >= mid_len) x.never = true;
						else x.where = std::move(still), x.need = by + SETTLED;
					}
					if (test_log) fprintf(stderr, "(test) colours alone: way %d %s\n", w, x.never ? "never short" : ("by field " + std::to_string(x.need)).c_str());
				}
			}
			const bool too_much = d.vram + d.elan > COLOURS_AT_MOST && (d.vram > TEXTURES_AT_MOST || d.elan > TEXTURES_ELAN_AT_MOST);
			if (too_much)   // (far more than colours make: the full way instead, and remembered)
			{
				if (test_log) fprintf(stderr, "(test) colours alone: too much differs, video %zu, Elan %zu\n", d.vram, d.elan);
				// (the part it's known of: with several to or from "as made" at once it could be any of them. All marked, Lei-Fei's
				// shoes' picture came the full way while the plain look's hadn't, his robe further on in its swing, and their
				// colour was lost)
				int which = -1, many = 0;
				for (int k = 0; k < 4; k++)
					if (made_up(look, k) != made_up(ready_look, k)) which = k, many++;
				if (many == 1) from_as_made.insert(fighter * 8 + costume * 4 + which);
				fast = false;
			}
			else
			{
				// (the board's at the new look's end of the last replay: its save there, for the next change)
				if (at_end && d.len == mid_at) board->save_state(s_mid), mid_look = look;
				else s_mid.clear();
				back(s_ready);
				size_t at = 0;
				for (const Run &r : d.runs)
				{
					if (r.elan) board->poke_eram(r.at, d.bytes.data() + at, r.n);
					else board->poke_vram(r.at, d.bytes.data() + at, r.n);
					at += r.n;
				}
				keep(s_ready);
				field = ready_field;
				if (!unsure) sure_look = ready_look;
				unsure = true;
				ready_look = look;
				lap(3);
				if (test_log) fprintf(stderr, "(test) colours alone: %.0f ms, %u fields%s\n", fast_ms[3], d.len, d.len < mid_len ? ", the short way" : "");
			}
		}
		if (!fast)
		{
			const auto way_t0 = clk::now();
			ways = {};
			// (another fighter or costume: Ready's save is the one before's, not this one's. Kept, and this loading cut short by
			// the next request, that one was taken for the same fighter's with only a look to change: the one before shown
			// again, or this one's colours put into their save, a weave of one's textures on the other till another was loaded
			// (issue 31, Pai's arms, 23 Dec))
			if (!same) again.clear(), s_ready.clear();
			Base &base = bases[costume ? 1 : 0];
			bool short_way = !same && base.learned && base.vf1 == look.vf1;
			bool changed = false, had_load = false;
			// (the other board's loading of the same fighter taken, waited for if it's on its way there now)
			auto theirs = [&]() -> std::shared_ptr<const Selects::Load> {
				Selects &k = selects(sel_id);
				std::unique_lock<std::mutex> lk(k.m);
				for (int i = 0; i < 300; i++)
				{
					if (!same_one(k.live, select_held)) return nullptr;
					if (k.load && k.load->fighter == fighter && k.load->costume == costume && k.load->vf1 == look.vf1) return k.load;
					// (none on its way there, or this board's own mark left from a request it didn't finish: this one marks it)
					if (k.loading_by == this || k.loading_by == nullptr || k.loading_fighter != fighter || k.loading_costume != costume || k.loading_vf1 != look.vf1)
					{
						if (k.loading_by == this || k.loading_by == nullptr)
							k.loading_fighter = fighter, k.loading_costume = costume, k.loading_vf1 = look.vf1, k.loading_by = this;
						return nullptr;
					}
					k.cv.wait_for(lk, std::chrono::milliseconds(10));
					std::lock_guard<std::mutex> g(m);
					if (quit || want_gen != gen) return nullptr;
				}
				return nullptr;
			};
			if (const auto l = same ? nullptr : theirs())
			{
				s_loading = l->save;
				back(s_loading);
				keep(s_loading);   // (made this board's own: the next back() puts back only the pages written since, not all 88 MB compared)
				field = loading_at = l->at;
				mid_len = l->mid_len;
				s_mid.clear();
				loaded_fighter = fighter, loaded_costume = costume, loaded_vf1 = look.vf1;
				short_way = had_load = true;
			}
			if (short_way && !had_load)
			{
				// the pick, and PROBE fields past it: the bytes it sets read, and put in the costume's save at the loading
				load_back(s_select().data(), s_select().size());
				for (field = save_at(); field < pick_at() + PROBE;)
				{
					uint8_t *r = board->ram.data();
					r[slots + 12u * r[cursors] + 1] = uint8_t(fighter);
					vf4_custom_patch(*board, looks.data());
					run_field(field >= pick_at() && field <= pick_at() + 3 ? NAOMI_BTN0 | (costume ? NAOMI_START : 0) : 0);
				}
				std::vector<u8> made;
				colours_back();
				short_way = carry(base, board->ram, made);
				if (short_way)
				{
					load_back(made.data(), made.size());
					field = loading_at = base.at;
					keep(s_loading);
					s_mid.clear();
					mid_len = 0;
					loaded_fighter = fighter;
					loaded_costume = costume;
					loaded_vf1 = look.vf1;
				}
			}
			if (short_way) {}
			else if (same) back(s_loading), field = loading_at;
			else load_back(s_select().data(), s_select().size()), field = save_at(), s_loading.clear(), s_mid.clear();
			const bool from_loading = same || short_way;
			bool past_mode = !mode_screen || from_loading, on_mode = false;   // (the save's made past it)
			while (phase() != READY || field < pick_at() + 10 || !past_mode)
			{
				{
					std::lock_guard<std::mutex> g(m);
					if (quit) return;
					changed = want_gen != gen;
				}
				if (changed || field > save_at() + GAVE_UP) break;
				if (from_loading && mid_len >= MID && field == loading_at + mid_len)   // (the save there, for the colours' fast way next time)
				{
					board->save_state(s_mid);
					mid_look = look;
					mid_stage = stage;
					mid_at = mid_len;
				}
				if (field <= pick_at() + 8)
				{
					uint8_t *r = board->ram.data();
					r[slots + 12u * r[cursors] + 1] = uint8_t(fighter);
				}
				const bool picked = field > pick_at() + 10;
				if (picked && !past_mode)
				{
					if (phase() == READY) on_mode = true;
					else if (on_mode) past_mode = true;   // (Normal taken: the fight's own count from here)
				}
				if (picked && past_mode && !s_loading.empty() && field > loading_at && phase() != LOADING && mid_len == 0)
				{
					mid_len = std::max(MID, field - loading_at);   // (the loading done: the colours' save is made there)
					auto l = std::make_shared<Selects::Load>();
					l->fighter = fighter, l->costume = costume, l->vf1 = look.vf1, l->at = loading_at, l->mid_len = mid_len, l->save = s_loading;
					Selects &k = selects(sel_id);
					std::lock_guard<std::mutex> g(k.m);
					if (same_one(k.live, select_held)) k.load = std::move(l);
					if (k.loading_by == this) k.loading_fighter = -1, k.loading_by = nullptr;
					k.cv.notify_all();
				}
				if (picked && past_mode && s_loading.empty() && phase() == LOADING)   // (the pick made: the save the next look starts from)
				{
					colours_back();
					keep(s_loading);
					loading_at = field;
					learn(costume ? 1 : 0, fighter, look.vf1);
					mid_len = 0;   // (its end not seen yet)
					loaded_fighter = fighter;
					loaded_costume = costume;
					loaded_vf1 = look.vf1;
				}
				if (picked && past_mode && phase() == FLY_IN)   // (the stage's fly-in left out: straight on to the entrances)
				{
					if (!later) vf4_fight_phase_set(*board, ENTRANCES_INIT);
					else if (++fly_in == FIRST_VF4_FLY_IN && ready_count_at)   // (the first VF4: its own end of it, soon)
					{
						const int32_t one = 1;
						memcpy(&board->ram[ready_count_at], &one, 4);
					}
				}
				if (phase() != FLY_IN) fly_in = 0;
				vf4_custom_patch(*board, looks.data());
				if (picked) put_stage();
				uint32_t b = 0;
				if (field >= pick_at() && field <= pick_at() + 3) b = NAOMI_BTN0 | (costume ? NAOMI_START : 0);   // (costume B is P with Start held)
				if (picked && past_mode && phase() == ENTRANCES) b = NAOMI_START;   // (Start, pressed as they begin, skips them, as in the arcade)
				if (on_mode && !past_mode && field % 8 < 4) b = NAOMI_BTN0;   // (Normal, the one first under the cursor)
				run_field(b);
				if (!from_loading && field == pick_at() + PROBE && !bases[costume ? 1 : 0].learned && !bases[costume ? 1 : 0].bad) colours_back(), probe = board->ram;
			}
			if (changed) { drop_mark(); continue; }
			if (field > save_at() + GAVE_UP)   // (a kept start that doesn't go this way: not used again; this run's own boot isn't blamed)
			{
				Selects &k = selects(sel_id);
				std::lock_guard<std::mutex> g(k.m);
				if (k.loading_by == this) k.loading_fighter = -1, k.loading_by = nullptr;
				if (k.from_file && same_one(k.live, select_held))
				{
					k.zip.clear(), free_all(k.packed), k.live.reset(), k.load.reset(), k.from_file = false;
					for (auto &l : k.learnt) l = {};
					if (!k.file.empty()) remove(k.file.c_str());
				}
			}
			if (field > save_at() + GAVE_UP) { p.state_ = State::failed; s_loading.clear(); s_mid.clear(); continue; }
			// (past the round's call, "Round 1" flown in big over it: a picture the HUD's hiding leaves, being most of it)
			for (const uint32_t call_over = field + CALL_FIELDS; field < call_over && phase() == READY;)
			{
				vf4_custom_patch(*board, looks.data());
				put_stage();
				aim();
				run_field(0);
			}
			keep(s_ready);
			if (getenv("VF4_TEST_STATE_SHARE"))   // (tests: what the kept states hold now, as pages of their own)
				fprintf(stderr, "states: a whole one %zu pages; Ready's own %zu, the loading's %zu, the costumes' firsts' %zu and %zu\n", s_select().size() / 4096,
				        s_ready.at.size(), s_loading.at.size(), bases[0].save.at.size(), bases[1].save.at.size());
			if (test_log)
				fprintf(stderr, "(test) %s: to Ready%s in %.2f s\n", p.looked_at ? "preview" : "swatches", had_load ? " from the other board's loading" : short_way ? " the short way" : same ? " from the loading" : "",
				        std::chrono::duration<double>(clk::now() - way_t0).count());
			ready_field = field;
			ready_look = look;
			ready_made = made_now;
			ready_stage = stage;
			unsure = false;
		}
		}
		if (!listed)
		{
			std::array<std::array<std::vector<uint8_t>, 4>, VF4_FIGHTERS> l;
			std::array<std::vector<uint8_t>, VF4_FIGHTERS> aw, so;
			std::array<std::array<std::vector<uint8_t>, 2>, VF4_FIGHTERS> no;
			for (int f = 0; f < VF4_FIGHTERS; f++)
			{
				for (int k = 0; k < 4; k++) l[f][k] = vf4_custom_items(*board, f, k);
				for (int k = 0; k < 2; k++) no[f][k] = vf4_items_not_on(*board, f, k);
				aw[f] = vf4_card_awards(*board, f, false);   // (one player alone: the treasure's left to a win)
				so[f] = vf4_item_sources(*board, f);
			}
			std::lock_guard<std::mutex> g(m);
			lists = std::move(l);
			not_on = std::move(no);
			awards = std::move(aw);
			sources = std::move(so);
			listed = true;
		}
		// Ready, at the game's own pace, over and over till something changes, through the camera asked for
		const uint32_t ready_at = field;
		const uint32_t asked_from = asked;
		uint32_t unasked = 0;   // (fields run since with no picture asked for)
		draw = true;
		show_from = field + 6;
		auto next = clk::now();
		clk::time_point paced_from = next;
		int paced = -1, behind = 0;   // (the fields since paced_from, -1: not counted yet; the counts in a row that were behind)
		static const bool scale_fixed = getenv("VF4PLAY_PREVIEW_SCALE") != nullptr;   // (a test's own, left as set)
		for (;;)
		{
			{
				std::unique_lock<std::mutex> g(m);
				if (held)
				{
					most_pictures = 4, most_scale = 12, paced = -1, behind = 0;
					sharp_pictures = sharp_scale = well = tries = 0;
					cv.wait(g, [&] { return quit || !held || want_gen != gen; });
					next = clk::now();
				}
				if (quit) return;
				if (want_gen != gen) break;
			}
			// (the round's Ready held, its count kept from running out: the stance goes on as the game animates it, no
			// loop back to a save and no jump in the pose; only if the fight starts after all, back to the save)
			if (ready_count_at && phase() == READY)
			{
				const int32_t hold = 60;
				memcpy(&board->ram[ready_count_at], &hold, 4);
			}
			if (phase() != READY)
			{
				back(s_ready);
				field = ready_at;
				show_from = field + 6;
			}
			vf4_custom_patch(*board, looks.data());
			put_stage();
			// (test, VF4PREVIEW_SPIN=D: the camera turned D degrees more each field, as Customize's dragged round)
			static const float spin = getenv("VF4PREVIEW_SPIN") ? (float)atof(getenv("VF4PREVIEW_SPIN")) : 0.f;
			if (spin != 0) yaw = yaw.load() + spin;
			aim();
			if (const int sc = std::min(want_scale.load() ? want_scale.load() : p.scale, most_scale); sc != ren.scale) ren.scale = sc;   // (detail(): the next picture drawn so)
			ren.tap = want_tap.load();
			const auto run_from = clk::now();
			field_start = next;
			run_field(0);
			if (test_log)   // (test: the fields a second and the time a field takes, its pictures drawn, every 2 s)
			{
				static thread_local clk::time_point since = clk::now();   // (a board's own: the preview's and the swatches' both run this)
				static thread_local int n = 0;
				static thread_local double busy = 0;
				n++, busy += std::chrono::duration<double>(clk::now() - run_from).count();
				if (const double s = std::chrono::duration<double>(clk::now() - since).count(); s >= 2)
				{
					fprintf(stderr, "(test) %s: %.1f fields a second, %.1f ms a field, drawing %.1f (build %.1f, gpu %.1f) at %dx\n", p.looked_at ? "preview" : "swatches", n / s, busy / n * 1e3,
					        render_s / n * 1e3, build_ms / n, gpu_ms / n, ren.scale);
					since = clk::now(), n = 0, busy = 0, render_s = 0, build_ms = 0, gpu_ms = 0;
				}
			}
			if (unsure)
			{
				if (asked != asked_from) unsure = false;
				else if (++unasked >= 30)   // (the fast way's fight stands still: this look the full way, and its parts from now on)
				{
					if (test_log) fprintf(stderr, "(test) colours alone: no picture came of it, the full way\n");
					for (int k = 0; k < 4; k++)
						if (made_up(look, k) != made_up(sure_look, k)) from_as_made.insert(fighter * 8 + costume * 4 + k);
					unsure = false;
					s_ready.clear(), s_mid.clear();
					std::lock_guard<std::mutex> g(m);
					if (want_gen == gen) done_gen = gen - 1;   // (taken again)
					break;
				}
			}
			shown_fields.fetch_add(1, std::memory_order_relaxed);
			if (field <= show_from || p.unpaced) { next = clk::now(); continue; }   // (the fields before the first picture: as fast as they go)
			// (a second and a half of fields over 1/20 longer than it should be, three times in a row: one step lighter, then
			// one more each time it still is. Once alone is the first pictures' shaders being made, or the swatches' board booting)
			if (p.looked_at && !scale_fixed)
			{
				if (paced < 0) paced = 0, paced_from = clk::now();
				else if (++paced == 90)
				{
					if (std::chrono::duration<double>(clk::now() - paced_from).count() <= 90 / FIELD_HZ * 1.05)
					{
						// (lighter, and on time for 9 s: as it was again, twice a visit at most. An item's loading had it lighter
						// on a PC that keeps up well, blurred till Customize was left (a tester, rc8))
						behind = 0;
						if (sharp_scale && ++well >= 6 && tries < 2)
						{
							most_pictures = sharp_pictures, most_scale = sharp_scale;
							sharp_pictures = sharp_scale = well = 0, tries++;
							fprintf(stderr, "customize: the fighter drawn as sharp as before again\n");
						}
					}
					else if (well = 0; ++behind >= 3 && (ren.scale > 2 || std::min(pictures.load(), most_pictures) > 1))
					{
						if (!sharp_scale) sharp_pictures = most_pictures, sharp_scale = most_scale;
						if (std::min(pictures.load(), most_pictures) > 1) most_pictures = 1;
						else most_scale = std::max(2, ren.scale * 2 / 3);
						fprintf(stderr, "customize: behind, the fighter drawn lighter: %d picture(s) a field, %dx at most\n", most_pictures, most_scale);
						if (test_log) fprintf(stderr, "(test) preview: behind, now at most %d a field and %dx\n", most_pictures, most_scale);
					}
					paced = 0, paced_from = clk::now();
				}
			}
			next += std::chrono::nanoseconds((long long)(1e9 / FIELD_HZ));
			std::this_thread::sleep_until(next);
			if (clk::now() - next > std::chrono::milliseconds(100)) next = clk::now();   // (far behind: no catching up)
		}
		draw = false;
	}
}

void background_priority()
{
#ifdef __APPLE__
	pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0);   // (below the game's interactive, on the performance cores: utility's took the preview 3.3 s to ready, not 2)
#else
	SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
#endif
}

} // namespace vf4preview
