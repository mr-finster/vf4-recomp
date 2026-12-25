// Game > Customize's saved looks (looks.h)
#include "looks.h"
#include "kept_file.h"
#include "safe_write.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace looks {

using naomi2::Vf4Look;
using naomi2::VF4_FIGHTERS;

Book::Book()
{
	for (int p = 0; p < PROFILES; p++) profiles[size_t(p)].name = "PLAYER " + std::to_string(p + 1);
}

namespace {
std::string trim(const std::string &s)
{
	const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
	return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
// (text from the file: no control characters, cut at a whole UTF-8 character)
std::string clean(const std::string &v, size_t max)
{
	std::string o;
	for (unsigned char c : v) if (c >= 0x20 && c != 0x7F) o.push_back(char(c));
	if (o.size() > max)
	{
		size_t n = max;
		while (n > 0 && (static_cast<unsigned char>(o[n]) & 0xC0) == 0x80) n--;
		o.resize(n);
	}
	return o;
}
} // namespace

bool Book::load(const std::string &path)
{
	FILE *f = kept::open(path, "r");
	if (!f) return false;
	char line[512];
	int at = -1;   // (the profile being read)
	while (fgets(line, sizeof line, f))
	{
		const std::string l = line;
		const size_t eq = l.find('=');
		if (eq == std::string::npos) continue;
		const std::string k = trim(l.substr(0, eq)), v = trim(l.substr(eq + 1));
		if (k == "player1" || k == "player2") player[k == "player2"] = std::clamp(atoi(v.c_str()), 0, PROFILES - 1);
		else if (k == "profile") { if (++at < PROFILES) profiles[size_t(at)].name = clean(v, MAX_PROFILE_NAME); }
		else if (at < 0 || at >= PROFILES) continue;
		else if (k == "team") profiles[size_t(at)].team = clean(v, MAX_TEAM);
		else if (k == "comment") profiles[size_t(at)].comment = clean(v, MAX_COMMENT);
		else if (k == "emblem") profiles[size_t(at)].emblem = std::clamp(atoi(v.c_str()), 0, EMBLEMS);
		else if (k == "title") profiles[size_t(at)].title = std::clamp(atoi(v.c_str()), 0, 8);
		else if (k == "active")
		{
			const char *q = v.c_str();
			for (int i = 0; i < VF4_FIGHTERS; i++)
			{
				char *e;
				const long n = strtol(q, &e, 10);
				if (e == q) break;
				profiles[size_t(at)].active[size_t(i)] = uint8_t(std::clamp<long>(n, 0, SLOTS - 1));
				q = e;
			}
		}
		else if (k == "slot")   // fighter, slot, 4 items, 4 colors, hair, eyes, then its name
		{
			int x[12], n = 0;
			if (sscanf(v.c_str(), "%d %d %d %d %d %d %d %d %d %d %d %d %n", &x[0], &x[1], &x[2], &x[3], &x[4], &x[5], &x[6], &x[7], &x[8], &x[9], &x[10], &x[11], &n) < 12)
				continue;
			if (x[0] < 0 || x[0] >= VF4_FIGHTERS || x[1] < 0 || x[1] >= SLOTS) continue;
			Slot &s = profiles[size_t(at)].slots[size_t(x[0])][size_t(x[1])];
			for (int i = 0; i < 4; i++) s.look.item[i] = uint8_t(std::clamp(x[2 + i], 0, 255)), s.look.colour[i] = uint8_t(std::clamp(x[6 + i], 0, 19));
			s.look.hair = uint8_t(std::clamp(x[10], 0, 2));
			s.look.eye = uint8_t(std::clamp(x[11], 0, 3));
			s.name = clean(trim(v.substr(size_t(n))), MAX_NAME);
		}
		else if (k == "moves")   // fighter, slot, change moves (Final Tuned: bit 0 A's option 2, bit 1 B's)
		{
			int fi = -1, si = -1, m = 0;
			if (sscanf(v.c_str(), "%d %d %d", &fi, &si, &m) == 3 && fi >= 0 && fi < VF4_FIGHTERS && si >= 0 && si < SLOTS)
				profiles[size_t(at)].slots[size_t(fi)][size_t(si)].look.moves = uint8_t(m & 3);
		}
		else if (k == "rgb")   // fighter, slot, each part's colour of its own: RRGGBB, or - for none
		{
			int fi = -1, si = -1, n = 0;
			if (sscanf(v.c_str(), "%d %d %n", &fi, &si, &n) < 2 || fi < 0 || fi >= VF4_FIGHTERS || si < 0 || si >= SLOTS) continue;
			Vf4Look &lk = profiles[size_t(at)].slots[size_t(fi)][size_t(si)].look;
			const char *q = v.c_str() + n;
			for (int i = 0; i < 4 && *q; i++)
			{
				while (*q == ' ') q++;
				char *e;
				const unsigned long c = strtoul(q, &e, 16);
				lk.rgb[i] = e - q == 6 ? 0x01000000u | uint32_t(c & 0xFFFFFF) : 0;
				q = e == q ? q + 1 : e;
			}
		}
		else if (k == "eyergb" || k == "hairrgb")   // fighter, slot, the eyes' or hair's colour of its own: RRGGBB (Evolution and Final Tuned)
		{
			int fi = -1, si = -1;
			unsigned c = 0;
			if (sscanf(v.c_str(), "%d %d %6x", &fi, &si, &c) == 3 && fi >= 0 && fi < VF4_FIGHTERS && si >= 0 && si < SLOTS)
				(k == "eyergb" ? profiles[size_t(at)].slots[size_t(fi)][size_t(si)].look.eye_rgb : profiles[size_t(at)].slots[size_t(fi)][size_t(si)].look.hair_rgb) =
					0x01000000u | (c & 0xFFFFFF);
		}
		else if (k == "costumeb")   // fighter, slot, costume B's own: 4 items, 4 colours, hair, eyes, 4 own colours, own hair, own eyes (RRGGBB or -)
		{
			int x[12], n = 0;
			if (sscanf(v.c_str(), "%d %d %d %d %d %d %d %d %d %d %d %d %n", &x[0], &x[1], &x[2], &x[3], &x[4], &x[5], &x[6], &x[7], &x[8], &x[9], &x[10], &x[11], &n) < 12)
				continue;
			if (x[0] < 0 || x[0] >= VF4_FIGHTERS || x[1] < 0 || x[1] >= SLOTS) continue;
			Vf4Look &lk = profiles[size_t(at)].slots[size_t(x[0])][size_t(x[1])].look;
			for (int i = 0; i < 4; i++) lk.b.item[i] = uint8_t(std::clamp(x[2 + i], 0, 255)), lk.b.colour[i] = uint8_t(std::clamp(x[6 + i], 0, 19));
			lk.b.hair = uint8_t(std::clamp(x[10], 0, 2));
			lk.b.eye = uint8_t(std::clamp(x[11], 0, 3));
			uint32_t own[6] = {};
			const char *q = v.c_str() + n;
			for (int i = 0; i < 6 && *q; i++)
			{
				while (*q == ' ') q++;
				char *e;
				const unsigned long c = strtoul(q, &e, 16);
				own[i] = e - q == 6 ? 0x01000000u | uint32_t(c & 0xFFFFFF) : 0;
				q = e == q ? q + 1 : e;
			}
			for (int i = 0; i < 4; i++) lk.b.rgb[i] = own[i];
			lk.b.hair_rgb = own[4], lk.b.eye_rgb = own[5];
			lk.b_own = true;
		}
		else if (k == "vf1")   // fighter, slot: that look's VF1 model on (Final Tuned)
		{
			int fi = -1, si = -1;
			if (sscanf(v.c_str(), "%d %d", &fi, &si) == 2 && fi >= 0 && fi < VF4_FIGHTERS && si >= 0 && si < SLOTS)
				profiles[size_t(at)].slots[size_t(fi)][size_t(si)].look.vf1 = true;
		}
	}
	kept::check(f, path);
	fclose(f);
	return true;
}

bool Book::save(const std::string &path) const
{
	if (kept::unread(path)) return true;   // (left as it is: kept_file.h)
	const std::string tmp = path + ".new";
	FILE *f = fopen(tmp.c_str(), "w");
	if (!f) return false;
	fprintf(f, "# Game > Customize's looks: each profile, its look worn by each fighter (active), and its looks\n");
	fprintf(f, "# (slot = fighter, slot, 4 items, 4 colors, hair, eyes, name; vf1 = fighter, slot: its VF1 model on;\n");
	fprintf(f, "# moves = fighter, slot, change moves: 1 A's option 2, 2 B's; rgb = fighter, slot, each color's own: RRGGBB; hairrgb, eyergb = the hair's and eyes' own;\n");
	fprintf(f, "# costumeb = fighter, slot, costume B's own: 4 items, 4 colors, hair, eyes, 4 colors' own, hair's own, eyes' own\n");
	fprintf(f, "# or -)\n");
	fprintf(f, "player1 = %d\nplayer2 = %d\n", player[0], player[1]);
	for (const Profile &p : profiles)
	{
		fprintf(f, "\nprofile = %s\nteam = %s\ncomment = %s\nemblem = %d\ntitle = %d\nactive =", p.name.c_str(), p.team.c_str(), p.comment.c_str(), p.emblem, p.title);
		for (uint8_t a : p.active) fprintf(f, " %d", a);
		fprintf(f, "\n");
		for (int fi = 0; fi < VF4_FIGHTERS; fi++)
			for (int si = 0; si < SLOTS; si++)
				if (const Slot &s = p.slots[size_t(fi)][size_t(si)]; !(s == Slot{}))
				{
					const Vf4Look &l = s.look;
					fprintf(f, "slot = %d %d %d %d %d %d %d %d %d %d %d %d %s\n", fi, si, l.item[0], l.item[1], l.item[2], l.item[3], l.colour[0],
					        l.colour[1], l.colour[2], l.colour[3], l.hair, l.eye, s.name.c_str());
					if (l.vf1) fprintf(f, "vf1 = %d %d\n", fi, si);
					if (l.moves) fprintf(f, "moves = %d %d %d\n", fi, si, l.moves & 3);
					if (l.rgb[0] || l.rgb[1] || l.rgb[2] || l.rgb[3])
					{
						fprintf(f, "rgb = %d %d", fi, si);
						for (uint32_t c : l.rgb) c ? fprintf(f, " %06X", unsigned(c & 0xFFFFFF)) : fprintf(f, " -");
						fprintf(f, "\n");
					}
					if (l.hair_rgb) fprintf(f, "hairrgb = %d %d %06X\n", fi, si, unsigned(l.hair_rgb & 0xFFFFFF));
					if (l.eye_rgb) fprintf(f, "eyergb = %d %d %06X\n", fi, si, unsigned(l.eye_rgb & 0xFFFFFF));
					if (l.b_own)
					{
						const Vf4Look::Costume &b = l.b;
						fprintf(f, "costumeb = %d %d %d %d %d %d %d %d %d %d %d %d", fi, si, b.item[0], b.item[1], b.item[2], b.item[3], b.colour[0], b.colour[1],
						        b.colour[2], b.colour[3], b.hair, b.eye);
						for (uint32_t c : {b.rgb[0], b.rgb[1], b.rgb[2], b.rgb[3], b.hair_rgb, b.eye_rgb}) c ? fprintf(f, " %06X", unsigned(c & 0xFFFFFF)) : fprintf(f, " -");
						fprintf(f, "\n");
					}
				}
	}
	return close_and_replace(f, tmp, path);
}

std::array<Vf4Look, VF4_FIGHTERS> Book::worn_by(int pl) const
{
	std::array<Vf4Look, VF4_FIGHTERS> out{};
	const Profile &p = profiles[size_t(std::clamp(player[size_t(pl & 1)], 0, PROFILES - 1))];
	for (int f = 0; f < VF4_FIGHTERS; f++) out[size_t(f)] = p.worn(f);
	return out;
}

bool Book::any() const
{
	for (int pl = 0; pl < 2; pl++)
		for (const Vf4Look &l : worn_by(pl))
			if (!(l == Vf4Look{})) return true;
	return false;
}

// ---- share codes ----

namespace {
const char *const DIGITS = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";   // (Crockford's: no I, L, O, U)
const char *const TAGS[VF4_FIGHTERS] = {"AK", "SR", "LA", "SH", "JE", "PA", "JA", "KA", "LI", "WO", "AO", "LE", "VA", "DU", "GO", "BR"};
// Version 1 (12 letters): the look's 50 bits, version 2, items 4 x 7, colors 4 x 4, hair 2, eyes 2. Version 2 (16
// letters), for a look version 1 can't hold (Final Tuned's: items past 127, colors past 15, the VF1 model, change
// moves): its 70 bits, version 2, items 4 x 8, colors 4 x 5, hair 2, eyes 2, the VF1 model 1, change moves 2, 9 spare. Final Tuned keeps every Evolution item's number, so either
// code means the same look on both.
bool fits_v1(const Vf4Look &l)
{
	if (l.vf1 || l.moves) return false;
	for (uint8_t i : l.item) if (i > 127) return false;
	for (uint8_t c : l.colour) if (c > 15) return false;
	return true;
}
using u128 = unsigned __int128;   // (version 2's 70 bits)
u128 pack(const Vf4Look &l, int version)
{
	const int ib = version == 1 ? 7 : 8, cb = version == 1 ? 4 : 5;
	u128 v = u128(version);
	for (uint8_t i : l.item) v = v << ib | (i & ((1u << ib) - 1));
	for (uint8_t c : l.colour) v = v << cb | (c & ((1u << cb) - 1));
	v = v << 2 | (l.hair & 3);
	v = v << 2 | (l.eye & 3);
	if (version == 2) v = ((v << 1 | (l.vf1 ? 1 : 0)) << 2 | (l.moves & 3)) << 9;
	return v;
}
// (a 10-bit check of the fighter and the look: a typo, a swapped pair or a code for another fighter caught)
uint32_t check(int fighter, u128 bits, int nbits)
{
	uint32_t h = 0x2F3u ^ uint32_t(fighter) * 0x9E37u;
	for (int i = 0; i < nbits; i += 5) h = (h * 31 + uint32_t(bits >> i & 31) + 7) & 0xFFFFF;
	return (h ^ h >> 10) & 0x3FF;
}
} // namespace

std::string share_code(int fighter, const Vf4Look &look)
{
	if (fighter < 0 || fighter >= VF4_FIGHTERS) return "";
	const int version = fits_v1(look) ? 1 : 2, nbits = version == 1 ? 50 : 70, letters = (nbits + 10) / 5;
	const u128 bits = pack(look, version);
	const u128 all = bits << 10 | check(fighter, bits, nbits);   // (80 bits, version 2)
	std::string body;
	for (int i = letters - 1; i >= 0; i--) body += DIGITS[int(all >> (5 * i) & 31)];
	std::string code = std::string(TAGS[fighter]);
	for (size_t i = 0; i < body.size(); i += 4) code += "-" + body.substr(i, 4);
	return code;
}

bool read_code(const std::string &code, int &fighter, Vf4Look &look)
{
	std::string s;
	for (char c : code)
	{
		c = char(toupper(uint8_t(c)));
		if (c == 'I' || c == 'L') c = '1';
		if (c == 'O') c = '0';
		if (isalnum(uint8_t(c))) s += c;
	}
	if (s.size() != 14 && s.size() != 18) return false;
	const int version = s.size() == 14 ? 1 : 2, nbits = version == 1 ? 50 : 70;
	// (the tag's letters as typed: read before I, L and O were changed)
	std::string tag;
	for (char c : code)
		if (isalpha(uint8_t(c)) && tag.size() < 2) tag += char(toupper(uint8_t(c)));
	int f = -1;
	for (int i = 0; i < VF4_FIGHTERS; i++)
		if (tag == TAGS[i]) f = i;
	if (f < 0) return false;
	u128 all = 0;
	for (size_t i = 2; i < s.size(); i++)
	{
		const char *d = strchr(DIGITS, s[i]);
		if (!d || !*d) return false;
		all = all << 5 | unsigned(d - DIGITS);
	}
	const u128 bits = all >> 10;
	if (uint32_t(all & 0x3FF) != check(f, bits, nbits) || uint64_t(bits >> (nbits - 2)) != uint64_t(version)) return false;
	const int ib = version == 1 ? 7 : 8, cb = version == 1 ? 4 : 5;
	const uint64_t b = uint64_t(version == 1 ? bits : bits >> 12);
	Vf4Look l;
	l.vf1 = version == 2 && (bits >> 11 & 1);
	l.moves = version == 2 ? uint8_t(bits >> 9 & 3) : 0;
	l.eye = uint8_t(b & 3);
	l.hair = uint8_t(b >> 2 & 3);
	for (int i = 3; i >= 0; i--) l.colour[size_t(i)] = uint8_t(b >> (4 + cb * (3 - i)) & ((1u << cb) - 1));
	for (int i = 3; i >= 0; i--) l.item[size_t(i)] = uint8_t(b >> (4 + 4 * cb + ib * (3 - i)) & ((1u << ib) - 1));
	if (l.hair > 2 || (version == 2 && fits_v1(l))) return false;   // (a version 2 code is only made for a look 1 can't hold)
	fighter = f;
	look = l;
	return true;
}

} // namespace looks
