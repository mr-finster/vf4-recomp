# Step 3, first part: the SH-4 recompiler

Status (2026-11-15): the game's program is compiled to native code (ARM64 or x86-64, with SLJIT) while it runs,
from the player's own cart, and runs identical to the interpreter, and so to the reference build, on every field
checked so far (below). The interpreter stays as the fallback (the BIOS, test mode, code without a label) and as
the reference for checking. It follows VF3's recompiler (`vf3-recomp/src/rec`), mr-finster's own code, in shape.

## How it works (`src/rec`)

- **Finding the code.** The game program never changes once loaded (step 0, section 4). At start-up nothing is
  compiled; the recompiler walks RAM from the address map, `src/rec/vf4_map.cpp`: 14,583 addresses, the
  targets of `jsr`, `jmp`, `braf`, `bsrf` and `rts`, the places `rte` returns to, and the exception entry
  (VBR+0x600), last seen at or after field 1,100 in four coverage runs (attract 6,000 fields, the Akira fight
  4,800, versus 13,300, arcade 26,000). The map is made by `tools/recomp/mkmap.py` from `vf4run --map` runs and
  holds addresses only. The walk follows the direct flow (bra, bsr, bt, bf and their /s forms, delay slots) and
  stops at data (an opcode the decoder doesn't know). It finds 180,995 instructions.
- **When.** The code is compiled from RAM as it is when RAM under the map has been quiet for 30 M instructions
  (about ten fields) and the CPU is at a seed: once early in the boot, then again after each change (the BIOS
  loads the game over its own RAM programs), six builds in a coin-in and fight, about 100 ms each. Native code
  is always a translation of the bytes RAM holds: every writer of main RAM reports (the CPU's stores, the bus,
  the store queues, the cart's DMA, Maple), and a write that changes a compiled instruction hands the CPU to the
  interpreter until RAM is quiet again.
- **The boot.** The BIOS copies the game over its own RAM programs, so builds come and go during the boot. While
  off, the recompiler walks the map again every 30 M instructions (at a seed) and builds once two walks in a row find
  the same code; writes to RAM the last build compiled but the program no longer reaches don't hold it back. Builds
  before 3 G instructions (the boot is done by 3.45 G) also walk the boot's own RAM code: 2,578 seeds last seen before
  field 1,100, kept apart in the map so they never put game data under compiled code later. Instructions interpreted
  in a fight run: 2.53 G to 0.44 G; the first 600 fields 12.8 to 5.2 s of CPU (10 s of real time), 1,200 fields
  16.9 to 7.4 s. The map also has 10,489 more game seeds: code the interpreter ran unmapped after field 1,100 in 19
  scripted runs (`vf4run --unmapped`).
- **Every stage covered** (Final Tuned): the map's runs fought on a few stages only, so the code only some stages run
  (Aquarium's above all) ran on the interpreter: a versus on Aquarium spent more time in the interpreter than in
  the game's busiest routine. `vf4run --map` with `VF4_STAGE=N` on each of the 14 stages (a coin-in versus,
  `tools/scripts/coin-versus.txt`, 6,400 fields) gave 3,883 seeds more (the BIOS's copy areas left out as before);
  Aquarium's versus 21.2 to 18.3 s, the whole state the same on all 14 stages.
  The Evolution maps the same way (14 stages each; the VIP room left out, it draws nothing in a versus): the cart's
  (`vf4_map`) 4,084 seeds more, the disc's (`vf4evo_map`) 4,490. The first VF4's have no stage to set (no
  `vf4_stage_at`). Note for these checks: the game reads the clock (`VF4_CLOCK` pins it in vf4shot); two runs an hour
  apart go different ways without it.
- **Kept builds.** Evolution and Final Tuned swap code in and out of the same RAM: the fight's loading runs one
  program and the fight another. Every swap used to cost about ten fields on the interpreter and a fresh build
  (150-200 ms). The last 2 builds of the game (not the boot's) are now kept (`Rec::keep`, `Rec::recall`; about 70 MB more for each board: the player runs up to three, the game's, Customize's preview and its color swatches'): while the native code is off, RAM is
  checked against them every 3 M instructions (about a field), and one whose every instruction is in RAM as it was
  has the program walked and hashed; the same program as it was built from, and it runs again at once (its wait loops proved
  again: a proof doesn't cover code its round called outside the build). A walk that finds another program waits twice
  as long before the next, up to QUIET, so a kept build whose code is all there but isn't the program isn't walked every field. In
  Customize, a Final Tuned or Evolution item change went from 1.3 s to 0.6 s, and a new fighter or costume from 1.7
  to 1.1 s. Main and video RAM at every Ready, and every picture, were the same as without it (8 looks on Final
  Tuned, 6 on Evolution, 5 on the first VF4's cart, which doesn't swap).
- **Native code.** One piece of SLJIT code with a label at every instruction, so it can be entered wherever an
  interrupt returns. The flow between instructions is native jumps; indirect branches go through the dispatcher,
  a table lookup in the native code itself. The CPU's registers stay in `sh4::State`; the four counters every
  instruction touches (the cycles left in the slice, the last unit for pairing, the memory-instruction count,
  the instructions run) live in host registers while native code runs, written back before anything that may
  look at them (the interpreter's handler, the bus, the wait-loop check, leaving) and read again after.
  Stores to and loads from the store queues (0xE0-0xE3) go straight to the CPU's queue, as the board does.
- **The interpreter's order, exactly.** Every native instruction takes its cycles off the count with the
  interpreter's own rule, inline (issue cycles, pairing by unit, the reference's wrapping count of memory
  instructions), and leaves at the end of the slice where the interpreter's loop does; interrupts and device
  events stay in the interpreter's slice end. A delay slot's cycles count before its branch's and the slice check
  comes after both, as in the interpreter (the slot runs inside the branch there).
  - Native: moves, integer arithmetic, logic, shifts, compares, `tst`, `dt`, multiplies to MACL, loads and stores
    of every addressing mode with a main-RAM fast path (else the bus), PC-relative loads, `mova`, MACH/MACL/PR
    moves, and branches (`bt`, `bf`, `bt/s`, `bf/s`, `bra`, `bsr`, `rts`, `jsr`, `jmp`, `braf`, `bsrf`) with their
    delay slot inline.
  - Native too: `shld`, `shad` and `pref` (a store-queue address calls the bus's store queue); `subc`, `addc` and
    `negc` (10 Dec: in 64 bits on the zero-extended values, the carry or borrow bit 32, the interpreter's T).
  - The FPU, natively (single precision: VF4 never sets PR). Each FPU instruction checks SR.FD (FPU disabled) and,
    where it matters, FPSCR.PR first, and goes to the handler if either is set; the moves (`fmov` in every
    addressing mode, single and paired) pick their SZ form at run time, as SZ changes all the time in the game.
    Arithmetic, compares, `float`, `fneg`, `fabs`, `fldi0/1`, `fsts`, `flds`, `fschg` and the FPUL moves are SLJIT
    float or integer code; the host runs with the FP mode the interpreter sets, so the bits are the
    interpreter's. `ftrc`, `fsqrt`, `fsrra`, `fsca`, `fipr`, `ftrv` and `fmac` call the interpreter's own code, now
    shared functions (`sh4::fpu_*`), so the two can't drift. FPU forms in delay slots too: their guard is
    checked before the branch, and if it fails the whole branch goes to the handler. `frchg` calls the
    interpreter's own FPSCR write (`Cpu::set_fpscr`: the banks swapped, the host FP mode set), about 1,600 a field.
  - Everything else (`div1`, `rte`, `ldc`/`stc` SR, `trapa`, ...) calls the interpreter's own
    handler (`Cpu::step_handler`), which counts its cycles and raises its exceptions; the native code then goes
    on at PC. In a fight that is 29 M instructions out of about 7 G (`VF4_REC_PROFILE=1` lists them).
- **Wait loops.** 44% of the game's instructions are two wait loops (`0x0C10D192`, 22 instructions a round,
  reading RAM and calling an empty function; `0x0C0E87B2`, polling the Maple DMA status). Every short backward
  conditional branch's target gets a check (`Rec::spin`): one round runs on the interpreter with every load and
  store watched; if it comes back to its head with every register and flag as before, every store writing the
  value already there, and loads only from main RAM or the Maple DMA status (which changes only at a DMA's
  end, a slice-end event), then within this slice every round will repeat it exactly (interrupts and device
  events come only at slice ends). So the whole rounds that can't reach the end of the slice are skipped, their
  cycles, instructions and memory instructions counted; the last, partial round runs. The memory-instruction
  count's charge (below 3, or wrapped) must be the same for the measured round and every skipped one. A loop
  whose checks fail 8 more times than 4 times they pass (or a kept proof is used) is left to the native code.
  - A passed check is kept as a proof (the state at the head, every address the round read or wrote and its
    value): while the state and those values are the same, the round must behave the same, so later slices skip
    with no round on the interpreter. Two proofs per loop, one per unit it can arrive with; and a round whose only
    change is that unit (pairing alternating) runs a second round, the two proved together. In a fight: 18 M
    proofs reused, 0.8 M rounds checked on the interpreter, 420 M rounds skipped.
  - **A timer wait** (Final Tuned's at its interrupt flag, `0x0C020C3A`): the loop calls the game's own elapsed-time
    routine, `(int)((float)(start - TCNT0) * scale)`, and leaves after a time-out (`0x3E80`). TCNT0 is a device
    register and the routine loads its scale with an FPU load, so the plain check refused it and it ran natively:
    each round three calls and a device read. On Harbor, Cave and the Shrine (stages 19, 20, 21) the game idles
    there: 116-124 M TCNT0 reads in a 6,400-field versus against 25 M on City, about 0.6 ms a field, in a frame run
    again online too. The loop and the routines it calls are checked instruction for instruction (literal pools
    followed), once per loop; then the check lets TCNT0 reads and the scale's load through and compares the state
    leaving out what a round writes before reading it (r0, r4, r5, FPUL, FR1, FR2). The counter only counts down
    within a slice, and its value at any point of the slice is known without reading it (`Bus::timer_at`), so the
    rounds up to the end of the slice are skipped as before, none past the time-out, and those six registers set
    as the last skipped round would leave them (worked out in the host's float in the SH-4's mode, as the round
    does it). A proof of two rounds (the unit alternating) leaves one whole round to run instead. Checked with
    `VF4SHOT_STATEHASH=50` (the whole state, every 50 fields) on all 14 stages, against `VF4_REC_NOTIMER=1`: all
    identical; TCNT0 reads 85% fewer.
  - **Across slices.** A slice end with no device event due and no interrupt pending does nothing but move the clock
    on: `Cpu::slice_end` adds 448 cycles and the scheduler takes 448 off its countdown. So a skip may run on through
    such slice ends (`Bus::slices_free`: the scheduler's countdown over 448, 64 at most), then passes them as they
    would have been (`slices_pass`): a wait loop skips to the slice its next event falls in, about ten slices at a
    time (the sound chip's sample), instead of once a slice. Only after a skip of at least one round: a wait loop
    reached with the slice already over and nothing skipped is left to the real slice end (passing it regardless
    skipped events: on the Evolution cart the game went another way, 7 G instructions on the interpreter).
    `VF4_REC_NOCROSS=1` turns it off. Whole state every 50 fields the same as with no skips on all 14 stages, and the
    same as the interpreter's (no recompiler) on Final Tuned, the Evolution cart and the Evolution disc.

## Checks

- `vf4run --rec --state REF/state.bin`: the recompiled code against the reference's per-field dump.
  - Coin-in, select and fight (`coin-akira.txt`): all 4,800 fields identical.
  - Two-player versus with coins (`coin-versus.txt`): all 13,300 fields identical.
  - Attract: all 3,000 fields identical.
  - Arcade, coin to later stages (`/tmp/sv/s7.txt` script, 26,000 fields): all identical, with 111 M proofs
    reused, 3.8 M rounds checked and 2.4 G rounds skipped.
  - With the stream capture the renderer needs (`vf4run --capture`, interpreter): 13,300 versus fields
    identical, so drawing doesn't change the machine.
- x86-64 (built with `CXX="clang++ -arch x86_64"`, zstd from `build/deps/mac-x64`, run under Rosetta 2 on the M4
  Max), 2026-11-19: the versus's 13,300, the attract's 3,000 and the coin-in fight's 4,800 fields all identical to
  the reference. What it took: the SH-4's mode in SSE's MXCSR (round to zero, FTZ and DAZ for DN); the two counters
  the native code keeps in saved registers (IC, MO) kept in the state instead where the host has 6 saved registers
  (x86-64 but Windows', which has 8); and ARM64's default NaN, which SSE hasn't: the versus first differed at field
  1090, two NaNs in the fight's work (0x0C42968C, 0x0C429698) that the reference keeps as 0x7FC00000 and SSE made
  0xFFC00000. Every arithmetic result that's a NaN is now made 0x7FC00000 on x86-64 (sh4.cpp's dn(), and a check after
  the native add, sub, mul and div).
- Bisecting: `VF4_REC_HELPERS=1` sends every instruction to the handler; `VF4_REC_SKIP=0123...` sends opcode
  groups (top hex digit); `VF4_REC_NOBRANCH=1` or `VF4_REC_BR=csai` the branch kinds. `VF4_REC_LOG=1` names the
  first writes to compiled code; `VF4_REC_NOFP=1` the FPU; `VF4_REC_NOSPIN=1` turns the wait-loop check off and
  `VF4_REC_NOSKIP=1` checks rounds without skipping any.
- Bugs found this way: a conditional branch's not-taken path fell into its own taken path; an indirect branch's
  target (kept in S2 across the delay slot) was overwritten by a pre-decrement store in the slot, and later the
  same by an `fmov FRm,@-Rn` in the slot; the wait-loop skip under-counted cycles at the memory-instruction
  count's wrap (the measured round straddled it).

## Speed

On an M1 shared with other heavy jobs (load average 11-30, so only ratios count), CPU time per field of the game
part of the Akira run (fields 2,000-4,800), the boot staying on the interpreter:

| | ms a field |
|---|---:|
| interpreter | 27-36 |
| recompiled, first part (integer, memory, branches) | 10.6 |
| + native FPU, wait loops skipped (each slice re-checked on the interpreter) | 10.0 |
| + counters in host registers, proofs kept and reused | 6.2 |
| + store queues direct, dispatcher inline | 5.6 |
| + sound chip's second pass, profile retrained (`make pgo`), three runs | 3.1-4.4 (middle 3.3) |

21 November, the release build (no profile-guided optimization), an M-series Mac alone, the fight's fields
(2,400-7,200 of the Akira run, alternating runs): 2.97 ms a field before, 2.76 ms after (7% less). Three changes:
the store queues' 32-byte flushes to the Elan RAM (the game's command lists, about 50,000 words a field) and main
RAM copied whole, not as eight bus writes; the recompiled stores to the Elan RAM's mirrors inline, as main RAM's;
the wait-loop proofs' memory reads a fixed-size load each (a variable-size copy had been a library call), and the
state compare without the interrupt controller's tables (a function of IPRA-IPRC, which it compares). Lockstep
identical (coin-in 4,800, versus 13,300, attract 3,000; x86-64 under Rosetta coin-in 4,800), save states too.
Left: the sound chip's per-sample work about 15% of a field (the ARM7 0.9 s and the mixing and DSP 1.1 s of a
4,800-field run), the wait-loop checks about 8%.

What's left (a profile of the game part without link-time inlining): the sound chip's per-sample event (the
ARM7 about 18%, the DSP 15%), native code 16%, the wait-loop checks about 11%, the board's writes 10%.

11 Dec, the timing inline: the last unit kept as its number and the units that pay after it (a bit each), so an
instruction's pairing is one bit tested; the slice's end seen as a memory-free instruction's cycles come off, not
compared for after each. Exact (the interpreter's states on 8 game and stage pairs, the reference runs on ARM64 and
x86-64). A versus's CPU time: Final Tuned City -7.1%, Cave -6.4%, the Evolution cart -9.0%. What's left in a fight
is the native code itself (about 80% of the core's time), the sound chip (8%) and the scheduler's events.

12 Dec, a check at every slice end (VF4_SLICE_WRITE / VF4_SLICE_CHECK, Board::sliceEnd: the CPU's state hashed at each
slice end and matched by the clock against the interpreter's run), VF1-VF3's idea. It found the fold ending a slice an
instruction late when a free instruction began with the slice over, and a wait loop's head begun so ending it an
instruction early (in rc1 too): both fixed, 0 of about 110 M slice ends differ on 8 game and stage pairs. A slice
begins over only as the first after the host stops the CPU at a field's end; the interpreter runs one instruction then.
With every path checking, the timing inline's gain timed again (CPU seconds of whole 6,400-field runs, repeated, old
and new within 1% of themselves): Cave -4.3%, Evolution's disc -3.6%, not the 6 to 9% of 11 Dec (those were the
difference of two short runs, noisy by about 5%, and before the paired path's compare). VF4_REC_NOFOLD=1 now times
the same as the fold: what's left of the gain is the one-bit pairing test.

## Next

- The sound chip's event (ARM7 and DSP), still the largest cost. A second pass made it about 21% cheaper in a
  3,500-field run (3.22 to 2.55 s inside `Aica::tick`): the DSP program decoded with which results are read and
  specialised for a program that never loads FRC, Y or ADRS (VF4's), and the ARM7 dispatching from a 4,096-entry
  table. The ARM7 driver has no loop to skip: none of 2.5 M slices comes back to the same state.
- Cheaper wait-loop proof checks (the state compare is 690 bytes).
- A `vf4lock` tool (interpreter and recompiled boards side by side, every slice) for faster bisecting.

A whole arcade run (17 Dec): tools/scripts/arcade-run.txt with VF4_POKE8 and `--unmapped`, added by tools/recomp/addseeds.py; docs/HANDOVER.md has the addresses.
