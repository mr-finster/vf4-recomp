# VF4 step 0: can it be done the VF1-VF3 way? (2026-11-14)

Every number below comes from a run, a source file or a repo named next to it. The reference is Flycast at
commit 3a5267a (2026-11-13). Flycast and MAME (`src/mame/sega/naomi.cpp`) are GPL and were read as hardware notes
only; the only Flycast-derived file here is the logging patch, which exists to rebuild the reference
(`tools/ref/README.md`).

**Short answer: go, with conditions.** VF4 Evolution's game program never changes once it is loaded, so the
whole game can be recompiled ahead of time, as VF3's was. The CPU is light. The work is the video: shadows from
modifier volumes and sorted translucency on nearly every frame, and Elan lighting, though from a narrow feature
set (section 5 has a correction: the logged runs had the SH-4 at 1/8 of its clock). The sound CPU is light and small (section 7b). Rollback fits: about 0.7 MB of state changes a frame (section 6).

## 1. Which VF4, and what a player supplies

From both emulators' set lists (Flycast `core/hw/naomi/naomi_roms.cpp`, MAME `naomi.cpp` lines 11819-11960):

| version | set | year | media | Flycast | MAME |
|---|---|---:|---|:-:|:-:|
| VF4 | `vf4o` / `vf4b` / `vf4` (Ver. C) | 2001 | GD-ROM GDS-0012 / 0012B / 0012C + key PIC 317-0314-COM | yes | yes |
| VF4 | `vf4cart` (World) | 2002 | **M2 cartridge**, 12 ROMs, 0xB800000 bytes (184 MB) | yes | yes |
| Evolution | `vf4evoa` / `vf4evob` / `vf4evo` | 2002 | GD-ROM GDS-0024A / B / C + PIC 317-0338-JPN | yes | yes |
| Evolution | `vf4evoct` (World) | 2002 | **M1 cartridge**, 0xB000000 bytes (176 MB) | yes | yes |
| Final Tuned | `vf4tuneda` / `vf4tunedd` / `vf4tuned` | 2004 | GD-ROM GDS-0036A / D / F | **no** | yes |

All need the `naomi2` BIOS. A player supplies `vf4evoct.zip` (21 files) and `naomi2.zip`; `vf4cart.zip` (12 files)
for VF4. The BIOS chip used for the runs is `epr-23608c` (export, region Europe): Flycast's default USA chip
`epr-23607c` is missing from some `naomi2.zip` sets, including the one used here.

Corrections to the brief:
- **Not every VF4 is a GD/DIMM game.** VF4 and Evolution each have a cartridge set. A cart game reads ROM through
  the cart's own window: no GD-ROM, no DIMM board, no disc image.
- **Final Tuned is not in Flycast** (no `tuned` or `gds-0036` VF4 entry). MAME lists it; its NAOMI 2 is weaker.

**Target: `vf4evoct`** (Evolution, World, cart). `vf4cart` later as a second game in the same build, as VF3 loads
Team Battle. Final Tuned waits for a reference that runs it (see section 8 for a decompilation that would help).

## 2. Hardware, line by line

| brief said | finding | source |
|---|---|---|
| NAOMI 2 board | confirmed | set lists |
| two PowerVR2 CLX2 + Elan | confirmed: MAME makes a second PowerVR2 (VRAM at 0x06000000) and names the Elan "315-6289 VideoLogic/NEC T&L coprocessor"; Flycast `hw/pvr/elan.cpp`, 1,848 lines. VF4 writes 39.7 M times to 219 addresses in area 2 (0x08000000-0x0BFFFFFF), the Elan's window | MAME `naomi2_base`; `io.txt` |
| GD-ROM via DIMM | only for the GD sets | above |
| SH-4, MMU | **MMU off on every one of 703,866 logged fields** | `frames.txt`, 25 runs |
| FSCA, FSRRA | **never run.** FTRV 1.46 G times, FIPR 330 M, FDIV 289 M, FSQRT 31 M | `ops.txt` |
| FPU modes | single precision (PR=0) for 99.86% of 45.6 G FP ops; double (PR=1) 60 M; pair moves (SZ=1) 11.9 G; FSCHG 1.6 G and FRCHG 213 M times, so mode and bank switches are hot | `ops.txt` |
| store queues | used: 2.76 M writes over 512 addresses | `io.txt` |
| JVS / Maple | 5.88 G reads of 6 addresses: a polling loop (see section 5) | `io.txt` |

## 3. The reference

Built and run hidden (`tools/ref/README.md`): Flycast as a libretro core plus `flycast-vf4log.patch`, driven by
`retrohost`, our own frontend with an off-screen OpenGL context (no window ever opens). Each run has its own data
folder. With `VF4LOG_DIR` set the core always uses its interpreter, so one hook sees every instruction.

| what | number | from |
|---|---|---|
| boots hidden, plays | attract, all 15 fighters picked and fighting, wins to stage 2, 2P versus, test menus | PPM frames |
| deterministic | two 3,600-frame runs: all 7,123 fields' RAM hash (32 MB) and register hash equal, and all six logs byte-identical | `runs/det-a`, `det-b` |
| Flycast's recompiler, no logging | 389-830 fps on an M4 Max (6.5-14x arcade) | retrohost timing |
| logging interpreter | 21-38 fps, 8 runs at a time | `runs/cov-summary.txt` |

Fields per `retro_run` call are 2 to 2.4 (the core returns on render, not on vblank), so field counts below are
vblanks, and frames in the scripts are `retro_run` calls.

## 4. Does the code change?

25 runs, 271,232 frames, 703,866 fields (`tools/ref/gen_scripts.py`, `runall.sh`, `covmerge.py`): attract
(30,000 frames), each of the 15 fighters picked and played against the CPU (about 13,300 frames each), 2P versus
(13,300), and each of the 8 game test menu items from a cold boot.

| run | RAM halfwords run | new vs earlier runs | code changes after the boot load |
|---|---:|---:|---:|
| attract | 156,583 | 156,583 | 13 (BIOS helper, see below) |
| 15 fighters | 159,384-164,856 each | 31,707 (Akira) then 0-2,585 each | 13 each, the same 13 |
| versus | 165,548 | 9,021 | 13 |
| 8 test menu items | 81,347-82,531 each | 3,147 together | test-mode loads (below) |
| **all** | **204,747** | | |

**The game program is static.** In every attract, fighter and versus run the BIOS runs from ROM for 3 fields, then
from RAM at 0x0C000000; at field 1,430 the game is loaded from the cart over the BIOS's RAM code (24,815 halfwords
change in that one burst) and starts. After that, across 15 fighters and versus, the only change is the same 13
halfwords at 0x0D800000: BIOS code from field 12 whose RAM the game later uses as data. Nothing that the game ran
was ever written over. That is VF3's result, and it means the game can be recompiled ahead of time.

**Test mode is separate programs, each loaded whole.** Opening the test menu reloads the BIOS's system menu (field
3,300); picking GAME TEST MODE loads the game's test program (2,966 halfwords change at field 3,542); the 1P ARRIVAL
STAGE screens load more code (bursts at fields 4,322-4,334, 5,330), and leaving reloads. These happen only on test-
mode screen changes, never while the game plays. The Final Tuned decompilation (section 8) also splits its image into
a main program and a separate test-mode program. Plan: the port runs the game recompiled and test mode in the
interpreter (it needs no speed: 0-3% FP, menus only), or gives it its own map later.

**Indirect flow** (all runs):

| kind | edges | targets | times |
|---|---:|---:|---:|
| jsr | 9,531 | 2,948 | 3.46 G |
| rts | 9,176 | 8,279 | 3.51 G |
| braf | 348 | 330 | 81 M |
| jmp | 72 | 64 | 17 M |
| rte | 20,705 | 20,705 | 2.4 M |
| interrupt/exception entries | 18,109 | **1** (0x0C000600, VBR+0x600) | 1.08 M |

Every asynchronous entry goes to one place, VBR+0x600 (the SH-4's interrupt vector). Returns from it land on 20,705
different instructions, so native code must stop and resume at any instruction boundary, as VF1-VF3's do. About
3,000 call targets reached through registers (jsr/braf/jmp) need the address map, plus the interpreter for anything
the map lacks.

## 5. Speed

Fields after the game has run 600 fields (`covmerge.py`):

| | instructions per field | FP share |
|---|---:|---:|
| attract, fighters, versus (17 runs) | 394,789-409,125 mean | 21.0-22.8% |
| worst field in any run | 836,304 | |
| test menu | 572,489-791,652 mean | 0-3% |

The SH-4 has 3.33 M cycles per field at 200 MHz. The game uses at most 836 K instructions in a field, and part of
that is waiting: the top forms (`add #imm`, `bf`, `tst`, `mov.l @Rm`) and 5.88 G reads of the Maple/JVS block
(about 8,400 per field) point to polling loops, which VF2 and VF3 skipped once proved safe in lockstep. At under
1 M instructions a field (60 M a second) a recompiler has a wide margin on an M1 or a Steam Deck; VF3 ran 8x arcade
speed with a 66 MHz PowerPC that did more FP. Flycast's own recompiler already runs this game at 6.5-14x on this
Mac. **The CPU is not the risk; the video is.**

**Correction (found in step 2, 2026-11-14).** Every logged run above used Flycast's interpreter, which by default
runs the SH-4 at one eighth of its clock (`CPU_RATIO = 8` in `sh4_interpreter.h`, "so that it's somewhat usable").
The 836,304 ceiling is that budget: 3.34 M cycles a field / 8, with paired instructions free. At the real clock
(the step 2 reference, `CPU_RATIO = 1`), 3,000 fields of attract run **3.16 M instructions a field on average,
2.22 M median, 7.30 M at most**, and the attract plays at the arcade's pace (character intros by field 2,500).
The game spends every spare cycle in its wait loops, so the work per field is well below these figures, but
until the wait loops are found and proved safe to skip, a recompiler must run up to 7.3 M instructions a field
(440 M a second). The code findings (section 4) were made at the slow clock too; the step 2 lockstep runs, at the
real clock, re-check them.

## 6. Netplay

- **Deterministic from a cold start:** yes (section 3).
- **Save state:** 113,246,208 bytes; save 1.43 ms, load 2.55 ms on an M4 Max (mean of 20). That is Flycast's whole
  machine; at Steam Deck memory speeds (roughly a fifth of this Mac's) a full copy would take 7-13 ms, too slow for
  rollback every frame. Measured below: a state of about 173 KB plus the 4 KB pages that changed is about 0.7 MB
  a frame.
- **What a rollback state needs (17 runs, 225,416 frames after the first 1,000 of each run):**

  | part | size | changed per frame (4 KB pages) |
  |---|---:|---|
  | main RAM | 32 MB | mean 78.6, 99th pct 101, max 3,970 |
  | Elan RAM | 32 MB | mean 90.4, 99th pct 112, max 5,038 |
  | video RAM | 16 MB | median 0, 99th pct 1, max 2,350 (texture loads) |
  | sound RAM | 8 MB | mean 11.4, 99th pct 16, max 253 |
  | everything else (CPU, chip registers, TA context, schedulers) | 176,713 bytes | mean 663 bytes, max 19,472 |

  Flycast's save is 92,451,401 bytes of content in a 113,246,208-byte buffer (the rest is padding). So a frame's
  delta is the 173 KB rest, kept whole, plus about 180 changed pages: **mean 734 KB, 99th pct 848 KB** of pages a
  frame. An 8-frame rollback ring needs at most 5.9 MB on average and 7.7 MB at the 99th percentile, against 740 MB
  for 8 whole states. Only rare frames go higher (one frame changed 43 MB, likely a load; the 8-frame worst was
  134 MB), so the ring should grow on demand rather than be sized for the worst case. Not yet checked: whether
  those frames can fall inside a round.

  Flycast's own GGPO netplay does the same: its rollback state leaves out the four memories
  (`Serializer::rollback()`) and tracks their pages with write protection. Our port writes every byte through our
  own code (interpreter, recompiled stores, DMA), so a dirty bit per 4 KB page set in the store path is cheaper than
  page faults. Restoring 8 frames is a copy of about 6 MB, under a millisecond on the Deck. Full tables:
  `docs/vf4-step0-state.md`.
- **Cabinet network and card reader:** not touched in these runs (the NAOMI board / modem block saw 50 reads).
  To check: Evolution's card reader and VF.NET settings stay off in a fresh data folder.

## 7. What the game touches (device blocks, all runs)

| block | addresses | reads | writes |
|---|---:|---:|---:|
| Maple (JVS I/O) | 6 | 5,880 M | 6.5 M |
| SH-4 on-chip registers | 44 | 41 M | 182 M |
| AICA sound RAM | 1,855,184 | 54 M | 122 M |
| video RAM (64 KB groups) | 152 | 1,188 | 158 M |
| NAOMI cart | 16 | 66 M | 1.0 M |
| area 2 (Elan) | 219 | 4.8 M | 39.7 M |
| Holly system | 4 | 20 M | 91 |
| PowerVR2 CLX2 registers | 15 | 2.8 M | 0.32 M |
| G2 (AICA bus) | 9 | 0 | 3.5 M |
| SH-4 store queues | 512 | 0 | 2.8 M |
| AICA registers | 4 | 178 | 257 |

Only 15 PowerVR2 registers and 219 Elan addresses are touched: the board can be built to that list, as VF3's was.
The AICA's ARM7 and DSP are in section 7b.

### 7a. What the video draws with

Measured by `vf4vid` (in the logging patch), which counts every polygon of every parsed frame and every Elan
command: 17 runs (attract, 15 fighters, versus), **159,113 rendered frames**. Full tables:
`docs/vf4-step0-video.md` (`tools/ref/vidmerge.py`). Shares are of polygons (strips) in that list.

| feature | used? | numbers |
|---|---|---|
| **modifier volumes (shadows)** | **yes, everywhere** | in 152,551 of 159,113 renders (96%); per render 54.5 opaque and 25.7 translucent volumes, 1,563 volume triangles. Inclusion volumes only (no exclusion). 49.7% of opaque and 38.6% of translucent polygons take the shadow |
| **sorted translucency** | **yes, every frame** | auto-sort on in 100% of passes; 146 translucent strips and 3,445 sorted translucent triangles per render. Blends: alpha (srcA, 1-srcA) 61.9%, additive (srcA, one) 23.3%, zero/zero 14.8% |
| punch-through list | yes, small | 20.8 polygons per render, untextured, blend zero/zero |
| opaque list | | 398.6 strips per render, one/zero blend |
| geometry size | | 85,972 vertices per render (63,279 opaque, 22,909 translucent, 100 punch-through) |
| texture formats | 3 of 8 | opaque: RGB565 97.1%, ARGB4444 2.7%, ARGB1555 0.3%; translucent: ARGB4444 71.4%, ARGB1555 20.0%, RGB565 8.6%. **No palette, YUV or bump-map textures.** Twiddled 100%; VQ-compressed 91.4% of opaque, 30.2% of translucent |
| texture filtering | point, bilinear | no trilinear, no supersampling; mipmaps on 47.7% of opaque, 9.0% of translucent |
| fog | table fog | 94.5% of opaque, 51.7% of translucent; no per-vertex fog |
| depth | | "greater" 94.3% of opaque; Z writes never disabled |
| two-volume polygons | **no** | 0 |
| render to texture | yes, rarely | 3.3% of renders (5,325) |
| render passes | 1 | always one pass with a Z clear |
| **Elan transform** | **yes** | 94.2% of opaque and 53.7% of translucent polygons go through Elan matrices; 142.6 matrices per render |
| **Elan lighting** | **yes** | 94.2% of opaque polygons lit, with specular ("gloss") on the same 94.2%; 6.3 light models per render, 2-13 lights per model (2: 32.9%, 4: 20.6%, 3: 13.9%, 8: 7.5%). Parallel lights 54.8%, the rest point or spot (see note). Diffuse and specular on every light |
| Elan environment mapping | yes, rarely | 1.1% of opaque, 2.2% of translucent |
| Elan commands | | ICH polygon lists 34.7%, GMP 24.1%, matrix/light 17.5%, link 12.5%, model 10.0%, projection 0.7%. Vertex formats: position + UV 85.6%, position 7.8%, + UV + colour 6.0%, + colour 0.6% |

Note: for lights that are not spot lights some fields hold leftover values (`light.distattn` took 354,253 distinct
values), so the point/spot split and `light.bump` need a closer look before step 4 relies on them.

**What this means for step 4.** VF4 uses the two PowerVR2 features with no VF1-VF3 precedent, on almost every
frame: modifier-volume shadows over half the scene, and per-triangle sorted translucency. It also leans on the
Elan's per-vertex lighting with specular for nearly all opaque geometry. The good news is how narrow the rest is:
three texture formats (plus VQ), no palettes, YUV, bump maps or two-volume polygons, no trilinear filtering, one
render pass, table fog only. On a modern GPU:
- shadows map to a stencil pass per inclusion volume, as Flycast's renderers do (about 80 volumes a frame);
- sorted translucency maps to per-triangle sorting on the CPU (3,445 triangles a frame, cheap) or order-independent
  transparency on the GPU; Flycast has both;
- Elan lighting maps to a vertex shader; the exact light maths must match the reference;
- 86,000 vertices a frame is light for any GPU, and for a CPU renderer at 1x it is workable but the hardest part
  of keeping the CPU and GPU renderers in agreement.

### 7b. What the sound chip does

From a second build of the reference with Flycast's ARM7 interpreter (its ARM7 recompiler skips the hook) and
the DSP turned on, over the same 25 scripts: 607,249 fields, all exit 0, 735.7 output samples per field
(44.1 kHz). Full tables: `docs/vf4-step0-sound.md`.

| what | measured |
|---|---|
| ARM7 code | 4,621 words (18 KB) ran, all in the first 32 KB of sound RAM (0x000000-0x007e24); 2,728 words ran in every run |
| ARM7 load | mean 49,971 instructions per field, max 53,690: about 3 M instructions a second, steady whatever the game does |
| ARM7 interrupts | 31.3 FIQs per field on average, max 34 |
| ARM7 code changes | yes: the SH-4 loads new sound code at scene changes, 2,673 words over 38 distinct fields, the last at field 6,629; the ARM7 is held in reset 45 times and released 67 times across the runs |
| instruction mix | data processing 47%, branches 26%, single loads/stores 18%, LDM/STM 6%, MRS/MSR 2%, MUL 0.2%; no BX, halfword loads, long multiplies, SWP, SWI or coprocessor ops (the AICA's ARM7 is ARMv3: no Thumb) |
| channels | at most 13 of 64 playing at once; 2 in 37% of fields, 0 in 27%, 4 or more in 19% |
| key-ons | 16,166 (0.03 per field); 97% ADPCM, 2.7% 8-bit PCM, 0.4% 16-bit PCM; 97% looped |
| unused channel features | no pitch or amplitude LFO, no LPSLNK, attenuation always on; the filter is off in all but 6 key-ons |
| DSP | runs for 84.9% of samples; one full program (290 of 512 program words non-zero; the other 50 fingerprints logged rise 8, 16, 23 ... 278 words, once per run, so they look like that program caught part-written), fed by 35% of key-ons, all into input 0 |
| sound RAM for samples | key-ons start in every megabyte of the 8 MB, mostly 3-6 MB |

What it means:
- The ARM7 is not worth recompiling. 3 M instructions a second from 18 KB of code is a few percent of one core for
  a plain interpreter, and an interpreter also copes with the code the SH-4 loads at scene changes. The VF3 way
  (step 2 interpreter, frame-identical) applies; no step 3 for the ARM7.
- The AICA work is mainly the channel engine (ADPCM decoding, envelopes, looping, panning) and the DSP. The DSP
  runs one reverb-type program most of the time, so it can be an interpreter checked sample-for-sample against
  Flycast's, as VF3's SCSP DSP was.
- The features VF4 leaves unused (LFOs, the filter, LPSLNK, noise) can be left unbuilt or checked only against
  Flycast's code.
- Caveat: these logs say what was used in these 25 runs, not what the game can do. A sound test from the test
  menu, if it plays every cue, would close the gap.

## 8. Existing work (checked 2026-11-14)

| project | what | use to us |
|---|---|---|
| [VF4 Final Tuned decompilation](https://github.com/djanice1980/VF4-Final-Tuned-Rev-B-Decomp-Source) (MIT for its own tools) | annotated C for all 6,632 routines of Final Tuned Ver. B, some matched byte for byte with GCC 3.2.3; main program one block at 0x0C020000, test mode separate; notes hand-written assembly that writes scratch words inside its code area | documentation and a cross-check of our addresses; its reconstructed C is Sega's program, so nothing is copied. Would make a Final Tuned target much easier |
| [Initial D Arcade Stage 3 recompilation](https://github.com/distilledorion-sketch/Initial-D-Arcade-Stage-3-Native-SH-4-Recompilation-WIP-) (no licence) | a NAOMI 2 game recompiled ahead of time, no BIOS, Vulkan | shows a NAOMI 2 game, Elan included, can be done this way; read only |
| [dcrecomp](https://github.com/dmikey/dcrecomp) (GPL-2.0), [HOTD2 recompiled](https://github.com/yunophilia/hotd2-recompiled), [MvC2 decomp](https://github.com/g-guthrie/mvc2-naomi-decomp), Dreamcast recomps | SH-4 to C for NAOMI 1 / Dreamcast | SH-4 recompiling is well trodden; GPL code is notes only |

No VF4 recompilation of any version was found.

## 9. Effort: a plan like VF3's

| step | delivers | checked by | size vs VF3 | risks |
|---|---|---|---|---|
| 1. measure | this document, with the video-feature and sound logs (sections 7a, 7b) | the runs here | done | none big |
| 2. SH-4 interpreter + board core | our own SH-4 (delay slots, banks, FPU modes, FTRV/FIPR, store queues), Holly, Maple/JVS, cart, TMU, DMAC, INTC; the ARM7 as an interpreter (section 7b); frame-identical to Flycast | every register and a RAM hash every field over 700 K fields, as VF3 | a bit larger than VF3's PowerPC: more instruction forms (164 run), FPU modes | Flycast's FP behaviour (NaNs, FDIV/FSQRT, PR/SZ/FR) must be followed exactly |
| 3. recompiler | address map (about 3,000 indirect targets, addresses only), SLJIT to ARM64/x86-64, interrupts at VBR+0x600, test mode left to the interpreter | lockstep against the interpreter | about VF3's | delay slots in native code; 20,705 resume points |
| 4. video and sound | PowerVR2 x2 + Elan as our own code, CPU and SDL_GPU renderers; AICA (ARM7 + DSP) | pictures against Flycast; renderers agree | **several times VF3's step 4.** Tile-based deferred rendering with per-pixel sorted translucency and modifier volumes has no VF1-VF3 precedent; the Elan does transform and lighting | per-pixel translucency sorting on the GPU; matching Flycast's pictures; the Elan's command set is documented only by emulators |
| 5. host and netplay | the shared SDL 3 host and `src/net` | as VF1-VF3 | small | dirty-page state, about 0.7 MB a frame (section 6) |

## Recommendation

**Go, with conditions.**
1. The code question is answered: the game program is static after one cart load, as VF3's was.
2. The video is measured (section 7a): VF4 does lean on modifier-volume shadows and sorted translucency on
   96-100% of frames, and on Elan lighting with specular for 94% of opaque polygons. So step 4 is the largest
   single piece of work across all four games and should be planned as such, but its feature set is narrow (3
   texture formats, no palettes, YUV, bump or two-volume, one pass).
3. The sound is measured (section 7b): the ARM7 runs about 50,000 instructions per field from 18 KB of code that
   the SH-4 reloads at scene changes, so it stays an interpreter; the DSP runs one program 85% of the time.
4. Rollback is sized (section 6): plan a dirty-page state from the start of step 2, about 173 KB plus 0.7 MB
   of changed pages a frame, about 6 MB for 8 frames of rollback.

## Files

- `tools/ref/flycast-vf4log.patch`, `FLYCAST_COMMIT`: the logging patch (GPL, reference only).
- `tools/ref/retrohost.cpp`: headless frontend (ours).
- `tools/ref/gen_scripts.py`: the 25 input scripts, with fixed seeds; `runall.sh` runs them 8 at a time.
- `tools/ref/runstate.sh`, `statemerge.py`: save-state deltas per frame (`retrohost --state-diff`).
- `tools/ref/covmerge.py`, `vidmerge.py`, `sndmerge.py`: merge the logs into the tables above
  (`docs/vf4-step0-runs.md`, `docs/vf4-step0-video.md`, `docs/vf4-step0-sound.md`).
- Not yet done: a synthetic SH-4 self-test of the hooks, as VF3 had. The real runs exercise each hook (BIOS copy,
  cart load over old code, test-mode loads, interrupts), but a test of our own would make it independent of the game.
