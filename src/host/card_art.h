// The card panels in the arcade's own graphics (docs/CARD-PANELS.md): its letters, digits, labels and brush-written
// ranks, read at run time from the player's own game image (nothing from it is kept or in this repo) and drawn over
// the game where VF.NET's card panels were. Evolution and Final Tuned share the files; Final Tuned alone has the
// select's PERSONAL DATA labels (spr_card.bin).
#pragma once
#include <SDL3/SDL.h>

#include <cstdint>
#include <string>
#include <vector>

namespace card_art {

// Final Tuned's emblems, for a picker (spr_emb.bin, from the player's own game image: 32 x 32 twiddled, 2 KB each),
// each one's pixel format from the game's own texture list (table: its 16-byte entries, count of them, as the game
// has them in RAM). A sheet of EMBLEM_COLS across, emblem n (1-based) at cell n - 1; null if they're not there.
constexpr int EMBLEM_COLS = 16;
SDL_Texture *emblem_sheet(SDL_Renderer *ren, const std::vector<uint8_t> &rom, const uint8_t *table, int count);

// Final Tuned's title pictures (spr_nick_comm.bin, from the player's own game image: 17 of 64 x 64 4444, twiddled), in
// a row: 0-7 the level gems (bronze, gold, white, silver; large and small), 8-16 the kinds' black and white pictures
// (a bull, a chicken, fists, a shield, a shield in fists, a burst, a money bag, a throw, a throw outlined); null if
// they're not there
constexpr int TITLE_PICS = 17;
SDL_Texture *title_sheet(SDL_Renderer *ren, const std::vector<uint8_t> &rom);

// What a player's panel shows
struct Panel
{
	bool on = false;
	std::string name;           // (shown in the game's letters: A-Z, 0-9 and its signs; others as spaces)
	int rank = -1;              // (unlocks.h's 0-30; -1 none)
	std::string rank_text;      // the rank in the language on (English: drawn in the game's letters)
	int wins = 0, losses = 0;
	bool card = true;            // (Card > Card panels off: only the streak)
	bool edited = false;         // (progress changed outside the program: EDITED for the record, no rank)
	int streak = 0;              // (a Rooms 2 room's run of wins at its table, "3 WINS" in a fight as VF1-VF3's: 0 none)
};

struct Glyph { int tex = -1; SDL_FRect src{}; float dy = 0, ref = 1, dx = 0; };   // (its box in its cell: dy below the cell's top, dx right of its left; ref the height it's scaled by)

class Art
{
public:
	~Art();
	// The graphics from the game image (cart.rom: the decrypted GD-ROM image); false if they aren't there (another
	// version, or files not as expected): the host's own panels then
	bool load(SDL_Renderer *ren, const std::vector<uint8_t> &rom);
	bool ok() const { return m_ok; }
	bool has_labels() const { return m_labels; }   // (Final Tuned's 勝, 敗, 勝率 and digits)
	// Each player's panel over the game's 4:3 picture (window pixels): screen 1 the select (framed: Final Tuned's
	// PERSONAL DATA boxes; else a plate), 2 a fight (round_start: the rank and record larger). kanji: the rank in the
	// game's brush-written kanji (else rank_text in its letters).
	void draw(SDL_Renderer *ren, int screen, bool round_start, const Panel (&p)[2], const SDL_FRect &game, bool framed, bool kanji);
	// A record in Final Tuned's digits and labels: 0-9, W 勝, L 敗, R 勝率, M 試合数, %, space; 0 without them
	float record_text(SDL_Renderer *ren, const std::string &s, float x, float y, float h, float k, const SDL_FRect &g, bool right = false);
	// The arcade's rank-up banner (Evolution and Final Tuned: spr_game_mes.bin's pieces, as its ranking matches show
	// it): a black plate with the new rank and に昇格 in the brush-written kanji, RANKING MATCH and its laurels under
	// it, over the game's 4:3 picture at the winner's screen's place; a its opacity (0-1)
	bool has_promotion() const { return m_promo; }
	void promotion(SDL_Renderer *ren, int rank, const SDL_FRect &game, float a);
	void lost();   // (the renderer's textures gone: made again at the next load)

private:
	bool m_ok = false, m_labels = false, m_promo = false;
	SDL_Renderer *m_ren = nullptr;
	SDL_Texture *m_tex[8] = {};   // (letters, labels, three kanji sheets, the gold gem; 6: each kanji and label cut out on its own; 7: the rank-up banner's pieces)
	Glyph m_ascii[96];        // (from space)
	Glyph m_kanji[3][25];     // (the three brush-written sheets, by cell)
	Glyph m_win, m_loss, m_rate, m_pct, m_games, m_digit[10];
	float text(SDL_Renderer *ren, const std::string &s, float x, float y, float h, float k, const SDL_FRect &g, bool right, bool measure = false);
	float glyphs(SDL_Renderer *ren, const std::vector<const Glyph *> &gs, float x, float y, float h, float k, const SDL_FRect &g, bool right, float gap, bool measure = false, bool centre = false);
};

} // namespace card_art
