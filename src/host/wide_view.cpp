#include "wide_view.h"
#include "../naomi2/board.h"
#include "../naomi2/romset.h"
#include "../naomi2/vf4_patch.h"
#include "../rec/sh4_rec.h"
#include "../naomi2/shapes.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>
#if defined(__linux__)
#include <malloc.h>
#endif

namespace vf4net {

using namespace naomi2;

struct WideView::Impl
{
	static constexpr int WARM = 4;            // frames after a join before its pictures are shown (right from the third: widewatch)
	static constexpr size_t BEHIND = 30;      // frames owed while it's shown: more, and it joins again (a stall's made up long before: a frame takes it a quarter of its time)
	static constexpr size_t LEVEL = 3;        // and no picture made of a frame with more than these waiting after it: caught up first
	static constexpr size_t BEHIND_JOIN = 90; // and while it catches up after a join (its program compiled)
	struct Item { uint16_t in[2] = {}; bool seen = false; std::unique_ptr<std::vector<uint8_t>> join; };
	static constexpr int APART = 10, APART_OUT = 120;   // frames on end the two may differ, in a fight and out of one (one's loads done a few fields before the other's)
	struct Reading { uint32_t frame = ~0u; bool read = false; Vf4Fight fight; Vf4Numbers n; };
	std::string zip;
	Draw draw;
	std::thread th;
	mutable std::mutex m;
	std::condition_variable cv;
	bool broken = false;         // (a state it couldn't load)
	bool quit = false, ready = false, busy = false, joined = false, resync = false, late = false;
	uint32_t phase_was = 0;
	int differ = 0;              // (frames on end they've differed)
	std::atomic<int> showing{-1};
	std::atomic<bool> given_up{false};
	std::deque<Item> q;
	Reading match_says[64], own_says[64];
	int slow = 0, apart = 0;
	uint32_t synced_at = 0;
	uint64_t frames = 0, syncs = 0;
	std::chrono::steady_clock::time_point left_at{};
	// (its thread's)
	RomSet roms;
	std::unique_ptr<Board> board;
	std::unique_ptr<sh4rec::Rec> rec;
	std::unique_ptr<Adapter> adapter;
	bool patched = false, unseen = true, first = true;
	int since = 0;

	bool load()
	{
		if (!roms.load(zip)) return false;
		board = std::make_unique<Board>(roms.bios, roms.serial, roms.eeprom);
		if (!board->cart.load(zip)) return false;
		if (roms.fit_region(board->cart.rom)) board->bios = roms.bios;
		board->reset();
		const std::string set = zip.substr(zip.find_last_of("/\\") + 1, zip.size() - zip.find_last_of("/\\") - 5);
		const sh4rec::Map *map = sh4rec::disc_map(set);
		rec = std::make_unique<sh4rec::Rec>(map ? *map : sh4rec::vf4_map);
		if (board->cart.rom.size() >= 0x424) { uint32_t e; memcpy(&e, &board->cart.rom[0x420], 4); rec->game_entry = e; }
		board->cpu.rec = rec.get();
		adapter = std::make_unique<Adapter>(*board);
		adapter->run = [this](bool) {
			bool done = false;
			board->on_field = [this, &done] { patched = adapter->field_patches(); done = true; board->cpu.stop(); };
			while (!done) board->cpu.run();
		};
		board->ta.capture = true;
		board->ta.on_render = [this](const Ta::Frame &f) {
			if (unseen) return;
			draw(f, *board, patched, adapter->shape, first);
			if (!(f.pvr[0x60 / 4] & 0x1000000)) first = false;   // (a picture for the screen, not one drawn to a texture)
		};
		return true;
	}
	// Whether the two are at the same place. In a fight, everything read: its time and each life too, so a field's
	// difference shows every frame. Out of one, the phase alone: the fighters' bytes there are what's under a cursor,
	// its model loaded a field later on one than the other.
	static bool same(const Reading &a, const Reading &b)
	{
		if (a.read != b.read) return false;
		if (!a.read) return true;
		if (a.fight.phase != b.fight.phase) return false;
		if (a.fight.phase < 8 || a.fight.phase > 15) return true;
		return a.n == b.n && !memcmp(a.fight.fighter, b.fight.fighter, sizeof a.fight.fighter) && !memcmp(a.fight.rounds, b.fight.rounds, sizeof a.fight.rounds) &&
		       !memcmp(a.fight.human, b.fight.human, sizeof a.fight.human);
	}
	void compare(uint32_t frame)   // (under m: whichever of the two read it last)
	{
		const Reading &a = match_says[frame % 64], &b = own_says[frame % 64];
		if (!joined || a.frame != frame || b.frame != frame) return;
		const bool round = a.fight.phase == 8 && phase_was != 8;
		phase_was = a.fight.phase;
		if (round && (late || !same(a, b))) resync = true;   // (a difference since the last join: joined again as a round's set up)
		if (same(a, b)) { differ = 0; return; }
		late = true;
		if (++differ == 1 && ++said <= 20)
			fprintf(stderr, "wide view: frame %u: the match at phase %u, time %d, life %d %d; the wide one %u, %d, %d %d\n", frame, a.fight.phase, a.n.left, a.n.life[0], a.n.life[1],
			        b.fight.phase, b.n.left, b.n.life[0], b.n.life[1]);
		if (differ >= (a.fight.phase >= 8 && a.fight.phase <= 15 ? APART : APART_OUT)) resync = lasting = true;
	}
	int said = 0;
	bool lasting = false;        // (and for long enough on end to be joined again for that alone)
	void loop()
	{
		if (!load()) { fprintf(stderr, "wide view: none (the game's files)\n"); given_up = true; return; }
		std::unique_lock<std::mutex> lk(m);
		ready = true;
		for (;;)
		{
			cv.wait(lk, [&] { return quit || !q.empty(); });
			if (quit) return;
			Item it = std::move(q.front());
			q.pop_front();
			busy = true;
			const size_t owed = q.size();
			lk.unlock();
			bool ok = true;
			if (it.join)
			{
				ok = adapter->load(*it.join);
				it.join.reset();
				if (ok)
				{
					rec->resume_game();
					vf4_shape_patch(*board, adapter->shape);
					rec->ensure(board->cpu);   // (its program compiled now, not a dozen frames on: Adapter::begin)
					since = 0, first = true;
					if (showing >= 0) showing = adapter->shape;   // (joined again while it's shown: the last picture stays up till it's right)
				}
			}
			Reading r;
			if (ok)
			{
				// (shown from here once it's right and nearly level with the watched game: never a picture older than
				// those already up by more than a frame or two)
				if (since >= WARM && showing < 0 && owed <= 1 && it.seen)
				{
					showing = adapter->shape;
					fprintf(stderr, "wide view: right and level %d frames after its join\n", since);
				}
				unseen = showing < 0 || !it.seen || since < WARM || owed > LEVEL;
				adapter->advance(it.in, unseen);
				// (tests: VF4PLAY_TEST_WIDE_SLOW_MS=N: each of its frames N ms longer, as on a PC that can't run two)
				if (static const double ms = getenv("VF4PLAY_TEST_WIDE_SLOW_MS") ? atof(getenv("VF4PLAY_TEST_WIDE_SLOW_MS")) : 0; ms > 0)
					std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(ms));
				unseen = true;
				since++;
				r.read = vf4_fight_read(*board, r.fight);
				r.n = vf4_numbers_read(*board);
				r.frame = adapter->frame;
			}
			lk.lock();
			busy = false;
			frames++;
			if (ok) own_says[r.frame % 64] = r, compare(r.frame);
			else broken = true;
			cv.notify_all();
		}
	}
};

WideView::WideView() = default;
WideView::~WideView() { close(); }
bool WideView::is_open() const { return d != nullptr; }
int WideView::showing() const { return d ? d->showing.load() : -1; }
bool WideView::given_up() const { return d && d->given_up; }

void WideView::open(const std::string &zip, Draw draw)
{
	if (d) return;
	d = std::make_unique<Impl>();
	d->zip = zip;
	d->draw = std::move(draw);
	Impl *x = d.get();
	d->th = std::thread([x] { x->loop(); });
}

void WideView::close()
{
	if (!d) return;
	{
		std::lock_guard<std::mutex> g(d->m);
		d->quit = true;
		d->q.clear();
	}
	d->cv.notify_all();
	if (d->th.joinable()) d->th.join();
	d.reset();
#ifdef __GLIBC__
	if (!getenv("VF4PLAY_NO_HEAP_TRIM")) malloc_trim(0);   // (as Customize's boards: vf4_preview.cpp)
#endif
}

void WideView::give_up(const char *why)
{
	if (!d || d->given_up) return;
	leave(why);
	d->given_up = true;
	fprintf(stderr, "wide view: given up: %s\n", why);
}

void WideView::leave(const char *why)
{
	if (!d) return;
	std::unique_lock<std::mutex> lk(d->m);
	d->q.clear();
	d->cv.wait(lk, [&] { return !d->busy; });
	if (d->joined && why) fprintf(stderr, "wide view: left after %llu frames, joined again %llu time(s) in them (%s)\n", (unsigned long long)d->frames, (unsigned long long)d->syncs, why);
	d->syncs = 0;
	d->joined = d->resync = d->late = d->lasting = false;
	d->differ = 0;
	d->showing = -1;
	d->frames = 0;
	d->left_at = std::chrono::steady_clock::now();
}

void WideView::before(Adapter &match, int shape, const uint16_t in[2], bool seen)
{
	if (!d || d->given_up) return;
	bool behind = false, join = false, lasting = false, jumped = false;
	{
		std::lock_guard<std::mutex> g(d->m);
		if (!d->ready) return;
		if (d->joined)
		{
			behind = d->q.size() >= (d->showing >= 0 ? Impl::BEHIND : Impl::BEHIND_JOIN);
			if (behind)   // (most of them a jump's, run unseen: they came faster than any machine plays, not this one's slowness)
				jumped = size_t(std::count_if(d->q.begin(), d->q.end(), [](const Impl::Item &i) { return !i.seen; })) * 2 > d->q.size();
			lasting = d->lasting;
			join = seen && (d->resync || d->adapter->shape != shape);   // (or Picture shape changed)
		}
		if (d->broken) behind = join = false;
	}
	if (d->broken) { give_up("the match's state not taken"); return; }
	if (behind && seen)
	{
		if (!jumped) d->slow = match.frame - d->synced_at < 1200 ? d->slow + 1 : 1;
		if (d->slow >= 3) { give_up("this machine can't run the match twice at full speed"); return; }
		if (d->showing >= 0) join = true, lasting = false;   // (joined again where the match is, the last picture up meanwhile)
		else leave("behind");
	}
	if (join && lasting)
	{
		d->apart = match.frame - d->synced_at < 600 ? d->apart + 1 : 1;
		if (d->apart >= 5) { give_up("it and the match kept going different ways"); return; }
	}
	if (!d->joined || join)
	{
		if (!seen || (!d->joined && d->slow && std::chrono::steady_clock::now() - d->left_at < std::chrono::seconds(5))) return;
		auto st = std::make_unique<std::vector<uint8_t>>();
		match.save(*st);
		std::unique_lock<std::mutex> lk(d->m);
		d->q.clear();   // (frames of the old way not run yet)
		d->cv.wait(lk, [&] { return !d->busy; });
		d->adapter->follow(match, shape);
		for (auto &r : d->match_says) r = {};
		for (auto &r : d->own_says) r = {};
		if (d->joined) d->syncs++;
		else d->frames = 0;
		fprintf(stderr, "wide view: %s at frame %u, %s of a match at %s\n", behind ? "behind, joined again" : d->joined ? "joined again" : "joined", match.frame, shape_name(shape), shape_name(match.shape));
		d->joined = true;
		d->resync = d->late = d->lasting = false;
		d->differ = 0;
		d->synced_at = match.frame;
		Impl::Item it;
		it.in[0] = in[0], it.in[1] = in[1], it.seen = seen, it.join = std::move(st);
		d->q.push_back(std::move(it));
		d->cv.notify_all();
		return;
	}
	std::lock_guard<std::mutex> g(d->m);
	Impl::Item it;
	it.in[0] = in[0], it.in[1] = in[1], it.seen = seen;
	d->q.push_back(std::move(it));
	d->cv.notify_all();
}

void WideView::after(const Adapter &match, const Board &board)
{
	if (!d || d->given_up) return;
	Impl::Reading r;
	r.frame = match.frame;
	r.read = vf4_fight_read(board, r.fight);
	r.n = vf4_numbers_read(board);
	std::lock_guard<std::mutex> g(d->m);
	if (!d->joined) return;
	d->match_says[r.frame % 64] = r;
	d->compare(r.frame);
}

} // namespace vf4net
