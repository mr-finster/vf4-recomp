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

#include <algorithm>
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
constexpr size_t COLOURS_AT_MOST = 256 * 1024;   // (bytes: what colours make differ is 14-31 KB; more, saves out of step)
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
	std::vector<u8> s_select;      // (whole: the others' pages are told from its)
	Packed s_ready, s_loading;
	void keep(Packed &k) { std::vector<u8> flat; board->save_state(flat); k.pack(flat, s_select); }
	void back(const Packed &k) { std::vector<u8> flat; k.unpack(flat, s_select); board->load_state(flat.data(), flat.size()); }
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
	Vf4Look mid_look, ready_look;
	int mid_stage = -1, ready_stage = -1;
	uint32_t ready_field = 0;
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
		while (!field_done) board->cpu.run();
	}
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
	void loop();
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
			if (slow > 0 && x.p.looked_at) std::this_thread::sleep_for(std::chrono::microseconds((long long)(slow * 1e3 * x.ren.scale)));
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
		x.loop();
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

void Preview::alone(bool on) { d->alone = on; }
void Preview::detail(int scale) { d->want_scale = std::clamp(scale, 1, 12); }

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
	b.save.unpack(out, s_select);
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
		s_loading.unpack(now, s_select);
		b.bad = memcmp(made.data() + H, now.data() + H, made.size() - H) != 0;
	}
	b.learned = !b.bad;
	if (b.bad) b.save.clear(), b.probe.clear(), b.probe.shrink_to_fit();
	probe.clear();
	probe.shrink_to_fit();
}

void Preview::Impl::loop()
{
	// The boot to the select, unseen and as fast as it goes, then the save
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
	board->save_state(s_select);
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
		draw = false;
		if (fast)
		{
			// (from the loading's save to MID: as the replay below does there, the look written and the stage)
			auto to_mid = [&](const Vf4Look &l) {
				std::array<Vf4Look, VF4_FIGHTERS> ls{};
				ls[size_t(fighter)] = l;
				back(s_loading);
				for (field = loading_at; field < loading_at + mid_len; )
				{
					vf4_custom_patch(*board, ls.data());
					put_stage();
					run_field(0);
				}
			};
			// the bytes the new colours made differently, against MID's save (its memories whole, at their places in it)
			struct Run { bool elan; uint32_t at, n; };
			std::vector<Run> runs;
			std::vector<u8> bytes;
			auto collect = [&](const std::vector<u8> &now, const u8 *was, bool elan) {
				for (size_t q = 0; q < now.size(); q += 4096)
				{
					if (!memcmp(&now[q], was + q, 4096)) continue;
					for (size_t i = q, end = q + 4096; i < end;)
					{
						if (now[i] == was[i]) { i++; continue; }
						size_t j = i;
						while (j < end && now[j] != was[j]) j++;
						runs.push_back({elan, uint32_t(i), uint32_t(j - i)});
						bytes.insert(bytes.end(), now.begin() + ptrdiff_t(i), now.begin() + ptrdiff_t(j));
						i = j;
					}
				}
			};
			const size_t vram_in = Board::STATE_HEADER + board->ram.size() + board->aram.size(), eram_in = vram_in + board->vram.size();
			if (s_mid.empty() || mid_look != ready_look || mid_stage != stage)
			{
				to_mid(ready_look);
				board->save_state(s_mid);
				mid_look = ready_look;
				mid_stage = stage;
			}
			to_mid(look);
			collect(board->vram, s_mid.data() + vram_in, false);
			collect(board->eram, s_mid.data() + eram_in, true);
			if (bytes.size() > COLOURS_AT_MOST)   // (far more than colours make: the full way instead, and remembered)
			{
				for (int k = 0; k < 4; k++)
					if (made_up(look, k) != made_up(ready_look, k)) from_as_made.insert(fighter * 8 + costume * 4 + k);
				fast = false;
			}
			else
			{
				board->save_state(s_mid);   // (the new colours' save at MID, for the next change)
				mid_look = look;
				back(s_ready);
				size_t at = 0;
				for (const Run &r : runs)
				{
					if (r.elan) board->poke_eram(r.at, bytes.data() + at, r.n);
					else board->poke_vram(r.at, bytes.data() + at, r.n);
					at += r.n;
				}
				keep(s_ready);
				field = ready_field;
				ready_look = look;
			}
		}
		if (!fast)
		{
			const auto way_t0 = clk::now();
			Base &base = bases[costume ? 1 : 0];
			bool short_way = !same && base.learned && base.vf1 == look.vf1;
			bool changed = false;
			if (short_way)
			{
				// the pick, and PROBE fields past it: the bytes it sets read, and put in the costume's save at the loading
				board->load_state(s_select.data(), s_select.size());
				for (field = save_at(); field < pick_at() + PROBE;)
				{
					uint8_t *r = board->ram.data();
					r[slots + 12u * r[cursors] + 1] = uint8_t(fighter);
					vf4_custom_patch(*board, looks.data());
					run_field(field >= pick_at() && field <= pick_at() + 3 ? NAOMI_BTN0 | (costume ? NAOMI_START : 0) : 0);
				}
				std::vector<u8> made;
				short_way = carry(base, board->ram, made);
				if (short_way)
				{
					board->load_state(made.data(), made.size());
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
			else board->load_state(s_select.data(), s_select.size()), field = save_at(), s_loading.clear(), s_mid.clear();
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
					mid_len = std::max(MID, field - loading_at);   // (the loading done: the colours' save is made there)
				if (picked && past_mode && s_loading.empty() && phase() == LOADING)   // (the pick made: the save the next look starts from)
				{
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
				if (!from_loading && field == pick_at() + PROBE && !bases[costume ? 1 : 0].learned && !bases[costume ? 1 : 0].bad) probe = board->ram;
			}
			if (changed) continue;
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
				fprintf(stderr, "states: a whole one %zu pages; Ready's own %zu, the loading's %zu, the costumes' firsts' %zu and %zu\n", s_select.size() / 4096,
				        s_ready.at.size(), s_loading.at.size(), bases[0].save.at.size(), bases[1].save.at.size());
			if (test_log)
				fprintf(stderr, "(test) preview: to Ready%s in %.2f s\n", short_way ? " the short way" : same ? " from the loading" : "",
				        std::chrono::duration<double>(clk::now() - way_t0).count());
			ready_field = field;
			ready_look = look;
			ready_stage = stage;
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
			if (field <= show_from) { next = clk::now(); continue; }   // (the fields before the first picture: as fast as they go)
			// (a second and a half of fields over 1/20 longer than it should be, three times in a row: one step lighter, then
			// one more each time it still is. Once alone is the first pictures' shaders being made, or the swatches' board booting)
			if (p.looked_at && !scale_fixed)
			{
				if (paced < 0) paced = 0, paced_from = clk::now();
				else if (++paced == 90)
				{
					if (std::chrono::duration<double>(clk::now() - paced_from).count() <= 90 / FIELD_HZ * 1.05) behind = 0;
					else if (++behind >= 3 && (ren.scale > 2 || std::min(pictures.load(), most_pictures) > 1))
					{
						if (std::min(pictures.load(), most_pictures) > 1) most_pictures = 1;
						else most_scale = std::max(2, ren.scale * 2 / 3);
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
