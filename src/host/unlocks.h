// Items earned by playing (Cheats > All items open lifts the locks; progress counts either way), as the arcade's VF.NET cards gave them: each profile's fighters start with no
// items and earn them by winning, and climb the ranks from 10th kyu to 1st kyu, then 1st dan to 10th dan, then the
// titles Evolution and Final Tuned had above 10th dan (強者 Warrior ... 帝聖 Guardian, 小覇王 Hero, 覇王 Champion), a rank
// for each fighter (as a card each). One ladder for every version, as the progress is one: the first VF4's own titles
// branched (名人 or 帝王 after 覇王 by the win rate, on to 大帝 and 皇帝, as fans' guides have its Ver.C) and aren't kept. An item for each match won and one more for each new rank, at random from the
// fighter's items not yet earned; Final Tuned's VF1 model from 1st dan (as a card of Shodan and up had it), its change
// moves' option 2 from 1st kyu. Colors, hair and eyes are free. Kept in unlocks.ini in the data folder, by profile, so
// the same progress serves both Evolutions and Final Tuned (Final Tuned keeps every Evolution item at its number).
// The rules are this program's own: the arcade's were kept by Sega's VF.NET servers, long gone.
#pragma once
#include "looks.h"
#include "../naomi2/vf4_patch.h"

#include <array>
#include <bitset>
#include <cstdint>
#include <string>
#include <vector>

namespace unlocks {

constexpr int RANKS = 31;           // 0 10th kyu ... 9 1st kyu, 10 1st dan ... 19 10th dan, 20 強者 ... 30 覇王
constexpr int FIRST_KYU = 9, FIRST_DAN = 10, FIRST_TITLE = 20;
constexpr int VF1_RANK = FIRST_DAN;    // Final Tuned's VF1 model
constexpr int MOVES_RANK = FIRST_KYU;  // and its change moves' option 2

struct Fighter
{
	// rank points: a match won against the computer 1, against a person 2; one lost at a dan rank -1 (never below the
	// rank's start: no one's taken down a rank)
	int points = 0;
	int wins = 0, losses = 0;
	std::bitset<256> owned;   // (the items earned, by their number in the fighter's list)
	naomi2::Vf4CardTitles titles;   // (Final Tuned's titles, earned in versus between two cards: vf4_patch.h)
	bool operator==(const Fighter &) const = default;
};
struct Profile { std::array<Fighter, naomi2::VF4_FIGHTERS> fighters{}; };

int rank_of(int points);
int rank_start(int rank);          // (the points it begins at: 2 a kyu rank, then 4, 6, ... 20 a dan rank, 22 ... 42 a title)
std::string rank_name(int rank);   // "3rd kyu", "1st dan", "Warrior" (強者), in the language on now
// A rank as an unlock card's badge shows it: a kyu or dan rank its number over "KYU" or "DAN" (級, 段; 1st dan 初 in
// Japanese and Chinese), a title its name (word: true, in smaller type)
void rank_badge(int rank, std::string &big, std::string &small, bool &word);

struct Book
{
	std::array<Profile, looks::PROFILES> profiles{};
	bool load(const std::string &path);   // (false: none yet, all at the start)
	void save(const std::string &path) const;
};

// What a match brought a fighter
struct Earned
{
	int fighter = 0;
	int rank_was = 0, rank_now = 0;
	std::vector<uint8_t> items;   // (their numbers)
};
// A match played to its end: won or lost, against a person or the computer; lists: the fighter's items in each place
// (vf4_custom_items: the cart has the same lists, its items showing as colors only)
Earned played(Fighter &f, int fighter, bool won, bool vs_person, const std::array<std::vector<uint8_t>, 4> &lists, bool ranked = true);

// A look as it's worn: the items not earned taken off, the VF1 model below 1st dan, option 2 of a change move below
// 1st kyu
naomi2::Vf4Look allowed(const Fighter &f, const naomi2::Vf4Look &l);

// Matches' ends, from the fight as it stands each field (vf4_fight_read): who's at the keys, and as whom, noted at the
// first round's Ready (no rounds won yet), the result at the match's end (phase 15), once. A draw counts for no one.
struct Watch
{
	struct Result { int player = 0, fighter = 0; bool won = false, vs_person = false, ranked = true; };   // (ranked: off, a room's plain match: no rank points moved)
	// true when a match has just ended (results: each player at the keys)
	bool field(const naomi2::Vf4Fight &f, std::vector<Result> &results);
	void reset() { in_match = false; last_phase = ~0u; }

private:
	bool in_match = false;
	bool human[2] = {};
	int fighter[2] = {};
	uint32_t last_phase = ~0u;
};

} // namespace unlocks
