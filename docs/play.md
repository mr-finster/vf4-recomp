# Playing (vf4play)

The player: the recompiled core (SH-4, ARM7, AICA, the board), the GPU renderers (Metal on a Mac, SDL's GPU API with Vulkan elsewhere), and VF1-VF3 Recomp's menus with
keyboard, gamepad and sound. Five versions: Evolution (cart and disc), Final Tuned, VF4 (cart and disc). Widescreen
(16:9) is on by default. No netplay yet.

## Build and run

```bash
cd vf4-recomp && brew install sdl3 && make build/bin/vf4play
```

`make pgo` makes the profile the build uses (`build/vf4.profdata`): a scripted fight on the Evolution cart at
`~/Downloads/vf4evoct.zip`, and Final Tuned and the VF4 cart too when their zips are in `~/Downloads/vf4-roms`. It
deletes `build/obj` and `build/bin` to build afresh with it.

```bash
cd vf4-recomp && build/bin/vf4play
```

The Mac download: `tools/mac/package.sh` builds `build/package/VirtuaFighter4Recomp-mac.zip`, the app (Apple silicon,
macOS 11 and later, ad-hoc signed, only macOS's own libraries: SDL3, FreeType and zstd are built in from their
release tarballs by `tools/mac/deps.sh`), with `tools/release/README.txt` and the LICENSES.txt that
`tools/release/licenses.sh` writes. `VF4_VERSION=v0.1.0` sets the version it carries; the icon is
`tools/release/make_icon.py`'s. The app is universal, Apple silicon and Intel (each half built on its own, joined with
lipo): the SH-4's floating point is set up on x86-64 as on ARM64 (`src/sh4/sh4.cpp`, docs/step3-recompiler.md's x86-64
checks), so both play the same, online too. The Intel half checked under Rosetta: Final Tuned on the GPU renderer,
1,800 fields, about 7 ms a field in the core.

Windows and Linux (2026-11-19), the 3D through SDL's GPU API (Vulkan) where there's a Vulkan driver, else on the CPU
(SDL shows the picture through Direct3D, Vulkan or OpenGL, as it finds):
- Windows: `tools/win/build.sh` cross-compiles on the Mac with MinGW-w64 (as VF1-VF3 Recomp's) into
  `build/win/VirtuaFighter4Recomp-windows.zip`: VirtuaFighter4.exe (its icon, version and the UTF-8 manifest as
  resources), SDL3.dll, the assets, `tools/win/README.txt` and LICENSES.txt (`--windows`: zlib, the MinGW-w64 runtime,
  winpthreads). `tools/win/build.sh vf4run` makes the headless runner too: under Wine (the `xgpu-wine` image, x86-64
  through Rosetta) it matches the reference's attract (3,000 fields) and versus (13,300). The game itself under Wine
  (SDL's offscreen video): Final Tuned and Evolution boot and play at 60 fields a second and a 900-field run quits
  cleanly; window creation under Wine's X (xvfb) failed and Wine itself was unsteady under Rosetta (one run hung at the
  end, one crashed in Rosetta before starting), so it wants trying on a real Windows PC.
- Linux: `tools/linux/build.sh x86_64` (the Steam Deck and PCs: in Valve's Steam Runtime 3 "sniper" SDK, gcc 14
  without link-time optimization, which stops it with an internal error) or `arm64` (Ubuntu 22.04, gcc 12) into
  `build/linux-<arch>/VirtuaFighter4Recomp-linux-<arch>.tar.gz`: the program, SDL3 in lib/ (found by its rpath),
  the assets, a launcher, `tools/linux/README.txt` and LICENSES.txt. The x86-64 one checked in the sniper image itself
  (Final Tuned on SDL's OpenGL renderer, Mesa's llvmpipe, no Vulkan driver: 1,500 fields, quit and saved).
- The Mac's and Linux's log lines all go to stderr (log.txt), none through SDL_Log, which on Windows goes elsewhere;
  quitting logs "quitting", "the game's threads stopped" and "saved", for reports of a game that won't close.

Linux on ARM64 was first checked in Docker (Ubuntu 22.04, gcc 12, SDL3 built from the same tarball) with no Vulkan
driver at all, where SDL shows the picture through its OpenGL or OpenGL ES 2 renderer. CRT colors, brightness and gamma work on those two renderers too (the
same shader in GLSL, `src/host/crt_colours.h`, shared with VF1-VF3 Recomp); `build/bin/crttest` checks them pixel by
pixel against the CPU's arithmetic on whichever renderer `SDL_RENDER_DRIVER` names (gpu, opengl, opengles2).

It opens the version last played; Game > Version picks another (each version's zip, `naomi2.zip` beside it, and a
disc version's `.chd` beside that). Nothing from any of them is ever written anywhere.

## Controls

| | Player 1 | Player 2 | Gamepad |
|---|---|---|---|
| Move | arrow keys | I J K L | d-pad or left stick |
| Guard | Z | B | X |
| Punch | X | N | A |
| Kick | C | M | B |
| Start | 1 | 2 | Start |
| Coin | 5 | 6 | |
| Menu | Esc | | Back |

A gamepad also has guard+punch (LT), punch+kick (RB), guard+kick (LB) and all three (RT). The first gamepad is player
1, the second player 2. Every control can be changed in Controls. F11, F or Alt+Enter full screen, F3 starts the game again, F5 steps
the resolution, F1 and F2 are the cabinet's test and service buttons.

## The menu

Esc (or the gamepad's Back) pauses the game and opens it:
- Display: the picture's shape (Fit the window, the default, the original 4:3, 16:10, 16:9 or 21:9 ultrawide), full screen, resolution (1x-6x), antialiasing (off, 2x or 3x, on the GPU: drawn that many times larger each way and averaged, as VF1-VF3's), renderer (Auto, GPU or CPU),
  window size (a whole multiple of the arcade's 480 lines: 1x is 640 x 480 for 4:3; Free when resized by hand),
  frame limit (the most pictures shown a second: 30, 60, 120, 144, the screen's refresh rate, or off; the game's
  speed never changes), smooth motion (below), V-Sync, HUD, screen filter (scanlines or CRT), CRT colors,
  brightness, gamma, show FPS.
- Sound: volume, and music and effects (voices, hits and the announcer) each within it. Each stage's music is one
  long sample at the top of sound RAM (`vf4_music_base`), so the channels playing from there are added up on their own
  and mixed at the music's volume, the rest at the effects' (`aica.h`); the game's state never changes, so online
  players can set them as they like.
- Game: language, play style (PC: free play and straight into the game; Arcade: coins and the BIOS's boot), Shun's
  red face (on, the default: drunk Shun's face reddens as on Japanese machines; Evolution and Final Tuned only show it
  in the Japan region, and `vf4_red_face_patch` makes that one region test pass on the Export BIOS; the first VF4
  always shows it; online, the host's setting), start the game again, log file (log.txt in the data folder, the last three runs kept as log.1-3.txt, and each
  version's last run kept as log-vf4.txt, log-vf4tuned.txt and so on, made as the game ends; after a crash or a freeze it's made
  as the game is next started, so till then send log.txt; send it with a bug report), version, add a version.
- Arcade: the game's own settings (the test menu's Game Assignments: difficulty, rounds, energy, time limit, stage
  select, continue, versus finish; changes start the game again when the menu closes), the test menu, a service
  credit.
- Online: play someone over the network (below).
- Cheats: Dural on the select: Off, Player 1, Player 2 or Both. Dural, the boss, is in every version's select list
  (slot 0, fighter 13) but can't be picked; VF4 and Evolution keep a place for her on the grid (top left, by the
  timer) but draw nothing there, no picture and no model (tools/mac/dural-select.sh, 27 Nov). So whatever fighter the
  chosen players pick, in any costume, they play her: as they press the button that picks, the slot under their
  cursor is made hers (`vf4_dural_patch`). All five versions (Final Tuned's list has no slot of hers: the pick is made
  hers on the select itself). Online, a match plays the host's setting, player 1 the host (NET_VERSION vf4-online-8:
  the setting's two players in the blob). settings.ini's cheat_dural: 0 to 3 (1, as before, player 1).
- Controls: each player's keys and pad buttons, and Set up buttons: for an arcade stick or a pad whose buttons come
  out wrong, press each direction and button when asked (Delete skips one, Esc stops); the pad's own mapping is
  kept in settings.ini (pad_mapping) and used from then on. A stick SDL doesn't know is given a stick's layout, and a
  gamecontrollerdb.txt in the data folder is read too.

## Online

Online play is VF1-VF3 Recomp's: rollback netplay (`src/net`), its Online pages (`src/host/online.cpp`) and its
lobby. VF4's side (`src/host/vf4_netplay.cpp`) makes the board the session's game: both machines start from the
host's EEPROM and battery RAM (its arcade settings and rankings) and the host's picture shape, the boot runs unseen
on both, and each field after that runs from the two players' inputs. A late input is guessed; when the real one
differs, the game goes back to a save state and runs the fields again (a rollback). Both games check every 30
fields that their states are the same.

- Play by address (Online > More > Play by address): on the same network, or both on a VPN such as Tailscale. One
  player hosts (its address and port on screen, port 7700 unless changed), the other joins with that address.
- Room codes, Quick match, the rooms list and watching need the lobby, VF1-VF3 Recomp's (tools/lobby there). Its
  address is `.lobby-url` (kept out of git): in the main checkout a link to VF1-VF3's own file, so VF4 reads the same
  one (a worktree's build reads the main checkout's); `VF_LOBBY_URL=none make` builds without one. The live lobby
  takes VF4's five sets (deployed 30 Nov, vf4-online-9), each matched only with its own set, version and game files.
- Rooms 2, as VF1-VF3 v0.1.23-alpha's (`src/host/online_room.{h,cpp}`, theirs as they are): a room the lobby owns, the
  winner stays on, a visible line, READY or AWAY (SKIP THIS TURN while called), watching the room's match while in
  line, the room page, Room settings for its creator. The rules mean, in VF4: Dural off takes Cheats > Dural out of
  the host's start; Challenger picks the stage sets the arcade's Stage select (on Selective, off Random) in the
  host's start; Winner may change character off steers the winner's cursor back to the fighter they won with, by
  input, at a new challenger's select (each version's grid, `vf4net::select_width`: Final Tuned 5 a row, Evolution 8,
  the first VF4 7; their costume by the word they picked with). VF4 has no names on its energy bars, so the room's
  streak isn't drawn over the winner's bar: the room page and the banners show it. The match's decision is read
  from the game (`vf4net::Score`, `vf4_fight_read`): VF4 takes the loser out at the deciding KO and keeps the rounds
  till the next match loads.
- Game > Check for updates: once a day at the start, GitHub's mr-finster/vf4-recomp releases asked
  (`src/host/update_check.h`, VF1-VF3's as it is); a newer one is a line on the main page and a note once. Only a
  release's build (its version a tag) asks. `VF4_UPDATE_URL` points a test elsewhere.
- Both players need the same version and ROM (its hash is compared), and the same online version
  (`vf4net::NET_VERSION`).
- In a match the menu doesn't pause the game. Your own EEPROM and battery RAM are put back afterwards, and the game
  boots again for you alone.

Tests: `build/bin/vf4net --game ZIP` plays two boards against each other over a simulated network (`--ping`,
`--jitter`, `--loss`, `--delay`); `--stress` forces a rollback on one board every few fields and compares the two
whole states after every field (`--warm N`: one board plays N fields alone first). In the player, `VF4PLAY_HOST=port`
or `VF4PLAY_JOIN=address:port` host or join at the 60th frame shown (`VF4PLAY_NAME` the player's name);
`VF4PLAY_ROOM2_CREATE=1` / `VF4PLAY_ROOM2_ENTER=CODE` create or enter a Rooms 2 room, `VF4PLAY_RANDOM=1` Quick match;
`VF4PLAY_ROOM2_FIGHT=win|lose`, `_READY=now|esc|away`, `_LEAVE_AT=N`, `_AWAY_AFTER=s`, `_REMATCH_AFTER=s`,
`_WINNER_IDLE=1`, `_SPAM_START=1` play a room's matches by themselves; `VF4_TEST_VS_ROUNDS=n` shortens matches,
`VF4_TEST_DESYNC_AT=F` and `VF4_TEST_NET_DROP=S,D[,N]` break one, `VF4_TEST_SEL_LOG=1` logs the select,
`VF4_ROOM2_PICK=row,col,word;...` steers this player's own picks. Against a local lobby (`node test/serve.mjs
src/index.js PORT SWITCH_ROOMS2=on` in a copy of tools/lobby with VF4's sets, `online_lobby = http://127.0.0.1:PORT`
in settings.ini), three players on one Mac (Final Tuned, matches of one round) played a room: the winner stayed on
for three matches in a row against the other two in turn, kept their fighter at each new challenger's select, and
the one in line watched each match, its hashes matching the players' every time.
Results: all five versions stay the same over 2,000 fields of `--stress` and 2,400 fields at 150 ms ping, 20 ms
jitter and 3% loss; two players on one Mac over UDP played 1,680 fields to a fight with 64 rollbacks and no desync.

Settings are kept in `settings.ini` in the data folder, and each version's EEPROM and battery RAM in a folder of its
own there, saved when the program quits. The data folder is chosen by `src/host/data_folder.{h,cpp}`, the same file
as VF1-VF3 Recomp's, taken as it is (from their `backup/vf3-portable`, 8e0b895; VF3 Recomp's
`docs/PORTABLE.md` has each rule's why), with `tools/datafoldertest` (479 checks) in `make test`. Portable by default
on a Mac and Windows: the program's own folder (on a Mac, the folder the .app is in). The user data folder
(`~/Library/Application Support/VF4 Recomp`, `%APPDATA%\VF4 Recomp`) instead when the program's can't be used: macOS's
hidden copy of a downloaded app, a system folder (Program Files, a temporary folder, /Applications itself...), a folder
a test file can't be made in, or, the first time, no room or a copy that failed (tried again at the next start); said
in the log every start and once on screen (DATA_* strings, as VF1-VF3's). Linux as VF1-VF3's: a roms folder beside the
program (the Linux download has one) keeps everything there, else `~/.local/share/VF4 Recomp`. `userdata.txt` or
`portable.txt` beside the program or in the folder above choose. A portable folder's first start brings the user data
folder's settings.ini, looks.ini, unlocks.ini, gamecontrollerdb.txt and each version's eeprom.bin and sram.bin (all or
none, each to a temporary name, checked, renamed in, settings.ini last); never swatches.txt or customize.bin (caches), the logs or
roms/, whose sets are read where they are. `VF4_DATA` names the data folder (tests) and `VF4_SYSTEM_DATA` stands in for
the user data folder. Checked in the game on a Mac: a new folder, one brought over (volume, looks and an EEPROM; the
cache and roms left), userdata.txt and a read-only folder. On the command line `--scale N`, `--cpu-render` and
`--4:3` override the saved settings for one run.

## What to expect

- It boots like the cabinet: about 20 seconds of BIOS and logos before the attract.
- Intro and win poses are the game's own choice from the buttons held, as in the arcade. Checked headless on
  Evolution's cart (vf4shot, scripted): against the computer, G held through Goh's entrance gives another entrance;
  in a versus, G or P+K held after the last KO gives another win pose (K gave the one nothing held did). A versus
  between two players has no entrances.
- The core is the one that matches the reference field for field; sound is the full AICA (channels, DSP).
- `fsca` (the SH-4's sine instruction) uses computed sines unless `VF4_FSCA` points to a local copy of the
  hardware table (see `docs/step2-core.md`); the game looks the same either way.
- Drawing is a CPU renderer written in one night: expect wrong or missing effects in places.
- Speed on an M1, measured headless over a scripted coin-in, select and fight: the core takes 15 ms a field during
  boot and 10-11 ms in a fight; drawing takes 4-12 ms on its own thread (3 threads), a field behind. Real time is
  16.7 ms a field, so it keeps up with about a third to spare in a fight. Where a machine can't keep up, the game
  slows down and the sound crackles. Over 13,800 fields of scripted two-player versus it averaged 67-77 fields a
  second with the sound pacing off, and ran without a fault; 9,000 fields of test-menu use likewise.
- Metal draws the same picture as the CPU rasterizer: over six test frames from six stages, a mean difference of
  0.01-0.05 out of 255 in five and 1.2 in one (a few texels on a floor seen nearly edge-on). At 3416 x 1920 a
  frame takes the GPU 2-3 ms, against 106-144 ms on 8 CPU threads.
- The SDL GPU renderer (`src/naomi2/sdlgpu_raster.cpp`, 19 Nov) is Metal's, passes and per-pixel work alike, written
  once in GLSL (`src/naomi2/shaders`, compiled by `tools/shaders/build.sh` to SPIR-V for Vulkan and, through
  SPIRV-Cross, MSL), with fixed-function blending where Metal reads the pixel under it (every PowerVR blend instruction
  is a standard blend factor), and the depth from the position's w (1/w). Checked: on a Mac through SDL's Metal
  backend (`vf4shot --sdlgpu`), the same pictures as the Metal renderer and the reference checks as close; on Vulkan,
  Mesa's software driver (lavapipe, in Docker), two fight frames 0.08 and 0.29 from the CPU (single pixels on
  triangle edges, its fixed-point rasterizer's rounding). The packages (19 Nov) ran 900 fields each on it to a clean
  quit: Linux x86-64 on lavapipe, Windows under Wine (Wine's Vulkan on lavapipe, a virtual X display; without a
  display SDL finds no Vulkan there and the CPU draws, as it should); Linux ARM64 with no Vulkan driver on the CPU.
  Not yet on a real Windows PC's or Steam Deck's GPU. As Metal: up
  to three pictures in flight, each read back into its own buffer, handed over by a thread of its own as it's
  drawn (Renderer::async); at 4x 16:9 the drawing thread's time a frame went from 9.7 ms to 4.8 ms (Metal's 4.7),
  the pictures byte for byte the same. The menu's 3D renderer item says when the GPU didn't
  start and the CPU draws instead.
- Drawing: a fight frame differs from the reference by a mean of about 0.5-1.1 (out of 255), on the CPU and on Metal
  alike (checked 19 Nov over the coin-in fight, the versus and the attract, our shots a field after the reference's,
  which is where its frames fall). Point-sampled textures are read at full size, as the reference's renderer does
  (the fine weave on Akira's gi is one); a vertex the near plane makes is lit from its own position and normal, as
  the reference lights its clipped vertices (a floor running under the camera had been duller); "cull if small"
  drops triangles under FPU_CULL_VAL. Translucent modifier volumes aren't drawn, and needn't be: the game sends only
  placeholders (a few degenerate triangles in a corner) in that list, with not one real triangle in about 7,200
  frames of the Evolution cart's versus and attract, Final Tuned's attract and the VF4 cart's (checked 19 Nov).
  Renders to a texture (the harbour stage's water
  reflection) are drawn and used, as the reference does by default.
- Wider shapes (16:10, 16:9, 21:9; `src/naomi2/shapes.h`): as below for 16:9, with the shape's own ratio and
  width (21:9: 1138 x 480 at 1x). Online, a match plays the wider of the two players' shapes, and each sees their own.
- Widescreen: the game's own aspect ratio (a 4:3 constant its projection and its view culling share, at main RAM
  0x029894, with the stage camera's, the light-ray effect's and, on Evolution and Final Tuned, the effects' (the
  forest pond's water, the falling petals)) is set to 16:9, as the reference emulator's widescreen patch
  does for VF4 Final Tuned, so the game draws and culls its 3D for the wider screen and nothing pops in or out at
  the sides (`src/naomi2/vf4_patch.cpp`). The renderer widens the 3D back by 4/3; 2D stays in the middle, except
  full-width fades and bars, which are stretched; a frame the game clips narrower stays 4:3. On a 2D screen that
  covers (nearly) all of 4:3, the character selects, the back layers that span the width (the sky and its grid,
  Final Tuned's fire) are widened to 16:9 while the portraits, names and faces keep their shape in the middle, and
  the panels that meet the 4:3 edge (VF4's white frame, Evolution's info panel) are carried on to the 16:9 edge,
  their edge pixels repeated; one
  covered whole with no such layer (the title, the VF4 cart's character profiles) stays 4:3. Its sides carry its own edge
  pixels out (else the board's background plane, drawn just in front of what the picture hides), so they don't flash:
  Final Tuned's silhouette intro leaves its backdrop picture out every 6th frame, and its sides went pink and black
  by turns (`VF4_WS_BLACK_SIDES=1`: black sides, as before).
- Lockstep on the Evo disc (checked 2026-11-18): the reference's Japan BIOS (`lockref.sh` with `reicast_region=Japan`;
  the Europe one refuses the disc) against `vf4run` with `VF4_JAPAN_BIOS=1`, both started from the same battery RAM
  with the game's Network, Advertise and card switches off (the reference's `save/reicast/vf4evo.zip.nvmem`, ours
  `vf4run --sram FILE`; with the network on, the reference's NetDIMM answers the game's network commands and ours
  doesn't, from field 776). The boot, a coin, Vanessa picked and her first round: 5,200 fields identical. The Evo
  disc's switches sit where Final Tuned's do, and the card patch now knows it (it had no Evo disc entry).
- Region: Arcade > Country (as VF3's; settings.ini `region = japan|usa|export`, Export by default) picks the BIOS from
  naomi2.zip and marks the game's header for it; the game starts again when the menu closes. Japan's own 10 s "only in
  Japan" warning is kept in the unseen boot the PC way (as VF3's notices; the SEGA logo by field 1350 on Final Tuned,
  1400 on the first VF4's cart: the unseen boot runs to 1500 there), seen in Arcade mode; USA and Export have none.
  Japan shows the game's Japanese text (Final Tuned's select and route screens). Evolution's cart isn't a Japan
  release: its header's regions (0x428) are USA, Export, Korea and Australia (0x1E), so a Japan board refuses it; with
  Japan's bit added it plays to Start and stops there, black, its card panel up, card or none, the card and network
  patches off too (16 Nov, 18 Dec). Japan isn't offered on it, Export is played (the setting kept for the other
  versions). The first VF4's cart (0xFE) hasn't Japan's bit either but plays in Japan right through: offered. Final
  Tuned and the first VF4's disc are marked for every region, the Evolution disc for Japan only. An online match is Export's on both sides whatever
  each one's own (export_region at the match's begin, own_region at its end). Every version still runs on the export
  BIOS by default; the Evolution disc is marked for Japan only, so its header's region byte is set in memory to let it
  run there. `VF4_JAPAN_BIOS=1` brings the Japan BIOS back for it.
- Menus: in the same places as VF1-VF3 Recomp's: Display is three pages (Picture: shape, window size, fullscreen, HUD,
  Show FPS; Quality: render scale, 3D renderer, smooth motion, V-Sync, frame limit; Screen filter and colors), each
  row of Display showing what it's set to; Controls comes before Cheats on the main page, and Log file is Game's last.
- Game > Customize (every version: the first VF4 and Evolution, cart and disc, and Final Tuned; the carts have no item models,
  so only their colors, and Evolution's hair and eyes, show; the first VF4 has no hair or eye colors and no colors of your
  own): each fighter's 4 items, 4 costume colors, hair and eyes, as VF.NET's cards
  gave a player (the game holds no names for its items: they're numbered, "3 of 15", from the fighter's own list),
  and Random. The game keeps them in each player's record (0x0C31B0DC, 0xAC bytes a player: the fighter at +3, items
  at +0x26 and +0x2A, color words at +0x22 and +0x24, hair and eyes in +0x44) and dresses a fighter from there only in
  Japan and for a card's player; vf4_custom_patch makes those three region tests answer Japan and the two card tests
  pass (5 bytes of code, 2 constants), and writes each human player's fighter's look into their record each field.
  Nothing set: the code as it was; all 0: dressed as made, the pictures the same byte for byte. The disc has no region
  tests on the way and loads the item models: only its two card tests are made to pass (0xB1D1E, 0xAFB6A), records at
  0x0C31B55C, a human player's bit 2 of the byte at 0x0C30EA9C + player. Final Tuned (disc) has the disc's shape: card
  tests 0xCEA40 and 0xCC766, records at 0x0C37E8B4, 0x68 bytes a player (fighter +3, items +0x30 and +0x34, colors
  5 bits each in the words at +0x24 and +0x28, hair and eyes +0x4E), a human's bit 2 of 0x0C370C84 + player, its
  item table at 0x0C2DD3D8 (16 bytes a fighter, the first word the list's count). It keeps every Evolution item at
  the same number and adds about 35 a fighter in the gaps (so the names carry over; a long list shows in three
  columns), and has 19 colors where Evolution has 15 (20 and up drawn as made). Share codes stay 12 letters for any
  Evolution look and take 14 for a look with an item past 127 or a color past 15. Its preview: fight phase at
  0x0C243148, Ready's count at 0x0C292550, the camera at 0x0C370CE0, the select's slots 0x0C2997C0 and cursors
  0x0C3778DC; it asks Normal or Challenge after the pick on a screen numbered as Ready (9), answered with P.
  Final Tuned's VF1 model (a look's "VF1 model" tab; arcade: a VF.NET card of Shodan and up holding P+K at the pick):
  the select keeps each player's fighter at 0x0C2926E0 + 4 x player and costume at 0x0C2926E8 + 4 x player (0 A, 1 B,
  2 and 3 the VF1 model in A's and B's colours; the model sets obj_chr_*8 and *9); the patch moves a human player's 0
  or 1 on by 2 for a fighter whose look has it. Items and colours are left off it (an item has models for A and B
  only, and with colours its loading never ends). The arcade's CPU opponents then come as VF1 models too (the game's
  own doing). Final Tuned's change moves (a look's Moves: each fighter's move A and B as option 1, the game's own, or
  2, as a VF.NET card set them): the server sends them as "tec_1p=x,y" (flyinghead/vfnet), parsed (0x0C07F040) into
  the look record's word at +0x1A, bits 5 (A) and 6 (B); as a fight starts its setup (0x0C063A60) copies them into
  the player's fight work (0x0C37BA30 + 0x86C x player) word at +0x1C0, bits 7 and 8, which the HUD's "A1/A2 B1/B2"
  and the move scripts read (0x0C069960: bit n + 7), but only for a card: the patch takes that test out (0x063AAA,
  bt to nop) and writes a human player's choices into the record each field. The copy comes as the fight begins, so
  a move pressed before it is option 1. Checked: Sarah's K+G with option 2 is another move from the same inputs.
  The names are the VF4 Final Tuned command lists' "Change Move" notes (virtuafighter.com); a few aren't known. The
  longer share code (16 letters) carries them. Online (NET_VERSION vf4-online-8): each side's player 1 profile name and worn looks go in the
  handshake's extra (Identity::extra, the guest's hello and the host's welcome, before either game begins; up to 320
  letters: "name|code,code,..." of share codes, a fighter dressed as made left out), and every field the host's looks
  dress player 1 and the guest's player 2 on both sides; each side's own go through the same code first, so both
  dress alike. `vf4net --stress --looks` checks two sides dressed differently (and `--looks` over the wire, the
  extras read as sent). `VF4_LOOK` in vf4shot.
  Its screen (src/host/customise.cpp) shows the fighter live beside the choices: a second board of the same version
  (src/host/vf4_preview.cpp) taken from a save on the select to the first round's "Ready" (fight phase 9: both
  fighters still in their stance), shown over and over with the 2D off, through a camera of its own round player 1
  (vf4_camera_set: the fight camera at 0x0C30EAF8 on the cart, 0x0C30EAFC on the disc, eye twice, the point looked
  at, that point a unit lower, the view's height at +0x4C and +0x54; player 1 starts a round at x -1). The camera
  goes all the way round: the opponent is left out of the picture (Renderer::hide_near: the 3D lists smaller than a
  unit whose middle is within one of where they stand, 2 along x from player 1, in the view space its own camera
  gives). A change shows in about 0.6 s: the look is read
  during the loading (fight phase 0-2), so a save made as it begins serves every look of that fighter and costume;
  the stage's fly-in is left out (phase 5 moved on to 6) and the entrances skipped with Start (as in the arcade).
  A new fighter or costume replays the pick too, about 0.8 s. Meanwhile the last picture is dimmed under a spinner.
  Colours alone are faster (about 0.5 s to the new picture, 1.3 before): they're read at the loading's 15th field,
  and by its 160th (or the loading's end, if later) all they make is made (the costume's recoloured textures in video
  RAM, about 30 KB, and materials in Elan RAM). Most fighters' are made by the 80th field, which the first version
  used, but Lau's are not: his costume A recolours by about the 100th, his costume B at the loading's end, past the
  130th, so his colour changes after the first didn't show. So from the loading's save to there with the new colours, the bytes that differ from a save made there
  with the shown ones are copied into the Ready save (Board::poke_vram / poke_eram mark their pages), not the rest of
  the loading and the round's call. Checked pixel for pixel against a full replay (Final Tuned, both Evolutions, six
  fighters, chained changes). A colour to or from "as made" loads a texture of its own for some fighters (1.5 MB
  differ): then, and remembered for that part, the full replay. The swatches are made faster with it (Jacky 17 s, was
  44). The fields before a request's first picture run unpaced, and the spinner stays till that picture exists.
  Smooth motion as the game's (Display > Quality): on a screen of 66 Hz or more (off again under 63) each field's in-betweens are drawn
  first (Renderer::blend), then the frame, and the screen takes one a refresh, in order, each when it's due (from 3/4
  of a field after the field was due, 1/k of a field apart, whenever in the field the game drew). On the GPU a picture
  isn't waited for (Renderer::async: the GPU's thread fills its buffer and marks it ready), so a field takes about
  9-10 ms, not 14-15. Measured hidden at 120 Hz (Evolution disc and cart, Final Tuned), turning the camera: 119.5-119.7
  new pictures a second (two a field at the machine's 59.76), none shown twice. `VF4PLAY_PREVIEW_DUMP=file` writes
  each new picture small, with its time; the test log says the screen's rates every 2 s.
  The opponent's shadow can show on a stage with a low sun (the Noh Stage): it's drawn from their place (+0x84 in
  their fight work), which player 1's head follows too, so moving them away tilts the head (left as it is).
  The picture fills the window, the screen's panel over its left (dark and partly clear, its right edge soft, as
  Skyrim's character screen): it's drawn before the screen's RML (menu_page::picture), the body clear, and the preview
  board renders the window's shape (its own widescreen patch, Preview::shape). The fighter's framed in the open space
  to the right (the element "picture"): the camera's moved sideways with them (Preview::across: eye and point looked at
  together, along the view's right, by the half-width seen at their distance), and the zoom enlarges round them.
  Each category has its own view, the camera easing there in about a quarter of a second as the cursor moves between
  them (customise.cpp, framing()): Head and Face close on the face, Hair & eyes closer (and the eyes closer still with the cursor on
  the eye row), Upper body from the head to
  the belt, Lower body the legs and shoes, Colors and Moves the whole fighter. Turning or zooming takes over till the
  next category; Home or R3 eases back to its view. Nearer than 3.6 (customise::PICTURE_AT) the picture's enlarged and
  the 3D camera stays at 3.6 (it used to come in to 1.6 first): most versions aim it at the hips themselves, so at 1.6
  the head and the shoes were out of the picture and no zoom could show them. The head views put every fighter's eyes
  at the same height on the screen (customise.cpp, EYES_AT_2_8: where each fighter's eyes are in the picture, found by
  trying glasses on each on Final Tuned and taking the rows they changed, Jacky's at 0.14 of its height to Lion's at
  0.27); 3.6 leaves room over the tallest for the hats. Each fighter fills the views alike: enlarged by 1.5 over
  their eyes' height (the head views by its square root), the full and lower views put the floor at one place. The
  camera's height is the point of the picture at the box's middle (0 its top, 1 its foot), the host telling the
  screen how much of the picture the box shows (Host::shown), so a view puts a point exactly where it's asked. The earlier versions' camera, aimed a unit up by the game, has
  its view widened and cropped by the distance (tan 22.5 + 0.24 / r), so it frames the same as Final Tuned's at any
  distance, not only 2.8.
  The preview's board loads the version on its own thread (Preview::open returns at once): opening the Game page held
  the menu up 3.4 s on the Evolution disc (its image read), 0.3 s on the cart, before; 0.1 ms now. The screen's open:
  no boxes, rows of text on thin lines, what's selected a soft glow with a bar at its edge, round swatches, the
  profile, costume and looks as words underlined or dots; how the picture's doing shows only over it (the spinner, or
  the words while there's none).
  The stance never loops back: the round's Ready count (vf4_ready_count_at: 0x0C24CAD0 on the disc, 0x0C241B78 on the
  cart, down a field at a time, the fight starting below 0) is held, so the fighters stay in their stance as the game
  animates it. Up close the picture was shaking: the round's start turns the camera's eye round the point looked at
  each field (its own sweep, 3.45 away, the call at 0x0C02A0E4 on the disc), against the eye written before the field;
  on the preview's board that call is a nop (vf4_camera_hold, found by its code), and the eye stays put. The items are a
  list by name in two columns. The colors, hair and eyes show as swatches (src/host/swatches.h): the game has no table
  of them (the colors aren't the textures' palettes: palette RAM is the same whatever's chosen), so a small board of its
  own shows each fighter and costume bare, with each color changed alone (the pixels that change: that color's part),
  then with all four at each value, and the part's pixels are averaged (about 40 s each in the background, the first
  time; kept in the version's folder as swatches.txt, never in git). A color that changes nothing on a fighter says so.
  Hair and eyes are measured drawn 5 times as fine and from in front, else from either side (the first view that sees
  them change): from the side at 640 x 480 the eyes were a few pixels, too few to tell, and every eye color of Sarah,
  Jeffry, Lau and others said "No effect here" though they change. Now every fighter's eyes measure on Final Tuned and
  Evolution; Kage's hair (his hood) and Lei-Fei's (none) are the only "No effect here". A swatches.txt from before
  ("swatches 4" not its first line) is made again.
  Each color's row ends with Custom ("#"): a color of the player's own, typed as 6 hex digits (a page of its own, the
  color shown as it's typed; a pad picks the digits), kept in looks.ini ("rgb = fighter slot RRGGBB - - -"), not in
  share codes or online. It takes color value 1's place in the game's color table (Final Tuned 0x1DF904: per fighter
  and costume a record of 5 sections' rows, a value's 4 parts' blocks of 16-byte entries: a 16-bit id; the texture's
  shift, brightness and saturation in percent at +2 and +3 and the hue in degrees at +4; lit and shaded colors at +8
  and +12, bytes flag, R, G, B; Evolution 0x1C3564 disc, 0x1B86C8 cart: 24-byte entries, a 32-bit id, the same shift
  as words at +4 and +8 and 16 bits at +12, the colors at +16 and +20). The loading recolors the costume's textures
  by the shift (0x0EAA00: each texel's luma plus the brightness, its chroma (R - Y, B - Y) stretched by the saturation
  and turned by the hue). A material with a color of its own takes the custom one (shaded half of it), its texture
  shifted to a light grey; one that's only its texture (lit white: most of Sarah's, Pai's, Lau's) has its texture left
  as made (no shift) and recolored by the renderer as it's decoded, the way own hair is below: the texture's own
  average to the color asked for, its light and shade kept, its own tints turned with it, never stretched; the
  shaded color half the custom one (value 1's own tints the sheen: Sarah's boots' is green). A part's textures are
  found as the swatches are made: the ones the game's own value 8 (else 3) of that part alone swaps for a shifted copy
  ("mask 2"-"mask 5" lines, whole textures). Before they're known the texture is shifted instead, as near as the
  shift allows (saturation at most 2.27 times: Sarah's navy boots asked for red came out a mottled maroon; on
  Evolution, before the shift there was known, a white suit came out teal and a red one nearly black). Sarah, Jeffry,
  Pai, Wolf, Aoi and Brad read the table's costumes the other way round (B's for A).
  The hair and eye rows end with Custom too (looks.ini's "hairrgb" and "eyergb"). Those can't use the
  shift: the game's hair and eye values swap the texture (the table's other list, at +4: rows of 8 slots, eyes slot 3
  of row value - 1 (0x0C0CD0C0), hair slots 0 and 1 and, under a head item, 4 (0x0C0CCDA0, 0x0C0CCFC0); an entry's
  byte +6 the texture's number, copied into the same place in video RAM), and the shift turns a texture whole: Sarah's
  scalp hair shares her face's texture, Lion's irises the whites around them. So the game's told value 1, and the
  renderer recolors that value's textures a pixel at a time as it decodes them (src/naomi2/recolour.h, pvr_tex.cpp):
  the pixels the game's own values change, found as the swatches are made (each value's textures kept as drawn,
  Renderer::tap; a value-1 texture paired with the like one each other value draws instead, by shading or by mostly
  the same pixels, or as the only one of its size; its pixels that change in every value, not alone and not in a
  small patch: Sarah's lip highlight is left out). A value-1 texture no other value draws, with nothing alike enough
  to pair in any value but one of its kind in each, is all hair and masked whole (Pai's bun, three such: each value
  painted its own way, black hair too flat to correlate). They're kept in swatches.txt ("swatches 4": "mask" lines,
  the texture's content hash and the runs of its pixels), read as the game starts, so a match has them; a texture's
  matched by what it holds, wherever it's loaded. The recolor moves the pixels' luma and turns their chroma from
  their average to the color asked for (a greyish iris, Goh's, has the chroma added). The swatches are made bare,
  but a head or face item changes the hair's textures (a hairstyle item is its own hair texture; with any, Sarah's
  scalp is another texture): a look with its own hair or eye color shown in Customize has its head and face items'
  masks measured too, the values drawn wearing that item alone (about 10 s an item, newest first, after the
  swatches), kept in swatches.txt ("under F C PLACE ITEM", its mask lines after it) and used with bare's. Before
  that, or for a look never shown since, the hair under the item is value 1's (Sarah's dark pink-red). A mirror
  match with two own colors on the same value shares one.
  The swatches' board starts when the Colors or Hair & eyes page is opened on a fighter that has none yet (or a look
  with colors of the player's own is shown, which needs them), makes that fighter's alone, its swatches and then its
  look's item masks, and is let go after 4 s with nothing to make (rc7: it made every fighter's, ahead and in the
  background, before). The colors go to the chips as soon as they're made, the hair and eyes after them (Set::partial,
  never saved). Final Tuned: the colors 11 to 20 s on the Mac and 17 to 31 for the Windows build under Wine, the hair
  and eyes 5 to 8 more; the chips show their numbers meanwhile and can be used.
  The Evo disc's Vanessa in costume A came out in costume B's vest and jeans with no hair or face, in fights too: the
  disc is Japan-only, run on the Export BIOS, and away from Japan the game dresses her costume A otherwise, with a head
  this disc hasn't got. vf4_region_patch points that one call's region getter at "return Japan" (see vf4_patch.h);
  she's as made, black top and white hair. Found by lockstep against the reference on the Japan BIOS (below).
  Making the CPU player 1's double instead (an earlier try) broke player 1's close-up models: the opponent is left as
  the game picks.
  The stage behind them is chosen on the screen (Stage, over the picture's top right; Tab / Shift+Tab or a pad's View
  from anywhere; customize_behind in settings.ini, -1 none, as it starts: the fighter alone on a plain backdrop, the
  stage neither built nor drawn, rc7): any of the 15 real stages, the same
  numbers on Evolution and Final Tuned (the game's stage list, 0x0C306C88 on Final Tuned, 0x0C2B0540 the Evo cart,
  0x0C2B8314 the disc, has debug, test and PS2 entries too: left out). The fight's loading reads the stage's number
  from one word (vf4_stage_at: 0x0C2926DC Final Tuned, 0x0C241D2C the Evo cart, 0x0C24CC80 the disc), set by the pick
  from the CPU's route; the preview writes it each field from the pick on. It's read after the loading's save, so a
  stage change takes the same fast path as a look (about 1.2 s). Some stages start the fighters elsewhere (on a floor
  at 12.6, the other way round, along z), so the camera aims from player 1's own place toward player 2
  (vf4_fighter_pos: their fight work, from 0x0C29F9F0 on Final Tuned, 0x0C25CE18 / 0x0C267AB4 on Evolution). The
  arcade shows no stage names: they're named for what they show. The VIP Room draws the fighters as glowing
  holograms, by the game's own design (both renderers alike).
  The first VF4 (cart and disc) dresses a card's player from VF.NET's own card record (0x0C4CCA2C on the cart, 0x138
  bytes a player: colors at +0x26 and +0x28, items at +0x2A and +0x2E; no region test): its two card tests pass, and
  its test that the card owns the item. Its items are a set of their own (on the disc, parts of each fighter's option
  model; the cart has only a few), numbered from 193 in looks.ini and share codes, so a look made for Evolution or Final
  Tuned never wears them, or the other way round; their names are Evolution's for the same items, matched by picture, and the PS2 VF4 item guides' (Wayne's, Wareham's) for the rest. It boots slower, so the preview's way to the
  select is 150 fields later; its fight phase is a byte (0x0C16365F, with the mode before it: a fight's only in mode 3)
  without Evolution's GAME_APPOSE_INIT, so vf4_fight_phase gives Evolution's numbers; and its stage fly-in is ended by
  setting the phase's own count (the Ready count's word) to 1, not by a jump to the entrances, which leaves the screen
  white. Its stages are numbered as Evolution's.
  The items have names (src/host/item_names.inc, shown in the bar under the grid: "Head · 03 Hyper Wild Hair"): the
  game has none, so they're the 2003 VF4 Evolution item guide's (virtuafighter.com), whose picture numbers are the
  game's item numbers, checked by eye against a thumbnail of each item (tools/vf4preview's VF4PREVIEW_THUMBS: the item
  cropped to where it differs from the bare fighter, front or back) and the rest named by hand. Fighter 14 is Goh and
  15 Brad.
  Saved looks (src/host/looks.h, kept in looks.ini in the data folder): 4 profiles ("PLAYER 1" to 4, renamed on the
  screen), each with 6 named looks per fighter and one of them worn; Game > Player 1's / Player 2's looks pick each
  player's profile, and in a local fight each human player is dressed from their own (player 2's record from player
  2's profile: a mirror match shows two looks; checked headless, Brad against Brad, with a scripted versus). The old
  settings.ini look_N lines are taken into profile 1's first look of each fighter the first time. On the screen: the
  profile (Left / Right, Enter renames), the fighter's 6 looks (Enter wears one) and Options (rename, copy to the next
  empty look, copy or paste a share code, clear). A share code is a look as text to type or paste, "SR-4K7Q-9M2P-X3D0":
  the fighter's two letters, then 12 of Crockford's base 32 (60 bits: a 2-bit version, items 4 x 7, colors 4 x 4, hair
  2, eyes 2, and a 10-bit check of those and the fighter); typed in any case, I and L read as 1, O as 0. Cmd+C and
  Cmd+V on the screen copy and paste it too (a hidden test run keeps a clipboard of its own). Online, each player's
  worn looks go to the other side in the handshake (NET_VERSION vf4-online-8, as above).
- Items earned by playing (Cheats > All items open: Off, the default, or On, everything open while progress still
  counts), as the arcade's VF.NET cards had players earn them
  (src/host/unlocks.cpp; the rules are this program's own, the arcade's having been kept on Sega's servers). Each
  profile's fighters start with no items and a rank of 10th kyu; a match won brings an item, at random from the
  fighter's items not yet earned, and rank points (1 against the computer, 2 against a person), each new rank one more
  item. A kyu rank takes 2 points, the dan ranks 4, 6, ... 20 (1st dan at 20 points, 10th dan at 128), then
  Evolution's and Final Tuned's 11 titles above 10th dan 22 ... 42 (Warrior, 強者, at 150; Champion, 覇王, at 480:
  docs/CUSTOMIZE-SPEC.md; the same 11 on every version, so a fighter's rank reads alike everywhere: the first VF4's
  own ladder, 小覇王 and 覇王 and then branches by win rate and streak, 名人/達人/鉄人 or 帝王/拳王/魔王, then 鬼神 to
  大帝 or 風神 to 皇帝, isn't used; checked 19 Nov against VFDC's two ranking FAQs and namu.wiki, which lists
  Evolution and Final Tuned together); from 1st dan on only matches against people count (since rc6), and one lost takes a point back, never a rank. Final Tuned's VF1 model comes at 1st dan (as a card of Shodan and up
  had it), its change moves' option 2 at 1st kyu; colors, hair and eyes stay free. Kept in unlocks.ini in the data
  folder, by profile and fighter (rank points, wins, losses, a bit an item), so it carries between both Evolutions and
  Final Tuned (the cart earns the items too, for the discs). What isn't earned is taken off as a look's worn (a look
  keeps it, so turning the mode off gives it back); Customize shows the fighter's rank beside their name, each
  category's items earned ("1/24"), the rest as a dim "???" that can't be tried on or chosen, the record in the bar,
  and Random draws only from what's earned. After a match each thing it brought comes up as an unlock card, as a
  platform's achievements (game_menu::show_unlock, assets/ui/overlay.rml's #cards): the new rank, Final Tuned's VF1
  model or change moves when a rank opens them, and each item, queued half a second apart at the bottom right, five on
  screen at most, each sliding in, staying 5 s and sliding out. Every unlock, its way, and each version's item counts:
  docs/UNLOCKS.md (checked by tools/test/unlock-audit.sh).
  A match's end is read from the game each field (vf4_fight_read): the fight's phase word (9 a round's Ready, 12-14
  its end, 15 the match's), each player at the keys (vf4_custom_patch's test; at 15 the loser's has gone, so they're
  noted at the first round's Ready), their fighter (their record's +3) and the rounds each has won this match: two
  bytes, then the last round's winner (0xFF none yet) and the match's, at 0x0C241BFC on Evolution's cart, 0x0C24CB50
  on its disc and 0x0C2925D0 on Final Tuned, found by `VF4RUN_WATCH=dir` (vf4run: the phase as it changes and main
  RAM at each change) through scripted versus and one-player matches. Checked with the player on all three: versus
  and against the computer, each match's winner and loser as the fight went. Offline only: an online match runs its
  own field hook, which this doesn't watch (its resimulated fields would count a match twice).
- Game > Cabinet: 2 players (the default) or 1, the BIOS's record of the cabinet's players (the EEPROM's byte 8, bits
  4-5), set each start (naomi_eeprom_free_play's players) and changing it restarts the game. The BIOS makes a new
  game's record from the ROM header's byte at 0x429, which is 0 in all five versions (Evolution cart and disc, Final
  Tuned, VF4 cart and disc): a one-player cabinet, where the game ignores player 2's Start and no local versus can
  start. Online matches always start as two players'.
- Pacing: the game runs by the clock at its own 59.76 fields a second; the core runs on its own thread with no
  lead on the display (as VF1-VF3 Recomp: a field runs when it's due, its pad read just before), drawing on another,
  every picture drawn is shown once and in order, and the sound is kept level by playing it up to 0.5% faster or
  slower. Lag: each field of lead is about 15 ms between a button and the screen; measured from the pad read to the
  present (hidden window, 120 Hz), two fields' lead was 49-59 ms, one 36-50 ms, none 27-36 ms (under 1% of
  pictures shown twice, once the drawing stopped waiting for the GPU). A backlog of pictures past the lead (a slow
  start, a stall) is let go a picture at a time, and a picture due but not drawn yet is waited for up to half a
  refresh. The log line every 600 fields counts frames shown, repeated (the core or drawing too slow, or the game
  not drawing) and dropped, and the pictures a field.
- Smooth motion (Display > Quality, off since 16 Dec: it shows everything up to a frame late, and testers at 120 felt it;
  kept in settings.ini as `smooth_motion_on`, the old `smooth_motion` not read): on a screen of 66 Hz or more (or a frame limit as high; off again under 63, and
  after a PC too slow for it tried again 10 s later, then 20, 40 ... 5 minutes), each frame is shown
  with in-between pictures, as VF1-VF3 Recomp do: 2 a field at 120-170 Hz, 3 at 180, 4 at 240 (none in an online match, as
  theirs: a rollback may yet change the frames, and the drawing time goes to the match).
- An online match, played or watched (10 Dec, after testers' 30-40 a second on a slower PC): the presents never wait
  for the screen (a step a little late took a whole refresh more, the match's steps running on the main thread between
  presents), paced by the clock to the refresh instead, and at most the game's own pictures a second (each picture
  was shown 2-3 times on a 120-144 Hz screen). The game never waits for the drawing: a render to a texture not yet
  begun (the harbour's reflection, each field) goes when a newer one to the same place is waiting, on the drawing's
  own copy of video RAM, so a slower PC shows the reflection a field late instead of slowing the match for both
  players. On a 2x CPU drawing of the harbour that fell behind, 15-24 fields a second became 49-51
  (`VF4PLAY_TEST_NET_DRAW=1` the same offline). Moving the match's steps to their own thread was measured and left:
  the main thread's other work is under 3% of a field there, and a picture would come a pass later. The renderer keeps
  each Elan polygon list's view-space vertices from the last frame drawn (`rend::Motion`); a list is known by its
  vertex count, format, polygon words and which of the lists alike it is (the game sends the same lists in the same
  order every frame, the fighters' too), and an in-between places each vertex its share of the way from there to
  here, so the models, the fighters and the camera move between frames; the 2D is the frame's. A list that's
  moved more than three times its size isn't blended, and a frame where a quarter of the lists have jumped is a
  cut: its in-betweens are the new frame. The frame's own scene is built on another thread while its in-between
  is drawn, and frames drawn whole are as without smooth motion, pixel for pixel. `VF4_MID=0.5` in vf4shot writes
  each shot's in-between beside it.
- The governor (as VF1-VF3 Recomp's): when a field's drawing takes over 90% of a field's time in most of the last
  frames, it cuts a step: the in-betweens first (Smooth motion shows "60 a second for now"), then the drawing
  resolution one step at a time to 1x (Resolution shows "3x (2x for now)"); a cut is lifted only when the drawing
  would fit with it lifted (the in-betweens: the frame's time times the pictures; a step of resolution: by the
  pixels) in 80% of a field, after ten calm seconds, and after 20, 40, then 60 s for a cut made again within a
  minute of one lifted, so it doesn't come and go. A render to a texture (the stages' reflections) is drawn on the
  GPU when the GPU draws the screen.
- On the GPU nothing is waited for: a picture is copied out and handed to the display by the GPU's own thread
  when it's drawn, in order (Renderer::async, three of the buffers a picture uses), and a render to a texture (the
  stages' reflections) only when the next picture needs it, its scene built meanwhile (Renderer::defer). The
  drawing thread only builds: on the water stages a field's drawing went from 8-16 ms to 3-7 ms, and the hidden
  attract mode shows two pictures a field throughout (the governor never cut). The pictures are the same byte for
  byte (`VF4SHOT_DEFER=1` in vf4shot draws deferred, `=2` as the player does).
