// The versions of Virtua Fighter 4 this build plays (Game > Version), and finding the player's own files for each:
// the version's zip (MAME's set), the BIOS zip naomi2.zip beside it and, for a disc version, its GD-ROM image (MAME's
// .chd) beside the zip or in a folder named after the set. Nothing from any of them is ever in this repo.
#pragma once
#include <string>
#include <vector>

namespace games {

struct Version
{
	const char *set;     // MAME's set name: the zip's name without .zip
	const char *name;    // the game's name, as the menus and the window show it (never translated)
	bool disc;           // a GD-ROM version (its .chd needed beside the zip)
};

// The versions, in the order Game > Version lists them: Evolution (the cart), Evolution (disc), Final Tuned, VF4
// (the cart), VF4 (disc)
const std::vector<Version> &all();
const Version *find(const std::string &set);
std::string set_of(const std::string &zip);      // a zip's set, by its file name ("/x/vf4tuned.zip" -> "vf4tuned")
std::string folder_of(const std::string &path);  // the folder a file is in, with its '/'

// Where a version's files are: its zip, or empty with why it isn't playable and the file that's missing (the
// menus say it in the player's language)
struct Where
{
	enum Why { FOUND, NOT_FOUND, NOT_A_SET, NO_BIOS, NO_DISC, NOT_A_ZIP };
	std::string zip;
	Why why = NOT_FOUND;
	std::string file;    // what's missing (NOT_FOUND, NO_BIOS, NO_DISC), the name not known (NOT_A_SET) or the zip wanted (NOT_A_ZIP)
	std::string found;   // (NOT_A_ZIP: what's there in its place, a .7z or a .rar, or one given a zip's name)
	bool ok() const { return why == FOUND; }
};
// The version found at the path the player added for it (if any), else in these folders, in order
Where locate(const Version &v, const std::vector<std::string> &folders, const std::string &added = {});
// A zip the player chose (Game > Add a version): which version it is (by its name: MAME's), and whether what it
// needs is beside it. v is null when the name isn't one of this build's sets.
Where check(const std::string &zip, const Version *&v);

} // namespace games
