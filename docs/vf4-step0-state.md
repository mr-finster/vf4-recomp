# VF4 step 0: save-state deltas, 17 runs

Made with `tools/ref/runstate.sh scripts-vid runs/state ...` and `tools/ref/statemerge.py --from 1000 runs/state/*` (the first 1,000 calls of each run, boot and cart load, left out). A frame here is one `retro_run` call. Save times are with 8 runs at once on one machine, so they are slower and noisier than the 1.43 ms measured alone.

17 runs, 225,416 frames (retro_run calls) from call 1,000

State layout: `# state 113246208 bytes; ARAM 965-8389573; VRAM 8518032-25295248; ELANRAM 25295288-58849720; RAM 58889271-92443703; other 20971520 bytes`

- ARAM pages changed per frame: mean 11.4, median 11, 99th pct 16, max 253
- VRAM pages changed per frame: mean 3.0, median 0, 99th pct 1, max 2,350
- ELANRAM pages changed per frame: mean 90.4, median 90, 99th pct 112, max 5,038
- RAM pages changed per frame: mean 78.6, median 74, 99th pct 101, max 3,970
- other bytes changed per frame: mean 662.8, median 677, 99th pct 900, max 19,472
- changed pages per frame, all four memories, KB: mean 733.6, median 700, 99th pct 848, max 43,084
- sum over the last 8 frames, KB (an upper bound on one 8-frame rollback): mean 5,867.9, median 5,628, 99th pct 7,688, max 133,836
- full save time, ms: mean 3.9, median 2.9, 99th pct 38.38, max 571.32
