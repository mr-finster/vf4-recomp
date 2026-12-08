#!/usr/bin/env python3
"""Merge the vf4log outputs of many runs into the step 0 numbers.

Usage: covmerge.py RUNDIR...      (each RUNDIR has out/{code,smc,flow,ops,io,frames}.txt)

Prints markdown tables: coverage per run, code changes after the boot handoff, indirect flow,
speed numbers (instructions and FP per field), FPSCR modes, MMU, and device registers by block.

Boot handoff: the BIOS runs from RAM, then the game is loaded from the cart over it. That load is
one burst of code changes. Changes in a later field are what would stop ahead-of-time recompiling.
"""
import collections
import os
import sys

RAM_LO, RAM_HI = 0x0C000000, 0x10000000


def read(path):
    with open(path) as f:
        for line in f:
            if line.startswith("#") or not line.strip():
                continue
            yield line.split()


def block(addr):
    """Name the device block a (physical) register address belongs to. From the NAOMI/Dreamcast
    memory map; only used to group the log."""
    p = addr & 0x1FFFFFFF
    table = [
        (0x005F6800, 0x005F6900, "Holly system (DMA, interrupts)"),
        (0x005F6C00, 0x005F6D00, "Maple (JVS I/O)"),
        (0x005F7000, 0x005F7100, "NAOMI cart / GD"),
        (0x005F7400, 0x005F7500, "G1 (BIOS/flash)"),
        (0x005F7800, 0x005F7900, "G2 (AICA, modem)"),
        (0x005F7C00, 0x005F7D00, "PVR DMA / control"),
        (0x005F8000, 0x005FA000, "PowerVR2 CLX2 registers"),
        (0x00600000, 0x00700000, "modem / NAOMI board"),
        (0x00700000, 0x00710000, "AICA registers"),
        (0x00710000, 0x00720000, "AICA RTC"),
        (0x00800000, 0x01000000, "AICA sound RAM"),
        (0x01000000, 0x02000000, "NAOMI 2 Elan / G2 ext"),
        (0x00000000, 0x00200000, "BIOS ROM"),
        (0x00200000, 0x00400000, "flash / SRAM"),
        (0x04000000, 0x08000000, "video RAM (64 KB groups)"),
        (0x08000000, 0x0C000000, "area 2 (NAOMI 2: Elan RAM/regs)"),
        (0x10000000, 0x14000000, "TA FIFO / texture path (64 KB groups)"),
        (0x14000000, 0x18000000, "area 5 (cart / G2 ext)"),
    ]
    if addr >= 0xE0000000:
        if addr >= 0xFF000000 or (0x1F000000 <= p < 0x20000000):
            return "SH-4 on-chip registers"
        return "SH-4 store queues / P4"
    if 0x1F000000 <= p < 0x20000000:
        return "SH-4 on-chip registers"
    for lo, hi, name in table:
        if lo <= p < hi:
            return name
    return f"other {p >> 24:02x}xxxxxx"


def main(dirs):
    runs = []
    for d in dirs:
        o = os.path.join(d, "out")
        if not os.path.exists(os.path.join(o, "code.txt")):
            print(f"skip {d}: no logs", file=sys.stderr)
            continue
        runs.append((os.path.basename(d.rstrip("/")), o))

    # ---- coverage
    seen_all = set()
    game_all = set()
    print("## Coverage\n")
    print("| run | fields | RAM halfwords run | BIOS ROM | other | new RAM vs earlier runs |")
    print("|---|---:|---:|---:|---:|---:|")
    handoff = {}
    for name, o in runs:
        ram, rom, other = set(), 0, 0
        for a, cnt, ff in read(os.path.join(o, "code.txt")):
            addr = int(a, 16)
            if ff == "other":
                other += 1
            elif RAM_LO <= addr < RAM_HI:
                ram.add(addr)
            else:
                rom += 1
        # Boot handoff: the field with the most code changes (the cart load over the BIOS).
        per_field = collections.Counter(int(f) for _, f, _ in read(os.path.join(o, "smc.txt")))
        handoff[name] = max(per_field, key=per_field.get) if per_field else 0
        for a, cnt, ff in read(os.path.join(o, "code.txt")):
            if ff != "other" and int(ff) > handoff[name] and RAM_LO <= int(a, 16) < RAM_HI:
                game_all.add(int(a, 16))
        fields = sum(1 for _ in read(os.path.join(o, "frames.txt")))
        new = len(ram - seen_all)
        seen_all |= ram
        print(f"| {name} | {fields} | {len(ram)} | {rom} | {other} | {new} |")
    print(f"| **all** | | **{len(seen_all)}** | | | |\n")
    print(f"Halfwords first run after the boot handoff (game code that is not over BIOS code): "
          f"{len(game_all)}\n")

    # ---- code changes after the handoff
    print("## Code changes after the boot handoff\n")
    print("| run | handoff field | changes in handoff burst | changes later | later, by 64 KB area |")
    print("|---|---:|---:|---:|---|")
    later_all = collections.Counter()
    for name, o in runs:
        h = handoff[name]
        burst = later = 0
        areas = collections.Counter()
        for a, f, how in read(os.path.join(o, "smc.txt")):
            f = int(f)
            if f <= h + 60:          # the cart load spans a few fields
                burst += 1
            else:
                later += 1
                areas[a[:4] + "xxxx"] += 1
                later_all[a] += 1
        top = ", ".join(f"{k} {v}" for k, v in areas.most_common(4))
        print(f"| {name} | {h} | {burst} | {later} | {top} |")
    print(f"\nDistinct addresses changed after the handoff, all runs: {len(later_all)}\n")

    # ---- indirect flow
    print("## Indirect flow\n")
    kinds = collections.defaultdict(lambda: [set(), set(), 0])
    for name, o in runs:
        for fr, to, kind, cnt in read(os.path.join(o, "flow.txt")):
            k = kinds[kind]
            k[0].add((fr, to)); k[1].add(to); k[2] += int(cnt)
    print("| kind | edges | targets | times |")
    print("|---|---:|---:|---:|")
    for kind, (edges, targets, times) in sorted(kinds.items()):
        print(f"| {kind} | {len(edges)} | {len(targets)} | {times:,} |")
    asyncs = collections.Counter()
    for name, o in runs:
        for fr, to, kind, cnt in read(os.path.join(o, "flow.txt")):
            if kind == "async":
                asyncs[to] += int(cnt)
    print("\nMost-entered asynchronous targets (interrupt/exception entry points):",
          ", ".join(f"{k} ({v:,})" for k, v in asyncs.most_common(6)), "\n")

    # ---- speed
    print("## Instructions per field (after the handoff + 600 fields)\n")
    print("| run | fields | mean instr | max instr | mean FP | FP share | MMU fields |")
    print("|---|---:|---:|---:|---:|---:|---:|")
    allmax = 0
    for name, o in runs:
        rows = [r for r in read(os.path.join(o, "frames.txt")) if int(r[0]) > handoff[name] + 600]
        if not rows:
            continue
        ins = [int(r[1]) for r in rows]
        fp = [int(r[2]) for r in rows]
        mmu = sum(int(r[5]) for r in rows)
        allmax = max(allmax, max(ins))
        print(f"| {name} | {len(rows)} | {sum(ins)/len(ins):,.0f} | {max(ins):,} | "
              f"{sum(fp)/len(fp):,.0f} | {100*sum(fp)/max(1,sum(ins)):.1f}% | {mmu} |")
    print(f"\nWorst field in any run: {allmax:,} instructions\n")

    # ---- ops and FP modes
    forms = collections.Counter()
    fpforms = set()
    modes = collections.Counter()
    for name, o in runs:
        with open(os.path.join(o, "ops.txt")) as f:
            for line in f:
                if line.startswith("mode "):
                    parts = line.split()
                    modes[" ".join(parts[1:4])] += int(parts[4])
                elif not line.startswith("#"):
                    cnt, fp, form = line.rstrip("\n").split(" ", 2)
                    forms[form] += int(cnt)
                    if fp == "1":
                        fpforms.add(form)
    total = sum(forms.values())
    print("## Opcode forms\n")
    print(f"{len(forms)} forms run, {len(fpforms)} of them FP. Top 25:\n")
    print("| count | share | FP | form |")
    print("|---:|---:|:-:|---|")
    for form, cnt in forms.most_common(25):
        print(f"| {cnt:,} | {100*cnt/total:.2f}% | {'y' if form in fpforms else ''} | `{form}` |")
    print("\nFP-specific forms run (FSCA, FSRRA, FTRV, FIPR and friends):",
          ", ".join(f"`{f}` {forms[f]:,}" for f in sorted(fpforms)
                    if any(k in f for k in ("fsca", "fsrra", "ftrv", "fipr", "fsqrt", "fdiv", "frchg", "fschg", "fcnvds", "fcnvsd"))), "\n")
    print("FP ops by FPSCR mode:", ", ".join(f"{k}: {v:,}" for k, v in sorted(modes.items())), "\n")

    # ---- device registers
    print("## Device access by block (all runs)\n")
    blocks = collections.defaultdict(lambda: [set(), 0, 0])
    for name, o in runs:
        for a, sz, r, w, ff, lf, lw in read(os.path.join(o, "io.txt")):
            b = blocks[block(int(a, 16))]
            b[0].add(int(a, 16) & 0x1FFFFFFF if not int(a, 16) >= 0xE0000000 else int(a, 16))
            b[1] += int(r); b[2] += int(w)
    print("| block | addresses | reads | writes |")
    print("|---|---:|---:|---:|")
    for name, (addrs, r, w) in sorted(blocks.items(), key=lambda kv: -(kv[1][1] + kv[1][2])):
        print(f"| {name} | {len(addrs):,} | {r:,} | {w:,} |")


if __name__ == "__main__":
    main(sys.argv[1:])
