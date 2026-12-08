# Step 2: a NAOMI 2 core and an SH-4 interpreter, checked field by field

Status (2026-11-15): the core matches the reference on **all 3,000 fields of the attract run (50 minutes of game
time, 14.8 G instructions)**: every SH-4 register, the scheduler clock and countdown, and hashes of main, sound,
Elan and video RAM, every field. That covers the BIOS, the game's start-up, Maple with the JVS board and the card
readers, the EEPROM, the SRAM, the store queues, the TA and the Elan as far as the CPU sees them, the cart's DMA,
the ARM7 and the whole AICA (channels, DSP, timers, interrupts). Next: longer and scripted runs (fighters,
versus, test menu), then the recompiler (step 3).

## Goal

As VF3's step 2: our own SH-4 interpreter and the NAOMI 2 board, limited to what VF4 Evolution touches
(`docs/vf4-step0.md` section 7), identical to the reference on every field of every scripted run: every SH-4
register, the scheduler's clock and a hash of main, sound, Elan and video RAM. All code is ours (MIT); Flycast is
read as documentation of the hardware and of its own timing, and none of its code is in this repo. Where the
reference differs from a real SH-4 or board, the core follows the reference and marks the place `Reference:`.

## The reference for lockstep

- Flycast 3a5267a with `tools/ref/flycast-vf4log.patch`, which also sets the interpreter's `CPU_RATIO` to 1.
  Flycast's default is 8: its interpreter charges every instruction 8 times its issue cycles, so the game gets an
  eighth of the SH-4. That starves VF4 (step 0's logged runs capped at 836 K instructions a field; at the real
  clock it runs 3.16 M on average, 7.30 M at most, and the attract keeps the arcade's pace). A lockstep
  reference has to run the game at its real speed, as VF3's did.
- The `build-snd` core (ARM7 interpreter, so the sound
  CPU's timing is an interpreter's too), driven by `retrohost`.
- Options: `reicast_region=Europe`, `reicast_enable_dsp=enabled`, `reicast_vblank_pacing=enabled`,
  `reicast_allow_service_buttons=enabled`. With vblank pacing the CPU stops at every vblank, so one `retro_run`
  is exactly one field (1,200 calls gave 1,200 fields) and inputs change at a fixed point: the vblank.
- `VF4STATE_DUMP=FILE`: 128 u32 words a field (layout in `vf4log.cpp`, `vf4state::field`). Two runs of 1,200
  fields are byte-identical.
- `VF4TRACE=FILE:FROM:COUNT`: 8 words per instruction (index, PC, opcode, cycle counter, scheduler countdown, SR,
  a hash of R0-R15), to find the first instruction where the core differs.
- `VF4OPS=FILE`: the reference's issue cycles, unit, memory-op flag and FP flag for all 65,536 opcodes; a test
  oracle for our decoder's timing table, kept outside the repo.

## The reference's timing model (what the core must reproduce)

From reading Flycast's interpreter (`sh4_interpreter.cpp`, `sh4_cycles.cpp`, `sh4_sched.cpp`):

- The CPU runs in slices of 448 cycles. Each instruction subtracts its cost from a counter; when the counter is
  0 or less, the slice ends: the counter gets 448 added (any overrun carries over), the scheduler's clock moves on
  by exactly 448, due device events run, then pending interrupts are taken. Interrupts and device events happen
  only at slice ends.
- An instruction's cost: its issue cycles, unless it can pair with the instruction before (different units, or
  both MT, and neither CO), in which case 0 and the next one cannot pair. Reference: the first three memory
  instructions after a reset cost 2 more each; the count is never reset again, so every later one costs nothing
  extra.
- Exceptions cost 5 more cycles. `sleep` runs slice ends until an interrupt is taken (up to 1,000).
- The scheduler keeps one countdown to the next device event (`sh4_sched_next`), 32-bit device clocks, and
  re-requests with jitter correction (`re_sch - jitter`).
- Reference: at each vblank the frontend stops the CPU, which sets the counter to 0. The next `retro_run` then
  runs one instruction, and the slice ends there (the scheduler still moves on by 448). The core reproduces this
  in its lockstep mode.
- No cache model and no MMU (step 0: the MMU was never on).

## Found so far

- Reference: costs are issue cycles times `CPU_RATIO` (now 1); an exception adds 5 times it.
- Reference: `mov #imm` is in the EX group (the manual has MT); `ldc`/`ldc.l` to SGR exist; opcode 0000 is a nop.
  `tools/opcheck` checks all of our timing facts against the reference's (0 of 65,536 differ).
- Reference: DMTE1's INTEVT code is 0x680 (the manual has 0x660); REF_ROVI takes its level from IPRA; the IRL
  lines have fixed levels (IRL 9: 6, IRL 11: 4, IRL 13: 2).
- Reference: an `rte` delay slot runs with SR = SSR but the old register bank; the bank switch and an interrupt
  check follow it. Writing SR (`ldc`, `ldc.l`) checks for interrupts at once, mid-slice.
- Reference: a branch's delay slot is counted (and traced) before the branch itself, which matters for pairing.
- Reference: floating point uses the host's float and double with ARM64's default-NaN mode on, flush-to-zero for
  FPSCR.DN and round-to-zero for RM=1; `fmac` is fused (`std::fma`); FTRV and FIPR sum exact double products, so
  fusing them changes nothing. `ftrc` saturates and turns results above 0x7FFFFF80 into 0x7FFFFFFF.
- The scheduler already has events at power-on: the first is 4,535 cycles away, one AICA sample (200 MHz / 44.1 kHz).
  Its list holds 17 slots in a fixed order (disc swap, render end, SPG, Elan, RTC second, AICA, GD-ROM, NAOMI DMA,
  Maple, AICA DMA, modem, SCIF, SCIF break, TMU 0-2, one more); ties go to the earlier slot. `src/naomi2/sched.cpp`
  keeps the same list, so events fire at the same slice ends in the same order.
- Reference: register files answer only their own access size (others read 0, writes dropped); system bus
  registers are 32-bit whatever the access size; video core registers are 32-bit only.
- Reference: the address map is decided by the top byte (sh4_mem.cpp): the on-chip RAM answers at 0x7C-0x7F, area 5
  reads 0, unmapped pages read 0. `Board::read` follows it page by page.
- The reference starts some state from the host: the AICA's real-time clock from `time()`, the EEPROM and SRAM from
  Flycast's built-in per-game images, the ID chips from built-in data, and the M1 cart's Actel ID from uninitialised
  memory. The patch now fixes all of these for lockstep runs: the clock starts at 1970-01-01 00:00 (as Flycast's
  own netplay does), the EEPROM and the two X76F100 ID chips come from the player's naomi2.zip (`main_eeprom.bin`,
  `x76f100_eeprom.bin`), the SRAM starts blank, and the Actel ID is 0. The port does the same, so both sides start
  from the same machine state with no data of Flycast's in this repo. The game still boots into its attract.
- Reference: the game's ID in the cart header is "VF4 EVOLUTION JAPAN", so the reference connects card
  reader/writers on Maple buses 1 and 2 as well as the JVS bridge on bus 0; no card is ever inserted.
- Reference: at start-up Flycast rewrites the EEPROM from the ROM header (game ID, orientation, players) and can
  force free play. For lockstep the patch turns that off, so the EEPROM starts exactly as the player's
  main_eeprom.bin and the BIOS sets it up for the game, as on a cabinet: the attract then shows INSERT COIN(S).
- Reference: both store queues go to the area QACR0 names (QACR1 is never read). VF4 points them at area 2 (Elan
  RAM) and area 4 (the TA).
- Reference: the Elan runs a command as soon as word 7 of its command port is written, and the commands it links
  to in Elan RAM at once; a texture DMA copies at once and sets the DMA-done bit 512 cycles later; "register wait"
  commands raise the list-end interrupt they name, on both video chips. Plain TA data in between goes to the TA's
  polygon parser, whose state carries over from one command to the next (`src/naomi2/ta.cpp` walks it for size).
- Reference: STARTRENDER renders at once and raises the three render-done interrupts 1,500,000 cycles later on
  NAOMI 2 (4,096 when no TA context matches the region array). TA_LIST_INIT points each tile's first object
  pointer block at the object list in video RAM, which shows in the video RAM hash.
- The sound CPU (`src/arm7`): an ARM7 interpreter of our own with the reference's timing: 6 ticks per instruction
  (also when its condition fails), plus 1 for a shift by register, 2-5 for a multiply by the size of the multiplier
  (3-6 with accumulate), 4 for a load and 3 for a store, 2 + 2 per register for a block transfer (3 for the PC), 3
  for a branch or SWI, 2 more for a word load to the PC. It runs 512 ticks for every sample, then the
  AICA's timers step and one sample is made (every 4,535 SH-4 cycles). Reference: LDRH and STRH are undefined
  instructions (LDRSB and LDRSH work); a rotate by a register holding 0 takes the carry from bit 31; SWI and
  undefined instructions save the address after the instruction plus 4; a block store with write-back writes the
  base back after the first register. `tools/armcheck` compares the whole register file, the ticks and every
  memory write with the reference's own instruction code on random instructions (3,000,000: 0 differ). The
  harness that runs the reference's code lives outside the repo (`~/vf4-ref/armoracle`), since that code is GPL.
- `VF4ARMTRACE=FILE:FROM:COUNT` (in the reference patch) traces the ARM7 like `VF4TRACE` does the SH-4 (index, PC,
  opcode, tick counter, a hash of R0-R15, flags, mode); `vf4run --armtrace FILE` compares against it.
- Reference: the count of memory instructions behind "the first three cost 2 more" is a signed 32-bit int that is
  never reset. After 2^31 memory instructions (instruction 5,291,237,396, field 1091 of the attract) it wraps, and
  from then on every memory instruction costs 2 more for the next 2^31. The reference's compiler tests the count
  before the increment, so the first wrapped one is not charged. The dump's word 85 now holds the count.
- Reference: `fsca` reads a table of the real SH-4's results (Flycast's `fsca-table.h`, 32,768 values). That table
  is not ours to ship: by default the port computes the sines (54% of them bit-identical, the rest within 2,011
  ulps). For the lockstep checks `VF4_FSCA=FILE` loads a copy made on this machine from the reference's source,
  kept outside the repo (`~/vf4-ref/fsca.bin`). VF4's attract first runs `fsca` at field 1155. Decided
  2026-11-15: builds ship with computed sines only; the table stays a local, lockstep-only file.
- The NAOMI DMA (G1, cart to memory): 1 KB per step, 10 cycles a byte, then the GD-DMA-end interrupt. First used
  at field 679.
- Scripted runs need a coin: the lockstep reference starts from the player's own EEPROM, which has no free play
  (step 0's scripts assumed free play, so their "fighter" runs stayed in the attract; checked on the reference's
  own pictures). `tools/scripts/coin-akira.txt` inserts a coin at field 700; with it, a coin-in, the select screen
  and a fight (Akira against Sarah) match the reference for all 4,800 fields, and two-player versus with coins
  (`tools/scripts/coin-versus.txt`, random play from both sides) for all 13,300. `vf4run --script FILE` replays the
  same scripts as retrohost (field n gets the inputs of retro_run n).
- Speed (M1, PGO build, `make pgo`): the core runs a fight field in 10-11 ms and a boot field in about 15 ms; the
  per-field state check adds the hashing of 88 MB of RAM.
- Ported from permissively licensed code, licence lines kept: the M1 cart's decompression (MAME `naomim1.cpp`,
  BSD-3-Clause, Olivier Galibert) and the X76F100 ID chip (MAME `x76f100.cpp`, BSD-3-Clause, smf). Reference: its
  X76F100 accepts every password, has no retry counter, swaps the change-password copy, and ignores an SDA change in
  the same register write as an SCL change; the port does the same.

## Tools

- `tools/vf4run`: boots the board from the player's zips; `--trace REF/trace.bin --io REF/io.bin` stops at the
  first instruction that differs from the reference's and shows the reference's device accesses around it.
  `--ignore-sched` leaves the scheduler countdown out while the device events are being built.
- `tools/vf4run --state REF/state.bin`: the per-field check (the first field that differs, word by word);
  `--fields N` stops after N fields and still checks them. Then
  `tools/ref/lockref.sh RUN FIELDS "" FROM COUNT` records an instruction trace of just that stretch, and
  `vf4run --trace RUN/trace.bin --io RUN/io.bin` finds the instruction.
- `tools/opcheck`: our decoder's timing facts against the reference's (`VF4OPS`).
- `tools/ref/lockref.sh`: records a lockstep reference run (options, the player's EEPROM and ID-chip files, the dump).
  `SHOT_EVERY=N` sets how often it saves a picture (600 by default).
- `tools/vf4shot`: draws frames with the CPU renderer. `--every K` saves a picture every K fields, `--all` draws
  every frame, `--widescreen`, `--scale S` (drawing at S times 640 x 480), `--video PREFIX --from F` writes every
  field from F as raw RGB and the sound as raw 16-bit stereo 44.1 kHz (for ffmpeg), `--dump FILE` keeps the last
  few renders (registers, the TA and Elan streams, video RAM) for `vf4frame`.
- `tools/vf4frame FILE OUT.ppm`: draws a `--dump` again without running the game, for work on the renderer;
  `VF4_PICK=x,y` lists the triangles over a pixel.

## Plan

1. **Reference tools** (done): the dump, the trace, the opcode oracle; first fields of boot recorded.
2. **SH-4 interpreter** (`src/sh4`): decoding, the integer and system instructions, the FPU in all modes,
   exceptions and interrupts, the timing model above. Checked first against the opcode oracle (timing), then
   by the instruction trace from power-on.
3. **The board** (`src/naomi2`), in the order the boot touches it: the memory map, BIOS and flash, the SH-4's
   on-chip modules (TMU, INTC, DMAC, CCN, BSC, RTC, store queues), Holly (system bus, interrupts, G1/G2 DMA),
   the PowerVR2 registers and SPG timing (vblank), Maple and the JVS I/O board, the NAOMI cart (M2 for
   vf4evoct), the Elan's registers and DMA, AICA registers and timers, and the ARM7 (interpreted) with sound
   RAM. Video output is not drawn yet; the TA and Elan keep their state for step 4.
4. **Lockstep over the step 0 scripts**, regenerated in fields: attract, every fighter, versus, the test menu.
   `tools/vf4run` plays the same scripts; `tools/statecmp.py` compares.

## Not in this step

The recompiler (step 3), drawing and sound output (step 4), the SDL host (step 5).
