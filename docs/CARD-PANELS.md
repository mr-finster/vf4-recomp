# Card panels

On the arcade, a VF.NET card player's name, rank, title and record showed in the game's own panels: the select's
PERSONAL DATA boxes (Final Tuned) and under the energy bars in a fight. This port shows each player's profile name and
the fighter's rank and record from Progress (`src/host/unlocks.h`) in the same places, drawn by the host over the game.

## What the game does (Final Tuned, found headless)

- The panels are filled only from VF.NET, not from the card. The card holds 128 bytes. On a real cabinet, reading a card
  starts an HTTP exchange with the VF.NET servers (`cmd=start`, `cmd=select`, `cmd=end`; the game's network library,
  its URLs and form fields are in the program as text). The reply's keys (`ring_name_1p`, `clan_name_1p`, `user_1p`,
  `disp_1p`, `nickname_lv_1p`, `nickname_pt_1p`, `ranking_point_1p`, `tec_1p`, `equip_1p`, `color_1p` and more, each
  for 1p and 2p: a table at 0x0C1879C0) are parsed and handed to one function each (0x0C07CB20 on), which fill each
  player's record.
- Each player's record: 0x1E0 bytes at 0x0C37E4F4 + 0x1E0 x player (getter 0x0C089460). +0x104 (a word) is 1 while a
  card's player is in; +0x1C on is the look record Customize already uses (0x68 bytes at 0x0C37E8B4 + 0x68 x player).
  Without a card every byte past +0x04 is 0.
- Each player's card state: a word at 0x0C37E40C + 4 x player (bit 0 a card read, then 0x00040004 once its record is
  in); the card manager (0x0C082A20) runs every field. Forcing +0x104 and the state word on the select draws nothing:
  the panels' contents come with the server's reply, and nothing reads the record's text fields without it.
- Names and titles aren't text in the program: the name uses a character map of its own (`a0=0 ... az=35` in the
  network test), and titles such as 連撃師範 are numbered (`nickname_lv`, `idnm illegal` in `nickname.c`), drawn from the
  game's pictures. So the game itself could only show names in its own letters and titles from its own Japanese list;
  the program has no English titles.
- Export (the region this port runs) has the same empty PERSONAL DATA boxes and draws them the same way.
- Evolution's select has no such boxes: its card data showed elsewhere. Its fight HUD is Final Tuned's.

Filling the game's own panels would mean answering its HTTP requests with a made-up VF.NET reply inside its network
library: a large job, limited to its own letters and Japanese titles. The host draws them instead.

## What the port does

- `vf4_screen_read` (`src/naomi2/vf4_patch.h`): the select or a fight, from the game's mode word (2 the select, 3 the
  game) 12 bytes before its phase word (0x0C24313C on Final Tuned, the same offset on Evolution's cart and disc). The
  select's boxes stay up through the game's phases 0-4 (the "Goh x Brad" screen); phase 9 with no rounds won is the
  first round's Ready. Each player at the keys, and the fighter under their cursor on the select, else the one they play.
- `game_menu::set_panels` (`src/host/menu.h`): each player's panel over the game's 4:3 2D (a wider shape widens only
  the 3D): on Final Tuned's select inside its PERSONAL DATA boxes (name and rank badge above the box's line, rank and
  record below, clear of the 1P and 2P tabs); on Evolution's select a dark plate of its own under CHARACTER SELECT; in a
  fight a line under each side's name, with the rank's title and the record larger at the first round's Ready.
- Rank names and the record line are in all 13 languages (`UN_PANEL_RECORD`); a profile with no name shows as
  "Profile N". Dural has no progress: her player's panel shows the name only.

## The arcade's own graphics

The panels are drawn in the game's own art, read at run time from the player's game image (`src/host/card_art.cpp`;
nothing from it is kept or in this repo). The image packs its files at 0x100 boundaries, each name at +0x80 and its
data from the next 0x100 (size at the header's +0x0C); each `spr_*.bin` is raw PVR textures, listed (size, format,
address) in a table in the program, its sprites cut by the drawing code. Evolution and Final Tuned share the layout.

- `spr_name.bin` texture 0 (512 x 128, ARGB4444 twiddled): the blue italic letters, ASCII from the space in 32 x 32
  cells, 16 a row. Names and the record (Evolution) in these.
- `spr_card.bin` (Final Tuned only, 128 x 128): the PERSONAL DATA box's own atlas: its 1P and 2P tabs, the labels 総試合数,
  経験値, 試合数, 勝利数, 勝率, 勝, 敗, 回, %, カード残 and digits 0-9. The record as the arcade had it: 85勝 30敗 勝率74%.
- `spr_game.bin` textures 99 and 100 (256 x 256 VQ) and 101 (256 x 128): the fight's brush-written kanji, 5 a row:
  一 to 十, 級, 段, 初, 覇, 王, 名, 拳, 帝, 闘 (99), 小 (100), 武 智 聖 将 強 猛 者 (101): every rank of the ladder, 十級 to
  覇王. The titles (称号, such as 連撃師範) are other sheets of single kanji (`spr_nick_syou.bin` 64 x 64,
  `spr_nick_game.bin` 32 x 32) with level gems (`spr_nick_comm.bin`); Progress has no titles, so they aren't used.
- The sheets pack glyphs closer than their cells (sheet 101's are 48 wide, not 51.2; strokes reach into the next
  cell), so each glyph is cut out on its own: its strokes (texels joined 8 ways) go to the glyph whose largest stroke
  is nearest, and only those texels are copied into an atlas of their own. The labels and digits are boxes measured
  from spr_card.bin's texels, set bottom to bottom. `tools/cardsheet` draws every rank on its band and every digit
  from a game image (vf4shot's VF4_ROMDUMP), to check them. Ranks always show in kanji, whatever the language, as Japanese cabinets had them; `VF4PLAY_CARD_LETTERS=1`
  draws them in the game's letters instead (tests). Another version, or files not where expected: the host's own
  panels (`game_menu::set_panels`).

## Online

Both panels show online. Each side sends its profile's name and every fighter's rank, wins and losses with the looks
in the handshake, and draws the other side's panel from them; this session's online matches are added to both (they
aren't scored in Progress). The panels are the host's drawing, not the game's, so both boards' RAM stays identical.
Details, and what was decided: docs/CARD-PANELS-DATA.md.

## Screens

Headless runs of vf4play (Export, 1280 x 960 window, seeded profiles SHINOBI and TETSUJIN): Final Tuned's select and
first round, Evolution's select and first round, and Final Tuned's select in Japanese.
