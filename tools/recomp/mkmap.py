#!/usr/bin/env python3
"""Merges `vf4run --map` coverage files into the recompiler's address map, src/rec/vf4_map.cpp.

    tools/recomp/mkmap.py [--after FIELD] [--name VAR --title TITLE] OUT.cpp RUN.txt [RUN.txt ...]

(--game-start FIELD: see below; --name: the Map's variable, vf4_map by default; --title: the game it's for, in the file's first line;
 --exclude A-B[,A-B]: no seeds at those addresses (hex): RAM the BIOS keeps copying code into, as the disc sets' boot
 does every second at 0C018000-0C01A000 and 0C01E000-0C01F000, so compiled code there never stays compiled)

The map holds addresses only (no ROM bytes): the seeds the recompiler walks the program from (the targets of jsr,
jmp, braf, bsrf and rts, the places rte returns to, the exception entries). Only the game's code counts: seeds last
seen at or after FIELD (1,100 by default: past the BIOS's own RAM programs; the game program is in place by then in
every run), at the game's mirror (the top address bits most seeds are at). Seeds the BIOS used would put RAM the
game later uses for data under the compiled code.

The boot's own RAM code (seeds last seen before FIELD) goes in a second list, compiled only during the boot.

Also prints what the map covers: instructions run per field band, and seeds by kind.
"""
import collections
import sys


def main():
    args = sys.argv[1:]
    after = 1100
    name, title = 'vf4_map', 'Virtua Fighter 4 Evolution (vf4evoct)'
    exclude = []
    game_start = None
    while args[:1] in (['--after'], ['--name'], ['--title'], ['--exclude'], ['--game-start']):
        if args[0] == '--after': after = int(args[1])
        elif args[0] == '--name': name = args[1]
        elif args[0] == '--game-start': game_start = int(args[1])
        elif args[0] == '--exclude':
            for r in args[1].split(','):
                a, b = r.split('-')
                exclude.append((int(a, 16), int(b, 16)))
        else: title = args[1]
        args = args[2:]
    if len(args) < 2:
        print(__doc__)
        return 2
    out, runs = args[0], args[1:]
    ran = {}          # RAM offset -> first field (any run)
    seeds = {}        # address -> (kind, last field)
    mirrors = collections.Counter()
    for path in runs:
        for line in open(path):
            p = line.split()
            if p[0] == 'ran':
                off, f = int(p[1], 16), int(p[2])
                ran[off] = min(f, ran.get(off, f))
            elif p[0] == 'seed':
                a, k, f = int(p[1], 16), p[2], int(p[3])
                if a not in seeds or f > seeds[a][1]:
                    seeds[a] = (k, f)
            elif p[0] == 'mirror':
                mirrors[int(p[1], 16)] += 1
    # the mirror: the one most seeds in RAM are at
    in_ram = [a for a in seeds if (a >> 24) < 0xE0 and ((a >> 24) & 0x1C) == 0x0C
              and not any(lo <= (a & 0x1FFFFFFF) < hi for lo, hi in exclude)]
    mc = collections.Counter(a & 0xFE000000 for a in in_ram)
    mirror = mc.most_common(1)[0][0]
    load = after
    game_seeds = sorted(a for a in in_ram if (a & 0xFE000000) == mirror and seeds[a][1] >= load)
    game_ran = sum(1 for f in ran.values() if f >= load)
    # the boot's own RAM code (last seen before FIELD): compiled only while the boot runs (Map::boot_end)
    boot_seeds = sorted(a for a in in_ram if (a & 0xFE000000) == mirror and seeds[a][1] < load)
    # --game-start FIELD: the boot's seeds are only the BIOS's own, the ones that first ran before the game took over
    # (the recompiler walks them alone until the CPU reaches the game's entry point; before then the game's
    # addresses hold the BIOS's data). The game's early ones go with the game's.
    if game_start is not None:
        early = [a for a in boot_seeds if ran.get(a & 0x1FFFFFF, 1 << 30) >= game_start]
        boot_seeds = [a for a in boot_seeds if ran.get(a & 0x1FFFFFF, 1 << 30) < game_start]
        game_seeds = sorted(set(game_seeds) | set(early))
    kinds = collections.Counter(seeds[a][0] for a in game_seeds)
    print(f'runs: {len(runs)}; mirror {mirror:08X} ({mc[mirror]} of {len(in_ram)} RAM seeds)')
    print(f'seeds last seen at or after field {load}')
    print(f'boot seeds: {len(boot_seeds)}')
    print(f'game instructions run: {game_ran}; seeds: {len(game_seeds)} '
          f'({", ".join(f"{k} {n}" for k, n in sorted(kinds.items()))})')
    with open(out, 'w') as f:
        f.write(f'// The recompiler\'s address map for {title}: addresses only, no ROM bytes.\n')
        f.write(f'// Made by tools/recomp/mkmap.py from {len(runs)} coverage runs (vf4run --map): '
                f'{len(game_seeds)} seeds last seen at or after field {load}.\n')
        f.write('#include "sh4_rec.h"\n\nnamespace sh4rec {\n\nnamespace {\nconst u32 seeds[] = {\n')
        for i in range(0, len(game_seeds), 8):
            f.write('\t' + ', '.join('0x%08X' % a for a in game_seeds[i:i + 8]) + ',\n')
        f.write('};\nconst u32 boot_seeds[] = {\n')
        for i in range(0, len(boot_seeds), 8):
            f.write('\t' + ', '.join('0x%08X' % a for a in boot_seeds[i:i + 8]) + ',\n')
        f.write('};\n} // namespace\n\n')
        f.write(f'const Map {name} = {{0x{mirror:08X}, seeds, sizeof seeds / sizeof seeds[0], boot_seeds, '
                f'sizeof boot_seeds / sizeof boot_seeds[0], BOOT_END}};\n\n')
        f.write('} // namespace sh4rec\n')
    return 0


if __name__ == '__main__':
    sys.exit(main())
