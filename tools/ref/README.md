# tools/ref: the VF4 reference and its measurement runs

The reference is Flycast (GPL-2.0), built as a libretro core with a logging patch, and driven by
`retrohost`, a headless frontend of our own. Flycast's source is not in this repo. The patch below
changes Flycast, so it is a GPL work: it is kept here only to rebuild the reference, and nothing in
the port's own code comes from it.

| file | what |
|---|---|
| `FLYCAST_COMMIT` | the Flycast commit the patch applies to |
| `flycast-vf4log.patch` | hooks: instruction fetch and execute (interpreter), device-handler reads and writes, vblank, parsed display lists and Elan commands, ARM7 instructions, FIQs and register accesses, AICA key-ons, output samples and DSP programs, save-state section offsets (`VF4STATE_MAP`); adds `vf4log.cpp`, `vf4vid.cpp` (video.txt) and `vf4snd.cpp` (sound logs) |
| `runall.sh` | runs every script in a folder with logging, N at a time |
| `runstate.sh`, `statemerge.py` | save-state deltas per frame for rollback sizing (`retrohost --state-diff`, needs `VF4STATE_MAP`) |
| `covmerge.py`, `vidmerge.py`, `sndmerge.py` | merge the logs of many runs into the report tables |
| `retrohost.cpp` | headless libretro frontend: off-screen CGL OpenGL context (no window), scripted inputs, PPM frames, save-state timing, per-frame save-state diffs. Our code; `libretro.h` is MIT. |

## Build (macOS)

```sh
REPO=$PWD   # run from the repository first, then:
cd ~/vf4-ref
git clone https://github.com/flyinghead/flycast.git && cd flycast
git checkout $(cat $REPO/tools/ref/FLYCAST_COMMIT)
git submodule update --init --recursive --depth 1
git apply $REPO/tools/ref/flycast-vf4log.patch
mkdir -p ../build-retro && cd ../build-retro
cmake ../flycast -DLIBRETRO=ON -DUSE_VULKAN=OFF -DUSE_LUA=OFF -DUSE_BREAKPAD=OFF -DCMAKE_BUILD_TYPE=RelWithDebInfo
make -j12
cd ~/vf4-ref && mkdir -p bin
c++ -std=c++17 -O2 -I flycast/core/deps/libretro-common/include $REPO/tools/ref/retrohost.cpp -framework OpenGL -o bin/retrohost
```

The sound logs need the ARM7 interpreter, which Flycast only builds with its ARM7 recompiler off.
That is a second build of the same patched source:

```sh
cd ~/vf4-ref && mkdir -p build-snd && cd build-snd
cmake ../flycast -DLIBRETRO=ON -DUSE_VULKAN=OFF -DUSE_LUA=OFF -DUSE_BREAKPAD=OFF -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_FLAGS=-DTARGET_NO_AREC
make -j12
```

## Run

```sh
cd ~/vf4-ref
VF4LOG_DIR=runs/NAME/out ./bin/retrohost --core build-retro/flycast_libretro.dylib \
  --game ~/Downloads/vf4evoct.zip --data runs/NAME --frames 3600 --opt reicast_region=Europe
```

`naomi2.zip` must sit next to the game zip. `reicast_region=Europe` picks the export BIOS
(`epr-23608c`); the default USA chip `epr-23607c` is not in every `naomi2.zip`. Make the
`runs/NAME/out` folder first. With `VF4LOG_DIR` set the core always uses its interpreter.

Logs (`out/`): `code.txt`, `smc.txt`, `flow.txt`, `ops.txt`, `io.txt`, `frames.txt`; see the
header of `vf4log.cpp` in the patch. `frames.txt` has one line per vblank (field), two per
`retro_run` call. `video.txt` comes from `vf4vid.cpp`. `sndcode.txt`,
`sndsmc.txt`, `sndframes.txt` and `snd.txt` come from `vf4snd.cpp`, and only the `build-snd`
core fills them. Flycast's libretro core leaves the sound DSP off unless
`--opt reicast_enable_dsp=enabled` is given.

All runs of a script folder:

```sh
cd ~/vf4-ref
CORE=build-snd EXTRA="--opt reicast_enable_dsp=enabled" \
  bash $REPO/tools/ref/runall.sh scripts runs/snd ~/Downloads/vf4evoct.zip 8
python3 $REPO/tools/ref/sndmerge.py runs/snd/*
```

## The step 2 lockstep reference

The patch also makes the reference for `docs/step2-core.md`. It sets the interpreter's `CPU_RATIO` to 1 (Flycast's
default of 8 runs the SH-4 at an eighth of its clock), and adds:

| variable | writes |
|---|---|
| `VF4STATE_DUMP=FILE` | 128 u32 words a field: SH-4 registers, scheduler clock, hashes of main, sound, Elan and video RAM |
| `VF4TRACE=FILE:FROM:COUNT` | 8 u32 words per instruction in that window: index, PC, opcode, cycle counter, scheduler countdown, SR, R0-R15 hash |
| `VF4IOTRACE=FILE` | with `VF4TRACE`: every device access in the window, 6 u32 words: index, address, size and direction, value |
| `VF4OPS=FILE` | the reference's timing facts for all 65,536 opcodes (a test oracle for `tools/opcheck`) |

These files hold values the game and BIOS read and write, so they stay in the run folders, never in this repo.
Record with the `build-snd` core and `--opt reicast_vblank_pacing=enabled` (one `retro_run` per field):

```sh
cd ~/vf4-ref
mkdir -p runs/boot-ref
VF4STATE_DUMP=runs/boot-ref/state.bin VF4TRACE=runs/boot-ref/trace.bin:0:3000000 VF4IOTRACE=runs/boot-ref/io.bin \
  ./bin/retrohost --core build-snd/flycast_libretro.dylib --game ~/Downloads/vf4evoct.zip --data runs/boot-ref \
  --frames 4 --opt reicast_region=Europe --opt reicast_enable_dsp=enabled --opt reicast_vblank_pacing=enabled
```

