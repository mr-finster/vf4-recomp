// Game > Customize's color swatches: what each of the 15 colors (and hair and eyes) looks like on a fighter, for the
// chips. The game has no table of them to read (the colors aren't the textures' palettes), so a board of its own (a
// second vf4preview::Preview, small and unseen) is shown each look and the pictures compared: once bare, once with each
// of the 4 colors changed alone (the pixels that change: that color's part), then with all 4 at each value in turn (the
// part's pixels averaged: its swatch). Run on a thread of its own when a fighter and costume are first asked for, about
// 20 s each, and kept in the data folder (swatches.txt in the version's folder: made from the game's pictures, never in
// git; its first line "colours N" when a color has other than 16 values, Final Tuned's 20).
#pragma once
#include "../naomi2/recolour.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vf4preview { class Preview; }
namespace naomi2 { struct Vf4Look; }

namespace swatches {

struct Set
{
	// 0xRRGGBB, or -1: none seen. colour[part][value] (value 0: as made; 1-15, Final Tuned's 1-19), hair[0-2], eyes[0-3]
	std::array<std::array<int32_t, 20>, 4> colour;
	std::array<int32_t, 3> hair;
	std::array<int32_t, 4> eyes;
	// the textures the hair (0) and eyes (1) change, where (recolour.h: own hair and eye colours recolour them); 2-5
	// each color's part's textures, whole (own colours on a textured part recolour them)
	std::array<std::vector<naomi2::TexMask>, 6> masks;
	// and those an item on the head or face draws instead (its place * 256 + its number; Book::want_under): a
	// hairstyle item is its own hair texture, each hair value its own copy, and with any head item Sarah's scalp is
	// another texture than bare. Measured when asked for, as a look with its own hair or eye colour is shown; empty:
	// measured, nothing of its own
	std::map<int, std::array<std::vector<naomi2::TexMask>, 2>> under;
	// the colors made, the hair and eyes not yet (shown on the chips meanwhile: they're the first two thirds of the time)
	bool partial = false;
	bool making = false;   // (and of the colors those made so far: a part with none yet isn't one with no effect)
	// read from a format 7 file (rc6 to rc8): its colors are measured again when they're asked for, and shown meanwhile; its
	// hair and eyes, and every mask, are right as they are
	bool old = false;
	Set() { for (auto &p : colour) p.fill(-1); hair.fill(-1); eyes.fill(-1); }
};

class Book
{
public:
	// zip: the version's (as the player's); path: the cache file; colours: a color's values (vf4_custom_colours);
	// hair_eyes: the version has them (vf4_custom_hair_eyes; the first VF4 hasn't: not looked at)
	Book(std::string zip, std::string path, int colours = 16, bool hair_eyes = true);
	~Book();
	// A fighter and costume's swatches: true if they're made (else asked for, made in the background)
	bool get(int fighter, int costume, Set &out);
	// The hair and eye masks a look's head and face items need (Set::under): true if all are measured (else those not
	// yet are asked for, newest first, after the swatches themselves; the masks go to the game as each is done)
	bool want_under(int fighter, int costume, const naomi2::Vf4Look &look);
	// The look shown has a hair or eye color of the player's own: a fighter's hair and eyes are measured before its colors
	void hair_first(bool yes) { hair_first_ = yes; }
	// Work for when there's nothing asked for (Customize open): `keys` the fighters and costumes to make, in order, and
	// `unders` item masks (fighter * 2 + costume, place * 256 + item) for saved looks with own hair or eye colours, so
	// a match has them too. Replaces the list before; an empty call stops it. What's asked for goes first: a piece of
	// this work in hand is left (and taken up again later) when something is
	void background(std::vector<int> keys, std::vector<std::pair<int, int>> unders);
	// The board booted now (the menu opened), so the first fighter asked for doesn't wait its boot
	void warm();
	// The board let go once there's nothing asked of it (Customize not looked at for a while: a whole second machine's
	// memory given back); the next thing asked for, or warm(), boots one again. What's made stays, and the cache
	// (worn: the head and face items of looks worn with a hair or eye color of the player's own, fighter * 2 + costume
	// and place * 256 + number; with now, their masks asked for and not made yet are finished before the board goes)
	void rest(bool now = false, const std::vector<std::pair<int, int>> &worn = {});
	bool all_made();   // (every fighter's swatches, both costumes: nothing left for background() to make)
	// Whether one's being made now (the screen's "Matching the colors" note), and a count that goes up as each is done
	bool busy() const { return busy_.load(); }
	uint64_t done() const { return done_.load(); }

private:
	static constexpr int FORMAT_BEFORE = 7;   // (read still: Set::old)
	static constexpr int FORMAT = 8;   // (the cache's "swatches N": 8 a part's pixels only those its values color differently; 7 no face among the colors' parts, a picture read a few pixels otherwise; 6 the hair's roots, weighted ("soft" lines); 5 the hair's dark edge in its masks; 2, the hair and eyes measured from in front, 5 times as fine; 3 their textures' masks; 4 the colors' parts' textures too)
	void run();
	// (a fighter and costume's swatches; with `under` only the hair and eye masks, drawn wearing that look's items)
	bool make(int fighter, int costume, Set &out, const naomi2::Vf4Look *under, bool hair_first);
	bool made(int key) const;   // (with m_ held: a fighter and costume's swatches all made, not partial)
	bool kept(int key, int at) const;   // (with m_ held: a worn item's mask, rest()'s)
	bool urgent() const;   // (with m_ held: something asked for that the work in hand, kind_, should give way to)
	void save();
	std::string zip_, path_;
	int colours_ = 16;
	bool hair_eyes_ = true;
	mutable std::mutex m_;
	std::condition_variable cv_;
	std::map<int, Set> sets_;   // (fighter * 2 + costume)
	std::deque<int> asked_;
	struct Under { int key, at; };   // (fighter * 2 + costume; place * 256 + item)
	std::deque<Under> asked_under_;
	int shown_ = -1;                 // (the fighter and costume last asked for by get(): the one on the screen, first)
	std::deque<int> later_;          // (background(): its fighters, and its item masks below)
	std::deque<Under> later_under_;
	bool warm_ = false;              // (warm(): the board's boot asked for)
	bool idle_ = false;              // (the board let go for having nothing to do, not by rest(): the log's line)
	bool rest_ = false;
	std::atomic<bool> now_{false};   // (rest(true): everything dropped, the piece in hand left; read by the worker mid-piece)              // (rest(): the board to be let go when the work's done)
	int kind_ = 0;                   // (the work in hand: 0 the shown fighter's, 1 another asked for, 2 the background's)
	std::vector<std::pair<int, int>> keep_;   // (rest()'s worn items)
	std::atomic<bool> hair_first_{false};
	int job_at_ = -1;                // (the item in hand, or -1: the fighter's swatches)
	int job_ = -1;                   // (and its fighter and costume: left, unless it's the background's, once another's shown)
	bool left_ = false;              // (it was left for something asked for: urgent())
	bool stopped_ = false;           // (background() emptied: Customize closed, its piece in hand left too)
	bool quit_ = false;
	std::atomic<bool> busy_{false};
	std::atomic<uint64_t> done_{0};
	std::unique_ptr<vf4preview::Preview> pv_;
	std::thread th_;
};

} // namespace swatches
