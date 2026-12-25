// Game patches the hosts can apply to VF4 Evolution's RAM (outside lockstep checks: vf4run never applies them).
#pragma once
#include <vector>
#include "board.h"
#include "shapes.h"

#include <array>
#include <bitset>
#include <string>

namespace naomi2 {

// Picture shape (shapes.h): the game's own aspect ratio, a 4:3 constant its projection and its view culling both use
// (and the stage camera's, the light rays', and the pond and petal effects'), set to the shape's (as the reference
// emulator's widescreen patch for VF4 Final Tuned does for 16:9). The game then draws and culls its 3D for the wider
// screen, so nothing pops in or out at the sides; the renderer widens only the 3D to match
// (Renderer::widescreen_patched), and 2D stays as it was.
// Written only where RAM holds 4:3 or one of the shapes' values (the game program in place); call every field.
// SHAPE_4_3 puts the original back. Returns whether a wider shape is in force.
bool vf4_shape_patch(Board &board, int shape);

// No network wait at boot (the GD-ROM sets: VF4, Evo and Final Tuned). With no network the games count through a
// network check (3,600 frames) and then show its result for 30 seconds (1,800 frames). The patch makes each game
// see its network as switched off, as an operator would set it, so the check lasts 2 frames, and shows the result
// for 1 frame. Each instruction is written only where RAM still holds the original one; call every field.
// Returns whether the game's patch is in place (false for the Evo cart, which has no network check).
bool vf4_network_patch(Board &board);

// No card readers or network (Final Tuned, VF4 disc, Evo disc): the game's own operator settings (Game Assignments: Network, Advertise
// Connect, Card 1P Use, Card 2P Use) turned off in its record in the battery RAM, so it doesn't show the crossed-out
// card and network icons in the corners all game. The record is the one the reference documents (its CRC at 0x1F8
// and 0x208, its size at 0x1FC, the data twice from 0x218): the four bytes cleared in both copies and the CRC made
// again, once the game has made its record and only when one of them is on. Call every field. True when it changed
// them (the game reads them at its start: from the next start on).
bool vf4_card_patch(Board &board);

// Dural on the select (Cheats > Dural: players, bit 0 player 1, bit 1 player 2): whatever those players pick, they play
// Dural (any slot, any costume). The select's list of slots (12 bytes each: pickable, the fighter's number, a pointer
// to its name, ...) has her in slot 0, not pickable, as fighter 13 (VF4 and Evolution have a place for it on the grid,
// top left, but draw nothing there: no picture, no model). While such a player presses a button that picks (Punch,
// Kick, Guard, Start), the fighter numbers of the slot under their cursor and of slot 0 are swapped, so the pick plays
// Dural; let go, they're swapped back. Whether a swap is in place is read from
// the list itself, so it needs no state of its own (save states and online rollbacks keep it). Call before each
// field, with that field's buttons set: off, any swap is undone. The Evo cart and disc and both VF4 versions; Final
// Tuned, whose list has no slot of hers, its own way (vf4_patch.cpp). True while the list is found.
bool vf4_dural_patch(Board &board, int players);

// Drunk Shun's red face (Game > Shun's red face): Evolution and Final Tuned colour his face by how much he's drunk
// only when the region is Japan; elsewhere the function returns before it. On, that one region test is made to pass
// (its tst r0,r0 becomes sett), so the face reddens on the Export BIOS without the Japan region's warning screen and
// VF.NET card flow; off, it's put back. The first VF4 always reddens it, so has nothing to patch. Call every field (the
// code's in RAM from the boot). True while the code's found in place.
bool vf4_red_face_patch(Board &board, bool on);
// The first VF4's disc: a 2D list's first piece drawn in its own mode, as in every later version (offline, each field)
bool vf4_first_mode_patch(Board &board, bool on);
// Display > Quality > Background detail: Low leaves out the audience and the falling leaves (Final Tuned, Evolution)
bool vf4_detail_patch(Board &board, bool low);

// Cheats > Infinite time and Infinite energy (offline; a start of a training mode): the round's timer (frames left: Final Tuned 0x292558,
// Evolution's disc 0x24CAD8 (its cart's not found yet), and its float copy at +0x1C) held where the round started; and
// a player's life (Final Tuned's: each fighter's record, 0x0C37BA30 and 0x86C on, life at +0x10, its most at +0xF8)
// filled again once a combo's over (a second with no more taken), so the bar shows what it took first. Call every field.
struct Vf4Training { int held = -1; float heldf = 0; int16_t last[2] = {}; int calm[2] = {}; };
void vf4_ranking_patch(Board &board, int mode);   // (Final Tuned's ranking matches: 0 none, 1 when a win ranks up, 2 the game's own)
bool vf4_ranking_now(const Board &board);        // (this match a ranking match: its flags set)
// The fight's own numbers where they're known, to tell two boards of one match apart by (wide_view.h): the round's time
// left in frames (Final Tuned's and Evolution's discs) and each player's life (Final Tuned's); 0 where not
struct Vf4Numbers { int left = 0, life[2] = {}; bool operator==(const Vf4Numbers &) const = default; };
Vf4Numbers vf4_numbers_read(const Board &board);
void vf4_ram_write(Board &board, uint32_t off, const void *v, uint32_t n);   // (main RAM written from outside the game, its page marked as the game's own writes mark it)
bool vf4_training_time_supported(const Board &board);
bool vf4_training_energy_supported(const Board &board);
void vf4_training_patch(Board &board, Vf4Training &t, bool time, int energy /* bit 0 player 1, bit 1 player 2 */);

// Vanessa's costume A on the Evo disc: the disc is marked for Japan only and runs on the Export BIOS (its header's
// region byte set in memory: RomSet::fit_region). Away from Japan the game dresses her costume A otherwise (costume
// B's vest and jeans), and this Japan-only disc hasn't the head for that: no hair, no face, and her head items not
// shown. Matched with the reference on the Japan BIOS (lockstep, 5,200 fields into her fight: identical), where she's
// as made: black top, white hair. The one call that decides it asks the game's region getter (0x0C021180) through the
// constant at 0x0C041D50; that constant is pointed at "rts; mov #0,r0" (0x0C019D38): Japan. The getter's other nine
// callers keep the Export region (one shows the Japan-only warning screen). Call every field (the code's in RAM from
// the boot). True while it's in place.
bool vf4_region_patch(Board &board);
// The prompt over the free side in a game against the computer: "WAITING FOR CHALLENGERS!" on the Export BIOS the games
// run on, 「対戦者 乱入可能」 in Japan. Both pictures are in every version; japanese: the one call that chooses told Japan
// (a Japanese menu's, offline; a YouTube comment, 16 Dec). All five versions. Call every field.
bool vf4_challenger_prompt_patch(Board &board, bool japanese);

// Where the version keeps its music in sound RAM (for Sound > Music and Effects: aica_sound.h's music_base). Each
// stage's track is one long ADPCM sample loaded at the top of sound RAM and played as stereo pairs of channels, a
// couple of seconds at a time; the effects and voices all sit below. Seen (the lowest music, the highest effect):
// VF4 cart and disc 0x5D0000 and 0x4F0000, Evolution 0x5F0000 and 0x540000, Final Tuned 0x640000 and 0x540000.
// 0: not a version known.
uint32_t vf4_music_base(const Board &board);

// Customise (Game > Customise): each fighter's items, costume colours, hair and eyes, as VF.NET gave a card's player.
// The game keeps them in each player's record (0xAC bytes a player, 0x0C31B0DC on Evolution's cart: the fighter at
// +3, two groups of 4 items at +0x26 and +0x2A, two colour words at +0x22 and +0x24, 4 bits of 0-15 each, and hair and
// eyes, 0-3 each, a half of byte +0x44 each group), the two groups for the two costumes. It dresses a fighter from
// there only in Japan and only for a card's player: so the three region tests on that way (items, colours) answer
// Japan and the two card tests pass (5 bytes of code, 2 constants); everything 0 dresses them as made, so nothing
// changes until a look's set. Then each field, each human player's record gets their fighter's look. The first VF4
// (cart and disc) dresses a card's player from the card's own record (items and colours, no hair or eyes; no region
// test): its card tests pass, and its test that the card owns the item. Call every field; null looks: the code as it was.
inline constexpr int VF4_FIGHTERS = 16;   // (the game's own numbers: 0 Akira, 1 Sarah, ... 13 Dural (none), 14 Goh, 15 Brad)
struct Vf4Look
{
	uint8_t item[4] = {};     // the item in each of the 4 places (its number in the fighter's list), 0 none
	uint8_t colour[4] = {};   // 0-15 (Final Tuned 0-19), 0 as made
	uint8_t hair = 0, eye = 0;   // hair 0-2, eyes 0-3 (the game's own ranges: its hair colours are 2), 0 as made
	bool vf1 = false;            // Final Tuned: the fighter's VF1 model (its costume 2 or 3, as a VF.NET card's Shodan and up with P+K)
	uint8_t moves = 0;           // Final Tuned's change moves: bit 0 move A's option 2, bit 1 move B's (clear: option 1, the game's own)
	// A colour of the player's own for each part (0x01RRGGBB; 0: none): the part takes colour value 1's place in the
	// game's colour table, its materials' lit colour this and their shaded one half of it, and its textures shifted to
	// it from their colour as made (vf4_custom_made; vf4_custom_patch). Share codes don't carry it; online looks do
	// (vf4_netplay's extra), the game's side of it then from the value alone.
	uint32_t rgb[4] = {};
	// A hair and an eye colour of the player's own (0x01RRGGBB; 0: none), Evolution's and Final Tuned's: each takes value 1's place
	// (hair or eye is 1), the pixels of its textures the game's own values change recoloured as drawn (recolour.h,
	// vf4_custom_masks; Board::recolours). Local only, as rgb.
	uint32_t hair_rgb = 0, eye_rgb = 0;
	// Costume B's own dressing (the game keeps one for each costume): its items, colours, hair, eyes and own colours,
	// when b_own; else B wears A's, as before (3 Dec, oneframekill: each costume made on its own). The VF1 model and
	// the change moves are the fighter's, not a costume's
	struct Costume
	{
		uint8_t item[4] = {}, colour[4] = {};
		uint8_t hair = 0, eye = 0;
		uint32_t rgb[4] = {};
		uint32_t hair_rgb = 0, eye_rgb = 0;
		bool operator==(const Costume &) const = default;
	};
	bool b_own = false;
	Costume b;
	// (costume 0 A, 1 B: the look with that costume's dressing in A's places, b_own cleared)
	Vf4Look as_costume(int costume) const
	{
		Vf4Look l = *this;
		if (costume == 1 && b_own)
		{
			for (int k = 0; k < 4; k++) l.item[k] = b.item[k], l.colour[k] = b.colour[k], l.rgb[k] = b.rgb[k];
			l.hair = b.hair, l.eye = b.eye, l.hair_rgb = b.hair_rgb, l.eye_rgb = b.eye_rgb;
		}
		l.b_own = false, l.b = {};
		return l;
	}
	// (and that costume's dressing set from l's A places: B's made its own)
	void set_costume(int costume, const Vf4Look &l)
	{
		vf1 = l.vf1, moves = l.moves;
		if (costume == 1)
		{
			for (int k = 0; k < 4; k++) b.item[k] = l.item[k], b.colour[k] = l.colour[k], b.rgb[k] = l.rgb[k];
			b.hair = l.hair, b.eye = l.eye, b.hair_rgb = l.hair_rgb, b.eye_rgb = l.eye_rgb;
			b_own = true;
			return;
		}
		for (int k = 0; k < 4; k++) item[k] = l.item[k], colour[k] = l.colour[k], rgb[k] = l.rgb[k];
		hair = l.hair, eye = l.eye, hair_rgb = l.hair_rgb, eye_rgb = l.eye_rgb;
	}
	bool operator==(const Vf4Look &) const = default;
};
bool vf4_custom_supported(const Board &board);   // (the version has it)
int vf4_custom_colours(const Board &board);      // a color's values, as made included: 16, Final Tuned 20
bool vf4_custom_vf1(const Board &board);         // (the version has VF1 models: Final Tuned)
bool vf4_custom_moves(const Board &board);       // (and change moves: Final Tuned)
bool vf4_custom_hair_eyes(const Board &board);   // (hair and eye colours: not the first VF4)
bool vf4_custom_own_colours(const Board &board); // (colours of the player's own, Vf4Look::rgb: not the first VF4)
bool vf4_custom_own_eyes(const Board &board);    // (hair and eye colours of the player's own, Vf4Look::hair_rgb, eye_rgb: Evolution and Final Tuned)
bool vf4_custom_items_work(const Board &board);  // (the items' models there to be worn: not Evolution's cart)
// The items fighter f can wear in place 0-3 (their numbers, in order), from the game's own list: empty if none (or
// not supported). The first VF4's items, a set of their own, are numbered from 193 (Evolution's and Final Tuned's up
// to 192), so a look made on one never wears the other's.
std::vector<uint8_t> vf4_custom_items(const Board &board, int fighter, int place);
// Those of a fighter's items (vf4_custom_items', any place) that one costume has no model for: the table keeps a kind
// and a model for each costume, and which of the two is which is a byte a fighter (Final Tuned; none known: empty)
std::vector<uint8_t> vf4_items_not_on(const Board &board, int fighter, int costume);
// A part's colour on screen as made (0xRRGGBB, the swatches' value 0; -1 not known), fighter, costume (0 A, 1 B) and
// part 0-3: own colours (Vf4Look::rgb) shift a textured part's texture from it while its textures aren't known (masks
// 2-5, vf4_custom_masks). For every board; any thread.
void vf4_custom_made(int fighter, int costume, int part, int32_t rgb);
// The textures fighter f's costume c's hair (part 0) or eyes (1) change, as its value 1 has them, or its colors' parts
// (2-5) have as made (swatches.cpp): own hair, eye and part colours recolour them. For every board; any thread.
void vf4_custom_masks(int fighter, int costume, int part, std::vector<TexMask> masks);
uint64_t vf4_custom_made_of(int fighter, int costume);   // (what's measured for one, as a number: another once its measures come)
uint64_t vf4_custom_made_changes();   // (a count of them: a look with own colours shown again when it moves)
bool vf4_custom_patch(Board &board, const Vf4Look *looks /* VF4_FIGHTERS of them, or null */, bool both = false /* the CPU's too */,
                      const Vf4Look *looks2 = nullptr /* player 2's, if not the same */,
                      bool same_everywhere = false /* online: own colours from their values alone, not this machine's measures */,
                      bool after_rc10 = true /* online: what the builds after rc10 do otherwise in the game's memory (Final Tuned's VF1 life gauge for
                      Customize's VF1 models; the crossed fighters' own part colours in the costume they were chosen for), where both have it.
                      vf4_cards_patch's long_comments is the same, the other way round */,
                      bool vf1_kept = false /* offline play: the VF1 model from stage to stage against the computer */);

// A fight as it stands, for Game > Items earned by playing (src/host/unlocks.h), read each field: the fight's phase
// (vf4_fight_phase's, Evolution's numbers: 9 a round's Ready, 12-14 its end, 15 the match's end), each player at the keys or not
// (as vf4_custom_patch tests it: at 15 the loser's has gone), their fighter (their record's +3; the first VF4's, the
// byte its fight's loading reads) and the rounds they've won this match (two bytes, then the last round's winner, 0xFF
// none yet, and the match's: 0x0C241BFC on Evolution's cart, 0x0C24CB50 its disc, 0x0C2925D0 Final Tuned, the first
// VF4's 0x14 after its human word, as Evolution's are; found counting a match's rounds in versus and against the
// computer). False for a version without them.
struct Vf4Fight { uint32_t phase = 0; bool human[2] = {}; int fighter[2] = {}; int rounds[2] = {}; };
bool vf4_fight_read(const Board &board, Vf4Fight &f);

// The card panels (Game > Progress shown where the arcade showed a VF.NET card's player): what's on screen. screen 0
// neither; 1 the select, its PERSONAL DATA frames at the top (empty without VF.NET), through the versus that ends it;
// 2 a fight (round_start: the first round's Ready). The game's mode word (2 the select, 3 the game) sits 12 bytes
// before its phase word (vf4_fight_phase_at): the select's frames stay up through the game's phases 0-4. Each player
// at the keys, and their fighter: the one under their cursor on the select (vf4_select_at), else the one they play.
// Final Tuned and Evolution; false for the first VF4.
struct Vf4Screen { int screen = 0; bool round_start = false; bool human[2] = {}; int fighter[2] = {-1, -1}; };
bool vf4_screen_read(const Board &board, Vf4Screen &s);

// For Game > Customise's preview (a second board of its own, taken to a fight): the select's slot list and the
// players' cursors (vf4_dural_patch's), and the word saying which part of a fight the game's in (its mode table's
// GAME_* order: 6 GAME_APPOSE_INIT and 7 GAME_APPOSE_DISP the fighters' entrances, 8 GAME_ROUND_INIT). False / 0 for a
// version without them.
bool vf4_select_at(const Board &board, uint32_t &slots, uint32_t &cursors);
bool vf4_first_mode(const Board &board, uint32_t &mode, uint32_t &phase);   // (the first VF4's game mode, 2 the select, 3 a fight, and its phase as it has it; false on the others)
uint32_t vf4_fight_phase_at(const Board &board);   // (Evolution's and Final Tuned's word; 0 for the first VF4, a byte)
// The phase as Evolution numbers it, whatever the version (the first VF4 has no GAME_APPOSE_INIT: from its 6 on, one
// more), and set (the first VF4's 6, the entrances, for Evolution's 6 or 7); known: the version has one
bool vf4_fight_phase_known(const Board &board);
// Final Tuned's stage select is up (the select's game mode, 2, at phases 5-7: the stage grid over a picture of the
// stage; with Stage select on Random the select goes from 4 to 11 without it). The host fills the widescreen sides
// with that picture blurred, as its edges carried out came smeared.
bool vf4_stage_select_up(const Board &board);
// A character select is up, with a player at the keys (Evolution and Final Tuned: vf4_screen_read's select; the first
// VF4: its fight phase 255 with a player in, its attract and coin-in having none). Its widescreen sides are the game's
// own art carried out, covered as it should be: never blurred for a detailed edge (Renderer::smear_sides)
bool vf4_select_up(const Board &board);
uint32_t vf4_fight_phase(const Board &board);
void vf4_fight_phase_set(Board &board, uint32_t phase);
// Evolution's count of a round's "Ready" (fight phase 9): down a field at a time, the fight starting below 0 (101 left
// once the round's call is over); held, the fighters stay in their stance, breathing, for as long as it's held. 0 for a
// version without one.
uint32_t vf4_ready_count_at(const Board &board);
// The fight's stage (Customize's Stage choice, for the preview): the word the fight's loading reads as it loads the
// stage (its number, as the stage list at 0x0C306C88 on Final Tuned (Evolution: 0x0C2B0540 the cart, 0x0C2B8314 the
// disc) numbers them; the same numbers on all three), set by the pick from the CPU's route, read once the loading's
// begun. Final Tuned 0x2926DC, Evolution 0x241D2C the cart, 0x24CC80 the disc; 0 for a version without one.
uint32_t vf4_stage_at(const Board &board);
// The stages a fight can be on, in the order Customize offers them (the game's numbers, as vf4_stage_at's; the
// debug, test and PS2 entries left out). The internal names are the stage list's own (the arcade shows no names). The
// VIP room (18) is one a versus fight doesn't set up (it draws garbage): Customize leaves it out.
struct Vf4Stage { int number; const char *id; };
const std::vector<Vf4Stage> &vf4_stages();
// Where a fighter stands (x, y up, z): their fight work's (pointed to from 0x0C29F9F0 + 4 x player on Final Tuned,
// +0xA8 in it; Evolution's from 0x0C25CE18 the cart, 0x0C267AB4 the disc, +0xA4). The stages start them differently:
// most 1 either side of x 0 on a floor at 4, some on a floor higher up (12.6), the other way round, or along z.
// False for a version without one (or no fight loaded).
bool vf4_fighter_pos(const Board &board, int player, float pos[3]);
// Evolution's fight camera (found by its numbers at a round's start: the eye 3.45 from the point looked at, 5 up, a 45°
// view): set each field, before the game draws, it's the camera the preview looks through. eye: x, y (up), z; at:
// the point looked at; fov: the view's height in degrees. The fighters stand at the start of a round 1 either side
// of x 0 (player 1 at -1), facing along x. False for a version without one.
bool vf4_camera_set(Board &board, const float eye[3], const float at[3], float fov, const float *eased = nullptr);
// The fight camera as the game has it this field (its eye and the point it looks at). The game reads the stick as
// the screen shows the fighters (right is toward whoever is on the right), so a camera that puts player 1 on the
// other side of the screen from the game's own changes how the fight goes. False for a version without one.
// (to: the eye where it is on its way to eye, the one the screen shows, 3 floats; fov the view's height: either may
// be null; vf4_camera_set's eased the same)
bool vf4_camera_get(const Board &board, float eye[3], float at[3], float *to = nullptr, float *fov = nullptr);
// The round's start turns the fight camera's eye round the point looked at, each field, after vf4_camera_set's
// write (its own sweep, 3.45 from the point: the preview's picture shook up close, the two pulling apart). Held, the
// call that turns it is a nop, the eye left where vf4_camera_set put it (the preview's board only). Found by its code
// (the disc's at 0x0C02A0E4); false if it isn't there.
bool vf4_camera_hold(Board &board, bool on);

// Final Tuned's own card panels (Card > Card panels, Cards: Final Tuned's): a VF.NET card in each player's reader, made
// by this program in the card's own format (its 108-byte record after the reader's 20, two CRC-16s, polynomial 0x8005,
// as the game formats a blank card), so the game draws the select's PERSONAL DATA box, the fight's name plate with its
// RING NAME and brush-written rank, the emblem under it, and the first round's band with the team and record, all
// itself, offline: the card's player data is on the card. The card's switches (Card 1P/2P Use) stay off in the battery
// RAM (vf4_card_patch); the copies the game reads them into at its start are set in RAM instead (0x0C375B00 a player),
// and the card service's hours made always open. VF.NET's team name, which no card holds, written where the game keeps
// the one VF.NET sent (0x0C41F2E0, 21 bytes a player). A card locks the select's cursor to its fighter (card_flags,
// 0x0C37E40C a player, bit 0x10: the select then shows the card's PERSONAL DATA); follow: the stick moves the card's fighter instead, in
// the game's copies of the card (card_records 0x0C37E4F4, 0x1E0 bytes a player; card_images 0x0C37E8B4, 0x68), with
// that fighter's rank and record, and the cursor goes with it, so each fighter shows their own. Out of the reader at a game's end (the game lets it go), the
// card goes back in made afresh; till the game writes to it, it's made again each field. Final Tuned and Evolution's
// disc (vf4_patch.cpp's CardsAt has each one's places).
// (level: 0-9 kyu, 10-19 dan, 20-30 the titles; promote: a match won against a person takes this program's rank up,
// the card set so the game's own rule does the same, its promotion match and RANKING MATCH shown: vf4_patch.cpp)
// points: online alone (-1: not known), the rank points behind the level, counted on both sides as each match ends
// (Adapter::count_match_end), so the card in the game goes up a rank between rematches too
struct Vf4CardFighter { int level = 0, wins = 0, losses = 0; bool promote = false; int points = -1; };
// Final Tuned's titles (称号: 「迅雷」, 「連撃名人」 ... with their LV, at a round's start under the energy bar), a
// fighter's: 8 kinds (7 used), each a level (0 none, up to 7) and three point counts, and the games counted (the game
// judges a level up from 20 on); god: the ninth, above them all; show: kept as the game had it (Vf4Card::title_show
// picks the one shown).
// VF.NET kept these and sent them before a fight; here they're the player's, written where the game keeps what it
// sent (0x0C4313C4, 0xAC bytes a player) once a card's player is in a fight, and what a versus between two cards
// added (the game counts the points and judges the levels itself) handed back at its end (Vf4Card::titles_new).
struct Vf4CardTitles
{
	uint8_t games = 0, show = 1;
	bool god = false;
	uint8_t level[8] = {};
	uint16_t pt[8][3] = {};
	bool operator==(const Vf4CardTitles &) const = default;
};
struct Vf4Card
{
	bool on = false;
	std::string name, team;    // (the game's letters: A-Z, 0-9 and signs; up to 20 each)
	std::string comment;       // (Final Tuned: said in the bottom bar as the fight's intro starts, as VF.NET's PR was; up to 24, plain ASCII)
	int emblem = 0;            // 0 none, 1-174
	int fighter = 0;           // the card's own (not follow)
	int plays = -1;            // the games played, all of them, the computer's too: the panel's PLAYS (-1: the records' below, against people:
	                           // online, where that's all that's sent)
	bool follow = false;
	std::array<Vf4CardFighter, VF4_FIGHTERS> fighters{};
	std::array<Vf4CardTitles, VF4_FIGHTERS> titles{};
	// the title shown: -1 the highest level's (the game's own pick), -2 none, 0-6 that kind's (the game's order:
	// combos, chickens, throws, reversals, aggression, guarding, punishes), the highest's if it has none yet
	int title_show = -1;
	// (out: a versus's titles, fighter titles_fighter's, as they are now, to be kept; the host clears titles_new)
	bool titles_new = false;
	int titles_fighter = 0;
	Vf4CardTitles titles_out;
	// (the game's title record as last seen while a fight had it, and whose)
	bool title_seen = false, title_versus = false;
	int title_faked = -1;   // (the kind shown at LV.1 though not earned (title_show): its level not kept from the fight)
	int profile = -1;       // (whose card it is: the host's profile number, -1 none said)
	int title_epoch = 0;     // (and its resets then: Vf4Card::epoch)
	int title_profile = -1; // (whose it was as the fight began: its titles go back only if it's still theirs)
	int title_fighter = 0;
	uint8_t title_rec[0xAC] = {};
	uint32_t held = 0;         // (follow's: the stick last field, and how long it's been held)
	int repeat = 0;
	uint8_t made[128] = {};    // (the card as last made: the game's once it differs)
	std::string made_name;     // (whose card it was made as: another profile's, the card's taken out a moment and put back,
	int out = 0;               //  so the game reads its name again; out: fields left out)
	// Offline only (Final Tuned; never set online, where the cards are each side's as sent): the card holds what the
	// profile owns, each fighter's items (owned: by their number) and challenge coins (0-3), and what the game itself
	// gives (arcade missions, challenge coins, a versus's treasure: vf4_card_awards) is read back from its record as it
	// happens. award_new: an award to keep (the host clears it); its fighter, items, coins (-1 the same) and money (G)
	bool items = false;
	// (name_typed: the name written as typed, lower case and kana in the game's EUC; else upper case ASCII, as older
	// builds write it: online only when both sides' builds write it so, or the two cards' bytes differ)
	bool name_typed = true;
	std::array<std::bitset<256>, VF4_FIGHTERS> owned{};
	std::array<uint8_t, VF4_FIGHTERS> coins{};
	bool award_new = false;
	int award_fighter = 0, award_coins = -1, award_money = 0;
	std::vector<uint8_t> award_items;
	// epoch: the profile's own count of resets (Progress > Reset progress, Delete profile), the host's: a card made under
	// another (made_epoch) shows none of the profile's items on follow, and the host keeps nothing it gives back
	int epoch = 0;
	// (the card's state as last made or seen: what's read back is only what the record has beyond it, each fighter's
	// items and coins, so nothing the card already showed counts again, whatever the profile holds now)
	int money_seen = 0;        // (the record's fight money, 50 G units)
	int made_profile = -1;     // (whose profile the card was last made from: its awards go there)
	int made_epoch = 0;
	std::array<uint64_t, VF4_FIGHTERS> seen_bits{};
	std::array<uint8_t, VF4_FIGHTERS> seen_coins{};
	uint32_t seen_valid = 0;   // (a bit a fighter: seen_bits and seen_coins set)
	uint32_t coins_own = 0;    // (a bit a fighter: its coins on the card the made profile's, so a change is theirs)
};
// A card's text as the game shows it: a name or team its letters upper case, any it hasn't a space (card_make's);
// comment: as typed, the signs it borrows for its own letters and any past ASCII a space (the comment's own)
std::string vf4_card_shown(const std::string &text, bool comment);
// A card's name (the profile's, as typed: UTF-8) as the card keeps it, in the game's Japanese (EUC: Final Tuned and
// Evolution draw it so, lower case, signs and kana as the arcade's cards had them): an ASCII letter or sign 1 byte,
// a full-width hiragana or katakana (and ー ・) 2. Its bytes, -1 if a letter isn't one of them
constexpr int VF4_CARD_NAME_BYTES = 19;
int vf4_card_name_bytes(const std::string &utf8);
int vf4_card_comment_bytes(const std::string &utf8);   // (a comment's: the same letters but the borrowed ASCII ones, -1)
constexpr int VF4_CARD_TEAM_BYTES = 20, VF4_CARD_COMMENT_BYTES = 24;   // (a team's and a comment's bytes in the game)
bool vf4_card_name_letter(uint32_t code);   // (one a card name can hold)
std::string vf4_card_name_shown(const std::string &utf8);   // (as the card shows it: what it can't hold as spaces)
bool vf4_cards_supported(const Board &board);
int vf4_cards_format(const Board &board);   // (the version's card: 4 Final Tuned's, 2 Evolution's (the disc); 0 none)
void vf4_card_make(const Vf4Card &c, uint8_t out[128], const uint8_t *ram = nullptr /* main RAM: the game's rank table */);
// Call every field (outside lockstep: offline only); true while it's in force (Final Tuned, the game in place)
// (english: the first VF4's panel's words. long_comments: Final Tuned's comments as rc10 has them, both from the first entrance till
// the round starts: online with an rc10)
bool vf4_cards_patch(Board &board, Vf4Card (&cards)[2], bool english = true, bool long_comments = false);
void vf4_cards_boot_patch(Board &board);
void vf4_cards_none_patch(Board &board);   // (a match with no cards: the readers out of use, each frame)   // (an online match's boot: the readers in use, the cards not yet)
// Final Tuned's own item awards, offline (docs/ITEMS-RESEARCH.md). vf4_card_item_bit: the card's bit for fighter f's
// item (the game's table, read from RAM), -1 none (not one a card can hold, or not Final Tuned). vf4_card_awards: the
// items the game itself gives fighter f with a card and no server (challenge coins and what comes after them, the
// arcade missions' prizes, a versus's treasure; treasure false: those one player can get alone, the treasure's
// left out), each with a card bit; empty on another version.
int vf4_card_item_bit(const Board &board, int fighter, int item);
// What a player's card holds now in the game (Final Tuned: read only, nothing written): its fighter, item bits and
// fight money count (+0x52's two 6-bit counts, 50 G each); false while no card's read in for that player. Online
// the host reads its own side's prizes (a versus's treasure) from it, the cards there holding no items
bool vf4_card_prize_read(const Board &board, int player, int &fighter, uint64_t &bits, int &money);
// Whether the game gives them: Final Tuned, its tables in place (free play too, offline: vf4_missions_patch)
bool vf4_card_awards_on(const Board &board);
std::vector<uint8_t> vf4_card_awards(const Board &board, int fighter, bool treasure = true);
// Where each of fighter f's items comes from in Final Tuned's own tables, by item number (256): 1-3 a versus's treasure,
// its tier (1 the commonest, 3 the rarest), 4 a prize the game gives one player (the missions', the coins' and the
// list after them), 0 none of them (VF.NET's shop, quests and Battle Arena gave it). Empty on another version, or
// before the tables are in place. For the host's shop (its prices by these: vf4play.cpp)
std::vector<uint8_t> vf4_item_sources(const Board &board, int fighter);
// Arcade missions, a versus's treasure and challenge mode's coins, offline: the mission picker's network test
// (0x0C0983F2) and its free-play test skipped, and challenge mode's free-play test, so the game runs them with the
// profiles' cards as it did with VF.NET's, on free play too; and the coin's chance VF.NET's revival server gave
// (ticket_get 100, not the game's own 8). Call every field offline (on: patched; off: the game's
// own put back); never online, where the boards start from the disc and run without it
void vf4_missions_patch(Board &board, bool on);

// The card screens' small text in English, in the game's own letters (docs/CARD-TEXT-TRANSLATION.md): the card
// messages pointed at English strings (drawn in the game's half-width font), 「チーム」 as TEAM, and the PERSONAL DATA
// labels (勝, 敗, 勝率 ...) made again from the font's own glyphs. Final Tuned's. Nothing of the game's kept anywhere
// but here, at run time: what it replaced, put back when it's turned off.
struct Vf4CardText
{
	bool msgs = false, team = false;          // (in force)
	std::vector<uint8_t> strings;             // (the moved strings' bytes as they were)
	std::vector<std::pair<uint32_t, uint32_t>> ptrs;   // (each message's pointer's place and what it was)
	std::vector<std::pair<uint32_t, uint32_t>> ours;   // (and what it is now: the game's back after a reset, if not)
	std::vector<std::pair<uint32_t, uint32_t>> places; // (the strings moved: where and how long, their bytes in strings)
	std::vector<uint8_t> atlas, atlas_en;     // (the labels' texture as the game has it, and in English)
	std::vector<uint8_t> font, font_lang;     // (the game's text font, and with the language's letters past ASCII)
	int lang = 0;
	uint32_t tick = 0;
};
// Call every field (offline, as vf4_cards_patch): on, English; off, the game's own put back
// (tick: the field's number to time its video RAM swaps by, a match's frame online so both sides swap on the same;
// -1 its own count)
void vf4_card_text(Board &board, Vf4CardText &t, bool on, int64_t tick = -1, int lang = 0);
// Card text's language for a menu language's code (en, de, es, fr, it, pl, pt-BR, tr; another: 0, English)
int vf4_card_text_lang(const char *code);

// Challenge mode's own text (Final Tuned): its goals, notes, results and the quit question, and the arcade's bonus
// missions (30, with a card in), in English, in the game's
// own half-width letters. Call every field, offline: on, English; off, the game's own put back
struct Vf4ChallengeText
{
	bool on = false;
	std::vector<std::pair<uint32_t, uint32_t>> ptrs;    // (each pointer's place and what it was)
	std::vector<std::pair<uint32_t, uint32_t>> ours;    // (and what it is now: the game's back after a reset, if not)
	std::vector<std::pair<uint32_t, uint32_t>> places;  // (the strings written over: where and how long)
	std::vector<uint8_t> saved;                         // (their bytes as they were)
	struct Missions { bool on = false; std::vector<std::pair<uint32_t, uint32_t>> ptrs, ours; std::vector<uint8_t> saved; } missions;   // (the arcade's bonus missions, the same)
	struct Route { std::vector<uint8_t> was, en; std::vector<uint32_t> at; uint32_t next = 0; } route;   // (the route screen's instruction: its texture as it was and in English)
};
void vf4_challenge_text(Board &board, Vf4ChallengeText &t, bool on);

} // namespace naomi2
