// Reading the player's own ROM files from their zips at run time (nothing from them is ever in this repo).
#pragma once
#include "rom_image.h"
#include <cstdint>
#include <string>
#include <vector>

namespace naomi2 {

// One file from a zip, found by name (stored or deflated). Empty on failure; err says why.
std::vector<uint8_t> zip_read(const std::string &zip, const std::string &name, std::string &err);
void zip_forget();   // the last zip read, kept for the next file from it, let go

struct RomSet
{
	std::vector<uint8_t> bios;     // 2 MB boot ROM (export BIOS epr-23608c, as the reference's Europe region)
	std::vector<uint8_t> serial;   // 132 bytes: the X76F100 ID chips' contents (x76f100_eeprom.bin)
	std::vector<uint8_t> eeprom;   // 128 bytes: the main board's EEPROM at power-on (main_eeprom.bin)
	std::string error, bios_zip;
	bool load(const std::string &game_zip);   // the BIOS zip (naomi2.zip) sits next to the game zip
	// The game's header says which regions it runs in (byte 0x428: bit 0 Japan, 1 USA, 2 export); the BIOS
	// refuses a game outside its own region (ERROR 02). Every version runs on the export BIOS: a game marked for
	// Japan only (the Evo disc) is let run there, its header byte set in memory, which also spares it the Japan
	// BIOS's 10 s "only in Japan" warning. VF4_JAPAN_BIOS=1 loads the Japan or USA BIOS for it instead (true
	// when the BIOS changed).
	bool fit_region(RomImage &game);
	// The region played in (Game > Region): its BIOS from naomi2.zip (Japan epr-23605c, USA epr-23607b, Export
	// epr-23608c), and the game's header marked as running there if it isn't (the bit added: the game's other regions
	// kept). False if that BIOS couldn't be read (the BIOS stays as it was).
	enum Region { JAPAN, USA, EXPORT, REGIONS };
	bool set_region(RomImage &game, int region);
	int region = EXPORT;           // (the one set: load's, fit_region's or set_region's)
};

const char *region_name(int region);   // "japan", "usa", "export" (settings.ini's)

} // namespace naomi2
