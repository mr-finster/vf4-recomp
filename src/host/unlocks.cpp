// Items earned by playing (unlocks.h)
#include "unlocks.h"

#include <cstdlib>
#include "safe_write.h"
#include "i18n.h"
#include "text.h"

#include <algorithm>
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
	while (fgets(line, sizeof line, f))
	{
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
	return true;
}

void Book::save(const std::string &path) const
{
	const std::string tmp = path + ".tmp";
	FILE *f = fopen(tmp.c_str(), "w");
	if (!f) return;
	fprintf(f, "# Items earned by playing: fighter = profile, fighter, rank points, wins, losses, the items earned\n");
	fprintf(f, "# (64 hex digits, a bit an item by its number, item 255's first); titles = profile, fighter, versus games,\n");
	fprintf(f, "# shown (1 the highest), the ninth, the 8 kinds' levels and their 24 point counts (Final Tuned's titles)\n");
	for (int p = 0; p < looks::PROFILES; p++)
		for (int fi = 0; fi < VF4_FIGHTERS; fi++)
		{
			const Fighter &x = profiles[size_t(p)].fighters[size_t(fi)];
			if (x == Fighter{}) continue;
			fprintf(f, "fighter = %d %d %d %d %d ", p, fi, x.points, x.wins, x.losses);
			for (int i = 0; i < 64; i++)
			{
				int v = 0;
				for (int b = 0; b < 4; b++) v |= int(x.owned.test(size_t(4 * (63 - i) + b))) << b;
				fputc("0123456789ABCDEF"[v], f);
			}
			fputc('\n', f);
			if (!(x.titles == naomi2::Vf4CardTitles{}))
			{
				const naomi2::Vf4CardTitles &t = x.titles;
				fprintf(f, "titles = %d %d %d %d %d", p, fi, t.games, t.show, int(t.god));
				for (uint8_t l : t.level) fprintf(f, " %d", l);
				for (int i = 0; i < 24; i++) fprintf(f, " %d", t.pt[i / 3][i % 3]);
				fputc('\n', f);
			}
		}
	close_and_replace(f, tmp, path);
}

Earned played(Fighter &f, int fighter, bool won, bool vs_person, const std::array<std::vector<uint8_t>, 4> &lists, bool ranked)
{
	Earned e;
	e.fighter = fighter;
	e.rank_was = rank_of(f.points);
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
			if (!f.owned.test(i) && std::find(locked.begin(), locked.end(), i) == locked.end()) locked.push_back(i);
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
