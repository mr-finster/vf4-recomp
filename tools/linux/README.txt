VIRTUA FIGHTER 4 RECOMP for Linux / Steam Deck
==============================================

An unofficial fan project, not made, approved or supported by SEGA. Run it at your own risk.

Virtua Fighter 4 (Sega NAOMI 2, 2001-2004) as a native Linux program: the game's own SH-4 program is
recompiled to native code, and the rest of the arcade board (the graphics, the sound chip and the
GD-ROM board) runs on code written for this port, inside a PC host with widescreen, higher
resolutions, a menu, gamepads and online play. Five versions: Virtua Fighter 4 (cart and GD-ROM),
Evolution (cart and GD-ROM) and Final Tuned. No game files are included: you need your own MAME sets.

Two downloads: x86-64 (the Steam Deck and other Linux PCs: built against Valve's Steam Runtime, the
libraries every Steam install has) and ARM64 (a Raspberry Pi 5 and the like: Ubuntu 22.04, Debian 12,
Raspberry Pi OS bookworm or newer). The 3D is drawn by the graphics chip through Vulkan where
there's a Vulkan driver (the Steam Deck has one), else by the processor; if yours can't keep up,
lower Display > Quality > Render scale. A Raspberry Pi 5 is at the edge of what can run it; older
boards are too slow.


WHAT YOU NEED
Your own copy of at least one version, as MAME's set, with MAME's NAOMI 2 BIOS (naomi2.zip) beside it:
    Virtua Fighter 4 Evolution             vf4evoct.zip
    Virtua Fighter 4 Evolution (GD-ROM)    vf4evo.zip and gds-0024c.chd
    Virtua Fighter 4 Final Tuned           vf4tuned.zip and gds-0036f.chd
    Virtua Fighter 4                       vf4cart.zip
    Virtua Fighter 4 (GD-ROM)              vf4.zip and gds-0012c.chd
A GD-ROM version's .chd goes beside its zip, or in a folder named after the set
(vf4tuned/gds-0036f.chd), as MAME keeps them.


INSTALL
1. Unpack the download where you can write (your home folder): right-click it in the file manager >
   Extract here. (Unpacking on Windows, or copying the folder through a USB stick, can lose the
   files' permissions, and then nothing launches.)
2. Put your zips (and a disc version's .chd) in the VirtuaFighter4/roms folder, or leave them in
   Downloads or Downloads/vf4-roms: it looks there too, and asks for one if none is found.
3. Run VirtuaFighter4.sh.

On the Steam Deck: in Desktop Mode, Steam > Games > Add a Non-Steam Game to My Library > Browse,
set the file type filter to "All files", pick VirtuaFighter4.sh in the VirtuaFighter4 folder, Add
Selected Programs. Under its Properties > Compatibility, "Force the use of a specific Steam Play
compatibility tool" stays off (it's a native Linux game). Back in Game Mode, launch it from your
Library with the default Gamepad layout.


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
As in the arcade, hold P, K or G (or two of them) during your fighter's entrance or after the
winning blow to pick the intro or win pose.


CUSTOMIZE Customize (its own row in the menu, after Game): each fighter's items, costume colors,
hair and eyes, as VF.NET's cards gave them, and colors of your own (costume colors on Evolution and
Final Tuned, hair and eyes on Final Tuned), with a stage behind if you like. Looks are saved, and can
be named, copied and shared as a short code (colors of your own stay on your computer). Items show
on the GD-ROM versions (the carts haven't got the item models: only their colors change); the first
Virtua Fighter 4 has no hair or eye colors and no colors of your own. The VF1 model (Final Tuned)
has no items, colors or hair: with it on only Moves is shown. Items are earned by playing: ranks
from 10th kyu to 10th dan, then Evolution's titles from Warrior to Champion, an item for each win
and one more for each new rank, and on Final Tuned the VF1 model at 1st dan and the change moves'
second option at 1st kyu. Each unlock shows as a card in the corner after the match, and Progress
shows each fighter's rank, record and items. Cheats > All items open opens everything in Customize;
ranks and items still count.
Final Tuned's Challenge mode (its goals and notes) is in English, and the cards' small text in the
menu's language; with the menu in Japanese both are the arcade's own Japanese.


ONLINE
Rollback netplay, as in Virtua Fighter 1-3 Recomp, with players on Windows and Macs too. Online >
Quick match finds an opponent on the same version; Create room gives a code to share, and Enter code
joins one: the winner stays on, the others wait in line and watch the match. Play by address
(Online > More) still works without the lobby: one player hosts (UDP port 7700 unless changed) and
the other joins with that address. Both players need the same version of this program and the same
game files.


YOUR FILES
Settings (settings.ini), each version's arcade settings and rankings, your looks (looks.ini) and
items earned (unlocks.ini) are kept in the VirtuaFighter4 folder (as it has a roms folder), so it
keeps everything with it; a file named userdata.txt there keeps them in ~/.local/share/Virtua Fighter 4 Recomp
instead. log.txt says what the game found and did, for bug
reports (the last three runs are kept).


CREDITS
Built on SDL, RmlUi, FreeType, zstd, libchdr, SLJIT and parts of MAME (the 315-5881 decryption,
the X76F100, the cart boards' mapping and decompression, the GD-ROM board's DES and file lookup):
see LICENSES.txt. Flycast and MAME served as references for the hardware. The port was done with
Claude.
