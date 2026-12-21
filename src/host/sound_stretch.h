// An online match's sound played a little faster or slower with its pitch left where it is (vf4play's play_samples;
// tools/stretchtest). The fields come at the session's pace and the sound has to keep with them (sound_steer.h says
// how much faster or slower, up to 4% either way). Till 19 Dec that was the device's rate, so the pitch went with it:
// at a match's start, the character select, one side's clock is slowed for a couple of seconds and its music fell
// most of a semitone, then came back up (the owner, rc9, a 210 ms match; a room of two here at 210 ms: 96.0% to 101.4%
// in the windows a match began in, within half a percent otherwise). Here the time is made up or lost a slice at a
// time: where the sound is most like itself a few milliseconds on (a whole number of its waves, found by correlation),
// that much is left out, or said twice, across a short crossfade. The pitch never moves; what's owed is kept, so the
// length comes out as asked over any stretch of time. At an even pace nothing is touched: the sound out is the sound
// in. A slice is taken inside one field's sound, so nothing is held back from one field to the next (a first cut of
// this held a field's part back to look ahead in, and handed the sound on in lumps a field long: the queue ran dry a
// few times in 600 fields where it never had, a room of two at 210 ms, 19 Dec). What's still owed is the caller's to
// count with the queue (owed: frames yet to come out of it, or go in), so its steering sees the queue as it will be.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

struct SoundStretch
{
	static constexpr int FADE = 176;                // a crossfade, frames (4 ms at 44.1 kHz)
	static constexpr int LEAST = 96, MOST = 560;    // a slice left out or said twice, frames (2.2 to 12.7 ms: whole waves down to 79 Hz)
	static constexpr int NEED = MOST + FADE;        // a field's frames at the least for a slice in it (a field is 735 to 738)
	static constexpr int SOON = 160;                // owed the other way (sound to add) at which a slice is said twice
	double owed = 0;             // frames to leave out (more than 0) or to add (less)
	unsigned long long slices = 0;   // (the log's, and the test's)
	void reset() { owed = 0; }
	// n stereo frames at `speed` (1.02: 2% faster, so fewer frames out), added to out
	void feed(const int16_t *in, size_t n, double speed, std::vector<int16_t> &out)
	{
		if (speed > 0) owed += double(n) * (1 - 1 / speed);
		// (only once the longest slice is owed: any length may then be the one that fits, a low note's whole wave too, and
		// none goes past what's owed, to be owed back at once the other way. Slices shorter than a low note's wave, taken
		// as soon as they were owed, broke its phase at every one: tools/stretchtest's 110 Hz)
		// (and sound is added sooner than it's left out, at SOON owed: a slice of any length then, so the queue is kept
		// a little over what's asked rather than under it. Waiting for MOST both ways, the queue ran a field's three
		// quarters short while this side's clock was slowed, and dry now and then: the same room, 1 to 4 times in the
		// windows a clock was slowed in. What it adds past what's owed is under MOST, so nothing's left out for it)
		if (n < size_t(NEED) || (owed < MOST && owed > -SOON)) { out.insert(out.end(), in, in + 2 * n); return; }
		// (a lot to add, a queue being filled after a stall (vf4play asks for up to two fields at once): the longer
		// half of the lengths only, so it's there in a few fields. Any length, the likeliest was often the shortest, a
		// field's eighth, and the queue ran empty again before it was full: twice at one match's start, 19 Dec)
		const int len = like(in, owed <= -MOST ? MOST / 2 : LEAST);
		if (owed > 0)
		{
			fade(in, 0, len, out);   // (from the field's start into the same a slice on, then on from there)
			out.insert(out.end(), in + 2 * (len + FADE), in + 2 * n);
			owed -= len;
		}
		else
		{
			out.insert(out.end(), in, in + 2 * len);   // (the slice, then from its end back into its start, and on)
			fade(in, len, 0, out);
			out.insert(out.end(), in + 2 * FADE, in + 2 * n);
			owed += len;
		}
		slices++;
	}

private:
	static int mono(const int16_t *x, int at) { return int(x[2 * at]) + int(x[2 * at + 1]); }
	// The slice's length, least to MOST, at which the sound FADE frames long from the start is most like the sound that
	// far on (their correlation over the two's sizes: 1 the same wave, so a silence or a noise takes any, the shortest)
	static int like(const int16_t *x, int least = LEAST)
	{
		double a2 = 0;
		for (int i = 0; i < FADE; i += 2) { const double a = mono(x, i); a2 += a * a; }
		int best = least;
		double best_c = -2;
		for (int len = least; len <= MOST; len++)
		{
			double ab = 0, b2 = 0;
			for (int i = 0; i < FADE; i += 2) { const double a = mono(x, i), b = mono(x, len + i); ab += a * b; b2 += b * b; }
			const double c = a2 > 0 && b2 > 0 ? ab / std::sqrt(a2 * b2) : 0;
			if (c > best_c + 1e-9) best_c = c, best = len;
		}
		return best;
	}
	// FADE frames, the sound at `from` going out as the sound at `to` comes in
	static void fade(const int16_t *x, int from, int to, std::vector<int16_t> &out)
	{
		for (int i = 0; i < FADE; i++)
		{
			const double t = (i + 0.5) / FADE;
			for (int ch = 0; ch < 2; ch++)
			{
				const double v = x[2 * (from + i) + ch] * (1 - t) + x[2 * (to + i) + ch] * t;
				out.push_back(int16_t(std::clamp(v < 0 ? v - 0.5 : v + 0.5, -32768.0, 32767.0)));
			}
		}
	}
};
