// Items earned by playing (unlocks.h)
#include "unlocks.h"

#include <cstdlib>
#include "kept_file.h"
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
	FILE *f = kept::open(path, "r");
	if (!f) return false;
	char line[512];
	other.clear();
	bool checked = false;   // (written by a build that checks: else an older one's, or by hand from nothing, trusted)
	std::array<std::vector<std::string>, looks::PROFILES> mine;
	std::array<std::string, looks::PROFILES> check;
	std::array<bool, looks::PROFILES> edited_line{};   // (kept only with the "checked" line: an older build's write (its Reset) passes it on unknowing)
	// (the records against people, 19 Dec: lines of their own with a check of their own, so a build from before them
	// keeps both as they are (lines it doesn't know) and its own check, of the lines it does, still holds. Each says
	// the fighter's matches in all as it was written, snap, and this build's fighter lines end in " v", marked: so
	// what an older build did to the file since is told from what a hand did)
	std::array<std::vector<std::string>, looks::PROFILES> vmine;
	std::array<std::string, looks::PROFILES> vcheck;
	std::array<std::array<bool, VF4_FIGHTERS>, looks::PROFILES> versus_read{}, marked{};
	std::array<std::array<std::array<int, 2>, VF4_FIGHTERS>, looks::PROFILES> snap{};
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
			{   // versus = profile, fighter, wins, losses against people (the record shown); vcheck: those lines' own check
				int vp = -1, vf = -1, vw = 0, vl = 0, sw = -1, sl = -1;
				if (sscanf(l.c_str(), " versus = %d %d %d %d %d %d", &vp, &vf, &vw, &vl, &sw, &sl) >= 4)
				{
					if (vp >= 0 && vp < looks::PROFILES && vf >= 0 && vf < VF4_FIGHTERS)
					{
						Fighter &x = profiles[size_t(vp)].fighters[size_t(vf)];
						x.vs_wins = vw, x.vs_losses = vl;
						versus_read[size_t(vp)][size_t(vf)] = true;
						snap[size_t(vp)][size_t(vf)] = {sw, sl};   // (-1: a line without them, a day's builds: as the fighter's line says)
						vmine[size_t(vp)].push_back(l);
					}
					continue;
				}
				if (sscanf(l.c_str(), " vcheck = %d %31[0-9A-Fa-f]", &vp, hex) == 2)
				{
					if (vp >= 0 && vp < looks::PROFILES) vcheck[size_t(vp)] = hex;
					continue;
				}
			}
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
		// the items: 64 hex digits, item 255's first (and after them this build's mark, " v": its record against people
		// is in the file too. An older build reads the digits and no further)
		const char *h = line + n;
		marked[size_t(p)][size_t(fi)] = strlen(h) >= 66 && h[64] == ' ' && h[65] == 'v';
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
	kept::check(f, path);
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
		if (!vmine[size_t(p)].empty())
		{
			char want[32];
			snprintf(want, sizeof want, "%016llX", (unsigned long long)check_of(p, vmine[size_t(p)]));
			std::string got = vcheck[size_t(p)];
			for (char &c : got) c = char(toupper(uint8_t(c)));
			if (got != want) pr.edited = true;
		}
		// Each fighter's record against people, by what the file says of its history:
		// - no line of it and no mark: a save from before it. What it has is kept as that record, every match of it.
		// - the mark and its line, the matches in all as the line was written: this build's own last write.
		// - the mark without the line, or the matches not as the line says: a hand's (the lines taken out to have the
		//   computer's matches back in the record, or an older copy's put in): edited.
		// - its line and no mark: an older build wrote the file since and kept the line as it was. More matches now
		//   than the line was written with: that build's, counted as it counts them, into the record (which of them
		//   were against people it didn't keep; its points are checked against them). Fewer: its Progress > Reset, and
		//   what the fighter has since is that build's too. (Till this, a day: a few matches won on rc9 and then this
		//   build again, or a Reset there, and the profile said EDITED: a code review's.) As many or more, and points
		//   the record so counted couldn't have brought: a Reset there too, and as many matches played again (30 won
		//   against the computer, a Reset, 31 won against people: 62 points on a record of 1, EDITED; the next
		//   review's). The same Reset with points that fit is not told from play: the record keeps the old one's part.
		// - its line without the matches in all (a day's builds wrote it so): held to the matches there are.
		for (int fi = 0; fi < VF4_FIGHTERS; fi++)
		{
			Fighter &x = pr.fighters[size_t(fi)];
			const bool line = versus_read[size_t(p)][size_t(fi)], mark = marked[size_t(p)][size_t(fi)];
			const int sw = snap[size_t(p)][size_t(fi)][0], sl = snap[size_t(p)][size_t(fi)][1];
			if (!line)
			{
				if (mark && checked) pr.edited = true;
				x.vs_wins = x.wins, x.vs_losses = x.losses;
			}
			else if (sw < 0 || sl < 0) x.vs_wins = std::min(x.vs_wins, x.wins), x.vs_losses = std::min(x.vs_losses, x.losses);
			else if (mark) { if (x.wins != sw || x.losses != sl) pr.edited = true; }
			else if (x.wins < sw || x.losses < sl) x.vs_wins = x.wins, x.vs_losses = x.losses;
			else
			{
				const long long vw = (long long)x.vs_wins + (x.wins - sw), vl = (long long)x.vs_losses + (x.losses - sl);
				if (vw > x.wins || vl > x.losses || !plausible_points(x.points, int(vw))) x.vs_wins = x.wins, x.vs_losses = x.losses;
				else x.vs_wins = int(vw), x.vs_losses = int(vl);
			}
		}
		for (const Fighter &x : pr.fighters)
			if (!plausible(x)) pr.edited = true;
	}
	return true;
}

bool Book::save(const std::string &path) const
{
	if (kept::unread(path)) return true;   // (left as it is: kept_file.h)
	const std::string tmp = path + ".tmp";
	FILE *f = fopen(tmp.c_str(), "w");
	if (!f) return false;
	fprintf(f, "# Items earned by playing: fighter = profile, fighter, rank points, wins, losses, the items earned\n");
	fprintf(f, "# (64 hex digits, a bit an item by its number, item 255's first); titles = profile, fighter, versus games,\n");
	fprintf(f, "# shown (1 the highest), the ninth, the 8 kinds' levels and their 24 point counts (Final Tuned's titles);\n");
	fprintf(f, "# coins = profile, fighter, Final Tuned's challenge coins; money = profile, its fight money in G;\n");
	fprintf(f, "# versus = profile, fighter, wins, losses against people (the record shown; the fighter line's are every match),\n");
	fprintf(f, "# then every match's wins and losses as this line was written\n");
	fprintf(f, "%s\n", CHECKED);
	for (int p = 0; p < looks::PROFILES; p++)
	{
		std::vector<std::string> lines;   // (the profile's, as written: its check made of them)
		std::vector<std::string> vlines;  // (and its records against people, checked on their own: load's note)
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
			put(l + " v");   // (the mark: this fighter's record against people is in the file too, load's note)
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
			snprintf(b, sizeof b, "versus = %d %d %d %d %d %d", p, fi, x.vs_wins, x.vs_losses, x.wins, x.losses);
			fprintf(f, "%s\n", b);
			vlines.push_back(b);
		}
		if (!lines.empty()) fprintf(f, "check = %d %016llX\n", p, (unsigned long long)check_of(p, lines));
		if (!vlines.empty()) fprintf(f, "vcheck = %d %016llX\n", p, (unsigned long long)check_of(p, vlines));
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
	(won ? f.wins : f.losses)++;
	if (vs_person) (won ? f.vs_wins : f.vs_losses)++;   // (the record: against people only, as the arcade's)
	f.points = points_after(f.points, won, vs_person, ranked);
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
