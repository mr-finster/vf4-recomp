# Items as Final Tuned gives them: research notes

Testers asked (10 Dec) for items earned more like the arcade's Final Tuned than UNLOCKS.md's "earned while playing":
the arcade's random missions in arcade mode (gold or a given item), and challenge mode's rewards. Japanese magazine
scans are still to come; nothing is decided yet. These are notes to compare against them and against the game's code.

## Challenge mode's missions (a community translation, 2004)

From a chart players shared, translated from the Japanese: eight stages (columns), each with up to eight missions from
easy to hard (the chart colours them in five tiers). Its wording kept as it is; "certain move" and "specific throw"
are fighter-specific in the game, not named on the chart.

| Stage | Missions, easy to hard |
|---|---|
| 1 | Win |
| 2 | Throw 5 times; dodge attacks 4 times |
| 3 | Throws do no damage; attack 15 times; do an easy combo 3 times |
| 4 | Do an easy combo 3 times; use a certain attack 3 times; use a specific throw 3 times; do an intermediate combo 3 times |
| 5 | Win (in hyper mode); win by Excellent; a 5-hit combo twice (hyper mode); KO a tough enemy (the CPU has 2 life bars); a combo 3 times with a certain move (hyper mode) |
| 6 | Do an intermediate combo 3 times; a 3-hit combo 3 times; win in 15 seconds; win against a strong opponent; a 7-hit combo (half gravity); KO by a certain move (that move usable only twice) |
| 7 | Dodge 4 times; win without letting the CPU touch the ground; a 7-hit combo twice (half gravity); a combo 3 times with certain 3 moves; a difficult combo twice; win against a strong opponent; KO a tough enemy (2 life bars) |
| 8 | Win (half gravity); KO a tough enemy (2 life bars); a difficult combo twice; KO by a certain move (used twice); win without letting the CPU touch the ground; win in 15 seconds; a difficult combo twice; win against a strong enemy by Excellent |

Challenge mode's own lines are already in English with Display > Card text (vf4_patch.cpp's table, 1d12aa9),
translated from the game's strings: the chart adds only which stage and tier each mission sits in.

Not on the chart: which mission gives which item, how a mission is picked, and the arcade mode missions. The game's
own tables (its mission list and rewards in RAM) are the next place to look, the magazines to check them by.

## What the Japanese sources say (10 Dec)

Read: a Final Tuned master guide (2004; printed page = PDF page - 4, so "p.140" is the PDF's page 144) and Arcadia
no. 53 (PDF pages 74-77 its Final Tuned feature, PDF 76 and 77 printed 74 and 75; PDF 134 its event listings), and the code of the vfnet
revival server (https://github.com/flyinghead/vfnet, AGPL-3.0: read as documentation only, nothing copied). All
translated here; item names are the sources' Japanese, given in English.

### Seven ways to items, and which needed the server

The guide's "how to get items and colors" page (p.140) lists six, and p.004 says which a card alone gave. A
"card" is the character access card; VF.NET is the phone/PC site a card could be registered on.

| Way | Where it ran | What it gave | Source |
|---|---|---|---|
| Treasure battle (争奪戦) | On the cabinet, in versus, both players with cards | A chest of fight money or an item, to the match's winner | Guide p.004, p.140; Arcadia PDF 74 |
| Arcade mode missions (ミッション) | On the cabinet, normal (CPU) mode, card needed | A fixed item per mission | Guide p.004, p.140 |
| Challenge mode coins (コイン) | On the cabinet, card needed | Coins (4 = an item) and fight money | Guide p.004, p.006-007, p.140; Arcadia PDF 76, 77 |
| Phantom orbs (幻球) | On the cabinet, in versus | All 7 colours = an orb-only rare item | Guide p.140 |
| Shop (ねこぐり商店) | VF.NET | Items, hair and eye colours, for fight money | Guide p.004, p.140 |
| Battle Arena 3 | VF.NET (a raising game on the site) | Items and colours as its fighter levels; new ones for clearing it | Guide p.005, p.140 |
| Quests and event quests | VF.NET (taken on the site, done on the cabinet) | Fight money; items for hard ones; special items for time-limited event quests | Guide p.004, p.140; Arcadia PDF 134 |

So four of the seven ran in the game itself, from the card, with no server: treasure battles, arcade missions,
challenge coins and phantom orbs. Gold ("G", ファイトマネー, fight money) was earned on the cabinet but only spent on
VF.NET.

### Treasure battles (争奪戦)

- At random, as a versus match starts (in the pre-fight movie after the select), a "treasure battle" logo comes up;
  the match's winner takes the chest: fight money or an item. Low chance (guide p.140).
- Both players must be using cards, or none happen (Arcadia PDF 74, footer).
- Four chests: gold, silver, red and brown. Gold is the rarest, brown the most common (Arcadia PDF 74). The guide
  says a gold, silver or red ("flame") logo means a rare item at a high chance; Arcadia passes on a rumour that red
  always gives an item.
- More matches played and a higher rank make the rarer items and bigger money more likely (guide p.140 caption).
- Each fighter has two treasure-battle items in the guide's NEW ITEM boxes, and Arcadia names a silver and a gold one
  (table below).

### Arcade mode missions

- In normal mode (arcade, against the CPU), with a card, a mission sometimes comes up ("たまに", now and then), e.g.
  "win by Excellent N times". These are hard; clearing one gives "an item fixed for each mission" (guide p.140, p.004).
- Neither source lists the missions, their odds or their items. The game's own mission lines (vf4_patch.cpp's
  CHLG_EN table) have many that aren't in challenge mode's 36 ("Win N without backdashing!", "Win N by ring out!",
  "Land a guaranteed throw xN!", "Win N in a row, no round lost!"...): most likely these are the arcade missions, to
  check in the game's code.
- vfnet: the power-on reply carries a `ticket_get` value (0-100; the revival sends 100). What it does isn't known;
  a mission's chance is one guess.

### Challenge mode (guide p.006-007; Arcadia PDF 76-77)

- Eight stages; stage n offers n missions (1-1; 2-1, 2-2; ... 8-1 to 8-8), easy to hard. The route is picked
  before each stage; once a harder row is picked, the easier ones are closed for that run. Losing doesn't end it:
  all 8 stages are always played. A challenger who wins ends the run, with the rewards so far. Holding Start 3 s at
  the route select quits, without rewards (guide p.006).
- Without a card, no rewards: only the score is kept on the cabinet (guide p.007).
- Each stage is ranked AAA, AA, A, B or C (guide p.007): AAA the mission beaten "perfectly" with an Excellent; AA
  beyond the mission's target; A the mission done; B failed but won (e.g. quickly); C failed and lost. Points for
  the rank, by stage: stages 1-3 500/300/200/100/0, 4-6 1000/500/300/100/0, 7-8 2000/1000/500/300/0. The total rank
  is the 8 stages' average. Score is bonus (rank) + time bonus + extra bonus; it doesn't change the rank.
- Arcadia's AAA rules are different (PDF 76): each mission has one of three. Rule 1: mission done, both rounds won.
  Rule 2: mission done, both rounds won with half health or more. Rule 3: the mission done in both rounds. A total
  AAA needs AAA on every stage, and (so far as they knew) only gives more money.
- **Rewards** (guide p.007; Arcadia PDF 76):
  - Fight money: 50 G a stage cleared (guide), kept even if a challenger ends the run. Arcadia: money by the total
    rank and the last stage's difficulty, about 350-650 G a run at total AA (PDF 77 footer).
  - A coin, "at a set chance", higher on hard routes at a high rank (guide); Arcadia: a coin **or** a money bonus
    each clear, the coin's rule not yet known, total rank and score seemingly not mattering, and a low rank can
    still give one.
  - 4 coins: one of the fighter's two coin items (which first is random). After both: an Evolution item the card
    doesn't have yet, or a money bonus bigger than a run's (Arcadia PDF 76). The guide knew of one coin item per
    fighter; Arcadia (later) has two.

The 36 missions and each one's AAA rule (Arcadia PDF 76; the community chart above, checked against it):

| Stage | Missions (rule for AAA) |
|---|---|
| 1 | Win (2) |
| 2 | Land 5 throws (1); land 5 evade attacks (1) |
| 3 | Win when only strikes do damage (2); land 15 strikes (1); combo 1, easy (1) |
| 4 | Combo 1, easy (1); a set strike 3 times (1); a set throw 3 times (1); combo 2, medium (1) |
| 5 | Win with cancellable moves (2); win by Excellent (3); cancels on: 5-hit combo twice (1); KO a tough foe (3); cancels on: 2 set strikes in one combo (1) |
| 6 | Combo 2, medium (1); 3-hit combo 3 times (1); win within 15 s (2); beat a strong foe (2); half gravity: 7-hit combo twice (1); KO with a set strike (3) |
| 7 | Evade 4 times (1); win without knocking them down (2); half gravity: 7-hit combo twice (1); cancels on: 2 set strikes in one combo (1); combo 3, hard (1); beat a strong foe (2); KO a tough foe (3) |
| 8 | Win with half gravity (2); KO a tough foe (2); combo 3, hard (1); KO with a set strike (3); win without knocking them down (2); win within 15 s (2); combo 3, hard (1); win by Excellent (3) |

Where the community chart differs: stage 2's evade mission is 5, not 4; "without letting the CPU touch the ground"
is "without knocking them down" (the game's own line agrees: "Knocking them down fails"); "hyper mode" is the
cancellable-moves stage; 8-8 is "win by Excellent", not "against a strong enemy".

### Phantom orbs (幻球) (guide p.140)

Seven coloured orbs shown over the health bar. One turns up only rarely, "said to" come at a card update or after a
set number of straight wins. In versus, beating a player takes an orb of a colour you don't have. All seven
(indigo, purple, white, black, green, orange, red) join in the win pose, a chest comes out, and it holds a rare
item only orbs give. Which items: not listed.

### Ranks and colours (guide p.005)

- Kyu ranks: up a rank for each 100 experience. 1st dan: 2 straight wins. 2nd-4th dan: 3 straight wins or wins +3.
  5th-7th: 4 straight or +4. 8th-10th: 5 straight or +5. Titles: not known yet. Only matches against players of
  the same rank count.
- Down: never at kyu ranks; 1st-4th dan 5 straight losses or wins -7; 5th-7th 5 straight or -6; 8th-10th 5 straight
  or -5.
- With a card but no VF.NET, the rank stops at 10th dan; the titles need VF.NET (p.004).
- Reaching **5th kyu, 1st dan and 強者 (Warrior)** each gives that rank's own colours. No items are tied to rank in
  either source.
- Change moves (技切り替え): set on VF.NET, once a day, for every card played on Final Tuned (p.005). Not earned.

### VF.NET-only: shop, Battle Arena 3, quests

- **Shop** (ねこぐり商店, guide p.140): items by body part, bought with fight money; hair and eye colours too, which
  last a set time and dye any hairstyle. Two prices seen: 8,000 G (a head item) and 20,000 G (a hairstyle). Fight
  money came from challenge mode and Battle Arena 3; the guide says anyone can buy everything this way.
- **Battle Arena 3** (guide p.004-005, p.140): a raising game on the site; levelling its fighter gives items and
  colours, and clearing it new items and new colours. One item per fighter in the guide's NEW ITEM boxes. Clearing
  it takes a lot of money (Arcadia PDF 77 footer).
- **Quests** (guide p.140): taken on the site, done in a set time on the cabinet (e.g. "fight 5 players of 1st dan
  or up"); they pay fight money, harder ones an item, and harder ones come as you clear more and rank up. **Event
  quests** for a set time give special items; Arcadia PDF 134 has Sega's official 2004 event, where beating a guest
  player (a "100-man kumite") won items or fight money, VF.NET sign-up needed.

### What the vfnet server shows

- It's a revival for all three versions (it tells them apart by the cabinet's user agent). It stores what the game
  reports at a match's end (`cmd=end`): experience, level, wins, losses, the items the card has (`item_have`, a
  list of numbers), what's worn (`item_equip`, 16 hex digits = 8 items), colours, quest progress, and an
  `item_curse` and `stage_progress` (meaning not known). So the game, not the server, decided treasure battles,
  missions and coins, and wrote them to the card.
- The server could give: at a match's start, `sv_item` (up to 16 byte values; most likely items the server gave,
  from the shop or quests), `money`, ring and team names, emblems, colours, the worn items and change moves. At
  power-on: `rare` (up to 4 numbers), `syuchu`, `kumite` (up to 75 card numbers: most likely the event's guest
  players), `ticket_get` and others. Their meanings aren't documented.
- The revival itself hands out nothing: no money, shop, quests or missions. Its web page lets a player set any
  item, colour and change move directly.

### Each fighter's named items, and the recomp's numbers

Guide = the NEW ITEM box on the fighter's first page (Akira p.18, Pai 26, Lau 34, Wolf 42, Jeffry 50, Kage 58,
Sarah 66, Jacky 74, Shun 82, Lion 90, Aoi 98, Lei-Fei 106, Vanessa 114, Goh 124, Brad 132): two treasure-battle
items (TB), one coin item, one Battle Arena item. Arcadia = the silver/gold treasure table (PDF 74; the gold column
is the one its photos caption gold) and the two coin items (PDF 76). The number is the item in the recomp's Final
Tuned list (item_names.inc, its place in brackets: h head, f face, u upper, l lower), matched by name and picture;
"?" where no match is sure. Only Final Tuned's own items (not in Evolution) were matched.

| Fighter | TB (guide) | Silver / gold TB (Arcadia) | Coin 1 / coin 2 | Battle Arena |
|---|---|---|---|---|
| Akira | Kendo mask h105; shoulder guards u162? | Kendo mask h105 / shirtless u161 | Shinai l95 / kabuki wig h? | Sandogasa hat h15 |
| Sarah | Magical staff u164; 80's make-up f166 | 80's make-up f166 / stylish hair h12 or 13? | Cat tail l98 / sexy costume u163 or 165? | Hip wrap l97 |
| Lau | People's cap h18; dragon u175? | Dragon u175? / Chinese ponytail h16? | Tiger mask h105 / opera flags u171 | Peking opera crown h19 |
| Shun | Raccoon tail l99; cloud u168 | Raccoon tail l99 / "original bag" ? | Nightcap h27 / eye mask f35 | Old man's hood h26 |
| Jeffry | Seagull u164; face tattoo f38 | Face tattoo f38 / shaggy tied hair h13 | Shark head h106 / great helm h107? | Holy sword and iron boots l93 |
| Pai | Cutie make-up f34 or 35; leather whip l98 | Cutie make-up / China skirt l97? | Stylish make-up f34 or 35 / scarf u162 | Fluffy white feathers u164? |
| Jacky | Stubble f43; western hat h15 | Western hat h15 / wild hair h13 or 14? | Hi-tech sunglasses f45 / gun and western boots ? | Hero suit (lower) l161 |
| Kage | Nail bat u79; tsuba eyepatch f33? | Tsuba eyepatch f33? / Goemon hair h12? | Arabesque thief's bag u161 / robo costume (lower) l163 | Robo helmet h104 |
| Lion | Stubble f41; noble's mask f42 | Noble's mask f42 / stylish short cut ? | Shoulder keyboard l94 / visual-kei make-up f40 | Steel bag u78 |
| Wolf | Buffalo head h14; back tattoo u167 | Buffalo head h14 / needle pads u166? | Football thigh pads l95 / shoulder pads u165 | Football helmet h110 |
| Aoi | Maiko make-up f40; flipped-out hair h19? | Flipped-out hair h19? / Otohime hair h105? | Stylish make-up f39 / polka-dot hakama l163 | Ichimegasa hat h21 |
| Lei-Fei | Chinese bandana h18; monkey mask f37 | Chinese bandana h18 / strategist's crown h19? | Shakuhachi l162 / side-parted long hair h17? | Tengai basket hat h107 |
| Vanessa | Model make-up f44 or 45; missile u79 | Model make-up / ballroom mask f46 | Punk make-up f44 or 45 / flamethrower u162 | Military cap h19 |
| Goh | Eyepatch (see below); stubble f40 | Stubble f40 / horned head h18 | Big sickle u77 or 78? / hard mohawk h17 | Hood h104 |
| Brad | Clean shaven f46; sabre l98 | Clean shaven f46 / eyepatch f44 | Kiss mark f45? / pirate hat h14 | Mexican hat h15 |

That's 4-6 named items a fighter out of about 35 Final Tuned added. The rest (the animals, Wolf-chan, Santa and
pumpkin hats, crowns, big gloves, the Sega mascots, more hair) aren't tied to a way in either source; arcade
missions, phantom orbs, the shop, quests and event quests are the ways left that the sources don't list.

### Where the sources disagree or are unclear

- **AAA:** the guide says an Excellent and beating the target; Arcadia gives three rules by mission.
- **Coin chance:** the guide says higher on hard routes at high ranks; Arcadia says rank and score seem not to
  matter. Neither knew the rule.
- **Challenge money:** the guide says 50 G a stage; Arcadia says by total rank and the last stage, 350-650 G at AA.
- **Coin items:** one per fighter in the guide, two in Arcadia (and old Evolution items after both).
- **Goh and Brad's eyepatch:** the guide puts an eyepatch among Goh's treasure items (its picture isn't clearly an
  eyepatch); Arcadia gives Brad the eyepatch, and Goh stubble and a horned head. The recomp's lists have Brad's
  Eye Patch (f44) and no eyepatch for Goh.
- **Silver or gold column:** Arcadia's table headers can't be read in the scan; the gold column is known from its
  photo captions.
- **Arcade missions:** how often, which missions and which item each gives: in no source.
- **Brad's f45** is named "None" in item_names.inc; it may be the kiss mark.

## Recommendation: what could be copied offline

Closest to the arcade first; each needs no server. Today's rule (UNLOCKS.md: an item a win, one a rank) could stay
as the catch-all for the items no source places.

1. **Challenge mode coins** (close; moderate work). The mode is in the game and its rank screen already works.
   Read the run's end and total rank from RAM; give fight money and, at a chance that grows with the route's
   difficulty and the rank, a coin; 4 coins = the fighter's coin items (the table above) in random order, then
   Evolution items not yet earned. Only in challenge mode, so it doesn't change versus.
2. **Treasure battles in local versus** (close; moderate work). At a versus match's start, now and then, a chest:
   brown common, then red, silver, gold; the winner takes the fighter's named treasure items (silver and gold per
   Arcadia) or money, rarer chests more likely with more matches and a higher rank. The game's own logo and chest
   may already be in its code and work if both players count as card players (the recomp makes card records for
   the panels): worth testing before drawing it.
3. **Arcade missions** (close if the game's own run; work unknown). Find the game's mission picker and rewards
   (the lines above most likely are its list). If a profile's player counts as a card player, the game may give
   them itself, and the recomp would only read what was won (as vfnet reads `item_have`). Needs reverse
   engineering first.
4. **Rank colours** (exact; little work). 5th kyu, 1st dan and Warrior each give their rank's own colours, which the
   recomp gives free now. Which colours: still to find in the game.
5. **A shop for fight money** (VF.NET's, so less arcade; moderate work: a menu). Spend money earned in challenge mode
   and treasure battles on the items no other way gives. The sources give two prices (8,000 G, 20,000 G).
6. **Phantom orbs** (arcade, but rare and versus-only; more work). Seven colours won over many versus matches for one
   rare item. Could come last, or be left out.
7. Battle Arena 3 and quests were site games; their items could go into the shop or the catch-all rule rather than
   be copied.

Change moves were set freely (once a day) on VF.NET, not earned; the recomp opening option 2 at 1st kyu is stricter
than the arcade.

## What the game's own code does with a card (Final Tuned, read headless, 10 Dec)

Read from the game's code in RAM (a small SH-4 disassembler over vf4shot's VF4_RAMDUMP) and checked with headless
runs (vf4shot with VF4_CARDS, VF4_POKE, VF4_PEEK, VF4_RWATCH). Addresses are Final Tuned's (the disc, 0x0C...); no
game data is kept here, only where it is and what it does.

### Where a card's items, coins and money are kept

- **The card's record in RAM is the look record** Customize already writes: 0x68 bytes a player at 0x0C37E8B4
  (getter 0x0C089480). It is the 108-byte card record decoded (a pad byte after the level, so the 16-bit counts are
  aligned). The game's own accessors say what each part is:
  - **+0x0A..+0x11: the items owned, 64 bits** (bit n = byte n/8, bit n%8). Test 0x0C086380, set/clear 0x0C0863C0.
    On the card itself these are the record's bytes 9-16 (after the reader's 20; checked: an item given in a run
    came back in the card the game wrote at byte 9). The recomp's `card_make` writes them 0.
  - **Item number to bit:** a table of 200 bytes a fighter at 0x0C18A870 (item number to bit, 0xFF: not one a card
    can own; 0x0C08F040), and back (0x0C08FAE0). About 48-59 items a fighter have a bit; the rest can't be held on
    the card (most likely VF.NET's: the server's `sv_item` list at each start).
  - **The item numbers are the recomp's**: the list's place + 1, the same as the worn items' bytes (+0x30..+0x37,
    costume A's four then B's) and item_names.inc. Checked: the coin table's two items a fighter are the guide's coin
    items wherever the guide names them (Akira's shinai l95; Brad's f45, "None" in item_names.inc, is his coin item,
    so most likely the kiss mark). The game's fighter order is the table's above (Akira, Sarah, Lau, Shun, Jeffry,
    Pai, Jacky, Kage, Lion, Wolf, Aoi, Lei-Fei, Vanessa, Dural, Goh, Brad).
  - **+0x1A, a 16-bit word:** bits 3-4 the challenge coins (0-3; get 0x0C0861E0, set 0x0C086200), bits 5-6 the change
    moves (vf4_custom_patch already keeps the other bits).
  - **+0x52, a 16-bit word: fight money** in 50 G units: bits 0-5 "TEMP_MONEY", 6-11 "SEND_MONEY" (to go to VF.NET
    at the next `cmd=start` as `money_1p`), 12-15 a sequence number (add: 0x0C09F8A0(player, G); its debug text
    names the fields). Each part tops out at 63 (3,150 G). On the card: bytes 0x44-0x45 of the record (checked).
  - +0x38: the low 4 bits `item_curse`; bits 16-20 a 5-bit count the versus events keep (0x0C085B60/80).
- **The player record** (0x1E0 bytes a player at 0x0C37E4F4): **+0x104 = 1 while a card's player is in**. Every
  award checks it. With the recomp's offline card (vf4_cards_patch) it is 1: the game takes the profile's card as a
  real one.
- **VF.NET's `cmd=end`** (0x0C07D560) sends `item_equip` (the 8 worn bytes), `item_have` (each set bit turned into
  its item number by 0x0C08FAE0) and `item_curse`. So the card is where the game itself keeps what it gave; the
  server only stored a copy.
- **"Give an item"**, 0x0C08F280(player, item): no bit for it, or no card (+0x104 0): nothing; else the bit is set.
  Called from: the challenge coins (0x0C0A2E6A), the arcade missions (0x0C099DEA), the versus treasure (0x0C09A55C),
  a versus streak list (0x0C09BC32: 5 items a fighter, table 0x0C19808C, for the side on a run of wins; most likely
  the phantom-orb or streak prize, not yet run), and the network library (0x0C07DA70, 0x0C07DBC2: the server's).

### What the game gives by itself

**Challenge mode** (library `libmission`, work at *0x0C2A0964). At a run's end 0x0C0A2B80(the 8 stages' average rank
0-4, the last stage's route 0-7):
- No card: nothing (unless a debug flag at 0x0C2A0950+16).
- A coin at chance table[route][rank] (floats at 0x0C19C0B0, growing with both) / 100 x `ticket_get`, else money from
  a table (0x0C19C150: 50 G up to 600 G, by route and rank, as Arcadia's "350-650 G at AA"). `ticket_get` is the
  power-on reply's value (0x0C2A0134); offline it stays at the game's own 8, so coins come now and then (best
  case, hard route at AAA, most runs; low ranks almost never). The vfnet revival's 100 gives one nearly every run.
- 0x0C0A2CE0, the coin: coins + 1; at 4, one of the fighter's 2 coin items not yet owned, at random (0x0C19C328, 8
  bytes a fighter); both owned: one of a per-fighter list of Evolution items (pointer 0x0C2A0900, count 0x0C19C714)
  not owned; none left: 1,000 G. The coins go back to 0. All as Arcadia had it.
- Doesn't depend on the network. Not run headless yet (it needs a whole challenge run won by script).

**Arcade missions** (normal mode against the CPU, a mission shown at a fight's start). 0x0C098BC0, at each fight's
start (from 0x0C0260BC):
- First 0x0C098360 must pass: the human players have cards, challenge mode is off, no player flags (0x0C2A01FC), and
  **the network ready** (0x0C07E6C0, a byte at 0x0C2A0130 set at power-on from the network library's state).
- Chance by stage (0x0C1998F8, 16-bit rand 0-32767 against it): 1% at stage 1, 2% at 2-3, 50% at 4, 5-10% after,
  and certain at one late stage (Dural's, by the look of it). Then one of 30 missions (0x0C19BA58, 24 bytes each:
  its two text halves, the count N, flags, its checking routine, its prize), a few swapped by the opponent, and a
  shorter list of 16 (0x0C199C50) from the 6th stage on for players of 3rd dan and below. A debug pair forces one:
  0x0C2A0658 non-zero, 0x0C2A0654 the mission (0-29), still after the chance.
- The 30 missions are the "...回決めろ" lines: N strikes, N throws, combo damage 70+, break N walls, win within 10 s,
  first hit N times, N ukemi, N counters, KO within 15 s, keep 110+ health, win by KO / ring out / Excellent, lose no
  round, down attacks, air combos, a 4-hit combo, N empty jumps, don't go down N times, not blocked N times, down
  them N times, win with fewer than N strikes / throws, guard N, evade N, evade attacks N, not evaded N, more hits
  than them, more guards than them, win the match.
- Prize (0x0C099D40 after the fight, if done): types 0-6 money (50-150 G, 0x0C199930); types 7, 8, 9 an item, one
  per fighter each (0x0C199958, 19 a type): **win within 10 s, break 2 walls and win by Excellent are the three item
  missions** (each fighter's three "mission items"); already owned: 300/400/500 G.

**Versus with two cards** (the same picker's other branch, 0x0C098DE0; also behind the network-ready check): both
players need a card (+0x104) and no flag at 0x0C2A0204. A per-player chance (0x0C2A070C) gives one player the "win the
match" mission; the treasure picks a chest (0x0C09A0C0, its odds from several counts of the two players; not read in full) and an item
from the fighter's three tiers (pointers at 0x0C1997C8, 19 a tier: about 10-19 common items, mostly Evolution's,
then 4-6, then 3-4 rare: the guide's and Arcadia's silver and gold items are in the upper two), skipping owned ones
(0x0C09A4C0, 0x0C09A5C0), into 0x0C2A08EC[player] (money 0x0C2A08F4), given to the winner by 0x0C09A540.
Counters of each kind are kept in the battery RAM's bookkeeping (0x0C3744E8 + 0x23C2.., 0x0C3768A0..A8).

### Headless test (10 Dec)

vf4shot, Final Tuned, player 1's card from VF4_CARDS (Akira), the arcade with the coin-akira script cut short so the
CPU wins the third fight (the card's write at the credit's end):
- As shipped (network-ready 0): no mission at any fight, even with the stage chances poked to certain and the
  debug pair set (0x0C2A068C stays -1).
- With the network-ready test skipped (`VF4_POKE=0983F0=00098B00`: 0x0C0983F2's `mov #1,r11` made a nop), the
  chances poked to certain, the debug pair set to "win by Excellent" and its count poked to done: the mission came
  up at the first fight (0x0C2A068C = 12 at its start), was marked done at the round's end, and **after the match the
  game gave item 11 to Akira** (look +0x0A bit 4, his "Excellent" item); the second fight's (owned now) gave 500 G
  (+0x52 = 0x1280). At game over the game wrote the card: the item at the record's byte 9, the money at 0x44-0x45.
- Then the recomp's card patch put the profile's card back in (made again by `card_make`), and the look record read
  0 items and 0 money: **the award was lost**.

### What blocks it in the recomp

1. **The card is made again from the profile every time it goes back in** (vf4_cards_patch: once out, `card_make`),
   with the item bits, coins and money all 0. Whatever the game gave is thrown away at the next credit, and the
   game never knows what the profile already owns (it would give the same coin and treasure items again).
2. **The network-ready byte** (0x0C2A0130, 0 as vf4_network_patch turns the network library off) stops arcade
   missions and versus treasure/missions altogether. Challenge coins and money don't need it.
3. Challenge mode's coin chance is the game's offline 8 (`ticket_get`), not a server's value: rarer coins than the
   revival server's 100 (which makes them nearly certain). Probably right to keep, or to set on purpose.
4. Nothing else: +0x104 is 1 with the offline card, the card is written at the credit's end (card_written fires), and
   vf4_custom_patch leaves the item bits, coins and money alone.

### Plan: the game's own awards, read back into the profile

1. **Make the card with what the profile has** (`card_make`): the item bits for the card's fighter from
   `Fighter::owned` through the game's bit table (read from RAM at 0x0C18A870 at run time, as vf4_custom_items reads
   its lists; nothing kept), and the coins (0-3) kept per fighter in the profile. Money: 0 on the card each time
   (the profile keeps the total). Needs the raw card place of the coins (look +0x1A): one more RWATCH run on the
   encoder (it builds the card's image in the player record at +0x174, CRCs at 0x0C083936). Half a day.
2. **Read back each field** (offline, the field hook beside the titles' hand-back in vf4_cards_patch): while the
   player's card is the game's (+0x104 = 1, the profile still the card's), compare the look record's 64 bits with the
   card as made; each new bit, turned into its item number, is an item earned for that fighter. The coins word and
   the money word likewise (money's delta in 50 G units, kept as a profile total, shown in Progress; there is no
   shop yet). Hand them to the menu thread as `title_q` does, saved to unlocks.ini; a "new item" toast with the
   item's name. Reading the look record rather than the written card means a quit mid-credit still keeps them.
   One day.
3. **Let arcade missions and treasure run offline**: the one-instruction patch at 0x0C0983F2 (the network-ready test
   in the event check only; 0x0C07E6C0 itself is used by about 20 places in the card code, which would then wait for
   a server). Versus treasure then works in local versus with two profiles' cards. Half a day with the test above as
   a vf4shot regression (forced mission, item seen in the look record).
4. **Keep "an item per win" for the rest**: only items with no card bit (the table's 0xFF: VF.NET's shop, quests,
   Battle Arena) and other versions (Evolution, the first VF4, which have no such code). Items with a bit come only
   from the game's own awards, as on the arcade. Option: a setting for players who want the old rule for every
   item. Cheats > All items open unchanged. UNLOCKS.md and unlock-audit.sh to match. Half a day.
5. **Online**: leave all of it off at first (both boards would decide the same, as the RNG and both cards are the
   same on both, but the readback must then be each side's own player only, and the patch must be on both sides or
   neither: a version change). The cards online already carry each player's profile; adding the item bits to what
   the handshake sends would let treasure run online deterministically later.

Estimate: about 3 days for 1-4 offline, with tests; online another 1-2 once offline is settled.

**Done offline (10 Dec):** steps 1-4, as planned; online unchanged (docs/UNLOCKS.md, "Final Tuned's own awards";
tools/test/awards.sh). Found on the way:
- The coins on the raw card: the record's byte 18 (the plays' high byte), bits 3-4, the look record's +0x1A low byte
  being that byte (bit 0 the plays' 9th bit, bit 1 Final Tuned's mark, 5-6 the change moves). Seen by poking the look
  record's coins and reading the card the game wrote at game over (the write at the pick doesn't take them).
- The player record (0x0C37E4F4) holds the same first 0x20 bytes as the look record, items at +0x0A included: follow
  writes both when it moves the card's fighter.
- The tables' layouts: the bit table indexed by the item number itself; the coin items two 32-bit numbers a fighter;
  the coins' later list 32-bit numbers, the fighters' runs one after another (counts 0x0C19C714); the missions'
  prizes 32-bit, 19 a prize type (types 7-9 the items); the treasure tiers' lists 32-bit, each to -1. The 30
  missions' entries: their two text halves, N, flags, the check, the prize type (3, 4 and 12 the item missions).
- **Free play turns the card events off** (not in the plan): the event check's next test (0x0C07E740: the free play
  setting's copy, 0x0C370BC0, at 1) fails it, and challenge mode's reward on free play is a flat 50 G, no coin
  (0x0C0A2BF8). The owner's answer (10 Dec): skipped offline too, so Play style PC (always free play) has the awards.
- `ticket_get` (0x0C2A0134) is read only by its getter 0x0C07F100, and that only by challenge mode's reward: the coin's
  chance is its table (0x0C19C0B0, floats: route 0-7 by rank C to AAA, 0.001 up to 10.0) times it, in percent. The
  owner's answer: offline 100, the revival's (rank B on any route, AA and up: certain; C: 0.1-0.8%).
- Treasure-only items drop from wins too (the owner's answer): a chest needs two players with cards.
- A few items the game gives aren't in Customize's lists (the game's list has no model for them: Pai's 60, 61, 63,
  Jacky's 56, 59, Kage's 10, Wolf's 51, 54, 55, Brad's 106, 107); kept in the profile all the same.

Risks: the item bits are per fighter but the card holds one fighter's (follow mode changes the card's fighter at
the select: made again then, as now); a profile switched mid-credit (title_profile's rule applies); money has no use
yet; challenge coins at the offline chance may feel rare (a run at AA: about 1 in 10 on the easiest route, 6 in 10 on the hardest); desync if the
event patch or item bits differ between two online boards (so off online until both sides send them).
