// Game > Customize: the items' names (item_names.h)
#include "item_names.h"

namespace customise {

namespace {
struct Name { int fighter, number; const char *a, *b; };
const Name NAMES[] = {
#include "item_names.inc"
};
} // namespace

// fighter: A option 1, A option 2, B option 1, B option 2 (null: not known)
const char *const MOVES[16][4] = {
	{"Mid Punch (6P)", "Elbow (6P)", "Standing Knee (K+G)", "Jumping Knee (K+G)"},                          // Akira
	{"Crescent Heel (4K+G)", "Spin Edge Kick (4K+G)", "Spinning Scarecrow (K+G)", nullptr},                // Sarah
	{"Kosouken (4P)", "Koenhekiken (4P)", "Kokyakuhaiten (K)", "Low Sweep (K)"},                           // Lau
	{"Backfist (4P)", "Ohsougeki (4P)", "Knuckle (6P)", "Suikoubougetsu (6P)"},                            // Shun
	{"Elbow Stump (4P)", "Elbow Stump, VF4's (4P)", "Body Stab (P+K)", "Hell Stab (P+K)"},                 // Jeffry
	{"Double Palm (4P)", "Jouhachuushou (4P)", "Punch (P)", "Chuutenshou (P)"},                            // Pai
	{"Stepping Middle Kick (66K)", "Dash Hammer Kick (66K)", "Smash Low Kick (2K)", "Toe Kick (2K)"},      // Jacky
	{"Yougeki (2_3P)", "Ganzanha (2_3P)", "Heavy Circular Kick (46K)", "Doukudaki (46K)"},                 // Kage
	{"Knee (6K)", "Jumping Knee (6K)", "Inyou (4P)", "Haitenkoushu (4P)"},                                 // Lion
	{"Knee Lift (6K)", "Knee Blast (6K)", "Push Up (6P+K)", "Tomahawk Flash (6P+K)"},                      // Wolf
	{"Elbow Strike (66P+K)", "Turning Elbow Strike (66P+K)", "High Kick, High Strike (K P)", "High Kick, High Kick (K K)"},   // Aoi
	{"Single Palm (2_6P)", "Souryuushukkai (2_6P)", "Punch (P)", "Teishitsushouken (P)"},                  // Lei-Fei
	{nullptr, nullptr, "Intercept Body Blow (G+2P)", "Body Hook (G+2P)"},                                  // Vanessa
	{nullptr, nullptr, nullptr, nullptr},                                                                  // Dural
	{"Tettsui (4P)", "Chiryusatsu (4P)", nullptr, nullptr},                                                // Goh
	{"Rising Upper (2_3P)", "Rising Elbow (2_3P)", nullptr, nullptr},                                      // Brad
};

const char *move_name(int fighter, int slot, int option)
{
	if (fighter < 0 || fighter >= 16 || slot < 0 || slot > 1 || option < 1 || option > 2) return nullptr;
	return MOVES[fighter][slot * 2 + option - 1];
}

const char *item_name(int fighter, int number, int costume)
{
	for (const Name &n : NAMES)
		if (n.fighter == fighter && n.number == number) return costume && n.b ? n.b : n.a;
	return nullptr;
}

} // namespace customise
