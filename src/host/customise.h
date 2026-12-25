// Game > Customise: a screen of its own (as the consoles' and VF5's customise screens), the fighter's look on the left
// (the fighter, the costume shown, a category, its items or colours in a grid) and the fighter on the right, live
// (vf4_preview.h, drawn by the host into the box with id "picture"). assets/ui/customise.rcss lays it out.
#pragma once
#include "menu.h"
#include "../naomi2/vf4_patch.h"
#include "looks.h"
#include "swatches.h"
#include "unlocks.h"

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace customise {

// The picture's own camera distance (vf4_preview.h's camera()): nearer than this, the 3D camera stays here and the
// picture's enlarged instead (most versions aim the camera at the hips themselves, so coming in leaves the head and the
// shoes out); from this far there's room over the tallest head for the head views to keep every fighter's eyes at one
// height on the screen
inline constexpr float PICTURE_AT = 3.6f;

struct Host
{
	game_menu &menu;
	looks::Book &book;                                             // (the profiles' looks: the one edited, chosen on the screen)
	std::function<bool(int fighter)> in_game;                      // the version has this fighter (none: all)
	bool items_work = true;                                       // (false: a cart, with no item models)
	int colours = 16;                                             // a color's values, as made included (vf4_custom_colours)
	bool vf1 = false;                                             // the VF1 model can be chosen (vf4_custom_vf1)
	bool moves = false;                                           // and change moves (vf4_custom_moves)
	bool hair_eyes = true;                                        // hair and eye colours (vf4_custom_hair_eyes: not the first VF4)
	bool own_hair_eyes = false;                                   // hair and eye colours of the player's own (vf4_custom_own_eyes: Evolution and Final Tuned)
	bool own_colours = true;                                      // colours of the player's own (vf4_custom_own_colours: not the first VF4)
	std::function<std::vector<uint8_t>(int fighter, int place)> items;   // a place's items (vf4_custom_items)
	std::function<std::vector<uint8_t>(int fighter, int costume)> items_not_on;   // those a costume has no model for (vf4_items_not_on); null: none
	std::function<void()> changed;                                // a look changed: saved, and the game's
	std::function<void(int fighter, int costume, const naomi2::Vf4Look &look)> show;   // what the picture's to show
	std::function<int()> status;                                  // the picture: 0 none yet, 1 loading, 2 showing, 3 none to be had
	std::function<void(SDL_Renderer *, const SDL_FRect &)> picture;
	std::function<void(float yaw, float distance, float height)> camera;   // the picture's camera (vf4_preview.h); height: the
	                                                              // point of the picture at the box's middle, 0 its top, 1 its foot
	std::function<float()> shown;                                 // the part of the picture's height the box shows, unenlarged
	// the stage behind the fighter (vf4_stages' numbers; empty: none to choose, the version has no stage word), the one
	// shown, and a change to it (saved in the settings, and the picture's)
	std::vector<int> stages;
	int stage = -1;   // (-1: none, the fighter on a plain backdrop)
	std::function<void(int stage)> stage_changed;
	// a fighter and costume's color swatches (swatches.h): false while they're being made
	std::function<bool(int fighter, int costume, swatches::Set &)> swatch;
	// A profile's fighter's progress (unlocks.h): rank, record and items earned, kept whatever the setting
	std::function<const unlocks::Fighter *(int profile, int fighter)> earned;
	// Cheats > All items open: true, nothing locked (what's earned still shown, and still counting)
	std::function<bool()> all_open;
	// An item Final Tuned gives a profile's player itself (with a card, offline: vf4_card_awards), not a win: its help
	// says so
	std::function<bool(int profile, int fighter, int item)> game_gives;
	// The profile's Card page (its name, team, comment, title and emblem: the host's); none: A renames it here
	std::function<void(int profile)> open_card;
	// The shop (Final Tuned): an item not earned yet bought with the profile's fight money. price: a fighter's item's,
	// in G (0: not for sale); money: a profile's; buy: the money taken and the item the profile's (false: it can't be)
	std::function<int(int fighter, int item)> price;
	std::function<long long(int profile)> money;
	std::function<bool(int profile, int fighter, int item)> buy;
};

// The screen (a page to push: menu.push(customise::page(host)))
menu_page page(Host &host);

// A fighter's name as the game's own screens print it ("Akira Yuki"), by the game's number
const char *fighter_name(int fighter);

// The fighters in the screen's order (the select's, Dural left out), by the game's numbers
std::vector<int> fighter_order();

} // namespace customise
