// An online match's sound queue, played or watched (vf4play's play_samples; tools/watchpace's model of it). Its fields
// come at the session's pace, not the clock's: a field held for the other side, a slow side's match a few percent under
// the clock, a watcher's frame held to keep its buffer, the field clock slowed while this side's ahead. The queue's kept
// about three fields deep by playing it a little faster or slower: as the queue says now (up to 2%), and as the fields
// have come of late (learned, up to 4% slower, 3% faster), so a pace under the clock is heard a little lower rather than
// as a field's gap at every frame held (VF1-VF3's sound board runs to the real clock on its own; VF4's sound is the
// board's, a frame at a time, and part of every rollback's state)
#pragma once
#include <algorithm>

struct SoundSteer
{
	static constexpr double TARGET = 3;      // fields queued
	static constexpr double LEARN = 0.0004;  // (the pace learned: a field a third under the mark, 1% in ~75 fields)
	double base = 1;                         // the fields' pace against the clock's, of late
	// (the least and most of it: 4% either way while the speed is the device's rate, its pitch with it. With the pitch
	// kept, sound_stretch.h, vf4play sets them wider: the field clock's own slowing is up to 6%, and at 4% the queue
	// drained through every match's start, 19 Dec)
	double least = 0.96, most = 1.04;
	// q: the fields queued, this one's in; pace: the field clock's own (1 less Online::slow_down). The device's rate
	double ratio(double q, double pace = 1)
	{
		const double err = (q - TARGET) / TARGET;
		// (learned as from a field or so off the mark at most: a stall's or a lost link's emptied queue is a gap either
		// way, not a pace to keep long after it)
		base = std::clamp(base + std::clamp(err, -0.4, 0.4) * LEARN, 0.96, 1.03);
		// (the whole of it 4% at most either way, about two thirds of a semitone: the field clock's own slowing (up to
		// 6% while well ahead) times a learned pace reached 0.92 before, a side kept ahead of a slow PC heard 1.4
		// semitones flat; past 4% the queue gives instead, a stall's field or two short)
		return std::clamp(pace * (base + std::clamp(err * 0.01, -0.02, 0.02)), least, most);
	}
	void reset() { base = 1; }
};
