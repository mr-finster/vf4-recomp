// A watched match seen wider than its players play it (docs/SHAPE-ONLINE.md). A match is played at the wider of its two
// players' shapes, and a watcher's game is held to theirs by the hash of its whole state, so it can't be given another
// shape: the game's own 3D is culled for it, in RAM. So a second board beside it: joined from the watched game's state,
// run on the same inputs at the watcher's own shape, and only its pictures used. The watched game stays the one that's
// heard, read and checked. Two fields after a join its pictures are those of a match played at that shape from its
// start, every pixel (tools/widewatch.cpp).
#pragma once
#include "vf4_netplay.h"
#include "../naomi2/ta.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace vf4net {

class WideView
{
public:
	// A frame the second board gives to draw (on its own thread): its board, whether the picture's patched wide, the
	// shape, and whether it's the first since a join (a jump from what was shown)
	using Draw = std::function<void(const naomi2::Ta::Frame &f, naomi2::Board &board, bool patched, int shape, bool first)>;
	WideView();
	~WideView();
	void open(const std::string &zip, Draw draw);   // (its board made on its own thread; nothing if it's open)
	void close();
	bool is_open() const;
	// The watched game's, from the thread that runs it: before each frame with its inputs (seen: one that's shown), and
	// after it. The first seen one it's ready for joins it.
	void before(Adapter &match, int shape, const uint16_t in[2], bool seen);
	void after(const Adapter &match, const naomi2::Board &board);
	void leave(const char *why = nullptr);   // (the watched game's pictures again, till the next join: another match, its state changed)
	int showing() const;                     // (the shape its pictures are, -1 while they aren't the ones to show)
	void give_up(const char *why);           // (left, and not tried again till it's opened afresh)
	bool given_up() const;                   // (this machine too slow for two, or the two wouldn't agree: not tried again till it's opened afresh)
private:
	struct Impl;
	std::unique_ptr<Impl> d;
};

} // namespace vf4net
