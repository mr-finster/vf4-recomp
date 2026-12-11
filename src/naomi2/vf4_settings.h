// The arcade's own settings (its test menu's GAME ASSIGNMENTS), where each version keeps them: a byte each in the
// battery RAM's game record (the record at 0x218, its size at 0x1FC and 0x200, its CRC at 0x1F8 and 0x208, a copy
// of it right after). Found by changing each byte of the record and reading the test menu.
#pragma once
#include "board.h"

namespace naomi2 {

enum Setting { ENEMY_LEVEL, ENERGY_1P, ENERGY_VS, MATCH_1P, MATCH_VS, TIME_LIMIT, STAGE_SELECT, CONTINUE, VS_FINISH,
               TIME_VS, SETTING_COUNT };

// Each setting's values, as the record holds them (the test menu's): Enemy level 0-4 (very easy to very hard),
// energies 0-3 (180, 200, 220, 240), match counts 1-5 (rounds to win), time limit 0-2 (30, 45, 60 seconds), stage
// select 0-1 (random, selective), continue 0-1 (on, off), VS finish 0-5 (off, 1 to 5 wins). TIME_LIMIT is the game
// against the CPU's; TIME_VS, the byte before it, a versus round's (30, 45, 60 the same: the round's clock read with
// each value, Evolution's, and the first VF4's: a versus round's clock 30, 45, 60 with 0, 1, 2 at its byte 0x04)
struct SettingRange { int lo, hi; };
extern const SettingRange SETTING_RANGE[SETTING_COUNT];

// The settings now; false when the game hasn't made its record yet (a first start) or its CRC doesn't match
bool vf4_settings_read(const Board &board, int v[SETTING_COUNT]);
// Written into both copies, with the CRC made again; false as for read (nothing written)
bool vf4_settings_write(Board &board, const int v[SETTING_COUNT]);
// The same on a copy of the battery RAM (sizeof Board::sram bytes: an online match's blob), the board saying the version
bool vf4_settings_read(const Board &board, const uint8_t *sram, int v[SETTING_COUNT]);
bool vf4_settings_write(const Board &board, uint8_t *sram, const int v[SETTING_COUNT]);

} // namespace naomi2
