#include "vf4_netplay.h"
#include "looks.h"
#include "unlocks.h"
#include "../naomi2/naomi_eeprom.h"
#include "../naomi2/vf4_patch.h"
#include "../naomi2/vf4_settings.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace vf4net {

using naomi2::Board;

namespace {
constexpr uint32_t BLOB_MAGIC = 0x42344656;   // "VF4B"
constexpr size_t BLOB_BYTES = 8 + 128 + 32768 + 4;   // (and the host's clock at power-on, Aica::rtc_start)
constexpr int BOOT_MOST = 1800;               // fields: the boot's cap (as the player's)
}

std::vector<uint8_t> Adapter::make_blob(const Board &board, int shape, int dural, bool red_face, int stage_select, bool card_text, int card_lang, int ranking, int round_time,
                                        const uint8_t *eeprom, const uint8_t *sram, bool four3, const uint32_t *rtc)
{
	std::vector<uint8_t> b(BLOB_BYTES);
	if (four3) shape = naomi2::SHAPE_4_3;
	// flags: 1 wider than 4:3, 2 Cheats > Dural player 1, 0x100 player 2, 4 Game > Shun's red face off, 8 4:3 for both
	// (a room's rule: the guest's wider shape not taken), bits 4-7 the shape (shapes.h)
	const uint32_t head[2] = {BLOB_MAGIC, (shape != naomi2::SHAPE_4_3 ? 1u : 0u) | (dural & 1 ? 2u : 0u) | (dural & 2 ? 0x100u : 0u) | (red_face ? 0u : 4u) | (four3 ? 8u : 0u) |
	                                          uint32_t(shape & 15) << 4 | (card_text ? 0x200u : 0u) |
	                                          uint32_t(card_lang & 7) << 10 | uint32_t((2 - std::clamp(ranking, 0, 2)) & 3) << 13};   // (bits 13-14: 2 less the ranking matches' mode, 0 the game's own, as an older build sends)   // (0x200: Display > Card text on; bits 10-12 its language, vf4_card_text's: an older build sends 0, English)
	memcpy(b.data(), head, 8);
	memcpy(b.data() + 8, eeprom ? eeprom : board.maple.eeprom, 128);
	memcpy(b.data() + 8 + 128, sram ? sram : board.sram, 32768);
	memcpy(b.data() + 8 + 128 + 32768, rtc ? rtc : &board.aica.rtc_start, 4);
	// (the battery RAM's arcade settings as the match plays them: first to 3 rounds, as VF1-VF3's online matches (tests'
	// VF4_TEST_VS_ROUNDS=n, shorter matches for a run with many of them); a Rooms 2 room's stage rule (stage_select: 0 the
	// game's own next stage, Random; 1 Selective; -1 the host's own setting); a round's time (round_time: 30, 45 or 60 s,
	// a room's rule, else 45; 0 the host's own). The host's own record untouched)
	static const int test_rounds = getenv("VF4_TEST_VS_ROUNDS") ? std::clamp(atoi(getenv("VF4_TEST_VS_ROUNDS")), 1, 5) : 0;
	int v[naomi2::SETTING_COUNT];
	if (naomi2::vf4_settings_read(board, b.data() + 8 + 128, v))
	{
		v[naomi2::MATCH_VS] = test_rounds ? test_rounds : ONLINE_VS_ROUNDS;
		if (stage_select >= 0) v[naomi2::STAGE_SELECT] = stage_select ? 1 : 0;
		if (round_time > 0) v[naomi2::TIME_VS] = round_time <= 30 ? 0 : round_time >= 60 ? 2 : 1;   // (a versus round's clock)
		naomi2::vf4_settings_write(board, b.data() + 8 + 128, v);
	}
	return b;
}

bool in_select(const Board &board)
{
	naomi2::Vf4Screen s;
	if (naomi2::vf4_screen_read(board, s)) return s.screen == 1;
	// (the first VF4: its mode and phase bytes, the same numbers; since 16 Dec, rc7. Without, a room's winner there picked
	// their fighter again at each new challenger)
	uint32_t mode = 0, phase = 0;
	return naomi2::vf4_first_mode(board, mode, phase) && (mode == 2 || (mode == 3 && phase <= 4));
}

uint32_t select_phase(const Board &board)
{
	uint32_t mode = 0, phase = 0;
	if (naomi2::vf4_first_mode(board, mode, phase)) return mode == 2 ? phase : 255;
	return naomi2::vf4_fight_phase(board);
}

uint8_t joined(const Board &board)
{
	naomi2::Vf4Fight f;
	if (!naomi2::vf4_fight_read(board, f)) return 0;
	return uint8_t((f.human[0] ? 1 : 0) | (f.human[1] ? 2 : 0));
}

bool Score::bytes(const Board &board, uint8_t r[3])
{
	naomi2::Vf4Fight f;
	if (!naomi2::vf4_fight_read(board, f)) return false;
	// (the last match's, kept till the next one loads; and none before the game has a fight's phase at all: the boot's)
	const bool stale = in_select(board) || f.phase < 4 || f.phase > 15;
	for (int p = 0; p < 2; p++) r[p] = stale ? 0 : uint8_t(std::clamp(f.rounds[p], 0, 9));
	// (and the fight's phase over them, for feed's ending: bits 2-7)
	r[2] = uint8_t((f.human[0] ? 1 : 0) | (f.human[1] ? 2 : 0) | std::min<uint32_t>(f.phase, 63) << 2);
	return true;
}

void Score::frame(const Board &board)
{
	uint8_t r[3];
	if (bytes(board, r)) feed(r);
}

void Score::feed(const uint8_t r_in[3])
{
	// The arcade's end of a match (VF1-VF3's playing byte, VF3's fight mode 7): VF4 takes the loser out of the game at
	// the deciding KO, but its replay and the win poses play on after it, the fight's phases 12-15 (the round's end,
	// the match's), the loser's fighter still there. Held in through them, as VF1-VF3's are till their continue, after a
	// fight both were in: so a Rooms 2 seat lets the ending play out (Online::room2_win_sequence) before it changes
	const uint8_t phase = r_in[2] >> 2, human = r_in[2] & 3;
	{   // (VF4_TEST_PHASES=1: each change of the fight's phase or of who's in, and the feeds since the last)
		static const bool said = getenv("VF4_TEST_PHASES") != nullptr;
		static uint8_t was_in = 255;
		static unsigned feeds = 0;
		feeds++;
		if (said && r_in[2] != was_in) { fprintf(stderr, "score: phase %d, in %d, rounds %d-%d (%u feeds on)\n", phase, human, r_in[0], r_in[1], feeds); was_in = r_in[2]; feeds = 0; }
	}
	end15 = phase == 15 ? end15 + 1 : 0;
	const bool ending = phase >= 12 && phase <= 15 && !(phase == 15 && end15 > SHORT_END && short_end.load());
	if (human == 3) both_fight = phase >= 4 && phase <= 15;
	else if (!ending) both_fight = false;
	const uint8_t r[3] = {r_in[0], r_in[1], uint8_t(both_fight && ending ? 3 : human)};
	if (memcmp(r, now, 3) != 0) { memcpy(now, r, 3); held = 0; return; }
	if (++held != 30) return;   // (once, when it's held long enough)
	// (VF4 takes the loser out at the deciding KO, the same field the winner's round counts: that round's both were
	// playing just before it)
	const uint8_t was = playing;
	playing = r[2];
	for (int p = 0; p < 2; p++)
		if (r[p] == seen[p] + 1) {
			round_ends++;
			if (seen[0] + seen[1] == 0) versus = playing == 3 || was == 3;   // (the match's first round)
			if (playing != 3 && was != 3) versus = false;
			if (versus) rounds[p]++;
		}
	if (r[0] == 0 && r[1] == 0 && seen[0] + seen[1] > 0) {   // (the match over: whoever had more won it)
		if (versus && seen[0] != seen[1]) matches[seen[0] > seen[1] ? 0 : 1]++;
		versus = false;
	}
	seen[0] = r[0];
	seen[1] = r[1];
}

int select_width(const Board &board)
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (rom.size() < 0x138) return 8;
	if (memcmp(&rom[0x134], "BHX", 4) == 0) return 5;   // (Final Tuned)
	if (memcmp(&rom[0x134], "BDM", 4) == 0) return 7;   // (the first VF4)
	return 8;                                            // (Evolution)
}

bool select_cursor(const Board &board, int p, int &slot)
{
	uint32_t slots = 0, cursors = 0;
	if (!in_select(board) || select_phase(board) > 3 || !naomi2::vf4_select_at(board, slots, cursors)) return false;
	slot = board.ram[cursors + uint32_t(p)];
	// (Final Tuned: once picked, the cursor's byte stays where it was, so a picked player looked still to pick: the
	// winner's pick pressed again and again, "couldn't be picked" logged though it was, and presses after the pick
	// taken as the one picked with. Its select's word for each player, 1 while picking, 0 once picked, and 0 all
	// through a play-on's select for its winner, who doesn't pick (the arcade keeps their fighter): found comparing a
	// pick's RAM with none's, and a second select's, 9 Dec)
	if (board.cart.rom.size() >= 0x138 && memcmp(&board.cart.rom[0x134], "BHX", 4) == 0) {
		uint32_t picking;
		memcpy(&picking, &board.ram[0x29928C + 4 * uint32_t(p)], 4);
		if (picking == 0) return false;
	}
	// (the first VF4 the same: its word 0x40 before its list of slots, on the disc and the cart; found comparing its
	// memory through each player's pick, 16 Dec)
	if (board.cart.rom.size() >= 0x138 && memcmp(&board.cart.rom[0x134], "BDM", 4) == 0) {
		uint32_t picking;
		memcpy(&picking, &board.ram[slots - 0x40 + 4 * uint32_t(p)], 4);
		if (picking == 0) return false;
	}
	return slot < 3 * select_width(board);
}

int rounds_to_win(const Board &board)
{
	int v[naomi2::SETTING_COUNT];
	return naomi2::vf4_settings_read(board, v) ? v[naomi2::MATCH_VS] : 0;
}

int round_time(const Board &board)
{
	int v[naomi2::SETTING_COUNT];
	return naomi2::vf4_settings_read(board, v) ? 30 + 15 * v[naomi2::TIME_VS] : 0;
}

bool Adapter::game_loaded() const
{
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (rom.size() < 0x36C) return false;
	uint32_t off, ram, len;
	memcpy(&off, &rom[0x360], 4);
	memcpy(&ram, &rom[0x364], 4);
	memcpy(&len, &rom[0x368], 4);
	off &= 0x1FFFFFFF;
	ram &= 0x1FFFFFF;
	const uint32_t n = std::min<uint32_t>(256, len);
	return off + n <= rom.size() && ram + n <= board.ram.size() && memcmp(&board.ram[ram], &rom[off], n) == 0;
}

// A card's rank from its points, and whether one more win against a person takes it up (card_of's, vf4play.cpp)
static void rank_card(naomi2::Vf4CardFighter &f)
{
	f.level = unlocks::rank_of(f.points);
	f.promote = unlocks::rank_of(f.points + 2) > f.level;
}

void Adapter::count_match_end()
{
	// (as unlocks::Watch: who's at the keys, as whom, at the first round's Ready; the match decided at phase 15. The
	// cards were made once from the handshake's records, so without this they showed those all session)
	naomi2::Vf4Fight f;
	if (!naomi2::vf4_fight_read(board, f)) return;
	if (f.phase == 9 && f.rounds[0] == 0 && f.rounds[1] == 0)
	{
		end_in = f.human[0] || f.human[1];
		for (int p = 0; p < 2; p++) end_who[p] = int8_t(f.human[p] ? f.fighter[p] : -1);
	}
	end_ranked = end_ranked || naomi2::vf4_ranking_now(board);
	const bool ended = f.phase == 15 && end_phase != 15 && end_in;
	end_phase = uint8_t(f.phase);
	if (!ended) return;
	end_in = false;
	const bool ranked = ranking >= 2 || end_ranked, two = end_who[0] >= 0 && end_who[1] >= 0;   // (as the player's own progress is scored: vf4play.cpp's net_ranked)
	end_ranked = false;
	if (f.rounds[0] == f.rounds[1]) return;   // (a draw)
	const int winner = f.rounds[0] > f.rounds[1] ? 0 : 1;
	for (int p = 0; p < 2; p++)
		if (cards[p].on && end_who[p] >= 0 && end_who[p] < naomi2::VF4_FIGHTERS && end_who[p] != 13)   // (13: Dural)
		{
			naomi2::Vf4CardFighter &cf = cards[p].fighters[size_t(end_who[p])];
			if (two) (winner == p ? cf.wins : cf.losses)++;   // (the record: against people. The winner's matches against the computer while the other's away aren't in it, as the profile's own count)
			if (cf.points >= 0)   // (and the rank: the same rule as the profile's own)
			{
				cf.points = unlocks::points_after(cf.points, winner == p, two, ranked);
				rank_card(cf);
			}
		}
}

// A Rooms 2 room's run of wins in the fight, 10 Dec (as VF3's over the holder's bar, here the game's own): each match
// is a session of its own from power-on, so Final Tuned's CHAMPION n WIN(S) started from nothing every time. Its
// count (0x2925DC) and the champion's side (0x2925D4: 0 player 1, 1 player 2, whoever pressed Start first), found
// comparing RAM through a run of wins and checked by setting them. Put in at the first round's Ready of a versus
// fight whose count is still 0: from the game's RAM alone, so a rollback replays it alike; the game counts on from it
void Adapter::champion_patch()
{
	if (champ_side < 0 || champ_wins <= 0 || champ_done) return;
	const std::vector<uint8_t> &rom = board.cart.rom;
	if (rom.size() < 0x138 || memcmp(&rom[0x134], "BHX", 4) != 0) return;   // (Final Tuned's)
	naomi2::Vf4Fight f;
	if (!naomi2::vf4_fight_read(board, f)) return;
	if (f.phase != 9 || f.rounds[0] != 0 || f.rounds[1] != 0 || !f.human[0] || !f.human[1]) return;
	uint32_t n;
	memcpy(&n, board.ram.data() + 0x2925DC, 4);
	champ_done = 1;   // (the session's first versus only: a play-on's next is the game's own count, never put in again)
	if (n != 0) return;
	const uint32_t side = uint32_t(champ_side & 1), wins = uint32_t(std::min(champ_wins, 9999));
	// (through the recompiler's watch, as every patch's (vf4_patch.cpp's ram_set): a raw write left the page out of
	// an incremental save, a rollback over it putting the old bytes back on one side only)
	auto set = [&](uint32_t off, uint32_t v) {
		if (memcmp(board.ram.data() + off, &v, 4) == 0) return;
		memcpy(board.ram.data() + off, &v, 4);
		if (board.cpu.rec) board.cpu.rec->code_written(off, 4);
	};
	set(0x2925D4, side);
	set(0x2925DC, wins);
}

bool Adapter::field_patches()
{
	const bool ws = naomi2::vf4_shape_patch(board, shape);
	naomi2::vf4_network_patch(board);
	naomi2::vf4_card_patch(board);
	naomi2::vf4_region_patch(board);
	naomi2::vf4_red_face_patch(board, red_face);
	naomi2::vf4_detail_patch(board, false);   // (Background detail: always Full online, the same code on both)
	// (the boot: the blob's alone, the players' own from frame 0 (boot_key); but for the card readers, which the game
	// takes as it starts: in use when the match has a card (known on both sides before the boot: peer_extra, a watcher's
	// blob), out of use when it has none, whatever the host's save says: no empty card frames on the select then)
	// (VF4_TEST_NO_BOOT_CARDS=1: neither, rc2's fault put back, for the tests that must catch it)
	static const bool no_boot_cards = getenv("VF4_TEST_NO_BOOT_CARDS") != nullptr;
	if (in_boot) { if (no_boot_cards) return ws; if (cards_on) naomi2::vf4_cards_boot_patch(board); else naomi2::vf4_cards_none_patch(board); return ws; }
	champion_patch();   // (a room's run of wins: the host's blob's)
	// (tests: VF4_TEST_STAGE=N, the fight's stage by vf4_stages' numbers, given to both sides alike)
	if (static const char *const st = getenv("VF4_TEST_STAGE"); st) test_stage = atoi(st);
	if (test_stage >= 0)
		if (const uint32_t at = naomi2::vf4_stage_at(board))
		{
			const int32_t v = test_stage;
			memcpy(&board.ram[at], &v, 4);
		}
	if (!cards_on) naomi2::vf4_cards_none_patch(board);   // (no card in the match: no empty card frames on the select)
	if (cards_on) count_match_end();
	if (cards_on) naomi2::vf4_cards_patch(board, cards, card_text, !after_rc10);   // (the two players' cards, as each sent them)
	if (cards_on) naomi2::vf4_ranking_patch(board, ranking);   // (the room's ranking matches)
	if (cards_on) naomi2::vf4_card_text(board, text_state, card_text, frame, card_lang);   // (the host's Card text and its language, timed by the match's frame)
	// Game > Customize: player 1 the host's looks, player 2 the guest's (nothing set on either side: the code as made)
	const auto &p1 = looks_of[0], &p2 = looks_of[1];   // (as the extras say: set_players)
	bool any = false;
	for (int f = 0; f < naomi2::VF4_FIGHTERS; f++) any = any || !(p1[size_t(f)] == naomi2::Vf4Look{}) || !(p2[size_t(f)] == naomi2::Vf4Look{});
	naomi2::vf4_custom_patch(board, any ? p1.data() : nullptr, false, any ? p2.data() : nullptr, true, after_rc10);   // (own colours the same on both)
	return ws;
}

namespace {
constexpr size_t EXTRA_MOST = 255;   // (what an older build reads of it: a string of 255 on the wire; the looks and records within it)
constexpr size_t EXTRA_LONG = size_t(vfnet::MAX_EXTRA);   // (the card's after, to this)
// (a card's text in an item: , | % ~ as %XX)
std::string esc(const std::string &t)
{
	std::string o;
	for (char c : t)
		if (c == ',' || c == '|' || c == '%' || c == '~' || uint8_t(c) < 32 || uint8_t(c) > 126) { char b[4]; snprintf(b, sizeof b, "%%%02X", uint8_t(c)); o += b; }
		else o += c;
	return o;
}
std::string unesc(const std::string &t)
{
	std::string o;
	for (size_t i = 0; i < t.size(); i++)
		if (t[i] == '%' && i + 2 < t.size()) { o += char(strtol(t.substr(i + 1, 2).c_str(), nullptr, 16)); i += 2; }
		else o += t[i];
	return o;
}
// (what another side sent, unescaped, as text to show: control bytes out, and any byte not part of a whole UTF-8
// letter (a made-up extra's %XX can be anything: a line's end in the log, a NUL, half a letter in the panels))
std::string shown_text(const std::string &t)
{
	std::string o;
	for (size_t i = 0; i < t.size();)
	{
		const unsigned char c = static_cast<unsigned char>(t[i]);
		const size_t n = c < 0x80 ? 1 : c >= 0xC2 && c <= 0xDF ? 2 : (c & 0xF0) == 0xE0 ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
		bool whole = n > 0 && i + n <= t.size() && !(n == 1 && (c < 0x20 || c == 0x7F));
		for (size_t k = 1; k < n && whole; k++) whole = (static_cast<unsigned char>(t[i + k]) & 0xC0) == 0x80;
		if (!whole) { i++; continue; }
		o.append(t, i, n);
		i += n;
	}
	return o;
}
std::string base36(int v)
{
	static const char D[] = "0123456789abcdefghijklmnopqrstuvwxyz";
	std::string s;
	v = std::clamp(v, 0, 36 * 36 * 36 * 36 * 36 - 1);   // (5 letters at most: never the 14 or 18 of a look's code)
	do { s.insert(s.begin(), D[v % 36]); v /= 36; } while (v);
	return s;
}
// (at most n bytes, cut at a whole UTF-8 letter)
std::string utf8_cut(const std::string &s, size_t n)
{
	if (s.size() <= n) return s;
	while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) n--;
	return s.substr(0, n);
}
int digit36(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'z' ? c - 'a' + 10 : -1; }
bool read36(const std::string &s, int &v)
{
	if (s.empty() || s.size() > 5) return false;   // (base36 writes 5 at most; 6 could pass an int's top, from a made-up extra)
	v = 0;
	for (char c : s) { const int d = digit36(c); if (d < 0) return false; v = v * 36 + d; }
	return true;
}
} // namespace

std::string Adapter::encode(const std::string &profile, const Looks &looks, const Records &records, int shape, const naomi2::Vf4Card *card)
{
	std::string s;
	// (the profile's name whole, kana too: UTF-8, cut at a whole letter, 48 bytes at most as the other side keeps;
	// escaped as a card's text is, %XX: the session passes plain ASCII only)
	{
		std::string p;
		for (char c : utf8_cut(profile, 48))
			if (uint8_t(c) >= 32 && uint8_t(c) != 127) p += c;
		s += esc(p);
	}
	s += '|';
	bool first = true;
	if (shape >= 0 && shape < 36) s += "!" + base36(shape), first = false;   // (the picture shape chosen: both play it only if both chose it)
	for (int f = 0; f < naomi2::VF4_FIGHTERS; f++)
	{
		if (looks[size_t(f)] == naomi2::Vf4Look{}) continue;
		std::string code = looks::share_code(f, looks[size_t(f)]);
		code.erase(std::remove(code.begin(), code.end(), '-'), code.end());
		if (!first) s += ',';
		s += code;
		first = false;
	}
	// ("#~": this build writes a card's name as typed (names_of); "#!": this profile's progress edited (unlocks.h): an
	// older build reads each as a record it can't read, and skips it)
	s += first ? "#~" : ",#~";
	first = false;
	for (const Record &r : records)
		if (r.edited) { s += first ? "#!" : ",#!"; first = false; break; }
	for (int f = 0; f < naomi2::VF4_FIGHTERS && f < 36; f++)
	{
		const Record &r = records[size_t(f)];
		if (r.rank < 0 || r.rank >= 36 || (r.rank == 0 && r.wins + r.losses <= 0 && r.points <= 0)) continue;   // (none, or 10th kyu 0-0 with no points: what the other side shows without one. A rank with 0-0 is sent: the computer's kyu ranks, vf4-online-36; and 10th kyu with a point of the computer's, or the card's rank stood still all session)
		const std::string e = (first ? "#" : ",#") + base36(f) + base36(r.rank) + base36(r.wins) + "." + base36(r.losses) + (r.points >= 0 ? "." + base36(r.points) : "");
		// (what doesn't fit: shown as 10th kyu 0-0. To the long extra's end, room kept for "~1": every build of this
		// version reads it whole, and a profile's name of kana, escaped, takes up to 144 of the first 255)
		if (s.size() + e.size() > EXTRA_LONG - 8 - 3) break;
		s += e;
		first = false;
	}
	// past here only a build that reads it all: "~1", then the card
	auto add = [&](const std::string &e) {
		if (s.size() + 1 + e.size() > EXTRA_LONG - 11) return;   // (room kept for own_extra's ",^x,&1,&2" after: cut off past the session's 900 they were lost, code review 10 Dec)
		s += (first ? "" : ",") + e;
		first = false;
	};
	add("~1");
	if (card && card->on)
	{
		add("@e" + base36(std::clamp(card->emblem, 0, 174)));
		add("@s" + base36(std::clamp(card->title_show + 2, 0, 8)) + (card->follow ? "1" : "0"));
		// ("@f": the card's own fighter, as its owner's card is made offline (card_of). The records can't say it for a
		// player who's only met the computer: all 0-0 against people, and the card was Akira's, the select held there
		// with Card style on one fighter. vf4-online-36)
		if (card->fighter >= 0 && card->fighter < naomi2::VF4_FIGHTERS && card->fighter < 36 && card->fighter != 13) add("@f" + base36(card->fighter));
		int promote = 0;
		for (int f = 0; f < naomi2::VF4_FIGHTERS; f++) if (card->fighters[size_t(f)].promote) promote |= 1 << f;
		add("@p" + base36(promote));
		if (!card->name.empty()) add("@n" + esc(clean_words(utf8_cut(card->name, 64))));   // (as typed, kana too: an older build keeps its first 20 bytes, upper case, spaces for kana)
		if (!card->team.empty()) add("@t" + esc(clean_words(utf8_cut(card->team, 64))));
		if (!card->comment.empty()) add("@c" + esc(clean_words(utf8_cut(card->comment, 72))));
		for (int f = 0; f < naomi2::VF4_FIGHTERS && f < 36; f++)   // (titles: each kind's level, and the ninth)
		{
			const naomi2::Vf4CardTitles &t = card->titles[size_t(f)];
			bool any = t.god;
			for (int i = 0; i < 8; i++) any = any || t.level[i];
			if (!any) continue;
			std::string e = "@l" + base36(f);
			for (int i = 0; i < 8; i++) e += char('0' + std::min<int>(t.level[i], 9));
			e += t.god ? '1' : '0';
			add(e);
		}
	}
	// then the looks' own colours (what doesn't fit left off, alike on both sides) (hair, eyes, the four parts: 0x01RRGGBB), "*" fighter, part, six hex digits
	for (int f = 0; f < naomi2::VF4_FIGHTERS && f < 36; f++)
	{
		const naomi2::Vf4Look &l = looks[size_t(f)];
		const uint32_t v[6] = {l.hair_rgb, l.eye_rgb, l.rgb[0], l.rgb[1], l.rgb[2], l.rgb[3]};
		for (int k = 0; k < 6; k++)
			if (v[k]) { char b[8]; snprintf(b, sizeof b, "%06x", unsigned(v[k] & 0xFFFFFF)); add("*" + base36(f) + char('0' + k) + b); }
	}
	// then costume B's own dressing, 3 Dec: "%" and its share code (items, colours, hair, eyes), then its own colours as
	// "*" with parts 6-11
	for (int f = 0; f < naomi2::VF4_FIGHTERS && f < 36; f++)
	{
		const naomi2::Vf4Look &l = looks[size_t(f)];
		if (!l.b_own) continue;
		std::string code = looks::share_code(f, l.as_costume(1));
		code.erase(std::remove(code.begin(), code.end(), '-'), code.end());
		add("%" + code);
		const uint32_t v[6] = {l.b.hair_rgb, l.b.eye_rgb, l.b.rgb[0], l.b.rgb[1], l.b.rgb[2], l.b.rgb[3]};
		for (int k = 0; k < 6; k++)
			if (v[k]) { char b[8]; snprintf(b, sizeof b, "%06x", unsigned(v[k] & 0xFFFFFF)); add("*" + base36(f) + char('6' + k) + b); }
	}
	return s;
}

bool Adapter::decode(const std::string &extra, std::string &profile, Looks &looks, Records *records, int *shape, naomi2::Vf4Card *card,
                     bool *long_ok, bool colours)
{
	std::vector<std::pair<int, std::pair<int, uint32_t>>> own;   // (the own colours: after the codes, which set the looks)
	std::vector<std::pair<int, naomi2::Vf4Look>> costume_b;      // (costume B's own dressings: after them too)
	looks = {};
	profile.clear();
	if (shape) *shape = -1;
	if (card) *card = {}, card->fighter = -1;   // (-1: its own fighter not sent: set_players picks one)
	if (long_ok) *long_ok = false;
	// (every fighter at 10th kyu 0-0 unless sent; Dural's never is: no progress of hers)
	if (records) for (Record &r : *records) r = {0, 0, 0, false, 0};
	bool edited = false;
	const size_t bar = extra.find('|');
	if (bar == std::string::npos) return extra.empty();
	profile = shown_text(unesc(extra.substr(0, bar)));
	// (a name of 12 letters at most, as the menu makes them: 48 bytes holds any 12, cut at a whole UTF-8 letter; a
	// made-up extra's longer one stretched the card panels)
	if (profile.size() > looks::MAX_NAME * 4)
	{
		size_t n = looks::MAX_NAME * 4;
		while (n > 0 && (static_cast<unsigned char>(profile[n]) & 0xC0) == 0x80) n--;
		profile.resize(n);
	}
	bool ok = true;
	for (size_t at = bar + 1; at < extra.size();)
	{
		size_t end = extra.find(',', at);
		if (end == std::string::npos) end = extra.size();
		const std::string item = extra.substr(at, end - at);
		at = end + 1;
		if (item == "~1") { if (long_ok) *long_ok = true; continue; }
		if (item.size() == 9 && item[0] == '*')   // (an own colour)
		{
			const int f = digit36(item[1]), k = item[2] - '0';
			char *end = nullptr;
			const unsigned long v = strtoul(item.c_str() + 3, &end, 16);   // (in item itself: `end` is read below)
			if (colours && f >= 0 && f < naomi2::VF4_FIGHTERS && k >= 0 && k < 12 && end && !*end) own.push_back({f, {k, 0x01000000u | uint32_t(v)}});
			continue;
		}
		if (item.size() >= 2 && item[0] == '%')   // (a costume B's own dressing: after the A codes it goes with)
		{
			int fb = -1;
			naomi2::Vf4Look lb;
			if (looks::read_code(item.substr(1), fb, lb)) costume_b.push_back({fb, lb});
			else ok = false;
			continue;
		}
		if (item.size() >= 2 && item[0] == '@')   // (the card)
		{
			if (!card) continue;
			card->on = true;
			const std::string v = item.substr(2);
			int n = 0;
			switch (item[1])
			{
			case 'e': if (read36(v, n)) card->emblem = std::clamp(n, 0, 174); break;
			case 's': if (v.size() == 2 && digit36(v[0]) >= 0) card->title_show = std::clamp(digit36(v[0]), 0, 8) - 2, card->follow = v[1] == '1'; break;
			case 'f': if (v.size() == 1 && (n = digit36(v[0])) >= 0 && n < naomi2::VF4_FIGHTERS && n != 13) card->fighter = n; break;
			case 'p': if (read36(v, n)) for (int f = 0; f < naomi2::VF4_FIGHTERS; f++) card->fighters[size_t(f)].promote = (n >> f) & 1; break;
			case 'n': card->name = utf8_cut(unesc(v), 64); break;
			case 't': card->team = utf8_cut(unesc(v), 64); break;
			case 'c': card->comment = utf8_cut(unesc(v), 72); break;
			case 'l':
				if (v.size() == 10 && (n = digit36(v[0])) >= 0 && n < naomi2::VF4_FIGHTERS)
				{
					naomi2::Vf4CardTitles &t = card->titles[size_t(n)];
					for (int i = 0; i < 8; i++) t.level[i] = uint8_t(std::clamp(v[size_t(1 + i)] - '0', 0, 7));
					t.god = v[9] == '1';
				}
				break;
			}
			continue;
		}
		if (item.size() == 2 && item[0] == '^') continue;   // (Display > Card text: peer_extra's)
		if (item == "&1" || item == "&2") continue;   // (a room's run of wins: host_blob_for's; after_rc10_of's)
		if (item.size() == 2 && item[0] == '!')   // (the picture shape)
		{
			if (shape) *shape = digit36(item[1]);
			continue;
		}
		if (item == "#~") continue;   // (names_of's)
		if (item == "#!")   // (the other side's progress edited: every record of its shown so)
		{
			if (records) edited = true;
			continue;
		}
		if (!item.empty() && item[0] == '#')   // (a fighter's record)
		{
			const size_t dot = item.find('.'), dot2 = dot == std::string::npos ? dot : item.find('.', dot + 1);   // (dot2: the rank points after it, vf4-online-34)
			int f, r, w, l, pt = -1;
			if (dot2 != std::string::npos && !read36(item.substr(dot2 + 1), pt)) pt = -1;
			if (records && dot != std::string::npos && dot >= 4 && (f = digit36(item[1])) >= 0 && f < naomi2::VF4_FIGHTERS &&
			    (r = digit36(item[2])) >= 0 && read36(item.substr(3, dot - 3), w) && read36(item.substr(dot + 1, dot2 == std::string::npos ? dot2 : dot2 - dot - 1), l))
				(*records)[size_t(f)] = {std::min(r, unlocks::RANKS - 1), std::min(w, 999999), std::min(l, 999999), !unlocks::plausible(r, w),
				                                (pt >= 0 && unlocks::plausible_points(pt, w) && unlocks::rank_of(pt) == r) ? pt : -1};   // (a rank past the ladder's top: its top; a record a win rate's x100 can't overflow; one no play could make: edited)
			continue;
		}
		int f = -1;
		naomi2::Vf4Look lk;
		if (looks::read_code(item, f, lk)) looks[size_t(f)] = lk;
		else ok = false;   // (a code this build can't read: that fighter dressed as made, on both sides alike)
	}
	if (records && edited) for (Record &r : *records) r.edited = true, r.points = -1;
	for (const auto &[f, lb] : costume_b)
		if (f >= 0 && f < naomi2::VF4_FIGHTERS) looks[size_t(f)].set_costume(1, lb);
	for (const auto &[f, kv] : own)
	{
		naomi2::Vf4Look &l = looks[size_t(f)];
		const auto [k, v] = kv;
		if (k >= 6 && !l.b_own) continue;   // (a costume B's colour without its dressing: as an older side reads it, none)
		if (k == 0) l.hair_rgb = v; else if (k == 1) l.eye_rgb = v; else if (k < 6) l.rgb[k - 2] = v;
		else if (k == 6) l.b.hair_rgb = v; else if (k == 7) l.b.eye_rgb = v; else l.b.rgb[k - 8] = v;
	}
	return ok;
}

// (Display > Card text from an extra: "^0" off, "^n" on in language n-1; -1 none sent)
int Adapter::text_of(const std::string &extra)
{
	const size_t bar = extra.find('|');
	if (bar == std::string::npos) return -1;
	for (size_t at = extra.find('^', bar); at != std::string::npos && at + 1 < extra.size(); at = extra.find('^', at + 1))
		if (extra[at - 1] == '|' || extra[at - 1] == ',') return digit36(extra[at + 1]);
	return -1;
}
// The host's blob with the match's Card text, 2 Dec (it followed the host, switching match to match): the two
// players' language when they share one (two Japanese menus: the game's own text), else English. The guest and
// watchers read it there
void Adapter::host_blob_for(const std::string &extra, std::vector<uint8_t> &blob)
{
	const int guest = text_of(extra), host = own_card_text ? 1 + own_card_lang : 0;
	if (blob.size() < 8) return;
	uint32_t h1;
	memcpy(&h1, blob.data() + 4, 4);
	if (guest >= 0)
	{
		// (30, 12 Dec: none is a Japanese menu's, the game's own text: both the same, that; else English. Before, none
		// was the setting off and gave way to the other's)
		const int t = guest == host ? host : 1;
		h1 = (h1 & ~(0x200u | 7u << 10)) | (t > 0 ? 0x200u : 0u) | uint32_t(t > 0 ? (t - 1) & 7 : 0) << 10;
	}
	// (10 Dec: and a room's run of wins, bit 15 on, bit 16 its side, bits 17-30 the run: only for a guest whose build
	// puts it in too, "&1" in its extra; with an older one the match plays as before, on both sides alike)
	h1 &= ~(0xFFFFu << 15);
	if (champ_of(extra) && own_champ_side >= 0 && own_champ_wins > 0)
		h1 |= 1u << 15 | uint32_t(own_champ_side & 1) << 16 | uint32_t(std::min(own_champ_wins, 9999)) << 17;
	// (10 Dec: the shape played the wider of the two, so each player sees their own, the narrower one the middle of it
	// (vf4play's match_view): the guest's in the blob when it's wider (the shapes go 4:3, 16:10, 16:9, 21:9). Any
	// build's begin plays a blob's shape wider than 4:3 as it is. Each side its own shape can't be: docs/SHAPE-ONLINE.md.
	// Not in a room that plays in 4:3, bit 3)
	if (!(h1 & 8))
	{
		std::string p;
		Looks l;
		int g = -1;
		decode(extra, p, l, nullptr, &g);
		if (g > int(h1 >> 4 & 15) && g < naomi2::SHAPE_COUNT) h1 = (h1 & ~(1u | 0xF0u)) | 1u | uint32_t(g) << 4;
	}
	memcpy(blob.data() + 4, &h1, 4);
}
// The cards' swear filter, 10 Dec (shang's ask: comments said over the bottom bar to everyone watching). Each word
// (letters between spaces) looked at as typed to get past one: upper case, 0 1 3 4 5 7 8 @ $ ! + as the letters
// they stand for, dots and dashes in it dropped, a letter held down taken once. Starred out whole when it holds one
// of the first list anywhere, or is one of the second (short ones, kept to whole words: "class", "grape")
std::string Adapter::clean_words(const std::string &text)
{
	static const char *const ANY[] = {"fuck", "fck", "phuck", "shit", "cunt", "niger", "niga", "nigr", "fagot", "faget", "retard",
	                                  "whore", "slut", "bitch", "biatch", "pusy", "wanker", "twat", "dildo", "penis", "vagina", "ashole",
	                                  "bastard", "cocksuck", "motherf", "jizz"};
	static const char *const WHOLE[] = {"as", "ass", "arse", "fuk", "wank", "kys", "dick", "dik", "cock", "cok", "cum", "rape", "raped", "rapist", "spic", "chink",
	                                    "kike", "trany", "tranny", "fag", "fags", "nig", "nigs", "porn", "tits", "tit", "piss", "stfu", "hoe",
	                                    "hoes", "coon", "gook", "dyke", "nazi", "anal", "anus", "boob", "boobs", "puss"};
	auto letter = [](char ch) -> char {
		switch (ch)
		{
		case '0': return 'o';
		case '1': case '!': return 'i';
		case '3': return 'e';
		case '4': case '@': return 'a';
		case '5': case '$': return 's';
		case '7': case '+': return 't';
		case '8': return 'b';
		default: return ch >= 'A' && ch <= 'Z' ? char(ch - 'A' + 'a') : ch >= 'a' && ch <= 'z' ? ch : 0;
		}
	};
	std::string out = text;
	for (size_t at = 0; at < out.size();)
	{
		if (out[at] == ' ') { at++; continue; }
		size_t end = at;
		while (end < out.size() && out[end] != ' ') end++;
		std::string w, held;   // (the word as letters; and with a letter held down taken once)
		for (size_t i = at; i < end; i++)
			if (const char c = letter(out[i])) { w += c; if (held.empty() || held.back() != c) held += c; }
		// (harmless words a root is inside, taken out first (10 Dec, a review's list): a Japanese name's -shita
		// (Yamashita, Matsushita, Kinoshita, Morishita), shiitake, shinigami, saltwater, Scunthorpe; and "cook", whose
		// held-down "cok" is a whole word below. As specific as can be: "shitass" still starred)
		static const char *const SAFE[] = {"ashita", "ushita", "oshita", "ishita", "eshita", "shiitak", "shitak", "nigami", "twater", "scunth"};
		static const char *const SAFE_WHOLE[] = {"cook", "cooks", "cooky", "cookie", "cookies"};
		auto unsafe = [&](std::string s) {
			for (const char *f : SAFE)
				for (size_t k = s.find(f); k != std::string::npos; k = s.find(f, k + 1)) for (size_t j = 0; f[j]; j++) s[k + j] = '_';
			return s;
		};
		const std::string ws = unsafe(w), hs = unsafe(held);
		bool bad = false;
		for (const char *b : ANY) bad = bad || hs.find(b) != std::string::npos || ws.find(b) != std::string::npos;
		bool safe_whole = false;
		for (const char *s : SAFE_WHOLE) safe_whole = safe_whole || w == s;
		for (const char *b : WHOLE) bad = bad || (w == b && w != "as") || (held == b && w != "as" && !safe_whole);   // ("as" only as "ass" held down)
		// (and each part between signs a word can be joined with (_ [ ] ( ) and the like, as card names have them: not
		// the dots and dashes dropped above): "nice_ass" a whole "ass" in it)
		for (size_t i = at; i < end && !bad;)
		{
			while (i < end && !letter(out[i]) && out[i] != '.' && out[i] != '-') i++;
			std::string pw, ph;
			for (; i < end && (letter(out[i]) || out[i] == '.' || out[i] == '-'); i++)
				if (const char c = letter(out[i])) { pw += c; if (ph.empty() || ph.back() != c) ph += c; }
			if (pw.empty() || pw == w) continue;
			bool part_safe = false;
			for (const char *sw : SAFE_WHOLE) part_safe = part_safe || pw == sw;
			for (const char *bw : WHOLE) bad = bad || (pw == bw && pw != "as") || (ph == bw && pw != "as" && !part_safe);
		}
		if (bad)
			for (size_t i = at; i < end; i++) out[i] = '*';
		at = end;
	}
	return out;
}

// (whether an extra has this item, whole, among those after its name)
static bool has_item(const std::string &extra, const char *item)
{
	const size_t bar = extra.find('|'), n = strlen(item);
	if (bar == std::string::npos) return false;
	for (size_t at = extra.find(item, bar); at != std::string::npos; at = extra.find(item, at + 1))
		if ((extra[at - 1] == '|' || extra[at - 1] == ',') && (at + n == extra.size() || extra[at + n] == ',')) return true;
	return false;
}
// ("&1" in an extra: its build puts a room's run of wins in the fight, and stars out swear words: clean_words)
bool Adapter::champ_of(const std::string &extra) { return has_item(extra, "&1"); }
bool Adapter::names_of(const std::string &extra) { return has_item(extra, "#~"); }
bool Adapter::after_rc10_of(const std::string &extra) { return has_item(extra, "&2"); }
std::string Adapter::own_extra() const
{
	// (and Display > Card text: "^0" off, "^1".. on in that language; the match's worked out from both, not the host's)
	std::string e = encode(own_profile, own_looks, own_records, own_shape, &own_card);
	if (const char *t = getenv("VF4_TEST_EXTRA")) e = t;   // (tests: a player's own as a log has it, its looks and card as theirs)
	e += (e.back() == '|' ? "" : ",") + std::string("^") + base36(own_card_text ? 1 + std::clamp(own_card_lang, 0, 30) : 0);
	e += ",&1";   // (10 Dec: a room's run of wins put in the fight: host_blob_for)
	static const bool old = getenv("VF4_TEST_AS_RC10") != nullptr;   // (tests: an rc10, without it)
	if (!old) e += ",&2";   // (22 Dec: what came after rc10, after_rc10. An rc10 skips it, a code it can't read)
	return e;
}

void Adapter::peer_extra(const std::string &extra)
{
	decode(extra, peer_profile, peer_looks, &peer_records, &peer_shape, &peer_card, &peer_long);
	if (peer_card.fighter < 0) peer_card.fighter = 0;
	peer_profile = clean_words(peer_profile);   // (the name over the panels: this side's own, nothing of the match's)
	peer_text = text_of(extra);
	// (this side's own as the other side reads them: through the same code, so both dress the same; an older build
	// keeps 320 letters of it)
	std::string mine = sent_extra.empty() ? own_extra() : sent_extra;   // (as sent: settings changed since aren't what the other side got)
	if (!peer_long && mine.size() > EXTRA_MOST) mine.resize(EXTRA_MOST);
	std::string theirs = extra;
	if (theirs.size() > EXTRA_LONG) theirs.resize(EXTRA_LONG);
	watching = false;
	if (is_host) set_players(mine, theirs, peer_long);
	else set_players(theirs, mine, peer_long);
}

void Adapter::set_players(const std::string &e1, const std::string &e2, bool long_ok)
{
	extras[0] = e1, extras[1] = e2;
	// the match's two cards, made alike on both sides from what each sent: only when both builds send them (Final
	// Tuned's, put in each field by vf4_cards_patch as offline)
	bool any = false;
	for (int pl = 0; pl < 2; pl++)
	{
		std::string p;
		Records r{};
		naomi2::Vf4Card c;
		decode(extras[pl], p, looks_of[pl], &r, nullptr, &c, nullptr, long_ok);   // (own colours only when both builds send them)
		if (champ_of(extras[0]) && champ_of(extras[1]))   // (both builds star out swear words: either's, as an edited one might send them)
			c.name = clean_words(c.name), c.team = clean_words(c.team), c.comment = clean_words(c.comment);
		c.name_typed = names_of(extras[0]) && names_of(extras[1]);   // (both write it as typed, or both as before: the cards' bytes alike)
		const int sent = c.fighter;   // ("@f": the card's own fighter as its owner's card has it; -1 none sent: the one with the most matches)
		int most = -1;
		c.fighter = 0;
		for (int f = 0; f < naomi2::VF4_FIGHTERS; f++)
		{
			naomi2::Vf4CardFighter &cf = c.fighters[size_t(f)];
			cf.level = std::max(0, r[size_t(f)].rank), cf.wins = r[size_t(f)].wins, cf.losses = r[size_t(f)].losses;
			cf.points = f == 13 ? -1 : r[size_t(f)].points;
			if (cf.points >= 0) rank_card(cf);
			if (cf.wins + cf.losses > most) most = cf.wins + cf.losses, c.fighter = f;
		}
		if (sent >= 0) c.fighter = sent;
		any = any || c.on;
		cards[pl] = c;
	}
	cards_on = long_ok && any;
	long_both = long_ok;
	after_rc10 = after_rc10_of(extras[0]) && after_rc10_of(extras[1]);
	// (the log's: a tester's online match had no cards and nothing said why, 12 Dec)
	fprintf(stderr, "online: the match's cards %s (player 1's %s, player 2's %s%s)\n", cards_on ? "on" : "off", cards[0].on ? "on" : "off", cards[1].on ? "on" : "off",
	        long_ok ? "" : "; the other build doesn't send them");
}

namespace {
// The cards' own state (what vf4_cards_patch keeps from field to field: the stick, the card as made, the titles
// seen), byte by byte after a board's state, so a rollback takes it back too
void put(std::vector<uint8_t> &o, const void *p, size_t n) { const uint8_t *b = static_cast<const uint8_t *>(p); o.insert(o.end(), b, b + n); }
void put_titles(std::vector<uint8_t> &o, const naomi2::Vf4CardTitles &t)
{
	o.push_back(t.games), o.push_back(t.show), o.push_back(t.god ? 1 : 0);
	put(o, t.level, 8);
	for (int i = 0; i < 8; i++) for (int j = 0; j < 3; j++) { o.push_back(uint8_t(t.pt[i][j])); o.push_back(uint8_t(t.pt[i][j] >> 8)); }
}
constexpr size_t TITLES_BYTES = 3 + 8 + 48;
void get_titles(const uint8_t *&p, naomi2::Vf4CardTitles &t)
{
	t.games = p[0], t.show = p[1], t.god = p[2];
	memcpy(t.level, p + 3, 8);
	for (int i = 0; i < 8; i++) for (int j = 0; j < 3; j++) t.pt[i][j] = uint16_t(p[11 + 2 * (3 * i + j)] | p[12 + 2 * (3 * i + j)] << 8);
	p += TITLES_BYTES;
}
void put_card(std::vector<uint8_t> &o, const naomi2::Vf4Card &c)
{
	put(o, &c.held, 4), put(o, &c.repeat, 4);
	put(o, c.made, sizeof c.made);
	o.push_back(c.title_seen), o.push_back(c.title_versus);
	put(o, &c.title_fighter, 4);
	put(o, &c.title_faked, 4);   // (vf4-online-23: a shown title not earned, so a rollback puts it back too)
	put(o, c.title_rec, sizeof c.title_rec);
	for (const auto &t : c.titles) put_titles(o, t);
	o.push_back(c.titles_new);
	put(o, &c.titles_fighter, 4);
	put_titles(o, c.titles_out);
	for (const naomi2::Vf4CardFighter &f : c.fighters) put(o, &f.wins, 4), put(o, &f.losses, 4), put(o, &f.points, 4);   // (bumped as matches end; the level and the next win's rank up from the points)
}
constexpr size_t CARD_BYTES = 8 + 128 + 2 + 4 + 4 + 0xAC + TITLES_BYTES * naomi2::VF4_FIGHTERS + 1 + 4 + TITLES_BYTES + 12 * naomi2::VF4_FIGHTERS;
constexpr size_t END_BYTES = 5;   // (Adapter's end_phase, end_in, end_who, end_ranked)
constexpr size_t TAIL = 9;        // (a state's end: the own colours' count, the frame, champ_done)
void get_card(const uint8_t *p, naomi2::Vf4Card &c)
{
	memcpy(&c.held, p, 4), memcpy(&c.repeat, p + 4, 4), p += 8;
	memcpy(c.made, p, sizeof c.made), p += sizeof c.made;
	c.title_seen = p[0], c.title_versus = p[1], p += 2;
	memcpy(&c.title_fighter, p, 4), p += 4;
	memcpy(&c.title_faked, p, 4), p += 4;
	memcpy(c.title_rec, p, sizeof c.title_rec), p += sizeof c.title_rec;
	for (auto &t : c.titles) get_titles(p, t);
	c.titles_new = p[0], p += 1;
	memcpy(&c.titles_fighter, p, 4), p += 4;
	get_titles(p, c.titles_out);
	for (naomi2::Vf4CardFighter &f : c.fighters)
	{
		memcpy(&f.wins, p, 4), memcpy(&f.losses, p + 4, 4), memcpy(&f.points, p + 8, 4), p += 12;
		if (f.points >= 0) rank_card(f);
	}
}
} // namespace

void Adapter::run_field()
{
	if (run) { run(false); return; }
	board.on_field = [this] { field_patches(); board.cpu.stop(); };
	board.cpu.run();
}

std::vector<uint8_t> Adapter::played_blob(std::vector<uint8_t> blob) const
{
	uint32_t head[2];
	if (blob.size() != BLOB_BYTES) return blob;
	memcpy(head, blob.data(), 8);
	if (head[0] != BLOB_MAGIC) return blob;
	head[1] = (head[1] & ~(1u | 0xF0u)) | (shape != naomi2::SHAPE_4_3 ? 1u : 0u) | uint32_t(shape & 15) << 4;
	memcpy(blob.data(), head, 8);
	// and after it, the two players' extras as the match reads them (their looks and cards dress the watched match
	// alike): whether the cards are in, then each's length (u16) and letters
	blob.push_back(uint8_t((cards_on ? 1 : 0) | (long_both ? 2 : 0)));   // (1 the cards in, 2 both builds read it all: own colours)
	for (const std::string &e : extras)
	{
		const size_t n = std::min<size_t>(e.size(), 0xFFFF);
		blob.push_back(uint8_t(n)), blob.push_back(uint8_t(n >> 8));
		blob.insert(blob.end(), e.begin(), e.begin() + ptrdiff_t(n));
	}
	return blob;
}

uint64_t Adapter::boot_key(const std::vector<uint8_t> &blob, int shape)
{
	// (the blob's EEPROM, battery RAM, clock and flags, less the run of wins (bits 15-30: only a fight reads it), and
	// the shape played)
	uint64_t h = 0xCBF29CE484222325ull ^ uint64_t(shape & 0xFF);
	for (size_t i = 0; i < std::min(blob.size(), BLOB_BYTES); i++)
	{
		const uint8_t b = i == 5 ? uint8_t(blob[i] & 0x7F) : i == 6 ? 0 : i == 7 ? uint8_t(blob[i] & 0x80) : blob[i];
		h = (h ^ b) * 0x100000001B3ull;
	}
	return h;
}

bool Adapter::preboot(const std::vector<uint8_t> &blob)
{
	uint32_t head[2];
	if (blob.size() < BLOB_BYTES) return false;
	memcpy(head, blob.data(), 8);
	if (head[0] != BLOB_MAGIC) return false;
	const std::vector<uint8_t> b(blob.begin(), blob.begin() + ptrdiff_t(BLOB_BYTES));
	int s = int(head[1] >> 4 & 15);
	if (s >= naomi2::SHAPE_COUNT) s = naomi2::SHAPE_4_3;
	const int hosts = s;
	if (s == naomi2::SHAPE_4_3 && !(head[1] & 8) && own_shape >= 0 && own_shape < naomi2::SHAPE_COUNT) s = own_shape;
	const bool cards = (blob.size() > BLOB_BYTES && (blob[BLOB_BYTES] & 1)) || own_card.on;
	const uint64_t key = boot_key(b, s) ^ (cards ? 0x9E3779B97F4A7C15ull : 0);
	for (const KeptBoot &k : kept_boots)
		if (k.key == key) return false;
	watching = false;
	is_host = false;
	peer_shape = hosts;
	sent_shape = -1;
	cards_on = cards;
	return begin(b) && !began_kept;
}

void Adapter::keep_boot(uint64_t key, std::vector<uint8_t> &&state)
{
	std::erase_if(kept_boots, [&](const KeptBoot &k) { return k.key == key; });
	if (kept_boots.size() >= 2) kept_boots.erase(kept_boots.begin());
	kept_boots.push_back({key, std::move(state)});
}

uint64_t Adapter::key_for(const std::vector<uint8_t> &blob, bool cards)
{
	uint32_t head[2];
	if (blob.size() != BLOB_BYTES) return 0;
	memcpy(head, blob.data(), 8);
	if (head[0] != BLOB_MAGIC) return 0;
	int s = int(head[1] >> 4 & 15);
	if (s >= naomi2::SHAPE_COUNT) s = naomi2::SHAPE_4_3;
	return boot_key(blob, s) ^ (cards ? 0x9E3779B97F4A7C15ull : 0);
}

bool Adapter::boot_state(const std::vector<uint8_t> &blob, bool cards, std::vector<uint8_t> &state)
{
	const uint64_t key = key_for(blob, cards);
	if (!key) return false;
	watching = false, is_host = true, peer_shape = -1, cards_on = cards;
	kept_boots.clear();
	if (!begin(blob) || kept_boots.empty() || kept_boots.back().key != key) return false;
	state = std::move(kept_boots.back().state);
	kept_boots.clear();
	return true;
}

bool Adapter::begin(const std::vector<uint8_t> &blob)
{
	uint32_t head[2];
	if (blob.size() < BLOB_BYTES) return false;
	if (blob.size() > BLOB_BYTES)   // (a watched match's: the players' extras after it)
	{
		size_t at = BLOB_BYTES + 1;
		std::string e[2];
		for (int k = 0; k < 2; k++)
		{
			if (at + 2 > blob.size()) return false;
			const size_t n = blob[at] | size_t(blob[at + 1]) << 8;
			at += 2;
			if (at + n > blob.size()) return false;
			e[k].assign(reinterpret_cast<const char *>(blob.data() + at), n);
			at += n;
		}
		set_players(e[0], e[1], (blob[BLOB_BYTES] & 2) != 0);
		cards_on = (blob[BLOB_BYTES] & 1) != 0;
		watching = true;
	}
	else if (watching)   // (an older host's: no looks or cards to be had)
	{
		looks_of[0] = looks_of[1] = {};
		cards_on = after_rc10 = false;
	}
	memcpy(head, blob.data(), 8);
	if (head[0] != BLOB_MAGIC) return false;
	shape = int(head[1] >> 4 & 15);
	if (shape >= naomi2::SHAPE_COUNT) shape = naomi2::SHAPE_4_3;
	// (the shape both play: widescreen when either player has it, the host's first, else the guest's; an older
	// build's other side sends none: the host's, as before. Both sides work it out alike, the guest's as it sent it:
	// the game's 3D is culled for it, so it must be the same on both)
	if (peer_shape >= 0)
	{
		const int guest = is_host ? peer_shape : sent_shape >= 0 ? sent_shape : own_shape;
		if (shape == naomi2::SHAPE_4_3 && !(head[1] & 8) && guest >= 0 && guest < naomi2::SHAPE_COUNT) shape = guest;
	}
	dural = ((head[1] & 2) ? 1 : 0) | ((head[1] & 0x100) ? 2 : 0);
	red_face = (head[1] & 4) == 0;
	card_text = (head[1] & 0x200) != 0;
	card_lang = int(head[1] >> 10 & 7);
	ranking = std::max(0, 2 - int(head[1] >> 13 & 3));
	champ_side = (head[1] & 1u << 15) ? int(head[1] >> 16 & 1) : -1;
	champ_wins = champ_side >= 0 ? int(head[1] >> 17 & 0x3FFF) : 0;
	champ_done = 0;
	text_state = {};
	// (and the cards' W/L watch (count_match_end), part of each state the match hashes: from nothing, as on every side.
	// Left as the last match ended it (phase 15, its fighters), a room's player who'd just played started the next match
	// unlike a newcomer or a watcher, and the two went out of step at frame 0, 9 Dec)
	end_phase = 0, end_in = false, end_ranked = false, end_who[0] = end_who[1] = -1;
	board.colour_saved.clear();   // (nothing of an offline game's own colours carried in)
	if (settle) settle();
	if (on_begin) on_begin();
	// from power-on, with the host's settings and clock, in free play
	memcpy(&board.aica.rtc_start, blob.data() + 8 + 128 + 32768, 4);
	board.reset();
	memcpy(board.maple.eeprom, blob.data() + 8, 128);
	memcpy(board.sram, blob.data() + 8 + 128, 32768);
	naomi2::naomi_eeprom_free_play(board.maple.eeprom, board.cart.rom, true, 2);   // (two players' cabinet, whatever the host's)
	naomi2::vf4_card_patch(board);
	board.maple.card[0] = board.maple.card[1] = {};   // (no card in the readers: the offline game's, Final Tuned's card panels)
	if (booting) booting();   // (the player's screen kept up through the reset and the recompiler made afresh)
	if (fresh_rec) fresh_rec();
	if (booting) booting();
	for (int i = 0; i < 4; i++) board.maple.buttons[i] = 0;
	// (a boot kept from a session before with the same blob and shape: loaded, the boot not run; the session's check
	// said otherwise: the whole boot, and none kept from before)
	const uint64_t key = boot_key(blob, shape) ^ (cards_on ? 0x9E3779B97F4A7C15ull : 0);   // (a boot with the card readers in use isn't one without)
	if (whole_next) kept_boots.clear();
	else if (ahead && !has_boot(key)) ahead(key);   // (one being made on another board: waited for, and kept)
	whole_next = began_kept = false;
	for (const KeptBoot &k : kept_boots)
		if (k.key == key && board.load_state(k.state.data(), k.state.size()))
		{
			began_kept = true;
			if (test_spoil) board.ram[0x10000] ^= 0x40;
			if (rec_in_game) rec_in_game();
			break;
		}
	in_boot = !began_kept;
	frame = 0;   // (before the boot too: its field patches read it (the card text's every-30th), and the last match's count
	             // was each side's own: a desync at frame 0)
	// the boot, unseen, to the field the game's program is in RAM (the same field on both sides)
	// (tests: VF4_TEST_SLOW_BOOT=MS: each field of a boot that much longer, a slow processor's)
	static const int slow = getenv("VF4_TEST_SLOW_BOOT") ? atoi(getenv("VF4_TEST_SLOW_BOOT")) : 0;
	for (int f = 0; f < BOOT_MOST && in_boot && !game_loaded(); f++)
	{
		if (give_up && give_up()) return false;
		if (slow) std::this_thread::sleep_for(std::chrono::milliseconds(slow));
		if (run) run(true);
		else
		{
			board.on_field = [this] { field_patches(); board.cpu.stop(); };
			board.cpu.run();
		}
		if (booting && f % 30 == 29) booting();   // (half a second of fields at most: a versus screen held a second at a time stays up)
	}
	// and on past the power-on's logos (NAOMI 2's, SEGA's, AM2's), unseen too, to the attract (Evolution's and Final
	// Tuned's fight mode word 1, its phase 7): a room's match goes from the versus screen to the game, Start then its
	// character select, never the machine's start (the same fields on both sides; the first VF4: no word, as before)
	if (const uint32_t ph = naomi2::vf4_fight_phase_at(board); in_boot && ph >= 12 && ph + 4 <= board.ram.size())
		for (int f = 0; f < 1200; f++)
		{
			uint32_t mode, phase;
			memcpy(&mode, board.ram.data() + ph - 12, 4);
			memcpy(&phase, board.ram.data() + ph, 4);
			if (mode == 1 && phase >= 7 && phase < 0x100) break;
			if (give_up && give_up()) return false;
			if (slow) std::this_thread::sleep_for(std::chrono::milliseconds(slow));
			if (run) run(true);
			else
			{
				board.on_field = [this] { field_patches(); board.cpu.stop(); };
				board.cpu.run();
			}
			if (booting && f % 30 == 29) booting();
		}
	if (in_boot)
	{
		in_boot = false;
		std::vector<uint8_t> made;
		board.save_state(made);
		keep_boot(key, std::move(made));
	}
	frame = 0;
	// The match's program compiled now, unseen, not a dozen frames into the match: its own patches (the cards', the
	// looks', the card text) change the game's code at frame 0's end, so the recompiler ran the interpreter till the
	// program had kept still, then compiled it all, a quarter to half a second's stop in the first match of a
	// start (testers, 13 Dec: "the sound slows down, mostly in character select"; a later match took its build
	// back). Here: the patches put in, the build made and kept, and the state from before put back, so the match
	// itself is as it was, field for field; at frame 0's end the patches make the program the kept build's again
	// and it's taken back at the next walk, a field or so.
	if (rec_build && !getenv("VF4_TEST_NO_PREBUILD"))
	{
		// (the adapter's own save and load: the cards, the match end's watch and the own colours' words the patches
		// may touch go back with the board, as at a rollback)
		std::vector<uint8_t> was;
		save(was);
		field_patches();
		rec_build();
		load(was);
		if (rec_hurry) rec_hurry();
	}
	if (const char *d = getenv("VF4_NET_DUMP"))   // (tests: the state the match starts from, to compare two sides')
	{
		std::vector<uint8_t> st;
		board.save_state(st);
		if (FILE *f = fopen(d, "wb")) { fwrite(st.data(), 1, st.size(), f); fclose(f); }
	}
	return true;
}

void Adapter::save(std::vector<uint8_t> &state)
{
	board.save_state(state);
	if (cards_on) for (const naomi2::Vf4Card &c : cards) put_card(state, c);   // (the cards' own, after the board's)
	if (cards_on) state.push_back(end_phase), state.push_back(end_in), state.push_back(uint8_t(end_who[0])), state.push_back(uint8_t(end_who[1])), state.push_back(end_ranked);
	// (own colours' words as they were (Board::colour_saved): what the colours put back and test by, so a rollback
	// has them as they were then; then how many, then the frame)
	for (const auto &[a, w] : board.colour_saved)
	{
		const size_t k = state.size();
		state.resize(k + 8);
		memcpy(state.data() + k, &a, 4), memcpy(state.data() + k + 4, &w, 4);
	}
	const uint32_t saved = uint32_t(board.colour_saved.size());
	const size_t n = state.size();
	state.resize(n + TAIL);
	memcpy(state.data() + n, &saved, 4);
	memcpy(state.data() + n + 4, &frame, 4);
	state[n + 8] = champ_done;
}

bool Adapter::load(const std::vector<uint8_t> &state)
{
	if (state.size() < TAIL) return false;
	uint32_t saved;
	memcpy(&saved, state.data() + state.size() - TAIL, 4);
	const size_t extra = (cards_on ? 2 * CARD_BYTES + END_BYTES : 0) + size_t(saved) * 8;
	if (state.size() < TAIL + extra) return false;
	memcpy(&frame, state.data() + state.size() - TAIL + 4, 4);
	champ_done = state.back();
	const size_t board_n = state.size() - TAIL - extra;
	board.colour_saved.clear();
	for (uint32_t i = 0; i < saved; i++)
	{
		uint32_t a, w;
		const uint8_t *q = state.data() + state.size() - TAIL - size_t(saved - i) * 8;
		memcpy(&a, q, 4), memcpy(&w, q + 4, 4);
		board.colour_saved[a] = w;
	}
	if (cards_on) for (int pl = 0; pl < 2; pl++) get_card(state.data() + board_n + size_t(pl) * CARD_BYTES, cards[pl]);
	if (cards_on)
	{
		const uint8_t *e = state.data() + board_n + 2 * CARD_BYTES;
		end_phase = e[0], end_in = e[1] != 0, end_who[0] = int8_t(e[2]), end_who[1] = int8_t(e[3]), end_ranked = e[4] != 0;
	}
	return board.load_state(state.data(), board_n);
}

void Adapter::follow(const Adapter &m, int own)
{
	shape = own;
	dural = m.dural, red_face = m.red_face, test_stage = m.test_stage;
	cards_on = m.cards_on, long_both = m.long_both, after_rc10 = m.after_rc10, card_text = m.card_text, card_lang = m.card_lang, ranking = m.ranking;
	champ_side = m.champ_side, champ_wins = m.champ_wins;
	text_state = m.text_state;
	for (int p = 0; p < 2; p++) extras[p] = m.extras[p], looks_of[p] = m.looks_of[p];
	watching = true;
}

void Adapter::advance(const uint16_t input[2], bool resim)
{
	if (wide_before) wide_before(input, resim);
	board.maple.buttons[0] = unpack(input[0]);
	board.maple.buttons[1] = unpack(input[1]);
	naomi2::vf4_dural_patch(board, dural);   // (before the field: its buttons decide)
	if (run) run(resim);
	else
	{
		board.on_field = [this] { field_patches(); board.cpu.stop(); };
		board.cpu.run();
	}
	frame++;
	if (after_frame) after_frame(frame);
	if (wide_after) wide_after();
}

} // namespace vf4net
