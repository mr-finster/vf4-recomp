# Translating the game's own Japanese (card screens): research

What a later "game text in your language" setting would replace, where each piece comes from, and how closely a
translation can match the arcade's look. Final Tuned measured; Evolution shares the files it has. Nothing here is
built yet. The game's art itself never goes in the repo: replacements are drawn at run time from fonts we ship.

## Where the Japanese is

Each `spr_*.bin` in the game image is raw PVR textures; the program's texture list for each sprite set (16 bytes a
texture: width, height, pixel format, layout, and the texture's address; the first one's address is the file's start)
says where they are. Final Tuned's lists (main RAM offsets): set 6 `spr_game.bin` 0x30B7F4 (108 textures), set 7
`spr_game_mes.bin` 0x30C860 (20), set 41-45 `spr_nick_comm/game/syou/sk_obi/sk_base.bin` 0x317A5C, 0x3181A8,
0x318AE0, 0x318F2C, 0x319034, set 60 `spr_card.bin` 0x31D580, set 80 `spr_emb.bin` 0x321664 (the 174 emblems).
Layouts: 1 twiddled, 3 VQ (256 codes of 2 x 2 texels), 0x0D twiddled rectangle; all ARGB4444 (16 alpha steps).

| What | Where | How it's made |
|---|---|---|
| Rank kanji (五級, 三段, 覇王 ...) on the plate and band | `spr_game.bin` 99, 100 (VQ), 101 | white brush (kaisho), ~45 px in 51.2 px cells; strokes 2-7 px, edges 1.2-2.2 px |
| 段位認定戦, に昇格 (the RANKING MATCH banner) | `spr_game_mes.bin` 3, 4 | white brush (gyosho), ~60 px; strokes 2-3 px, edges 1.3 px |
| RANKING MATCH subtitle, laurels, bars | `spr_game_mes.bin` 2 | small serif caps, letter-spaced (already English) |
| Titles (阿修羅, 連撃高弟 ...) | `spr_nick_syou.bin` (54 kanji, 64 x 64), `spr_nick_game.bin` (79, 32 x 32) | black bold Mincho, a white glow: alpha 166, 121, 56, 26, 17 at 1-5 px from the ink (73% at most) |
| Title kinds' icons, level gems, LV digits | `spr_nick_comm.bin`, `spr_nick_sk_*.bin` | pictures (no text to translate but LV) |
| PERSONAL DATA labels (勝, 敗, 勝率, カード残 ...) | `spr_card.bin` | small label pictures |
| Card messages (試合結果をセーブしています ...) | the game's own text font | strings; the font has Japanese and basic Latin only |

The banner and the titles are laid out by the game a kanji at a time (sprite positions in code), so a translation
can't swap glyph for glyph: the whole line ("PROMOTED TO 3RD DAN", "IRON ARM") is drawn as one strip in the
line's place, the game's own frame, laurels, gem and animation kept.

## The experiment (English drawn to match)

Text rendered large (CoreText), scaled to the arcade glyph's size (Lanczos), softened by a measured blur, given the
style's own treatment, then rounded to 16 alpha steps and, for the rank sheets, VQ-compressed (k-means, 256 codes of
2 x 2) as the arcade's are. Measured against the originals:

| Style | Edges (ours / arcade) | Strokes (ours / arcade) |
|---|---|---|
| Rank brush, 34 px caps, blur 0.5 | 1.9 / 1.2-2.2 px | 4 / 2-7 px |
| Banner, 36 px caps | 1.3 / 1.3 px | 4 / 2-3 px |
| Title, 32 px caps, the measured glow | 5.2 / 3.8-4.5 px | 4 / 3 px |

So size, softness, glow, colour depth and compression can be matched by measurement. What doesn't match yet is the
letterforms: the rank and banner kanji are brush-written, and the test fonts (this Mac's Hiragino Mincho, Baskerville)
are clean serifs. The titles' bold Mincho + glow translates well with a bold serif. Next: an open-licensed brush-style
Latin (and Cyrillic, Hangul, Chinese) font for the brush styles, chosen by eye against the sheets, and the same
measurement for each language's script.

## The small text: the game's own letters (decided: the brush lettering stays Japanese)

Only the small text gets translated (records, labels, messages), and it can be done in the game's own letters, so it
reads as if Sega had localised it:

- **The game's text font** (`spr_asc.bin.gz`, sprite set 1, list 0x30762C: 29 VQ textures of 256 x 256 and two of
  128 x 128) is a whole JIS X 0208 font (about 16 px): kana, the kanji, full-width Latin, digits, Greek and Cyrillic;
  texture 29 is a crisp 8 x 16 half-width ASCII set, every printable character. Not in it: accented Latin (é ñ ü ç ł ğ
  ...), Hangul, simplified Chinese.
- **The card messages** are EUC strings (0x236800-0x2370B0) behind a table of 20-byte entries, a pointer in each (the
  saving message's at 0x187C1C, 「勝てば昇格」 0x187D84, 「昇格戦」 0x187D98, the P+K+G renewal hint 0x187E10 ...): pointed
  at plain ASCII they're drawn in the half-width set, the game's own style (full-width letters come out too wide).
  「チーム」 on the round 1 band is a string of its own (0x21B898).
- **The record labels** (勝, 敗, 勝率, 経験値, カード残, 回, 総試合数, 試合数, 勝利数) are pictures in `spr_card.bin`
  (128 x 128, 4444 twiddled, each about 15 px a character). English ones made of the ASCII set's glyphs, set into the
  same boxes (勝 W, 敗 L, 勝率 AVG, 経験値 EXP, カード残 PLAYS, 回 nothing, 総試合数 and 試合数 GAMES, 試合 GM, 勝利数
  WINS), swapped in video RAM (the renderer takes textures by content), are drawn by the game in their places.

Tried live on Final Tuned (vf4shot's VF4_VRAM_SWAP and VF4_POKE8/VF4_POKE, scratch files only): the select's box
「63W 6L AVG 91.3% / PLAYS 499」, the band 「TEAM / 63W 6L AVG 91.3%」, and 「Hold P+K+G 1 sec. to renew card」,
「Win to rank up」, 「Saving match results.」, 「Card read.」, all in the game's own font. English and Russian
(Cyrillic, full-width) need no new letters; the accented languages would need the missing letters drawn in the same
8 x 16 pixel style (a base letter and its accent), and Korean and Chinese their own glyphs at that size.

## Built: the card text (Final Tuned)

`vf4_card_text` (vf4_patch.cpp), on while there are cards: always, since 10 Dec (the owner's: the card text in the
menu's language in every case; the Display > Card text row and the `card_text` setting gone). The messages: the
seven strings' bytes taken as one pool, the English packed into it longest first and the pointers moved (put back,
bytes and pointers, when it's turned off), worded to fit (「Saving results.」, 「Results saved.」, 「Card read.」,
「Don't remove card in play.」, 「Win to rank up」, 「Ranking match」, 「Hold P+K+G 1s to renew card」). The labels: the
texture's and the font's files are in RAM only while they load (the place reused after: a font taken from there later was
another file), so both are found in video RAM by fingerprints (FNV-1a hashes of 32 of their bytes and of all of them, a
mix of 8 first: no byte of the game's in the repo), looked for every 30 fields; the labels made again from the font's
glyphs (spr_asc's 29th, VQ) and their copies swapped every 30 fields (the game's uploaded again); the game's put back
when it's off. What's in force is checked against RAM each field (a reset has the game's own back).
Evolution: the same message ids in its table (0x16E4DC; strings 0x16E094 up to it), 「チーム」 at 0x13B9BC; it has no
PERSONAL DATA label sheet, so its labels stay. Online, the host's setting plays for both, its video RAM swaps timed by
the match's frame.

**13 Dec (after rc3, a tester's 「勝てば獲得」 still Japanese on an item match's bar):** the table's ids 28-30 added
in both versions and every language: 28 「負ければ降格」 "Lose: rank down", 29 「勝てば昇格、負ければ降格」 "Win: up.
Lose: rank down", 30 「勝てば獲得」 "Item match" (Final Tuned's entries 0x187DAC, 0x187DC0, 0x187DD4; Evolution's
0x16E4DC + 20 x id + 8). Final Tuned's 28 is the ending of 29's own string, so the two are one place in the pool
(a place inside another is dropped), and in every language 28 is worded as 29's ending and pointed into it (no
room of its own). The pool has about ten bytes to spare in English: "Win: rank up. Lose: rank down" and "Win to
get item" had no way in, hence the short forms. Ids 31 and 32 are the players' comments' places (not translated).
The check: vf4shot with `VF4_TEST_BAR_MSG=ID:SLOTS:TABLE:FROM` (Final Tuned 43137C:187B74, Evolution
40D810:16E4DC) holds a message in the bar and says what the table's 26, 28, 29, 30 point at once the text is in:
every language, both versions. It changes the game's memory with Card text on: NET_VERSION vf4-online-31.

## Built: Challenge mode's text (Final Tuned, 6 Dec)

`vf4_challenge_text` (vf4_patch.cpp), always on since 10 Dec (the owner's; the `challenge_text` setting no longer read). Challenge mode's goals, notes, results
and its quit question are EUC strings 0x238048-0x2398C0 behind three pointer tables (0x19BA00, 0x99800, 0x2A0E00; 224
pointers, some into the middle of a string, as the compiler shares endings: route 1-1's 「敵に勝て！」 is the end of
「強い敵に勝て！」). The English (120 lines) is packed into the Japanese strings' own bytes (best fit, longest first; a line
that is another's ending points into it) and the pointers moved; checked first by a fingerprint of the strings and the
pointer count (the tables loaded whole). Tags stay as the game has them: <msn_num> and <para> are numbers, <waza>,
<nage>, <finish>, <combo>, <3throw> and <kamae><hyper> are button-command icons, so counts are worded "x<msn_num>" (a
count can be 1). Command lines of only buttons and arrows stay where they are; their notes ((Offensive), (Flamingo)
...) are English. The pieces at 0x237DF8-0x238030 are the arcade's bonus missions' (mission_text, in English since rc6). Not translated:
TIME and the timer's full-width digits. vf4shot: VF4_CHLG_TEXT=1 (VF4_CHLG_DBG=1 says why it didn't go on).

The route screen's instruction (a picture: route_text) is looked for over all of video RAM: the mode loads it wherever
there's room, by the fighters and the stage (0xDDE800, 0xE59000, 0xE47800, 0xD3C800 seen, always on a 2 KB step). rc6
looked only at 0xDDE800, so for most fighters it stayed Japanese (SuddenDeath, 16 Dec). Seen in vf4shot on route 2-1 as
Goh and another fighter, the same run Japanese with rc6's code: wins forced with VF4_POKE8=37C2AC=1,37BA40=C8 (the two
healths, Final Tuned's) from field 2300.
