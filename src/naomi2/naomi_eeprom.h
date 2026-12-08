// The NAOMI main board's EEPROM (Maple::eeprom, 128 bytes): the BIOS's own record of the cabinet's settings, as the
// BIOS lays it out (documented by the reference, Flycast's naomi_flashrom.cpp):
//   0   CRC of bytes 2-17 (little-endian)       18  the same 18 bytes again
//   2   bit 0 vertical screen, bit 4 attract sound
//   3   the game's ID (4 characters: the ROM header's, offset 0x134)
//   7   9                                        8   bit 0 coin chute (individual), bits 4-5 the cabinet's players
//   9   coin setting, less 1 (26: free play)     10-17 the manual coin settings and sequences
//   36  the game's own record (its CRC, size, then the data twice)
// The BIOS fills its record in for a game whose ID isn't there; the game does its own.
#pragma once
#include <cstdint>
#include <vector>

namespace naomi2 {

uint16_t naomi_eeprom_crc(const uint8_t *buf, int size);

// Free play on (or, off, back to one coin one credit if it was on), in both copies with their CRCs. For a game whose
// ID isn't in it yet, the BIOS's record is first made as the BIOS would make it (its defaults, the cabinet from the
// ROM header), so the setting holds from the first start. rom: the game's image (its header at 0). players (1-4, 0 as
// it is): the cabinet's players, set each start (the VF4 versions' headers all give none at 0x429, so the BIOS's own
// record made one player's, and the game then ignored player 2's Start).
void naomi_eeprom_free_play(uint8_t ee[128], const std::vector<uint8_t> &rom, bool on, int players = 0);

} // namespace naomi2
