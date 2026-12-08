#!/usr/bin/env python3
"""Write the input scripts for the VF4 Evolution (vf4evoct) measurement runs.

Usage: gen_scripts.py OUTDIR

Format (read by retrohost): "<first> <last> <p1 buttons> <p2 buttons>" per line, frames inclusive,
counted in retro_run calls (two fields each). Free play is on by default, so START needs no coin.

Timings were found on the reference (runs/explore*, runs/nav-*): "PRESS START" by frame 750;
START at 800 opens the select screen by 900. Select grid: top row of 7 (Akira, Pai, Lau, Wolf,
Jeffry, Kage, Vanessa), bottom row of 8 (Goh, Sarah, Jacky, Shun, Lion, Aoi, Lei-Fei, Brad).
The cursor starts on Goh. Up from Goh does nothing; Right then Up reaches Akira.
"""
import os
import random
import sys

TOP = ["Akira", "Pai", "Lau", "Wolf", "Jeffry", "Kage", "Vanessa"]
BOTTOM = ["Goh", "Sarah", "Jacky", "Shun", "Lion", "Aoi", "Lei-Fei", "Brad"]
FIGHT_FRAMES = 12000          # about 3m20s of play per fighter, like VF3's ~12,800-frame runs
MOVES = ["P", "K", "G", "P,K", "P,G", "K,G", "P,K,G", "U", "D", "L", "R", "D,P", "D,K",
         "R,P", "L,P", "R,K", "U,K", "D,R,P", "L,K", "R,R", "-"]


def tap(lines, frame, button, who=1):
    """Hold for 4 frames then release for 8; returns the next free frame."""
    p1, p2 = (button, "-") if who == 1 else ("-", button)
    lines.append(f"{frame} {frame + 3} {p1} {p2}")
    return frame + 12


def select(lines, name, start=900):
    f = start
    if name in BOTTOM:
        for _ in range(BOTTOM.index(name)):
            f = tap(lines, f, "R")
    else:
        f = tap(lines, f, "R")
        f = tap(lines, f, "U")
        for _ in range(TOP.index(name)):
            f = tap(lines, f, "R")
    return tap(lines, f + 12, "P")


def random_play(lines, rng, first, last, start_every=600):
    """Player 1 presses random moves; START every few seconds continues after a loss."""
    f = first
    while f < last:
        if (f - first) % start_every < 12:
            lines.append(f"{f} {f + 3} START -")
            f += 12
            continue
        hold = rng.randint(2, 12)
        lines.append(f"{f} {f + hold - 1} {rng.choice(MOVES)} -")
        f += hold + rng.randint(0, 6)


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    scripts = {}

    # Attract: no input at all, long enough to loop the demo several times.
    scripts["attract"] = (["# attract: no input"], 30000)

    for i, name in enumerate(TOP + BOTTOM):
        rng = random.Random(1000 + i)            # fixed seed: a run can be repeated exactly
        lines = [f"# fighter {name}", "800 806 START -"]
        end = select(lines, name)
        random_play(lines, rng, end + 200, end + FIGHT_FRAMES)
        scripts[f"fighter{i:02d}-{name}"] = (lines, end + FIGHT_FRAMES + 300)

    # Versus: both players start, both pick (P1 Akira, P2 its default), both press randomly.
    rng = random.Random(77)
    lines = ["# versus", "800 806 START -", "830 836 - START", "900 903 P -", "900 903 - P"]
    f = 1100
    while f < 13000:
        hold = rng.randint(2, 12)
        if (f - 1100) % 900 < 12:
            lines.append(f"{f} {f + 3} START START")
            f += 12
            continue
        lines.append(f"{f} {f + hold - 1} {rng.choice(MOVES)} {rng.choice(MOVES)}")
        f += hold + rng.randint(0, 6)
    scripts["versus"] = (lines, 13300)

    # Game test menu, one run per item from a cold boot (needs reicast_allow_service_buttons).
    # TEST at 1000 opens the BIOS system menu with the cursor on EXIT; 11 SERVICE presses reach
    # GAME TEST MODE. Its menu: INPUT TEST, GAME ASSIGNMENTS, 1P ARRIVAL STAGE, CHARA DATA,
    # TOTAL DATA, VS DIAGRAM, GAME BOOKKEEPING, BACKUP DATA CLEAR, EXIT (cursor on EXIT).
    items = ["input", "assign", "arrival", "chara", "total", "vs", "bookkeeping", "clear"]
    for k, item in enumerate(items, 1):
        lines = [f"# game test menu item {k}: {item}", "1000 1006 TEST -"]
        f = 1300
        for _ in range(11):
            f = tap(lines, f, "SERVICE") + 8
        f = tap(lines, f, "TEST") + 300
        for _ in range(k):
            f = tap(lines, f, "SERVICE") + 8
        f = tap(lines, f, "TEST") + 120
        # Inside the item: page with TEST, move and change settings with SERVICE and the
        # stick, so every screen and setting path runs.
        for i in range(24):
            f = tap(lines, f, ["SERVICE", "TEST", "R", "L", "U", "D", "P", "START"][i % 8]) + 40
        scripts[f"test{k}-{item}"] = (lines, f + 300)

    for name, (lines, frames) in scripts.items():
        with open(os.path.join(out, name + ".txt"), "w") as fh:
            fh.write(f"# frames {frames}\n" + "\n".join(lines) + "\n")
    print(len(scripts), "scripts in", out)


if __name__ == "__main__":
    main()
