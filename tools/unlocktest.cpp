// unlocktest: Game > Items earned by playing (src/host/unlocks.h), every rank from 10th kyu to Champion, with no ROM
// and no window. A fighter climbs the whole ladder by won matches (against the computer, then a person): each rank
// reached once, in order, never skipped (against the computer up to 1st dan, nothing past it); an item for each win and one for each new rank, never one twice; the VF1
// model from 1st dan and the change moves' option 2 from 1st kyu; losses never take a rank away; unlocks.ini saved and
// read back after every match, as a restart would; and a match's end (unlocks::Watch) counted once, a draw for no one.
//   unlocktest [scratch folder]   (default /tmp)
#include "../src/host/unlocks.h"
#include "../src/host/i18n.h"

#include <cstdio>
#include <set>
#include <string>

static int fails = 0;
static void check(bool ok, const std::string &what)
{
	if (!ok) { fprintf(stderr, "unlocktest: FAIL %s\n", what.c_str()); fails++; }
}

// a fighter's items in its four places, as vf4_custom_items lists them (made up here: 1-60, 15 a place)
static std::array<std::vector<uint8_t>, 4> lists_of(int n)
{
	std::array<std::vector<uint8_t>, 4> l;
	for (int i = 1; i <= n; i++) l[size_t((i - 1) % 4)].push_back(uint8_t(i));
	return l;
}

// One climb from no points to past Champion, saving and loading unlocks.ini after each match
static void climb(const std::string &ini, bool vs_person, int pool)
{
	const char *how = vs_person ? "against a person" : "against the computer";
	const auto lists = lists_of(pool);
	std::remove(ini.c_str());
	unlocks::Book book;
	check(!book.load(ini), "no unlocks.ini at the start");
	std::vector<int> reached(unlocks::RANKS, 0);
	reached[0] = 1;
	int wins = 0, items = 0;
	std::set<int> seen;
	for (int m = 0; m < 2000; m++)
	{
		unlocks::Fighter &f = book.profiles[2].fighters[5];
		const bool won = m % 5 != 4;   // (a loss every fifth match)
		const unlocks::Fighter before = f;
		const unlocks::Earned e = unlocks::played(f, 5, won, vs_person, lists);
		check(e.rank_now >= e.rank_was, std::string("no rank lost ") + how);
		check(e.rank_now - e.rank_was <= 1, std::string("one rank at a time ") + how);
		if (!won) check(f.points >= before.points - 1 && e.rank_now == e.rank_was, "a loss takes no rank");
		if (!won && e.rank_was < unlocks::FIRST_DAN) check(f.points == before.points, "a loss at a kyu rank takes no points");
		// (play as it comes is never taken for an edited save: online, one implausible fighter zeroes a card's records)
		check(unlocks::plausible(f) && unlocks::plausible(unlocks::rank_of(f.points), f.wins), "real play always plausible, match " + std::to_string(m) + " " + how);
		if (e.rank_now > e.rank_was) reached[size_t(e.rank_now)]++;
		wins += won;
		const size_t want = std::min<size_t>(size_t((won ? 1 : 0) + e.rank_now - e.rank_was), size_t(pool - items));
		check(e.items.size() == want, "an item a win and one a new rank, match " + std::to_string(m) + " " + how);
		for (uint8_t i : e.items)
		{
			check(seen.insert(i).second, "item " + std::to_string(i) + " earned twice " + how);
			check(i >= 1 && i <= pool, "an item from the fighter's lists");
		}
		items += int(e.items.size());
		check(int(f.owned.count()) == items, "owned matches the items earned");
		// the VF1 model and option 2 of a change move, from their ranks on
		naomi2::Vf4Look l{};
		l.vf1 = true;
		l.moves = 3;
		const naomi2::Vf4Look a = unlocks::allowed(f, l);
		check(a.vf1 == (e.rank_now >= unlocks::VF1_RANK), "VF1 from 1st dan, at rank " + std::to_string(e.rank_now));
		check((a.moves != 0) == (e.rank_now >= unlocks::MOVES_RANK), "change moves' option 2 from 1st kyu");
		// a restart: saved, read back into a book of its own
		book.save(ini);
		unlocks::Book back;
		check(back.load(ini), "unlocks.ini read back");
		check(back.profiles[2].fighters[5] == f, "unlocks.ini keeps points, wins, losses and items, match " + std::to_string(m));
		check(back.profiles[0].fighters[5] == unlocks::Fighter{} && back.profiles[2].fighters[4] == unlocks::Fighter{},
		      "other profiles and fighters untouched");
		book = back;
	}
	const unlocks::Fighter &f = book.profiles[2].fighters[5];
	// (against the computer 1st dan is the top: nothing counts from there, won or lost; its wins bring items still)
	const int top = vs_person ? unlocks::RANKS - 1 : unlocks::FIRST_DAN;
	check(unlocks::rank_of(f.points) == top, std::string(vs_person ? "Champion" : "1st dan") + " reached " + how);
	if (!vs_person) check(f.points == unlocks::rank_start(unlocks::FIRST_DAN), "the points at 1st dan stay as they were against the computer");
	for (int r = 0; r <= top; r++)
		check(reached[size_t(r)] == 1, "rank " + std::to_string(r) + " reached once " + how + " (" + std::to_string(reached[size_t(r)]) + ")");
	check(items == std::min(pool, wins + top), std::string("every item earned ") + how);
	std::remove(ini.c_str());
}

int main(int argc, char **argv)
{
	const std::string dir = argc > 1 ? argv[1] : "/tmp";
	// the ladder's names and points: 10th kyu, 1st kyu, 1st dan, 10th dan, Warrior, Champion
	struct { int rank, points; const char *name; } L[] = {
		{0, 0, "10th kyu"}, {9, 18, "1st kyu"}, {10, 20, "1st dan"}, {11, 24, "2nd dan"}, {19, 128, "10th dan"},
		{20, 150, "Warrior"}, {29, 438, "Hero"}, {30, 480, "Champion"}};
	for (const auto &x : L)
	{
		check(unlocks::rank_name(x.rank) == x.name, "rank " + std::to_string(x.rank) + " is " + x.name + ", not " + unlocks::rank_name(x.rank));
		check(unlocks::rank_start(x.rank) == x.points, std::string(x.name) + " from " + std::to_string(x.points) + " points");
		check(unlocks::rank_of(x.points) == x.rank && (x.points == 0 || unlocks::rank_of(x.points - 1) == x.rank - 1), std::string(x.name) + "'s edge");
	}
	check(unlocks::rank_of(100000) == unlocks::RANKS - 1, "nothing past Champion");
	climb(dir + "/unlocktest-unlocks.ini", false, 60);
	climb(dir + "/unlocktest-unlocks.ini", true, 60);
	climb(dir + "/unlocktest-unlocks.ini", false, 0);   // (a fighter with no items: ranks only)

	// a match's end: noted at the first round's Ready, counted once at phase 15, a draw for no one, Dural for no one
	unlocks::Watch w;
	std::vector<unlocks::Watch::Result> r;
	auto fight = [](uint32_t phase, int r0, int r1, int f0 = 3, bool h1 = false) {
		naomi2::Vf4Fight f;
		f.phase = phase, f.human[0] = true, f.human[1] = h1, f.fighter[0] = f0, f.fighter[1] = 7, f.rounds[0] = r0, f.rounds[1] = r1;
		return f;
	};
	check(!w.field(fight(9, 0, 0), r), "Ready ends nothing");
	check(!w.field(fight(10, 1, 0), r), "a round ends nothing");
	check(w.field(fight(15, 2, 0), r) && r.size() == 1 && r[0].won && !r[0].vs_person && r[0].fighter == 3, "a match won, once");
	check(!w.field(fight(15, 2, 0), r), "the same end not counted twice");
	check(!w.field(fight(14, 2, 0), r) && !w.field(fight(15, 2, 0), r), "nor after the phase comes back, with no Ready between");
	w.field(fight(9, 0, 0, 3, true), r);
	check(w.field(fight(15, 1, 2, 3, true), r) && r.size() == 2 && !r[0].won && r[1].won && r[0].vs_person, "versus: both counted");
	w.field(fight(9, 0, 0), r);
	check(!w.field(fight(15, 1, 1), r), "a draw for no one");
	w.field(fight(9, 0, 0, 13), r);
	check(!w.field(fight(15, 2, 0, 13), r), "Dural for no one");

	// Final Tuned's own awards, offline with a card: the items the game gives never drawn for a win; coins and money
	// kept in unlocks.ini, and a file from before them read the same
	{
		const auto lists = lists_of(40);
		std::vector<uint8_t> game;
		for (int i = 1; i <= 40; i += 2) game.push_back(uint8_t(i));
		unlocks::Fighter f;
		for (int m = 0; m < 200; m++) unlocks::played(f, 0, true, false, lists, true, game);
		bool none = true;
		for (uint8_t i : game) none = none && !f.owned.test(i);
		check(none && int(f.owned.count()) == 20, "a win draws only the items the game can't give");
		const std::string ini = dir + "/unlocktest-awards.ini";
		{
			FILE *o = fopen(ini.c_str(), "w");
			fprintf(o, "fighter = 1 3 25 12 4 %s\nshop = 1 7 9\n", std::string(62, '0').append("0A").c_str());
			fclose(o);
		}
		unlocks::Book old;
		check(old.load(ini), "an unlocks.ini from before coins and money read");
		const unlocks::Fighter &of = old.profiles[1].fighters[3];
		check(of.points == 25 && of.wins == 12 && of.losses == 4 && of.owned.count() == 2 && of.owned.test(1) && of.owned.test(3) &&
		      of.coins == 0 && old.profiles[1].money == 0, "...unchanged, nothing lost");
		old.profiles[1].fighters[3].coins = 3;
		old.profiles[1].money = 123450;
		old.save(ini);
		unlocks::Book back;
		check(back.load(ini) && back.profiles[1].fighters[3] == old.profiles[1].fighters[3] && back.profiles[1].money == 123450 &&
		      back.profiles[0].money == 0, "coins and money (past the card's 3,150 G) kept");
		check(back.other.size() == 1 && back.other[0] == "shop = 1 7 9", "a later build's line kept as it was");
		std::remove(ini.c_str());
	}

	if (fails) { fprintf(stderr, "unlocktest: %d failed\n", fails); return 1; }
	printf("unlocktest: every rank from 10th kyu to Champion once, items and saves right\n");
	return 0;
}
