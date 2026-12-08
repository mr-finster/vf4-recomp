# VF4 step 0: sound logs (vf4snd), 25 runs

Made with `tools/ref/sndmerge.py runs/snd/*` on the build-snd core with the DSP on. Field = one vblank.

25 runs, 607,249 fields, 446,769,830 output samples (735.7 per field)

## ARM7 code

- 4,621 sound RAM words ran as ARM7 code (18,484 bytes), from 0x000000 to 0x007e24.
- Words first run after field 2,000: 2,768.
- Words run in every run: 2,728; the smallest run covered 2,751, the largest 4,351.
- Code changes: {'rerun': 100, 'store': 56231} (events, after de-duplication by address and value), in 25 runs.
  - rerun: first at field 2,785, last at field 2,785; 4 distinct words, 1 distinct fields
  - store: first at field 2,785, last at field 6,629; 2,673 distinct words, 38 distinct fields

## ARM7 load

- Fields with the ARM7 out of reset: 594,715 of 607,249.
- ARM7 instructions per field: mean 49,971, median 49,718, 99th percentile 51,341, max 53,690.
- FIQs per field: mean 31.3, max 34.
- Samples with the DSP running: 84.9%.
- Key-ons: 16,166 (0.03 per field).
- Most channels playing at once in a field: 0: 26.8%; 1: 3.7%; 2: 37.3%; 3: 13.9%; 4: 10.4%; 5: 3.8%; 6: 2.4%; 7: 1.1%; 8: 0.6%; 9: 0.2%; 10: 0.0%; 11: 0.0%; 12: 0.0%; 13: 0.0%

## Counts (items, fields seen)

- `arm.class`: alu imm 36.6% (594,733 fields); b 26.2% (594,733 fields); ldr imm 15.8% (594,708 fields); alu reg 10.4% (594,708 fields); stm 3.2% (594,708 fields); ldm 3.2% (594,683 fields); str imm 2.2% (594,733 fields); mrs 1.0% (515,237 fields); msr 1.0% (515,237 fields); ldr reg 0.2% (592,816 fields); mul 0.2% (592,816 fields); str reg 0.0% (33,896 fields)
- `arm.cond`: always 75.8% (594,733 fields); ne 13.1% (594,733 fields); eq 10.6% (594,681 fields); gt 0.3% (519,185 fields); hi 0.2% (515,807 fields); cc 0.1% (420,505 fields); pl 0.0% (25,381 fields); mi 0.0% (23,130 fields); ls 0.0% (15,369 fields); le 0.0% (11,567 fields); cs 0.0% (13,441 fields); lt 0.0% (11,567 fields)
- `arm.fiq`: 18,599,816 in all, in 594,616 fields
- `arm.hold_in_reset`: 45 in all, in 45 fields
- `arm.read` ... 140 distinct values: 28a0 31.5% (593,691 fields); chan+00 18.6% (445,298 fields); 2814 16.3% (426,461 fields); chan+08 15.7% (417,110 fields); 2d00 11.9% (594,616 fields); 2810 2.0% (110,817 fields); chan+20 0.3% (2,015 fields); chan+40 0.3% (2,015 fields); DSP MPRO 0.3% (925 fields); chan+60 0.3% (925 fields); 0x2048-0x27ff 0.2% (925 fields); DSP TEMP 0.1% (925 fields)
- `arm.release_from_reset`: 67 in all, in 67 fields
- `arm.write` ... 43 distinct values: 2d04 52.7% (594,656 fields); 280c 20.3% (444,462 fields); 2894 13.2% (594,656 fields); 28a4 13.2% (594,616 fields); chan+01 0.0% (23,052 fields); DSP MPRO 0.0% (117 fields); chan+24 0.0% (31,195 fields); chan+29 0.0% (31,190 fields); chan+20 0.0% (31,218 fields); chan+28 0.0% (31,196 fields); chan+18 0.0% (31,182 fields); chan+00 0.0% (22,237 fields)
- `dsp.program` ... 52 distinct values: 19dbc336 63.5% (344 fields); 735749e1 13.1% (365 fields); 00be23c5 0.7% (25 fields); 0ab7c791 0.7% (25 fields); 0b846363 0.7% (25 fields); 0d42a92f 0.7% (25 fields); 0ec06eed 0.7% (25 fields); 1d0aea3c 0.7% (25 fields); 2a645c7b 0.7% (25 fields); 2e7ac5ab 0.7% (25 fields); 46e03087 0.7% (25 fields); 55223335 0.7% (25 fields)
- `dsp.program_steps` ... 48 distinct values: 0 63.5% (344 fields); 290 13.1% (365 fields); 23 0.9% (33 fields); 266 0.9% (33 fields); 278 0.9% (33 fields); 8 0.9% (33 fields); 109 0.7% (25 fields); 120 0.7% (25 fields); 131 0.7% (25 fields); 143 0.7% (25 fields); 156 0.7% (25 fields); 16 0.7% (25 fields)
- `frame.max_channels` ... 14 distinct values: 2 37.3% (226,418 fields); 0 26.8% (162,887 fields); 3 13.9% (84,105 fields); 4 10.4% (62,978 fields); 5 3.8% (22,795 fields); 1 3.7% (22,286 fields); 6 2.4% (14,324 fields); 7 1.1% (6,642 fields); 8 0.6% (3,468 fields); 9 0.2% (919 fields); 10 0.0% (259 fields); 11 0.0% (100 fields)
- `key.amp_lfo`: 0 100.0% (13,414 fields)
- `key.atten_off`: 0 100.0% (13,414 fields)
- `key.channel` ... 64 distinct values: 0 1.8% (286 fields); 1 1.8% (285 fields); 2 1.8% (283 fields); 3 1.8% (283 fields); 9 1.6% (259 fields); 4 1.6% (258 fields); 5 1.6% (258 fields); 15 1.6% (257 fields); 19 1.6% (257 fields); 8 1.6% (257 fields); 11 1.6% (256 fields); 14 1.6% (256 fields)
- `key.direct`: 1 100.0% (13,414 fields)
- `key.dsp_input`: 0 100.0% (3,447 fields)
- `key.dsp_send`: 0 65.1% (10,085 fields); 1 34.9% (3,447 fields)
- `key.filter_off`: 1 100.0% (13,408 fields); 0 0.0% (6 fields)
- `key.format`: ADPCM 97.0% (13,114 fields); PCM8 2.7% (276 fields); PCM16 0.4% (58 fields)
- `key.loop`: 1 97.4% (13,164 fields); 0 2.6% (260 fields)
- `key.lpslnk`: 0 100.0% (13,414 fields)
- `key.on`: 16,166 in all, in 13,414 fields
- `key.pitch_lfo`: 0 100.0% (13,414 fields)
- `key.resonance`: 0 100.0% (13,408 fields); 4 0.0% (6 fields)
- `key.sa_mb`: 6 42.2% (6,822 fields); 3 27.6% (3,365 fields); 0 11.4% (1,511 fields); 4 11.0% (1,465 fields); 5 4.7% (761 fields); 2 2.6% (363 fields); 1 0.4% (57 fields); 7 0.0% (8 fields)
