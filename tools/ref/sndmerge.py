#!/usr/bin/env python3
"""Merge vf4snd's logs from many runs into the sound tables of the step 0 report.

Usage: sndmerge.py RUNDIR...      (each RUNDIR has out/sndcode.txt, sndsmc.txt, sndframes.txt, snd.txt)

The logs are written by vf4snd.cpp in the logging patch; they hold sound RAM addresses and
counts only. Field = one vblank (the logs call it a frame).
"""
import collections
import os
import sys

FORMAT = ["PCM16", "PCM8", "ADPCM", "noise"]


# AICA register areas, seen from the ARM7 (offsets in its 0x800000 register window).
AREAS = [(0x2000, 0x2048, "DSP output levels"), (0x2048, 0x2800, "0x2048-0x27ff"),
         (0x2800, 0x2C00, None), (0x2C00, 0x2D00, "ARM reset 0x2c00"), (0x2D00, 0x2E00, None),
         (0x3000, 0x3200, "DSP COEF"), (0x3200, 0x3400, "DSP MADRS"), (0x3400, 0x3C00, "DSP MPRO"),
         (0x4000, 0x4400, "DSP TEMP"), (0x4400, 0x4500, "DSP MEMS"), (0x4500, 0x4580, "DSP MIXS"),
         (0x4580, 0x45C0, "DSP EFREG"), (0x45C0, 0x45C8, "DSP EXTS")]


def area(value):
    """Fold DSP and other block registers into one row each; keep common registers apart."""
    if value.startswith("chan+"):
        return value
    a = int(value, 16)
    for lo, hi, label in AREAS:
        if lo <= a < hi:
            return label or value
    return f"{a & ~0xFF:04x} page"


def name(key, value):
    if key == "key.format":
        return FORMAT[int(value)]
    if key == "arm.cond":
        return ["eq", "ne", "cs", "cc", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le",
                "always", "never"][int(value)]
    if key == "dsp.program":
        return value[:8]
    return value


def pct(a, b):
    return 100.0 * a / max(1, b)


def main(dirs):
    code = {}                      # addr -> (count, first frame min)
    perRun = []
    smc = collections.Counter()
    smcRuns = collections.defaultdict(set)
    smcFrames = collections.defaultdict(list)
    fields = 0
    instr = []
    fiq = []
    maxch = collections.Counter()
    keyons = 0
    samples = dsp = armOnFields = 0
    items = collections.Counter()
    nframes = collections.Counter()
    used = 0
    for d in dirs:
        o = os.path.join(d, "out")
        if not os.path.exists(os.path.join(o, "sndframes.txt")):
            continue
        used += 1
        run = set()
        with open(os.path.join(o, "sndcode.txt")) as f:
            for line in f:
                if line.startswith("#"):
                    continue
                a, c, fr = line.split()
                a, c, fr = int(a, 16), int(c), int(fr)
                old = code.get(a, (0, fr))
                code[a] = (old[0] + c, min(old[1], fr))
                run.add(a)
        perRun.append((os.path.basename(d.rstrip("/")), run))
        with open(os.path.join(o, "sndsmc.txt")) as f:
            for line in f:
                if line.startswith("#"):
                    continue
                a, fr, how = line.split()
                smc[how] += 1
                smcRuns[how].add(d)
                smcFrames[how].append((int(fr), int(a, 16)))
        with open(os.path.join(o, "sndframes.txt")) as f:
            for line in f:
                if line.startswith("#"):
                    continue
                fr, ins, fq, smp, mc, ko, ds, on = (int(x) for x in line.split())
                fields += 1
                if on:
                    armOnFields += 1
                    instr.append(ins)
                    fiq.append(fq)
                maxch[mc] += 1
                keyons += ko
                samples += smp
                dsp += ds
        with open(os.path.join(o, "snd.txt")) as f:
            for line in f:
                if line.startswith("#"):
                    continue
                k, i, n = line.rsplit(None, 2)
                items[k] += int(i)
                nframes[k] += int(n)

    print(f"{used} runs, {fields:,} fields, {samples:,} output samples "
          f"({samples / max(1, fields):.1f} per field)\n")

    print("## ARM7 code\n")
    words = len(code)
    late = sum(1 for a, (c, fr) in code.items() if fr > 2000)
    print(f"- {words:,} sound RAM words ran as ARM7 code ({words * 4:,} bytes), "
          f"from {min(code) if code else 0:#08x} to {max(code) if code else 0:#08x}.")
    print(f"- Words first run after field 2,000: {late:,}.")
    common = set.intersection(*(r for _, r in perRun)) if perRun else set()
    print(f"- Words run in every run: {len(common):,}; the smallest run covered "
          f"{min(len(r) for _, r in perRun) if perRun else 0:,}, the largest {max(len(r) for _, r in perRun) if perRun else 0:,}.")
    print(f"- Code changes: {dict(smc)} (events, after de-duplication by address and value), "
          f"in {len(smcRuns['store'] | smcRuns['rerun'])} runs.")
    for how in smcFrames:
        fr = sorted(smcFrames[how])
        if fr:
            print(f"  - {how}: first at field {fr[0][0]:,}, last at field {fr[-1][0]:,}; "
                  f"{len(set(a for _, a in fr)):,} distinct words, "
                  f"{len(set(f for f, _ in fr)):,} distinct fields")
    print()

    print("## ARM7 load\n")
    if instr:
        s = sorted(instr)
        print(f"- Fields with the ARM7 out of reset: {armOnFields:,} of {fields:,}.")
        print(f"- ARM7 instructions per field: mean {sum(s) / len(s):,.0f}, median {s[len(s) // 2]:,}, "
              f"99th percentile {s[int(len(s) * 0.99)]:,}, max {s[-1]:,}.")
        print(f"- FIQs per field: mean {sum(fiq) / len(fiq):.1f}, max {max(fiq)}.")
    print(f"- Samples with the DSP running: {pct(dsp, samples):.1f}%.")
    print(f"- Key-ons: {keyons:,} ({keyons / max(1, fields):.2f} per field).")
    print("- Most channels playing at once in a field: " + "; ".join(
        f"{k}: {pct(v, fields):.1f}%" for k, v in sorted(maxch.items()) if v) + "\n")

    print("## Counts (items, fields seen)\n")
    groups = collections.defaultdict(list)
    for k in items:
        if "=" in k:
            base, value = k.split("=", 1)
            if base in ("arm.read", "arm.write"):
                value = area(value)
            groups[base].append((value, k))
        else:
            groups[k].append((None, k))
    for base in sorted(groups):
        rows = groups[base]
        if rows[0][0] is None:
            k = rows[0][1]
            print(f"- `{base}`: {items[k]:,} in all, in {nframes[k]:,} fields")
            continue
        folded = collections.OrderedDict()
        for v, k in rows:
            a, b = folded.get(v, (0, 0))
            folded[v] = (a + items[k], max(b, nframes[k]))
        total = sum(a for a, _ in folded.values())
        parts = sorted(folded.items(), key=lambda r: -r[1][0])
        more = f" ... {len(parts)} distinct values" if len(parts) > 12 else ""
        # Fields seen is the most for any one key folded into the row, so a lower bound.
        print(f"- `{base}`{more}: " + "; ".join(
            f"{name(base, v)} {pct(n, total):.1f}% ({fr:,} fields)" for v, (n, fr) in parts[:12]))


if __name__ == "__main__":
    main(sys.argv[1:])
