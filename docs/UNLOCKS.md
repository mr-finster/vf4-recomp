# Unlocks: what's earned, how, and on which version

Items are earned by playing, the way the arcade's VF.NET cards had players earn things. Each profile's fighters
start at 10th kyu with no items, and winning matches earns ranks and items. On Final Tuned with a card, offline, the
game's own code gives many of its items itself, as it did on the arcade (below). **Cheats > All items open** (Off by
default) opens everything in Customize at once. Progress counts either way, so turning it off again goes back to
what's earned, with nothing lost.

The arcade's own rules were kept on Sega's VF.NET servers, which are long gone, so these rules are this
program's own (`src/host/unlocks.cpp`). There is one ladder for every version, so a fighter's rank reads the
same everywhere.

Everything below is checked by `tools/test/unlock-audit.sh`. It reads each version's item lists from the game
and checks that every unlock has a way to it, printing the table further down.

## What can be unlocked

| Unlock | How it comes | Versions |
| --- | --- | --- |
| Rank (10th kyu up to Champion) | Rank points from wins | All |
| Items (head, face, upper body, lower body) | One for each win, and one more for each new rank, at random from the fighter's items not yet earned. On Final Tuned with a card, offline, not those the game gives one player itself (its missions' and coins') | All (the carts earn them but have no models to show them) |
| Final Tuned's own items | The game's arcade missions, challenge mode's coins and a versus's treasure, with a card, offline | Final Tuned |
| Challenge coins, fight money | Challenge mode and the missions, as the game gives them; kept in the profile (the money shown in Progress, spent in Customize) | Final Tuned |
| Any item, bought | Customize, for fight money: priced by where the game's tables put it | Final Tuned |
| VF1 model | Reaching 1st dan | Final Tuned |
| Change moves, option 2 | Reaching 1st kyu | Final Tuned |
| Costume colors, hair and eye colors, your own colors | Always free | All that have them (no hair, eye or own colors on the first VF4) |
| Stage behind the Customize preview | Always free | All |

## Ranks

- A win against a person gives 2 points; a win against the computer gives 1.
- **From 1st dan on, matches against the computer don't count, won or lost** (since rc6, as at the arcade). A win still
  earns an item.
- A loss at a dan rank or a title takes a point back, but never takes away a rank.
- A loss at a kyu rank costs nothing.
- A draw counts for no one.

| Rank | Points | Rank | Points | Rank | Points |
| --- | --- | --- | --- | --- | --- |
| 10th kyu | 0 | 1st dan (初段) | 20 | Warrior (強者) | 150 |
| 9th kyu | 2 | 2nd dan | 24 | Veteran (猛者) | 174 |
| 8th kyu | 4 | 3rd dan | 30 | Gladiator (王者) | 200 |
| 7th kyu | 6 | 4th dan | 38 | Hunter (名将) | 228 |
| 6th kyu | 8 | 5th dan | 48 | Slayer (智将) | 258 |
| 5th kyu | 10 | 6th dan | 60 | Destroyer (闘将) | 290 |
| 4th kyu | 12 | 7th dan | 74 | Sentinel (拳聖) | 324 |
| 3rd kyu | 14 | 8th dan | 90 | Protector (武聖) | 360 |
| 2nd kyu | 16 | 9th dan | 108 | Guardian (帝聖) | 398 |
| 1st kyu | 18 | 10th dan | 128 | Hero (小覇王) | 438 |
| | | | | Champion (覇王) | 480 |

The titles above 10th dan are Evolution's and Final Tuned's; the English names are from the US PS2 release. The first
VF4's titles branched by win rate after 覇王. They aren't used here, because the progress is shared between versions.

## Items: each version's own lists

A won match draws from the item lists of the version being played. They are the same lists Customize shows.

- **Final Tuned** keeps every Evolution item at the same number, and adds about 35 more for each fighter. Items earned
  on Evolution count on Final Tuned. Final Tuned's extra items can only be earned on Final Tuned.
- **The first VF4's** items are a set of their own (numbers 193 and up). They're earned only on the first VF4, and
  never shown on Evolution or Final Tuned, or the other way round.
- **Carts and discs** of the same version have the same lists. The carts have no item models, so their Customize shows
  no item categories. Items won on a cart still show on that version's disc.
- **Goh and Brad** aren't in the first VF4.
- **Dural** has no items and isn't in Customize. Matches played as Dural (Cheats > Dural) don't count.

## Final Tuned's own awards

Final Tuned's own code gives items with a card (docs/ITEMS-RESEARCH.md), and offline each player's card is their
profile's, so it gives them here as it did on the arcade, with either Play style (the game's own rule turns its card
events off on free play, and makes challenge mode's reward a flat 50 G; offline those two tests are skipped, so Play
style PC, always free play, has them too):

- **Arcade missions:** now and then, at a fight's start against the computer, a mission ("Win by Excellent!"). Three
  of the 30 give an item, one of each fighter's own (win within 10 s, break 2 walls, win by Excellent); the rest, and
  an item already owned, fight money.
- **Challenge mode:** at a run's end, a coin at a chance that grows with the route and the rank, else fight money
  (offline nearly always a coin: the revival server's `ticket_get`, 100, not the game's own 8 with no server). 4
  coins: one of the fighter's two coin items, then one of a list of theirs (mostly Evolution's).
- **A versus's treasure:** in local versus, both players with a card, now and then a chest for the winner: an item
  from the fighter's three tiers, or fight money.

The card carries what the profile owns (each fighter's items and coins), so the game never gives the same item twice,
and what it gives is read back from its record as it happens (only what the record has beyond what the card last
showed; a profile picked mid-credit puts none of its items on another's card; Reset progress or Delete profile
mid-credit: a card made before gives nothing back): new items into the profile, the coins as it left them,
the fight money added to the profile's total (in unlocks.ini, with no cap; the card's own count holds 3,150 G a credit).
Progress shows the profile's fight money (Final Tuned), and Customize spends it: an item not earned yet shows its
price beside its "???", and pressing it twice buys it (the money taken, the item the profile's, and put on). Prices
follow where the game's own tables put the item (`vf4_item_sources`): a versus's treasure 1,000, 2,000 or 4,000 G by
its tier (commonest first), the game's own prizes (missions, coins) 3,000 G, and anything in none of them, which
VF.NET's shop, quests and Battle Arena gave, 8,000 G (VF.NET's own price for a head item). A challenge run gives about
350-650 G. Final Tuned only: Evolution and the first VF4 have no fight money. Cheats > All items open hides the prices
(nothing's locked).

The items the game gives one player alone (its missions' prizes, the coin items and the list after them) aren't drawn
for a win on Final Tuned while the player has a card; a win draws from the rest: the treasure's (a chest needs two
players with cards, so one playing alone still earns them by winning), and VF.NET's shop, quests and Battle Arena
items, which no card holds. Without a card (a profile's No card, Display > Card panels off or Card style set to this
program's panels), on Evolution and on the first VF4, a win draws from every item, as before. Customize's help for one
of the game's items says how it comes.

Offline (`vf4_missions_patch`) the mission picker's network test and the two free-play tests are skipped and
`ticket_get` is 100; the missions' and treasure's chances are the game's own. Online nothing changes: the patch is
never on, the cards carry no items, a win draws from every item as before.

How many items each fighter can earn on each version, and about how many wins it takes from nothing. The two win
counts are against people / against the computer. Each count is from zero on that version alone, and earning
Evolution's items first shortens Final Tuned's. Final Tuned's: the items a win draws with a card, then [the game's own
for one player]; without a card a win draws from both. Regenerated by `tools/test/unlock-audit.sh`.

| Fighter | Final Tuned | Evolution (disc and cart) | VF4 (disc and cart) |
| --- | --- | --- | --- |
| Akira | 71 (54/61) [17] | 54 (38/44) | 28 (16/19) |
| Sarah | 78 (60/68) [24] | 65 (48/55) | 34 (21/24) |
| Lau | 78 (60/68) [25] | 66 (49/56) | 39 (25/29) |
| Shun | 77 (59/67) [19] | 59 (43/49) | 38 (24/28) |
| Jeffry | 71 (54/61) [16] | 50 (35/40) | 27 (15/18) |
| Pai | 70 (53/60) [14] | 47 (32/37) | 23 (12/16) |
| Jacky | 73 (55/63) [17] | 53 (37/43) | 27 (15/18) |
| Kage | 69 (52/59) [14] | 48 (33/38) | 23 (12/16) |
| Lion | 77 (59/67) [17] | 56 (40/46) | 47 (32/37) |
| Wolf | 74 (56/64) [18] | 55 (39/45) | 31 (19/21) |
| Aoi | 74 (56/64) [19] | 57 (41/47) | 44 (30/34) |
| Lei-Fei | 76 (58/66) [18] | 56 (40/46) | 27 (15/18) |
| Vanessa | 74 (56/64) [19] | 56 (40/46) | 29 (17/20) |
| Goh | 72 (54/62) [15] | 50 (35/40) | - |
| Brad | 77 (59/67) [25] | 65 (48/55) | - |

The game also gives a few items Customize doesn't list (its list has no model for them: Pai's 60, 61, 63, Jacky's 56,
59, Kage's 10, Wolf's 51, 54, 55, Brad's 106, 107); they're kept in the profile all the same.

## What counts

- **A match counts** when it's played to its end offline: arcade against the computer, or local versus. Each player at
  the keys is scored for their own profile (Game > Player 1's / Player 2's looks). Both players can use the same
  profile.
- **Online matches don't count.** Rollback replays frames, so one match could be counted twice.
- **Who's at the keys** is noted at the first round's Ready, and the result is read at the match's end, from the game's
  own memory: the fight's phase, and the rounds each player won. A challenger joining an arcade run starts a new match.
- **Progress always counts,** with All items open on or off.
- **Not earned yet:**
  - It's shown dim as "???" in Customize. It can't be tried on, and Random never picks it.
  - It's left off when a look is worn, offline and online. The look itself keeps it, so turning on All items open
    brings it back.
  - Its help says how to get it: win matches as that fighter (on Final Tuned with a card, for one of the game's own
    items: its missions, challenge coins or a versus's treasure), or turn on Cheats > All items open.

## What it looks like

- **Progress** (a main-menu row after Customize): the profile (Left and Right switch it), then a
  row for each fighter in the version being played, in columns: rank (its kanji as an icon), items earned with a bar,
  won, lost and, on Final Tuned, VF1 model and change moves' option 2 (lit once open). Fighters not in the version
  (Goh and Brad on the first VF4, Dural) aren't listed. The page has no help text: the column names say it. With
  Cheats > All items open on, the title says so.
- **Customize:** the fighter's rank sits beside their name, and the record ("3 won, 1 lost") in the bar. Each
  category shows how many of its items are earned ("2/27").
- **The VF1 model's tab and change moves' option 2** say which rank they open at.
- **After a match, an unlock card for each thing earned**, as a platform's achievements:
  - They come in one after another, half a second apart, at the bottom right.
  - Each slides in from the right, stays 5 s, and slides out. At most five are on screen; the rest wait their turn.
  - With the menu open they wait, and play in full when it closes.
- **The cards** (`game_menu::show_unlock`, `assets/ui/overlay.rml`'s `#cards`):

  | Card | Badge | Heading | Title | Line under |
  | --- | --- | --- | --- | --- |
  | New rank | "9" over "KYU" (級 and 段 in Japanese; 1st dan 初; a title its name) | RANK UP | "1st kyu" | the fighter |
  | VF1 model | "VF1" | UNLOCKED | "VF1 model" | the fighter |
  | Change moves | "2" over "MOVES" | UNLOCKED | "Moves · Option 2" | the fighter |
  | Each item | its number in its category over the category ("08" over "HEAD") | NEW ITEM | its name | the fighter |
  | A challenge coin (Final Tuned) | the count over "COIN" | COIN | "2 of 4 coins" | the fighter |
  | Fight money (Final Tuned) | "G" | FIGHT MONEY | "+500 G" | the profile's total ("1250 G in all") |

  An item whose number is something else on costume B shows both names ("Sleeve (Name) / Scratch Marks"), because the
  costume played isn't known.

## Where it's kept

The progress is saved in `unlocks.ini` in the data folder, by profile and fighter: rank points, wins, losses, and one bit
for each item number. That makes it one record shared by every version, and it travels with the data folder. Final
Tuned's challenge coins and the profile's fight money have lines of their own (a file from before them reads the same).
Lines a later build adds are kept and written back as they were; a build from before coins and money (rc1 and
earlier) drops their lines when it saves, so going back to one loses them.

```
fighter = profile fighter points wins losses items (64 hex digits, item 255's bit first)
fighter = 0 2 18 9 0 0000000000000000000000000000000000000000000000000000000000000000
coins = profile fighter coins (0-3)
money = profile G
```

Tests:
- `tools/test/earned.sh` plays matches on every version and checks they're recorded.
- `tools/test/awards.sh` forces an arcade mission on Final Tuned and checks the card holds the profile's items and
  coins, and the game's item and money are read back.
- `tools/test/unlock-audit.sh` checks every unlock has a way to it.
