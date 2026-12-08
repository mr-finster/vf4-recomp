# Customize: the screen as it stands (VF4 Recomp, November 2026)

A spec of Customize (a row of its own on the main menu, after Game, since 23 Nov) in VF4 Recomp, written so VF1-VF3 Recomp can build the same screen and all four games feel
like one family. Everything here is what the code does today (commit ddaa643 and after); the numbers are the code's.
Where a port should differ, section 7 says so.

## The source files

| File | What it is |
| --- | --- |
| `src/host/customise.h`, `customise.cpp` | The screen: its layout (as RML), navigation, try-on, Random, the look options |
| `assets/ui/customise.rcss` | Its styles: every position, size, font and color below |
| `assets/ui/fade.png`, `tools/ui/make_fade.py` | The panel's dark, as one image (made by the script, no game data) |
| `assets/ui/tri-left.png`, `tri-right.png` | The arrows |
| `src/host/vf4_preview.h`, `vf4_preview.cpp` | The live picture: a hidden second game, its camera |
| `src/host/swatches.h`, `swatches.cpp` | The color chips' swatches, measured from the game's own pictures |
| `src/host/looks.h`, `looks.cpp` | Profiles, saved looks, `looks.ini`, share codes |
| `src/host/unlocks.h`, `unlocks.cpp` | Items earned by playing (ranks and locked items; Cheats > All items open) |
| `src/host/item_names.h`, `item_names.cpp`, `item_names.inc` | Item and change-move names (fans' names, English) |
| `src/host/menu.h`, `menu.cpp` | The menus (shared with VF1-VF3 Recomp): `menu_page::screen`, `picture`, `menu_row`, toasts |
| `src/host/lang/*.inc` | The strings (`CU_*`, `G_ITEMS*`, `UN_*`), 13 languages |
| `src/host/vf4play.cpp` | The host's side: `open_customise`, the `customise::Host` callbacks, the picture's placement |
| `src/naomi2/vf4_patch.h`, `vf4_patch.cpp` | The game's side: where a look is written, the camera, the stage, fight results |
| `src/host/vf4_netplay.h`, `vf4_netplay.cpp` | Looks sent online in the handshake |
| `docs/play.md` | The longer history and the reverse engineering behind each piece |

No ROM data is in any of these. Swatches and the preview are made at run time from the player's own ROM; the
swatch cache (`swatches.txt`) lives in the data folder, never in git.

## 1. Layout

### Units and scale

Everything is in dp on a 1280 x 720 reference. One dp is `min(window height / 720, window width / 1280)` pixels
(`menu.cpp`, `dp_of`). So the panel keeps its size relative to the window's height, and a wider window gives the
picture more room.

### Regions (dp, from the top left)

The fighter fills the whole window ("Skyrim-style": done, the default and only layout). The look's controls sit over
its left on a dark shade that fades out to the right.

| Region | Where | Contents |
| --- | --- | --- |
| Picture | the whole window, drawn first (under the RML) | the live fighter, scaled to cover the window |
| Picture's frame (`#picture`) | left 640, top 0, to the right edge, bottom 92 | the fighter is centred in this box |
| Shade (`.cu-fade`) | left 0, full height, 1100 wide | `#070b1c` at 80% to x = 400, then fading to 0 by x = 1100 on a smoothstep curve |
| Title | (36, 30) | "Customize", 56 bold italic |
| Fighter row | (36, 104), 44 tall | key `Q`/`LB`, left arrow, name (36 bold italic), right arrow, key `E`/`RB`, rank badge (earned mode only) |
| Profile | (36, 160), 32 tall | label "Profile", then `< PLAYER 1 >` |
| Costume | (320, 160), 32 tall | label "Costume", tabs "Type A", "Type B", "VF1 model" (Final Tuned) |
| Looks | (36, 200), 564 wide, 32 tall | label "Look", six round 30 dp chips numbered 1-6, "Options", the look's name |
| Categories | (36, 252), 168 wide | a thin line above, then one 44 dp row per category (2 dp apart) |
| Panel | (216, 252), 384 x 352 | the category's name and count (44 tall), then its list or chip rows |
| Info bar | (36, 616), 564 x 40 | what's selected on the left (18), where it is in its row on the right (16) |
| Footer | bottom 48 tall, full width | help text on the left (15), key hints on the right (16); a dark gradient up from the bottom |
| Stage chip | top 26, right 28, 40 tall | key `Tab`/`View`, "Stage", `< Roman Ruins >` on its own rounded backing (`#070b1cc0`) |
| Camera hints | above the footer, right side | `J/L rotate`, `I/K zoom`, `U/M up/down`, `Home reset` (pad: `RS`, `LT/RT`, `R3`) |

### Categories, in order

1. Head
2. Face
3. Upper body
4. Lower body
5. Colors
6. Hair & eyes (not the first VF4, which has none: left out)
7. Moves (Final Tuned only: its change moves)

Each row shows the category's name (20 bold) and a count on its right (14): the items in that place (in earned mode,
"earned/all", e.g. "1/24"), "4" for Colors, "2" for Hair & eyes and Moves. On the carts (Evolution's and the first
VF4's), which have no item models, the four item categories show "-" and are dimmed.

### The item list (Head, Face, Upper body, Lower body)

- A list by name, not a grid of pictures: two columns, or three when the list has more than 28 entries (Final Tuned
  has up to 45). It fills down the first column, then the next.
- Columns are 188 dp apart (124 with three). Row height is `min(36, 300 / rows)` dp; below 26 dp the text gets smaller
  ("tight").
- Each row: its number (14 bold, "01", "02", ...; a dash for the first row), then its name (17 semibold), e.g.
  "07  Bandana Semi-Long". The first row is "None". An item without a known name shows "Item 07".
- The item worn is yellow (`#f2d14b`) with a small "On" at its right.
- Earned mode: an item not earned yet shows as a dim "???" (`#4c5379`) and can't be tried on or chosen.

### Colors and Hair & eyes

- Colors: four rows, "Color 1" to "Color 4", one for each part of the costume. Each row has the values 0-15
  (Final Tuned 0-19) as round chips, then "#" (Custom). Value 0 is "as made" and shows a dash.
- Chips are 27 dp round, nine to a line. Final Tuned's 20 values use 22 dp chips, eleven to a line.
- Each chip is filled with the color as it actually looks on that fighter and costume (the swatches), with its number
  small in the corner. Until the swatches are made (about 30 s the first time for a fighter and costume; the colors'
  chips first, the hair and eyes' about 10 s later) the chips show numbers, and "Matching the colors to this
  fighter…" shows under them. The fighter on the screen is made first; while Customize stays open the rest are made
  in the background, nearest first, so most are ready before they're reached.
- A part whose color changes nothing on this costume is dimmed (30%), with "No effect here" under its label.
- Custom ("#"): a color of the player's own, typed as 6 hex digits. It is local only (see section 6).
- Hair & eyes: two wide rows of 44 dp chips: hair 0-2, eyes 0-3, each row ending with Custom ("#": a hair
  or eye color of the player's own, local only as the others).
- The worn chip has a 2 dp yellow ring; the selected chip has a 2 dp white ring on a lighter fill.

### Moves (Final Tuned)

Two groups, "Change move A" and "Change move B", each with options 1 and 2 by name (or "Option 2" where no name is known) (40 dp rows), e.g. "2  Mid Punch (6P)". The one
on is yellow with "On". In earned mode, option 2 is dimmed with "From 1st kyu" where "On" would be.

### Fonts

- Barlow Condensed (Medium 500, SemiBold 600, Bold Italic 700) for everything Latin.
- Noto Sans JP, KR, SC and TC (Medium, Bold), subset to the menus' strings, for Japanese, Korean and Chinese.
- Noto Sans Cyrillic (condensed) for Russian.
- JetBrains Mono SemiBold for monospace bits elsewhere in the menus.

### Colors

| Use | Color |
| --- | --- |
| Shade, backings | `#070b1c`, `#0b1026` |
| Accent (selection bar, worn, "On", slot worn) | `#f2d14b` |
| Category shown (bar and glow) | `#d8213a` |
| Titles and selected text | `#ffffff`, `#eef1ff`, `#e6eaff` |
| Body text | `#d8ddf5`, `#c8cff0` |
| Muted (labels, counts, numbers) | `#9aa4cf`, `#7f89b8`, `#6f79a8`, `#5c6694` |
| Dimmed (not available, locked) | `#4c557f`, `#4c5379` |
| "Trying on", "Matching the colors" | `#8fd0ff` |
| Thin lines | `#ffffff1c` |

### Highlight style

- What's selected anywhere: a soft glow from the left (`#f2d14b` at 25% fading to clear) with a 3 dp `#f2d14b` bar
  at its left edge, the text white. No boxes round things.
- Tabs (costume, profile, options): a 2 dp underline, yellow for the one on; selected adds a 22% yellow fill.
- The category shown: a red bar and red glow (`#d8213a`), kept while the cursor is in its panel.
- Look chips: the worn one filled yellow with dark text; a used one light; an empty one dim; selected ringed.

### Animations and timings

- **Hover try-on:** when the cursor rests on an item or chip for **0.15 s**, the fighter is shown wearing it. A sweep
  across the list starts nothing. Moving off goes back to the kept look after the same rest. A (Enter) keeps it.
- **How long a change takes to show:** about **0.6 s** for an item or hair/eyes; about **0.5 s** for a color only;
  about **0.8 s** for a new fighter or costume. So a hover shows in about 0.75 s from the cursor arriving.
- **While a change loads:** the last picture stays, dimmed slightly (`rgba(6, 10, 24, 70/255)`), with a spinner over the
  fighter. A light dim on purpose, since trying things on is frequent and shouldn't feel like a hang.
- **First open:** the preview starts booting when the Game page opens (8-10 s), so it's usually ready. Until the first
  picture, the window is `#0b1026` with a spinner and "Getting the fighter ready…".
- **The picture:** the fighter breathes in their stance, the first round's "Ready", looped seamlessly. It runs at the
  game's 59.76 fields a second, with in-between frames on faster screens (two a field at 120 Hz: about 119.6 new
  pictures a second, measured).
- **Notices:** toasts at the bottom right for about 2-5 s (copied code, pasted, look full, locked item).
- There are no other animations: no slide-ins or fades on the panel.

## 2. Controls

Navigation is the shared menus': Up/Down/Left/Right go to the nearest selectable element that way, with the fixes
below. From a category, Right goes into its grid and Up/Down move between categories; from the grid's first column,
Left goes back to the category shown.

| Action | Pad | Keyboard | Mouse |
| --- | --- | --- | --- |
| Move | D-pad, left stick | arrow keys | hover, click |
| Keep (put on) / choose | A | Enter | |
| Back (close Customize) | B | Esc | right click |
| Remove (that place bare, or that color/hair/eyes as made) | X | Delete | |
| Random look | Y | R | |
| Previous / next fighter | LB / RB | Q / E (or Page Up / Page Down) | the arrows |
| Stage behind the fighter | View (from anywhere) | Tab / Shift+Tab (from anywhere) | |
| Turn the camera | right stick left/right | J / L (held) | drag over the picture |
| Nearer / further | LT / RT | I / K (held) | wheel over the picture |
| Up / down (in a close-up) | right stick up/down | U / M (held) | drag up/down |
| Reset the camera | R3 | Home | |
| Copy the share code | (Options) | Cmd/Ctrl+C | |
| Paste a share code | (Options) | Cmd/Ctrl+V | |
| Choose a saved look | select 1-6 and A | select 1-6 and Enter | |
| Profile | Left/Right on Profile; A renames | the same | |

- Each category eases the camera to its own view (section 3). Held camera keys and sticks move it by time from there:
  turn 120° a second, distance 1.6 units a second, height 0.45 a second. Stick dead zone 0.2. A mouse drag turns 0.4° a
  pixel and moves height 0.003 a pixel; a wheel notch is 0.25 units. Any of these takes over from a category's ease;
  Reset (Home, R3) eases back to the category's view whatever's held. Losing the window's focus lets go of held keys.
- **Close-ups:** distance goes from 0.6 to 4.2. Nearer than 3.6 (PICTURE_AT), the game's camera stays at 3.6 and the
  picture is enlarged instead (3.6 / distance, so up to 6x at 0.6), drawn finer as it's enlarged (3 to 6 times the
  game's 480 lines, about 0.6 of a drawn pixel a screen pixel) so it stays sharp. Height (0 to 1) is the point of the
  picture at the frame's middle, 0 its top.
- **Saving:** there is no save button. Every change is kept at once and written to `looks.ini`.
- **Options** (on the look row): Rename, Copy to next look (the next empty one, which is then chosen), Copy share
  code, Paste share code, Clear this look.

## 3. The preview

### How the hidden game runs

The picture is a second, unseen copy of the same game (`vf4preview::Preview`): its own board, recompiler and renderer,
on its own thread. It never takes input from the player and never touches the player's game.

1. **Boot.** It loads the same zip and boots on its own (8-10 s), started when the Game page opens.
2. **To the select.** A fixed script: a coin at field 700, Start at 800, the cursor right at 900 and up at 912. The
   boot is the same every time, so these fields work on every version but the first VF4, which boots slower: there
   every one is 150 fields later. A save is made on the select at field 930 (1080).
3. **The pick.** The select slot under player 1's cursor is given the fighter asked for (as Cheats > Dural does),
   then P picks costume A or Start+P costume B (field 936).
4. **The fight's loading.** The game reads the look from player 1's record during the loading (fight phases 0-2).
   The look is written there each field. A save is made as the loading begins: it serves every look of that fighter
   and costume, so a new look replays from here, not from the select.
5. **Skipped:** the stage's fly-in (phase 5 moved straight on to 6), the entrances (Start, as the arcade allows) and
   the round's call (45 fields, "Round 1" over the picture).
6. **The showroom.** The first round's "Ready" (phase 9): both fighters in their stance. Its countdown is held so it
   never runs out, and it's shown over and over through the preview's own camera. A save is made here too.
7. **What's left out:** the 2D (the HUD, the round's name), and the opponent. Their 3D within 1 unit of where they
   stand is not drawn, nor their shadow (`Renderer::hide_near`). The round's own camera sweep is turned off
   (`vf4_camera_hold`), so the eye stays where the preview put it.

### Feeding it changes

`want(fighter, costume, look)` returns a request number. Then:

- Same fighter and costume, a new look: replay from the loading's save (about 0.6 s).
- Colors only: from the loading's save, run to the loading's 160th field (or its end, if later) with the new colors
  and compare its video RAM and Elan RAM with a save made the same way with the colors shown. Only the bytes that
  differ (14-31 KB) are copied into the Ready save (about 0.5 s). Not the 80th field: some fighters recolour a part
  later (Lau's costume A by about the 100th field, his costume B at the loading's end, past the 130th). Over 256 KB of difference, or a color to or from "as made" that loads a texture
  of its own, it does the full replay instead. This was checked pixel for pixel against a full replay, for every fighter and both costumes, colors to and from
  "as made" and between colors.
- New fighter or costume: replay from the select (about 0.8 s).
- Stage: `stage(number)`, replayed from the loading.
- The fields before a request's first picture run as fast as they can; the spinner stays until that picture exists.
- `first_picture_of(request)` gives the first picture of a request, the same moment of the loop every time, for
  comparing two looks pixel by pixel (the thumbnails tool, tests).

The preview draws at 3x the game's resolution in the window's shape, using the game's own widescreen patch. It's drawn
on the GPU without waiting: the GPU's thread fills a buffer and marks it ready, so a field costs about 9-10 ms.

### The camera

Each category has its own view, and the camera eases there (most of the way in a quarter of a second, 1 - e^-12t;
the yaw the short way round) when the category or the fighter changes. Turning or zooming takes over till the next
change; Reset (Home, R3) eases back to the category's view.

| Category | Yaw | Enlarged (as seen from 2.8) | Placed |
| --- | --- | --- | --- |
| Head | 135° | 1.93 x √g | the eyes 0.40 of the way down the picture's frame |
| Face | 150° | 3.29 x √g | the eyes at 0.42 |
| Hair & eyes | 155° | 3.5 x √g | the eyes at 0.42 |
| Hair & eyes, the cursor on the eye row | 160° | 5.0 x √g (distance 0.6 at the most) | the eyes at 0.45 |
| Upper body | 135° | 1.81 x g | the eyes at 0.17 |
| Lower body | 115° | 1.6 x g | the floor at 0.90 |
| Colors, Moves | 135° | 1.0 x g | the floor at 0.84 |

- g = 1.5 / the fighter's eye height over the floor, so every fighter fills a view alike (Jacky's eyes are 1.60 over
  the floor, Lion's 1.30). The head views take its square root: heads differ less than heights. The eye heights were
  measured once on Final Tuned: glasses tried on each fighter, the rows of the picture they changed.
- The 3D camera stays 3.6 away (PICTURE_AT) for anything nearer, and the picture's enlarged instead: most versions aim
  the camera at the hips themselves, so coming in leaves the head and the shoes out, and from 3.6 there's room over
  the tallest heads for hats.

| Value | Default | Range | Meaning |
| --- | --- | --- | --- |
| Yaw | the category's | all the way round | 0 from the fighter's left side, 90 from in front |
| Distance | the category's | 0.6-4.2 | from the point looked at; below 3.6 the picture's enlarged 3.6 / distance |
| Height | the category's | 0-1 | the point of the picture at the frame's middle, 0 its top, 1 its foot |
| View | 45° tall | fixed | |
| Point looked at | 0.76 above player 1's floor | | at player 1's place, in their own frame (forward = toward player 2) |

- The earlier versions aim the camera 1 above the floor themselves: their view is widened (half-height tan 22.5 +
  0.24 / distance) and only its lower tan 22.5 / that shown, the same framing as Final Tuned's at any distance.
- The fighter is placed in the middle of the picture's frame (`#picture`), not the window's middle. The camera is
  moved sideways with them (`across(x)`, -0.9 to 0.9 of the half-width), so the picture still fills the window.
- The host scales the picture to cover the window, enlarges it for close-ups, and keeps it from leaving a gap at any
  edge; it tells the screen how much of the picture the frame shows (`Host::shown`), so a view puts its point exactly.

## 4. Random

Y (R) dresses the look worn at once, and it's kept (it changes the saved look):

- **Each of the 4 item places:** bare 1 time in 3; otherwise any item of that place's list, all equally likely. In
  earned mode only from the items earned. On the cart, which has no item models, the places stay bare.
- **Each of the 4 colors:** any value from 0 (as made) to 15 (Final Tuned 19), all equally likely. Custom colors are
  cleared.
- **Hair:** 0-2. **Eyes:** 0-3. All equally likely.
- **Change moves (Final Tuned):** each move's option 1 or 2 at even odds. In earned mode, below 1st kyu, both option 1.
- **Not changed:** the fighter, the costume shown, the VF1 model, the look's name.
- The random numbers are seeded from the system each run, so they're not repeatable.

### Locks (items earned by playing)

On by default (Cheats > All items open lifts the locks; progress counts either way):

- Each profile's fighters start with no items, at 10th kyu.
- A match won gives one item, at random from those not yet earned, plus rank points: 1 against the computer, 2 against
  a person. Each new rank gives one more item.
- Ranks go from 10th kyu to 1st kyu, then 1st dan to 10th dan, then the 11 titles Evolution and Final Tuned had above
  10th dan: Warrior, Veteran, Gladiator, Hunter, Slayer, Destroyer, Sentinel, Protector, Guardian, Hero and Champion
  (the US PS2 release's names for 強者, 猛者, 王者, 名将, 智将, 闘将, 拳聖, 武聖, 帝聖, 小覇王 and 覇王; in Japanese the kanji,
  in Chinese and Korean their own). A kyu rank takes 2 points; the dan ranks take 4, 6 and so on up to 20, and the
  titles 22 up to 42. 1st dan comes at 20 points, 10th dan at 128, Warrior at 150, Champion at 480 (240 wins against
  people). A loss at a dan rank or a title takes a point back, but never a rank. One ladder for every version, the
  progress being one: the first VF4's own titles branched (by the win rate after 覇王, on to 大帝 and 皇帝, as fans'
  guides have its Ver.C) and aren't kept; nor are the one-off titles Sega gave tournament winners (鳳凰, 豪傑, 大覇王).
- Final Tuned's VF1 model comes at 1st dan; its change moves' option 2 at 1st kyu.
- Colors, hair, eyes and custom colors are always free.
- What isn't earned is left off when a look is worn (offline and online), but the look keeps it, so turning the mode
  off gives it back.
- After a match an unlock card for each thing it brought, as a platform's achievements do (docs/UNLOCKS.md has the
  cards and every unlock's way): the new rank, the VF1 model or change moves a rank opens, and each item. They queue at
  the bottom right, coming in half a second apart, five on screen at most; each slides in from the right (0.35 s,
  eased), stays 5 s and slides out. A gold square badge (a rank's number over "KYU" or "DAN", an item's number over its
  category), a small gold heading ("RANK UP", "UNLOCKED", "NEW ITEM"), the title (the rank, "VF1 model", the item's
  name) and the fighter under it; a gold line along its foot. Navy card, 2dp border #2a3466, the badge's gradient
  #ffd23f to #ff8f1f, Barlow Condensed.
- Matches are read from the game's own RAM: the fight's phase and each player's rounds won. Only offline matches count;
  online, rollback would count a match twice.
- Kept in `unlocks.ini` by profile and fighter, so progress is shared by both Evolutions and Final Tuned.

## 5. Saved looks

- **4 profiles**, named "PLAYER 1" to "PLAYER 4" by default, renamable (up to 12 letters).
- **6 looks per fighter** in each profile, each with an optional name (up to 12 letters; unnamed shows as "Look 3").
- **One look worn per fighter** per profile: choosing a look's chip wears it.
- **Player 1's and Player 2's profile** are chosen on the Game page ("Player 1's looks", "Player 2's looks"); by
  default profiles 1 and 2. Customize opens on player 1's profile and can switch to any.
- Each player's fighter is dressed from their own profile, so a mirror match can show two different looks.
- **Where:** `looks.ini` in the data folder: beside the program (portable, the default), else
  `~/Library/Application Support/VF4 Recomp/looks.ini` on macOS (`VF4_DATA` overrides it for tests). It's one file for every version. Written on each change (to `looks.ini.new`,
  then renamed over the old file).

### The file format

```
# Game > Customize's looks: ...
player1 = 0
player2 = 1

profile = PLAYER 1
active = 0 0 2 0 0 0 0 0 0 0 0 0 0 0 0 0
slot = 1 0 3 0 12 0 4 0 0 9 1 2 Beach
vf1 = 1 0
moves = 1 0 2
rgb = 1 0 1A2B3C - - -

profile = PLAYER 2
...
```

- `player1`, `player2`: each player's profile, 0-3.
- `profile = name`: begins a profile; the lines after it belong to it.
- `active`: the look worn by each of the 16 fighters, by the game's fighter numbers (0 Akira, 1 Sarah, ... 13 Dural,
  14 Goh, 15 Brad).
- `slot = fighter slot item1 item2 item3 item4 color1 color2 color3 color4 hair eyes name`. Items are numbers in the
  fighter's own list (0 none); colors 0-15 (Final Tuned 0-19, 0 as made); hair 0-2; eyes 0-3. Only looks that differ
  from empty are written.
- `vf1 = fighter slot`: that look's VF1 model on (Final Tuned).
- `moves = fighter slot bits`: bit 0 move A's option 2, bit 1 move B's.
- `rgb = fighter slot RRGGBB|-` x 4: custom colors per part.
- `hairrgb = fighter slot RRGGBB`, `eyergb = fighter slot RRGGBB`: custom hair and eye colors (Evolution and Final Tuned).

`unlocks.ini` beside it holds the earned mode's progress:
`fighter = profile fighter points wins losses <64 hex digits>`, a bit for each item by number, item 255's first.

## 6. Share codes

A look as a short code to type or paste, e.g. `SR-4K7Q-9M2P-X3D0`.

- **Tag:** the fighter's two letters: AK SR LA SH JE PA JA KA LI WO AO LE VA DU GO BR (the game's fighter numbers 0-15).
- **Body:** Crockford's base 32: `0123456789ABCDEFGHJKMNPQRSTVWXYZ` (no I, L, O or U). Shown in groups of 4 after a dash.
- **Reading:** any case; I and L read as 1, O as 0; dashes and spaces ignored. The tag is read from the letters as
  typed.
- **Version 1, 12 letters (60 bits)**, for any look that fits:
  - version (2 bits, = 1)
  - items 1-4 (7 bits each)
  - colors 1-4 (4 bits each)
  - hair (2 bits)
  - eyes (2 bits)
  - check (10 bits)
- **Version 2, 16 letters (80 bits)**, only for a look version 1 can't hold (Final Tuned: an item past 127, a color
  past 15, the VF1 model or change moves):
  - version (2 bits, = 2)
  - items (8 bits each)
  - colors (5 bits each)
  - hair (2 bits)
  - eyes (2 bits)
  - VF1 model (1 bit)
  - change moves (2 bits)
  - 9 spare bits
  - check (10 bits)
- **Order:** the most significant bit first: the version, then the fields as listed. The letters read from the top.
- **Check:** 10 bits over the fighter and the look, catching a typo, two swapped letters or a code pasted onto another
  fighter:
  ```
  h = 0x2F3 ^ fighter * 0x9E37
  for each 5 bits of the look, lowest first: h = (h * 31 + those 5 bits + 7) & 0xFFFFF
  check = (h ^ h >> 10) & 0x3FF
  ```
  A version 2 code for a look version 1 could hold is refused, so each look has exactly one code.
- **Not carried:** custom colors. A part with one is sent as color 1, the value whose place it takes.
- Final Tuned keeps every Evolution item at the same number, so a code means the same look on both Evolutions and
  Final Tuned.

### Online

Yes, synced, at the start of each session (online version `vf4-online-7`):

- Each side sends its player 1 profile's name and worn looks in the handshake's extra field (the guest's hello, the
  host's welcome), up to 320 letters: `name|CODE,CODE,...`.
  - The name is up to 12 printable letters, without `|` or `,`.
  - Each look is its share code without dashes.
  - A fighter dressed as made is left out.
- Every field, the host's looks dress player 1 and the guest's dress player 2, on both machines.
- Each side also runs its own looks through the same decoding, so both dress exactly alike and the match stays in sync.
- A code a build can't read leaves that fighter as made, on both sides alike.
- Looks are fixed for the session; changes made during it show next time.
- In earned mode, what isn't earned is left off what's sent.

## 7. Keep the same across the four games, or do differently in a port

### Keep the same

- **The layout:** the full-window fighter, the panel over the left on the 1100 dp fade, and every region's position
  in dp on the 1280 x 720 reference. It's what makes them look like one family.
- **The look:** the colors, Barlow Condensed, the glow-from-the-left highlight with the yellow bar, yellow for "worn"
  with "On", blue for "Trying on", the red bar for the category shown, no boxes.
- **Every control in the table above:** the same buttons and keys in all four, including Y/R for Random, X/Delete for
  Remove, Tab/View for the stage and J/L/I/K/U/M/Home for the camera.
- **Try-on by resting:** the 0.15 s rest, the last picture dimmed lightly with a spinner while a change loads, never a
  blank.
- **Saved looks:** 4 profiles, 6 named looks per fighter, the Options menu's five entries, saving on every change, and
  Player 1's and Player 2's profile chosen on the Game page.
- **The file format's shape** (`profile`, `active`, `slot` lines), each game with its own file in its own data folder.
- **Share codes:** the alphabet, the groups of 4, the fighter tag first, the 10-bit check and the version bits.
- **Random's rules:** a place bare 1 time in 3, the rest even.
- **The earned mode,** if those games get one: the same ranks, points and notices.
- **Online:** looks sent once in the handshake as share codes, applied identically on both sides.
- **The string IDs** (`CU_*`): the translations carry over.

### Do differently in a port

- **Make share codes game-specific.** VF1-VF3 share fighters' names with VF4, so the tags collide: a VF3 code for
  Akira would read as a VF4 Akira code. Seed the check differently per game (replace `0x2F3` with each game's own
  constant) so a code pasted into the wrong game fails the check rather than giving a nonsense look. Keep the tags
  (AK, SR, ...) and add the new fighters' own.
- **Categories:** use only what each game can change. Earlier games may have no items, just costumes and colors.
  Leave a category out entirely rather than showing it empty with "-" (VF4 shows "-" only for its cart, which shares
  the disc's list). Keep the order: places, then Colors, then Hair & eyes, then anything game-specific.
- **The picture:** the hidden second game needs the save states, a scripted way to the first round's Ready, and a hold
  on its countdown. If a game can't hold Ready, loop a saved stretch of the stance instead. The opponent and the HUD
  have to be left out somehow: VF4 drops them in the renderer. Keep the camera's meaning (yaw 0 from the side, 90 from
  in front, default 135, distance 2.8 shows them whole) and scale the distance to each game's units.
- **Swatches:** if a game's colors are palette entries, read them from RAM at run time rather than measuring pictures.
  Either way, nothing made from the ROM goes into git.
- **Item lists with more than 28 entries:** VF4 switches to three columns; a game with very long lists may want
  scrolling instead.
- **Fighter numbers** in `looks.ini` follow each game's own roster.

### Known limits today (VF4)

- Custom colors are local only: not in share codes and not sent online.
- The carts (Evolution's and the first VF4's) have no item models, so their item categories are empty (they still
  earn items for the discs in earned mode).
- The first VF4 has no hair or eye colors and no colors of your own. Its items are a set of their own, numbered from
  193 (Evolution's and Final Tuned's go up to 192); their names are Evolution's where the item's the same, the PS2
  guides' for the rest.
- Online looks are fixed at the handshake.
- The earned mode counts offline matches only.
