VIRTUA FIGHTER 4 RECOMP
=======================

An unofficial fan project, not made, approved or supported by SEGA. Run it at your own risk.

Virtua Fighter 4 (Sega NAOMI 2, 2001-2004) as a native program for your Mac: the game's own SH-4
program is recompiled to native code, and the rest of the arcade board (the graphics, the sound
chip and the GD-ROM board) runs on code written for this port, inside a PC host with widescreen,
higher resolutions, smooth motion up to 120 pictures a second, a menu, gamepads and online play.
Five versions: Virtua Fighter 4 (cart and GD-ROM), Evolution (cart and GD-ROM) and Final Tuned.
No game files are included: you need your own MAME sets.


WHAT YOU NEED
- A Mac with macOS 11 (Big Sur) or later: Apple silicon (M1 or later) or Intel (one app for
  both). On an older Intel Mac the game may need a lower resolution to keep up.
- Your own copy of at least one version, as MAME's set, with MAME's NAOMI 2 BIOS (naomi2.zip)
  beside it:
    Virtua Fighter 4 Evolution             vf4evoct.zip
    Virtua Fighter 4 Evolution (GD-ROM)    vf4evo.zip and gds-0024c.chd
    Virtua Fighter 4 Final Tuned           vf4tuned.zip and gds-0036f.chd
    Virtua Fighter 4                       vf4cart.zip
    Virtua Fighter 4 (GD-ROM)              vf4.zip and gds-0012c.chd
  A GD-ROM version's .chd goes beside its zip, or in a folder named after the set
  (vf4tuned/gds-0036f.chd), as MAME keeps them.


FIRST LAUNCH
1. Unzip and move the whole "Virtua Fighter 4 Recomp" folder to Applications (or anywhere): your
   settings and saves are kept in it.
2. The app isn't signed, so the first time macOS won't open it. Double-click it once, close the
   message, then go to System Settings > Privacy & Security, scroll down and click Open Anyway.
   (On macOS 14 and earlier you can instead right-click the app, choose Open, then Open again.)
3. It looks for your sets in a "roms" folder beside the app, Downloads and Downloads/vf4-roms
   (macOS may ask whether it can see your Downloads folder: that's why). If none is there, it
   asks for one of the zips above: choose it. It remembers where the zip is and reads it from
   there (nothing is copied or changed), so leave it where it is.
Game > Version switches to another version it has found, and Game > Add a version adds one from
another folder.


CONTROLS (change them in the menu: Esc, or View/Back on a pad, or L3 + R3)
Keyboard, player 1:  arrows move   Z guard   X punch   C kick   1 start   5 coin
Keyboard, player 2:  I J K L move  B guard   N punch   M kick   2 start   6 coin
Pads (Xbox layout):  d-pad/stick move   X guard   A punch   B kick   Start start
                     LT guard+punch   RB punch+kick   LB guard+kick   RT all three
Esc menu   P pause (not online)   F3 start the game again (also Game > Reset game)
F5 resolution   F6 picture shape   F11, F or Alt+Enter full screen (in the menus too)
F12 screenshot (the picture alone, into Screenshots in the data folder)   F9 frame rate in the title
Tab (held) the game as fast as it goes (not online)   F2 the arcade's test menu   9 a service credit
Pads: View tapped, Start + View, L3 + R3 or a touchpad click the menu; View + LB resolution,
View + RB picture shape, View + R3 the free camera, View + L3 pause (not online)
Free camera: F4 (or Display > Free camera) flies a camera around the fight, playing or paused:
WASD + mouse or arrows, E/Q up/down, Shift faster, Alt slower, the wheel its speed, R back to the
game's camera (pads: the sticks, LT/RT down/up, Y back). F4 again to leave. Only the picture
changes: the players' inputs wait while it's on, and the game plays exactly the same. Not online.
The first pad is player 1 and the second player 2. For an arcade stick or a pad whose buttons
come out wrong: Controls > Set up buttons. As in the arcade, hold P, K or G (or two of them) during
your fighter's entrance or after the winning blow to pick the intro or win pose.


OPTIONS
Display: picture shape (fit the window, 4:3, 16:10, 16:9 or 21:9 ultrawide: the fights see more to
the sides), full screen, resolution (1x-6x), antialiasing (off, 2x or 3x: on the GPU), renderer
(Auto, GPU or CPU), window size (the window's size and place are remembered), frame limit, smooth
motion (a picture for each refresh of your screen, up to 120 a second), V-Sync, screen filter
(scanlines or CRT), CRT colors, brightness, gamma, show FPS, highlights (Arcade, or Soft: very
bright light on fighters rolls gently to white). Sound: volume, music, and effects and voices. Game:
language, play style (PC: free play, straight into the game / Arcade: the boot, coins and credits),
Items, each player's looks, version, log file. Arcade: the game's own settings (difficulty, rounds,
energy, time limit and more), its test menu, a service credit. Cheats: play as Dural. Controls: each
player's keys and pad buttons.
Final Tuned's Challenge mode (its goals and notes) is in English, and the cards' small text in the
menu's language; with the menu in Japanese both are the arcade's own Japanese.

Customize (its own row in the menu, after Game): each fighter's items, costume colors, hair and
eyes, as VF.NET's cards gave them, and colors of your own (costume colors on Evolution and Final
Tuned, hair and eyes on Final Tuned), with a stage behind if you like. Looks are saved, and can be
named, copied and shared as a short code (colors of your own stay on your computer). Items show on
the GD-ROM versions (the carts haven't got the item models: only their colors change); the first
Virtua Fighter 4 has no hair or eye colors and no colors of your own. The VF1 model (Final Tuned)
has no items, colors or hair: with it on only Moves is shown. Items are earned by playing: ranks
from 10th kyu to 10th dan, then Evolution's titles from Warrior to Champion (強者 to 覇王), an item for
each win and one more for each new rank, and on Final Tuned the VF1 model at 1st dan and the change
moves' second option at 1st kyu. Each unlock shows as a card in the corner after the match, and
Progress shows each fighter's rank, record and items. Cheats > All items open opens everything in
Customize; ranks and items still count.

The picture stays as you set it. If your Mac can't keep up, lower Display > Quality > Render scale
or Antialiasing, or turn Smooth motion off.


ONLINE
Rollback netplay, as in Virtua Fighter 1-3 Recomp, with players on Windows, Macs and Linux. Online
> Quick match finds an opponent on the same version; Create room gives a code to share, and Enter
code joins one: the winner stays on, the others wait in line and watch the match. Play by address
(Online > More) still works without the lobby: one player hosts (UDP port 7700 unless changed) and
the other joins with that address. Both players need the same version of this program and the same
game files.



YOUR FILES
Settings (settings.ini), each version's arcade settings and rankings, your looks (looks.ini) and
items earned (unlocks.ini) are kept beside the app, in the "Virtua Fighter 4 Recomp" folder, so
the folder keeps everything with it (copy it to another Mac or a USB stick and they go too).
Until the app is moved with the Finder (macOS runs a downloaded app from a hidden read-only copy
until then), or if it's on its own in Applications, they're kept in
~/Library/Application Support/Virtua Fighter 4 Recomp instead (the game says so once), and copied beside the app
the first time it can write there; if they can't all be copied, it keeps using that folder and
tries again at the next start. To always keep them in ~/Library/Application Support/Virtua Fighter 4 Recomp,
put a file named userdata.txt beside the app (anything in it); portable.txt there keeps them
beside the app even in Applications. An update unzipped into a new folder copies them again from
~/Library/Application Support/Virtua Fighter 4 Recomp: unzip it over the old folder (or copy the files) to keep
what you've done since. log.txt beside them says what the game found and did, for bug reports (the last
three runs are kept).


CREDITS
Built on SDL, RmlUi, FreeType, zstd, libchdr, SLJIT and parts of MAME (the 315-5881 decryption,
the X76F100, the cart boards' mapping and decompression, the GD-ROM board's DES and file lookup):
see LICENSES.txt. Flycast and MAME served as references for the hardware. The port was done with
Claude.
