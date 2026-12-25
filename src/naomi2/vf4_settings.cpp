#include "vf4_settings.h"
#include "naomi_eeprom.h"

#include <cstring>

namespace naomi2 {

const SettingRange SETTING_RANGE[SETTING_COUNT] = {
	{0, 4}, {0, 3}, {0, 3}, {1, 5}, {1, 5}, {0, 2}, {0, 1}, {0, 1}, {0, 5}, {0, 2},
};

namespace {
constexpr uint32_t RECORD = 0x218;

// Each setting's byte, from the record's start (in Setting's order)
struct Layout { uint8_t at[SETTING_COUNT]; };
// Evolution (cart and disc) and Final Tuned
constexpr Layout EVO = {{0x0B, 0x0A, 0x09, 0x06, 0x05, 0x08, 0x0C, 0x0E, 0x0F, 0x07}};
// VF4 (cart and disc): the same, 3 bytes earlier
constexpr Layout VF4 = {{0x08, 0x07, 0x06, 0x03, 0x02, 0x05, 0x09, 0x0B, 0x0C, 0x04}};

const Layout *layout_of(const Board &board)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (rom.size() < 0x138) return nullptr;
	if (memcmp(&rom[0x134], "BFB", 4) == 0 || memcmp(&rom[0x134], "BHX", 4) == 0) return &EVO;
	if (memcmp(&rom[0x134], "BDM", 4) == 0) return &VF4;
	return nullptr;
}

// The record's size (as the copy's distance), when its CRC is right
uint32_t record_size(const uint8_t *sram)
{
	uint32_t size;
	memcpy(&size, sram + 0x200, 4);
	if (size == 0 || size > (sizeof Board::sram - RECORD) / 2) return 0;   // (a match's host sends it: any number)
	uint16_t crc;
	memcpy(&crc, sram + 0x1F8, 2);
	return crc == naomi_eeprom_crc(sram + RECORD, (int)size) ? size : 0;
}
}

bool vf4_settings_read(const Board &board, int v[SETTING_COUNT]) { return vf4_settings_read(board, board.sram, v); }
bool vf4_settings_write(Board &board, const int v[SETTING_COUNT]) { return vf4_settings_write(board, board.sram, v); }

bool vf4_settings_read(const Board &board, const uint8_t *sram, int v[SETTING_COUNT])
{
	const Layout *l = layout_of(board);
	if (!l || !record_size(sram)) return false;
	for (int i = 0; i < SETTING_COUNT; i++)
		v[i] = sram[RECORD + l->at[i]];
	return true;
}

bool vf4_settings_write(const Board &board, uint8_t *sram, const int v[SETTING_COUNT])
{
	const Layout *l = layout_of(board);
	const uint32_t size = l ? record_size(sram) : 0;
	if (!size) return false;
	for (int i = 0; i < SETTING_COUNT; i++)
	{
		if (v[i] < SETTING_RANGE[i].lo || v[i] > SETTING_RANGE[i].hi) continue;
		sram[RECORD + l->at[i]] = sram[RECORD + size + l->at[i]] = uint8_t(v[i]);
	}
	const uint16_t crc = naomi_eeprom_crc(sram + RECORD, (int)size);
	memcpy(sram + 0x1F8, &crc, 2);
	memcpy(sram + 0x208, &crc, 2);
	return true;
}

} // namespace naomi2
