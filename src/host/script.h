// Input scripts, shared by tools/vf4run and the player (for headless tests).
#pragma once
#include "../naomi2/board.h"

#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace naomi2 {

// Input scripts (the reference's retrohost format): "<first field> <last field> <p1 buttons> <p2 buttons>", buttons
// comma-separated from U D L R P K G START COIN TEST SERVICE or '-'; held on every field of the span, inclusive.
// Field n is the n-th run between vblanks from power-on, counted from 0, as retrohost counts its retro_run calls.
struct Script
{
	struct Span { long first, last; uint32_t p1, p2; };
	std::vector<Span> spans;
	static uint32_t parse(const std::string &t)
	{
		static const std::map<std::string, uint32_t> bits = {
			{"U", NAOMI_UP}, {"D", NAOMI_DOWN}, {"L", NAOMI_LEFT}, {"R", NAOMI_RIGHT}, {"P", NAOMI_BTN0},
			{"K", NAOMI_BTN1}, {"G", NAOMI_BTN2}, {"START", NAOMI_START}, {"COIN", NAOMI_COIN},
			{"TEST", NAOMI_TEST}, {"SERVICE", NAOMI_SERVICE}};
		uint32_t m = 0;
		size_t a = 0;
		while (a <= t.size())
		{
			size_t b = t.find(',', a);
			if (b == std::string::npos) b = t.size();
			auto it = bits.find(t.substr(a, b - a));
			if (it != bits.end()) m |= it->second;
			a = b + 1;
		}
		return m;
	}
	bool load(const std::string &path)
	{
		FILE *f = fopen(path.c_str(), "r");
		if (!f) return false;
		char line[512];
		while (fgets(line, sizeof line, f))
		{
			if (line[0] == '#') continue;
			long a, b;
			char p1[200], p2[200];
			if (sscanf(line, "%ld %ld %199s %199s", &a, &b, p1, p2) == 4)
				spans.push_back({a, b, parse(p1), parse(p2)});
		}
		fclose(f);
		return true;
	}
	void apply(long field, Board &board) const
	{
		uint32_t m1 = 0, m2 = 0;
		for (const Span &s : spans)
			if (field >= s.first && field <= s.last) { m1 |= s.p1; m2 |= s.p2; }
		board.maple.buttons[0] = m1;
		board.maple.buttons[1] = m2;
	}
};

} // namespace naomi2
