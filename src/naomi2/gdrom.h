// The NAOMI GD-ROM DIMM board, as the reference and MAME run it by default: at power-on the board reads the game's
// file from the disc (a CHD image of the player's own disc), decrypts it with DES using the key in the board's
// security PIC, and from then on serves it to the main board like a plain ROM cartridge (a read port and DMA, no
// compression). Nothing from the disc or the PIC is ever in this repo.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace naomi2 {

// A GD-ROM disc image (CHD, read with libchdr): 2048-byte data sectors by logical address, the high-density area's
// first track starting at 45000 as on the disc.
class GdDisc
{
public:
	~GdDisc();
	bool open(const std::string &path);
	bool read(uint32_t lba, uint8_t *out);   // one 2048-byte data sector
	std::string error;
	struct Track { int number = 0; std::string type; uint32_t frames = 0, pregap = 0, postgap = 0, chd_start = 0, lba = 0; };
	std::vector<Track> tracks;

private:
	void *chd = nullptr;
	uint32_t hunk_bytes = 0, frames_per_hunk = 0, cached_hunk = 0xFFFFFFFF;
	std::vector<uint8_t> hunk;
};

// The decrypted game image for a GD-ROM set: the PIC (in the set's zip) names the file and holds the key; the disc
// is the CHD next to the zip or in a folder named after the set. Empty on failure; err says why.
std::vector<uint8_t> gdrom_load_game(const std::string &game_zip, std::string &err);

// Whether the zip names a GD-ROM set this build knows (vf4tuned, vf4evo, vf4 and their revisions)
bool gdrom_is_set(const std::string &game_zip);
// The disc image a GD-ROM set needs ("gds-0036f.chd"; empty for another set), and where it is: in a folder named
// after the set beside the zip, or beside the zip (empty if neither)
std::string gdrom_disc_name(const std::string &game_zip);
std::string gdrom_disc_path(const std::string &game_zip);

} // namespace naomi2
