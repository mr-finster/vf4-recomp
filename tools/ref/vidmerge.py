#!/usr/bin/env python3
"""Merge vf4vid's video.txt from many runs into the video-feature tables of the step 0 report.

Usage: vidmerge.py RUNDIR...      (each RUNDIR has out/video.txt)

Each video.txt line is "key items renders": how many polygons (or volumes, lights, commands) had
that feature value, and in how many renders it appeared. Keys are written by vf4vid.cpp in the
logging patch. Names for the codes below follow the PowerVR2 parameter layout (TSP/TCW/ISP words).
"""
import collections
import os
import sys

BLEND = ["zero", "one", "other", "1-other", "srcA", "1-srcA", "dstA", "1-dstA"]
TEXFMT = ["ARGB1555", "RGB565", "ARGB4444", "YUV422", "bump", "pal4", "pal8", "reserved"]
DEPTH = ["never", "less", "equal", "lequal", "greater", "notequal", "gequal", "always"]
FOG = ["table", "vertex", "none", "table mode 2"]
SHAD = ["decal", "modulate", "decal alpha", "modulate alpha"]
FILTER = ["point", "bilinear", "trilinear A", "trilinear B"]
CULL = ["none", "small", "CCW", "CW"]
ELAN = {0: "null", 3: "projection matrix", 4: "matrix or light", 5: "GMP", 7: "ICH (polygon list)",
        8: "model", 14: "register wait", 15: "link"}
ELANVTX = {2: "V (position)", 10: "VU (+UV)", 14: "VNU (+normal, UV)", 66: "VR (+colour)",
           74: "VUR (+UV, colour)", 266: "VUB (+UV, bump)"}


def name(key, value):
    v = int(value) if value.lstrip("-").isdigit() else value
    field = key.split(".")[-1]
    try:
        if field == "blend":
            return f"{BLEND[v // 10]} x src + {BLEND[v % 10]} x dst"
        if field == "texfmt":
            return TEXFMT[v]
        if field == "depth":
            return DEPTH[v]
        if field == "fog":
            return FOG[v]
        if field == "shadinstr":
            return SHAD[v]
        if field == "filter":
            return FILTER[v]
        if field == "cull":
            return CULL[v]
        if field == "texsize":
            return f"{v // 10000}x{v % 10000}"
        if key.startswith("modvol.") and field == "mode":
            # Modifier volume instruction (ISP bits 29-31, read the way Flycast's renderers do):
            # 1 ends an inclusion volume, 2 an exclusion volume; others are triangles of a volume.
            instr, last = v // 10, v % 10
            what = {1: "ends inclusion volume", 2: "ends exclusion volume"}.get(instr, f"volume triangle (instr {instr})")
            return what + (", VolumeLast" if last else "")
        if key == "elan.cmd":
            return ELAN.get(v, str(v))
        if key == "elan.vtxtype":
            return ELANVTX.get(v, str(v))
    except (IndexError, TypeError):
        pass
    return str(value)


def main(dirs):
    items = collections.Counter()
    renders = collections.Counter()
    total_renders = 0
    used = 0
    for d in dirs:
        p = os.path.join(d, "out", "video.txt")
        if not os.path.exists(p):
            continue
        used += 1
        with open(p) as f:
            for line in f:
                if line.startswith("# renders"):
                    total_renders += int(line.split()[2])
                elif not line.startswith("#"):
                    k, i, r = line.split()
                    items[k] += int(i)
                    renders[k] += int(r)
    print(f"{used} runs, {total_renders:,} renders\n")

    groups = collections.defaultdict(list)
    for k in items:
        if "=" in k:
            base, value = k.split("=", 1)
            groups[base].append((value, k))
        else:
            groups[k].append((None, k))

    for base in sorted(groups):
        rows = groups[base]
        if rows[0][0] is None:
            k = rows[0][1]
            print(f"- `{base}`: {items[k]:,} in all, in {renders[k]:,} renders "
                  f"(mean {items[k] / max(1, renders[k]):,.1f} per render)")
            continue
        total = sum(items[k] for _, k in rows)
        parts = sorted(rows, key=lambda r: -items[r[1]])
        more = f" ... {len(parts)} distinct values" if len(parts) > 10 else ""
        parts = parts[:10]
        print(f"- `{base}`{more}: " + "; ".join(
            f"{name(base, v)} {100 * items[k] / max(1, total):.1f}% ({renders[k]:,} renders)" for v, k in parts))


if __name__ == "__main__":
    main(sys.argv[1:])
