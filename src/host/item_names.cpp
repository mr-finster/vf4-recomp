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
// (12 Dec: checked against the 2004 Final Tuned master guides' Change Moves lists, which have A1, A2, B1 and B2 for
// every fighter but Pai, Aoi, Lei-Fei and Vanessa (their pages are gone): Shun's A had its two the wrong way round,
// Jacky's B and Lion's named the wrong moves, Jeffry's said Stump, Lau's B left out the stance; Sarah's and Goh's
// last ones were missing. Those four fighters' are as they were, unchecked)
const char *const MOVES[16][4] = {
	{"Mid Punch (6P)", "Elbow (6P)", "Standing Knee (K+G)", "Jumping Knee (K+G)"},                          // Akira
	{"Crescent Heel (4K+G)", "Spin Edge Kick (4K+G)", "Spinning Scarecrow (K+G)", "Spin Kick (K+G)"},                // Sarah
	{"Kosouken (4P)", "Koenhekiken (4P)", "Kokyakuhaiten (Tiger Stance, K)", "Low Sweep (Tiger Stance, K)"},                           // Lau
	{"Ohsougeki (4P)", "Backfist (4P)", "Knuckle (6P)", "Suikoubougetsu (6P)"},                            // Shun
	{"Elbow Stomp (4P)", "Elbow Stomp, VF4's (4P)", "Body Stab (P+K)", "Hell Stab (P+K)"},                 // Jeffry
	{"Double Palm (4P)", "Jouhachuushou (4P)", "Punch (P)", "Chuutenshou (P)"},                            // Pai
	{"Stepping Middle Kick (66K)", "Dash Hammer Kick (66K)", "Fake Elbow Back Knuckle (2K, P P)", "Fake Toe Slant (2K, P)"},      // Jacky
	{"Yougeki (2_3P)", "Ganzanha (2_3P)", "Heavy Circular Kick (46K)", "Doukudaki (46K)"},                 // Kage
	{"Knee, on into Kanbo (6K)", "Knee (6K)", "Niinyou (4P P)", "Tenshintourourenkyaku (4P P K)"},                                 // Lion
	{"Knee Lift (6K)", "Knee Blast (6K)", "Push Up (6P+K)", "Tomahawk Flash (6P+K)"},                      // Wolf
	{"Elbow Strike (66P+K)", "Turning Elbow Strike (66P+K)", "High Kick, High Strike (K P)", "High Kick, High Kick (K K)"},   // Aoi
	{"Single Palm (2_6P)", "Souryuushukkai (2_6P)", "Punch (P)", "Teishitsushouken (P)"},                  // Lei-Fei
	{nullptr, nullptr, "Intercept Body Blow (G+2P)", "Body Hook (G+2P)"},                                  // Vanessa
	{nullptr, nullptr, nullptr, nullptr},                                                                  // Dural
	{"Tettsui (4P)", "Chiryuusatsu (4P)", "Tsuchigumo (66P+G)", "Onigumo (66P+G)"},                                                // Goh
	{"Rising Upper (2_3P)", "Rising Elbow (2_3P)", "Body Smash (Slipping Left, P)", "Flicker Jab (Slipping Left, P)"},   // Brad (B: a tester's, 12 Dec; the Flicker Jab goes on into Chopping Blow: P, charge P, or P P)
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
