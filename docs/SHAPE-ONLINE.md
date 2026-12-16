# Each player's own picture shape online? (10 Dec)

Question: can the two sides of an online match play different shapes (4:3 / 16:10 / 16:9 / 21:9) without going out of
step? Today both play one (Adapter::begin: wide when either is, the host's first), because vf4_shape_patch writes
the game's own aspect constant, which its projection, view culling, stage camera, light rays and pond/petal effects
read. VF1-VF3 widen in the renderer only, so their game never sees the shape.

## Test
Two boards in one process, the same random inputs every field, each its own shape through Adapter::field_patches
(a scratch tool next to vf4net, not in the repo); every field all of main RAM compared byte by byte, and sound,
video and Elan RAM every second; each field the fight's phase, rounds, fighters and both fighters' positions
compared. Stage forced through vf4_stages every 2,400 fields. Same-shape control: 0 bytes differ, ever.

| run | fields | fights | stages | gameplay differed | RAM bytes ever differed | sound RAM | Elan RAM |
|---|---|---|---|---|---|---|---|
| Final Tuned, 4:3 vs 21:9, vs CPU | 36,000 | 16 | all 15 | never | 95,835 (694 ranges) | 128,650 from field 16,860 | 61,842 |
| Evolution (cart), 4:3 vs 21:9, vs CPU | 30,000 | 15 | 13 | never | 476,067 (396 ranges) | 130,970 | 122,080 |
| VF4 (disc), 4:3 vs 21:9, vs CPU | 20,000 | 10 | 9 | never | 53,744 (253 ranges) | 130,752 from field 240 | 106,661 |
| Final Tuned, 16:9 vs 21:9, two players (versus) | 24,000 | 10 | 10 | never | 6,869 (423 ranges) | 127,477 from field 2,100 | 48,647 |

The game's random numbers: its C-library LCGs (the 0x41C64E6D multiplier's seeds; Final Tuned 0x29278C, 0x38A844,
0x32A5B8; Evolution cart 0x241DD4, 0x2C9750, 0x3265C8; the first VF4's every RAM word loaded next to that multiplier)
never differed. The CPU's
choices never differed either (its fighter's positions equal every field).

## What differs
- The aspect constants themselves (vf4_patch's offsets).
- Visual work: culling flags in the object tables (Final Tuned 0x3D8xxx, 0x3711xx records), matrices and lists
  (0x41Cxxx-0x41Exxx), a 28-byte-record particle pool (0x3804xx, from the first stage with it on), the stack's top
  (0x1FFBxxx), low RAM scratch (0x630, 0x4000-0x40C0), Elan RAM (the display lists).
- Sound RAM: ~128 KB, from the first stage with positioned sounds on (sounds placed by where things are on screen).
- Timing: the wider side does more CPU work a field. At a stage's loading (Final Tuned field 33,219-33,222,
  Evolution likewise) 25-450 KB of load buffers (0x70xxxx-0x7Fxxxx) differ for one field each, filled at a different
  pace, then agree again. The phase changes still landed on the same field in every run, but the shape reaches the
  game's pace.

## Verdict
Not safe enough to ship. No gameplay divergence was seen, but the shape reaches: hundreds of RAM ranges (interleaved
with game data in the same records), all of sound RAM and Elan RAM, and the CPU's work per field (seen at loading).
Each side its own shape would need the desync hash and the watchers' snapshots to leave all of that out (losing the
desync check over sound RAM, Elan RAM and those records, and leaving it blind to a real desync there), and it would
rest on loading never ending a field apart on the two sides, which no test can prove.

## Recommended instead: the wider of the two plays
The host puts the guest's shape in its blob when it's wider than the host's own (Adapter::host_blob_for). The game
then runs the wider shape on both sides, and each player still sees their own: the narrower one sees the middle of
it (vf4play's match_view, since 2 Dec), with no bars at all. Every build's begin plays a blob's shape wider than 4:3 as
it is, so an older guest agrees with no new marker or online version. The 16:9 host / 21:9 guest case: both play
21:9, the host sees 16:9, the guest 21:9. Cost: the narrower side draws a little off-screen 3D. Not changed yet:
about ten lines in host_blob_for, then vf4net --guest-shape 3 (host 16:9) should print "shape played: host 3,
guest 3" and run without desync.

## A watcher's own shape (16 Dec)
The way the two above can't be had for a watcher: a second board (src/host/wide_view.h). The watched game runs at the
players' shape as ever, heard, read and held to their hashes; beside it, on a thread of its own, a board joined from its
state runs the same inputs at the watcher's wider shape, and only its pictures are shown. Nothing of the players', the
lobby's or the online version's changes. tools/widewatch.cpp tried it: 12,000 frames of Final Tuned, 10,000 of Evolution,
8,000 of the first VF4, joined every 1,500: from the third frame after a join every picture compared was, pixel for pixel,
that of a match played at 21:9 from its boot, and no fight went another way.

In a real room (tools/mac/wide-watch.sh) the two do part, at a select after a match: one's load ends a field before the
other's ("What differs", above), and the next fight starts a few fields apart. So the two are compared every frame (the
phase; in a fight the fighters, rounds, time and lives too) and joined again after 10 frames of difference on end in a
fight (120 out of one), or at the next round's start after any: the last picture stays up for the 4 frames that takes. A
stall is made up with a few pictures left out. Too slow a PC (30 frames owed, three times within 20 s of a join) or two
that keep parting (five times on end): the match's own pictures again, with their bars. It costs a
frame of the game (about 3.5 ms here) on another core, and some 300 MB.

Nor may it slow the match it stands beside. On a machine with hardly the cores for one (ARM64 Linux with no GPU: 45
frames a second alone) the second board kept up while the watched game went down to 22. So it's given up too when the
watched match has had frames waiting for 4 s on end and runs fewer than 57 a second (Online::watch_spare; a slow line has
none waiting). Seen (wide-watch.sh, PKG= for a package): the Mac, a 4:3 match, Windows under Wine, both Linux packages,
Evolution, the first VF4; a ping of 120 ms; a second board made 8 ms a frame slower (kept) and 20 ms (given up). Not yet
on a real Windows PC nor a real 21:9 screen.
