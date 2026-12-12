// Game > Customize's saved looks: profiles (one each for the players at this machine, more to choose from), each with
// a few named looks per fighter (as more than one VF.NET card), one of them worn; and share codes, a look as a short
// code to type or paste. Kept in looks.ini in the data folder (the old settings.ini look_N lines taken into profile
// 1's first look of each fighter).
#pragma once
#include "../naomi2/vf4_patch.h"

#include <array>
#include <cstdint>
#include <string>

namespace looks {

constexpr int SLOTS = 6;      // looks per fighter in a profile
constexpr int PROFILES = 4;
constexpr size_t MAX_NAME = 12, MAX_PROFILE_NAME = 64;   // (a look's name: online_menu's name letters; a profile's, its card's: 19 of the card's bytes (vf4_card_name_bytes), kept to 64 of UTF-8)
constexpr size_t MAX_TEAM = 64;   // (a profile's team: 20 of the game's bytes (VF4_CARD_TEAM_BYTES), kept to 64 of UTF-8)
constexpr size_t MAX_COMMENT = 72;   // (24 of the game's bytes, to 72 of UTF-8)
constexpr int EMBLEMS = 174;      // (Final Tuned's)

struct Slot
{
	std::string name;   // (empty: unnamed, shown by its number)
	naomi2::Vf4Look look;
	bool operator==(const Slot &o) const { return name == o.name && look == o.look; }
};

struct Profile
{
	std::string name;
	std::string team;   // (Final Tuned's card panels: the team its round 1 band shows, and the emblem under the name, 1-174, 0 none)
	std::string comment;   // (said in Final Tuned's bottom bar as the fight's intro starts, as VF.NET's PR was)
	int emblem = 0;
	int title = 0;      // (Final Tuned's title shown: 0 the highest level's, 1-7 a kind's (Vf4Card::title_show's 0-6), 8 none)
	std::array<std::array<Slot, SLOTS>, naomi2::VF4_FIGHTERS> slots{};
	std::array<uint8_t, naomi2::VF4_FIGHTERS> active{};   // (the look each fighter wears: an index into slots)
	naomi2::Vf4Look &worn(int fighter) { return slots[size_t(fighter)][active[size_t(fighter)]].look; }
	const naomi2::Vf4Look &worn(int fighter) const { return slots[size_t(fighter)][active[size_t(fighter)]].look; }
};

struct Book
{
	std::array<Profile, PROFILES> profiles;
	std::array<int, 2> player{0, 1};   // (each player's profile)
	Book();
	// looks.ini; false if there was none (the book as it was: the defaults, to be filled from the old look_N lines)
	bool load(const std::string &path);
	bool save(const std::string &path) const;   // (false: not saved, the file as it was)
	// What player 0 or 1 wears, by fighter; and whether anything's set at all (none: the game's code left as it was)
	std::array<naomi2::Vf4Look, naomi2::VF4_FIGHTERS> worn_by(int player) const;
	bool any() const;
};

// A look as a share code, e.g. "SR-4K7Q-9M2P-X3D0": the fighter's two letters, then 12 letters of Crockford's base 32
// (a version, the 4 items, 4 colors, hair and eyes, and a 10-bit check); 16 ("SR-4K7Q-9M2P-X3D0-7AQ2") for a Final
// Tuned look with an item past 127, a color past 15, the VF1 model or change moves. Typed in any case; I and L read as 1, O as 0.
std::string share_code(int fighter, const naomi2::Vf4Look &look);
bool read_code(const std::string &code, int &fighter, naomi2::Vf4Look &look);

} // namespace looks
