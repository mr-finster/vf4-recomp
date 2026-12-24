<p align="center"><img src="assets/icon/icon.png" alt="Virtua Fighter 4 Recomp" width="160"></p>

<h1 align="center">Virtua Fighter 4 Recomp</h1>

<p align="center"><b>Virtua Fighter 4 (SEGA, arcade, NAOMI 2, 2001-2004) as a native PC game: all five arcade versions,
from the first Virtua Fighter 4 to Final Tuned, the game's own SH-4 program recompiled to native code, with render
scales up to 6x, widescreen and ultrawide, smooth motion up to 120 pictures a second, Customize, VF.NET-style cards
and ranks, and rollback online play.</b></p>

<p align="center">
  <a href="https://github.com/mr-finster/vf4-recomp/releases"><img alt="Latest release" src="https://img.shields.io/github/v/release/mr-finster/vf4-recomp?label=release"></a>
  <a href="LICENSE"><img alt="License: MIT" src="https://img.shields.io/badge/license-MIT-blue"></a>
  <img alt="Platforms" src="https://img.shields.io/badge/platforms-macOS%20%7C%20Windows%20%7C%20Linux%20%2F%20Steam%20Deck-informational">
</p>

<p align="center">
  <a href="https://vf4-recomp.pages.dev/">Website</a> ·
  <a href="https://github.com/mr-finster/vf4-recomp/releases">Download</a> ·
  <a href="https://youtu.be/RqU5b7rWjw4">Trailer</a> ·
  <a href="#versions">Versions</a> ·
  <a href="#customize">Customize</a> ·
  <a href="#cards-ranks-and-unlocks">Cards and ranks</a> ·
  <a href="#online-play">Online</a> ·
  <a href="#controls">Controls</a> ·
  <a href="https://github.com/mr-finster/vf4-recomp/issues">Report a bug</a>
</p>

<p align="center">
  <a href="https://youtu.be/RqU5b7rWjw4"><img src="https://img.youtube.com/vi/RqU5b7rWjw4/maxresdefault.jpg?v=2" alt="Watch the trailer" width="560"></a>
  <br><sub>Trailer (click to watch on YouTube)</sub>
</p>

> [!IMPORTANT]
> No game files are included: no ROMs and nothing made from them. You need your own dumps of the games as MAME's
> sets (see [Versions](#versions)). They are read on your computer, and the game's program is recompiled there each
> time it starts. An unofficial fan project, not made, approved or supported by SEGA, and not affiliated with it.

## About

Virtua Fighter 4 Recomp runs the arcade game's own program, for the NAOMI 2's Hitachi SH-4, recompiled to native code
(ARM64 or x86-64) from your ROM each time it starts, and checked field for field against its own interpreter, which
is itself field-identical to the Flycast reference on every scripted run (the attract mode, versus matches and the
test menu). The rest of the NAOMI 2 board is this port's own code: the board (memory map, interrupts, DMA, the
GD-ROM and cartridge ROM boards, EEPROM, inputs), the Elan geometry processor, the PowerVR2 renderer (on the CPU, and
on the GPU through Metal or SDL's GPU API with Vulkan), and the sound board's ARM7 and AICA, its channels and DSP.

It is the fourth of a family: [Virtua Fighter Recomp](https://github.com/mr-finster/vf1-recomp),
[Virtua Fighter 2 Recomp](https://github.com/mr-finster/vf2-recomp) and
[Virtua Fighter 3 Recomp](https://github.com/mr-finster/vf3-recomp) share its menus, controls, online play and lobby.

## Status

| Area | State |
| --- | --- |
| The SH-4 program, recompiled to native code | Working: identical to the interpreter on every field checked |
| Board, Elan, PowerVR2 (CPU renderer) | Working: the pictures match the reference's |
| The 3D on the GPU (Display > Renderer: Auto, GPU or CPU) | Working on Metal (a Mac), Vulkan (Windows and Linux) and Direct3D 12 (Windows), checked against the CPU's picture |
| Sound (ARM7, AICA, its DSP) | Working, with music and effects at their own volumes |
| All five versions, cart and GD-ROM | Working (see [Versions](#versions)) |
| Render scale up to 6x, antialiasing, widescreen and ultrawide, smooth motion | Working. Widescreen: the fights see more to the sides, and the game's 2D screens are filled out to the edges |
| Customize, cards, ranks and unlocks | Working on every version, the card panels too |
| Menu, keyboard, gamepads and arcade sticks, two players, the arcade's settings, screen filters | Working |
| Online play | Working: rollback netplay, room codes, Quick match and Rooms with a line that watches (see [Online play](#online-play)) |
| macOS, Windows, Linux / Steam Deck | macOS (Apple silicon and Intel, universal) tested most; Windows and Linux built and checked, real hardware testing ongoing |

Please report anything that looks or plays differently from the arcade in
[Issues](https://github.com/mr-finster/vf4-recomp/issues), with the `log.txt` from the game's data folder.

## Versions

All five arcade versions, as MAME's sets, each with `naomi2.zip` (the BIOS) beside it. Game > Version switches
between those you have, and Game > Add a version finds more. Nothing in them is ever written to.

| Version | Files |
| --- | --- |
| Virtua Fighter 4 | `vf4cart.zip` |
| Virtua Fighter 4 (GD-ROM) | `vf4.zip` and `gds-0012c.chd` |
| Virtua Fighter 4 Evolution | `vf4evoct.zip` |
| Virtua Fighter 4 Evolution (GD-ROM) | `vf4evo.zip` and `gds-0024c.chd` |
| Virtua Fighter 4 Final Tuned | `vf4tuned.zip` and `gds-0036f.chd` |

## Play

### What you need

| System | Minimum | Recommended |
| --- | --- | --- |
| Windows 10 or 11 (64-bit) | A 4-thread processor at about 4 GHz (a Pentium Gold), Intel UHD 610 graphics | A 6-core processor from 2018 or later, a GeForce GTX 1060 or Radeon RX 570 |
| Linux (x86-64) | The same, with a Vulkan driver | The same, with a Vulkan driver |
| Mac (Apple silicon) | Any M1 | Any M1 or newer |
| Mac (Intel), macOS 11+ | A quad-core Core i5 or i7 | A 6-core Core i5 or i7 with Radeon graphics |
| Steam Deck | Any model, Render scale 1x or 2x | Any model, Render scale 1x or 2x |
| Linux on ARM (ARM64) | Faster than a Raspberry Pi 5, which is likely to run below full speed | An 8-core board with a Vulkan driver |

**Minimum** plays at full speed most of the time at 1x, and can dip on the heaviest stages. **Recommended** is for a steady 60 at 4x (2x on the Steam Deck). Every system needs 8 GB of memory and about 1 GB of free space with all five versions.

The game leans on one or two fast processor cores more than on the graphics card, and the first Virtua Fighter 4 is the heaviest version. The graphics card needs Vulkan or Direct3D 12 (Metal on a Mac). Without them the processor draws the 3D (Display > Quality > 3D renderer: CPU), which is slower.

The Windows minimum comes from players' logs. The rest are estimates, so please tell us how yours runs.

### Download

| System | Download |
| --- | --- |
| macOS 11+ (Apple silicon and Intel) | `VirtuaFighter4Recomp-mac.zip` |
| Windows 10 or 11 (64-bit) | `VirtuaFighter4Recomp-windows.zip` |
| Linux / Steam Deck (x86-64) | `VirtuaFighter4Recomp-linux-x86_64.tar.gz` |
| Linux on ARM (ARM64: a Raspberry Pi 5; Ubuntu 22.04, Debian 12, Raspberry Pi OS bookworm or newer) | `VirtuaFighter4Recomp-linux-arm64.tar.gz` |

**Mac and Windows**

1. Unzip it (Mac: move **Virtua Fighter 4 Recomp** to a folder of your own; Windows: the VirtuaFighter4 folder anywhere, not inside Program Files).
2. Open it (Windows: `VirtuaFighter4.exe`).
3. Choose your game's zip when it asks. `naomi2.zip` and a GD-ROM version's `.chd` are found beside it.

**Steam Deck and Linux**

1. Unpack the download on the Deck itself (Desktop Mode: right-click it in the file manager > Extract > Extract
   archive here). Unpacking on Windows, or copying through a USB stick, can lose the files' permissions.
2. Put your sets in the `VirtuaFighter4/roms` folder.
3. Desktop Mode: Steam > Games > Add a Non-Steam Game to My Library > Browse, set the file type filter to "All
   files", pick the launcher in the VirtuaFighter4 folder and add it. Leave Proton off: it's a native Linux game.
4. Back in Game Mode, launch it from your Library with the default Gamepad layout.

**Data folder and portable mode:** on a Mac and Windows the game keeps its settings, saves, looks, progress and
`log.txt` in its own folder (on a Mac, the folder the app is in), so they travel with it. Where that folder can't be
written (Program Files, /Applications, a downloaded app macOS hasn't moved yet) it uses your user data folder
instead (`%APPDATA%\Virtua Fighter 4 Recomp`, `~/Library/Application Support/Virtua Fighter 4 Recomp`) and says so once. A `portable.txt` or
`userdata.txt` beside the program chooses. Linux keeps everything in its folder when it has a `roms` folder, else in
`~/.local/share/Virtua Fighter 4 Recomp`.

> [!NOTE]
> The Mac and Windows builds aren't signed. On macOS, open it once, close the message, then System Settings >
> Privacy & Security > Open Anyway. On Windows, if SmartScreen warns, choose More info > Run anyway.

## Controls

Change them in the menu (<kbd>Esc</kbd>, or View / Back on a pad).

| Key | Does |
| --- | --- |
| <kbd>↑</kbd> <kbd>↓</kbd> <kbd>←</kbd> <kbd>→</kbd> | Player 1: move |
| <kbd>Z</kbd> <kbd>X</kbd> <kbd>C</kbd> | Player 1: guard, punch, kick |
| <kbd>1</kbd> | Player 1: start |
| <kbd>I</kbd> <kbd>J</kbd> <kbd>K</kbd> <kbd>L</kbd> | Player 2: move |
| <kbd>B</kbd> <kbd>N</kbd> <kbd>M</kbd> | Player 2: guard, punch, kick |
| <kbd>2</kbd> | Player 2: start |
| <kbd>5</kbd> <kbd>6</kbd> | Coins (Arcade play style) |
| <kbd>Esc</kbd> | The menu |
| <kbd>P</kbd> / <kbd>F3</kbd> | Pause / start the game again |
| <kbd>F5</kbd> / <kbd>F6</kbd> | Render scale / picture shape |
| <kbd>F11</kbd>, <kbd>F</kbd> or <kbd>Alt</kbd>+<kbd>Enter</kbd> | Full screen |
| <kbd>F9</kbd> | The frame rate and timings |
| <kbd>F12</kbd> | A screenshot (in the Screenshots folder) |
| <kbd>Tab</kbd> (held) | As fast as it goes |
| <kbd>F2</kbd> / <kbd>9</kbd> | The arcade's test and service buttons |
| <kbd>F4</kbd> | Free camera |

Gamepads: d-pad or left stick, X guard, A punch, B kick, LT guard + punch, RB punch + kick, LB guard + kick, RT all
three, Start. View (Back) opens the menu, View + L3 pauses and View + R3 is the free camera. The first pad is player 1, the second player 2. Arcade sticks the game doesn't know get a fighting
stick's layout, and Controls > Set up buttons sets any stick or pad by pressing each button in turn. A
`gamecontrollerdb.txt` in the data folder is read too.

**Free camera** (<kbd>F4</kbd>, or Display > Free camera) flies a camera around the fight, playing or paused: mouse or
right stick to look, <kbd>W</kbd> <kbd>A</kbd> <kbd>S</kbd> <kbd>D</kbd> or the left stick to move, <kbd>R</kbd> back to
the game's camera. Only the picture changes, so the game plays exactly the same.

## Menu

- **Display:** picture shape (fit the window, 4:3, 16:10, 16:9 or 21:9), full screen, render scale (1x-6x, 2x by default),
  antialiasing (2x, 3x), renderer, window size, frame limit, smooth motion, V-Sync, HUD, screen filter (scanlines or
  CRT), CRT colors, brightness, gamma, FPS and free camera.
- **Sound:** volume, with the music and the effects (voices, hits and the announcer) each set on their own.
- **Game:** language (13), play style (PC: free play and straight into the game; Arcade: coins and the boot), Shun's
  red face, start again, log file, version, add a version, check for updates.
- **Customize:** every fighter's look (see [Customize](#customize)).
- **Progress:** each fighter's rank, title, items, wins and losses, by profile; the profile's Card page (card name,
  team, comment, title and emblem, with a preview of the card, its style and the card panels) and, on Final Tuned, its fight money.
- **Arcade:** the game's own settings (difficulty, rounds, energy, time limit, stage select, continue), its test
  menu and a service credit.
- **Controls:** each player's keys and pad buttons, and Set up buttons for sticks.
- **Online:** see [Online play](#online-play).
- **Cheats:** Dural on the select (player 1, player 2 or both: whatever fighter they pick, they play the boss), and
  All items open.

## Customize

Its own row on the main menu, on every version, the first Virtua Fighter 4 included.

- Every fighter's items (head, face, upper body, lower body), costume colors, hair and eyes, as VF.NET's cards gave
  them on the arcade.
- Colors of your own: costume colors on Evolution and Final Tuned, hair and eyes on Final Tuned.
- A live preview, the game itself drawing your fighter, turned and zoomed as you like, with a stage behind if you
  choose one.
- Type A and Type B costumes each have their own look.
- Looks are saved by profile, can be named and copied, and shared as a short code. Random picks a look from what's
  earned.
- **Final Tuned:** the VF1 models, and each fighter's change moves (option 1 or option 2), such as Akira's Standing
  Knee or Jumping Knee and Jeffry's Body Stab or Hell Stab.
- Online, each player's look goes with them into the match.

## Cards, ranks and unlocks

On the arcade, a VF.NET card carried a player's name, rank, title and record, and unlocked items as they played. Sega's
servers are long gone, so this port keeps the cards on your computer, by profile.

<p align="center"><img src="docs/card-example.png" alt="A player's card as the Card page shows it: name, team, rank, emblem, comment and most played fighters" width="480"></p>

- **Ranks:** each fighter on each profile has their own, from 10th kyu up through 10th dan, then Evolution's and
  Final Tuned's titled ranks to Champion (覇王). A win against a person is 2 points and against the computer 1. From
  1st dan on only matches against people count, as at the arcade: a loss takes a point back, but never a rank.
- **Items:** earned by playing. Each win earns one of the fighter's items, and so does each new rank. On Final
  Tuned with a card the game also gives its own: arcade missions, challenge mode's coins and a versus's treasure,
  and fight money, which buys items not earned yet in Customize. On Final Tuned, 1st kyu opens the change moves'
  second option and 1st dan the VF1 model.
- **Unlock cards** come up in the corner after each match: the new rank, the items and moves it brought.
- **Player cards**: each player's profile name, the fighter's rank and record show in the game's own panels, on the
  select and under the energy bars, as a VF.NET card's did. Progress > Card >
  Card style chooses how they look; Arcade keeps you on your most played fighter.
- **Titles** (Evolution and Final Tuned): earned in versus matches where both players have a card, offline or online,
  scored by play style as the arcade did, and shown on the fighter's plate. Progress > Card > Title picks which one shows.
- **The Japanese text:** Final Tuned's Challenge mode (its goals, notes and results) is in English and the cards' text
  in the menu's language, drawn in the game's own frames. With the menu in Japanese both stay the arcade's own.
- **Cheats > All items open** opens everything in Customize at once. Progress still counts, so turning it off goes
  back to what's earned, with nothing lost.

## Online play

Rollback netplay, as in Virtua Fighter 1-3 Recomp, between Mac, Windows and Linux: your own inputs show at once, and
the game quietly corrects the moment your opponent's arrive. Both players need the same version and the same game
files; it tells you if not.

- **Quick match** finds an opponent on the same version, the nearest first.
- **Create room** gives a code to share, and **Enter code** joins one. The winner stays on, the others wait in line
  and watch the match, and the room's creator sets its rules (Dural, stage select, whether the winner may change
  fighter, round time, a limit on the ping, the picture in 4:3 for both players).
- **Play by address** (Online > More) works without the lobby: on the same network, or over a VPN such as Tailscale.
- Matches play the host's arcade settings, with 45-second rounds (or the room's round time). Each player's look,
  rank and card go with them.

## How it works

The recompiler (`src/rec`) finds the SH-4 program's code with an address map for each version (addresses only, no
bytes from the ROM), made from coverage runs, and turns it into native code with SLJIT as the game starts; the
interpreter (`src/sh4`) is kept for checking and for any code the map missed. Around it, this port's own code runs
the NAOMI 2 board (`src/naomi2`): the memory map, the ROM boards and GD-ROM, the Elan's transform and lighting, the
PowerVR2's tile renderer on the CPU and on the GPU, and the ARM7 and AICA for sound (`src/arm7`). The SDL 3 host
(`src/host`) puts the picture together, scales and shapes it, fills in the pictures between the arcade's 60 fields a
second for smooth motion by blending the 3D models between fields, and runs the menus (RmlUi), Customize, the cards
and online play (`src/net`).

Customize, the cards and the unlocks change only what the game itself would have read from a VF.NET card: the host
writes a look into the game's own records, and the game draws it. Everything the host draws over the game (the cards'
English, the swatches, the unlock cards) is made at run time from the player's own ROM and the fonts in `assets/`.

## Repository layout

| Path | Contents |
| --- | --- |
| `src/sh4` | the SH-4 interpreter |
| `src/rec` | the recompiler (SLJIT) and each version's address map (addresses only) |
| `src/arm7` | the sound board's ARM7 |
| `src/naomi2` | the NAOMI 2 board: memory map, ROM boards, GD-ROM, Elan, PowerVR2 (CPU, Metal, SDL GPU), AICA, the game patches |
| `src/net` | rollback netplay |
| `src/host` | the SDL 3 game: window, input, pacing, settings, menus, Customize, cards, unlocks, online pages, 13 languages |
| `assets/` | the app icon, the menu (`ui/`) and its fonts |
| `third_party/` | SLJIT, RmlUi, libchdr, LZMA |
| `tools/recomp` | the address maps' maker (from coverage runs) |
| `tools/ref` | the instrumented reference build (Flycast with logging, input scripts and state dumps) |
| `tools/*.cpp` | the headless runner (`vf4run`), screenshots and video (`vf4shot`), the netplay tester (`vf4net`), tests |
| `tools/mac`, `tools/win`, `tools/linux`, `tools/release` | the release packages and their license notices |
| `docs/` | how each part was built and checked |

## Run it yourself

Needs a C++20 compiler, zlib, SDL 3.4 and FreeType (Mac: `brew install sdl3 freetype`).

```
make build/bin/vf4play      # the game
make                        # the tools: vf4run, vf4shot, vf4frame and the checks
make test                   # the tests
build/bin/vf4play
```

The release packages: `tools/mac/package.sh` (Mac, universal), `tools/win/build.sh` (Windows, cross-compiled with
MinGW-w64), `tools/linux/build.sh x86_64` or `arm64` (Linux and Steam Deck). `VF4_VERSION=v1.0.0` sets the version
they carry. See [docs/RELEASE.md](docs/RELEASE.md).

## How it's made

Made with the help of AI coding tools. Every build is checked: the recompiled SH-4 program runs side by side with the
interpreter, which matches the Flycast reference field for field, and the pictures and sound are compared with the
reference's.

## Credits

Built on MAME's work, ported with its notices kept in each file (BSD-3-Clause): the cartridge boards' decryption and
decompression (the M1 and M2 boards, the 315-5881), the GD-ROM's DES and file lookup (Olivier Galibert) and the X76F100
EEPROM. Flycast was the reference everything was checked against and, with MAME, was read as documentation of the
NAOMI 2; none of Flycast's code is in this one. Also SDL 3 (zlib), SLJIT (Zoltan Herczeg, BSD-2-Clause), RmlUi (MIT), FreeType (FreeType
License), zstd and zlib, libchdr (BSD-3-Clause) and LZMA (public domain), and the Barlow Condensed, Noto Sans and
JetBrains Mono fonts (SIL Open Font License). Item names follow the fans' English names from the VF4 item guides.

Virtua Fighter 4 is SEGA's. This project is not affiliated with or endorsed by SEGA.

## License

MIT for this project's own code: see [LICENSE](LICENSE). Code ported from MAME keeps its BSD-3-Clause license and
notices; `third_party/` keeps its own licenses, and the fonts
(`assets/fonts/README.txt`) the SIL Open Font License. The app icon (`assets/icon/`, drawn by
`tools/release/make_icon.py`) is by Mr Finster under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/).

## Support

If you enjoy it, you can [buy me a coffee](https://buymeacoffee.com/mrfinster).
