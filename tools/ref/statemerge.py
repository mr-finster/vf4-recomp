#!/usr/bin/env python3
"""Merge retrohost --state-diff logs into the rollback-sizing table of the step 0 report.

Usage: statemerge.py [--from N] RUNDIR...     (each RUNDIR has statediff.txt)

Each statediff.txt line is one retro_run call (one input poll, the unit rollback works in): how many
4 KB pages of sound RAM, video RAM, Elan RAM and main RAM changed since the call before, and how many
bytes of the rest of the state. --from skips the first N calls of each run (boot and cart load).
"""
import sys

REGIONS = ["ARAM", "VRAM", "ELANRAM", "RAM"]
WINDOW = 8   # rollback depth in frames that the "8-frame" columns assume


def stats(xs):
    if not xs:
        return "n/a"
    s = sorted(xs)
    return (f"mean {sum(s) / len(s):,.1f}, median {s[len(s) // 2]:,}, 99th pct {s[int(len(s) * 0.99)]:,}, "
            f"max {s[-1]:,}")


def main(args):
    start = 0
    if args and args[0] == "--from":
        start = int(args[1])
        args = args[2:]
    per = {r: [] for r in REGIONS}
    other, total_kb, window_kb, save_ms = [], [], [], []
    header = None
    runs = 0
    for d in args:
        try:
            lines = open(f"{d}/statediff.txt").read().splitlines()
        except OSError:
            continue
        runs += 1
        header = header or lines[0]
        recent = []
        for line in lines[2:]:
            f = line.split()
            frame = int(f[0])
            pages = [int(x) for x in f[1:5]]
            ob, ms = int(f[5]), float(f[6])
            # A frame's delta: changed pages, plus the small rest of the state kept whole.
            kb = sum(pages) * 4
            recent = (recent + [kb])[-WINDOW:]
            if frame < start:
                continue
            for r, p in zip(REGIONS, pages):
                per[r].append(p)
            other.append(ob)
            total_kb.append(kb)
            window_kb.append(sum(recent))
            save_ms.append(ms)
    print(f"{runs} runs, {len(total_kb):,} frames (retro_run calls) from call {start:,}\n")
    print(f"State layout: `{header}`\n")
    for r in REGIONS:
        print(f"- {r} pages changed per frame: {stats(per[r])}")
    print(f"- other bytes changed per frame: {stats(other)}")
    print(f"- changed pages per frame, all four memories, KB: {stats(total_kb)}")
    print(f"- sum over the last {WINDOW} frames, KB (an upper bound on one {WINDOW}-frame rollback): {stats(window_kb)}")
    print(f"- full save time, ms: {stats([round(x, 2) for x in save_ms])}")


if __name__ == "__main__":
    main(sys.argv[1:])
