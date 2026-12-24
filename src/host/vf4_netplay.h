// VF4 in a netplay session (src/net, VF1-VF3 Recomp's): the board as the session's Game. What both sides start from
// (the host's EEPROM and battery RAM, so the same arcade settings and rankings, and the host's picture shape, which
// the game's own aspect patch makes part of the machine), how they start (the PC way on both: free play, the boot
// run unseen to the same field), each player's switches as an input word, and the board's save states (board.h).
#pragma once
#include <atomic>
#include "../naomi2/board.h"
#include "../naomi2/vf4_patch.h"
#include "../naomi2/shapes.h"
#include "../net/session.h"
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace vf4net {

// The online version: what the handshake compares. Two builds with the same one must run a match identically, so it
// changes only with what a match depends on: the core, the recompiler, this adapter or src/net's protocol.
// (29, 11 Dec: the saved state's end grew (champ_done), a card's name written as typed, the swear filter's lists
// changed: 28's builds since 10 Dec drifted apart. The lists are part of a match (set_players stars both cards): a
// change to them is a change of version)
// (30, 12 Dec: the card readers put in use (or out of it) in a match's boot, by whether the match has a card: before,
// only a first start's save showed cards online; a team's and comment's letters past ASCII, a team of 20)
// (31, 13 Dec, after rc3: the pre-fight bar's three messages never translated (ids 28-30, "Lose: rank down", "Win: up.
// Lose: rank down", "Item match") now in the card text, every language repacked: other bytes in the game's memory
// with Card text on, so not 30's)
// (32, rc6, the owner's yes on 15 Dec: Evolution's cards never "few plays left" (EVO_NEVER_FEW), and what else rc6
// changes in what both sides run: the cursor's sound with a card)
// (33, rc7, the owner's yes on 16 Dec: the first VF4's own card panels online, their copy of each player's record in the
// game's memory; and a room's Picture shape 4:3, which an older build's guest would widen)
// (34, rc8, the owner's yes on 17 Dec: the cards' rank counted as each match ends and put in the game as the next fight
// loads, the points sent with each record: the card is in the game's memory, and the saved state grew)
// (35, after rc8: Lion's shaved head on Type B put right in the game's own table, the same on both sides)
// (36, after rc9, the owner's on 19 Dec: a card's record is its matches against people only, a rank sent with 0-0 too,
// and what a record may be with it (unlocks.h's plausible: the kyu ranks may all be the computer's): a build of 35
// would call such a card edited where this one doesn't, and the card is in the game's memory. The select cursor's
// proper fix, also the owner's for the next version, changes what both sides run as well)
inline constexpr const char *NET_VERSION = "vf4-online-36";
inline constexpr double FRAME_MS = 1000.0 / (44100.0 / 738);   // a field: 738 sound samples (59.76 a second)

// A player's NAOMI switches as the session's 16 bits (Start, Service, the stick, the three buttons) and back
inline uint16_t pack(uint32_t naomi) { return uint16_t((naomi >> 7) & 0x1FF); }
inline uint32_t unpack(uint16_t in) { return uint32_t(in & 0x1FF) << 7; }
constexpr uint16_t START_BUTTON = 256;   // (the input word's Start: pack's of NAOMI_START)
// (and the rest of it, pack's: the three buttons (Guard, Kick, Punch) and the stick)
constexpr uint16_t GUARD = 1, KICK = 2, PUNCH = 4, BUTTONS = 7, STICK_RIGHT = 8, STICK_LEFT = 16, STICK_DOWN = 32, STICK_UP = 64;

// The character select on screen (Final Tuned and Evolution: vf4_screen_read's screen 1, from the first Start to the
// versus screen; the first VF4: its mode byte's select), and who's pressed Start into the game, from that press on
// (each player at the keys, vf4_fight_read's: set at their Start, the loser's cleared at the deciding KO). Bit 0
// player 1, bit 1 player 2
bool in_select(const naomi2::Board &board);
uint32_t select_phase(const naomi2::Board &board);   // (the select's own phase, 3 while the fighters are picked; not on it, past them)
uint8_t joined(const naomi2::Board &board);

// The score between the two players, read from the game's own RAM after each frame (vf4_fight_read): each player's
// rounds won in the match on now, and which players are playing (bit 0 player 1, bit 1 player 2; a side not playing
// is the CPU's). VF4 keeps a match's rounds after it's over, till the next one loads (its fight phase 4); here they're
// 0 from the select on, as VF1-VF3's are once a match is over. A match counts only if both were playing at each round
// it was won (not the winner's fights against the CPU after it, nor one a challenger broke into); each reading only
// once it's held 30 frames, longer than any rollback, so a guessed frame never scores. (As VF1-VF3 Recomp's
// vf3net::Score, the same API.)
struct Score
{
	int matches[2] = {}, rounds[2] = {};   // between the two players: matches won, and rounds won in them
	void frame(const naomi2::Board &board);
	// (the same from bytes read before: a frame's rounds and who's in, the adapter's as each frame ran (Online's held reading
	// from frames run for good only); bytes: those of the board as it is now, false not known for this version
	void feed(const uint8_t r[3]);
	static bool bytes(const naomi2::Board &board, uint8_t r[3]);   // (r[2]: who's in, bits 0-1, and the fight's phase over them)
	int players() const { return playing; }
	uint8_t players_now() const { return now[2]; }   // (as the RAM has it this frame, not yet held: when one went out)
	uint8_t rounds_now(int p) const { return now[p]; }   // (a player's rounds won in this match, as the RAM has it this frame)
	int round_ends = 0;   // (each round's end, any players': a moment no one's in control, ~2 s while the game shows who won)
private:
	uint8_t seen[2] = {}, now[3] = {}, playing = 0;
	bool both_fight = false;   // (both in a fight since its start: the loser held in through its ending, feed)
	int end15 = 0;             // (frames of the ending's last phase so far)
public:
	// A Rooms 2 match decided with someone waiting in the line: the ending's last phase held for its win pose and
	// rank banner alone, SHORT_END frames, not the 2 s of the winner's mode question after them (13 Dec: 13 s from
	// the KO to the hand-over, measured a second at a time). Set at the decision, the same on both sides (the
	// line as the lobby had it then); cleared when a match begins.
	static inline std::atomic<bool> short_end{false};
	static constexpr int SHORT_END = 312;
	int held = 0;
	bool versus = false;   // (the match on now: both playing at every round so far)
};

// The character select's grid: its slots a row at a time, this many a row (Final Tuned 5, three rows; Evolution 8 and
// the first VF4 7, two rows, slot 0 Dural's: not pickable, the stick doesn't step onto it), the stick wrapping along a
// row (found stepping the cursor on each version). select_cursor: player p's slot while they're on the select's
// fighters (before the versus: the fight's phase before its loading) and still to pick, false otherwise (not in yet:
// 255; Final Tuned: picked, or not picking, as a play-on's winner, whose fighter the arcade keeps)
int select_width(const naomi2::Board &board);
bool select_cursor(const naomi2::Board &board, int p, int &slot);

// Every online match first to 3 rounds, as VF1-VF3's (the host's starting blob says it: both play it)
inline constexpr int ONLINE_VS_ROUNDS = 3;
// The host's arcade setting Rounds to win (vs player) (vf4_settings' MATCH_VS, 1-5) in the board's battery RAM now (a
// match's: the host's, from its blob); 0 not known
int rounds_to_win(const naomi2::Board &board);
// A versus round's seconds, the battery RAM's (30, 45, 60; 0 none read)
int round_time(const naomi2::Board &board);

// A fighter's rank and record as the other side's card panel shows it (rank -1: none)
struct FighterRecord { int rank = -1, wins = 0, losses = 0; bool edited = false; int points = -1; bool operator==(const FighterRecord &) const = default; };   // (edited: its profile changed outside the program, or a record no play could make: shown as EDITED)

class Adapter : public vfnet::Game
{
public:
	explicit Adapter(naomi2::Board &board) : board(board) {}

	// The host's starting blob: its EEPROM and battery RAM, and its picture shape
	// (eeprom, sram: the EEPROM and battery RAM to send, if not the board's own; four3: 4:3 for both players whatever
	// either chose, a room's rule)
	static std::vector<uint8_t> make_blob(const naomi2::Board &board, int shape, int dural = 0, bool red_face = true, int stage_select = -1, bool card_text = false, int card_lang = 0, int ranking = 2, int round_time = 45,
	                                      const uint8_t *eeprom = nullptr, const uint8_t *sram = nullptr, bool four3 = false, const uint32_t *rtc = nullptr);

	bool begin(const std::vector<uint8_t> &blob) override;
	void save(std::vector<uint8_t> &state) override;
	bool load(const std::vector<uint8_t> &state) override;
	void advance(const uint16_t input[2], bool resim) override;
	// (tests, VF4_TEST_DESYNC_AT=F: in this process's first room session, from its frame F the hash skips a byte more, so
	// the two sides' desync check disagrees, as a real desync's would; the game itself the same)
	size_t hash_skip() const override { return naomi2::Board::STATE_HEADER + (test_desync_from && frame >= test_desync_from ? 1 : 0); }
	uint32_t test_desync_from = 0;
	// (a watcher's: before each frame with its inputs, and after it: the second board its wider picture's made on,
	// wide_view.h; and that board's own adapter made the match's, but for the shape: its saved state loaded next)
	std::function<void(const uint16_t input[2], bool resim)> wide_before;
	std::function<void()> wide_after;
	void follow(const Adapter &match, int own);
	std::function<void(uint32_t f)> after_frame;   // (each frame as it runs, a guess or again: its number; the board as it left it)

	// The host's: after the board's reset at begin, a recompiler made afresh for it (its record of the game's start
	// goes with the boot); and one field run (the player's core: its picture and sound only when !resim). Without
	// run, the adapter runs the field itself (tests).
	std::function<void()> fresh_rec;
	std::function<void()> rec_hurry;     // (and after the state's put back: the kept build looked for often, its patches a field away)
	std::function<void()> rec_build;     // (the game's program as RAM holds it now compiled at once: begin(), the match's own patches in)
	std::function<void()> rec_in_game;   // (a kept boot's state loaded: the recompiler told the game's program is running)
	std::function<void(bool resim)> run;
	// The player's (src/host/online.cpp's, as VF1-VF3's): before a save or load, anything else running the board
	// stops and waits (the player's own core thread); a match's start, before the board is set up for it (the
	// player's own EEPROM and battery RAM kept); now and then in its boot (the window's events)
	std::function<void()> settle, on_begin, booting;
	bool mute = false;               // (a watched match caught up unseen: its sound dropped; run's to hear)
	int own_shape = naomi2::SHAPE_16_9;   // (this player's picture shape, shapes.h: sent in the extra, and the host's blob says its)
	int peer_text = -1;                   // (the other side's Display > Card text, from its extra: 0 off, 1+ on in language n-1; -1 none sent)
	int peer_shape = -1;                  // (the other side's, from its extra: -1 an older build's, which sends none)
	int own_dural = 0;               // (and Cheats > Dural: bit 0 player 1, bit 1 player 2)
	bool own_red_face = true;        // (and Game > Shun's red face)
	bool own_card_text = false;      // (and Display > Card text: on, the host's for both, with the cards)
	int own_card_lang = 0;           // (its language: vf4_card_text's, the menu's)
	int own_ranking = 2;             // (a room's ranking matches: vf4_ranking_patch's mode, the host's for both)
	bool own_four3 = false;          // (a Rooms 2 room's Picture shape 4:3: both play it, the host's for both)
	int own_round_time = 45;         // (a round's seconds online, 30, 45 or 60: a Rooms 2 room's rule, else 45; the host's for both)
	// (a Rooms 2 room's table, the host's (Online::room_session, before host_blob): the side holding its run of wins, 0
	// player 1, 1 player 2, -1 none; and the run. The match starts with the game's own CHAMPION n WIN(S) at it, set
	// only when the guest's build does it too ("&1" in its extra), on both sides and the watchers' alike: champion_patch)
	int own_champ_side = -1, own_champ_wins = 0;
	// Game > Customize online: each side's worn looks (Book::worn_by) and profile's name go in the handshake's extra
	// (Identity::extra, both ways before begin: own_extra()), and every field the host's looks dress player 1 and the
	// guest's player 2, on both sides alike. is_host: which of the two this side is (set before each session).
	std::array<naomi2::Vf4Look, naomi2::VF4_FIGHTERS> own_looks{};
	std::string own_profile;
	// and each fighter's rank and record (Progress, unlocks.h), for the card panels (docs/CARD-PANELS-DATA.md): sent
	// for every fighter, so a change of fighter at the select needs nothing more. Self-reported: nothing vouches for it.
	using Record = FighterRecord;
	std::array<Record, naomi2::VF4_FIGHTERS> own_records{};
	// and Final Tuned's card (the game's own card panels online, as offline): name, team, comment, emblem, title shown,
	// follow, each fighter's rank-up and titles' levels, sent after the rest (past an older build's 255 letters, with
	// "~1": both sides insert the two cards only if both sent it). on: this player has a card
	naomi2::Vf4Card own_card;
	bool is_host = true;
	std::string own_extra() const;
	mutable std::string sent_extra;
	mutable int sent_shape = -1;      // (and the shape in it)   // (the extra the handshake sent: what the other side reads this side as)
	void peer_extra(const std::string &extra) override;
	std::array<naomi2::Vf4Look, naomi2::VF4_FIGHTERS> peer_looks{};   // (the other side's, from its extra)
	std::string peer_profile;
	std::array<Record, naomi2::VF4_FIGHTERS> peer_records{};   // (rank -1: none sent for that fighter)
	naomi2::Vf4Card peer_card;       // (the other side's, from its extra)
	bool peer_long = false;          // (the other side's build reads a whole extra, cards and all: "~1" in its)
	naomi2::Vf4Card cards[2];        // (the match's: player 1's and player 2's, both sides alike; saved with each state)
	std::string extras[2];           // (each player's extra as both sides read it: a watcher's blob carries them)
	std::array<naomi2::Vf4Look, naomi2::VF4_FIGHTERS> looks_of[2]{};   // (each player's looks as dressed: player 1's, player 2's)
	bool watching = false;           // (this side watches: its own looks dress no one)
	// both players' extras read as the match has them (looks, records, card): the players' at the handshake, a
	// watcher's from the blob
	void set_players(const std::string &e1, const std::string &e2, bool long_ok);
	bool cards_on = false;
	// (the cards' wins and losses as matches end, as VF.NET's reply had them: a match's end seen in the fields run, so
	// both sides alike and a rollback's run again counts it once; saved with each state)
	uint8_t end_phase = 0;
	bool end_in = false;
	int8_t end_who[2] = {-1, -1};
	bool end_ranked = false;   // (this match's a ranking match: the game's flags seen up in it, the room's rule else)
	void count_match_end();
	void champion_patch();
	bool long_both = false;          // (both builds read a whole extra: own colours sent and worn)
	// (what the builds after rc10 do otherwise in the game's memory with the online version the same, 22 Dec: vf4_custom_patch
	// says what. Only with both builds' word, the extra's "&2": with an rc10 both play as rc10s)
	bool after_rc10 = false;
	bool card_text = false;          // (the match's: the host's blob's)
	int card_lang = 0;
	int ranking = 2;
	int champ_side = -1, champ_wins = 0;   // (the match's, the host's blob's: -1 none)
	uint8_t champ_done = 0;               // (put in once a session, at its first versus: part of the saved state)
	naomi2::Vf4CardText text_state;
	// the extra's text and back: "profile name|code,code,...,#record,#record" (looks.h's share codes, a fighter's own,
	// dashes left out; a fighter dressed as made not sent), each record "#FRwins.losses" in base 36 (F the fighter, R the
	// rank, a letter each), for the fighters with a match played, as many as fit in session.h's MAX_EXTRA. An older
	// build reads a record as a code it can't read and skips it, its looks the same: no new online version needed.
	using Looks = std::array<naomi2::Vf4Look, naomi2::VF4_FIGHTERS>;
	using Records = std::array<Record, naomi2::VF4_FIGHTERS>;
	static int text_of(const std::string &extra);
	static bool champ_of(const std::string &extra);
	static bool names_of(const std::string &extra);   // ("#~": its build writes a card's name as typed: name_typed)
	static bool after_rc10_of(const std::string &extra);   // ("&2": its build does what came after rc10: after_rc10)
	// (a card's name, team or comment with its swear words starred out, a whole word at a time: what this build sends of
	// its own, and with another such build ("&1"), what both put in the match of either's: alike on both sides)
	static std::string clean_words(const std::string &text);
	static std::string encode(const std::string &profile, const Looks &looks, const Records &records = {}, int shape = -1, const naomi2::Vf4Card *card = nullptr);
	static bool decode(const std::string &extra, std::string &profile, Looks &looks, Records *records = nullptr, int *shape = nullptr,
	                   naomi2::Vf4Card *card = nullptr, bool *long_ok = nullptr, bool colours = false);
	// A match's blob as it's played, for its watchers: the shape the two sides play in it (the host's own may not be:
	// 4:3 when the guest chose another), so a watcher plays the same
	std::vector<uint8_t> played_blob(std::vector<uint8_t> blob) const;
	std::vector<uint8_t> host_blob() const { return make_blob(board, own_shape, room_dural_off ? 0 : own_dural, own_red_face, own_stage_select, own_card_text, own_card_lang, own_ranking, own_round_time, host_start.on ? host_start.eeprom : own_eeprom, host_start.on ? host_start.sram.data() : own_sram, own_four3, host_start.on ? &host_start.rtc : nullptr); }
	// (the player's own EEPROM and battery RAM while the board has a match's (a room's next session): the blob's from
	// these, never as the last match left the board's, whose battery RAM the game writes in a versus (its records):
	// a room's every session then missed the kept boot, 10 Dec)
	const uint8_t *own_eeprom = nullptr, *own_sram = nullptr;
	void forget_boots() { kept_boots.clear(); kept_boots.shrink_to_fit(); }   // (online left: their ~180 MB back)
	void host_blob_for(const std::string &extra, std::vector<uint8_t> &blob) override;
	bool room_dural_off = false;     // (a Rooms 2 room's Dural rule off: none in the host's blob, whatever Cheats > Dural says)
	int own_stage_select = -1;       // (a Rooms 2 room's stage rule for the host's blob: 0 Random, 1 Selective; -1 the host's setting)
	// Each field's patches, as the player makes them (the network wait, the card switches, the aspect): both sides
	// make the same ones on the same field. The adapter's own field runner calls it; the host's run calls it too.
	bool field_patches();   // (true: the picture patched to the shape)
	// The boot, kept (vf4-online-28): begin's boot runs only the patches the blob decides (the shape, Shun's face, the
	// game's own switches), never the players' looks, cards, card text or run of wins, which start at frame 0; so the
	// state it ends in is the blob's and the shape's alone, the same for every pair a host's blob starts. The last two
	// such states are kept and loaded in place of the boot (3.4 s on Final Tuned): boot_key, the blob less its run of
	// wins, and the shape. The session checks it (READY's hash: a start unlike the other side's, both boot whole)
	void begin_whole() override { whole_next = true; }
	// A match's boot made ahead and kept (kept_boots), from a blob the next match is likely to start from: a room's
	// challenger called to the table while the holder's ending plays, with the start of the holder's match just
	// played (the lobby's, as a watcher gets it). The shape and the cards as this guest's handshake would settle
	// them; if the real start differs after all, its key does and the match boots as before. False: nothing made
	// (no blob, or that boot's kept already).
	bool preboot(const std::vector<uint8_t> &blob);
	// (boot_ahead.h: a match's boot made on another board while this one plays. boot_state: this blob's boot alone, the state
	// it ends in; key_for: which boot that is, 0 not a blob; keep_boot: one made there, kept as if booted here; has_boot: it's
	// kept. ahead: begin's word before it boots, with the boot it needs: a chance to give one just made or nearly)
	bool boot_state(const std::vector<uint8_t> &blob, bool cards, std::vector<uint8_t> &state);
	static uint64_t key_for(const std::vector<uint8_t> &blob, bool cards);
	void keep_boot(uint64_t key, std::vector<uint8_t> &&state);
	bool has_boot(uint64_t key) const { for (const KeptBoot &k : kept_boots) if (k.key == key) return true; return false; }
	std::function<void(uint64_t key)> ahead;
	std::function<bool()> give_up;   // (asked each field of a boot: true, it's left)
	// (a room's holder: the settings, battery RAM and clock its blobs are made from, taken once when the boot ahead starts and
	// the same till the room's left, so the boot made is the one the match needs: the game played meanwhile writes its battery
	// RAM, and each start of it sets the clock)
	struct HostStart { bool on = false; uint8_t eeprom[128] = {}; std::vector<uint8_t> sram; uint32_t rtc = 0; } host_start;
	bool began_short() const override { return began_kept; }
	static uint64_t boot_key(const std::vector<uint8_t> &blob, int shape);
	int test_stage = -1;       // (tests, vf4net with VF4_STAGE: the fight's stage written each field, on both sides alike)
	bool test_spoil = false;   // (tests, vf4net --spoil: a kept boot loaded with a byte of RAM changed: the session's check must catch it)

	int shape = naomi2::SHAPE_16_9;   // (the host's, from the blob)
	int dural = 0;            // (the host's Cheats > Dural, from the blob: both sides play it; bit 0 player 1, bit 1 player 2)
	bool red_face = true;     // (the host's Game > Shun's red face, from the blob)
	uint32_t frame = 0;       // frames run since begin

private:
	naomi2::Board &board;
	bool in_boot = false, whole_next = false, began_kept = false;
	struct KeptBoot { uint64_t key; std::vector<uint8_t> state; };
	std::vector<KeptBoot> kept_boots;   // (most recent last, 2 at most: about 90 MB each)
	bool game_loaded() const;
	void run_field();
};

} // namespace vf4net
