#include "vf4_patch.h"
#include "naomi_eeprom.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <tuple>
#include <vector>

namespace naomi2 {
namespace { void ram_set(Board &board, uint32_t off, const void *v, uint32_t n); }   // (below: a write to main RAM, its page marked)
namespace {
// The ASCII letters whose font cells a language's own letters borrow while it's on (the game's text draws nothing
// past 0x7E, and nothing below 0x20): never in the messages, always kept out of comments (so both sides of a match write the same, whatever language is on)
constexpr char BORROWED[] = "`{}|~";
} // namespace

namespace {
// main RAM offsets (vf4evoct) of 4:3 constants: the projection's and view culling's aspect, the one the light-ray
// effect uses (left at 4:3 its rays shift against the widened 3D), and the stage camera's that maps the water's
// reflection and culls stage objects (left at 4:3 the harbour's water samples past its reflection at the sides,
// a white smear, its reflections sit in the wrong place, and boats pop in at the edges). Each is the aspect passed
// to the game's one projection function, by a different caller (the stage camera's is the one just before the
// light rays'). Evolution and Final Tuned have a fourth, in a function laid out as the light rays' (its 0x0000FFFF
// just before the aspect), that places effects: Final Tuned's forest pond's water, Evolution's falling petals. Left
// at 4:3 they came stretched sideways by the widening: the pond's surface past its banks, leaving holes of the dark
// background at its ends (the attract's overhead shots, worse the wider the shape). VF4 has no such function; its own
// fourth lays the reflection over the water (the harbour's, the ponds': left at 4:3 the reflection sits out of place and
// smears past where the 4:3 picture ends; issue 6, 16 Dec).
constexpr uint32_t ASPECT_OFFS[] = {0x029894, 0x092160, 0x090810, 0x0AC4C0};
constexpr uint32_t ASPECT_4_3 = 0x3FAAAAAB;    // 1.3333334f

// The same constants in the disc sets' programs, by game ID (header 0x134)
struct GameAspect { char id[4]; uint32_t offs[4]; };
const GameAspect DISC_ASPECTS[] = {
	{{'B', 'F', 'B', 0}, {0x029A34, 0x0946E0, 0x092D90, 0x0AEA20}},   // Evo (disc)
	{{'B', 'H', 'X', 0}, {0x02B834, 0x0B1530, 0x0AFB90, 0x0CB620}},   // Final Tuned
	{{'B', 'D', 'M', 0}, {0x020D84, 0x069E88, 0x0624DC, 0x0AC654}},   // VF4 (disc)
};

std::vector<uint32_t> aspect_offsets(const Board &board)
{
	static const char *const ws_offs = getenv("VF4_WS_OFFS");   // (read once: this runs every field)
	if (const char *e = ws_offs)       // for finding them: hex offsets, comma-separated
	{
		std::vector<uint32_t> v;
		for (const char *q = e; *q;)
		{
			char *end;
			v.push_back((uint32_t)strtoul(q, &end, 16) & 0x1FFFFFC);
			if (end == q) break;
			q = *end == ',' ? end + 1 : end;
		}
		return v;
	}
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (!board.cart.gdrom)   // the carts: Evolution's (BFB), VF4's (BDM, the same ID as its disc, other offsets)
	{
		if (rom.size() >= 0x138 && memcmp(&rom[0x134], "BDM", 4) == 0) return {0x020D84, 0x0693A8, 0x0619FC, 0x0A8D54};
		return {std::begin(ASPECT_OFFS), std::end(ASPECT_OFFS)};
	}
	if (rom.size() >= 0x138)
		for (const GameAspect &g : DISC_ASPECTS)
			if (memcmp(&rom[0x134], g.id, 4) == 0)
			{
				std::vector<uint32_t> v;
				for (uint32_t o : g.offs)
					if (o) v.push_back(o);
				return v;
			}
	return {};
}
}

bool vf4_shape_patch(Board &board, int shape)
{
	// the game's 4:3 and the wider shapes' values (only these are taken for the game's: anything else there isn't it)
	auto bits = [](int s) { const float f = shape_aspect(s); uint32_t u; memcpy(&u, &f, 4); return u; };
	// (Fit's values as written: the window's shape changes, so the one there may be an earlier one of ours)
	static std::atomic<uint32_t> fit_written{0};
	std::vector<uint32_t> offs = aspect_offsets(board);
	bool patched = !offs.empty();
	// (the value wanted, once for all the places: Fit's follows the window, which the main thread may resize meanwhile;
	// and Fit's value before it still ours in every place, not only the first: marked as the new one after the first
	// place was written, the other three of Final Tuned's four were left at the old one for good after a resize, the
	// 3D drawn with two aspects at once and not widened)
	const uint32_t want = (shape > SHAPE_4_3 && shape < SHAPE_COUNT) || shape == SHAPE_FIT ? bits(shape) : ASPECT_4_3;
	const uint32_t fit_was = fit_written;
	if (shape == SHAPE_FIT) fit_written = want;
	for (uint32_t off : offs)
	{
		uint32_t v;
		memcpy(&v, board.ram.data() + off, 4);
		bool ours = v == ASPECT_4_3 || v == want || (fit_was != 0 && v == fit_was);
		for (int s = 0; s < SHAPE_COUNT && !ours; s++) ours = v == bits(s);
		if (!ours)
		{
			patched = false;   // not the game program (the BIOS, or a test program)
			continue;
		}
		if (v != want)
		{
			memcpy(board.ram.data() + off, &want, 4);
			if (board.cpu.rec)
				board.cpu.rec->code_written(off, 4);
		}
		patched = patched && want != ASPECT_4_3;
	}
	return patched;
}

namespace {
// 16-bit words in main RAM: where, the game's own, the patched one
struct Word { uint32_t off; uint16_t was, now; };
struct GamePatch { char id[4]; Word words[3]; };
constexpr uint16_t WAIT_1800 = 0x0708;
const GamePatch NETWORK_PATCHES[] = {
	// Final Tuned: the network library's init saves its "network on" argument (mov r4,r9); make it mov #0,r9.
	// The result screen's 1,800-frame count is a mov.w constant.
	{{'B', 'H', 'X', 0}, {{0x07F42A, 0x6943, 0xE900}, {0x0206AC, WAIT_1800, 1}, {0, 0, 0}}},
	// Evo (disc): the same library (mov r4,r8 -> mov #0,r8) and the same result screen
	{{'B', 'F', 'B', 0}, {{0x074F68, 0x6843, 0xE800}, {0x02066A, WAIT_1800, 1}, {0, 0, 0}}},
	// VF4 (disc): an older library; the game checks its network byte for 1 twice (cmp/eq #1,r0), before the count
	// and after it. Compare with 127 instead, which it never holds.
	{{'B', 'D', 'M', 0}, {{0x02CC92, 0x8801, 0x887F}, {0x02CD1C, 0x8801, 0x887F}, {0x02CD98, WAIT_1800, 1}}},
};
} // namespace

bool vf4_network_patch(Board &board)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (!board.cart.gdrom || rom.size() < 0x138)      // the Evo cart shares Evo's game ID ("BFB") but not its code
		return false;
	for (const GamePatch &g : NETWORK_PATCHES)
	{
		if (memcmp(&rom[0x134], g.id, 4) != 0)
			continue;
		bool done = true;
		for (const Word &w : g.words)
		{
			if (!w.off)
				continue;
			uint16_t v;
			memcpy(&v, board.ram.data() + w.off, 2);
			if (v == w.was)
			{
				memcpy(board.ram.data() + w.off, &w.now, 2);
				if (board.cpu.rec)
					board.cpu.rec->code_written(w.off, 2);
			}
			else if (v != w.now)
				done = false;      // not loaded yet (the BIOS is still running)
		}
		return done;
	}
	return false;
}

bool vf4_card_patch(Board &board)
{
	// Each version's switches: Network, Advertise Connect, Card 1P, Card 2P (battery RAM offsets of the record's first
	// copy; found by changing each and reading the test menu), and its record's size (which tells the Evo cart from
	// the disc, both "BFB"). The Evo cart has three, and only in the Japan region (Game > Region): the third is
	// given twice.
	struct Switches { char id[4]; uint32_t size, at[4]; bool cart; };
	static const Switches SWITCHES[] = {
		{{'B', 'H', 'X', 0}, 0x32D4, {0x1830, 0x1831, 0x1842, 0x18CC}, false},   // Final Tuned
		{{'B', 'F', 'B', 0}, 0x23C0, {0x1830, 0x1831, 0x1842, 0x18CC}, false},   // Evo (disc): Final Tuned's places
		{{'B', 'D', 'M', 0}, 0x3450, {0x2FD6, 0x3104, 0x2FC4, 0x2FC5}, false},   // VF4 (disc)
		{{'B', 'F', 'B', 0}, 0x23A4, {0x1768, 0x1769, 0x177A, 0x177A}, true},   // Evo (cart), Japan region
	};
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (rom.size() < 0x138)
		return false;
	constexpr uint32_t RECORD = 0x218;
	uint8_t *sram = board.sram;
	uint32_t record;
	memcpy(&record, sram + 0x1FC, 4);
	const Switches *sw = nullptr;
	for (const Switches &s : SWITCHES)
		if (memcmp(&rom[0x134], s.id, 4) == 0 && s.size == record && s.cart == !board.cart.gdrom) sw = &s;
	if (!sw)
		return false;
	bool on = false;
	for (uint32_t o : sw->at)
		on = on || sram[o] != 0;
	uint32_t size;
	memcpy(&size, sram + 0x1FC, 4);
	if (!on || size != sw->size)
		return false;
	uint16_t crc;
	memcpy(&crc, sram + 0x1F8, 2);
	if (crc != naomi_eeprom_crc(sram + RECORD, (int)size))
		return false;   // (the game in the middle of writing it, or not its record: left alone)
	for (uint32_t o : sw->at)
		sram[o] = sram[o + size] = 0;
	crc = naomi_eeprom_crc(sram + RECORD, (int)size);
	memcpy(sram + 0x1F8, &crc, 2);
	memcpy(sram + 0x208, &crc, 2);
	return true;
}

namespace {
// The select's slot list and the players' cursors (a byte each: the slot), in main RAM
struct Select { uint32_t slots, cursors; };
bool select_of(const Board &board, Select &s)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (rom.size() < 0x138) return false;
	const bool vf4 = memcmp(&rom[0x134], "BDM", 4) == 0, evo = memcmp(&rom[0x134], "BFB", 4) == 0;
	if (!board.cart.gdrom)
	{
		if (vf4) s = {0x170FD8, 0x33FCB0};        // VF4 (cart)
		else s = {0x247B84, 0x31475C};             // Evo (cart)
		return true;
	}
	if (evo) { s = {0x252AC4, 0x314794}; return true; }   // Evo (disc)
	if (vf4) { s = {0x175BD8, 0x33FCB8}; return true; }   // VF4 (disc)
	return false;
}
constexpr int SLOTS_MOST = 18;
constexpr uint8_t DURAL = 13;
constexpr uint32_t ALL_THREE = NAOMI_BTN0 | NAOMI_BTN1 | NAOMI_BTN2;

// Final Tuned: its list (0x2997C0) has no slot of Dural's (Akira's first). Each player's fighter is a word
// (0x2926E0 + 4 x player) the select writes as the cursor moves, and the pick takes it; and as the select ends (its
// screen number, at 0x243148, going from 3 to 4) the game works each player's fighter out from the list again. So on
// the select only (screen 3 and the select's own flag at 0x29928C 1: both other everywhere else, the attract, the
// mode screen after it, a fight), a player of Cheats > Dural's pressing a button that picks has their word made
// Dural's, and the slot under their cursor too, its own fighter kept, plus one, in the record's third byte (always
// 0 otherwise). Once the game is past the select's end (any screen but 3 and 4) the slot is put back.
bool dural_final_tuned(Board &board, int players)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (!board.cart.gdrom || rom.size() < 0x138 || memcmp(&rom[0x134], "BHX", 4) != 0) return false;
	constexpr uint32_t SLOTS = 0x2997C0, CURSORS = 0x3778DC, FIGHTER = 0x2926E0, SCREEN = 0x243148, ON_SELECT = 0x29928C;
	uint8_t *r = board.ram.data();
	auto slot = [&](int k) { return r + SLOTS + 12 * k; };
	uint32_t name;   // (the list in place: its first slot's name "AKIRA")
	memcpy(&name, slot(0) + 4, 4);
	name &= 0x1FFFFFF;
	if (name + 6 > board.ram.size() || memcmp(r + name, "AKIRA", 6) != 0) return false;
	auto written = [&](uint32_t at) { if (board.cpu.rec) board.cpu.rec->code_written(at & ~3u, 4); };
	const int screen = r[SCREEN];
	if (screen != 3 && screen != 4)   // (past the select: any slot made Dural's put back)
	{
		for (int k = 0; k < SLOTS_MOST; k++)
			if (slot(k)[0] == 1 && slot(k)[2] != 0)
			{
				slot(k)[1] = uint8_t(slot(k)[2] - 1);
				slot(k)[2] = slot(k)[3] = 0;
				written(SLOTS + 12 * k);
			}
		return true;
	}
	// A slot made Dural's keeps, in its byte 3, which players asked (bit 0, bit 1): a player who leaves it is taken
	// off, and a slot nobody's asking for any more is put back. A player on it who didn't ask keeps the slot's own
	// fighter, so the other player picking the same fighter normally doesn't get Dural too.
	if (screen == 3 && r[ON_SELECT] == 1)
	{
		if (players)
			for (int p = 0; p < 2; p++)
			{
				if (!(players >> p & 1) || !(board.maple.buttons[p] & (ALL_THREE | NAOMI_START))) continue;   // (as they pick)
				const int c = r[CURSORS + p];
				if (c >= SLOTS_MOST || slot(c)[0] != 1) continue;
				int32_t f;
				memcpy(&f, r + FIGHTER + 4 * p, 4);
				if (slot(c)[1] != DURAL)
				{
					if (f != slot(c)[1]) continue;   // (the word isn't the slot's: not the select's own state)
					slot(c)[2] = uint8_t(slot(c)[1] + 1);
					slot(c)[1] = DURAL;
				}
				else if (slot(c)[2] == 0)
					continue;   // (a slot that's Dural's own)
				slot(c)[3] |= uint8_t(1 << p);
				written(SLOTS + 12 * c);
				if (f != DURAL)
				{
					const int32_t d = DURAL;
					ram_set(board, uint32_t(FIGHTER + 4 * p), &d, uint32_t(4));
					written(FIGHTER + 4 * p);
				}
			}
		for (int k = 0; k < SLOTS_MOST; k++)
		{
			if (slot(k)[0] != 1 || slot(k)[2] == 0) continue;
			uint8_t asked = slot(k)[3];
			for (int p = 0; p < 2; p++)
				if (r[CURSORS + p] != k) asked &= uint8_t(~(1 << p));
			if (asked == slot(k)[3] && asked) continue;
			slot(k)[3] = asked;
			if (!asked)
			{
				slot(k)[1] = uint8_t(slot(k)[2] - 1);
				slot(k)[2] = 0;
			}
			written(SLOTS + 12 * k);
		}
	}
	for (int p = 0; p < 2; p++)   // (on the select and as it ends: a player on a slot made Dural's who didn't ask)
	{
		const int c = r[CURSORS + p];
		if (c >= SLOTS_MOST || slot(c)[0] != 1 || slot(c)[2] == 0 || (slot(c)[3] & (1 << p))) continue;
		int32_t f;
		memcpy(&f, r + FIGHTER + 4 * p, 4);
		if (f != DURAL) continue;
		const int32_t own = slot(c)[2] - 1;
		ram_set(board, uint32_t(FIGHTER + 4 * p), &own, uint32_t(4));
		written(FIGHTER + 4 * p);
	}
	return true;
}
} // namespace

bool vf4_dural_patch(Board &board, int players)
{
	Select s;
	if (!select_of(board, s)) return dural_final_tuned(board, players);
	uint8_t *r = board.ram.data();
	auto slot = [&](int k) { return r + s.slots + 12 * k; };
	// the list in place: slot 0 not pickable, its name "DURAL"
	uint32_t name;
	memcpy(&name, slot(0) + 4, 4);
	name &= 0x1FFFFFF;
	if (slot(0)[0] != 0 || name + 6 > board.ram.size() || memcmp(r + name, "DURAL", 6) != 0) return false;
	// the slot with Dural's number now (0: none swapped), and the one wanted (the first of Cheats > Dural's players
	// pressing a button that picks)
	int now = 0;
	for (int k = 1; k < SLOTS_MOST && !now; k++)
		if (slot(k)[0] == 1 && slot(k)[1] == DURAL) now = k;
	int want = 0;
	for (int p = 0; p < 2 && !want; p++)
		if ((players >> p & 1) && (board.maple.buttons[p] & (ALL_THREE | NAOMI_START)))
		{
			const int c = r[s.cursors + p];
			if (c >= 1 && c < SLOTS_MOST && slot(c)[0] == 1) want = c;
		}
	if (want == now) return true;
	auto swap = [&](int k) {
		std::swap(slot(0)[1], slot(k)[1]);
		if (board.cpu.rec)
		{
			board.cpu.rec->code_written((s.slots + 1) & ~3u, 4);
			board.cpu.rec->code_written((s.slots + 12 * k + 1) & ~3u, 4);
		}
	};
	if (now) swap(now);
	if (want) swap(want);
	return true;
}

uint32_t vf4_music_base(const Board &board)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (rom.size() < 0x138) return 0;
	if (memcmp(&rom[0x134], "BDM", 4) == 0) return 0x560000;   // VF4
	if (memcmp(&rom[0x134], "BFB", 4) == 0) return 0x5A0000;   // Evolution
	if (memcmp(&rom[0x134], "BHX", 4) == 0) return 0x5C0000;   // Final Tuned
	return 0;
}

bool vf4_red_face_patch(Board &board, bool on)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (rom.size() < 0x138) return false;
	uint32_t at;   // the region test, right after the call that gets the region
	if (memcmp(&rom[0x134], "BFB", 4) == 0) at = board.cart.gdrom ? 0xBBC04 : 0xB9864;   // Evo (disc, cart)
	else if (memcmp(&rom[0x134], "BHX", 4) == 0 && board.cart.gdrom) at = 0xDAD04;      // Final Tuned
	else return false;
	uint8_t *r = board.ram.data();
	// in place: "jsr @r0; nop" before it, and after it "bf; mov.w; mov.b @(r0,r10),r1; neg r1,r6; add #40,r6"
	static const uint8_t BEFORE[4] = {0x0B, 0x40, 0x09, 0x00}, AFTER[7] = {0x90, 0xAC, 0x01, 0x1B, 0x66, 0x28, 0x76};
	if (memcmp(r + at - 4, BEFORE, 4) != 0 || r[at + 3] != 0x8B || memcmp(r + at + 5, AFTER, 7) != 0) return false;
	uint16_t op;
	memcpy(&op, r + at, 2);
	const uint16_t want = on ? 0x0018 : 0x2008;   // (sett; tst r0,r0)
	if (op != 0x0018 && op != 0x2008) return false;
	if (op != want)
	{
		ram_set(board, uint32_t(at), &want, uint32_t(2));
		if (board.cpu.rec) board.cpu.rec->code_written(at & ~3u, 4);
	}
	return true;
}

// The first VF4's disc: the routine that draws a list of 2D pieces (0x054EA0; the big calls, Game Over's letters) took
// the drawing mode as already the first piece's own, and set it for the later ones only. The card's pictures set it
// before, so a cabinet with its cards on never showed it; with them off, the final Game Over's letters flew in dark
// and the G stayed so (GitHub issue 6). The cart, Evolution and Final Tuned start from no mode at all (mov #0): the
// disc does too now.
bool vf4_first_mode_patch(Board &board, bool on)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (!board.cart.gdrom || rom.size() < 0x138 || memcmp(&rom[0x134], "BDM", 4) != 0) return false;
	constexpr uint32_t at = 0x54EC8;   // mov.b @r1,r8 between "mov r2,r1; add #2,r1" and "mov #0,r9; mov.w @r2,r1"
	static const uint16_t BEFORE[2] = {0x6123, 0x7102}, AFTER[2] = {0xE900, 0x6121};
	const uint8_t *r = board.ram.data();
	if (memcmp(r + at - 4, BEFORE, 4) != 0 || memcmp(r + at + 2, AFTER, 4) != 0) return false;
	uint16_t op;
	memcpy(&op, r + at, 2);
	const uint16_t want = on ? 0xE800 : 0x6810;   // (mov #0,r8; the disc's mov.b @r1,r8)
	if (op == want) return true;
	if (op != 0xE800 && op != 0x6810) return false;
	ram_set(board, at, &want, uint32_t(2));
	if (board.cpu.rec) board.cpu.rec->code_written(at & ~3u, 4);
	return true;
}

// Display > Quality > Background detail, Low (Final Tuned's disc, Evolution's disc and cart): the routines that only
// draw a stage's audience and its falling leaves return at once (rts; mov #0,r0), as the other VF4 recomp's Low does
// (its section 132: what the game works out about them goes on in other routines). Evolution's are Final Tuned's
// (found by their code; the first VF4 has none of them). Checked by each routine's first four instructions, every
// field: the discs swap their programs in and out of RAM, and one brought back is the disc's again. Online always
// Full (both machines must run the same code).
bool vf4_detail_patch(Board &board, bool low)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (rom.size() < 0x138) return false;
	struct Routine { uint32_t at; uint16_t head[4]; };
	// the audience; the leaves; the leaves on the ground; the leaves in the air
	static const Routine tuned[] = {
		{0xB95E0, {0x2F86, 0x2F96, 0x2FA6, 0x2FB6}},
		{0xCB060, {0x2F86, 0x2FE6, 0x4F22, 0x7FFC}},
		{0xCB100, {0x2FE6, 0x4F22, 0x6EF3, 0xD106}},
		{0xCB260, {0x2F86, 0x2F96, 0x2FA6, 0x2FB6}},
	};
	static const Routine evo_disc[] = {
		{0x9D280, {0x2F86, 0x2F96, 0x2FA6, 0x2FB6}},
		{0xAE480, {0x2F86, 0x2FE6, 0x4F22, 0x7FFC}},
		{0xAE520, {0x2FE6, 0x4F22, 0x6EF3, 0xD106}},
		{0xAE680, {0x2F86, 0x2F96, 0x2FA6, 0x2FB6}},
	};
	static const Routine evo_cart[] = {
		{0x9AD60, {0x2F86, 0x2F96, 0x2FA6, 0x2FB6}},
		{0xABF20, {0x2F86, 0x2FE6, 0x4F22, 0x7FFC}},
		{0xABFC0, {0x2FE6, 0x4F22, 0x6EF3, 0xD106}},
		{0xAC120, {0x2F86, 0x2F96, 0x2FA6, 0x2FB6}},
	};
	const Routine *routines;
	if (memcmp(&rom[0x134], "BHX", 4) == 0 && board.cart.gdrom) routines = tuned;
	else if (memcmp(&rom[0x134], "BFB", 4) == 0) routines = board.cart.gdrom ? evo_disc : evo_cart;
	else return false;
	static const uint16_t gone[4] = {0x000B, 0xE000, 0x0009, 0x0009};   // rts; mov #0,r0 (and two nops)
	uint8_t *r = board.ram.data();
	bool any = false;
	for (int i = 0; i < 4; i++)
	{
		const Routine &x = routines[i];
		uint16_t now[4];
		memcpy(now, r + x.at, 8);
		const bool is_game = memcmp(now, x.head, 8) == 0, is_gone = memcmp(now, gone, 8) == 0;
		if (!is_game && !is_gone) continue;   // (another program there now)
		any = true;
		if (low == is_gone) continue;
		ram_set(board, uint32_t(x.at), low ? gone : x.head, uint32_t(8));
		if (board.cpu.rec) board.cpu.rec->code_written(x.at, 8);
	}
	return any;
}

bool vf4_region_patch(Board &board)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (rom.size() < 0x138 || memcmp(&rom[0x134], "BFB", 4) != 0 || !board.cart.gdrom) return false;
	// the costume caller's constant (one of the ten that hold the region getter), pointed at "rts; mov #0,r0"
	constexpr uint32_t AT = 0x041D50, GETTER = 0x0C021180, RET0 = 0x0C019D38;
	uint8_t *r = board.ram.data();
	uint32_t v, ret0;
	memcpy(&v, r + AT, 4);
	memcpy(&ret0, r + (RET0 & 0xFFFFFF), 4);
	if (ret0 != 0xE000000B) return false;   // (rts; mov #0,r0: the game's code in place)
	if (v == GETTER)
	{
		ram_set(board, uint32_t(AT), &RET0, uint32_t(4));
		if (board.cpu.rec) board.cpu.rec->code_written(AT, 4);
		return true;
	}
	return v == RET0;
}

bool vf4_challenger_prompt_patch(Board &board, bool japanese)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (rom.size() < 0x138) return false;
	const bool disc = board.cart.gdrom;
	// (the prompt's own constant: the region getter's address, pointed at "rts; mov #0,r0"; the first VF4 reads the region
	// itself, a byte, pointed at a byte that's 0, that routine's own second)
	constexpr uint32_t RET0 = 0x0C019A44;
	uint32_t at, was, now = RET0;
	if (memcmp(&rom[0x134], "BHX", 4) == 0 && disc) at = 0x03ABAC, was = 0x0C021380;                                  // Final Tuned
	else if (memcmp(&rom[0x134], "BFB", 4) == 0) at = disc ? 0x039E6C : 0x039B90, was = 0x0C021180;                    // Evolution
	else if (memcmp(&rom[0x134], "BDM", 4) == 0) at = disc ? 0x07B788 : 0x07AAE8, was = disc ? 0x0C1682DC : 0x0C1636F4, now = RET0 + 1;   // the first VF4
	else return false;
	const uint8_t *r = board.ram.data();
	uint32_t v, ret0;
	memcpy(&v, r + at, 4);
	memcpy(&ret0, r + (RET0 & 0xFFFFFF), 4);
	if (ret0 != 0xE000000B || (v != was && v != now)) return false;   // (the game's code in place)
	const uint32_t want = japanese ? now : was;
	if (v != want)
	{
		ram_set(board, at, &want, uint32_t(4));
		if (board.cpu.rec) board.cpu.rec->code_written(at, 4);
	}
	return true;
}

// Customise: Evolution's cart and disc, Final Tuned's disc, and the first VF4's cart and disc. The cart's dressing code's region tests (items at 0xAF782 and 0xAF790, colours at 0xAD620)
// take the region getter from a constant; each is pointed at another constant (one only the debug menu's own way
// read) holding a function that returns 0, Japan (0x19D38: rts; mov #0,r0). Its card tests (0xAF758, 0xAD638) become
// always taken branches (the instruction after them, their delay slot then, only sets a register written again).
namespace {
struct Patch16 { uint32_t at; uint16_t was, now; };
struct Patch32 { uint32_t at, was, now; };
struct CustomAt
{
	std::vector<Patch16> code;
	std::vector<Patch32> consts;
	uint32_t ret0;   // (a function returning 0 the constants point at; 0: none needed)
	uint32_t records, rec_size;
	// a human player's: (a word at human_mask) & (one at human_bits + 16 x player), or with human_bits 0, bit 2 of
	// the byte at human_mask + player
	uint32_t human_mask, human_bits;
	uint32_t items, items_other, other_fighter, region;   // (items_other: 0 none)
	// the record's layout: the two copies of the colours (4 bits each in a 16-bit word, Evolution; 5 in a 32-bit one,
	// Final Tuned), of the items (4 bytes), and the hair and eyes' byte; and the item table's first word: the list's
	// bytes (Evolution) or its count of items (Final Tuned)
	uint32_t colours_at[2] = {0x22, 0x24};
	int colour_bits = 4;
	uint32_t items_at[2] = {0x26, 0x2A}, hair_eyes_at = 0x44;
	bool items_counted = false;
	// Final Tuned's select's words: each player's fighter, then each one's costume (0 A, 1 B, 2 and 3 the VF1 model in
	// A's and B's colours; the VF1 model itself is asked for with rob_obj_alt_req, the costume left 0 or 1); 0 none
	uint32_t select_words = 0;
	// The two in the fight as the select left them, a word each: player 1's fighter, player 2's, then their costumes (0 A,
	// 1 B, the other way round for the crossed fighters, COSTUMES_CROSSED; Final Tuned's 2 and 3 the VF1 model's). Every
	// version's (22 Dec: main RAM with the same two fighters picked in A and in B; then nine fighters picked with Punch
	// alone, which is A for player 1: 1 for the crossed ones, 0 for the others, in all three games)
	uint32_t picked = 0;
	// Final Tuned's change moves: the look record's word at +0x1A, bits 5 (A) and 6 (B), where a card's choices go
	// (VF.NET's "tec_1p"); the fight's setup (0x0C063A60) copies them into its own word (fight work +0x1C0, bits 7 and
	// 8, the move scripts' test, 0x0C069960) only for a card, a test the code patch takes out; 0 none
	uint32_t moves_at = 0;
	// The item table's shape: a fighter's entry every item_stride bytes, its list's entries item_entry bytes each (the
	// place at +0, costume A's slot byte at +1, 0xFF none, the model at +4), and the number the record holds for the
	// list's first entry. A look's numbers (Vf4Look::item) are the list's place plus one, plus look_base: the first VF4's
	// items, a set of their own, are numbered from 193 so that a look made on another version never puts one of
	// theirs on (or the other way round). hair_eyes_at 0: no hair or eye colours. fighters: each player's fighter, a
	// byte every 4 (0: the record's +3).
	uint32_t item_stride = 16, item_entry = 12, item_first = 1, look_base = 0, fighters = 0;
	// A byte a fighter whose bit 0 crosses the costumes in the item table's entries (vf4_items_not_on); 0: not known
	uint32_t costume_swap = 0;
};
constexpr uint32_t VF4_LOOK_BASE = 192;
const CustomAt *custom_at(const Board &board)
{
	static const CustomAt EVO_CART = [] {
		CustomAt c{{{0xAF758, 0x8B04, 0xA004}, {0xAF782, 0xD01A, 0xD021}, {0xAF790, 0xD016, 0xD01D}, {0xAD620, 0xD059, 0xD061},
		 {0xAD638, 0x8B07, 0xA007}},
		{{0xAF808, 0x0C2711A4, 0x0C019D38}, {0xAD7A8, 0x0C334118, 0x0C019D38}},
		0x19D38, 0x31B0DC, 0xAC, 0x241BE8, 0x134218, 0x28A078, 0x28A1A8, 12, 0x3001CC};
		c.picked = 0x241D30;
		return c;
	}();
	// Evolution's disc: no region tests on the way (and it loads the items' models, which the cart has none of):
	// only the card tests, items and colours
	static const CustomAt EVO_DISC = [] {
		CustomAt c{{{0xB1D1E, 0x8B04, 0xA004}, {0xAFB6A, 0x8B07, 0xA007}}, {}, 0,
		           0x31B55C, 0xAC, 0x30EA9C, 0, 0x290BFC, 0, 0, 0};
		c.costume_swap = 0x144D08;   // (the same sixteen bytes as Final Tuned's at 0x1682FC, found by them, 15 Dec)
		c.picked = 0x24CC84;
		return c;
	}();
	// Final Tuned's disc: the Evo disc's shape (two card tests, a human's bit 2 of a byte), its records 0x68 apart (the
	// colours 5 bits each, at +0x24 and +0x28; the items at +0x30 and +0x34; hair and eyes at +0x4E), its item table's
	// first word a count. Its lists keep every Evo item at the same number, with about 35 new ones in the gaps.
	static const CustomAt FINAL_TUNED = [] {
		CustomAt c{{{0xCEA40, 0x8B02, 0xA002}, {0xCC766, 0x8B06, 0xA006}, {0x63AAA, 0x8917, 0x0009}}, {}, 0, 0x37E8B4, 0x68, 0x370C84, 0, 0x2DD3D8, 0, 0, 0};
		c.colours_at[0] = 0x24;
		c.colours_at[1] = 0x28;
		c.colour_bits = 5;
		c.items_at[0] = 0x30;
		c.items_at[1] = 0x34;
		c.hair_eyes_at = 0x4E;
		c.items_counted = true;
		c.select_words = c.picked = 0x2926E0;
		c.moves_at = 0x1A;
		c.costume_swap = 0x1682FC;
		return c;
	}();
	// The first VF4 (cart, and the disc: Rev C, its code the cart's 0xEA0 on at the dressing, 0x2DA0 at the colours):
	// VF.NET's card record itself, 0x138 bytes a player (the colour words at +0x26 and +0x28, the items at +0x2A and
	// +0x2E, a bit for each item the card owns at +0xC); no region test, no hair or eyes. Its dressing (0x0C088C80) and
	// colouring (0x0C09A160) test for a card (the byte at 0x0C4CC788 + 0x15C x player): the first is a branch made a
	// nop, the second a branch always taken, each to the debug menu's way, which counts as a card; and the dressing
	// tests the card owns the item (0x0C088E96): always taken too, to the debug way past it. Its item lists, 0x14 bytes
	// a fighter, 28 an entry (the record holding the list's place + 33), name parts of the fighter's option model: the
	// disc's has them, the cart's only a few (vf4_custom_items_work). Each player's fighter is the byte the fight's
	// loading reads (0x0C16382C + 4 x player), as it reads the stage.
	auto first_vf4 = [](bool disc) {
		const uint32_t d = disc ? 0xEA0 : 0, k = disc ? 0x2DA0 : 0;
		CustomAt c{{{0x88D0E + d, 0x8D02, 0x0009}, {0x88E96 + d, 0x8F21, 0xA021}, {0x9A1B8 + k, 0x8F06, 0xA006}}, {}, 0,
		           disc ? 0x4BBF6Cu : 0x4CCA2Cu, 0x138, disc ? 0x1682CCu : 0x1636E4u, disc ? 0x10DD64u : 0x109D68u,
		           disc ? 0x29C430u : 0x297250u, 0, 0, 0};
		c.colours_at[0] = 0x26;
		c.colours_at[1] = 0x28;
		c.items_at[0] = 0x2A;
		c.items_at[1] = 0x2E;
		c.hair_eyes_at = 0;
		c.items_counted = true;
		c.item_stride = 0x14;
		c.item_entry = 28;
		c.item_first = 33;
		c.look_base = VF4_LOOK_BASE;
		c.fighters = c.picked = disc ? 0x168414 : 0x16382C;
		return c;
	};
	static const CustomAt VF4_CART = first_vf4(false), VF4_DISC = first_vf4(true);
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (rom.size() < 0x138) return nullptr;
	if (memcmp(&rom[0x134], "BHX", 4) == 0) return board.cart.gdrom ? &FINAL_TUNED : nullptr;
	if (memcmp(&rom[0x134], "BDM", 4) == 0) return board.cart.gdrom ? &VF4_DISC : &VF4_CART;
	if (memcmp(&rom[0x134], "BFB", 4) != 0) return nullptr;
	return board.cart.gdrom ? &EVO_DISC : &EVO_CART;
}
bool first_vf4(const Board &board) { return board.cart.rom.size() >= 0x138 && memcmp(&board.cart.rom[0x134], "BDM", 4) == 0; }
struct ColourTab;
const ColourTab *colour_tab(const Board &board);
uint16_t rd16(const uint8_t *r, uint32_t a) { uint16_t v; memcpy(&v, r + a, 2); return v; }
uint32_t rd32(const uint8_t *r, uint32_t a) { uint32_t v; memcpy(&v, r + a, 4); return v; }
// the code as it was or as patched (and the function returning 0 there): false if anything else
bool custom_in_place(const Board &board, const CustomAt &c)
{
	const uint8_t *r = board.ram.data();
	if (c.ret0 && rd32(r, c.ret0) != 0xE000000Bu) return false;
	for (const Patch16 &p : c.code)
		if (rd16(r, p.at) != p.was && rd16(r, p.at) != p.now) return false;
	for (const Patch32 &p : c.consts)
		if (rd32(r, p.at) != p.was && rd32(r, p.at) != p.now) return false;
	return true;
}
} // namespace

bool vf4_custom_supported(const Board &board)
{
	return custom_at(board) != nullptr;   // (the version: its code's checked as it's patched, once it's loaded)
}

bool vf4_custom_vf1(const Board &board)
{
	const CustomAt *c = custom_at(board);
	return c && c->select_words;
}

bool vf4_custom_moves(const Board &board)
{
	const CustomAt *c = custom_at(board);
	return c && c->moves_at;
}

bool vf4_custom_hair_eyes(const Board &board)
{
	const CustomAt *c = custom_at(board);
	return c && c->hair_eyes_at;
}

bool vf4_custom_own_colours(const Board &board) { return custom_at(board) && colour_tab(board); }

bool vf4_custom_items_work(const Board &board)
{
	// (the carts haven't the items' models: Evolution's disc loads them, obj_itm_*, and the first VF4's disc has them
	// in its fighters' option models, obj_opt_*, where its cart has only the costumes' own few, a headband off and so on)
	return custom_at(board) && board.cart.gdrom;
}

int vf4_custom_colours(const Board &board)
{
	// (Final Tuned's 5 bits a color: 19 of them, each fighter's own, 20 and on drawn as made; seen in the preview)
	const CustomAt *c = custom_at(board);
	if (first_vf4(board)) return 11;   // (the first VF4: ten, 11 to 15 drawn as made, every fighter's; measured, 17 Dec)
	return c && c->colour_bits == 5 ? 20 : 16;
}

// The first VF4's entry (28 bytes: the place, then six words, the name parts of the fighter's option model): words 1, 3
// and 5 costume A's, 2, 4 and 6 costume B's, 0 none (15 Dec, its table read: Pai's five arm items A's alone and five
// B's alone, Vanessa's five and five)
static bool first_vf4_has(const uint8_t *e, int costume)
{
	for (int k = 1 + costume; k <= 6; k += 2)
		if (rd32(e, 4u * uint32_t(k)) != 0) return true;
	return false;
}

std::vector<uint8_t> vf4_custom_items(const Board &board, int fighter, int place)
{
	std::vector<uint8_t> out;
	const CustomAt *c = custom_at(board);
	if (!c || fighter < 0 || fighter >= VF4_FIGHTERS || place < 0 || place > 3) return out;
	const uint8_t *r = board.ram.data();
	// (outside Japan one fighter has a list of their own, as the dressing code picks it)
	const uint32_t at = c->items_other && fighter == (int)c->other_fighter && r[c->region] != 0 ? c->items_other : c->items + c->item_stride * uint32_t(fighter);
	const uint32_t n = c->items_counted ? rd32(r, at) : rd32(r, at) / c->item_entry, list = rd32(r, at + 4) & 0x1FFFFFF;
	if (list == 0 || n > 255 - c->look_base || list + n * c->item_entry > board.ram.size()) return out;
	for (uint32_t i = 0; i < n; i++)
	{
		const uint8_t *e = r + list + c->item_entry * i;
		if (e[0] != place) continue;
		if (c->item_entry == 28)
		{
			if (fighter == 8 && c->look_base + i + 1 == 205) continue;   // (Lion's: no model of its own, only the short hair under a cap, no pixel of it on either costume from any side)
			if (first_vf4_has(e, 0) || first_vf4_has(e, 1)) out.push_back(uint8_t(c->look_base + i + 1));
			continue;
		}
		const bool first = e[1] != 0xFF && rd32(e, 4) != 0;
		// (15 Dec, the owner's yes: an entry only the table's second set has a model for was in no list, never
		// offered: Pai's crests, Jacky's back prints, Kage's tail, Wolf's wrist wear, Brad's head gear, Lau's and
		// Lion's cut hair. Each drawn in the preview on its one costume (vf4_items_not_on says which). Not Goh's 30,
		// which changes no pixel on either costume from any side; Lion's in Evolution did neither, till shaved_head below)
		const bool second = !first && c->item_entry >= 12 && c->costume_swap && e[2] != 0xFF && rd32(e, 8) != 0 && !(fighter == 14 && i + 1 == 30);
		if (first || second) out.push_back(uint8_t(c->look_base + i + 1));
	}
	return out;
}

std::vector<uint8_t> vf4_items_not_on(const Board &board, int fighter, int costume)
{
	// (13 Dec, a GitHub report: a hat modelled for Type B alone said On for Type A, and nothing was worn. An entry's
	// byte 1 + n is costume n's kind, 0xFF none, and the word at 4 + 4n its model, 0 none; the costume's n is its
	// number XOR bit 0 of the fighter's byte at CustomAt::costume_swap. The list above reads n 0 alone. Final Tuned's
	// first, with thanks to the VF4 Final Tuned Rev B recomp's notes for the table's reading; Evolution's disc the
	// same table and the same sixteen swap bytes (15 Dec: 38 of its 858 items are one costume's alone; Kage's item 81
	// drawn on his B alone and Sarah's on her A alone in the preview, as the table and the swap say))
	std::vector<uint8_t> out;
	const CustomAt *c = custom_at(board);
	if (!c || (!c->costume_swap && c->item_entry != 28) || c->item_entry < 12 || fighter < 0 || fighter >= VF4_FIGHTERS || costume < 0 || costume > 1) return out;
	const uint8_t *r = board.ram.data();
	const uint32_t at = c->items_other && fighter == (int)c->other_fighter && r[c->region] != 0 ? c->items_other : c->items + c->item_stride * uint32_t(fighter);
	const uint32_t n = c->items_counted ? rd32(r, at) : rd32(r, at) / c->item_entry, list = rd32(r, at + 4) & 0x1FFFFFF;
	if (list == 0 || n > 255 - c->look_base || list + n * c->item_entry > board.ram.size()) return out;
	const uint32_t set = uint32_t(costume) ^ (c->costume_swap ? r[c->costume_swap + uint32_t(fighter)] & 1u : 0u);
	for (uint32_t i = 0; i < n; i++)
	{
		const uint8_t *e = r + list + c->item_entry * i;
		if (c->item_entry == 28)
		{
			// (Pai's costumes the other way round in the table, as Final Tuned's swap byte has hers: each of her ten drawn in
			// the preview on the other one. Wolf's, swapped there too, has none here that tells)
			const int mine = fighter == 5 ? 1 - costume : costume;
			if (e[0] <= 3 && !(fighter == 8 && c->look_base + i + 1 == 205) && !first_vf4_has(e, mine) && first_vf4_has(e, 1 - mine)) out.push_back(uint8_t(c->look_base + i + 1));
			continue;
		}
		const bool has[2] = {e[1] != 0xFF && rd32(e, 4) != 0, e[2] != 0xFF && rd32(e, 8) != 0};
		if (e[0] > 3 || (!has[0] && !has[1]) || (!has[0] && fighter == 14 && i + 1 == 30)) continue;   // (not in the lists at all)
		if (!has[set]) out.push_back(uint8_t(c->look_base + i + 1));
	}
	return out;
}

void vf4_ram_write(Board &board, uint32_t off, const void *v, uint32_t n) { ram_set(board, off, v, n); }

bool vf4_fight_read(const Board &board, Vf4Fight &f)
{
	f = Vf4Fight{};
	const CustomAt *c = custom_at(board);
	if (!c || !vf4_fight_phase_known(board)) return false;
	// the rounds each player's won this match: two bytes, then the last round's winner (0xFF none yet) and the match's
	// (found as the bytes that count a match's rounds, in versus and against the computer, on all three; the first
	// VF4's 0x14 after its human word, as Evolution's are)
	const bool ft = memcmp(&board.cart.rom[0x134], "BHX", 4) == 0, vf4 = first_vf4(board);
	const uint32_t rounds = vf4 ? c->human_mask + 0x14 : ft ? 0x2925D0 : board.cart.gdrom ? 0x24CB50 : 0x241BFC;
	const uint8_t *r = board.ram.data();
	f.phase = vf4_fight_phase(board);
	for (int pl = 0; pl < 2; pl++)
	{
		f.human[pl] = c->human_bits ? (rd32(r, c->human_mask) & rd32(r, c->human_bits + 16u * pl)) != 0 : (r[c->human_mask + pl] & 4) != 0;
		f.fighter[pl] = (c->fighters ? r[c->fighters + 4u * pl] : r[c->records + c->rec_size * pl + 3]) & 15;
		f.rounds[pl] = r[rounds + pl];
	}
	return true;
}

bool vf4_screen_read(const Board &board, Vf4Screen &s)
{
	s = Vf4Screen{};
	const uint32_t at = vf4_fight_phase_at(board);
	Vf4Fight f;
	if (!at || !vf4_fight_read(board, f)) return false;
	const uint8_t *r = board.ram.data();
	const uint32_t mode = rd32(r, at - 12), phase = f.phase;
	if (mode == 2 || (mode == 3 && phase <= 4)) s.screen = 1;
	else if (mode == 3 && phase >= 8 && phase <= 15) s.screen = 2;
	s.round_start = s.screen == 2 && phase == 9 && f.rounds[0] == 0 && f.rounds[1] == 0;
	uint32_t slots = 0, cursors = 0;
	const bool sel = mode == 2 && vf4_select_at(board, slots, cursors);
	for (int p = 0; p < 2; p++)
	{
		s.human[p] = f.human[p];
		s.fighter[p] = sel ? r[slots + 12u * r[cursors + p] + 1] & 15 : f.fighter[p];
	}
	return true;
}

namespace {
// The game's colour table: for each fighter and costume, for each colour value and part, blocks listing the costume's
// materials, each with a lit and a shaded colour (bytes flag, R, G, B) the loading copies into its materials in Elan
// RAM, and a shift its textures are recoloured by. Final Tuned: a table of {count, items, record} 12 bytes a fighter
// and costume, the record's 5 words each a section's rows (16 bytes a value: 4 parts' blocks), the blocks' entries 16
// bytes (a 16-bit id; the shift: brightness and saturation in percent, signed bytes at +2 and +3, the hue turned in
// degrees, 16 bits at +4; the colours at +8 and +12; 0xFFFE ends). Evolution: {count, rows} 8 bytes, its two sections'
// rows interleaved (value v's at 2(v-1) and 2(v-1)+1), entries 24 bytes (a 32-bit id; the same shift as 32-bit words
// at +4 and +8 and 16 bits at +12: Sarah's boots' value 2 b20 s0 h-60 in both; the colours at +16 and +20).
struct ColourTab { uint32_t table; uint32_t stride; int sections; bool interleaved; uint32_t entry; };
const ColourTab *colour_tab(const Board &board)
{
	static const ColourTab FT = {0x1DF904, 12, 5, false, 16}, EVO_DISC = {0x1C3564, 8, 2, true, 24}, EVO_CART = {0x1B86C8, 8, 2, true, 24};
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (rom.size() < 0x138) return nullptr;
	if (memcmp(&rom[0x134], "BHX", 4) == 0) return board.cart.gdrom ? &FT : nullptr;
	if (memcmp(&rom[0x134], "BFB", 4) != 0) return nullptr;
	return board.cart.gdrom ? &EVO_DISC : &EVO_CART;
}
// a pointer in main RAM to an offset (0: not one)
uint32_t ram_at(const Board &board, uint32_t p)
{
	p &= 0x1FFFFFFF;
	return p >= 0x0C000000 && p - 0x0C000000 + 64 < board.ram.size() ? p - 0x0C000000 : 0;
}
// The colour words (lit, shaded) of fighter f's costume c, part k, value v: their offsets in main RAM
void colour_words(const Board &board, const ColourTab &t, int f, int c, int k, int v, std::vector<uint32_t> &out)
{
	const uint8_t *r = board.ram.data();
	const uint32_t e = t.table + t.stride * uint32_t(2 * f + c);
	for (int s = 0; s < t.sections; s++)
	{
		uint32_t rows;
		if (t.interleaved) { rows = ram_at(board, rd32(r, e + 4)); if (rows) rows += 16u * uint32_t(2 * (v - 1) + s); }
		else { const uint32_t rec = ram_at(board, rd32(r, e + 8)); rows = rec ? ram_at(board, rd32(r, rec + 4u * uint32_t(s))) : 0; if (rows) rows += 16u * uint32_t(v - 1); }
		if (!rows) continue;
		const uint32_t blk = ram_at(board, rd32(r, rows + 4u * uint32_t(k)));
		if (!blk) continue;
		for (uint32_t n = 0; n < 16; n++)
		{
			const uint32_t a = blk + t.entry * n;
			if (a + t.entry > board.ram.size()) break;
			const uint32_t id = t.entry == 16 ? rd16(r, a) : rd32(r, a);
			if (id == (t.entry == 16 ? 0xFFFEu : 0xFFFFFFFEu) || id > 0x400) break;
			out.push_back(a + t.entry - 8);   // (the lit colour; the shaded one 4 after it)
			out.push_back(a + t.entry - 4);
		}
	}
}
// Each fighter, costume and part's colour as made on screen (vf4_custom_made: the swatches' value 0), -1 not known
std::atomic<int32_t> made_on_screen[VF4_FIGHTERS][2][4];
// Each fighter, costume and part's (0 hair, 1 eyes, 2-5 the colors' parts) textures to recolour (vf4_custom_masks)
std::mutex masks_m;
std::vector<std::shared_ptr<const TexMask>> masks_of[VF4_FIGHTERS][2][6];
const bool made_cleared = [] { for (auto &f : made_on_screen) for (auto &c : f) for (auto &k : c) k = -1; return true; }();
// Final Tuned's fighters whose costume A reads the table's second costume and B its first (Sarah, Jeffry, Pai, Wolf,
// Aoi, Brad: the colour list each loads compared with the table's, costume by costume)
constexpr uint32_t COSTUMES_CROSSED = 1u << 1 | 1u << 4 | 1u << 5 | 1u << 9 | 1u << 10 | 1u << 15;
// The shift the game's texture recolouring (0x0EAA00: each texel's luma Y = 0.299 R + 0.587 G + 0.114 B, plus the
// brightness / 100; its chroma (R - Y, B - Y) times 1 + the saturation / 100 and turned by the hue, R - Y its sine
// and B - Y its cosine; G from what's left) takes a colour `from` to `to` with: from the texture's colour on screen as
// made to the one wanted. A grey texture has no chroma to turn or stretch: only its brightness moves.
void solve_shift(uint32_t from, uint32_t to, int &bright, int &sat, int &hue)
{
	auto split = [](uint32_t c, float &y, float &cr, float &cb) {
		const float r = float(c >> 16 & 255) / 255, g = float(c >> 8 & 255) / 255, b = float(c & 255) / 255;
		y = 0.299f * r + 0.587f * g + 0.114f * b;
		cr = r - y, cb = b - y;
	};
	float y0, r0, b0, y1, r1, b1;
	split(from, y0, r0, b0);
	split(to, y1, r1, b1);
	bright = std::clamp(int(std::lround(100 * (y1 - y0))), -128, 127);
	sat = 0, hue = 0;
	const float m0 = std::hypot(r0, b0), m1 = std::hypot(r1, b1);
	if (m0 < 0.02f) return;
	sat = std::clamp(int(std::lround(100 * (m1 / m0 - 1))), -128, 127);
	if (m1 < 0.01f) return;
	hue = int(std::lround((std::atan2(r1, b1) - std::atan2(r0, b0)) * 180 / 3.14159265f));
	hue = (hue % 360 + 540) % 360 - 180;
}
// The players' own colours into the table (colour value 1's place, both costumes), and back as they were where
// they're no longer wanted. A material with a colour of its own takes the one wanted, lit, and half of it shaded, its
// texture shifted from the part's colour as made to a light grey (a dark belt's texture made as light as a white gi's:
// the colour's own, not darkened); one that's only its texture (lit white) keeps that, its texture left as made (no
// shift) and recoloured by the renderer to the one wanted (the part's textures known: the swatches' masks 2-5), else
// shifted from the part's colour as made to it. The part's colour as made not known yet (its swatches being made):
// the textures left as made. Both versions: Evolution's entries carry the same shift, its texture lit white too.
constexpr uint32_t NEUTRAL = 0xCCCCCC;
// (crossed_right: a crossed fighter's own part colours go to the costume they were chosen for. The table's costume c is the
// one the game's c ^ 1 reads, and took costume c's colours: with a dressing of its own on Type B, Type A wore B's own
// colours, or the game's second one where B had none, and B wore A's. Unseen while both costumes were dressed alike, till
// 3 Dec. Seen 22 Dec: Wolf and Sarah in Final Tuned and Wolf in Evolution, red asked for on Type A alone and white shown.
// Off only online with an rc10, which has it so in the game's memory. VF4_PARTS_CROSSED=1: as before)
void own_colours(Board &board, const Vf4Look *looks, const Vf4Look *looks2, bool same_everywhere, bool crossed_right)
{
	static const bool parts_crossed = getenv("VF4_PARTS_CROSSED") != nullptr;
	if (parts_crossed) crossed_right = false;
	const ColourTab *t = colour_tab(board);
	if (!t) return;
	uint8_t *r = board.ram.data();
	auto original = [&board, r](uint32_t a) { const auto it = board.colour_saved.find(a); return it != board.colour_saved.end() ? it->second : rd32(r, a); };
	std::map<uint32_t, std::pair<uint32_t, uint32_t>> want;   // (a word's offset: its value, and the bits of it written)
	for (int f = 0; looks && f < VF4_FIGHTERS; f++)
		for (int k = 0; k < 4; k++)
		{
			for (int c = 0; c < 2; c++)
			{
				const int seen = c ^ (COSTUMES_CROSSED >> f & 1);   // (the costume picked, and the swatches', that the table's c is)
				// (each costume's own: B's when it has its own dressing, 3 Dec)
				const int dressed = crossed_right ? seen : c;
				const uint32_t mine_rgb = looks[f].as_costume(dressed).rgb[k];
				const uint32_t rgb = mine_rgb ? mine_rgb : looks2 ? looks2[f].as_costume(dressed).rgb[k] : 0;
				if (!rgb) continue;
				const uint32_t R = rgb >> 16 & 255, G = rgb >> 8 & 255, B = rgb & 255;
				std::vector<uint32_t> at;
				colour_words(board, *t, f, c, k, 1, at);
				const int32_t made = same_everywhere ? -1 : made_on_screen[f][seen][k].load();   // (online: not this machine's measure)
				bool masked = same_everywhere;   // (online: as if known, the game's side the same on both; the renderer's own)
				if (!same_everywhere)
				{
					std::lock_guard<std::mutex> g(masks_m);
					masked = !masks_of[f][seen][2 + k].empty();
				}
				for (size_t i = 0; i + 1 < at.size(); i += 2)
				{
					const bool texture = (original(at[i]) & 0xFFFFFF00u) == 0xFFFFFF00u;
					if (!texture) want[at[i]] = {B << 24 | G << 16 | R << 8, 0xFFFFFF00u};   // (bytes flag, R, G, B; the flag kept)
					// (the second colour, half the lit one; a texture's too, lit white: value 1's own tints its sheen,
					// Sarah's boots' green, which showed on black ones)
					want[at[i + 1]] = {(B / 2) << 24 | (G / 2) << 16 | (R / 2) << 8, 0xFFFFFF00u};
					// (a texture lit white with its part's textures known: left as made, the renderer recolours it below,
					// as near as the colour asked for as hair's; the game's shift can't make most from a dark one:
					// saturation at most 2.27 times, Sarah's navy boots asked for red came out a mottled maroon)
					int bright = 0, sat = 0, hue = 0;
					if (made >= 0 && !(texture && masked)) solve_shift(uint32_t(made), texture ? rgb & 0xFFFFFF : NEUTRAL, bright, sat, hue);
					if (t->entry == 16)
					{
						const uint32_t e = at[i] - 8;
						want[e] = {uint32_t(uint8_t(bright)) << 16 | uint32_t(uint8_t(sat)) << 24, 0xFFFF0000u};
						want[e + 4] = {uint32_t(uint16_t(hue)), 0x0000FFFFu};
					}
					else
					{
						const uint32_t e = at[i] - 16;
						want[e + 4] = {uint32_t(bright), 0xFFFFFFFFu};
						want[e + 8] = {uint32_t(sat), 0xFFFFFFFFu};
						want[e + 12] = {uint32_t(uint16_t(hue)), 0x0000FFFFu};
					}
				}
			}
		}
	// own hair and eye colours: value 1's textures recoloured where the game's own values differ (recolour.h); own
	// colours, a part's textures as made (a texture with a colour of its own is shifted to light grey, so no longer as
	// made: not matched)
	// (a costume nobody in the fight wears is left out: a fighter's two share some textures, and the one worn took the other's
	// own colours there, the last of the two in the list, once both were measured: 22 Dec, Sarah in Final Tuned, red on A and
	// blue on B, her belt and soles blue on A. Only while a fight's on, its loading done: the select, and Customize's preview
	// on its way to one, as before. VF4_BOTH_COSTUMES=1: always)
	int worn[2] = {-1, -1};
	static const bool both_costumes = getenv("VF4_BOTH_COSTUMES") != nullptr;
	const CustomAt *at = custom_at(board);
	if (const uint32_t ph = vf4_fight_phase(board); at && at->picked && !both_costumes && ph >= 5 && ph <= 15)
		for (int pl = 0; pl < 2; pl++)
		{
			const uint32_t f = rd32(r, at->picked + 4u * uint32_t(pl)), c = rd32(r, at->picked + 8 + 4u * uint32_t(pl));
			if (f < uint32_t(VF4_FIGHTERS) && c < 4) worn[pl] = int(f * 2 + ((c ^ COSTUMES_CROSSED >> f) & 1));
		}
	auto not_worn = [&worn](int f, int c) {
		return (worn[0] >> 1 == f || worn[1] >> 1 == f) && worn[0] != f * 2 + c && worn[1] != f * 2 + c;
	};
	{
		auto list = std::make_shared<std::vector<TexRecolour>>();
		std::lock_guard<std::mutex> g(masks_m);
		for (int f = 0; looks && f < VF4_FIGHTERS; f++)
			for (int part = 0; part < 6; part++)
			{
				auto own = [part](const Vf4Look &l) { return part >= 2 ? l.rgb[part - 2] : part ? l.eye_rgb : l.hair_rgb; };
				for (int c = 0; c < 2; c++)   // (the costume picked, and the swatches')
				{
					// (its textures take its own colours. The crossing is the colour table's alone (above): put on these as
					// well, a crossed fighter's Type A took Type B's own hair colour and B took A's, none at all when the
					// other costume had none: 21 Dec, Wolf with a dressing of his own on B, purple hair on A, grey in the
					// fight; and their parts, 22 Dec, as the table's words were (crossed_right). VF4_MASKS_CROSSED=1: hair
					// and eyes as before)
					static const bool crossed_all = getenv("VF4_MASKS_CROSSED") != nullptr;
					if (not_worn(f, c)) continue;
					const int g = (part < 2 ? !crossed_all : crossed_right) ? c : c ^ int(COSTUMES_CROSSED >> f & 1);
					const uint32_t rgb = own(looks[f].as_costume(g)) ? own(looks[f].as_costume(g)) : looks2 ? own(looks2[f].as_costume(g)) : 0;
					if (!rgb) continue;
					for (const auto &m : masks_of[f][c][part]) list->push_back({m, rgb & 0xFFFFFF});
				}
			}
		auto same = [](const std::vector<TexRecolour> &a, const std::vector<TexRecolour> &b) {
			if (a.size() != b.size()) return false;
			for (size_t i = 0; i < a.size(); i++) if (a[i].mask != b[i].mask || a[i].want != b[i].want) return false;
			return true;
		};
		if (list->empty()) board.recolours.reset();
		else if (!board.recolours || !same(*board.recolours, *list)) board.recolours = list;
	}
	for (auto it = board.colour_saved.begin(); it != board.colour_saved.end();)
		if (!want.count(it->first)) { ram_set(board, uint32_t(it->first), &it->second, 4); it = board.colour_saved.erase(it); }
		else ++it;
	for (const auto &[a, v] : want)
	{
		const uint32_t was = rd32(r, a);
		if (!board.colour_saved.count(a)) board.colour_saved[a] = was;
		const uint32_t now = (was & ~v.second) | (v.first & v.second);
		if (now != was) ram_set(board, uint32_t(a), &now, 4);
	}
}
} // namespace

bool vf4_custom_own_eyes(const Board &board)
{
	// (the renderer recolours them, recolour.h: any version with hair and eye values and a colour table)
	const ColourTab *t = colour_tab(board);
	return t && vf4_custom_hair_eyes(board);
}

std::atomic<uint64_t> made_changes{0};

void vf4_custom_masks(int fighter, int costume, int part, std::vector<TexMask> masks)
{
	if (fighter < 0 || fighter >= VF4_FIGHTERS || costume < 0 || costume > 1 || part < 0 || part > 5) return;
	std::vector<std::shared_ptr<const TexMask>> v;
	for (TexMask &m : masks) v.push_back(std::make_shared<const TexMask>(std::move(m)));
	std::lock_guard<std::mutex> g(masks_m);
	auto &dst = masks_of[fighter][costume][part];
	bool same = dst.size() == v.size();
	for (size_t i = 0; same && i < v.size(); i++) same = *dst[i] == *v[i];
	if (same) return;
	dst = std::move(v);
	made_changes++;
}

void vf4_custom_made(int fighter, int costume, int part, int32_t rgb)
{
	if (fighter < 0 || fighter >= VF4_FIGHTERS || costume < 0 || costume > 1 || part < 0 || part > 3) return;
	if (made_on_screen[fighter][costume][part].exchange(rgb < 0 ? -1 : rgb & 0xFFFFFF) != (rgb < 0 ? -1 : rgb & 0xFFFFFF)) made_changes++;
}

uint64_t vf4_custom_made_changes() { return made_changes.load(); }
uint64_t vf4_custom_made_of(int fighter, int costume)
{
	if (fighter < 0 || fighter >= VF4_FIGHTERS || costume < 0 || costume > 1) return 0;
	uint64_t h = 1469598103934665603ull;
	std::lock_guard<std::mutex> g(masks_m);
	for (int k = 0; k < 4; k++) h = (h ^ uint32_t(made_on_screen[fighter][costume][k].load()) ^ uint64_t(!masks_of[fighter][costume][2 + k].empty()) << 40) * 1099511628211ull;
	return h;
}

// Lion's shaved head on Type B (item 30, Final Tuned's and Evolution's discs). A model's first byte says how it's worn: 0 in
// the hair's place, as every hair item's, 1 over it, as bunny ears. His Type B one alone has 1, a slip in the game's own
// table: the shaved head was drawn inside his hair, nothing to see (a tester, 17 Dec). 0, as his Type A's.
static void shaved_head(Board &board, bool on)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (!board.cart.gdrom || rom.size() < 0x138) return;
	const bool ft = memcmp(&rom[0x134], "BHX", 4) == 0;
	if (!ft && memcmp(&rom[0x134], "BFB", 4) != 0) return;
	const uint32_t at = ft ? 0x2C970C : 0x2857C8, was = 0xFFFFFF01, now = 0xFFFFFF00, model = ft ? 0x00A8000D : 0x00A8000C;
	const uint8_t *r = board.ram.data();
	if (rd32(r, at + 4) != model || (rd32(r, at) != was && rd32(r, at) != now)) return;
	if (const uint32_t want = on ? now : was; rd32(r, at) != want) ram_set(board, at, &want, uint32_t(4));
}

// Final Tuned's old life gauge and timer, VF1's, for a match with both players on the VF1 model (GitHub issue 31). The
// select's end (0x0C04D200) asks for it (0x0C28ED30 = 1) when both picked the model with their card's P+K
// (rob_alt_model_card, 0x0C299258 + side). Customize's is asked for with rob_obj_alt_req (0x0C293D8C + side), which the
// loader sets from the card's only later, so the test takes either, for each player: a match of one of each has it too.
// Its words from 0x0C04D27C, the second address in the padding after the function. (Online only where both builds have
// it, vf4_netplay.cpp's after_rc10_of: the two sides compare main RAM, and rc10's has the test as made. And only with a
// VF1 model on in a look: an rc10 watching two others stays in step else.) VF4_NO_VF1_GAUGE=1: as made
static void vf1_gauge(Board &board, bool on)
{
	static constexpr uint32_t AT = 0x4D27C, WORD = 0x4D2D0, PAD = 0x00090009, CARD = 0x0C299258, REQ = 0x0C293D8C;
	static const uint16_t MADE[] = {0xD211, 0x6120, 0x2118, 0x8905, 0x6123, 0x7101, 0x6110, 0x2118, 0xE401, 0x8B00};
	static const uint16_t EITHER[] = {
		0xD211,   // 0C04D27C mov.l @(0x0C04D2C4),r2   the cards' two (as made)
		0xD314,   //          mov.l @(0x0C04D2D0),r3   the asked for's two
		0x6121,   //          mov.w @r2,r1
		0x6431,   //          mov.w @r3,r4
		0x241B,   //          or r1,r4                 a byte a player
		0x6148,   //          swap.b r4,r1
		0x2419,   //          and r1,r4                both
		0xE101,   //          mov #1,r1
		0xA001,   //          bra 0x0C04D292           the call, r4 what's asked
		0x2419,   //          and r1,r4
	};
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (!board.cart.gdrom || rom.size() < 0x138 || memcmp(&rom[0x134], "BHX", 4) != 0) return;
	static const bool off = getenv("VF4_NO_VF1_GAUGE") != nullptr;
	const uint8_t *r = board.ram.data();
	const bool made = memcmp(r + AT, MADE, sizeof MADE) == 0 && rd32(r, WORD) == PAD, ours = memcmp(r + AT, EITHER, sizeof EITHER) == 0 && rd32(r, WORD) == REQ;
	if (rd32(r, 0x4D2C4) != CARD || (!made && !ours)) return;   // (not the game's code there, or not yet)
	const bool want = on && !off;
	if (want && made) ram_set(board, WORD, &REQ, 4), ram_set(board, AT, EITHER, sizeof EITHER);
	else if (!want && ours) ram_set(board, AT, MADE, sizeof MADE), ram_set(board, WORD, &PAD, 4);
}

bool vf4_custom_patch(Board &board, const Vf4Look *looks, bool both, const Vf4Look *looks2, bool same_everywhere, bool after_rc10, bool vf1_kept)
{
	const CustomAt *c = custom_at(board);
	if (!c || !custom_in_place(board, *c)) return false;
	uint8_t *r = board.ram.data();
	for (const Patch16 &p : c->code)
		if (const uint16_t want = looks ? p.now : p.was; rd16(r, p.at) != want)
		{
			ram_set(board, uint32_t(p.at), &want, 2);
			if (board.cpu.rec) board.cpu.rec->code_written(p.at & ~3u, 4);
		}
	for (const Patch32 &p : c->consts)
		if (const uint32_t want = looks ? p.now : p.was; rd32(r, p.at) != want)
		{
			ram_set(board, uint32_t(p.at), &want, 4);
			if (board.cpu.rec) board.cpu.rec->code_written(p.at, 4);
		}
	shaved_head(board, looks != nullptr);
	bool vf1_on = false;
	for (int f = 0; f < VF4_FIGHTERS; f++) vf1_on = vf1_on || (looks && looks[f].vf1) || (looks2 && looks2[f].vf1);
	vf1_gauge(board, vf1_on && after_rc10);
	own_colours(board, looks, looks2, same_everywhere, after_rc10);
	if (!looks) return true;
	for (int pl = 0; pl < 2; pl++)
	{
		const bool human = c->human_bits ? (rd32(r, c->human_mask) & rd32(r, c->human_bits + 16u * pl)) != 0 : (r[c->human_mask + pl] & 4) != 0;
		if (!human && !both) continue;   // (a human player's only, but for the preview's mirror)
		const Vf4Look *mine = pl == 1 && looks2 ? looks2 : looks;   // (each player's own, a mirror match two looks)
		bool vf1 = false;
		if (c->select_words)
		{
			// the VF1 model: the costume the pick chose (A or B) moved on to the VF1 model's in the same colours, for
			// the fighter the select has for this player (read again as the loading begins: written each field)
			int32_t f, costume;
			memcpy(&f, r + c->select_words + 4 * pl, 4);
			memcpy(&costume, r + c->select_words + 8 + 4 * pl, 4);
			// (as the game's own P+K at the pick does: the side's alternative model asked for, rob_obj_alt_req,
			// 0x0C293D8C + side, taken by the model's loading; the costume left A or B, so the fighter's shadow
			// table, fighter x 2 + costume, is still its own: 2 or 3 there read the next fighter's, no shadow). Only
			// while the select is up (game mode 2): asked for while the cursor's fighter has it, else taken back (the
			// cursor passed one that had), unless the card's own P+K asked (rob_alt_model_card, 0x0C299258 + side)
			constexpr uint32_t ALT_REQ = 0x293D8C, ALT_CARD = 0x299258;
			const uint32_t ph = vf4_fight_phase_at(board);
			uint32_t mode = 0;
			if (ph >= 12 && ph + 4 <= board.ram.size()) memcpy(&mode, r + ph - 12, 4);
			if (mode == 2 && f >= 0 && f < VF4_FIGHTERS && (costume == 0 || costume == 1))
			{
				const uint8_t want = mine[f].vf1 ? 1 : r[ALT_CARD + pl] ? r[ALT_REQ + pl] : 0;
				ram_set(board, ALT_REQ + uint32_t(pl), &want, 1);   // (ram_set: its page marked for the rollback's saves)
			}
			// (against the computer the next stages come with no select, and each one's loading takes the model from the
			// card's flag alone, which the game's own P+K leaves set: Customize's was gone from stage 2 on (issue 31,
			// 23 Dec). So the card's flag too, once the fight's on: after the select's end, where the game writes it
			// itself. vf1_kept, offline alone: online there's a select before every match, and the two sides' memory is compared)
			else if (vf1_kept && human && ph && mode == 3 && mine[r[c->records + c->rec_size * uint32_t(pl) + 3] & 15].vf1 && !r[ALT_CARD + pl])
			{
				const uint8_t one = 1;
				ram_set(board, ALT_CARD + uint32_t(pl), &one, 1);
			}
			// (the VF1 model asked for, by this or the game's own pick: no items or colours on it)
			vf1 = r[ALT_REQ + pl] || r[ALT_CARD + pl] || costume == 2 || costume == 3;
		}
		uint8_t *rec = r + c->records + c->rec_size * pl;
		const int f = (c->fighters ? r[c->fighters + 4u * pl] : rec[3]) & 15;
		if (f >= VF4_FIGHTERS) continue;
		// (each costume's group its own dressing: A's at the first place, B's at the second, 3 Dec; the hair and eyes'
		// byte A's high half, B's low)
		uint8_t he_of[2] = {};
		for (int g = 0; g < 2; g++)
		{
			const Vf4Look l = mine[f].as_costume(g);
			// (no items or colours on the VF1 model: an item's entry has models for A and B only, and with colours its
			// loading never ends; and only this version's items: the first VF4's numbered from 193, the others' up to 192)
			// (and none on a cart: it hasn't the items' models (vf4_custom_items_work), so a look made on a disc version
			// with, say, a head item put a number the cart's own list has otherwise)
			uint8_t items[4] = {};
			// (and only an item this version's list has in that place: another version's number would put whatever this
			// list has there, or past its end)
			for (int k = 0; k < 4 && !vf1 && board.cart.gdrom; k++)
				if (l.item[k] > c->look_base && (c->look_base || l.item[k] <= VF4_LOOK_BASE))
				{
					const std::vector<uint8_t> here = vf4_custom_items(board, f, k);
					if (here.empty() || std::find(here.begin(), here.end(), l.item[k]) != here.end())   // (no list read: as before)
						items[k] = uint8_t(l.item[k] - c->look_base - 1 + c->item_first);
				}
			ram_set(board, uint32_t(rec - r) + c->items_at[g], items, 4);   // (ram_set: the page marked for the rollback's saves)
			// (an own colour: value 1's place. The first VF4 has none of them, no table known: a look with one, made in the
			// other games, has the colour chosen under it there. It had value 1, the game's second: 22 Dec)
			const bool own = !after_rc10 || colour_tab(board);
			uint32_t colours = 0;
			for (int k = 0; k < 4 && !vf1; k++) colours |= uint32_t((l.rgb[k] && own ? 1 : !same_everywhere && l.colour[k] >= 1u << c->colour_bits ? 0 : l.colour[k]) & ((1u << c->colour_bits) - 1)) << (c->colour_bits * k);   // (Final Tuned's 16 to 19 in the others: as made, not 1 to 3. Online as before till the online version next changes)
			ram_set(board, uint32_t(rec - r) + c->colours_at[g], &colours, c->colour_bits == 4 ? 2 : 4);
			he_of[g] = uint8_t(((l.hair_rgb ? 1 : l.hair) & 3) << 2 | ((l.eye_rgb ? 1 : l.eye) & 3));   // (own hair and eye colours: value 1's place)
		}
		const Vf4Look &l = mine[f];
		// (costume A's in the high four bits, B's in the low: the other way round since each costume has had its own
		// (3 Dec), so a fight's Type A wore the hair and eye colours chosen for Type B and B wore A's, unseen while the
		// two were dressed alike. A tester's Goh, pink hair on Type B in Customize and none of it in the fight, 20 Dec.
		// Seen with each look's hair and eyes changed alone: Final Tuned's Goh in both costumes, Sarah's and Pai's A,
		// Evolution's Goh's A. It's in the game's memory on both sides online: with vf4-online-36)
		if (c->hair_eyes_at) { const uint8_t he = uint8_t(he_of[0] << 4 | he_of[1]); ram_set(board, uint32_t(rec - r) + c->hair_eyes_at, &he, 1); }
		if (c->moves_at)   // (the change moves)
		{
			uint16_t w;
			memcpy(&w, rec + c->moves_at, 2);
			w = uint16_t((w & ~0x60u) | (l.moves & 3u) << 5);
			ram_set(board, uint32_t(rec - r) + c->moves_at, &w, 2);
		}
	}
	return true;
}

bool vf4_select_at(const Board &board, uint32_t &slots, uint32_t &cursors)
{
	Select s;
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (board.cart.gdrom && rom.size() >= 0x138 && memcmp(&rom[0x134], "BHX", 4) == 0)
		s = {0x2997C0, 0x3778DC};   // (Final Tuned's: dural_final_tuned's, not select_of's, whose Dural swap it hasn't)
	else if (!select_of(board, s)) return false;
	slots = s.slots;
	cursors = s.cursors;
	return true;
}

uint32_t vf4_fight_phase_at(const Board &board)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (board.cart.gdrom && rom.size() >= 0x138 && memcmp(&rom[0x134], "BHX", 4) == 0) return 0x243148;   // (Final Tuned)
	if (rom.size() < 0x138 || memcmp(&rom[0x134], "BFB", 4) != 0) return 0;
	return board.cart.gdrom ? 0x1FE184 : 0x1F3184;   // (Evolution: the getter at 0x23400 the cart, 0x23480 the disc)
}

// The first VF4's fight mode and phase: bytes, the mode at 0x0C16365E and its phase after it (the disc's 0x4BE8 on,
// as the rest of its fight's block: the Ready count, the human word, the stage word), the dispatcher (0x0C02E000)
// calling the phase's function from the mode's table (0x0C162E80, 0x88 bytes a mode: GAME MODE the fourth). Its
// phases are Evolution's but for GAME_APPOSE_INIT, which it hasn't: from the entrances (6) on, one less. The phase
// byte is every mode's (the select's own reaches 8 as it ends): a fight's only while the mode is the fight's, 3.
static uint32_t first_vf4_fight(const Board &board) { return board.cart.gdrom ? 0x168246 : 0x16365E; }
constexpr uint8_t FIRST_VF4_GAME_MODE = 3;
bool vf4_first_mode(const Board &board, uint32_t &mode, uint32_t &phase)
{
	if (!first_vf4(board)) return false;
	mode = board.ram[first_vf4_fight(board)], phase = board.ram[first_vf4_fight(board) + 1];
	return true;
}
constexpr uint32_t NOT_A_FIGHT = 0xFF;

bool vf4_stage_select_up(const Board &board)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (!board.cart.gdrom || rom.size() < 0x138 || memcmp(&rom[0x134], "BHX", 4) != 0) return false;
	uint32_t mode, phase;
	memcpy(&mode, &board.ram[0x243148 - 12], 4);
	memcpy(&phase, &board.ram[0x243148], 4);
	return mode == 2 && phase >= 5 && phase <= 7;
}
bool vf4_select_up(const Board &board)
{
	Vf4Fight f;
	if (first_vf4(board)) return vf4_fight_read(board, f) && f.phase == 255 && (f.human[0] || f.human[1]);
	Vf4Screen sc;
	return vf4_screen_read(board, sc) && sc.screen == 1;
}
bool vf4_fight_phase_known(const Board &board) { return vf4_fight_phase_at(board) || first_vf4(board); }

uint32_t vf4_fight_phase(const Board &board)
{
	if (first_vf4(board))
	{
		if (board.ram[first_vf4_fight(board)] != FIRST_VF4_GAME_MODE) return NOT_A_FIGHT;
		const uint32_t v = board.ram[first_vf4_fight(board) + 1];
		return v >= 6 && v < 0xFF ? v + 1 : v;
	}
	const uint32_t at = vf4_fight_phase_at(board);
	return at ? rd32(board.ram.data(), at) : 0;
}

void vf4_fight_phase_set(Board &board, uint32_t phase)
{
	if (first_vf4(board))
	{
		if (board.ram[first_vf4_fight(board)] == FIRST_VF4_GAME_MODE)
			board.ram[first_vf4_fight(board) + 1] = uint8_t(phase >= 7 ? phase - 1 : phase);   // (6, the entrances' start: their own)
		return;
	}
	if (const uint32_t at = vf4_fight_phase_at(board)) memcpy(&board.ram[at], &phase, 4);
}

uint32_t vf4_ready_count_at(const Board &board)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (first_vf4(board)) return first_vf4_fight(board) + 0x16;
	if (board.cart.gdrom && rom.size() >= 0x138 && memcmp(&rom[0x134], "BHX", 4) == 0) return 0x292550;   // (Final Tuned)
	if (rom.size() < 0x138 || memcmp(&rom[0x134], "BFB", 4) != 0) return 0;
	return board.cart.gdrom ? 0x24CAD0 : 0x241B78;   // (found as the one count down a field at a time that ends Ready)
}

uint32_t vf4_stage_at(const Board &board)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (first_vf4(board)) return first_vf4_fight(board) + 0x1CA;   // (the first VF4: its GAME_LOAD's, beside each player's fighter)
	if (board.cart.gdrom && rom.size() >= 0x138 && memcmp(&rom[0x134], "BHX", 4) == 0) return 0x2926DC;   // (Final Tuned)
	if (rom.size() < 0x138 || memcmp(&rom[0x134], "BFB", 4) != 0) return 0;
	return board.cart.gdrom ? 0x24CC80 : 0x241D2C;   // (Evolution: the word the loading's call to the stage's load reads)
}

const std::vector<Vf4Stage> &vf4_stages()
{
	static const std::vector<Vf4Stage> v = {
		{16, "djo"}, {5, "umi"}, {4, "yam"}, {3, "sui"}, {2, "cas"}, {0, "rom"}, {1, "nyc"}, {17, "gdn"},
		{19, "hbr"}, {20, "cav"}, {21, "noh"}, {22, "are"}, {23, "ban"}, {18, "vip"}, {11, "dur"},
	};
	return v;
}

bool vf4_fighter_pos(const Board &board, int player, float pos[3])
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	uint32_t ptrs, at, w;
	if (first_vf4(board))   // (the first VF4: each player's fight work in place, 0x7A8 bytes apart, the dressing's)
		w = (board.cart.gdrom ? 0x0C442CFC : 0x0C4537C4) + 0x7A8u * uint32_t(player & 1), at = 0x78;
	else
	{
		if (board.cart.gdrom && rom.size() >= 0x138 && memcmp(&rom[0x134], "BHX", 4) == 0) ptrs = 0x29F9F0, at = 0xA8;   // (Final Tuned)
		else if (rom.size() >= 0x138 && memcmp(&rom[0x134], "BFB", 4) == 0) ptrs = board.cart.gdrom ? 0x267AB4 : 0x25CE18, at = 0xA4;
		else return false;
		memcpy(&w, &board.ram[ptrs + 4u * uint32_t(player & 1)], 4);
	}
	w &= 0x1FFFFFFF;
	if (w < 0x0C000000 || w - 0x0C000000 + at + 12 > board.ram.size()) return false;
	float p[3];
	memcpy(p, &board.ram[w - 0x0C000000 + at], 12);
	for (float v : p) if (!(std::fabs(v) < 1000)) return false;   // (not a fight's yet: NaN or far off)
	memcpy(pos, p, 12);
	return true;
}

bool vf4_camera_hold(Board &board, bool on)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (rom.size() < 0x138) return false;
	const bool tuned = board.cart.gdrom && memcmp(&rom[0x134], "BHX", 4) == 0;
	if (!tuned && memcmp(&rom[0x134], "BFB", 4) != 0) return false;
	// (the camera routine's call of the turn: mov r9,r6 / fmov fr12,fr4 / mov.l @(disp),r1 / jsr @r1 / nop /
	// fldi1 fr1 / fmov fr13,fr0 / fsub fr1,fr0; the disc's at 0x0C02A0E4; Final Tuned's, at 0x0C02BEA4, mov r8,r6)
	static const uint16_t before[2] = {0x6693, 0xF4CC}, after[4] = {0x0009, 0xF19D, 0xF0DC, 0xF011};
	constexpr uint16_t JSR = 0x410B, NOP = 0x0009;
	uint8_t *r = board.ram.data();
	auto h = [&](uint32_t a) { uint16_t v; memcpy(&v, r + a, 2); return v; };
	auto here = [&](uint32_t a) {   // (a: the jsr's address)
		return a >= 6 && a + 10 <= board.ram.size() && (h(a - 6) & 0xFF0F) == (before[0] & 0xFF0F) && h(a - 4) == before[1] && (h(a - 2) & 0xFF00) == 0xD100 &&
		       (h(a) == JSR || h(a) == NOP) && h(a + 2) == after[0] && h(a + 4) == after[1] && h(a + 6) == after[2] && h(a + 8) == after[3];
	};
	static uint32_t at[3] = {0, 0, 0};   // (the Evo cart, its disc, Final Tuned: found once)
	static int tries[3] = {0, 0, 0};
	const int which = tuned ? 2 : board.cart.gdrom ? 1 : 0;
	uint32_t &a = at[which];
	if (!a || !here(a))
	{
		a = 0;
		if (tries[which]++ % 600) return false;   // (the code not loaded yet: looked for now and then)
		for (uint32_t i = 6; i + 10 <= 0x400000 && i + 10 <= board.ram.size(); i += 2)
			if (here(i)) { a = i; break; }
		if (!a) return false;
	}
	const uint16_t want = on ? NOP : JSR;
	if (h(a) != want)
	{
		ram_set(board, uint32_t(a), &want, uint32_t(2));
		if (board.cpu.rec) board.cpu.rec->code_written(a & ~3u, 4);
	}
	return true;
}

// (the fight camera's place in RAM: Final Tuned's, Evolution's disc's or cart's; 0 for another version)
static uint32_t fight_camera(const Board &board)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (rom.size() < 0x138) return 0;
	if (first_vf4(board)) return board.cart.gdrom ? 0x40B924 : 0x41C4E4;   // (the first VF4's: no sweep at a round's start to hold)
	const bool tuned = board.cart.gdrom && memcmp(&rom[0x134], "BHX", 4) == 0;
	if (!tuned && memcmp(&rom[0x134], "BFB", 4) != 0) return 0;
	return tuned ? 0x370CE0 : board.cart.gdrom ? 0x30EAFC : 0x30EAF8;
}

bool vf4_camera_get(const Board &board, float eye[3], float at[3], float *to, float *fov)
{
	const uint32_t cam = fight_camera(board);
	if (!cam) return false;
	memcpy(eye, board.ram.data() + cam, 12);
	memcpy(at, board.ram.data() + cam + 24, 12);
	if (to) memcpy(to, board.ram.data() + cam + 12, 12);
	if (fov) memcpy(fov, board.ram.data() + cam + 0x4C, 4);
	return true;
}

bool vf4_camera_set(Board &board, const float eye[3], const float at[3], float fov, const float *eased)
{
	// the eye twice (where it's going, and where it is on its way: eased, else the same), the point looked at, and
	// that point a unit lower (as the game keeps them); the view's height at +0x4C and again at +0x54 (Final Tuned's
	// laid out the same)
	const uint32_t cam = fight_camera(board);
	if (!cam) return false;
	const float *e2 = eased ? eased : eye;
	const float v[12] = {eye[0], eye[1], eye[2], e2[0], e2[1], e2[2], at[0], at[1], at[2], at[0], at[1] - 1, at[2]};
	uint8_t *r = board.ram.data();
	ram_set(board, uint32_t(cam), v, uint32_t(sizeof v));
	ram_set(board, uint32_t(cam + 0x4C), &fov, uint32_t(4));
	ram_set(board, uint32_t(cam + 0x54), &fov, uint32_t(4));
	return true;
}

namespace {
// Each version's card: its format (Final Tuned's 4: the CRCs' polynomial 0x8005, the header's 22 bytes after its CRC,
// the body's 58 after its, the header's copy 24 from +84; the experience at +28, the emblem +43, the name +44.
// Evolution's 2, as it formats a blank card and Final Tuned reads one: polynomial 0x1021, 24, 54 from +28 and the copy
// from +82 with its CRC; the experience +30, the emblem +45, the name +46), and the game's RAM it's read into. 0: not
// found on that version (what needs it left out).
struct CardsAt
{
	int format;
	uint32_t card_use;                                 // (the Card 1P/2P Use switches' copies, a byte a player)
	uint32_t card_start, close_hour, close_weekday;    // (the card service's hours: Final Tuned's)
	uint32_t region_at;                                // (Evolution: its card code's region test's constant)
	uint32_t flags, records, record, images, image, teams, entry, thresholds;
	int columns, rows;                                 // (the select's grid)
	uint32_t titles;                                   // (Final Tuned's title records, 0xAC bytes a player)
};
// Final Tuned's select, the end of its card part as vf4_cards_patch writes it (there: why), and where its two bytes are
constexpr uint32_t FT_SELECT_FREE = 0x4AA38;
const uint16_t FT_SELECT_TAIL[] = {
	0x6093,   // 0C04A9F8 mov r9,r0                (as made, with r9 and r10 for the two tables' places: the card's fighter's
	0x01BC,   //          mov.b @(r0,r11),r1       place's two counters 14 when both are 0, as the select puts the cursor there)
	0x311C,   //          add r1,r1
	0xD26D,   //          mov.l @(0x0C04ABB4),r2   0x0C41FC30
	0x6713,   //          mov r1,r7
	0x372C,   //          add r2,r7
	0x6373,   //          mov r7,r3
	0x6134,   //          mov.b @r3+,r1
	0x6230,   //          mov.b @r3,r2
	0x312C,   //          add r2,r1
	0x2118,   //          tst r1,r1
	0x8B02,   //          bf 0x0C04AA16
	0xE10E,   //          mov #14,r1
	0x2710,   //          mov.b r1,@r7
	0x2310,   //          mov.b r1,@r3
	0xD007,   // 0C04AA16 mov.l @(0x0C04AA34),r0   the bytes
	0x00BC,   //          mov.b @(r0,r11),r0       this player's
	0x2008,   //          tst r0,r0
	0x8904,   //          bt 0x0C04AA28            clear: held to the card's fighter, as made
	0xD053,   //          mov.l @(0x0C04AB6C),r0   0x0C049580: the player's inputs
	0x400B,   //          jsr @r0
	0x64B3,   //          mov r11,r4
	0xA00C,   //          bra 0x0C04AA40           the game's own cursor code
	0x6803,   //          mov r0,r8
	0x0009,   // 0C04AA28 nop                      (and on to 0x0C04AA2C's bra 0x0C04AC38)
	0x0009,
};
// Evolution's (disc), the same: its cursor routine's card part (0x0C0488E0, from 0x0C04895C up to the game's own cursor
// code at 0x0C0489C0, the gap before it with it) as made and as written, and its two bytes in the next gap
constexpr uint32_t EVO_SELECT_FREE = 0x48A34, EVO_SELECT_CARD_AT = 0x4895C, EVO_SELECT_TAIL_AT = 0x4899C;
const uint16_t EVO_SELECT_MADE[] = {
	0x68C3, 0x4808, 0x64CC, 0xD06C, 0x400B, 0x0009, 0x6203, 0xD16B, 0x6013, 0x0826,
	0x64C3, 0xD06A, 0x400B, 0x0009, 0x6103, 0x6093, 0x0C14, 0xD368, 0x611E, 0x6613,
	0x366C, 0x6033, 0x016C, 0x6763, 0x7701, 0x027C, 0x312C, 0x2118, 0x8B02, 0xE10E,
	0x0614, 0x0714, 0xD159, 0x6013, 0x02CC, 0xD159, 0x6013, 0x01CC, 0x3210, 0x8918,
	0xA1D5, 0x0009, 0x0009, 0x0009, 0x0009, 0x0009, 0x0009, 0x0009, 0x0009, 0x0009,
};
const uint16_t EVO_SELECT_CARD[] = {
	0x64CC,   // 0C04895C extu.b r12,r4            (as made but for r8, kept the player's inputs)
	0xD06D,   //          mov.l @(0x0C048B14),r0   0x0C07E640: the card's fighter
	0x400B,   //          jsr @r0
	0x0009,   //          nop
	0x63C3,   //          mov r12,r3
	0x4308,   //          shll2 r3
	0xD16B,   //          mov.l @(0x0C048B18),r1   0x0C24CC84: the select's fighters
	0x331C,   //          add r1,r3
	0x2302,   //          mov.l r0,@r3
	0x64C3,   //          mov r12,r4
	0xD06A,   //          mov.l @(0x0C048B1C),r0   0x0C04D840: that fighter's place
	0x400B,   //          jsr @r0
	0x0009,   //          nop
	0x6103,   //          mov r0,r1
	0x6093,   //          mov r9,r0
	0x0C14,   //          mov.b r1,@(r0,r12)       the cursor there
	0x0009,   // 0C04897C nop                      (and the place's counters as made, 0x0C04897E to 0x0C04899A)
};
const uint16_t EVO_SELECT_TAIL[] = {
	0xC725,   // 0C04899C mova @(0x0C048A34),r0    the bytes
	0x00CC,   //          mov.b @(r0,r12),r0       this player's
	0x2008,   //          tst r0,r0
	0x8B0D,   //          bf 0x0C0489C0            set: the game's own cursor code, from the card's fighter's place
	0x68C3,   // 0C0489A4 mov r12,r8               clear: held there, as made from here (r8 the player's four times)
	0x4808,   //          shll2 r8
	0x6093,   //          mov r9,r0
	0x02CC,   //          mov.b @(r0,r12),r2       the cursor
	0xD156,   //          mov.l @(0x0C048B08),r1   0x0C3C6460
	0x6013,   //          mov r1,r0
	0x01CC,   //          mov.b @(r0,r12),r1       and where it was
	0x3210,   //          cmp/eq r1,r2
	0x8913,   //          bt 0x0C0489DE            the same
	0xA1D0,   //          bra 0x0C048D5A           moved
	0x0009,   //          nop
};
const CardsAt FT_CARDS = {4, 0x375B00, 0x375B13, 0x375B2C, 0x375B60, 0, 0x37E40C, 0x37E4F4, 0x1E0, 0x37E8B4, 0x68, 0x41F2E0, 0x370C84, 0x188320, 5, 3, 0x4313C4};
const CardsAt EVO_DISC_CARDS = {2, 0x31B24C, 0, 0, 0, 0x046520, 0x31B27C, 0x31B29C, 0x160, 0x31B55C, 0xAC, 0, 0x2D1124, 0x16F254, 8, 2, 0};
const CardsAt *cards_at(const Board &board)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (!board.cart.gdrom || rom.size() < 0x138) return nullptr;
	if (memcmp(&rom[0x134], "BHX", 4) == 0) return &FT_CARDS;
	if (memcmp(&rom[0x134], "BFB", 4) == 0) return &EVO_DISC_CARDS;
	return nullptr;
}
} // namespace

namespace {
// (the next UTF-8 letter at i: its code, i past it; a broken one 0xFFFD, one byte)
uint32_t next_utf8(const std::string &s, size_t &i)
{
	const unsigned char c = (unsigned char)s[i];
	int n = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
	if (n < 0 || i + size_t(n) >= s.size() + (n ? 0 : 1)) { i++; return 0xFFFD; }
	uint32_t v = n == 0 ? c : n == 1 ? c & 0x1F : n == 2 ? c & 0x0F : c & 0x07;
	for (int k = 1; k <= n; k++)
	{
		const unsigned char d = (unsigned char)s[i + size_t(k)];
		if ((d & 0xC0) != 0x80) { i++; return 0xFFFD; }
		v = v << 6 | (d & 0x3F);
	}
	i += size_t(n) + 1;
	return v;
}
// (a letter's two EUC bytes in the game's font, JIS X 0208's: the kana, the signs (★ ♪), full-width letters and kanji;
// 0 if it has none. Kana only before 12 Dec: testers asked for the stars and kanji their arcade cards had)
struct Jis { uint16_t unicode, euc; };
const Jis JIS[] = {
#include "jis0208.inc"
};
uint16_t euc_of(uint32_t c)
{
	if (c < 0x80 || c > 0xFFFF) return 0;
	const Jis *end = JIS + sizeof JIS / sizeof JIS[0];
	const Jis *at = std::lower_bound(JIS, end, c, [](const Jis &j, uint32_t v) { return j.unicode < v; });
	return at != end && at->unicode == c ? at->euc : 0;
}
// a card's text in the game's bytes (to max of them, a two-byte letter that doesn't fit left off; a letter the font
// hasn't a space; upper: ASCII letters in capitals, as the game's own team names)
std::string card_euc(const std::string &utf8, size_t max, bool upper)
{
	std::string o;
	for (size_t i = 0; i < utf8.size();)
	{
		const uint32_t c = next_utf8(utf8, i);
		if (const uint16_t e = euc_of(c))
		{
			if (o.size() + 2 > max) break;
			o += char(e >> 8), o += char(e & 0xFF);
		}
		else
		{
			if (o.size() + 1 > max) break;
			o += c >= 0x20 && c < 0x7F ? char(upper ? toupper(int(c)) : int(c)) : ' ';
		}
	}
	return o;
}
// the name's bytes on the card (to 19)
std::string card_name_euc(const std::string &utf8) { return card_euc(utf8, size_t(VF4_CARD_NAME_BYTES), false); }
} // namespace

// (the letters a name, team or comment may have: ASCII and all the game's font has, JIS X 0208's: the kana, the signs
// (★ ♪), full-width letters and kanji. The menus draw them from Noto Sans JP's Medium, which carries the same set,
// tools/fonts/subset.py)
bool vf4_card_name_letter(uint32_t code) { return (code >= 0x20 && code < 0x7F) || euc_of(code) != 0; }

int vf4_card_name_bytes(const std::string &utf8)
{
	int n = 0;
	for (size_t i = 0; i < utf8.size();)
	{
		const uint32_t c = next_utf8(utf8, i);
		if (!vf4_card_name_letter(c)) return -1;
		n += euc_of(c) ? 2 : 1;
	}
	return n;
}

std::string vf4_card_name_shown(const std::string &utf8)
{
	std::string o;
	for (size_t i = 0; i < utf8.size();)
	{
		const size_t at = i;
		const uint32_t c = next_utf8(utf8, i);
		o += vf4_card_name_letter(c) ? utf8.substr(at, i - at) : std::string(" ");
	}
	return o;
}

// (a team or comment as the game shows it: as typed, a letter its font hasn't a space; a comment's borrowed ASCII
// letters spaces too)
std::string vf4_card_shown(const std::string &text, bool comment)
{
	std::string o;
	for (size_t i = 0; i < text.size();)
	{
		const size_t at = i;
		const uint32_t c = next_utf8(text, i);
		o += vf4_card_name_letter(c) && !(comment && c < 0x80 && strchr(BORROWED, int(c))) ? text.substr(at, i - at) : std::string(" ");
	}
	return o;
}

int vf4_card_comment_bytes(const std::string &utf8)
{
	for (const char ch : utf8) if (ch && strchr(BORROWED, ch)) return -1;
	return vf4_card_name_bytes(utf8);
}

int vf4_cards_format(const Board &board) { const CardsAt *a = cards_at(board); return a ? a->format : 0; }

namespace {
uint16_t card_crc(const uint8_t *p, int n, uint16_t poly)   // (CRC-16, from 0, the high bit first)
{
	uint16_t r = 0;
	for (int i = 0; i < n; i++)
	{
		r ^= uint16_t(p[i] << 8);
		for (int b = 0; b < 8; b++) r = r & 0x8000 ? uint16_t((r << 1) ^ poly) : uint16_t(r << 1);
	}
	return r;
}
void card_text(uint8_t *to, const std::string &s, size_t n)   // (the game's letters: upper case; others as spaces)
{
	memset(to, 0, n);
	for (size_t i = 0; i < s.size() && i < n - 1; i++)
	{
		const unsigned char c = (unsigned char)toupper((unsigned char)s[i]);
		to[i] = c >= 0x20 && c < 0x7F ? c : ' ';
	}
}
// RAM bytes set where they differ (the recompiler told)
void ram_set(Board &board, uint32_t off, const void *v, uint32_t n)
{
	if (memcmp(board.ram.data() + off, v, n) == 0) return;
	memcpy(board.ram.data() + off, v, n);
	if (board.cpu.rec) board.cpu.rec->code_written(off & ~3u, ((off & 3u) + n + 3u) & ~3u);
}
// A command for Evolution's sound driver, queued as the game's own sender does it (the disc's 0x0C0E8840: the ring's
// next place, a pointer into sound RAM at 0x0C557680, 0xA0800400 to 0xA0800500 four bytes a place; taken only while
// the place is empty and the sender's own flag, 0x0C55767C, is down). GitHub issue 12: with a card in, Evolution
// holds the cursor to the card's fighter and follow moves the card's instead, so the game never asked for the
// cursor's sound (0x000400A9, as it sends it for a move with no card: VF4_TRACE at the sender, 15 Dec)
void evo_sound_cmd(Board &board, uint32_t cmd)
{
	const uint32_t LOCK = 0x55767C, PTR = 0x557680;
	uint32_t lock, ptr;
	memcpy(&lock, board.ram.data() + LOCK, 4);
	memcpy(&ptr, board.ram.data() + PTR, 4);
	if (lock || ptr < 0xA0800400u || ptr >= 0xA0800500u || (ptr & 3)) return;
	const uint32_t off = ptr & 0x7FFFFFu;
	if (off + 4 > board.aram.size()) return;
	uint32_t now;
	memcpy(&now, board.aram.data() + off, 4);
	if (now) return;   // (the driver hasn't taken the last one from this place yet: the game's sender gives up too)
	board.aram_set32(off, cmd);
	ptr = ptr + 4 == 0xA0800500u ? 0xA0800400u : ptr + 4;
	ram_set(board, PTR, &ptr, 4);
}
// A fighter's experience byte and points as the card holds them (below 1st dan the experience, 0-99, a level each
// 100; from 1st dan the win and loss streaks, 4 bits each, and the points), set so the game's own rank rule moves it
// on the same win this program's does: a match won against a person going up a rank (the game's own 「昇格戦」 under
// the name through the match, and its 「...に昇格 / RANKING MATCH」 after it). Below 1st dan a win against another
// card adds at least 6 (18 at the same level) and a loss at most 5: 94. From 1st dan the game moves only between two
// cards of one rank, at its streak or points from its table (thresholds: 8 bytes a level from 1st dan, the streak and
// points up, then down; -1 none): each one short. Else nothing that moves it.
void card_progress(const Vf4CardFighter &d, int level, const uint8_t *ram, uint32_t thresholds, uint8_t &exp, uint8_t &point)
{
	exp = point = 0;
	if (!d.promote) return;
	if (level < 10) { exp = 94; return; }
	if (!ram || !thresholds) return;
	int16_t t[2];
	memcpy(t, ram + thresholds + 8u * uint32_t(level - 10), 4);
	if (t[0] > 0) exp = uint8_t(std::min(t[0] - 1, 15) << 4);
	if (t[1] > 0) point = uint8_t(std::min<int>(t[1] - 1, 127));
}
// Final Tuned's card items (docs/ITEMS-RESEARCH.md): a fighter's item number to its bit on the card, 200 bytes a
// fighter (0xFF: not one a card holds), read at run time; in place once fighter 0's bits are each under 64, none twice
constexpr uint32_t FT_ITEM_BITS = 0x18A870;
bool item_bits_ok(const uint8_t *ram)
{
	if (!ram) return false;
	uint64_t seen = 0;
	for (int i = 0; i < 200; i++)
	{
		const uint8_t b = ram[FT_ITEM_BITS + i];
		if (b == 0xFF) continue;
		if (b >= 64 || (seen >> b & 1)) return false;
		seen |= uint64_t(1) << b;
	}
	return seen != 0;
}
int item_bit(const uint8_t *ram, int f, int item)
{
	if (f < 0 || f >= VF4_FIGHTERS || item <= 0 || item >= 200) return -1;
	const uint8_t b = ram[FT_ITEM_BITS + 200u * uint32_t(f) + uint32_t(item)];
	return b < 64 ? b : -1;
}
// (the card's 64 bits for what's owned, and Final Tuned's extra win poses always: items 121-127, the game's own table
// giving each fighter but Dural their bits. VF.NET gave them; without them the winner's P+K+G and P+G with a direction
// come out as the plain poses. Written and seen alike, so never read back as an award)
uint64_t owned_bits(const uint8_t *ram, int f, const std::bitset<256> &owned)
{
	uint64_t v = 0;
	for (int i = 1; i < 200; i++)
		if (owned.test(size_t(i)) || (i >= 121 && i <= 127 && f != 13))
			if (const int b = item_bit(ram, f, i); b >= 0) v |= uint64_t(1) << b;
	return v;
}
// The games a card says were played, all of them (2 Dec, the testers: a total means something, a card's plays left don't).
// The records are the matches against people since 19 Dec, and summed up they had a player of the computer's at 0 or 1
int card_plays(const Vf4Card &c)
{
	int games = 0;
	for (const Vf4CardFighter &e : c.fighters) games += std::max(0, e.wins) + std::max(0, e.losses);
	return c.plays >= 0 ? c.plays : games;
}
void card_make(const Vf4Card &c, uint8_t out[128], const uint8_t *ram, const CardsAt &at)
{
	memset(out, 0, 128);
	out[0] = 0x10, out[12] = 0x04, out[13] = 0x6C;   // (the reader's 20 bytes, as a card it's formatted)
	uint8_t *p = out + 0x14;                          // (the record: 108 bytes)
	const bool ft = at.format == 4;
	const int f = std::clamp(c.fighter, 0, VF4_FIGHTERS - 1);
	const Vf4CardFighter &d = c.fighters[size_t(f)];
	const int wins = std::clamp(d.wins, 0, 0xFFFF), losses = std::clamp(d.losses, 0, 0xFFFF);
	p[2] = ft ? 0xB3 : 0xA3;                          // (formatted)
	p[3] = uint8_t(f);
	p[4] = uint8_t(std::clamp(d.level, 0, 30));
	p[5] = uint8_t(wins), p[6] = uint8_t(wins >> 8);
	p[7] = uint8_t(losses), p[8] = uint8_t(losses >> 8);
	// (its plays left, the low 9 bits (Final Tuned's 0x200 a mark it keeps; 0 the card refused), the game taking one
	// as it's read: here the profile's games played, all fighters', counting up instead (2 Dec, the testers: a total
	// played means something, plays left doesn't). One more than that written, so it shows the total; at most 510)
	const int left = std::clamp(card_plays(c) + 1, 1, 511);
	p[17] = uint8_t(left), p[18] = uint8_t((left >> 8) | (ft ? 0x02 : 0x00));
	const int body = ft ? 26 : 28;                    // (the body, after its CRC: its play id, experience, points, ... the emblem, the name)
	p[body] = 0x60, p[body + 1] = 0x48;
	card_progress(d, p[4], ram, at.thresholds, p[body + 2], p[body + 3]);
	p[body + 17] = uint8_t(std::clamp(c.emblem, 0, 174));
	if (ft)   // (the titles' marks: each kind's level's low 2 bits, 2 bits a kind, and the ninth's; as the game checks them)
	{
		const Vf4CardTitles &t = c.titles[size_t(f)];
		uint16_t marks = 0;
		for (int i = 0; i < 7; i++) marks |= uint16_t((t.level[i] & 3) << (2 * i));
		if (t.god) marks |= 1u << 14;
		p[22] = uint8_t(marks), p[23] = uint8_t(marks >> 8);
	}
	// (offline: the items the profile owns, the record's 64 bits, and its coins, bits 3-4 of +18. Online: the extra win
	// poses' alone, every card's, the same on both machines: without them the winner had only the plain ones there (a
	// tester asked, 15 Dec). VF4_NO_ONLINE_POSES=1: none, as till rc5)
	static const bool no_poses = getenv("VF4_NO_ONLINE_POSES") != nullptr;
	if (ft && (c.items || !no_poses) && item_bits_ok(ram))
	{
		const uint64_t bits = owned_bits(ram, f, c.items ? c.owned[size_t(f)] : std::bitset<256>{});
		for (int i = 0; i < 8; i++) p[9 + i] = uint8_t(bits >> (8 * i));
		if (c.items) p[18] |= uint8_t((c.coins[size_t(f)] & 3) << 3);
	}
	if (c.name_typed)   // (the name as typed, lower case and kana too: the game draws them, as the arcade's cards had them)
	{
		const std::string e = card_name_euc(c.name);
		memset(p + body + 18, 0, 20);
		memcpy(p + body + 18, e.data(), std::min(e.size(), size_t(VF4_CARD_NAME_BYTES)));
	}
	else card_text(p + body + 18, c.name, 20);
	// (tests: VF4_TEST_CARD_BYTES=I=V,... (decimal I, hex V): the record's byte I made V before its CRCs, for finding
	// what the game keeps where)
	static const char *const test_bytes = getenv("VF4_TEST_CARD_BYTES");
	if (test_bytes)
		for (const char *q = test_bytes; *q;)
		{
			char *e;
			const long i = strtol(q, &e, 10);
			if (*e != '=') break;
			const long v = strtol(e + 1, &e, 16);
			if (i >= 2 && i < 108) p[i] = uint8_t(v);
			q = *e == ',' ? e + 1 : e;
		}
	const uint16_t poly = ft ? 0x8005 : 0x1021;
	const int head = ft ? 22 : 24, copy = ft ? 84 : 82, body_n = ft ? 58 : 54;
	const uint16_t h = card_crc(p + 2, head, poly);
	p[0] = uint8_t(h), p[1] = uint8_t(h >> 8);
	const uint16_t b = card_crc(p + body, body_n, poly);   // (the body's CRC just before it)
	p[body - 2] = uint8_t(b), p[body - 1] = uint8_t(b >> 8);
	memcpy(p + copy, p, size_t(108 - copy));          // (the header's copy)
}
} // namespace

void vf4_card_make(const Vf4Card &c, uint8_t out[128], const uint8_t *ram)
{
	card_make(c, out, ram, FT_CARDS);
}

bool vf4_card_awards_on(const Board &board)
{
	const CardsAt *a = cards_at(board);
	const uint8_t *r = board.ram.data();
	if (!a || a->format != 4 || !item_bits_ok(r)) return false;
	return true;
}

bool vf4_card_prize_read(const Board &board, int player, int &fighter, uint64_t &bits, int &money)
{
	const CardsAt *a = cards_at(board);
	const uint8_t *r = board.ram.data();
	if (!a || a->format != 4 || !item_bits_ok(r) || player < 0 || player > 1) return false;
	const uint8_t *img = r + a->images + a->image * uint32_t(player);
	if (img[2] != 0xB3 || r[a->records + a->record * uint32_t(player) + 0x104] != 1) return false;   // (read in, its player in)
	fighter = img[3] & 15;
	if (fighter == 13) return false;   // (Dural: none of hers)
	memcpy(&bits, img + 0x0A, 8);
	uint16_t m;
	memcpy(&m, img + 0x52, 2);
	money = (m & 63) + (m >> 6 & 63);
	return true;
}

int vf4_card_item_bit(const Board &board, int fighter, int item)
{
	const CardsAt *a = cards_at(board);
	if (!a || a->format != 4 || !item_bits_ok(board.ram.data())) return -1;
	return item_bit(board.ram.data(), fighter, item);
}

std::vector<uint8_t> vf4_item_sources(const Board &board, int fighter)
{
	const CardsAt *a = cards_at(board);
	const uint8_t *r = board.ram.data();
	if (!a || a->format != 4 || !item_bits_ok(r) || fighter < 0 || fighter >= VF4_FIGHTERS) return {};
	std::vector<uint8_t> s(256, 0);
	auto word = [&](uint32_t off) { int32_t x; memcpy(&x, r + off, 4); return x; };
	auto at = [&](int32_t ptr, uint32_t &off) { off = uint32_t(ptr) - 0x0C000000u; return (uint32_t(ptr) & 0xFF000000u) == 0x0C000000u && off + 4 <= board.ram.size(); };
	// (a versus's treasure, three tiers of 19 lists (pointers at 0x0C1997C8), each to -1: as vf4_card_awards reads them)
	for (uint32_t t = 0; t < 3; t++)
		if (uint32_t l; at(word(0x1997C8 + 4 * (19 * t + uint32_t(fighter))), l))
			for (int k = 0; k < 64 && l + 4 * uint32_t(k) + 4 <= board.ram.size(); k++)
			{
				const int32_t i = word(l + 4 * uint32_t(k));
				if (i < 0) break;
				if (i > 0 && i < 256 && !s[size_t(i)]) s[size_t(i)] = uint8_t(1 + t);
			}
	for (uint8_t i : vf4_card_awards(board, fighter, false))
		if (!s[i]) s[i] = 4;
	return s;
}

std::vector<uint8_t> vf4_card_awards(const Board &board, int fighter, bool treasure)
{
	std::vector<uint8_t> v;
	const CardsAt *a = cards_at(board);
	const uint8_t *r = board.ram.data();
	if (!a || a->format != 4 || !item_bits_ok(r) || fighter < 0 || fighter >= VF4_FIGHTERS) return v;
	const uint32_t f = uint32_t(fighter);
	auto word = [&](uint32_t off) { int32_t x; memcpy(&x, r + off, 4); return x; };
	auto at = [&](int32_t ptr, uint32_t &off) { off = uint32_t(ptr) - 0x0C000000u; return (uint32_t(ptr) & 0xFF000000u) == 0x0C000000u && off + 4 <= board.ram.size(); };
	auto add = [&](int32_t i) { if (i > 0 && i < 200 && item_bit(r, fighter, i) >= 0 && std::find(v.begin(), v.end(), uint8_t(i)) == v.end()) v.push_back(uint8_t(i)); };
	// challenge mode's coin items, 2 a fighter (0x0C19C328), and after both the fighter's list (its pointer at
	// 0x0C2A0900, the counts at 0x0C19C714)
	for (uint32_t k = 0; k < 2; k++) add(word(0x19C328 + 8 * f + 4 * k));
	uint32_t list;
	if (at(word(0x2A0900), list))
	{
		uint32_t from = 0;
		for (uint32_t g = 0; g < f; g++) from += uint32_t(std::clamp(word(0x19C714 + 4 * g), 0, 64));
		const int n = std::clamp(word(0x19C714 + 4 * f), 0, 64);
		for (int k = 0; k < n && list + 4 * (from + uint32_t(k)) + 4 <= board.ram.size(); k++) add(word(list + 4 * (from + uint32_t(k))));
	}
	// the arcade missions' prizes, 19 a prize type (0x0C199958: types 7-9 an item, -1 none)
	for (uint32_t t = 0; t < 10; t++) add(word(0x199958 + 76 * t + 4 * f));
	// a versus's treasure, three tiers of 19 lists (pointers at 0x0C1997C8), each to -1
	for (uint32_t t = 0; t < 3 && treasure; t++)
		if (uint32_t l; at(word(0x1997C8 + 4 * (19 * t + f)), l))
			for (int k = 0; k < 64 && l + 4 * uint32_t(k) + 4 <= board.ram.size(); k++)
			{
				const int32_t i = word(l + 4 * uint32_t(k));
				if (i < 0) break;
				add(i);
			}
	std::sort(v.begin(), v.end());
	return v;
}

void vf4_missions_patch(Board &board, bool on)
{
	const CardsAt *a = cards_at(board);
	if (!a || a->format != 4) return;
	// Each one instruction, checked with the call before it (its pointer in its literal pool) and put back when off:
	// - the event check (0x0C098360): jsr to the network-ready test (0x0C07E6C0); tst r0,r0; bf on; mov #1,r11
	//   (failed): that mov made a nop. The test itself stays as made, for the card code's other uses.
	// - then its free-play test (0x0C07E740: the free play setting's copy, 0x0C370BC0, at 1); tst r0,r0; bt on;
	//   mov #1,r11: the tst made sett, so it goes on (the arcade gave no card events on free play; Play style PC is
	//   always free play here)
	// - challenge mode's reward at a run's end (0x0C0A2B80): the same free-play test, on free play a flat 50 G and no
	//   coin: tst made sett
	struct Op { uint32_t at; uint16_t was, now; uint32_t lit, call; };
	static const Op OPS[] = {
		{0x983F2, 0xEB01, 0x0009, 0x98454, 0x0C07E6C0},
		{0x983FA, 0x2008, 0x0018, 0x98458, 0x0C07E740},
		{0xA2BF8, 0x2008, 0x0018, 0xA2CB0, 0x0C07E740},
	};
	const uint8_t *r = board.ram.data();
	for (const Op &o : OPS)
	{
		uint16_t w;
		uint32_t call;
		memcpy(&w, r + o.at, 2);
		memcpy(&call, r + o.lit, 4);
		if (call != o.call || (w != o.was && w != o.now)) continue;   // (not the game's code in place: left alone)
		const uint16_t want = on ? o.now : o.was;
		ram_set(board, o.at, &want, 2);
	}
	// and ticket_get (0x0C2A0134, read only by its getter 0x0C07F100, itself only by challenge mode's reward: the coin's
	// chance out of 100 times it): VF.NET's power-on reply set it, the revival server's 100; with no server the game
	// keeps its own 8. Offline 100 (coins nearly every run), the game's 8 put back when off
	uint32_t lit, ticket;
	memcpy(&lit, r + 0x7F110, 4);
	memcpy(&ticket, r + 0x2A0134, 4);
	if (lit == 0x0C2A0134 && (ticket == 8 || ticket == 100))
	{
		const uint32_t want = on ? 100 : 8;
		ram_set(board, 0x2A0134, &want, 4);
	}
}

// (an online match's boot: the card readers in use for both players, before the players' cards are known (theirs from
// frame 0: vf4_cards_patch). The game takes the save's Card switches as it starts, and they're off in every save but a
// first start's (vf4_card_patch): without this the cards were never read online, 12 Dec, testers')
void vf4_cards_boot_patch(Board &board)
{
	const CardsAt *at = cards_at(board);
	if (!at || !vf4_network_patch(board)) return;
	const uint8_t use = 1;
	for (int p = 0; p < 2; p++) ram_set(board, at->card_use + uint32_t(p), &use, 1);
}

// (an online match with no card on either side: the readers out of use again from its first frame, as a save's
// switches had them before the boot's patch above, so the select draws no empty card frames)
void vf4_cards_none_patch(Board &board)
{
	const CardsAt *at = cards_at(board);
	if (!at || !vf4_network_patch(board)) return;
	const uint8_t use = 0;
	for (int p = 0; p < 2; p++) ram_set(board, at->card_use + uint32_t(p), &use, 1);
}

namespace {
// The first VF4's own card panels (GitHub issue 19): its program has the arcade's, PERSONAL DATA in each top corner of
// the select (the name, rank, wins and losses, rate and the card's uses left) and, in a fight, the rank and ring name
// under each health bar and PERSONAL DATA at the bottom as a round starts. All read VF.NET's record of the player
// (custom_at's), shown only with a card in the reader; there's no reader here, so:
// - they read a copy of the record of our own, the game's own left as it was (the looks are in it, and its card code
//   writes it): the places their code takes its address from, each pointed at the copy;
// - in a fight, their test of the reader's state (a word, 1 a card in) and of the record's (+0x1E) are pointed at the
//   copy too; on the select, the call of the card messages' drawing (or, the reader out of use, of what's run instead)
//   goes to a few instructions of ours that draw the panel for a player who has one, else go on to what was called.
// The copy, the flags and the instructions go where the card messages' text is (the card removed, the save failed ...),
// shown only with a reader. The disc's and the cart's code here is the same but for where it is
struct FirstCards
{
	uint32_t code;                       // (the panels' code: 0x0C07B7C0, PERSONAL DATA's drawing, first)
	uint32_t call, messages;             // (the select's call with the reader in use, and what it calls)
	uint32_t idle_call, idle;            // (and with it out of use: the cart's, or a save's switch)
	uint32_t area;                       // (the card messages' text)
	uint32_t record, state;              // (the game's record and reader's state)
	uint32_t labels;                     // (the panel's own words: its "%s", the rest after it, alike in both)
};
const FirstCards *first_cards_at(const Board &board)
{
	static const FirstCards DISC = {0x7B7C0, 0xA032C, 0x0C0A1200, 0xA0310, 0x0C09FF80, 0x124658, 0x0C4BBF6C, 0x0C4BBCC8, 0x0C119818};
	static const FirstCards CART = {0x7AB20, 0x9D508, 0x0C09E360, 0x9D4EC, 0x0C09D1C0, 0x120584, 0x0C4CCA2C, 0x0C4CC788, 0x0C11598C};
	return first_vf4(board) ? board.cart.gdrom ? &DISC : &CART : nullptr;
}
constexpr uint32_t FIRST_RECORD = 0x138, FIRST_STATE = 0x15C;   // (bytes a player: the record, the reader's state)
constexpr uint32_t FIRST_CODE_N = 0x1070;                      // (the panels' code, its literals in it)
// (in the area: player 1's copy of the record at 0 and player 2's at 0x138, 0x54 bytes of each read; the state words
// at 0x54 and 0x1B0; between them the select's flags, the instructions and the words)
constexpr uint32_t FIRST_STATES = 0x54, FIRST_FLAGS = 0x58, FIRST_STUB = 0x60, FIRST_STUB_N = 0x24, FIRST_WORDS = 0xA8, FIRST_AREA_N = 0x1B4;
bool first_cards_patch(Board &board, const Vf4Card (&cards)[2], bool english)
{
	const FirstCards &a = *first_cards_at(board);
	const uint8_t *r = board.ram.data();
	auto word = [r](uint32_t at) { uint32_t v; memcpy(&v, r + at, 4); return v; };
	auto set = [&board](uint32_t at, uint32_t v) { ram_set(board, at, &v, 4); };
	const uint32_t area = 0x0C000000u | a.area, stub = area + FIRST_STUB;
	const bool in = word(a.call) == stub;
	const bool any = cards[0].on || cards[1].on;
	if (!in)
	{
		if (!any) return false;
		// (the game's code in place, whole: the panel's first address, the state's and the select's call)
		if (word(a.code + 0x10C) != a.record + 4 || word(a.code + 0x1020) != a.state || word(a.call) != a.messages || word(a.idle_call) != a.idle) return false;
		const std::vector<uint8_t> clear(FIRST_AREA_N, 0);
		ram_set(board, a.area, clear.data(), FIRST_AREA_N);
		for (uint32_t i = a.code; i < a.code + FIRST_CODE_N; i += 4)
		{
			const uint32_t w = word(i);
			if (w >= a.record && w < a.record + FIRST_RECORD) set(i, area + (w - a.record));
			else if (w == a.state) set(i, area + FIRST_STATES);
		}
		// (the uses left's warning colours, red to 3 and yellow to 9: never, as Final Tuned's; here they're games played)
		for (uint32_t off : {a.code + 0x67C, a.code + 0x682})
		{
			uint16_t w;
			memcpy(&w, r + off, 2);
			if (w == 0xE103 || w == 0xE109) { const uint16_t all = 0xE1FF; ram_set(board, off, &all, 2); }
		}
		// mov.l flags,r1; mov r4,r0; mov.b @(r0,r1),r0; tst r0,r0; bf draw; mov.l messages,r1; jmp @r1; nop;
		// draw: mov.l panel,r1; jmp @r1; nop; nop; and the three addresses
		static const uint16_t OPS[12] = {0xD105, 0x6043, 0x001C, 0x2008, 0x8B02, 0xD104, 0x412B, 0x0009, 0xD103, 0x412B, 0x0009, 0x0009};
		for (uint32_t k = 0; k < 2; k++)
		{
			const uint32_t to = a.area + FIRST_STUB + FIRST_STUB_N * k;
			ram_set(board, to, OPS, sizeof OPS);
			set(to + 0x18, area + FIRST_FLAGS);
			set(to + 0x1C, k ? a.idle : a.messages);
			set(to + 0x20, 0x0C000000u | a.code);
		}
		set(a.call, stub);
		set(a.idle_call, stub + FIRST_STUB_N);
	}
	// the panel's words in English, or the game's own (Display > Card text's, as the others' panels): where each is from
	// the "%s" before them, and the number's place before 回, over it with none
	static const struct { uint32_t from; const char *en, *ja; } WORDS[] = {   // (ja: ours in Japanese too, EUC: the uses left are games played, プレイ回数)
		{0x04, "RECORD", nullptr}, {0x0C, "%dW", nullptr}, {0x14, "%dL", nullptr}, {0x1C, "WIN %3d%%", nullptr}, {0x28, "EXP", nullptr},
		{0x30, "WIN RATE", nullptr}, {0x38, "%d%%", nullptr}, {0x40, "GAMES PLAYED", "\xA5\xD7\xA5\xEC\xA5\xA4\xB2\xF3\xBF\xF4"}, {0x54, " ", nullptr},
	};
	uint32_t put = FIRST_WORDS;
	for (const auto &w : WORDS)
	{
		char t[16] = {};
		snprintf(t, sizeof t, "%s", english || !w.ja ? w.en : w.ja);
		const uint32_t n = uint32_t(strlen(w.en)) + 1, was = a.labels + w.from, ours = area + put;
		ram_set(board, a.area + put, t, n);
		for (uint32_t i = a.code; i < a.code + 0x800; i += 4)
			if (const uint32_t p = word(i); p == was || p == ours) set(i, english || w.ja ? ours : was);
		put += (n + 3) & ~3u;
	}
	if (const uint32_t gap = word(a.code + 0x7B8); gap == 0x41800000 || gap == 0) set(a.code + 0x7B8, english ? 0 : 0x41800000);
	// each player's
	Vf4Fight f;
	const bool known = vf4_fight_read(board, f);
	const uint8_t mode = r[first_vf4_fight(board)], phase = r[first_vf4_fight(board) + 1];
	uint32_t slots = 0, cursors = 0;
	const bool sel = mode == 2 && phase >= 3 && vf4_select_at(board, slots, cursors);
	for (uint32_t p = 0; p < 2; p++)
	{
		const Vf4Card &c = cards[p];
		const bool on = known && f.human[p] && c.on;
		uint8_t rec[0x54] = {};
		if (on)
		{
			const int at = sel && r[cursors + p] < SLOTS_MOST ? r[slots + 12u * r[cursors + p] + 1] & 15 : f.fighter[p];
			const Vf4CardFighter d = at >= 0 && at < VF4_FIGHTERS && at != 13 ? c.fighters[size_t(at)] : Vf4CardFighter{};   // (Dural: no progress of hers)
			auto half = [&rec](uint32_t to, int v) { const uint16_t h = uint16_t(std::clamp(v, 0, 0xFFFF)); memcpy(rec + to, &h, 2); };
			// (its ranks: 10th kyu to 10th dan, then 小覇王 and 覇王, ours' last two: the titles between are Final Tuned's,
			// 10th dan here)
			const int level = d.level >= 29 ? d.level - 9 : std::clamp(d.level, 0, 19);
			rec[4] = uint8_t(std::min(level, 21));
			half(6, d.promote && level < 10 ? 94 : 0);
			half(8, d.wins), half(10, d.losses);
			half(0x1A, std::min(card_plays(c), 32767));
			half(0x1E, 1);
			rec[0x33] = 0xFF;   // (no emblem)
			const std::string e = c.name_typed ? card_name_euc(c.name) : std::string();
			if (c.name_typed) memcpy(rec + 0x34, e.data(), std::min(e.size(), size_t(VF4_CARD_NAME_BYTES)));
			else card_text(rec + 0x34, c.name, 20);
		}
		ram_set(board, a.area + FIRST_RECORD * p, rec, sizeof rec);
		set(a.area + FIRST_STATES + FIRST_STATE * p, on && mode == 3 ? 1 : 0);
		const uint8_t flag = on && sel;
		ram_set(board, a.area + FIRST_FLAGS + p, &flag, 1);
	}
	return true;
}
} // namespace

// (the first VF4's online too since NET_VERSION 33, rc7: the copy is in main RAM, which the two sides compare, so a
// match with rc6, which has none, would go out of step)
bool vf4_cards_supported(const Board &board) { return cards_at(board) != nullptr || first_vf4(board); }

bool vf4_cards_patch(Board &board, Vf4Card (&cards)[2], bool english, bool long_comments)
{
	if (first_vf4(board)) return first_cards_patch(board, cards, english);
	const CardsAt *at = cards_at(board);
	if (!at || !vf4_network_patch(board)) return false;   // (the game not in place yet; the hosts make the same patch each field)
	const CardsAt &a = *at;
	const uint8_t *r = board.ram.data();
	uint32_t mode = 0;
	memcpy(&mode, r + vf4_fight_phase_at(board) - 12, 4);   // (2 the select)
	bool any = false;
	for (const Vf4Card &c : cards) any = any || c.on;
	if (a.region_at)   // (Evolution's card code tests the region: answered Japan while there are cards, as made else)
	{
		constexpr uint32_t GETTER = 0x0C021180, RET0 = 0x0C019D38;
		uint32_t v, ret0;
		memcpy(&v, r + a.region_at, 4);
		memcpy(&ret0, r + (RET0 & 0xFFFFFF), 4);
		if (ret0 != 0xE000000B || (v != GETTER && v != RET0)) return false;   // (rts; mov #0,r0 and the test: in place)
		ram_set(board, a.region_at, any ? &RET0 : &GETTER, 4);
	}
	// Final Tuned's card panel: its plays left (カード残 ... 回) shows the games played here (card_make), so never the
	// arcade's warning colours (red up to 3, yellow up to 9: the routine's mov #3,r1 and mov #9,r1 at 0x0C03BACE and
	// 0x0C03BAD6 made mov #-1,r1, white for every count)
	if (a.format == 4)
		for (uint32_t off : {0x3BACEu, 0x3BAD6u})
		{
			uint16_t w, next;
			memcpy(&w, r + off, 2);
			memcpy(&next, r + off + 2, 2);
			if ((w == 0xE103 || w == 0xE109) && next == 0x3917) { const uint16_t all = 0xE1FF; ram_set(board, off, &all, 2); }
		}
	// Evolution's the same (14 Dec, found on a new folder's select: a new player's count is 1, and up to 9 the game put
	// its warning over the fighter, 注意 このカードの使用回数は残りわずかです, for their first nine games): the colours' mov #3,r1
	// and mov #9,r1 at 0x0C03A9CA and 0x0C03A9D2 (each before a cmp/gt r1,r8), and the warning's own mov #9,r1 at
	// 0x0C0481EE (before cmp/gt r1,r2, the count read from the card's image +0x12), made mov #-1,r1: never few
	// (held for the version after rc5: it changes Evolution's memory with a card in, so the online version with it, and
	// rc5 is a fix for rc4's freeze that plays with rc4. EVO_NEVER_FEW true and NET_VERSION 32 together)
	constexpr bool EVO_NEVER_FEW = true;   // (on with NET_VERSION 32, rc6)
	if (EVO_NEVER_FEW && a.format == 2)
		for (const auto &[off, was, next_is] : {std::tuple<uint32_t, uint16_t, uint16_t>{0x3A9CAu, 0xE103, 0x3817}, {0x3A9D2u, 0xE109, 0x3817}, {0x481EEu, 0xE109, 0x3217}})
		{
			uint16_t w, next;
			memcpy(&w, r + off, 2);
			memcpy(&next, r + off + 2, 2);
			if (w == was && next == next_is) { const uint16_t all = 0xE1FF; ram_set(board, off, &all, 2); }
		}
	// The panel's plays (カード残): the games played, all of them, not the card's 9 bits (510 at most). The panel reads
	// the card's copy, a 16-bit word (card_images +0x12), capped at 999 by its routine (the mov.w's word at
	// 0x0C03BB52): that word made 32767 (the most a 16-bit word holds) and the copy written with the profile's games each field the card's read in
	if (a.format == 4)
	{
		uint16_t cap;
		memcpy(&cap, r + 0x3BB52, 2);
		if (cap == 999 || cap == 9999) { const uint16_t more = 32767; ram_set(board, 0x3BB52, &more, 2); }
		// (its label, カード残 / PLAYS, at x 148 (the float at 0x0C28F980), the digits ending at 215: moved 12 left, room
		// for five digits)
		float lx;
		memcpy(&lx, r + 0x28F980, 4);
		if (lx == 148.0f) { const float moved = 136.0f; ram_set(board, 0x28F980, &moved, 4); }
		for (int p = 0; p < 2; p++)
		{
			if (!cards[p].on) continue;
			const uint32_t at = a.images + a.image * uint32_t(p) + 0x12;
			uint16_t now;
			memcpy(&now, r + at, 2);
			if (now == 0) continue;   // (no card read in yet)
			const uint16_t want = uint16_t(std::clamp(card_plays(cards[p]), 1, 32767));
			if (now != want) ram_set(board, at, &want, 2);
		}
	}
	// (and its card renewal, "Hold P+K+G 1s to renew card" in the bottom bar at the select: nothing to renew. The
	// routine (0x0C084AA0: the hint, and the hold that renews) called a player at a time from the select's loop:
	// that call (mov r8,r4; mov.l ...,r1; jsr @r1 at 0x0C082EC4) made a nop)
	// (and the select's cursor sound for a card's player: the select (0x0C04A930) takes a card's player's cursor from
	// the card's fighter (0x0C04CFA0) and, when it's moved, returns at once (0x0C04AA28: bra 0x0C04ADF8), past the
	// cursor sound (0x0C077FA0, the player's sound from 0x0C168310) and the rest that a move without a card runs. That
	// bra made bra 0x0C04AC48, into the same code a move without a card takes, which a card's player runs anyway
	// on every field its cursor stays put)
	// (and its ring, 20 Dec, a tester's clip beside the arcade's: with a card in, the ring dropped onto the next fighter
	// ten fields late where the game's own glides there. The select moved nothing for a card's player (its cursor is
	// the card's fighter's place), so follow moved the card's fighter by the stick and the game then found its cursor
	// somewhere else: the place's two counters (0x0C41FC30) set to 14 where its own move sets 1, and the move's
	// direction (0x0C299274's low four bits) none. Now the end of the select's card part (0x0C04A9F8 to 0x0C04AA2A)
	// is written again: after the place's counters as made (the card's fighter's place marked as the select puts the
	// cursor there), a player whose byte at 0x0C04AA38 + player is set (follow, below) goes on from there into
	// the game's own cursor code (0x0C04AA40, r8 the player's inputs again: 0x0C049580), which moves the cursor,
	// glides the ring and sounds as for a player without a card, and the card's fighter is made the cursor's the
	// field after; a player whose byte is clear (Card style on one fighter) as before, and on to 0x0C04AC38 (what
	// the bra above was for: it tests the move itself). The two literals and the bytes in the gap before 0x0C04AA40.
	// VF4_NO_SELECT_GLIDE=1: as before. In the game's memory on both sides: with vf4-online-36)
	if (a.format == 4)
	{
		static const bool no_glide = getenv("VF4_NO_SELECT_GLIDE") != nullptr;
		uint16_t w[2], s[2], gap[8];
		uint32_t inputs, places;
		memcpy(w, r + 0x4AA28, 4);
		memcpy(s, r + 0x4A9F8, 4);
		memcpy(gap, r + 0x4AA30, sizeof gap);
		memcpy(&inputs, r + 0x4AB6C, 4);
		memcpy(&places, r + 0x4ABB4, 4);
		bool gap_free = true;
		for (uint16_t g : gap) gap_free = gap_free && g == 0x0009;
		const bool as_made = s[0] == 0xD163 && s[1] == 0x6013 && (w[0] == 0xA1E6 || w[0] == 0xA10E) && w[1] == 0x0009;
		if (as_made && !no_glide && gap_free && inputs == 0x0C049580 && places == 0x0C41FC30)
		{
			const uint32_t bytes_at = 0x0C000000u + FT_SELECT_FREE;
			const uint8_t none[2] = {0, 0};
			ram_set(board, FT_SELECT_FREE, none, 2);
			ram_set(board, 0x4AA34, &bytes_at, 4);
			ram_set(board, 0x4A9F8, FT_SELECT_TAIL, sizeof FT_SELECT_TAIL);
		}
		else if (w[0] == 0xA1E6 && w[1] == 0x0009 && s[0] == 0xD163) { const uint16_t to_sound = 0xA10E; ram_set(board, 0x4AA28, &to_sound, 2); }
	}
	// (Evolution's ring, the same: its cursor routine, 0x0C0488E0, for a card's player whose card is read (flags & 0x11,
	// 0x0C04894A) makes the select's fighter the card's (0x0C24CC84), the cursor that fighter's place (0x0C04D840) and,
	// when the place's two counters (0x0C3C6470) are both 0, those 14 (its own move sets 1: the ring's first nine fields,
	// squeezed over the place it leaves, never shown), then tests the move itself, without the cursor's sound (issue
	// 12: follow queued one). The card part is written again with r8 left the player's inputs (r3 for the select's
	// fighter's place, a word saved) and, after the counters (as made: the card's fighter's place is lit when the select
	// puts the cursor there), a player whose byte at 0x0C048A34 + player is set (follow, below) goes on into the
	// game's own cursor code at 0x0C0489C0, as a player without a card (r10 0 still); clear, as made, the move's test
	// moved up into the gap. VF4_NO_SELECT_GLIDE=1: as before. With vf4-online-36)
	if (a.format == 2)
	{
		static const bool no_glide = getenv("VF4_NO_SELECT_GLIDE") != nullptr;
		uint16_t gap2[7];
		uint32_t lit[4], cursors[2];
		memcpy(gap2, r + 0x48A32, sizeof gap2);
		memcpy(lit, r + 0x48B14, sizeof lit);
		memcpy(cursors, r + 0x48B04, sizeof cursors);
		bool gap_free = true;
		for (uint16_t g : gap2) gap_free = gap_free && g == 0x0009;
		if (!no_glide && gap_free && memcmp(r + EVO_SELECT_CARD_AT, EVO_SELECT_MADE, sizeof EVO_SELECT_MADE) == 0 && cursors[0] == 0x0C314794 && cursors[1] == 0x0C3C6460
			&& lit[0] == 0x0C07E640 && lit[1] == 0x0C24CC84 && lit[2] == 0x0C04D840 && lit[3] == 0x0C3C6470)
		{
			const uint8_t none[2] = {0, 0};
			ram_set(board, EVO_SELECT_FREE, none, 2);
			ram_set(board, EVO_SELECT_TAIL_AT, EVO_SELECT_TAIL, sizeof EVO_SELECT_TAIL);
			ram_set(board, EVO_SELECT_CARD_AT, EVO_SELECT_CARD, sizeof EVO_SELECT_CARD);
		}
	}
	if (a.format == 2 && !([]() -> const char * { static const char *const v = getenv("VF4_RENEW_SHOWN"); return v; }()))
	{
		// (Evolution's the same, till rc6: the hint's call from the select's loop made a nop, and the hold's branch
		// (0x0C048242: bt 0x0C048280) always taken: the window asked to throw the card away for a new one)
		uint16_t h[3], c[3];
		uint32_t to;
		memcpy(h, r + 0x4823E, sizeof h);
		if (h[0] == 0x5192 && h[1] == 0x2118 && h[2] == 0x891D) { const uint16_t never = 0xA01D; ram_set(board, 0x48242, &never, 2); }
		memcpy(c, r + 0x78200, sizeof c);
		memcpy(&to, r + 0x78264, 4);
		if (c[0] == 0xD118 && c[1] == 0x6493 && c[2] == 0x410B && to == 0x0C079CA0) { const uint16_t nop = 0x0009; ram_set(board, 0x78204, &nop, 2); }
	}
	if (a.format == 4 && !([]() -> const char * { static const char *const v = getenv("VF4_RENEW_SHOWN"); return v; }()))
	{
		static const uint16_t was[] = {0x6483, 0xD118, 0x410B};
		uint16_t now[3];
		uint32_t to;
		memcpy(now, r + 0x82EC0, sizeof now);
		memcpy(&to, r + 0x82F24, 4);
		if (memcmp(now, was, sizeof was) == 0 && to == 0x0C084AA0) { const uint16_t nop = 0x0009; ram_set(board, 0x82EC4, &nop, 2); }
		// (and the select's own count of P+K+G held (0x0C049EE0: 60 fields of all three), which put the player in the
		// renewal mode whatever the hint said: no new card ever comes, the timer stopped and no button left it, the
		// program had to be closed (found 15 Dec, every version till rc5). Its branch past, taken when not held
		// (0x0C04A122: bt 0x0C04A160), made one always taken; the next instruction, run with it, is harmless)
		uint16_t held[3];
		memcpy(held, r + 0x4A11E, sizeof held);
		if (held[0] == 0x5192 && held[1] == 0x2118 && held[2] == 0x891D) { const uint16_t never = 0xA01D; ram_set(board, 0x4A122, &never, 2); }
		// (and the renewal mode a card with 9 plays or fewer left is put in at the select, 「カード更新モード」 under its
		// records: plays is the games played here, so every card under 10 games had it. The select (0x0C04A0C0) reads
		// the card's plays (mov.w @r1,r2; mov #9,r1; cmp/gt r1,r2; bt to the normal call, 0x0C04A100); the 9 made -1, so
		// every card takes the normal call)
		uint16_t chk[4];
		memcpy(chk, r + 0x4A0C4, sizeof chk);
		if (chk[0] == 0x6211 && chk[1] == 0xE109 && chk[2] == 0x3217 && chk[3] == 0x8919) { const uint16_t any = 0xE1FF; ram_set(board, 0x4A0C6, &any, 2); }
	}


	for (int p = 0; p < 2; p++)
	{
		Vf4Card &c = cards[p];
		const uint8_t use = c.on ? 1 : 0;
		ram_set(board, a.card_use + p, &use, 1);
		Maple::Card &k = board.maple.card[p];
		if (!c.on)
		{
			if (k.inserted && !k.locked) k.inserted = false;
			continue;
		}
		// Made again (as the profile has it now) only while the card is as last made: once the game's written to it (at
		// the pick, before it locks it) it's the game's till it comes out, or the match's end can't read back what it
		// wrote ("access failed") and saves nothing
		if (c.out > 0)   // (out a moment: another profile's card next)
		{
			if (--c.out == 0) memset(c.made, 0, sizeof c.made);
			continue;
		}
		if (!k.locked && k.inserted && !c.made_name.empty() && c.made_name != c.name && memcmp(k.data, c.made, sizeof c.made) == 0)
		{
			k.inserted = false;
			c.out = 20;
			c.made_name = c.name;
			continue;
		}
		if (!k.locked && (!k.inserted || memcmp(k.data, c.made, sizeof c.made) == 0))
		{
			c.made_name = c.name;
			card_make(c, k.data, r, a);
			memcpy(c.made, k.data, sizeof c.made);
			k.inserted = true;
			c.money_seen = 0, c.made_profile = c.profile, c.made_epoch = c.epoch;   // (the card as made: no money on it)
			c.seen_valid = c.coins_own = 0;
			if (c.items && a.format == 4 && item_bits_ok(r))   // (and the items and coins card_make wrote, its fighter's)
			{
				const int f = std::clamp(c.fighter, 0, VF4_FIGHTERS - 1);
				c.seen_bits[size_t(f)] = owned_bits(r, f, c.owned[size_t(f)]);
				c.seen_coins[size_t(f)] = uint8_t(c.coins[size_t(f)] & 3);
				c.seen_valid = c.coins_own = 1u << f;
			}
		}
		// Offline, what the game gave the card's player (an arcade mission's prize, challenge coins, a versus's treasure)
		// read back from the record as it happens: while the card's the game's (written since it was made: the pick on),
		// read in (formatted) and its player in (the player record's +0x104). Items: the record's bits beyond those it last showed (seen_bits: as made, as follow wrote them,
		// as last read); coins: bits 3-4 of +0x1A, changed since; fight money: +0x52's two 6-bit counts (50 G each) up
		// since last seen. They go to the profile the card was made from, whichever the player has picked since (the host
		// drops them if that profile's been reset since: made_epoch)
		if (c.items && a.format == 4 && item_bits_ok(r))
		{
			const uint8_t *img = r + a.images + a.image * p;
			const int f = img[3] & 15;
			if (k.inserted && memcmp(k.data, c.made, sizeof c.made) != 0 && img[2] == 0xB3 && r[a.records + a.record * p + 0x104] == 1 &&
			    f != 13 && c.made_profile >= 0)
			{
				if (!c.award_new) c.award_items.clear(), c.award_coins = -1, c.award_money = 0;
				bool got = false;
				uint64_t have;
				memcpy(&have, img + 0x0A, 8);
				const uint8_t coins = (img[0x1A] >> 3) & 3;
				if (!(c.seen_valid >> f & 1))   // (a fighter the card hasn't shown yet: what it holds now is the start)
					c.seen_bits[size_t(f)] = have, c.seen_coins[size_t(f)] = coins, c.seen_valid |= 1u << f, c.coins_own &= ~(1u << f);
				if (const uint64_t fresh = have & ~c.seen_bits[size_t(f)])
					for (int i = 1; i < 200; i++)
						if (const int b = item_bit(r, f, i); b >= 0 && (fresh >> b & 1))
						{
							if (c.profile == c.made_profile) c.owned[size_t(f)].set(size_t(i));
							c.award_items.push_back(uint8_t(i));
							got = true;
						}
				c.seen_bits[size_t(f)] = have;
				if (coins != c.seen_coins[size_t(f)])
				{
					c.seen_coins[size_t(f)] = coins;
					if (c.coins_own >> f & 1)   // (the count the card started from its own profile's: kept)
					{
						if (c.profile == c.made_profile) c.coins[size_t(f)] = coins;
						c.award_coins = coins;
						got = true;
					}
				}
				uint16_t m;
				memcpy(&m, img + 0x52, 2);
				const int money = (m & 63) + (m >> 6 & 63);
				if (money > c.money_seen) { c.award_money += 50 * (money - c.money_seen); got = true; }
				c.money_seen = money;
				if (got) c.award_new = true, c.award_fighter = f;
			}
		}
		if (a.titles)
		{
			// Each player's title record: cleared by the game at a fight's loading and marked a card's (bit 1); then
			// given the player's, as VF.NET's reply would (received: bits 0 and 2; the ninth: 4). Watched while it's
			// in a fight; once the game's cleared it again, after a versus between two cards (the only fights it counts),
			// what it judged (its points this game, any level up) is added and handed back.
			const uint32_t at = a.titles + 0xACu * p;
			const uint8_t *tr = r + at;
			uint32_t tf;
			memcpy(&tf, tr + 0x64, 4);
			auto hand_back = [&] {   // (the last fight's, if it was a versus: its points added, its levels as judged)
				if (!c.title_seen) return;
				c.title_seen = false;
				if (!c.title_versus) return;
				if (c.title_profile != c.profile || c.title_epoch != c.epoch) return;   // (Progress > Reset progress in the fight: none of the levels before it back)  // (the player took another profile since: its titles aren't this fight's to add to)
				const uint8_t *o = c.title_rec;
				Vf4CardTitles t = c.titles[size_t(c.title_fighter)];
				t.games = uint8_t(std::min(255, t.games + 1));
				memcpy(t.level, o + 3, 8);
				// (a title shown before it was earned (below): its LV.1 the game was given, not kept, unless it went up)
				if (c.title_faked >= 0 && c.title_faked < 8 && c.titles[size_t(c.title_fighter)].level[c.title_faked] == 0 && t.level[c.title_faked] == 1)
					t.level[c.title_faked] = 0;
				uint32_t of;
				memcpy(&of, o + 0x64, 4);
				t.god = t.god || (of & 0x10);
				for (int i = 0; i < 8; i++)
					for (int j = 0; j < 3; j++) t.pt[i][j] = uint16_t(std::min(0xFFFF, t.pt[i][j] + o[0x1B + 3 * i + j]));
				c.titles[size_t(c.title_fighter)] = t;   // (and kept on for the next fight, till the host's share comes)
				c.titles_new = true, c.titles_fighter = c.title_fighter, c.titles_out = t;
			};
			if ((tf & 6) == 2)
			{
				hand_back();   // (a player who plays on: the fight before's first)
				const int f = std::clamp(int(r[a.images + a.image * p + 3] & 15), 0, VF4_FIGHTERS - 1);
				const Vf4CardTitles &t = c.titles[size_t(f)];
				uint8_t rec[0xAC];
				memcpy(rec, tr, sizeof rec);
				rec[0] = t.games, rec[1] = 1, rec[2] = 0xFF;
				memcpy(rec + 3, t.level, 8);
				for (int i = 0; i < 7; i++) rec[0x0B + i] = t.level[i] & 3;   // (its marks, as the card's)
				memcpy(rec + 0x34, t.pt, sizeof t.pt);
				int best = 0;   // (the highest level's, as the game picks it: its display type 1)
				for (int i = 0; i < 8; i++) if (t.level[i] > best) best = t.level[i], rec[2] = uint8_t(i);
				if (t.god) rec[2] = 8;
				c.title_faked = -1;
				if (c.title_show == -2) rec[1] = 0, rec[2] = 0xFF;   // (none: type 0)
				else if (c.title_show >= 0 && c.title_show < 7)
				{
					// (the one chosen: type 2. Not earned yet, shown at LV.1 all the same, 2 Dec (oneframekill: pick a
					// style and see it); that LV.1 isn't kept when the fight's titles come back)
					if (!t.level[c.title_show]) { rec[3 + c.title_show] = 1, rec[0x0B + c.title_show] = 1; c.title_faked = c.title_show; }
					rec[1] = 2, rec[2] = uint8_t(c.title_show);
				}
				tf |= 1 | 4 | (t.god ? 0x10 : 0);
				memcpy(rec + 0x64, &tf, 4);
				ram_set(board, at, rec, sizeof rec);
				c.title_seen = true, c.title_fighter = f, c.title_versus = false, c.title_profile = c.profile, c.title_epoch = c.epoch;
			}
			else if (tf & 4)
			{
				memcpy(c.title_rec, tr, sizeof c.title_rec);
				c.title_versus = c.title_versus || r[a.titles - 0x14];   // (nickname_active, 0x0C4313B0: two cards' players)
			}
			else if (!(tf & 2))
				hand_back();   // (the fight's over and cleared)
		}
		if (a.teams)
		{
			uint8_t team[21];
			memset(team, 0, sizeof team);
			{ const std::string e = card_euc(c.team, sizeof team - 1, false); memcpy(team, e.data(), e.size()); }
			ram_set(board, a.teams + 21u * p, team, sizeof team);
		}
		// The card's fighter in the game's copies of it: their rank, record and what's left to the next rank
		auto show_fighter = [&](int pl, int f) {
			const uint8_t *img = r + a.images + a.image * pl;
			const Vf4CardFighter &d = cards[pl].fighters[size_t(f)];
			uint8_t h[8];   // (the header's fighter, level, wins and losses: +3 to +9)
			memcpy(h, img + 2, 8);
			h[1] = uint8_t(f), h[2] = uint8_t(std::clamp(d.level, 0, 30));
			const uint16_t w = uint16_t(std::clamp(d.wins, 0, 0xFFFF)), l = uint16_t(std::clamp(d.losses, 0, 0xFFFF));
			memcpy(h + 4, &w, 2), memcpy(h + 6, &l, 2);
			ram_set(board, a.images + a.image * pl + 2, h, 8);
			uint8_t g[8];
			memcpy(g, r + a.records + a.record * pl + 2, 8);
			g[1] = h[1], g[2] = h[2];
			memcpy(g + 4, h + 4, 4);
			ram_set(board, a.records + a.record * pl + 2, g, 8);
			uint8_t e[2];   // (and its experience and points: the body's +4 and +5, after the header's 28 bytes)
			card_progress(d, h[2], r, a.thresholds, e[0], e[1]);
			ram_set(board, a.images + a.image * pl + 32, e, 2);
			ram_set(board, a.records + a.record * pl + 32, e, 2);
		};
		// Online, as a fight loads (before its first Ready): the rank and record as the session's matches have left them.
		// The game moves its own card up a rank only on a win the card said would, and that was said once, as the match
		// connected: a winner who stays picks no fighter again, and had their first rank to the end (a tester's 17 wins, 17 Dec)
		if (Vf4Fight fi; a.images && mode == 3 && vf4_fight_read(board, fi) && fi.phase < 9 && fi.human[p])
		{
			const uint8_t *img = r + a.images + a.image * p;
			const int f = fi.fighter[p];
			if (f >= 0 && f < VF4_FIGHTERS && f != 13 && img[2] != 0 && (img[3] & 15) == f && c.fighters[size_t(f)].points >= 0) show_fighter(p, f);
		}
		// follow: on the select, before the pick, the card's fighter (which the cursor's held to) moved by the stick
		// as the cursor would be, over the grid (Final Tuned's 5 columns and 3 rows, Evolution's 8 and 2), round at the edges
		const uint32_t dirs = board.maple.buttons[p] & (NAOMI_UP | NAOMI_DOWN | NAOMI_LEFT | NAOMI_RIGHT);
		const uint32_t was = c.held;
		c.held = dirs;
		uint32_t slots, cursors;
		// (the select's card part written again above, Final Tuned's and Evolution's: the game's own cursor code moves
		// a following player's cursor, and the card's fighter is the cursor's, a field behind)
		const bool glide = a.format == 4 ? memcmp(r + 0x4A9F8, FT_SELECT_TAIL, sizeof FT_SELECT_TAIL) == 0
			: a.format == 2 && memcmp(r + EVO_SELECT_TAIL_AT, EVO_SELECT_TAIL, sizeof EVO_SELECT_TAIL) == 0 && memcmp(r + EVO_SELECT_CARD_AT, EVO_SELECT_CARD, sizeof EVO_SELECT_CARD) == 0;
		const uint32_t free_at = a.format == 4 ? FT_SELECT_FREE : EVO_SELECT_FREE, before_at = a.format == 4 ? 0x41FC20u : 0x3C6460u;
		const bool following = c.follow && a.images && mode == 2 && !(r[a.entry + p] & 1) && vf4_select_at(board, slots, cursors);
		if (glide) { const uint8_t free = following && r[a.images + a.image * p + 2] != 0; ram_set(board, free_at + uint32_t(p), &free, 1); }
		if (!following) { c.repeat = 0; continue; }
		const uint8_t *img = r + a.images + a.image * p;
		const int cells = a.columns * a.rows;
		if (img[2] == 0 || r[cursors + p] >= cells) continue;   // (no card read: its flags 0)
		int slot = r[cursors + p];
		uint32_t step = dirs & ~was;   // (pressed now; held, again after 16 fields, then each 6)
		if (dirs && dirs == was && ++c.repeat >= 16) { step = dirs; c.repeat = 10; }
		if (!dirs || dirs != was) c.repeat = 0;
		if (glide)
		{
			// (the game moved the cursor last field: from the card's fighter's place (its cursor's place as the
			// select began the field, 0x0C41FC20, Evolution's 0x0C3C6460) to this one. A select just begun has both as some other select
			// left them, alike: the card's own fighter stands, and the game puts the cursor there)
			const uint8_t before = r[before_at + p];
			step = int(before) != slot && before < cells && (r[slots + 12u * before + 1] & 15) == (img[3] & 15) && (r[slots + 12u * slot] & 1) ? 1u : 0u;
		}
		for (int tries = 0; step && !glide && tries < cells; tries++)
		{
			int col = slot % a.columns, row = slot / a.columns;
			if (step & NAOMI_RIGHT) col = (col + 1) % a.columns;
			else if (step & NAOMI_LEFT) col = (col + a.columns - 1) % a.columns;
			else if (step & NAOMI_DOWN) row = (row + 1) % a.rows;
			else row = (row + a.rows - 1) % a.rows;
			slot = row * a.columns + col;
			if (r[slots + 12u * slot] & 1) break;   // (pickable)
		}
		const int f = step ? r[slots + 12u * slot + 1] & 15 : img[3] & 15;   // (still: the card's own, as read)
		if (f == 13) continue;   // (Dural: none of hers)
		// (Evolution: the cursor's sound for the move, which the game with its cursor held never sends; Final Tuned
		// sends its own. VF4_NO_EVO_CURSOR_SOUND=1 without)
		static const bool no_evo_sound = getenv("VF4_NO_EVO_CURSOR_SOUND") != nullptr;
		if (step && a.format == 2 && slot != int(r[cursors + p]) && !no_evo_sound) evo_sound_cmd(board, 0x000400A9u);
		show_fighter(p, f);
		// (offline: the items and coins the profile has for that fighter, as card_make's, and seen so. Only the card's own
		// profile's, not reset since: another picked at a continue's select (the card the game's) puts none of theirs on
		// this card, which shows none for the fighter then, and its coins aren't read back)
		if (c.items && a.format == 4 && item_bits_ok(r))
		{
			const bool own = c.profile == c.made_profile && c.made_epoch == c.epoch;
			const uint64_t bits = owned_bits(r, f, own ? c.owned[size_t(f)] : std::bitset<256>{});   // (another profile's: only the win poses every card has)
			const uint8_t coins = own ? uint8_t(c.coins[size_t(f)] & 3) : 0;
			for (const uint32_t rec : {a.images + a.image * p, a.records + a.record * p})
			{
				ram_set(board, rec + 0x0A, &bits, 8);
				const uint8_t w = uint8_t((r[rec + 0x1A] & ~0x18) | coins << 3);
				ram_set(board, rec + 0x1A, &w, 1);
			}
			c.seen_bits[size_t(f)] = bits, c.seen_coins[size_t(f)] = coins, c.seen_valid |= 1u << f;
			if (own) c.coins_own |= 1u << f;
			else c.coins_own &= ~(1u << f);
		}
	}
	// The comment: the player's own line in the bottom bar as the fight's intro starts (where VF.NET's PR was
	// said), in the game's half-width letters. Two of its messages never said offline hold them (31, Evolution's copy
	// mode hint, and 32, the card service closed: it never closes here), each written over its own string (35 bytes);
	// the intro's 「ゲーム中の抜き差しは禁止です。」 (25), or a ranking match's 「勝てば昇格」 (26), in a player's slot of the bar is swapped for theirs
	// (Evolution's the same: its table, bar and the same two messages, never said offline there either)
	{
		const bool ft = a.format == 4;
		const uint32_t MSG_TABLE = ft ? 0x187B74 : 0x16E4DC, BAR_SLOTS = ft ? 0x43137C : 0x40D810;
		const uint32_t PLACE[2] = {ft ? 0x236ED8u : 0x16E494u, ft ? 0x236EFCu : 0x16E4B8u};
		constexpr int ID[2] = {31, 32}, MAX = 24;
		for (int p = 0; p < 2; p++)
		{
			const Vf4Card &c = cards[p];
			if (!c.on || c.comment.empty() || !board.maple.card[p].inserted) continue;
			uint32_t ptr;
			memcpy(&ptr, r + MSG_TABLE + 20u * uint32_t(ID[p]) + 8, 4);
			if (ptr != (0x0C000000u | PLACE[p])) continue;   // (not the table looked for)
			uint8_t s[MAX + 1] = {};
			{   // (the game's letters, kana and kanji with them; the borrowed ASCII ones kept out, as before)
				std::string own = c.comment;
				for (char &ch : own) if (strchr(BORROWED, ch) && ch) ch = ' ';
				const std::string e = card_euc(own, size_t(MAX), false);
				memcpy(s, e.data(), e.size());
			}
			ram_set(board, PLACE[p], s, sizeof s);
			// (only in the fight's intro: the round's frames gone still 0 (Final Tuned 0x29256C, Evolution's disc
			// 0x24CAEC; counted from the fight's start). A ranking match's bar says 26 again through the fight, the
			// comment swapped in each time otherwise: stuck on screen. Evolution's cart, its counter not found: 25 only)
			// Final Tuned: as VF.NET had it, each player's comment through their own entrance only (the match's start, the
			// fight phase's 7 (0x0C243148), the fighter's record +6 at 1 while its entrance plays: player 1's, then
			// player 2's), then gone: never in the stage's fly-by, a later round or the fight
			if (ft)
			{
				uint32_t phase;
				memcpy(&phase, r + 0x243148, 4);
				const uint32_t slot = BAR_SLOTS + 8u * uint32_t(p);
				const bool entrance = r[0x37BA30 + 0x86Cu * uint32_t(p) + 6] == 1 && r[0x37BA30 + 0x86Cu * uint32_t(1 - p) + 6] != 1;   // (both at 1: the Ready poses, no one's entrance)
				// (rc10 alone had both up from the first entrance till the round starts, oneframekill's wish ("goes by so
				// quickly"); theirs too that it goes back, 22 Dec: "it looked better and original", the two at once "looks
				// off". Kept for a match with an rc10, which has it so in the game's memory. VF4_COMMENT_LONG=1: always)
				static const bool always_long = getenv("VF4_COMMENT_LONG") != nullptr;
				const bool either = (r[0x37BA30 + 6] == 1) != (r[0x37BA30 + 0x86Cu + 6] == 1);
				if (phase == 7 && (long_comments || always_long ? either || r[slot] == uint8_t(ID[p]) : entrance))
				{
					const uint8_t id = uint8_t(ID[p]);
					const uint16_t hold = 2;   // (held each field while it plays; out as soon as it ends)
					ram_set(board, slot, &id, 1);
					ram_set(board, slot + 2, &hold, 2);
				}
				else if (r[slot] == uint8_t(ID[p]))
				{
					uint16_t left;
					memcpy(&left, r + slot + 2, 2);
					if (left > 1) { const uint16_t gone = 1; ram_set(board, slot + 2, &gone, 2); }   // (the entrance over: out at once)
				}
				continue;
			}
			const uint32_t GONE = board.cart.gdrom ? 0x24CAEC : 0;
			uint32_t gone = 0;
			if (GONE) memcpy(&gone, r + GONE, 4);
			if (const uint8_t was = r[BAR_SLOTS + 8u * uint32_t(p)]; gone == 0 && (was == 25 || (was == 26 && GONE)))   // (26, 勝てば昇格: a ranking match's, a room's; the banner says it too)
			{
				// (its countdown, the slot's +2: 60 fields for the game's own line, a second; the comment 3 s, long
				// enough to read: the fight's intro is longer)
				const uint8_t id = uint8_t(ID[p]);
				ram_set(board, BAR_SLOTS + 8u * uint32_t(p), &id, 1);
				uint16_t left;
				memcpy(&left, r + BAR_SLOTS + 8u * uint32_t(p) + 2, 2);
				// (a ranking match's 26 is held for good, 0xFFFF: the comment would stay up all match; 3 s it is)
				if (left <= 60 || left > 180) { const uint16_t want = uint16_t(left <= 60 ? left + 120 : 180); ram_set(board, BAR_SLOTS + 8u * uint32_t(p) + 2, &want, 2); }
			}
		}
	}
	// Evolution's pre-fight 勝てば昇格: its ranking match flags (a byte a player: bit 0 "a win promotes"), which VF.NET's
	// reply set (Final Tuned works it out from the card; offline nothing else sets it). Worked out here every field as
	// Final Tuned would, set or cleared: two cards in and read, the same dan level, and the card's fighter a win from
	// going up (as the select's cursor moves, so the fighter picked is the one it's for)
	if (a.format == 2)
	{
		constexpr uint32_t EVO_RANK_FLAGS = 0x2681DC;
		const uint8_t *img0 = r + a.images, *img1 = r + a.images + a.image;
		const bool two = cards[0].on && cards[1].on && board.maple.card[0].inserted && board.maple.card[1].inserted && img0[2] && img1[2];
		const bool same_dan = img0[4] >= 10 && img0[4] == img1[4];
		for (int p = 0; p < 2; p++)
		{
			const uint8_t *img = p ? img1 : img0;
			const bool win_promotes = two && same_dan && img[3] < VF4_FIGHTERS && cards[p].fighters[img[3]].promote;
			const uint8_t f = uint8_t(win_promotes ? r[EVO_RANK_FLAGS + p] | 1 : r[EVO_RANK_FLAGS + p] & ~1);
			ram_set(board, EVO_RANK_FLAGS + p, &f, 1);
		}
	}
	if (any && a.close_hour)   // (Final Tuned's card service always open: 8 its "never closes")
	{
		const uint8_t start = 0, hour = 8, weekday = 0;
		ram_set(board, a.card_start, &start, 1);
		ram_set(board, a.close_hour, &hour, 1);
		ram_set(board, a.close_weekday, &weekday, 1);
	}
	return true;
}

} // namespace naomi2

// ---- the card screens' small text in English (Vf4CardText) ----
namespace naomi2 {
namespace {
// Final Tuned's: the card messages' table entries (each a pointer to its EUC string, 0x236800-0x2370B0), the round 1
// band's 「チーム」; the PERSONAL DATA labels' texture (spr_card's first) and the text font's half-width ASCII set
// (spr_asc's 29th: 128 x 128, ARGB1555, VQ) are found in video RAM (their files are in RAM only while they load)
constexpr uint32_t FT_STRINGS = 0x236800, FT_STRINGS_END = 0x2370B0, FT_TEAM = 0x21B898;
struct CardMsg { uint32_t entry; const char *en; };
// Evolution's: the same messages (its table 0x16E4DC, 20 bytes an entry, the string's pointer at +8: ids 8, 4, 3, 25,
// 26, 27, 28, 29, 30; no renewal hint), their strings 0x16E094 up to the table, 「チーム」 at 0x13B9BC; no PERSONAL DATA labels
constexpr uint32_t EVO_STRINGS = 0x16E094, EVO_STRINGS_END = 0x16E4DC, EVO_TEAM = 0x13B9BC;
const CardMsg EVO_MSGS[] = {
	{0x16E4DC + 20 * 8 + 8, "Saving results."}, {0x16E4DC + 20 * 4 + 8, "Results saved."}, {0x16E4DC + 20 * 3 + 8, "Card read."},
	{0x16E4DC + 20 * 25 + 8, "Don't remove card in play."}, {0x16E4DC + 20 * 26 + 8, "Win to rank up"}, {0x16E4DC + 20 * 27 + 8, "Ranking match"},
	{0x16E4DC + 20 * 28 + 8, "Lose: rank down"}, {0x16E4DC + 20 * 29 + 8, "Win: up. Lose: rank down"}, {0x16E4DC + 20 * 30 + 8, "Item match"},
};
const CardMsg FT_MSGS[] = {
	{0x187C1C, "Saving results."},       // 試合結果をセーブしています。
	{0x187BCC, "Results saved."},        // 正しくセーブされました。
	{0x187BB8, "Card read."},            // アクセスに成功しました。
	{0x187D70, "Don't remove card in play."},   // ゲーム中の抜き差しは禁止です。
	{0x187D84, "Win to rank up"},        // 勝てば昇格
	{0x187D98, "Ranking match"},         // 昇格戦
	{0x187DAC, "Lose: rank down"},       // 負ければ降格 (its string the ending of the next one's)
	{0x187DC0, "Win: up. Lose: rank down"},   // 勝てば昇格、負ければ降格
	{0x187DD4, "Item match"},            // 勝てば獲得 (an item match's bar: the winner gets the item)
	{0x187E10, "Hold P+K+G 1s to renew card"},  // Ｐ+Ｋ+Ｇを１秒以上でカード更新
};
// The labels' boxes (x0, y0, x1, y1, as the texture is seen: y down from its top) and their English
struct CardLabel { int x0, y0, x1, y1; const char *en; };
const CardLabel FT_LABELS[] = {
	{41, 0, 101, 14, "GAMES"}, {105, 0, 117, 14, ""}, {41, 16, 87, 30, "EXP"}, {93, 16, 123, 30, "AVG"},
	{41, 32, 86, 46, "GAMES"}, {93, 32, 122, 46, "GM"}, {41, 48, 85, 62, "WINS"}, {89, 48, 103, 62, "W"},
	{105, 48, 118, 62, "L"}, {69, 64, 108, 79, "PLAYS"},
};
// The card messages in each language (vf4_card_text's lang: 0 English, then German, Spanish, French, Italian, Polish,
// Portuguese, Turkish), in FT_MSGS' order (Evolution's the first nine), each at most 30 letters (the pool's places), and
// TEAM's word (6 at most). The pool is tight: the bar's 「負ければ降格」 is written as the ending of
// 「勝てば昇格、負ければ降格」's line in every language (as the game's own is in Final Tuned) and takes no room, and
// the wording's as short as it is so each language packs in both versions (13 Dec: with "Win: rank up. Lose: rank
// down" or "Win to get item" the English had no way in). Letters past ASCII drawn in the game's own font's 32 empty cells (lang_font)
const char *const CARD_LANG_CODES[] = {"en", "de", "es", "fr", "it", "pl", "pt-BR", "tr"};
struct CardLang { const char *msg[10]; const char *team; };
const CardLang CARD_LANGS[] = {
	{{"Saving results.", "Results saved.", "Card read.", "Don't remove card in play.", "Win to rank up", "Ranking match", "Lose: rank down", "Win: up. Lose: rank down", "Item match", "Hold P+K+G 1s to renew card"}, "TEAM"},
	{{"Speichern...", "Gespeichert.", "Karte gelesen.", "Karte nicht entfernen.", "Sieg = Aufstieg", "Aufstiegskampf", "Abstieg droht", "Sieg: auf. Abstieg droht", "Item-Kampf", "P+K+G 1s halten: neue Karte"}, "TEAM"},
	{{"Guardando...", "Guardado.", "Tarjeta le\xC3\xAD" "da.", "No retires la tarjeta.", "Gana para subir", "Combate de ascenso", "Pierde y bajas", "Gana y subes. Pierde y bajas", "Por objeto", "P+K+G 1s: renovar tarjeta"}, "EQUIPO"},
	{{"Sauvegarde...", "Sauvegard\xC3\xA9.", "Carte lue.", "Ne retirez pas la carte.", "Gagnez pour monter", "Combat de promotion", "Descente en jeu", "Mont\xC3\xA9" "e / Descente en jeu", "Objet en jeu", "P+K+G 1s : nouvelle carte"}, "\xC3\x89QUIPE"},
	{{"Salvataggio...", "Salvato.", "Carta letta.", "Non togliere la carta.", "Vinci per salire", "Incontro promozione", "Perdi e scendi", "Vinci e sali. Perdi e scendi", "Vinci l'oggetto", "P+K+G 1s: rinnova carta"}, "TEAM"},
	{{"Zapisywanie...", "Zapisano.", "Karta odczytana.", "Nie wyjmuj karty.", "Wygraj, by awansowa\xC4\x87", "Walka o awans", "Grozi spadek", "Szansa na awans. Grozi spadek", "O przedmiot", "P+K+G 1s: nowa karta"}, "ZESP\xC3\x93\xC5\x81"},
	{{"Salvando...", "Salvo.", "Cart\xC3\xA3o lido.", "N\xC3\xA3o retire o cart\xC3\xA3o.", "Ven\xC3\xA7" "a para subir", "Luta de promo\xC3\xA7\xC3\xA3o", "Perca e des\xC3\xA7" "a", "Ven\xC3\xA7" "a e suba. Perca e des\xC3\xA7" "a", "Vale um item", "P+K+G 1s: renovar cart\xC3\xA3o"}, "EQUIPE"},
	{{"Sonu\xC3\xA7lar kaydediliyor.", "Sonu\xC3\xA7lar kaydedildi.", "Kart okundu.", "Oyunda kart\xC4\xB1 \xC3\xA7\xC4\xB1karma.", "Kazan, terfi et", "Terfi ma\xC3\xA7\xC4\xB1", "Kaybet, d\xC3\xBC\xC5\x9F", "Kazan, y\xC3\xBCksel. Kaybet, d\xC3\xBC\xC5\x9F", "E\xC5\x9Fya ma\xC3\xA7\xC4\xB1", "P+K+G 1sn: kart\xC4\xB1 yenile"}, "TAKIM"},
};
// A letter past ASCII made from a base letter of the game's font and a mark (above for a small letter, the capital
// squeezed 3 rows to make room; or below; or drawn whole), as its own 2-px strokes
enum Mark { ACUTE, GRAVE, CIRC, DIAER, TILDE, RING, CARON, BREVE, DOT, CEDILLA, OGONEK, STROKE, DOTLESS, SHARP_S, FLIP };
struct LetterRecipe { uint32_t cp; char base; Mark mark; };
const LetterRecipe LETTERS[] = {
	{0xE1, 'a', ACUTE}, {0xE9, 'e', ACUTE}, {0xED, 'i', ACUTE}, {0xF3, 'o', ACUTE}, {0xFA, 'u', ACUTE},
	{0xE0, 'a', GRAVE}, {0xE8, 'e', GRAVE}, {0xEC, 'i', GRAVE}, {0xF2, 'o', GRAVE}, {0xF9, 'u', GRAVE},
	{0xE2, 'a', CIRC}, {0xEA, 'e', CIRC}, {0xEE, 'i', CIRC}, {0xF4, 'o', CIRC}, {0xFB, 'u', CIRC},
	{0xE4, 'a', DIAER}, {0xEB, 'e', DIAER}, {0xEF, 'i', DIAER}, {0xF6, 'o', DIAER}, {0xFC, 'u', DIAER},
	{0xE3, 'a', TILDE}, {0xF5, 'o', TILDE}, {0xF1, 'n', TILDE}, {0xE5, 'a', RING},
	{0xE7, 'c', CEDILLA}, {0x15F, 's', CEDILLA}, {0x105, 'a', OGONEK}, {0x119, 'e', OGONEK}, {0x142, 'l', STROKE},
	{0x107, 'c', ACUTE}, {0x144, 'n', ACUTE}, {0x15B, 's', ACUTE}, {0x17A, 'z', ACUTE}, {0x17C, 'z', DOT},
	{0x11F, 'g', BREVE}, {0x131, 'i', DOTLESS}, {0xDF, 's', SHARP_S}, {0xBF, '?', FLIP}, {0xA1, '!', FLIP},
	{0xC1, 'A', ACUTE}, {0xC9, 'E', ACUTE}, {0xCD, 'I', ACUTE}, {0xD3, 'O', ACUTE}, {0xDA, 'U', ACUTE},
	{0xC0, 'A', GRAVE}, {0xC8, 'E', GRAVE}, {0xC2, 'A', CIRC}, {0xCA, 'E', CIRC}, {0xD4, 'O', CIRC},
	{0xC4, 'A', DIAER}, {0xD6, 'O', DIAER}, {0xDC, 'U', DIAER}, {0xC3, 'A', TILDE}, {0xD5, 'O', TILDE}, {0xD1, 'N', TILDE},
	{0xC7, 'C', CEDILLA}, {0x15E, 'S', CEDILLA}, {0x141, 'L', STROKE}, {0x15A, 'S', ACUTE}, {0x17B, 'Z', DOT},
	{0x11E, 'G', BREVE}, {0x130, 'I', DOT},
};
// (the marks, 8 px wide: '#' ink; ring three rows)
const char *const MARK_ROWS[][3] = {
	{"....##..", "...##...", nullptr}, {"..##....", "...##...", nullptr}, {"..###...", ".##.##..", nullptr},
	{".##.##..", ".##.##..", nullptr}, {".###.##.", "##.###..", nullptr}, {"..###...", "..#.#...", "..###..."},
	{".##.##..", "..###...", nullptr}, {".#...#..", "..###...", nullptr}, {"...##...", "...##...", nullptr},
};
// One letter's 8 x 16 cell from the font (as seen, y down): ink
using Cell = std::array<std::array<bool, 8>, 16>;
std::vector<uint32_t> utf8_cps(const char *s)
{
	std::vector<uint32_t> out;
	for (const uint8_t *p = (const uint8_t *)s; *p;)
	{
		uint32_t c = *p++;
		if (c >= 0xC0 && *p) { const int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1; c &= 0x3F >> n; for (int i = 0; i < n && *p; i++) c = c << 6 | (*p++ & 0x3F); }
		out.push_back(c);
	}
	return out;
}
uint32_t twiddle(uint32_t x, uint32_t y, uint32_t m)   // (x on the odd bits, y the even, as the PVR's)
{
	uint32_t r = 0;
	for (uint32_t k = 0; (1u << k) < m; k++) r |= ((x >> k) & 1) << (2 * k + 1) | ((y >> k) & 1) << (2 * k);
	return r;
}
// The video RAM's copies of a texture (the renderer takes them by content): FROM's swapped for TO's
void vram_swap(Board &board, const std::vector<uint8_t> &from, const std::vector<uint8_t> &to)
{
	const uint8_t *v = board.vram.data();
	const size_t n = from.size();
	for (size_t at = 0; at + n <= board.vram.size(); at += 32)
		if (memcmp(v + at + 608, from.data() + 608, 8) == 0 && memcmp(v + at, from.data(), n) == 0)
			board.poke_vram(uint32_t(at), to.data(), n), at += n - 32;
}
// The labels in English: the game's texture, each box cleared and its English set in the font's glyphs (their ink
// columns 1 px apart, the caps on the box's foot)
void labels_english(const uint8_t *f, const std::vector<uint8_t> &atlas, std::vector<uint8_t> &out)
{
	auto ink = [&](int x, int y) {   // (the font as seen, y down)
		const int ty = 127 - y;
		const uint8_t code = f[2048 + twiddle(uint32_t(x / 2), uint32_t(ty / 2), 64)];
		uint16_t v;
		memcpy(&v, f + (code * 4 + (x & 1) * 2 + (ty & 1)) * 2, 2);
		return (v & 0x8000) != 0;
	};
	out = atlas;
	auto set = [&](int x, int y, uint16_t v) {
		if (x < 0 || x > 127 || y < 0 || y > 127) return;
		memcpy(&out[twiddle(uint32_t(x), uint32_t(127 - y), 128) * 2], &v, 2);
	};
	for (const CardLabel &l : FT_LABELS)
	{
		for (int y = l.y0; y <= l.y1; y++)
			for (int x = l.x0; x <= l.x1; x++) set(x, y, 0x0FFF);
		int x = l.x0;
		for (const char *c = l.en; *c; c++)
		{
			const int k = *c - 0x20, cx = (k % 16) * 8, cy = (k / 16) * 16;
			int a = 8, b = -1;
			for (int xx = 0; xx < 8; xx++)
				for (int yy = 0; yy < 16; yy++)
					if (ink(cx + xx, cy + yy)) a = std::min(a, xx), b = std::max(b, xx);
			if (b < 0) a = 0, b = 3;   // (a space)
			for (int yy = 0; yy < 16; yy++)
				for (int xx = a; xx <= b; xx++)
					if (ink(cx + xx, cy + yy) && x + xx - a <= l.x1 + 2) set(x + xx - a, l.y1 - 14 + yy, 0xFFFF);
			x += b - a + 2;
		}
	}
}
// This language's letters past ASCII and the borrowed ASCII letter each is written as (BORROWED, in the order the
// messages and TEAM first use them): its cell in the font lang_font makes
void lang_slots(int lang, std::map<uint32_t, uint8_t> &bytes)
{
	bytes.clear();
	if (lang <= 0 || lang >= int(std::size(CARD_LANGS))) return;
	const CardLang &L = CARD_LANGS[lang];
	size_t slot = 0;
	auto add = [&](const char *m) {
		for (uint32_t c : utf8_cps(m))
			if (c >= 0x80 && !bytes.count(c) && BORROWED[slot]) bytes[c] = uint8_t(BORROWED[slot++]);
	};
	for (const char *m : L.msg) add(m);
	add(L.team);
}
// The font with this language's letters past ASCII drawn in their borrowed letters' cells, and each one's letter; false if a letter has no recipe. Every 2 x 2 block of the font is one of its codebook's 16 one-bit
// patterns (all there): a cell's blocks pointed at them, the codebook untouched
bool lang_font(const uint8_t *f, int lang, std::vector<uint8_t> &out, std::map<uint32_t, uint8_t> &bytes)
{
	out.assign(f, f + 2048 + 64 * 64);
	bytes.clear();
	if (lang <= 0 || lang >= int(std::size(CARD_LANGS))) return true;
	int code_of[16];
	for (int &c : code_of) c = -1;
	for (int c = 0; c < 256; c++)
	{
		int pat = 0;
		for (int k = 0; k < 4; k++) { uint16_t v; memcpy(&v, f + (c * 4 + k) * 2, 2); pat |= (v & 0x8000 ? 1 : 0) << k; }
		if (code_of[pat] < 0) code_of[pat] = c;
	}
	for (int c : code_of) if (c < 0) return false;
	auto ink = [&](int x, int y) {
		const int ty = 127 - y;
		const uint8_t code = f[2048 + twiddle(uint32_t(x / 2), uint32_t(ty / 2), 64)];
		uint16_t v;
		memcpy(&v, f + (code * 4 + (x & 1) * 2 + (ty & 1)) * 2, 2);
		return (v & 0x8000) != 0;
	};
	auto cell_of = [&](char ch) { Cell c{}; const int k = ch - 0x20, cx = (k % 16) * 8, cy = (k / 16) * 16; for (int y = 0; y < 16; y++) for (int x = 0; x < 8; x++) c[y][x] = ink(cx + x, cy + y); return c; };
	auto put = [&](const Cell &c, int ch) {   // (the borrowed letter's cell: its texture's 2 x 2 blocks, the texture's y the seen one flipped)
		const int k = ch - 0x20, cx = (k % 16) * 8, cy = (k / 16) * 16;
		for (int ty0 = 127 - (cy + 15); ty0 <= 127 - cy; ty0 += 2)
			for (int x0 = cx; x0 < cx + 8; x0 += 2)
			{
				int pat = 0;
				for (int xo = 0; xo < 2; xo++)
					for (int tyo = 0; tyo < 2; tyo++)
						if (c[size_t(127 - (ty0 + tyo) - cy)][size_t(x0 + xo - cx)]) pat |= 1 << (xo * 2 + tyo);
				out[2048 + twiddle(uint32_t(x0 / 2), uint32_t(ty0 / 2), 64)] = uint8_t(code_of[pat]);
			}
	};
	std::map<uint32_t, uint8_t> slots;
	lang_slots(lang, slots);
	for (const auto &[cp, slot] : slots)
	{
		const LetterRecipe *r = nullptr;
		for (const LetterRecipe &q : LETTERS) if (q.cp == cp) r = &q;
		if (!r) return false;
		Cell c = cell_of(r->base);
		const bool cap = r->base >= 'A' && r->base <= 'Z';
		auto mark_at = [&](int m, int top) { for (int i = 0; i < 3 && MARK_ROWS[m][i]; i++) for (int x = 0; x < 8; x++) if (MARK_ROWS[m][i][x] == '#') c[size_t(top + i)][size_t(x)] = true; };
		if (r->mark <= DOT)
		{
			if (r->base == 'i') for (int y = 0; y < 8; y++) c[size_t(y)].fill(false);   // (the dot off: its mark in its place)
			if (cap)   // (the capital squeezed: rows that repeat the one above taken out, from the middle, till it starts at row 4)
			{
				int drop = 3;
				for (int pass = 0; pass < 2 && drop > 0; pass++)
					for (int y = 7; y >= 2 && drop > 0; y--)
						if (c[size_t(y)] == c[size_t(y - 1)] && (pass || y != 2)) { for (int k = y; k > 0; k--) c[size_t(k)] = c[size_t(k - 1)]; c[0].fill(false); drop--; }
				for (int y = 0; y < 3; y++) c[size_t(y)].fill(false);
				mark_at(r->mark, r->mark == RING ? 0 : 1);
			}
			else
				mark_at(r->mark, r->mark == RING ? 1 : 2);
		}
		else if (r->mark == CEDILLA) { c[15] = {false, false, false, true, true, false, false, false}; }
		else if (r->mark == OGONEK) { c[15] = {false, false, false, false, false, true, true, false}; }
		else if (r->mark == STROKE)
		{
			const int y0 = cap ? 6 : 8;
			const char *rows[2] = {"..####..", "####...."};
			for (int i = 0; i < 2; i++) for (int x = 0; x < 8; x++) if (rows[i][x] == '#') c[size_t(y0 + i)][size_t(x + (cap ? 0 : 1) > 7 ? 7 : x)] = true;
		}
		else if (r->mark == DOTLESS) for (int y = 0; y < 8; y++) c[size_t(y)].fill(false);
		else if (r->mark == SHARP_S)
		{
			const char *rows[16] = {"........", ".####...", "##..##..", "##..##..", "##.##...", "##.##...", "##..##..", "##...##.",
			                        "##...##.", "##...##.", "##...##.", "##..##..", "##.##...", "##......", "##......", "........"};
			for (int y = 0; y < 16; y++) for (int x = 0; x < 8; x++) c[size_t(y)][size_t(x)] = rows[y][x] == '#';
		}
		else if (r->mark == FLIP)
		{
			Cell f2{};
			for (int y = 1; y < 15; y++) for (int x = 0; x < 8; x++) f2[size_t(y)][size_t(x)] = c[size_t(15 - y)][size_t(6 - x < 0 ? 0 : 6 - x)];
			c = f2;
		}
		put(c, slot);
		bytes[cp] = slot;
	}
	return true;
}
// A message as the game's bytes: ASCII as it is, the letters past it their cells' bytes (none known: '?')
std::string lang_bytes(const char *s, const std::map<uint32_t, uint8_t> &bytes)
{
	std::string out;
	for (uint32_t c : utf8_cps(s))
		if (c < 0x80) out += char(c);
		else { const auto it = bytes.find(c); out += it != bytes.end() ? char(it->second) : '?'; }
	return out;
}
// A texture in video RAM by its fingerprint (FNV-1a of 32 of its bytes at part, then of all n; a mix of 8 of them
// first, 1 in 4 billion passed on): no byte of the game's here. Its offset, or -1
int64_t vram_find(const Board &board, size_t n, size_t part, uint32_t mix, uint64_t part_fnv, uint64_t all_fnv)
{
	auto fnv = [](const uint8_t *p, size_t k) { uint64_t h = 0xCBF29CE484222325ull; while (k--) h = (h ^ *p++) * 0x100000001B3ull; return h; };
	const uint8_t *v = board.vram.data();
	for (size_t at = 0; at + n <= board.vram.size(); at += 32)
	{
		uint64_t w;
		memcpy(&w, v + at + part, 8);
		if (uint32_t((w * 0x9E3779B97F4A7C15ull) >> 32) == mix && fnv(v + at + part, 32) == part_fnv && fnv(v + at, n) == all_fnv)
			return int64_t(at);
	}
	return -1;
}
} // namespace

void vf4_card_text(Board &board, Vf4CardText &t, bool on, int64_t tick, int lang)
{
	const CardsAt *ca = cards_at(board);
	if (!ca || (ca->format != 4 && ca->format != 2) || board.ram.size() < FT_STRINGS_END) return;   // (Final Tuned's and Evolution's)
	const bool ft = ca->format == 4;
	const uint32_t STR0 = ft ? FT_STRINGS : EVO_STRINGS, STR1 = ft ? FT_STRINGS_END : EVO_STRINGS_END, TEAM = ft ? FT_TEAM : EVO_TEAM;
	const CardMsg *MSGS = ft ? FT_MSGS : EVO_MSGS;
	const size_t NMSG = ft ? std::size(FT_MSGS) : std::size(EVO_MSGS);
	if (!vf4_network_patch(board)) return;   // (the game not in place: booting, the test menu)
	if (lang < 0 || lang >= int(std::size(CARD_LANGS))) lang = 0;
	if (!on) lang = t.lang;   // (put back as it was written: from Spanish straight to Japanese, EQUIPO stayed for TEAM)
	if (on && lang != t.lang && (t.msgs || t.team || !t.font_lang.empty() || !t.atlas_en.empty()))
		vf4_card_text(board, t, false, -2, t.lang);   // (another language: the game's own put back first, this one's then)
	t.lang = lang;
	// the language's letters past ASCII: the borrowed letters they're written as, the font made with them once found
	std::map<uint32_t, uint8_t> bytes;
	lang_slots(lang, bytes);
	const CardLang &L = CARD_LANGS[lang];
	uint8_t *r = board.ram.data();
	// What's in force checked against RAM first: the board reset (Reset, an online match's start and end, the first
	// start's restart) has the game's own back, the English to be put in again
	if (t.msgs)
		for (auto [entry, ours] : t.ours)
		{
			uint32_t p;
			memcpy(&p, r + entry, 4);
			if (p != ours) { t.msgs = false, t.ptrs.clear(), t.ours.clear(), t.places.clear(); break; }
		}
	static const uint8_t TEAM_JA[7] = {0xA5, 0xC1, 0xA1, 0xBC, 0xA5, 0xE0, 0};
	uint8_t TEAM_EN[7] = {};
	{ const std::string w = lang_bytes(L.team, bytes); memcpy(TEAM_EN, w.data(), std::min<size_t>(w.size(), 6)); }
	if (t.team && memcmp(r + TEAM, TEAM_EN, 7) != 0) t.team = false;
	// The messages: the strings they point at taken as one pool, the English packed into it (longest first, each into
	// the first place it fits)
	if (on && !t.msgs)
	{
		std::vector<std::pair<uint32_t, uint32_t>> places;   // (where, room)
		t.ptrs.clear(), t.ours.clear();
		bool ok = true;
		for (const CardMsg &m : std::vector<CardMsg>(MSGS, MSGS + NMSG))
		{
			uint32_t p;
			memcpy(&p, r + m.entry, 4);
			const uint32_t o = p & 0xFFFFFF;
			if ((p >> 24) != 0x0C || o < STR0 || o >= STR1) { ok = false; break; }
			const void *z = memchr(r + o, 0, STR1 - o);
			if (!z) { ok = false; break; }
			places.push_back({o, uint32_t((const uint8_t *)z - (r + o)) + 1});
			t.ptrs.push_back({m.entry, p});
		}
		// (a string inside another's place, Final Tuned's 「負ければ降格」 the ending of the line before it: one place, the longer's)
		for (size_t a = 0; ok && a < places.size();)
		{
			bool inside = false;
			for (size_t b = 0; b < places.size() && !inside; b++)
				inside = b != a && places[b].first <= places[a].first && places[a].first + places[a].second <= places[b].first + places[b].second &&
				         (places[b].second > places[a].second || b < a);
			if (inside) places.erase(places.begin() + long(a)); else a++;
		}
		std::vector<std::string> text;   // (each message's bytes in this language)
		for (int i = 0; i < int(NMSG); i++) text.push_back(lang_bytes(L.msg[i], bytes));
		// a message that's a longer one's ending is said from inside it (the longest such): no room of its own
		std::vector<int> inside_of(NMSG, -1);
		for (int i = 0; i < int(NMSG); i++)
			for (int j = 0; j < int(NMSG); j++)
				if (j != i && text[size_t(j)].size() > text[size_t(i)].size() &&
				    text[size_t(j)].compare(text[size_t(j)].size() - text[size_t(i)].size(), std::string::npos, text[size_t(i)]) == 0 &&
				    (inside_of[size_t(i)] < 0 || text[size_t(j)].size() > text[size_t(inside_of[size_t(i)])].size()))
					inside_of[size_t(i)] = j;
		std::vector<int> order;
		for (int i = 0; i < int(NMSG); i++) if (inside_of[size_t(i)] < 0) order.push_back(i);
		std::sort(order.begin(), order.end(), [&text](int a, int b) { return text[size_t(a)].size() > text[size_t(b)].size(); });
		std::vector<std::pair<uint32_t, int>> put;   // (where each goes: every way tried, longest first, till all fit)
		auto room = places;
		std::function<bool(size_t)> pack = [&](size_t k) -> bool {
			if (k == order.size()) return true;
			const int i = order[k];
			const uint32_t n = uint32_t(text[size_t(i)].size()) + 1;
			for (auto &pl : room)
				if (pl.second >= n)
				{
					put.push_back({pl.first, i}), pl.first += n, pl.second -= n;
					if (pack(k + 1)) return true;
					put.pop_back(), pl.first -= n, pl.second += n;
				}
			return false;
		};
		if (ok && !pack(0)) ok = false;
		if (ok)
		{
			t.places = places;
			t.strings.clear();
			for (auto [o, n] : places) t.strings.insert(t.strings.end(), r + o, r + o + n);   // (only the strings moved: the comments live between them)
			for (auto [at, i] : put)
			{
				ram_set(board, at, text[size_t(i)].c_str(), uint32_t(text[size_t(i)].size()) + 1);
				const uint32_t p = 0x0C000000 | at;
				ram_set(board, MSGS[i].entry, &p, 4);
				t.ours.push_back({MSGS[i].entry, p});
			}
			for (int i = 0; i < int(NMSG); i++)   // (the endings: each pointed into its longer one)
				if (const int j = inside_of[size_t(i)]; j >= 0)
					for (auto [at, k] : put)
						if (k == j)
						{
							const uint32_t p = 0x0C000000 | (at + uint32_t(text[size_t(j)].size() - text[size_t(i)].size()));
							ram_set(board, MSGS[i].entry, &p, 4);
							t.ours.push_back({MSGS[i].entry, p});
						}
			t.msgs = true;
		}
		else t.ptrs.clear();
	}
	else if (!on && t.msgs)
	{
		size_t k = 0;
		for (auto [o, n] : t.places) ram_set(board, o, t.strings.data() + k, n), k += n;
		for (auto [entry, p] : t.ptrs) ram_set(board, entry, &p, 4);
		t.msgs = false, t.ptrs.clear(), t.ours.clear(), t.places.clear();
	}
	// Evolution's PERSONAL DATA panel: its labels are strings (Final Tuned's are pictures), each written in its own place:
	// wins and losses, 経験値 as EXP, カード残り使用回数 (its uses left; here the games played) as PLAYS, 回 and 試合 the
	// counts' own words, and the other panel's 勝利数, 勝率, 総試合数 (the owner: check every translation, 15 Dec)
	if (!ft)
	{
		struct Label { uint32_t at; const char *ja, *en; };
		static const Label LABELS[] = {
			{0x13B9C4, "\xB7\xD0\xB8\xB3\xC3\xCD", "EXP"},
			{0x13B9CC, "\xA5\xAB\xA1\xBC\xA5\xC9\xBB\xC4\xA4\xEA\xBB\xC8\xCD\xD1\xB2\xF3\xBF\xF4", "PLAYS"},
			{0x13B9E0, "\xBE\xA1", "W"}, {0x13B9E4, "\xC7\xD4", "L"}, {0x13B9F4, "\xBB\xEE\xB9\xE7", "GM"},
			{0x13B9FC, "\xB2\xF3", ""}, {0x13BA00, "\xBE\xA1\xCD\xF8\xBF\xF4", "WINS"}, {0x13BA08, "\xBE\xA1\xCE\xA8", "AVG"},
			{0x13BA10, "\xC1\xED\xBB\xEE\xB9\xE7\xBF\xF4", "GAMES"},
		};
		for (const Label &l : LABELS)
		{
			const size_t n = strlen(l.ja) + 1;
			char en[24] = {};
			memcpy(en, l.en, strlen(l.en));
			const char *from = on ? l.ja : en, *to = on ? en : l.ja;
			if (memcmp(r + l.at, from, n) == 0) ram_set(board, l.at, to, uint32_t(n));
		}
	}
	// 「チーム」 (EUC) as TEAM
	if (on && !t.team && memcmp(r + TEAM, TEAM_JA, 7) == 0) ram_set(board, TEAM, TEAM_EN, 7), t.team = true;
	else if (!on && t.team) ram_set(board, TEAM, TEAM_JA, 7), t.team = false;
	// The labels (Final Tuned's) and the font with the language's letters: their textures' copies in video RAM, made
	// again (found there by their fingerprints), swapped every 30 fields (the game's own uploaded again); looked for
	// every 30 fields till they're there; put back at once when it's turned off
	const bool now = !on && (!t.atlas_en.empty() || !t.font_lang.empty());
	if (tick != -2 && (tick >= 0 ? uint32_t(tick) : ++t.tick) % 30 != 0 && !now) return;
	constexpr size_t ATLAS = 128 * 128 * 2, FONT = 2048 + 64 * 64;
	if (on && ((ft && t.atlas_en.empty()) || (!bytes.empty() && t.font_lang.empty())))
	{
		// (the game's font: its copy held once found (swapped for the language's since, not in video RAM to find
		// again), else looked for)
		const int64_t f = !t.font.empty() ? -2 : vram_find(board, FONT, 2944, 0x5267D102, 0x5A2AD38E5DF82F8Bull, 0x8E470361D7F97D45ull);
		if (f == -1) return;
		if (const char *fd = f >= 0 ? getenv("VF4_FONT_DUMP") : nullptr)   // (tests: the font's bytes, to look at, never kept)
			if (FILE *ff = fopen(fd, "wb")) { fwrite(board.vram.data() + f, 1, FONT, ff); fclose(ff); }
		if (!bytes.empty() && t.font_lang.empty() && f >= 0)
		{
			t.font.assign(board.vram.data() + f, board.vram.data() + f + FONT);
			std::map<uint32_t, uint8_t> b2;
			if (!lang_font(t.font.data(), lang, t.font_lang, b2)) t.font.clear(), t.font_lang.clear();
		}
		if (ft && t.atlas_en.empty())
		{
			const int64_t a = vram_find(board, ATLAS, 608, 0x18BCBAF8, 0xE25983EC4663E101ull, 0xDA033943594A4010ull);
			if (a >= 0)
			{
				t.atlas.assign(board.vram.data() + a, board.vram.data() + a + ATLAS);
				labels_english(t.font.empty() ? board.vram.data() + f : t.font.data(), t.atlas, t.atlas_en);
			}
		}
	}
	if (on)
	{
		if (!t.atlas_en.empty()) vram_swap(board, t.atlas, t.atlas_en);
		if (!t.font_lang.empty()) vram_swap(board, t.font, t.font_lang);
	}
	else if (now)
	{
		if (!t.atlas_en.empty()) vram_swap(board, t.atlas_en, t.atlas);
		if (!t.font_lang.empty()) vram_swap(board, t.font_lang, t.font);
		t.atlas.clear(), t.atlas_en.clear(), t.font.clear(), t.font_lang.clear();
	}
}
namespace {
uint32_t training_timer_at(const Board &board)
{
	if (board.cart.rom.size() < 0x138 || first_vf4(board)) return 0;
	if (memcmp(&board.cart.rom[0x134], "BHX", 4) == 0) return board.cart.gdrom ? 0x292558 : 0;   // (Final Tuned's disc; its cart's own addresses not known)
	return board.cart.gdrom ? 0x24CAD8 : 0;   // (Evolution's disc; its cart's timer not found yet)
}
bool training_ft(const Board &board) { return board.cart.rom.size() >= 0x138 && memcmp(&board.cart.rom[0x134], "BHX", 4) == 0 && board.cart.gdrom; }   // (Final Tuned's disc)
} // namespace

// Final Tuned's ranking matches between two cards (段位認定戦): the game's per-side flags of what this match can do to
// a rank (level_change_flags, 0x0C2A01FC + side: 1 a win takes it up, 2 a loss too (below 1st dan), 4 a loss takes it
// down), which the banner and the bar's 勝てば昇格 read; worked out again by the game at the stage's start, so held
// every field. mode 0: none (a plain versus), 1: only when a win would take someone up, 2: the game's own
void vf4_ranking_patch(Board &board, int mode)
{
	if (mode >= 2 || !training_ft(board) || board.ram.size() < 0x2A0200) return;
	constexpr uint32_t FLAGS = 0x2A01FC;
	const uint8_t *r = board.ram.data();
	if (!r[FLAGS] && !r[FLAGS + 1]) return;
	if (mode == 1 && ((r[FLAGS] | r[FLAGS + 1]) & 3)) return;
	const uint8_t none[2] = {0, 0};
	ram_set(board, FLAGS, none, 2);
}
bool vf4_ranking_now(const Board &board)
{
	return training_ft(board) && board.ram.size() >= 0x2A0200 && (board.ram[0x2A01FC] | board.ram[0x2A01FD]) != 0;
}

Vf4Numbers vf4_numbers_read(const Board &board)
{
	Vf4Numbers n;
	const uint8_t *r = board.ram.data();
	int16_t v;
	if (const uint32_t at = training_timer_at(board)) memcpy(&v, r + at, 2), n.left = v;
	if (training_ft(board))
		for (int p = 0; p < 2; p++) memcpy(&v, r + 0x37BA30 + 0x86Cu * uint32_t(p) + 0x10, 2), n.life[p] = v;
	return n;
}

bool vf4_training_time_supported(const Board &board) { return training_timer_at(board) != 0; }
bool vf4_training_energy_supported(const Board &board) { return training_ft(board); }

void vf4_training_patch(Board &board, Vf4Training &t, bool time, int energy)
{
	if (!vf4_network_patch(board)) return;   // (the game not in place)
	const uint8_t *r = board.ram.data();
	if (const uint32_t at = time ? training_timer_at(board) : 0)
	{
		// (the time left, frames, and its float copy at +0x1C, which the game counts down and the frames are made from:
		// both held at the round's start, the largest seen; less than half of it seen again, the next round's start)
		int16_t left;
		float leftf;
		memcpy(&left, r + at, 2);
		memcpy(&leftf, r + at + 0x1C, 4);
		// (a new round: more than held, none, or less than held by more than a field or two (the round's length changed:
		// a test menu setting, another version) taken as it is)
		if (left > t.held || left <= 0 || left < t.held - 2) t.held = left > 0 ? left : -1, t.heldf = leftf;
		else if (t.held > 0) { const int16_t h = int16_t(t.held); ram_set(board, at, &h, 2); ram_set(board, at + 0x1C, &t.heldf, 4); }
	}
	else
		t.held = -1;
	if (!energy || !training_ft(board)) return;
	for (int p = 0; p < 2; p++)
	{
		if (!(energy >> p & 1)) { t.calm[p] = 0; continue; }
		const uint32_t rob = 0x37BA30 + 0x86Cu * uint32_t(p);
		int16_t life, most;
		memcpy(&life, r + rob + 0x10, 2);
		memcpy(&most, r + rob + 0xF8, 2);
		if (most <= 0 || most > 400 || life <= 0 || life >= most) { t.calm[p] = 0, t.last[p] = life; continue; }
		t.calm[p] = life == t.last[p] ? t.calm[p] + 1 : 0;
		t.last[p] = life;
		if (t.calm[p] >= 60) { ram_set(board, rob + 0x10, &most, 2); t.calm[p] = 0; }
	}
}

int vf4_card_text_lang(const char *code)
{
	for (int i = 0; code && i < int(std::size(CARD_LANG_CODES)); i++) if (strcmp(code, CARD_LANG_CODES[i]) == 0) return i;
	return 0;
}

// Challenge mode's text (Final Tuned): EUC strings 0x238048-0x2398C0 behind pointer tables (0x19BA00, 0x99800,
// 0x2A0E00: every pointer into them is in one, some into the middle of a string, as the compiler shares endings). The
// English packed into the Japanese strings' own bytes (best fit, longest first; a line that's another's ending points
// into it), the pointers moved; command lines with only buttons and arrows stay as they are, their notes in English.
// The strings checked by a fingerprint first (no byte of the game's here): another version, nothing done
namespace {
struct ChlgLine { uint32_t at; const char *en; };
const ChlgLine CHLG_EN[] = {
	{0x238048, "Success!"},
	{0x238058, "Failed!"},
	{0x238068, "Win the match!"},
	{0x238078, "Failed"},
	{0x238088, "Success"},
	{0x23809C, "     s"},
	{0x2380A4, "s"},
	{0x238224, "<COL_CUSTOM1>Only strikes do damage"},
	{0x238250, "<COL_CUSTOM1>Only throws do damage"},
	{0x23827C, "<COL_CUSTOM1>Moves can be canceled"},
	{0x2382A0, "<COL_CUSTOM1>Only air combos do damage"},
	{0x2382D0, "<COL_CUSTOM1>Knocking them down fails"},
	{0x2382F8, "<COL_CUSTOM1>Half gravity"},
	{0x238314, "<COL_CUSTOM1>Using it twice fails"},
	{0x23833C, "Land a guaranteed throw x<msn_num>!"},
	{0x238364, "Win <msn_num> without backdashing!"},
	{0x23838C, "Win <msn_num> in a row, no backdash!"},
	{0x2383A0, "Win <msn_num> in a row!"},
	{0x2383B4, "Win <msn_num> without evading!"},
	{0x2383D0, "Win <msn_num> in a row, no evades!"},
	{0x2383F0, "Escape a throw x<msn_num>!"},
	{0x23840C, "Win <msn_num> by ring out!"},
	{0x23842C, "Win <msn_num> without ring outs!"},
	{0x238450, "Win <msn_num> without ring outs!"},
	{0x238474, "Win <msn_num> in a row, no ring outs!"},
	{0x23849C, "Land a guaranteed strike x<msn_num>!"},
	{0x2384C4, "Stagger them x<msn_num>!"},
	{0x2384E8, "Win <msn_num> without losing a round!"},
	{0x238510, "Win <msn_num> in a row, no round lost!"},
	{0x23853C, "Land a counter hit x<msn_num>!"},
	{0x23855C, "Knock them down x<msn_num>!"},
	{0x23857C, "Evade an attack!"},
	{0x23858C, "Land an evade attack!"},
	{0x2385A0, "Land a throw!"},
	{0x2385B0, "Hit the wall x<msn_num>!"},
	{0x2385C8, "Win <msn_num> without guarding!"},
	{0x2385E8, "Win <msn_num> in a row, no guarding!"},
	{0x23860C, "Dodge a down attack x<msn_num>!"},
	{0x23862C, "Break a wall x<msn_num>!"},
	{0x238640, "Win within <para> sec!"},
	{0x238658, "First hit, <para>+ damage x<msn_num>!"},
	{0x238690, "First hit, <para>+ dmg x<msn_num> in a row!"},
	{0x2386CC, "Out-guard them by <msn_num>!"},
	{0x2386F0, "Win <msn_num>, crouching every high attack!"},
	{0x238724, "Land a <para>+ damage combo x<msn_num>!"},
	{0x238754, "Land a <para>-hit combo!"},
	{0x238770, "Win <msn_num> with under <para> strikes!"},
	{0x238794, "Make them whiff <msn_num> in a row!"},
	{0x2387BC, "Evade-escape a throw x<msn_num> (<para>)!"},
	{0x2387F0, "Evade-escape-guard a throw x<msn_num> (<para>)!"},
	{0x23882C, "Land a down attack x<msn_num>!"},
	{0x23884C, "Win <msn_num>, health 10 or less!"},
	{0x23886C, "Hit at exactly <para> sec left x<msn_num>!"},
	{0x2388A0, "Land a strike!"},
	{0x2388B0, "Win by KO!"},
	{0x2388BC, "Don't get knocked down x<msn_num>!"},
	{0x2388D8, "Recover x<msn_num>!"},
	{0x2388F8, "Lose less than <msn_num> health!"},
	{0x238918, "Win, <msn_num> throws max!"},
	{0x238934, "Land <msn_num> different throws!"},
	{0x23895C, "Land <waza>!"},
	{0x238970, "Land <nage>!"},
	{0x238984, "Stagger them, then win with a hit!"},
	{0x2389A8, "KO a tough opponent!"},
	{0x2389C0, "KO with <finish>!"},
	{0x2389D8, "Put <kamae><hyper1>,<hyper2> in a combo!"},
	{0x238A08, "Land <3throw>!"},
	{0x238A1C, "Evade an attack x<msn_num>!"},
	{0x238A38, "Land an evade attack x<msn_num>!"},
	{0x238A58, "Land a throw x<msn_num>!"},
	{0x238A74, "Land a <para>-hit combo x<msn_num>!"},
	{0x238A98, "Land a strike x<msn_num>!"},
	{0x238AB4, "Win when only strikes do damage!"},
	{0x238AE0, "Win when only throws do damage!"},
	{0x238B0C, "Win with cancelable moves!"},
	{0x238B30, "Cancels on: <para>-hit combo x<msn_num>!"},
	{0x238B74, "Win when only air combos do damage!"},
	{0x238BA4, "Land <combo> x<msn_num>!"},
	{0x238BC4, "Land <waza> x<msn_num>!"},
	{0x238BE0, "Land <nage> x<msn_num>!"},
	{0x238BFC, "Win without knocking them down!"},
	{0x238C18, "Win with half gravity!"},
	{0x238C34, "Half gravity: <para>-hit combo x<msn_num>!"},
	{0x238C6C, "KO with <finish>! (twice fails)"},
	{0x238CA0, "Cancels on: combo x<msn_num> using<BR><kamae><hyper1>,<hyper2>!"},
	{0x238D00, "Beat a strong foe!"},
	{0x238D04, "Beat your opponent!"},
	{0x238D10, "Beat a strong foe: EXCELLENT!"},
	{0x238D18, "Win with an EXCELLENT!"},
	{0x238D2C, "Put <kamae><hyper1>,<hyper2>,<hyper3> in a combo!"},
	{0x238D64, "Cancels on: combo x<msn_num> using<BR><kamae><hyper1>,<hyper2>,<hyper3>!"},
	{0x238DC8, "Half gravity: land a <para>-hit combo!"},
	{0x238EC8, "(Defensive)<CMD_66K>"},
	{0x238EE4, "(Offensive)<CMD_66P>"},
	{0x238EF4, "<CMD_66P>"},
	{0x239050, "(Defensive)<IMG_ROLL8624><CMD_P+G> or <IMG_ROLL2684><CMD_P+G>"},
	{0x239098, "(Defensive)<CMD_62P+G>"},
	{0x2390B8, "(Defensive)<IMG_YOGA><CMD_P+G>"},
	{0x2390E0, "(Offensive)<IMG_ROLL8426><CMD_P+G> or <IMG_ROLL2486><CMD_P+G>"},
	{0x239124, "(Offensive)<CMD_33P+G>"},
	{0x239134, "<CMD_33P+G>"},
	{0x239140, "(Offensive)<CMD_3P+G>"},
	{0x239150, "<CMD_3P+G>"},
	{0x239184, "<CMD_33K>\xA2\xAA<CMD_3PK>\xA2\xAA(Flamingo)<CMD_8K>"},
	{0x239200, "<CMD_66K+G>\xA2\xAA(behind)<CMD_K>"},
	{0x2392BC, "(Defensive)<CMD_3P+K>\xA2\xAA<CMD_6PKK>"},
	{0x2393D4, "(Slide Shuffle)<CMD_33P>\xA2\xAA<CMD_6PPK>"},
	{0x239400, "(Cross stance)<CMD_K+G>\xA2\xAA<CMD_K+GPP>"},
	{0x239428, "<CMD_44K>\xA2\xAA(behind)<CMD_P+K>(buffered)\xA2\xAA<CMD_46P+KPP>"},
	{0x2394B4, "(Offensive)<CMD_6P+K>\xA2\xAA<CMD_3P+KK>"},
	{0x239560, "<CMD_2P+KK>\xA2\xAA<CMD_1K+GK>\xA2\xAA(Flamingo)<CMD_8K>"},
	{0x239588, "<CMD_8K>"},
	{0x2395AC, "(8+ sake)<CMD_8K>or<CMD_8K+G>\xA2\xAA<CMD_3PPK>"},
	{0x239724, "(Offensive)(rising)<CMD_K>\xA2\xAA<CMD_3KK>"},
	{0x23979C, "(Offensive)"},
	{0x2397B0, "(Defensive)"},
	{0x2397D0, "(rising)<CMD_K>"},
	{0x239814, "(Offensive)<CMD_66K>"},
	{0x239824, "<CMD_66K>"},
	{0x23983C, "<BR>Quit Challenge Mode\x3F<BR><BR><BR>      <COL_CUSTOM1>YES<COL_DEF>      <COL_CUSTOM2>NO<COL_DEF>"},
};
const uint32_t CHLG_A = 0x238048, CHLG_B = 0x2398C0, CHLG_FNV = 0xF36ABA85, CHLG_PTRS = 224;
const std::pair<uint32_t, uint32_t> CHLG_TABLES[] = { {0x19BA00, 0x19BD40}, {0x99800, 0x99B00}, {0x2A0E00, 0x2A2000} };
uint32_t chlg_fnv(const uint8_t *p, size_t n) { uint32_t h = 0x811C9DC5u; while (n--) h = (h ^ *p++) * 0x01000193u; return h; }

// The arcade's bonus missions ("Mission Start", a card in, now and then: a tester met 「4連コンボを決めろ」 still
// Japanese, 15 Dec): 30 records of 24 bytes, each a line's beginning, a number and its ending, shown one after the
// other. Both pointers of each are given a line of ours (null: the game's own kept, an empty one), packed into the
// Japanese lines' bytes, checked by a fingerprint first
struct MissionLine { const char *before, *after; };
const MissionLine MISSION_EN[30] = {
	{"Land a strike x", "!"}, {"Land a throw x", "!"}, {"Combo damage: ", "+"}, {"Break ", "+ walls!"},
	{"Win within ", " s!"}, {"Land the first hit x", "!"}, {"Recover x", "!"}, {"Land a counter hit x", "!"},
	{"KO them within ", " s!"}, {"Lose under ", " health!"}, {"Win by KO x", "!"}, {"Win by ring out x", "!"},
	{"Win by Excellent x", "!"}, {"Don't lose a round!", nullptr}, {"Land a down attack x", "!"}, {"Land an air combo x", "!"},
	{"Land a 4-hit combo!", nullptr}, {"Empty jump x", "!"}, {"Don't go down x", "!"}, {"Don't get blocked x", "!"},
	{"Knock them down x", "!"}, {"Win in under ", " strikes!"}, {"Win in under ", " throws!"}, {"Guard attacks x", "!"},
	{"Evade attacks x", "!"}, {"Land an evade attack x", "!"}, {"Don't get evaded x", "!"}, {"Land more strikes!", nullptr},
	{"Guard more than them!", nullptr}, {"Win the match!", nullptr},
};
const uint32_t MISSION_A = 0x237DF8, MISSION_B = 0x238048, MISSION_FNV = 0x8DEA90BF, MISSION_AT = 0x19BA58;
void mission_text(Board &board, Vf4ChallengeText::Missions &m, bool on)
{
	uint8_t *r = board.ram.data();
	// (two of Challenge mode's command notes past its lines' end, 「(立ち途中)」: each in its own place)
	for (const uint32_t at : {0x239A64u, 0x239A84u})
	{
		static const char JA[] = "(\xCE\xA9\xA4\xC1\xC5\xD3\xC3\xE6)", EN[] = "(rising)";
		const size_t nj = sizeof JA - 1, ne = sizeof EN - 1, room = at == 0x239A64u ? 0x20 : 0x1C;
		char was[0x20], now[0x20] = {};
		memcpy(was, r + at, room);
		const size_t from = on ? nj : ne, to = on ? ne : nj;
		if (memcmp(was, on ? JA : EN, from) != 0 || was[from] != '<') continue;
		const size_t tail = strnlen(was + from, room - from);
		if (to + tail >= room) continue;
		memcpy(now, on ? EN : JA, to), memcpy(now + to, was + from, tail);
		ram_set(board, at, now, uint32_t(room));
	}
	for (auto [at, ours] : m.ours)
		if (rd32(r, at) != ours) { m = {}; break; }   // (a reset: the game's own back)
	if (on && !m.on)
	{
		if (chlg_fnv(r + MISSION_A, MISSION_B - MISSION_A) != MISSION_FNV) return;
		for (uint32_t i = 0; i < 30; i++)   // (the records in place, each beginning or ending a line of these or an empty one)
			for (uint32_t k : {0u, 8u})
			{
				const uint32_t w = rd32(r, MISSION_AT + 24 * i + k), o = w & 0xFFFFFF;
				if (w >> 24 != 0x0C || o >= board.ram.size() || ((o < MISSION_A || o >= MISSION_B) && r[o])) return;
			}
		std::vector<std::string> own;
		for (const MissionLine &l : MISSION_EN) for (const char *s : {l.before, l.after}) if (s) own.push_back(s);
		std::stable_sort(own.begin(), own.end(), [](const std::string &a, const std::string &b) { return a.size() > b.size(); });
		std::string text;   // (longest first; a line that's another's ending points into it)
		std::map<std::string, uint32_t> put;
		for (const std::string &s : own)
		{
			if (put.count(s)) continue;
			const size_t in = text.find(s + '\0');
			put[s] = MISSION_A + uint32_t(in != std::string::npos ? in : text.size());
			if (in == std::string::npos) text += s + '\0';
		}
		if (text.size() > MISSION_B - MISSION_A) return;
		m.saved.assign(r + MISSION_A, r + MISSION_B);
		text.resize(MISSION_B - MISSION_A, '\0');
		ram_set(board, MISSION_A, text.data(), uint32_t(text.size()));
		for (uint32_t i = 0; i < 30; i++)
			for (uint32_t k : {0u, 8u})
				if (const char *s = k ? MISSION_EN[i].after : MISSION_EN[i].before)
				{
					const uint32_t at = MISSION_AT + 24 * i + k, p = 0x0C000000 | put[s];
					m.ptrs.push_back({at, rd32(r, at)}), m.ours.push_back({at, p});
					ram_set(board, at, &p, 4);
				}
		m.on = true;
	}
	else if (!on && m.on)
	{
		ram_set(board, MISSION_A, m.saved.data(), uint32_t(m.saved.size()));
		for (auto [at, p] : m.ptrs) ram_set(board, at, &p, 4);
		m = {};
	}
}
// Challenge mode's route screen: 「レバー上下で次のルートを選んで下さい」 beside the stick, a picture (the top left 104 x 54 of a
// 128 x 128 VQ texture, its codebook shared with the mode's title and TIME), in English: drawn here in three shades (Noto
// Sans Bold), so its 2 x 2 blocks are at most 81 patterns, put in the codebook's 90 entries nothing else in it uses.
const char *const ROUTE_ART[54] = {
	"",
	"                                                        +##",
	"    +##    ##+                                          +##",
	"    +##    ##+                                          +##",
	"    +##    ##+                                          +##",
	"    +##    ##+  ##++###         ####    ##++##      +###+##    ####   +##   ##   ##+ ##++###   +#+",
	"    +##    ##+  ########      +######+  #####+     +#######  +######+  ##  +##+  ##  ########  ###",
	"    +##    ##+  ###   ##+     ###  ###  ###+       ###  +##  ###  ###  ##+ ###+ +##  ###  +##  +#+",
	"    +##    ##+  ##+   ##+     ##+  +##  ###        ##+  +##  ##+  +##  +#+ #+## +#+  ##+  +##",
	"    +##    ##+  ##+   ##+    +##    ##+ ##+       +##   +## +##    ##+ +## #++# ##+  ##+  +##",
	"    +##    ##+  ##+   ##+     ##+  +##  ##+        ##+  +##  ##+  +##   ##+#++#+##   ##+  +##",
	"     ##+  +##   ###  +##      ###  ###  ##+        ###  +##  ###  ###   ####  ####   ##+  +##  +#+",
	"     +######+   #######+      +######+  ##+        +#######  +######+   +###  ###+   ##+  +##  ###",
	"      +####+    ##++##+         ####    ##+         +### ##    ####     +##+  ###+   ##+  +##  +#+",
	"                ##+",
	"                ##+",
	"                ##+",
	"",
	"",
	"            ##+                                                       ##+",
	"            ##+                                                 ++    ##+",
	"            ##+                                                 ##    ##+",
	"            ##+                                                 ##    ##+",
	"      +###+ ##++###     ####      ####     +###+    ####      +#####  ##++###     ####",
	"    +#####+ ########  +######+  +######+  ######  +######     +#####  ########  +######",
	"    ###     ###+ +##  ###  ###  ###  ###  ##      ##+  +#+     +##    ###+ +##  ##+  +#+",
	"    ##+     ##+  +##  ##+  +##  ##+  +##  ###+    ##+++##+     +##    ##+  +##  ##+++##+",
	"   +##      ##+  +## +##    ##++##    ##+  ####+ +#######+     +##    ##+  +## +#######+",
	"    ##+     ##+  +##  ##+  +##  ##+  +##     +##  ##           +##    ##+  +##  ##",
	"    ###     ##+  +##  ###  ###  ###  ###  +   ##+ ###          +##    ##+  +##  ###",
	"    +###### ##+  +##  +######+  +######+ +######  +######       ####  ##+  +##  +######",
	"     +####+ ##+  +##    ####      ####    +####     ####+       +###+ ##+  +##    ####+",
	"",
	"",
	"",
	"",
	"",
	"",
	"                                 ++                                    ++",
	"                                 ##                                    ##",
	"                                 ##                                    ##",
	"    ##++###     ####  +##+  ##++#####      ##++##   ####    ##+  +## +#####    ####",
	"    ########  +######  +## +## +#####      #####+ +######+  ##+  +## +#####  +######",
	"    ###  +##  ##+  +#+  ##+##   +##        ###+   ###  ###  ##+  +##  +##    ##+  +#+",
	"    ##+  +##  ##+++##+  +###+   +##        ###    ##+  +##  ##+  +##  +##    ##+++##+",
	"    ##+  +## +#######+   ###    +##        ##+   +##    ##+ ##+  +##  +##   +#######+",
	"    ##+  +##  ##        +###+   +##        ##+    ##+  +##  ##+  +##  +##    ##",
	"    ##+  +##  ###      +##+##   +##        ##+    ###  ###  ###  ###  +##    ###",
	"    ##+  +##  +######  ##+ ###   ####      ##+    +######+  +#######   ####  +######",
	"    ##+  +##    ####+ +##   ##+  +###+     ##+      ####     +##+ ##   +###+   ####+",
	"",
	"",
	"",
	"",
};
constexpr uint32_t ROUTE_PART = 3464;   // (8 of its bytes tell it from what else is in video RAM)
constexpr size_t ROUTE_N = 2048 + 64 * 64;
bool route_english(const std::vector<uint8_t> &was, std::vector<uint8_t> &out)
{
	auto ours = [](int bx, int by) { return bx < 52 && by >= 37; };   // (the picture's blocks; y up, as the texture's)
	bool used[256] = {};
	for (int by = 0; by < 64; by++)
		for (int bx = 0; bx < 64; bx++)
			if (!ours(bx, by)) used[was[2048 + twiddle(uint32_t(bx), uint32_t(by), 64)]] = true;
	out = was;
	std::map<std::array<uint16_t, 4>, uint8_t> codes;
	int next = 0;
	for (int by = 37; by < 64; by++)
		for (int bx = 0; bx < 52; bx++)
		{
			std::array<uint16_t, 4> b;
			for (int k = 0; k < 4; k++)
			{
				const char *row = ROUTE_ART[127 - (by * 2 + (k & 1))];
				const size_t x = size_t(bx * 2 + (k >> 1));
				const char c = x < strlen(row) ? row[x] : ' ';
				b[size_t(k)] = c == '#' ? 0xFFFF : c == '+' ? 0x7FFF : 0x0FFF;
			}
			auto it = codes.find(b);
			if (it == codes.end())
			{
				while (next < 256 && used[next]) next++;
				if (next >= 256) return false;
				memcpy(&out[size_t(next) * 8], b.data(), 8);
				it = codes.emplace(b, uint8_t(next++)).first;
			}
			out[2048 + twiddle(uint32_t(bx), uint32_t(by), 64)] = it->second;
		}
	return true;
}
// (it goes wherever the mode's loading has room, by the fighters and stage: 0xDDE800 for one pair, 0xE59000 for
// another. rc6 looked only at the first, so most saw it in Japanese (SuddenDeath, 16 Dec). Looked for on every 2 KB, an
// eighth of video RAM a field; it's loaded with the mode, well before the route screen)
void route_text(Board &board, Vf4ChallengeText::Route &t, bool on)
{
	constexpr uint32_t STEP = 0x800, EACH = 1024;
	const uint32_t spots = board.vram.size() < ROUTE_N ? 0 : uint32_t((board.vram.size() - ROUTE_N) / STEP) + 1;
	if (!spots) return;
	if (on)
	{
		for (uint32_t k = 0; k < EACH; k++)
		{
			if (t.next >= spots) t.next = 0;
			const uint32_t at = STEP * t.next++;
			const uint8_t *v = board.vram.data() + at;
			uint64_t w;
			memcpy(&w, v + ROUTE_PART, 8);
			if (uint32_t((w * 0x9E3779B97F4A7C15ull) >> 32) != 0x5F71CF5B) continue;
			uint64_t h = 0xCBF29CE484222325ull;
			for (size_t i = 0; i < ROUTE_N; i++) h = (h ^ v[i]) * 0x100000001B3ull;
			if (h != 0x7FC936117E83724Aull) continue;
			if (t.en.empty())
			{
				t.was.assign(v, v + ROUTE_N);
				if (!route_english(t.was, t.en)) t.en = t.was;
			}
			if (t.en == t.was) return;
			board.poke_vram(at, t.en.data(), ROUTE_N);
			if (std::find(t.at.begin(), t.at.end(), at) == t.at.end()) t.at.push_back(at);
			static const bool dbg = getenv("VF4_CHLG_DBG") != nullptr;
			if (dbg) fprintf(stderr, "route: in English at %x\n", at);
		}
	}
	else if (!t.en.empty())
	{
		for (uint32_t at : t.at)
			if (memcmp(board.vram.data() + at, t.en.data(), ROUTE_N) == 0) board.poke_vram(at, t.was.data(), ROUTE_N);
		t = {};
	}
}
} // namespace

void vf4_challenge_text(Board &board, Vf4ChallengeText &t, bool on)
{
	if (board.ram.size() < CHLG_TABLES[2].second) return;
	uint8_t *r = board.ram.data();
	mission_text(board, t.missions, on);
	route_text(board, t.route, on);
	auto clear = [&t] { auto m = std::move(t.missions); auto rt = std::move(t.route); t = Vf4ChallengeText(); t.missions = std::move(m), t.route = std::move(rt); };
	if (t.on)
		for (auto [at, ours] : t.ours)
		{
			uint32_t p;
			memcpy(&p, r + at, 4);
			if (p != ours) { if (([]() -> const char * { static const char *const v = getenv("VF4_CHLG_DBG"); return v; }())) fprintf(stderr, "chlg: reset seen\n"); clear(); break; }   // (a reset: the game's own back)
		}
	if (on && !t.on)
	{
		if (chlg_fnv(r + CHLG_A, CHLG_B - CHLG_A) != CHLG_FNV) { static int k; if (([]() -> const char * { static const char *const v = getenv("VF4_CHLG_DBG"); return v; }()) && !(k++ % 300)) fprintf(stderr, "chlg: fp %08x\n", chlg_fnv(r + CHLG_A, CHLG_B - CHLG_A)); return; }
		std::map<uint32_t, std::string> en;
		for (const ChlgLine &l : CHLG_EN) en[l.at] = l.en;
		if (([]() -> const char * { static const char *const v = getenv("VF4_CHLG_DBG"); return v; }())) for (const ChlgLine &l : CHLG_EN) { const size_t jn = strlen((const char *)r + l.at), n = strlen(l.en); fprintf(stderr, "chlg: width %x %zu/%zu%s %s\n", l.at, n, jn, n > jn ? " WIDER" : "", l.en); }   // (the half-width font: a byte each, so more bytes than the Japanese is wider on screen)
		auto start_of = [r](uint32_t a) { while (a > CHLG_A && r[a - 1]) a--; return a; };
		std::vector<std::pair<uint32_t, uint32_t>> ptrs;   // (place, target)
		std::set<uint32_t> starts;
		for (auto [a, b] : CHLG_TABLES)
			for (uint32_t i = a; i < b; i += 4)
			{
				uint32_t w;
				memcpy(&w, r + i, 4);
				const uint32_t o = w & 0xFFFFFF;
				if ((w >> 24) != 0x0C || o < CHLG_A || o >= CHLG_B || !en.count(o)) continue;
				ptrs.push_back({i, o});
				starts.insert(start_of(o));
			}
		if (ptrs.size() != CHLG_PTRS) return;   // (all of them: the tables loaded whole, not part way)
		std::vector<std::pair<uint32_t, uint32_t>> places;   // (where, room)
		for (uint32_t s : starts) places.push_back({s, uint32_t(strlen((const char *)r + s)) + 1});
		// (every pointer into a place written over must be to a line we have: else nothing)
		for (auto [a, b] : CHLG_TABLES)
			for (uint32_t i = a; i < b; i += 4)
			{
				uint32_t w;
				memcpy(&w, r + i, 4);
				const uint32_t o = w & 0xFFFFFF;
				if ((w >> 24) != 0x0C || en.count(o)) continue;
				for (auto [s, n] : places) if (o >= s && o < s + n) { if (([]() -> const char * { static const char *const v = getenv("VF4_CHLG_DBG"); return v; }())) fprintf(stderr, "chlg: stray %x -> %x\n", i, o); return; }
			}
		std::vector<std::string> own;
		for (auto &[a, s] : en)
		{
			bool ending = false;
			for (auto &[b, s2] : en) if (s2.size() > s.size() && s2.compare(s2.size() - s.size(), s.size(), s) == 0) { ending = true; break; }
			if (!ending) own.push_back(s);
		}
		std::sort(own.begin(), own.end()), own.erase(std::unique(own.begin(), own.end()), own.end());
		std::stable_sort(own.begin(), own.end(), [](const std::string &a, const std::string &b) { return a.size() > b.size(); });
		auto room = places;
		std::map<std::string, uint32_t> put;
		for (const std::string &s : own)
		{
			const uint32_t n = uint32_t(s.size()) + 1;
			std::pair<uint32_t, uint32_t> *best = nullptr;
			for (auto &pl : room) if (pl.second >= n && (!best || pl.second < best->second)) best = &pl;
			if (!best) { if (([]() -> const char * { static const char *const v = getenv("VF4_CHLG_DBG"); return v; }())) fprintf(stderr, "chlg: no room %s\n", s.c_str()); return; }
			put[s] = best->first, best->first += n, best->second -= n;
		}
		auto where_of = [&](const std::string &s) -> uint32_t {
			for (auto &[o, at] : put) if (o.size() >= s.size() && o.compare(o.size() - s.size(), s.size(), s) == 0) return at + uint32_t(o.size() - s.size());
			return 0;
		};
		t.places = places;
		t.saved.clear();
		for (auto [o, n] : places) t.saved.insert(t.saved.end(), r + o, r + o + n);
		for (auto [o, n] : places) { std::vector<uint8_t> z(n, 0); ram_set(board, o, z.data(), n); }
		for (auto &[s, at] : put) ram_set(board, at, s.c_str(), uint32_t(s.size()) + 1);
		t.ptrs.clear(), t.ours.clear();
		for (auto [i, o] : ptrs)
		{
			const uint32_t to = where_of(en[o]);
			if (!to) continue;
			uint32_t was;
			memcpy(&was, r + i, 4);
			const uint32_t p = 0x0C000000 | to;
			ram_set(board, i, &p, 4);
			t.ptrs.push_back({i, was}), t.ours.push_back({i, p});
		}
		t.on = true;
		if (([]() -> const char * { static const char *const v = getenv("VF4_CHLG_DBG"); return v; }())) fprintf(stderr, "chlg: on, %zu pointers\n", t.ptrs.size());
	}
	else if (!on && t.on)
	{
		size_t k = 0;
		for (auto [o, n] : t.places) ram_set(board, o, t.saved.data() + k, n), k += n;
		for (auto [i, p] : t.ptrs) ram_set(board, i, &p, 4);
		clear();
	}
}

} // namespace naomi2
