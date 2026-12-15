// Items earned by playing (unlocks.h)
#include "unlocks.h"

#include <cstdlib>
#include "safe_write.h"
#include "i18n.h"
#include "text.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <random>

namespace unlocks {

using naomi2::Vf4Look;
using naomi2::VF4_FIGHTERS;

namespace {
// the points from a rank to the next: 2 for each kyu rank, then 4, 6, ... 20 for the dan ranks and on, 22 ... 42, for
// the titles (1st dan at 20 points, 10th dan at 128, 強者 at 150, 覇王 at 480)
int step(int rank) { return rank < FIRST_DAN ? 2 : 4 + 2 * (rank - FIRST_DAN); }

// a number as the language on now writes a rank's: 1st, 1er, 1., 1º, 1-й, or as it is
std::string ordinal(int n)
{
	const std::string s = std::to_string(n);
	switch (tr::current()) {
	case tr::lang::en: case tr::lang::pseudo: {
		const int t = n % 100, u = n % 10;
		return s + (t >= 11 && t <= 13 ? "th" : u == 1 ? "st" : u == 2 ? "nd" : u == 3 ? "rd" : "th");
	}
	case tr::lang::fr: return s + (n == 1 ? "er" : "e");
	case tr::lang::es: return s + ".º";
	case tr::lang::it: return s + "°";
	case tr::lang::pt_br: return s + "º";
	case tr::lang::de: case tr::lang::pl: case tr::lang::tr: return s + ".";
	case tr::lang::ru: return s + "-й";
	default: return s;   // (Japanese, Korean, Chinese: the number and the rank's word)
	}
}
} // namespace

int rank_start(int rank)
{
	int p = 0;
	for (int r = 0; r < std::clamp(rank, 0, RANKS - 1); r++) p += step(r);
	return p;
}

namespace {
// unlocks.ini's own check of a profile's lines (fighter, titles, coins, money, edited; as written, in order): a hash of
// them with this program's own salt. Not a lock (the program is open), only so a file changed by hand shows
const char *const CHECKED = "# (each profile's lines checked: written by this program)";
uint64_t check_of(int profile, const std::vector<std::string> &lines)
{
	uint64_t h = 0xCBF29CE484222325ull;
	auto mix = [&](const std::string &t) { for (unsigned char c : t) h = (h ^ c) * 0x100000001B3ull; h = (h ^ 0x0A) * 0x100000001B3ull; };
	mix("vf4-recomp progress " + std::to_string(profile));
	for (const std::string &l : lines) mix(l);
	return h;
}
// (a line's kind and profile, the number after its =: -1 for a line not a profile's)
int line_profile(const std::string &l)
{
	char key[32] = {};
	int p = -1;
	if (sscanf(l.c_str(), " %31[a-z_0-9] = %d", key, &p) != 2) return -1;
	if (strcmp(key, "fighter") && strcmp(key, "titles") && strcmp(key, "coins") && strcmp(key, "money") && strcmp(key, "edited")) return -1;
	return p >= 0 && p < looks::PROFILES ? p : -1;
}
} // namespace

int rank_of(int points)
{
	int r = 0;
	while (r < RANKS - 1 && points >= rank_start(r + 1)) r++;
	return r;
}

std::string rank_name(int rank)
{
	rank = std::clamp(rank, 0, RANKS - 1);
	static const tr::text TITLES[RANKS - FIRST_TITLE] = { tr::UN_TITLE_1, tr::UN_TITLE_2, tr::UN_TITLE_3, tr::UN_TITLE_4,
		tr::UN_TITLE_5, tr::UN_TITLE_6, tr::UN_TITLE_7, tr::UN_TITLE_8, tr::UN_TITLE_9, tr::UN_TITLE_10, tr::UN_TITLE_11 };
	if (rank >= FIRST_TITLE) return tr::get(TITLES[rank - FIRST_TITLE]);
	if (rank == FIRST_DAN) return tr::get(tr::UN_DAN_1);   // (初段, not 1段)
	return rank < FIRST_DAN ? tr::fill(tr::UN_KYU, {{"n", ordinal(FIRST_DAN - rank)}}) : tr::fill(tr::UN_DAN, {{"n", ordinal(rank - FIRST_DAN + 1)}});
}

void rank_badge(int rank, std::string &big, std::string &small, bool &word)
{
	rank = std::clamp(rank, 0, RANKS - 1);
	word = rank >= FIRST_TITLE;
	if (word) { big = rank_name(rank); small.clear(); return; }
	if (rank < FIRST_DAN) { big = std::to_string(FIRST_DAN - rank); small = tr::get(tr::UN_BADGE_KYU); return; }
	big = rank == FIRST_DAN ? tr::get(tr::UN_BADGE_DAN_1) : std::to_string(rank - FIRST_DAN + 1);
	small = tr::get(tr::UN_BADGE_DAN);
}

bool Book::load(const std::string &path)
{
	FILE *f = fopen(path.c_str(), "r");
	if (!f) return false;
	char line[512];
	other.clear();
	bool checked = false;   // (written by a build that checks: else an older one's, or by hand from nothing, trusted)
	std::array<std::vector<std::string>, looks::PROFILES> mine;
	std::array<std::string, looks::PROFILES> check;
	std::array<bool, looks::PROFILES> edited_line{};   // (kept only with the "checked" line: an older build's write (its Reset) passes it on unknowing)
	while (fgets(line, sizeof line, f))
	{
		{
			std::string l = line;
			while (!l.empty() && (l.back() == '\n' || l.back() == '\r' || l.back() == ' ')) l.pop_back();
			if (l == CHECKED) checked = true;
			int cp = -1;
			char hex[32] = {};
			if (sscanf(l.c_str(), " check = %d %31[0-9A-Fa-f]", &cp, hex) == 2)
			{
				if (cp >= 0 && cp < looks::PROFILES) check[size_t(cp)] = hex;
				continue;
			}
			if (const int lp = line_profile(l); lp >= 0) mine[size_t(lp)].push_back(l);
			if (sscanf(l.c_str(), " edited = %d", &cp) == 1)
			{
				if (cp >= 0 && cp < looks::PROFILES) edited_line[size_t(cp)] = true;
				continue;
			}
		}
		{   // (a line of a kind not known here, from a later build: kept as it is)
			int used = 0;
			char key[32] = {};
			if (sscanf(line, " %31[a-z_0-9] = %n", key, &used) == 1 && used > 0 && strcmp(key, "fighter") != 0 && strcmp(key, "titles") != 0 &&
			    strcmp(key, "coins") != 0 && strcmp(key, "money") != 0 && strcmp(key, "edited") != 0)
			{
				std::string l = line;
				while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
				other.push_back(l);
				continue;
			}
		}
		int p = -1, fi = -1, points = 0, wins = 0, losses = 0, n = 0;
		{   // titles = profile, fighter, games, show, god, the 8 kinds' levels, then their 24 point counts
			int v[37] = {}, k = 0, used = 0;
			if (sscanf(line, " titles = %n", &used) == 0 && used > 0)
			{
				const char *q = line + used;
				for (; k < 37; k++) { char *e; const long x = strtol(q, &e, 10); if (e == q) break; v[k] = int(x); q = e; }
				if (k == 37 && v[0] >= 0 && v[0] < looks::PROFILES && v[1] >= 0 && v[1] < VF4_FIGHTERS)
				{
					naomi2::Vf4CardTitles &t = profiles[size_t(v[0])].fighters[size_t(v[1])].titles;
					t.games = uint8_t(std::clamp(v[2], 0, 255));
					t.show = uint8_t(std::clamp(v[3], 0, 1));
					t.god = v[4] != 0;
					for (int i = 0; i < 8; i++) t.level[i] = uint8_t(std::clamp(v[5 + i], 0, 7));
					for (int i = 0; i < 24; i++) t.pt[i / 3][i % 3] = uint16_t(std::clamp(v[13 + i], 0, 0xFFFF));
				}
				continue;
			}
		}
		{   // coins = profile, fighter, challenge coins; money = profile, fight money (G)
			int cp = -1, cf = -1, cn = 0;
			long long g = 0;
			if (sscanf(line, " coins = %d %d %d", &cp, &cf, &cn) == 3)
			{
				if (cp >= 0 && cp < looks::PROFILES && cf >= 0 && cf < VF4_FIGHTERS) profiles[size_t(cp)].fighters[size_t(cf)].coins = std::clamp(cn, 0, 3);
				continue;
			}
			if (sscanf(line, " money = %d %lld", &cp, &g) == 2)
			{
				if (cp >= 0 && cp < looks::PROFILES) profiles[size_t(cp)].money = std::max(g, 0LL);
				continue;
			}
		}
		if (sscanf(line, " fighter = %d %d %d %d %d %n", &p, &fi, &points, &wins, &losses, &n) < 5) continue;
		if (p < 0 || p >= looks::PROFILES || fi < 0 || fi >= VF4_FIGHTERS) continue;
		Fighter &x = profiles[size_t(p)].fighters[size_t(fi)];
		x.points = std::max(points, 0);
		x.wins = std::max(wins, 0);
		x.losses = std::max(losses, 0);
		// the items: 64 hex digits, item 255's first
		const char *h = line + n;
		x.owned.reset();
		for (int i = 0; i < 64 && h[i]; i++)
		{
			const char c = h[i];
			const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
			if (v < 0) break;
			for (int b = 0; b < 4; b++)
				if (v >> b & 1) x.owned.set(size_t(4 * (63 - i) + b));
		}
	}
	fclose(f);
	// each profile's lines against its check (a file this program wrote), and a record no play could make
	for (int p = 0; p < looks::PROFILES; p++)
	{
		Profile &pr = profiles[size_t(p)];
		if (checked && edited_line[size_t(p)]) pr.edited = true;
		if (checked && !mine[size_t(p)].empty())
		{
			char want[32];
			snprintf(want, sizeof want, "%016llX", (unsigned long long)check_of(p, mine[size_t(p)]));
			std::string got = check[size_t(p)];
			for (char &c : got) c = char(toupper(uint8_t(c)));
			if (got != want) pr.edited = true;
		}
		for (const Fighter &x : pr.fighters)
			if (!plausible(x)) pr.edited = true;
	}
	return true;
}

bool Book::save(const std::string &path) const
{
	const std::string tmp = path + ".tmp";
	FILE *f = fopen(tmp.c_str(), "w");
	if (!f) return false;
	fprintf(f, "# Items earned by playing: fighter = profile, fighter, rank points, wins, losses, the items earned\n");
	fprintf(f, "# (64 hex digits, a bit an item by its number, item 255's first); titles = profile, fighter, versus games,\n");
	fprintf(f, "# shown (1 the highest), the ninth, the 8 kinds' levels and their 24 point counts (Final Tuned's titles);\n");
	fprintf(f, "# coins = profile, fighter, Final Tuned's challenge coins; money = profile, its fight money in G\n");
	fprintf(f, "%s\n", CHECKED);
	for (int p = 0; p < looks::PROFILES; p++)
	{
		std::vector<std::string> lines;   // (the profile's, as written: its check made of them)
		char b[160];
		auto put = [&](const std::string &l) { fprintf(f, "%s\n", l.c_str()); lines.push_back(l); };
		if (profiles[size_t(p)].edited) snprintf(b, sizeof b, "edited = %d", p), put(b);
		if (profiles[size_t(p)].money > 0) snprintf(b, sizeof b, "money = %d %lld", p, profiles[size_t(p)].money), put(b);
		for (int fi = 0; fi < VF4_FIGHTERS; fi++)
		{
			const Fighter &x = profiles[size_t(p)].fighters[size_t(fi)];
			if (x == Fighter{}) continue;
			snprintf(b, sizeof b, "fighter = %d %d %d %d %d ", p, fi, x.points, x.wins, x.losses);
			std::string l = b;
			for (int i = 0; i < 64; i++)
			{
				int v = 0;
				for (int k = 0; k < 4; k++) v |= int(x.owned.test(size_t(4 * (63 - i) + k))) << k;
				l += "0123456789ABCDEF"[v];
			}
			put(l);
			if (!(x.titles == naomi2::Vf4CardTitles{}))
			{
				const naomi2::Vf4CardTitles &t = x.titles;
				snprintf(b, sizeof b, "titles = %d %d %d %d %d", p, fi, t.games, t.show, int(t.god));
				l = b;
				for (uint8_t v : t.level) l += " " + std::to_string(v);
				for (int i = 0; i < 24; i++) l += " " + std::to_string(t.pt[i / 3][i % 3]);
				put(l);
			}
			if (x.coins) snprintf(b, sizeof b, "coins = %d %d %d", p, fi, x.coins), put(b);
		}
		if (!lines.empty()) fprintf(f, "check = %d %016llX\n", p, (unsigned long long)check_of(p, lines));
	}
	for (const std::string &l : other) fprintf(f, "%s\n", l.c_str());
	return close_and_replace(f, tmp, path);
}

Earned played(Fighter &f, int fighter, bool won, bool vs_person, const std::array<std::vector<uint8_t>, 4> &lists, bool ranked,
              const std::vector<uint8_t> &game)
{
	Earned e;
	e.fighter = fighter;
	e.rank_was = rank_of(f.points);
	// (from 1st dan on nothing from the computer, won or lost, as at the arcade (GitHub issue 8; the owner, 15 Dec): its
	// wins bring items still)
	if (!vs_person && e.rank_was >= FIRST_DAN) ranked = false;
	if (won)
	{
		f.wins++;
		if (ranked) f.points += vs_person ? 2 : 1;
	}
	else
	{
		f.losses++;
		if (ranked && e.rank_was >= FIRST_DAN) f.points = std::max(f.points - 1, rank_start(e.rank_was));
	}
	e.rank_now = rank_of(f.points);
	// an item for the win, and one for each new rank: from those not earned yet, every one as likely
	int give = (won ? 1 : 0) + std::max(0, e.rank_now - e.rank_was);
	std::vector<uint8_t> locked;
	for (const std::vector<uint8_t> &l : lists)
		for (uint8_t i : l)
			if (!f.owned.test(i) && std::find(locked.begin(), locked.end(), i) == locked.end() && std::find(game.begin(), game.end(), i) == game.end())
				locked.push_back(i);
	static std::mt19937 rng{std::random_device{}()};
	while (give-- > 0 && !locked.empty())
	{
		const size_t k = rng() % locked.size();
		f.owned.set(locked[k]);
		e.items.push_back(locked[k]);
		locked.erase(locked.begin() + long(k));
	}
	return e;
}

Vf4Look allowed(const Fighter &f, const Vf4Look &l)
{
	Vf4Look a = l;
	for (uint8_t &i : a.item)
		if (i && !f.owned.test(i)) i = 0;
	for (uint8_t &i : a.b.item)   // (costume B's own too)
		if (i && !f.owned.test(i)) i = 0;
	const int r = rank_of(f.points);
	if (r < VF1_RANK) a.vf1 = false;
	if (r < MOVES_RANK) a.moves = 0;
	return a;
}

bool Watch::field(const naomi2::Vf4Fight &f, std::vector<Result> &results)
{
	results.clear();
	// (who's at the keys, as whom: at the first round's Ready; at the match's end the loser's at the keys no more)
	if (f.phase == 9 && f.rounds[0] == 0 && f.rounds[1] == 0)
	{
		in_match = f.human[0] || f.human[1];
		for (int p = 0; p < 2; p++) human[p] = f.human[p], fighter[p] = f.fighter[p];
	}
	const bool ended = f.phase == 15 && last_phase != 15 && in_match;
	last_phase = f.phase;
	if (!ended) return false;
	in_match = false;
	if (f.rounds[0] == f.rounds[1]) return false;   // (a draw)
	const int winner = f.rounds[0] > f.rounds[1] ? 0 : 1;
	for (int p = 0; p < 2; p++)
		if (human[p] && fighter[p] >= 0 && fighter[p] < VF4_FIGHTERS && fighter[p] != 13)   // (13: Dural, not a card's)
			results.push_back({p, fighter[p], winner == p, human[1 - p]});
	return !results.empty();
}

} // namespace unlocks
