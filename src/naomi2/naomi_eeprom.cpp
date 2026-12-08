#include "naomi_eeprom.h"

#include <cstring>

namespace naomi2 {

uint16_t naomi_eeprom_crc(const uint8_t *buf, int size)
{
	// The BIOS's CRC: CRC-16-CCITT's polynomial, on a 32-bit register started at 0xDEBDEB00, the data fed in through
	// its low byte and 8 zero bits after it; the result is the register's top half
	uint32_t n = 0xDEBDEB00;
	auto shift8 = [&] {
		for (int c = 0; c < 8; c++)
			n = (n & 0x80000000) ? (n << 1) + 0x10210000 : n << 1;
	};
	for (int i = 0; i < size; i++)
	{
		n = (n & 0xFFFFFF00) + buf[i];
		shift8();
	}
	shift8();
	return uint16_t(n >> 16);
}

void naomi_eeprom_free_play(uint8_t ee[128], const std::vector<uint8_t> &rom, bool on, int players)
{
	if (rom.size() < 0x500)
		return;
	uint8_t rec[16];
	memcpy(rec, ee + 2, 16);
	if (memcmp(rec + 1, &rom[0x134], 4) != 0)
	{
		// a game the BIOS hasn't set up yet: its record as the BIOS makes it (the ROM header's cabinet: 0x429,
		// bit 1 two players; its own coin defaults when the header has them, 0x1E0)
		memcpy(rec + 1, &rom[0x134], 4);
		rec[5] = 9;
		const uint8_t cab = rom[0x429];
		rec[6] = (cab & 8) ? 0x30 : (cab & 4) ? 0x20 : (cab & 2) ? 0x10 : 0;
		const uint8_t *cf = &rom[0x1E0];
		if (cf[0] == 1)
		{
			rec[0] = uint8_t((cf[1] & 1) | 0x10);
			if (cf[2] == 1) rec[6] |= 1;
			rec[7] = uint8_t(cf[3] - 1);
			rec[8] = cf[6] ? cf[6] : 1;
			rec[9] = cf[4] ? cf[4] : 1;
			rec[10] = cf[5] ? cf[5] : 1;
			rec[11] = cf[7];
			for (int i = 0; i < 4; i++) rec[12 + i] = uint8_t(cf[8 + i * 2] | (cf[9 + i * 2] << 4));
		}
		else
		{
			rec[0] = 0x10;
			rec[7] = 0;
			rec[8] = rec[9] = rec[10] = 1;
			rec[11] = 0;
			for (int i = 0; i < 4; i++) rec[12 + i] = 0x11;
		}
	}
	if (players >= 1 && players <= 4) rec[6] = uint8_t((rec[6] & ~0x30) | (players - 1) << 4);
	if (on) rec[7] = 26;
	else if (rec[7] == 26) rec[7] = 0;
	if (memcmp(rec, ee + 2, 16) == 0 && memcmp(rec, ee + 20, 16) == 0)
		return;
	const uint16_t crc = naomi_eeprom_crc(rec, 16);
	for (int copy = 0; copy < 2; copy++)
	{
		uint8_t *p = ee + copy * 18;
		p[0] = uint8_t(crc);
		p[1] = uint8_t(crc >> 8);
		memcpy(p + 2, rec, 16);
	}
}

} // namespace naomi2
