# Card panels: the data behind them

What the arcade's VF.NET card panels showed and where each value came from, what this port shows in their place, and
how that holds up for two players and online. The choices it ended with were decided (below, "Decided") and built. The drawing
itself is in docs/CARD-PANELS.md.

Sources: the three game images (the first VF4, Evolution, Final Tuned), read headless with vf4shot's VF4_ROMDUMP. Their
network library keeps its request and reply field names as text, and their sprite files hold the panels' pictures.
Anything about VF.NET's servers or what cabinets showed that the game data can't settle is marked *(not from the
game)*: that's from what's commonly known of the series and may be wrong in detail.

## 1. What the original did

### Where the values came from

**Correction (Final Tuned):** Final Tuned's card holds the panels' data itself: a 108-byte record after the reader's
20 bytes, with the fighter, level (0-9 kyu, 10-19 dan, 20-30 the titles), wins, losses, plays left, the emblem (byte
43) and the name (bytes 44-63), checked by two CRC-16s (polynomial 0x8005). Only the team name came from VF.NET. So on
Final Tuned offline, Display > Card style's first two choices put a card made from the player's profile in the game's
own reader and the game draws every panel itself (vf4_cards_patch in src/naomi2/vf4_patch.h has the layout and the RAM
it sets). Evolution (the disc) the same way, with its own format: a card it formats itself, read the same as
Final Tuned reads an Evolution card (format 2: CRC polynomial 0x1021, the header's copy from +82); its card code
answers Japan to its one region test (so no Japan warning screen), and its board clock runs from midday while cards
are on, as its card service closes at night and its close hour wasn't found. Evolution's pre-fight 勝てば昇格 came from VF.NET's
reply (a flags byte a player, 0x2681DC: bit 0 "a win promotes"), so it's set as Final Tuned would work it out: two cards,
the same dan level, the card's fighter a win from going up. Not yet on Evolution: the team (its band shows the record). Final Tuned's comment (Progress > Comment):
VF.NET's reply carried a PR line and four chat lines a player (`pr_1p`, `chat0_1p` ...), the PR said in the bottom bar as
the fight's intro starts; offline the profile's comment is said there by the game's own message bar instead (two of
its messages never said offline, 31 and 32, written over with each player's, swapped for the intro's 25). Final Tuned's titles (称号 with their LV, at a
round's start) are kept per fighter in unlocks.ini and written where the game kept what VF.NET sent; the game itself
counts their points and judges level ups in a versus between two cards (from 20 versus games), and those are added
back. Progress > Title picks the kind shown (the highest level's, as the game picks it, by default). What follows is how
the first VF4 worked, and what the drawn panels are built on.

The first VF4's and Evolution's card held almost nothing: a card ID and an access code (`card_id_1p`, `access_code_1p`). Everything shown
came from VF.NET, in three HTTP exchanges per credit (`cmd=start`, `cmd=select`, `cmd=end` to
`211.132.254.10/sys/servlet/...`):

- At `start` and `select` the game sends the card's ID and code, the fighter picked (`char_1p`), and on Evolution and
  Final Tuned money and quests. The reply fills each player's record (0x1E0 bytes a player on Final Tuned).
- At `end` the game sends back what the match changed, per player: `exp`, `level` (the rank), `win`, `lose`,
  `level_other` (three numbers), `ranking_point`, `my_tenpo_point` (the shop's points), `vs_char` (the opponent's
  fighter), plus `winner`, `chain_of_win`, `free_play` and `ng_play` for the match. So the game, not the server,
  worked out the new rank after each match, and the server stored it.

Reply fields, by version (each also for 2p):

| Field | First VF4 | Evolution | Final Tuned | What it is |
|---|---|---|---|---|
| `ring_name` | yes | yes | yes | the player's name, in the game's own 36 letters and digits |
| `clan_name`, `leader` | `clan_leader` | yes | yes | team name, and whether this player leads it |
| `equip`, `sv_item`, `color`, `emblem` | yes | yes | yes | the items worn and kept, colors, the emblem |
| `card_type`, `famous` | yes | no | no | first VF4 only |
| `money`, `quest_data`, `quest_clear` | no | yes | yes | Evolution's quest mode |
| `tenpo_info`, `disp`, `user`, `foul`, `revise` | no | yes | yes | the home shop; display flags; penalties |
| `chat0`–`chat3` | no | yes | yes | the player's set messages |
| `nickname_lv`, `nickname_pt`, `nickname_para` | no | no | yes | the title (称号) picked and its level |
| `ranking_point`, `my_tenpo_point`, `tec`, `pr` | no | no | yes | ranking and shop points; technique; a short PR |

The first VF4 sends a record of its own with each match: `win`, `lose`, `level`, `level_win`, `level_lose`,
`level_chain_of_win`, `level_chain_of_lose`, `cpu_game_cnt`, `exp`, `mileage`, `clear_time`, all per player.

### Per fighter or per card

- **[source]** A VF4 card held one character: a second character needed a second card, and on later plays the card's
  character was picked by itself (Game Watch's 2001 location-test report, [1]). So per card and per fighter were the
  same thing, and the rank and record were that fighter's.
- **[code]** Every request sends the picked fighter (`char_1p`), and the end of a match sends that fighter's `level`,
  `win` and `lose`, which fits.
- **[guess]** Whether Evolution and Final Tuned still tied a card to one fighter isn't settled by the code or the
  sources found.

### How ranks moved

- **[source]** The fan ranking FAQ for Evolution's Ver.B and the PS2 version [3]:
  - kyu ranks rise one per 100 experience, earned by wins and losses alike, and never drop;
  - dan ranks move +1 a win and −1 a loss against the same rank;
  - a dan rank drops after 5 straight losses or a set deficit (−7 at 1st–4th dan, −6 at 5th–7th, −5 at 8th–10th);
  - titled ranks run 強者 (Warrior) up to 覇王 (Champion), drop after 3 straight losses or −3, and 覇王 can't be lost.
- **[source]** The first VF4's Ver.C used a victory-point system with other titles [4] (the page itself didn't load;
  from a search summary).
- **[source]** Final Tuned added 通り名, titles rating play style apart from the rank [2].
- **[code]** Final Tuned's reply has the title's number and level (`nickname_lv`, `nickname_pt`), and `cmd=end` sends
  the change (`nickname_pt_diff`).

### Did a win against the computer count

- **[code]** The first VF4 counts computer matches apart (`cpu_game_cnt`). Evolution and Final Tuned send `cpu=1` at
  `start` for a computer game, and assert `!is_vs_game` before some requests.
- **[guess]** Computer matches went to the server marked apart and didn't move the dan rank. No source found settles
  it.

### Text in the game

The program holds no Japanese text: every label, rank, title and digit on the panels is a picture. On Final Tuned they
are in `spr_card.bin` (総試合数, 経験値, 試合数, 勝利数, 勝率, 勝, 敗, 回, %, カード残, digits). Titles are in
`spr_nick_*.bin`, the select's name plate in `spr_sel_profname.bin`, and ranks in `spr_game.bin`. Names can only use the
36-character map (`a0=0 ... az=35`).

### When each panel shows

| Screen | Final Tuned | Evolution | First VF4 |
|---|---|---|---|
| Card inserted, before the select | card count left (カード残) and a "reading" wait *(partly not from the game)* | similar | similar |
| Select | PERSONAL DATA strip each side (one line high), from spr_card.bin's labels: 試合数, 勝利数, 勝率, 経験値, with the name and rank; which of them showed together isn't settled | name and rank by the fighter picture *(not from the game)* | name and rank *(not from the game)* |
| VS screen (Goh × Brad) | the select's boxes stay up (the game's phases 0–4) | — | — |
| Round 1 Ready | rank band under the energy bar: rank in brush kanji, record 85勝 30敗 勝率74% | rank band | rank under name |
| Rounds 2 on | name and rank under the energy bar only | same | same |
| Result, continue | rank-up or rank-down shown on the result *(not from the game)* | same | same |

The select-to-VS phases come from this port's own read of the game (`vf4_screen_read`). The per-screen fields come from
the sprite files and the reference photo of a cabinet. What the game draws for a card player can't be checked headless
without a VF.NET reply.

### A player with no card

The panels stay empty. Final Tuned's select still draws the PERSONAL DATA strips with nothing in them, and a card
icon struck through in each bottom corner says no card is in. The fight shows the fighter's name under the energy bar
and nothing else (screens below). Without a card, the player has no name, no rank and no
record.

### "Here comes a new challenger"

A second player who presses Start mid-game joins at the select, and the game reads their card then. Their panel can only
appear at the next select, never mid-match. The game handles this; the port follows it (below).

## Every version

All five sets were dumped and read (`vf4shot` VF4_ROMDUMP); their network library's field names are below **[code]**.
The region (Export or Japan) is a setting in the same program, not another program, so the network code is the same
in both.

| Set | Build | Card protocol | Reply fields beyond the first VF4's | End-of-match fields | Final Tuned's PERSONAL DATA and titles |
|---|---|---|---|---|---|
| VF4, cart (`vf4cart`) | `BDM` 1.00 and 1.10 | `cmd=update_card`; the game keeps a record of its own | — (`ring_name`, `equip`, `sv_item`, `emblem`, `color`, `card_type`, `famous`, `clan_leader`) | `win`, `lose`, `level`, `level_win`, `level_lose`, chains, `cpu_game_cnt`, `exp`, `mileage`, `clear_time` | no |
| VF4, GD-ROM (`vf4`) | `BDM` 1.20 | same | same | same | no |
| Evolution, cart (`vf4evoct`) | `BFB` 1.00, built from a `vf41.usa` tree | `update_card` still there | `clan_name`, `leader`, `money`, `tenpo_info`, `disp`, `user`, `foul`, missions (`msn_char`, `msn_dan`, `msn_type` ...) | `char`, `exp`, `level`, `win`, `lose`, `level_win`, chains, `ranking_point`, `my_tenpo_point`, `vs_char` | no |
| Evolution, GD-ROM (`vf4evo`) | `BFB` 2.00 | `start`/`select`/`end` only | as the cart, with quests (`quest_data`, `quest_clear`) for missions, `access_code`, `revise` | as the cart, plus `level_other`, `stage_progress`; no chains | no |
| Final Tuned, GD-ROM (`vf4tuned`) | `vf4e2` tree | `start`/`select`/`end` only | as Evolution's disc, plus `nickname_lv`, `nickname_pt`, `nickname_para`, `ranking_point`, `my_tenpo_point`, `tec`, `pr` | as Evolution's disc, plus `nickname_lv`, `nickname_pt_diff` | yes (`spr_card.bin`, `spr_nick_*.bin`, `spr_sel_profname.bin`) |

- **[code]** Only Final Tuned has the select's PERSONAL DATA strips and the title graphics. The others have no such
  files.
- **[guess]** The Evolution cart's `vf41.usa` tree hints at an overseas build that still carries the card code.
- **[source/guess]** Whether Export cabinets had cards or VF.NET at all: no source found says. Only Japan's service is
  documented, from June 2001 [5][6]. Sega Retro gives 31 March 2017 as the end of Sega's servicing of VF4 arcade
  machines [7] (from a search summary; it may mean ALL.Net servicing rather than VF.NET).
- **[code]** Headless, with no card, every set's select and fight show no card panel in either region
  (`data-all-versions-overview.png`). The Japan runs open with the region's warning screen, so they reach the select
  later.

## 2. What the port shows against that

| Field | Arcade (Final Tuned) | Port now | Where the port's value comes from |
|---|---|---|---|
| Name | `ring_name`, 36 letters | profile name, in the game's letters (others as spaces) | `looks.ini` profile of that side |
| Rank | the picked fighter's `level` | the picked fighter's rank, 10th kyu–覇王 in brush kanji | `unlocks.ini`: that profile's fighter's points |
| Title (称号) | `nickname_lv`/`nickname_pt` | — | none: Progress has no titles |
| Wins, losses | the fighter's, versus and computer kept apart | the fighter's, versus and computer **together** | `unlocks.ini` wins, losses |
| Win rate | from those | from those, rounded | worked out |
| Matches (試合数), experience (経験値) | yes | — | none |
| Team, leader | `clan_name` | — | none |
| Shop, ranking points | `tenpo_info`, `ranking_point` | — | none |
| Items, colors | from VF.NET | from Customize, gated by Progress | looks.ini, unlocks.ini |
| Dural | not selectable on a card | name only | she has no Progress |

What our numbers mean differs in two places:

- A win against the computer counts as a win (and 1 rank point; 2 against a person). The arcade most likely kept
  computer matches apart. Ours counts them so a single player can climb.
- No one is ever taken down a rank (a dan-rank loss costs a point but stops at the rank's start). The arcade's servers
  could demote.

## 3. Two players offline

- **Which profile.** Each side uses the profile set under Game > Player 1's looks and Player 2's looks
  (`book.player`; profile 1 and profile 2 by default). Both sides can pick the same profile; it then plays itself, and both records update
  from the one match.
- **P2 before joining.** The panel shows only for a side the game counts as at the keys (`human[]` from its own player
  flags). So P2 has no panel until they press Start and the game takes them, the same as an empty card slot.
- **P2 with no name set.** It shows "Profile 2" (in the language on), with that profile's rank and record. Every
  profile always has a record, starting at 10th kyu, 0–0, so there's no "no card" state.
- **New challenger mid-game.** The game's own flow: P2's panel appears at the select the challenge leads to. Progress
  counts the match as versus (2 points).
- **One player against the computer.** Only the player's side has a panel; the computer's side is empty, as on the
  arcade.
- **Dural** (if unlocked): name only, no rank or record.

## 4. Online

As researched before it was built (what was built: "Decided", 4).

### What each side would send

The looks exchange already sends, at the match's start, the profile name and every fighter's look (`own_extra`:
`own_profile`, `own_looks`, filtered by `unlocks::allowed`). The panels need little more: each fighter's rank, wins and
losses (31 × 3 small numbers) in the same message. Sending every fighter's numbers keeps the panel right when the
other side changes fighter at the select: no new message is needed, each side picks the numbers for the fighter it
sees on the other side.

- **When:** with the looks, before the first select. Both boards see the same select, so each draws the other's panel
  from what was sent.
- **The match's result:** each side counts its own result locally, as now. The other side's shown record would be one
  match stale until the next match's exchange. The fix is to add the result locally to the received numbers for the
  rest of the session.
- **Lockstep:** the panels are drawn by the host, not written into game RAM, so the boards stay identical whatever
  each side draws.

### Rooms 2 watchers

A watcher gets the host's snapshot and frames, not the looks message. For panels it would also need both players'
names and numbers, which the lobby or the host could relay with the snapshot. Until then, watchers see no panels.

### Trust

Everything above is self-reported. `unlocks.ini` is a text file, so anyone can show 覇王 with 9999 wins. Options:

- **Accept it** and treat the panels as flavor, as they are offline.
- **The lobby keeps the record.** It already knows who played whom and the result (it pairs players and hears both
  ends). It could keep per-account, per-fighter wins and losses for online matches only and hand them to both sides at
  the start. That's VF.NET's job, done by the lobby, and the one way to vouch for anything.
- **Mark it.** Show self-reported numbers differently from lobby-vouched ones.

## 5. The overlay's rendering

- **Where it hooks in:** after the game's frame is drawn to the window and before the host menu, on the display thread
  (`vf4play.cpp`, the card panels block). The core thread reads the screen each field (`vf4_screen_read`) into
  `shared_screen`; the display thread reads that and Progress and draws.
- **Widescreen:** drawn over the game's 4:3 2D area (`shown`), which stays 4:3 when a wider shape widens only the 3D,
  so the panels sit where the game's 2D is.
- **Pause:** the last screen read stays, so the panels stay up while paused, matching the frozen frame.
- **Were wrong, fixed since ("Decided", 6):**
  - **HUD off** (Display > HUD) hides the game's 2D but not the panels: they float with no energy bars under them.
    They should follow the HUD switch.
  - **Free camera** (F4) keeps the panels over a picture that's no longer the fight's view. Probably hide them while
    it's on.
  - **The host menu:** the arcade art is hidden while the menu is open, but the host's own panels (the fallback, when
    the art isn't in the game image) aren't hidden the same way.
- **Recordings:** VF4PLAY_RECORD records the window, so panels are in it. A replay or demo the game plays itself has no
  humans at the keys, so it shows none.

## Decided

Picked from the open choices this research ended with, and built:

1. **Every match counts**, computer and versus together (as Progress already did).
2. **No separate title (称号).** Above 10th dan the rank is the ladder's own title, 強者 to 覇王.
3. **Final Tuned's PERSONAL DATA shows matches played** (試合数, wins + losses) before the record, from spr_card.bin's
   own label: 試合数115 85勝 30敗 勝率74%. No experience.
4. **Online panels.** Each side sends every fighter's rank, wins and losses with its looks in the handshake's extra
   (`vf4net::Adapter`, records as `#FRwins.losses` items in base 36 after the looks' codes, for fighters with a match
   played, as many as fit in 320 letters). An older build reads them as codes it can't read and skips them, its looks
   unchanged, so the online version stays `vf4-online-9`. Both panels show: this side's from its own Progress (player
   1's profile, as sent), the other's from what it sent. A change of fighter at the select needs nothing new: the
   numbers for every fighter are already there. Online matches aren't scored in Progress (as before), but each
   match's result this session is added to both panels' numbers, so they move after each match. Nothing vouches for
   the numbers.
5. **Rooms 2 watchers: later.** A watcher gets no handshake extra, so it shows no panels yet.
6. **The panels follow Display > HUD, hide while the free camera is on, and hide (both the arcade art and the host's
   fallback) while the menu is open.**
7. **Ranks never drop.**

## Screens

Rendered headless from the player's own game files (vf4shot, Export, a two-player credit with no card). None of them
is in this repo; they're in the session notes:

- `data-ft-select-nocard.png`: Final Tuned's select, the empty PERSONAL DATA strips and the struck-through card icons.
- `data-ft-fight-nocard.png`: Final Tuned in a fight, no card: name only under the energy bar.
- `data-evo-round1-nocard.png`: Evolution's Round 1, no card.
- `data-ft-attract-character-usage.png`: the attract loop's one VF.NET page, CHARACTER USAGE (fighters by use, from
  the server; 0.0% with no network).
- `data-ft-japan-select-nocard.png`: the same select in the Japan region: the same strips.
- `data-evocart-fight-nocard.png`: the Evolution cart in a fight, no card.
- `data-all-versions-overview.png`: each set in Export, then Japan, row by row (VF4 GD-ROM, VF4 cart, Evolution
  GD-ROM, Evolution cart, Final Tuned), a frame every 200 fields of a two-player credit. The first VF4's script
  timing doesn't reach its select, and the Evolution cart's Japan run stays black.
- `data-ft-spr_card-atlas-4x.png`: spr_card.bin, Final Tuned's PERSONAL DATA atlas: tabs, labels, digits.

No screen with a card's data can be made headless: the game draws it only from a VF.NET reply.

## Sources

Marks used above: **[code]** read from the game images; **[source]** from a page below; **[guess]** neither.
Images on these pages aren't copied here.

1. Game Watch, VF4 location test report (2001): https://game.watch.impress.co.jp/docs/20010512/vf4.htm. One character
   per card; ring name, match history and dan rank on the card; ¥500 a card; the card's ID and VF.NET's address on its
   back, the record viewable by i-mode; offered to bookmark an opponent after a match.
2. Japanese Wikipedia, バーチャファイター4: https://ja.wikipedia.org/wiki/バーチャファイター4. Release dates
   (2001, Evolution August 2002, Final Tuned July 2004), what the card kept, Final Tuned's 通り名.
3. Virtuafighter.com, VF4 Evolution ranking FAQ: https://virtuafighter.com/view.php?section=vf4&file=vf4evo_ranking_faq.html
4. Virtuafighter.com, VF4 ranking FAQ (Ver.C): https://virtuafighter.com/view.php?file=vf4_ranking_faq.html&section=vf4
   (didn't load; from a search summary)
5. ASCII, VF.NET i-mode service announced for June 2001: https://ascii.jp/elem/000/000/323/323011/ (from a search
   summary)
6. Keitai Watch: https://k-tai.watch.impress.co.jp/cda/article/news_toppage/4334.html (from a search summary)
7. Sega Retro, Virtua Fighter 4: https://segaretro.org/Virtua_Fighter_4 (from a search summary)
8. English Wikipedia, Virtua Fighter 4: https://en.wikipedia.org/wiki/Virtua_Fighter_4

The Wayback Machine's copies of Sega's VF.NET pages couldn't be fetched from here. Opened in a browser, they would be
the place to settle what each arcade screen showed, title levels, card use limits and the Ver.C rules.
