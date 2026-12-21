// stretchtest: src/host/sound_stretch.h, an online match's sound played faster or slower with its pitch kept. Tones and
// a chord through it at 96%, 100% and 104% of their speed and at a speed that changes every field: the length comes
// out as asked, the tone is still where it was (its strength there against 4% either side, where the old way, the
// device's rate, put it), nothing clicks (no step between two samples much past the sound's own steepest), and at an
// even speed the sound out is the sound in. No ROM, no sound device. Exit 0: all as wanted.
#include "../src/host/sound_stretch.h"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

static const double PI = 3.14159265358979323846, RATE = 44100;
static const int FIELD = 738;   // a field's frames, as the game hands them on

// the strength of the tone f in x's left channel (Goertzel's, over the whole of it)
static double tone(const std::vector<int16_t> &x, double f)
{
	const double w = 2 * PI * f / RATE, c = 2 * std::cos(w);
	double s1 = 0, s2 = 0;
	for (size_t i = 0; i + 1 < x.size(); i += 2) { const double s0 = x[i] + c * s1 - s2; s2 = s1, s1 = s0; }
	return std::sqrt(std::max(0.0, s1 * s1 + s2 * s2 - c * s1 * s2)) / double(x.size() / 2);
}
// the left channel's crossings of zero a second: the pitch as a whole, a chord's too, whatever a slice does to a wave's
// phase (the old way, the device's rate, moved it by as much as the speed)
static double crossings(const std::vector<int16_t> &x)
{
	size_t n = 0;
	for (size_t i = 2; i < x.size(); i += 2) n += (x[i - 2] < 0) != (x[i] < 0);
	return double(n) / (double(x.size() / 2) / RATE);
}
static int steepest(const std::vector<int16_t> &x)
{
	int m = 0;
	for (size_t i = 2; i < x.size(); i++) m = std::max(m, std::abs(int(x[i]) - int(x[i - 2])));
	return m;
}
static std::vector<int16_t> make(const std::vector<double> &freqs, double seconds, bool tremolo)
{
	std::vector<int16_t> x;
	const size_t n = size_t(seconds * RATE) / FIELD * FIELD;
	for (size_t i = 0; i < n; i++)
	{
		double v = 0;
		for (double f : freqs) v += std::sin(2 * PI * f * double(i) / RATE);
		v *= 9000.0 / double(freqs.size()) * (tremolo ? 0.75 + 0.25 * std::sin(2 * PI * 2 * double(i) / RATE) : 1.0);
		x.push_back(int16_t(std::lround(v)));
		x.push_back(int16_t(std::lround(v * 0.8)));   // (the right a little quieter: the two kept apart)
	}
	return x;
}
// x through the stretcher a field at a time, each field at speed(field)
static bool by_rate = false;   // --rate: the old way (the canary): each field read out faster or slower, its pitch with it
template <class F> static std::vector<int16_t> run(const std::vector<int16_t> &x, F speed, double &asked, unsigned long long &slices)
{
	SoundStretch st;
	std::vector<int16_t> out;
	asked = 0;
	double at = 0;   // (--rate: where in x the next sample out is read)
	for (size_t f = 0; f * FIELD * 2 < x.size(); f++)
	{
		const double s = speed(int(f));
		if (by_rate)
			for (const double end = double((f + 1) * FIELD); at < end && size_t(at) + 1 < x.size() / 2; at += s)
			{
				const size_t i = size_t(at);
				const double t = at - double(i);
				for (int ch = 0; ch < 2; ch++) out.push_back(int16_t(std::lround(x[2 * i + ch] * (1 - t) + x[2 * i + 2 + ch] * t)));
			}
		else st.feed(x.data() + f * FIELD * 2, FIELD, s, out);
		asked += FIELD / s;
	}
	slices = st.slices;
	return out;
}

int main(int argc, char **argv)
{
	by_rate = argc > 1 && std::string(argv[1]) == "--rate";
	int bad = 0;
	struct Sound { const char *name; std::vector<double> freqs; bool tremolo; };
	const Sound sounds[] = {{"a tone, 440 Hz", {440}, false}, {"a low tone, 110 Hz", {110}, false}, {"a bass note, 82 Hz", {82.4}, false},
	                        {"a chord with a tremolo, 220 277 330 Hz", {220, 277.2, 329.6}, true}};
	for (const Sound &sd : sounds)
	{
		const std::vector<int16_t> x = make(sd.freqs, 8, sd.tremolo);
		const int steep_in = steepest(x);
		for (double sp : {0.96, 0.99, 1.0, 1.01, 1.04})
		{
			double asked;
			unsigned long long slices;
			const std::vector<int16_t> y = run(x, [sp](int) { return sp; }, asked, slices);
			const double got = double(y.size() / 2);
			const bool len_ok = std::fabs(got - asked) <= SoundStretch::MOST + 2;
			// the pitch: the crossings of zero a second within half a percent of the sound's own; and a single tone (whose
			// whole wave a slice can be) still one unbroken wave, far stronger at its own place than 4% either side of it
			const double zc = crossings(y) / crossings(x);
			bool pitch_ok = std::fabs(zc - 1) <= 0.005;
			double worst = 1e9;
			for (double f : sd.freqs)
			{
				const double here = tone(y, f), off = std::max(tone(y, f * 0.96), tone(y, f * 1.04));
				worst = std::min(worst, here / std::max(off, 1e-9));
				if (sd.freqs.size() == 1 && here < 8 * off) pitch_ok = false;
			}
			const int steep = steepest(y);
			const bool click_ok = steep <= steep_in * 3 / 2 + 8;
			bool same_ok = true;
			if (sp == 1.0 && !by_rate) same_ok = slices == 0 && y == x;
			const bool ok = len_ok && pitch_ok && click_ok && same_ok;
			printf("%-40s at %5.1f%%: %s  %.0f frames for %.0f asked, %llu slices, crossings %.2f%% of its own, the tone %.0f times its neighbours, steepest step %d (in: %d)%s\n", sd.name, sp * 100,
			       ok ? "ok  " : "BAD ", got, asked, slices, zc * 100, worst, steep, steep_in, sp == 1.0 ? (same_ok ? ", the same sound out" : ", NOT the same sound out") : "");
			bad += !ok;
		}
	}
	// a speed that changes with every field, as a match's does: 96% to 104%, the length still as asked and no click
	{
		const std::vector<int16_t> x = make({220, 277.2, 329.6}, 20, true);
		unsigned long long seed = 0x9E3779B97F4A7C15ull, slices;
		double asked;
		const std::vector<int16_t> y = run(x, [&seed](int f) {
			seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
			const double wander = 0.02 * std::sin(f / 90.0), jitter = (double(seed >> 11) / 9007199254740992.0 - 0.5) * 0.04;
			return std::clamp(1 + wander + jitter, 0.96, 1.04);
		}, asked, slices);
		const double got = double(y.size() / 2);
		const int steep = steepest(y), steep_in = steepest(x);
		const bool ok = std::fabs(got - asked) <= SoundStretch::MOST + 2 && steep <= steep_in * 3 / 2 + 8;
		printf("%-40s changing each field: %s  %.0f frames for %.0f asked, %llu slices, steepest step %d (in: %d)\n", "the chord", ok ? "ok  " : "BAD ", got, asked, slices, steep, steep_in);
		bad += !ok;
	}
	// a queue filled after a stall (vf4play: two fields and a half owed at once): there within 8 fields, no click, the
	// pitch where it was, and nothing more added after it
	if (!by_rate)
	{
		const std::vector<int16_t> x = make({220, 277.2, 329.6}, 2, false);
		const double fill = 2.5 * FIELD;
		SoundStretch st;
		std::vector<int16_t> y;
		double soon = -1;
		for (size_t f = 0; f * FIELD * 2 < x.size(); f++)
		{
			if (f == 30) st.owed -= fill;
			st.feed(x.data() + f * FIELD * 2, FIELD, 1.0, y);
			if (f == 37) soon = double(y.size() / 2) - double((f + 1) * FIELD);
		}
		const double added = double(y.size() / 2) - double(x.size() / 2), cr = crossings(y) / crossings(x);
		const int steep = steepest(y), steep_in = steepest(x);
		const bool ok = soon >= fill - SoundStretch::SOON && added <= fill + SoundStretch::MOST && std::fabs(cr - 1) <= 0.005 &&
		                steep <= steep_in * 3 / 2 + 8;
		printf("%-40s a queue filled:      %s  %.0f frames added for %.0f owed (%.0f of them within 8 fields), %llu slices, crossings %.2f%% of its own, steepest step %d (in: %d)\n",
		       "the chord", ok ? "ok  " : "BAD ", added, fill, soon, st.slices, cr * 100, steep, steep_in);
		bad += !ok;
	}
	printf("%s\n", bad ? "FAILED" : "all ok");
	return bad ? 1 : 0;
}
