// Game > Customize: the items' names. The game has none (an item is a number in a fighter's list); these are the names
// fans gave them (the VF4 Evolution item guide's, checked against each item's picture), in English only.
#pragma once

namespace customise {

// A fighter's item by its number (the game's fighter number; the item's number in its list), as costume A or B shows
// it (some items are another thing in costume B): its name, or null if it has none yet
const char *item_name(int fighter, int number, int costume);

// Final Tuned's change moves: fighter's move A (slot 0) or B (1) as option 1 or 2, "Elbow (6P)"; null if it has none
// known (from the VF4 Final Tuned command lists' "Change Move" notes, virtuafighter.com)
const char *move_name(int fighter, int slot, int option);

} // namespace customise
