## Coverage

| run | fields | RAM halfwords run | BIOS ROM | other | new RAM vs earlier runs |
|---|---:|---:|---:|---:|---:|
| attract | 64582 | 156583 | 223 | 0 | 156583 |
| fighter00-Akira | 28747 | 160036 | 223 | 0 | 31707 |
| fighter01-Pai | 29117 | 159544 | 223 | 0 | 238 |
| fighter02-Lau | 31644 | 164856 | 223 | 0 | 2585 |
| fighter03-Wolf | 31484 | 163097 | 223 | 0 | 213 |
| fighter04-Jeffry | 30015 | 159384 | 223 | 0 | 83 |
| fighter05-Kage | 32242 | 161065 | 223 | 0 | 225 |
| fighter06-Vanessa | 30004 | 159641 | 223 | 0 | 478 |
| fighter07-Goh | 31162 | 162735 | 223 | 0 | 25 |
| fighter08-Sarah | 31892 | 162911 | 223 | 0 | 40 |
| fighter09-Jacky | 29519 | 159802 | 223 | 0 | 114 |
| fighter10-Shun | 30252 | 159387 | 223 | 0 | 7 |
| fighter11-Lion | 30185 | 159795 | 223 | 0 | 0 |
| fighter12-Aoi | 31966 | 163275 | 223 | 0 | 102 |
| fighter13-Lei-Fei | 29368 | 160693 | 223 | 0 | 166 |
| fighter14-Brad | 30412 | 159912 | 223 | 0 | 13 |
| versus | 29223 | 165548 | 223 | 0 | 9021 |
| test1-input | 5959 | 82114 | 223 | 0 | 1751 |
| test2-assign | 5979 | 82123 | 223 | 0 | 9 |
| test3-arrival | 8623 | 81347 | 223 | 0 | 58 |
| test4-chara | 6019 | 82112 | 223 | 0 | 0 |
| test5-total | 6037 | 82531 | 223 | 0 | 486 |
| test6-vs | 6061 | 81432 | 223 | 0 | 69 |
| test7-bookkeeping | 6077 | 82435 | 223 | 0 | 681 |
| test8-clear | 6097 | 81797 | 223 | 0 | 93 |
| **all** | | **204747** | | | |

Halfwords first run after the boot handoff (game code that is not over BIOS code): 178138

## Code changes after the boot handoff

| run | handoff field | changes in handoff burst | changes later | later, by 64 KB area |
|---|---:|---:|---:|---|
| attract | 1430 | 24815 | 13 | 0d80xxxx 13 |
| fighter00-Akira | 1430 | 24815 | 13 | 0d80xxxx 13 |
| fighter01-Pai | 1430 | 24815 | 13 | 0d80xxxx 13 |
| fighter02-Lau | 1430 | 24815 | 13 | 0d80xxxx 13 |
| fighter03-Wolf | 1430 | 24815 | 13 | 0d80xxxx 13 |
| fighter04-Jeffry | 1430 | 24815 | 13 | 0d80xxxx 13 |
| fighter05-Kage | 1430 | 24815 | 13 | 0d80xxxx 13 |
| fighter06-Vanessa | 1430 | 24815 | 13 | 0d80xxxx 13 |
| fighter07-Goh | 1430 | 24815 | 13 | 0d80xxxx 13 |
| fighter08-Sarah | 1430 | 24815 | 13 | 0d80xxxx 13 |
| fighter09-Jacky | 1430 | 24815 | 13 | 0d80xxxx 13 |
| fighter10-Shun | 1430 | 24815 | 13 | 0d80xxxx 13 |
| fighter11-Lion | 1430 | 24815 | 13 | 0d80xxxx 13 |
| fighter12-Aoi | 1430 | 24815 | 13 | 0d80xxxx 13 |
| fighter13-Lei-Fei | 1430 | 24815 | 13 | 0d80xxxx 13 |
| fighter14-Brad | 1430 | 24815 | 13 | 0d80xxxx 13 |
| versus | 1430 | 24815 | 13 | 0d80xxxx 13 |
| test1-input | 3300 | 103325 | 2966 | 0c11xxxx 2427, 0c08xxxx 539 |
| test2-assign | 3300 | 103325 | 2966 | 0c11xxxx 2427, 0c08xxxx 539 |
| test3-arrival | 3300 | 103325 | 42207 | 0c0cxxxx 7856, 0c0exxxx 6929, 0c12xxxx 6834, 0c0fxxxx 3821 |
| test4-chara | 3300 | 103325 | 2966 | 0c11xxxx 2427, 0c08xxxx 539 |
| test5-total | 3300 | 103210 | 2966 | 0c11xxxx 2427, 0c08xxxx 539 |
| test6-vs | 3300 | 103210 | 2966 | 0c11xxxx 2427, 0c08xxxx 539 |
| test7-bookkeeping | 3300 | 103210 | 2966 | 0c11xxxx 2427, 0c08xxxx 539 |
| test8-clear | 3300 | 103210 | 2966 | 0c11xxxx 2427, 0c08xxxx 539 |

Distinct addresses changed after the handoff, all runs: 41160

## Indirect flow

| kind | edges | targets | times |
|---|---:|---:|---:|
| async | 18109 | 1 | 1,084,726 |
| braf | 348 | 330 | 81,014,529 |
| jmp | 72 | 64 | 17,219,400 |
| jsr | 9531 | 2948 | 3,458,802,016 |
| rte | 20705 | 20705 | 2,429,588 |
| rts | 9176 | 8279 | 3,511,699,050 |

Most-entered asynchronous targets (interrupt/exception entry points): 0c000600 (1,084,726) 

## Instructions per field (after the handoff + 600 fields)

| run | fields | mean instr | max instr | mean FP | FP share | MMU fields |
|---|---:|---:|---:|---:|---:|---:|
| attract | 62551 | 409,125 | 836,304 | 90,800 | 22.2% | 0 |
| fighter00-Akira | 26716 | 402,493 | 836,304 | 88,738 | 22.0% | 0 |
| fighter01-Pai | 27086 | 400,002 | 836,304 | 86,787 | 21.7% | 0 |
| fighter02-Lau | 29613 | 403,923 | 836,304 | 87,797 | 21.7% | 0 |
| fighter03-Wolf | 29453 | 401,959 | 836,304 | 84,287 | 21.0% | 0 |
| fighter04-Jeffry | 27984 | 398,076 | 836,304 | 87,444 | 22.0% | 0 |
| fighter05-Kage | 30211 | 407,126 | 836,304 | 91,970 | 22.6% | 0 |
| fighter06-Vanessa | 27973 | 394,789 | 836,304 | 89,856 | 22.8% | 0 |
| fighter07-Goh | 29131 | 399,817 | 836,304 | 84,095 | 21.0% | 0 |
| fighter08-Sarah | 29861 | 405,358 | 836,304 | 87,966 | 21.7% | 0 |
| fighter09-Jacky | 27488 | 400,074 | 836,304 | 88,866 | 22.2% | 0 |
| fighter10-Shun | 28221 | 398,087 | 836,304 | 87,183 | 21.9% | 0 |
| fighter11-Lion | 28154 | 398,009 | 836,304 | 87,453 | 22.0% | 0 |
| fighter12-Aoi | 29935 | 405,497 | 836,304 | 86,622 | 21.4% | 0 |
| fighter13-Lei-Fei | 27337 | 399,422 | 836,304 | 86,660 | 21.7% | 0 |
| fighter14-Brad | 28381 | 397,828 | 836,304 | 90,824 | 22.8% | 0 |
| versus | 27192 | 394,886 | 836,304 | 84,406 | 21.4% | 0 |
| test1-input | 2058 | 607,802 | 834,992 | 5,514 | 0.9% | 0 |
| test2-assign | 2078 | 606,974 | 834,992 | 5,523 | 0.9% | 0 |
| test3-arrival | 4722 | 791,652 | 836,304 | 252 | 0.0% | 0 |
| test4-chara | 2118 | 608,778 | 834,992 | 5,561 | 0.9% | 0 |
| test5-total | 2136 | 580,748 | 834,992 | 6,388 | 1.1% | 0 |
| test6-vs | 2160 | 572,676 | 834,992 | 3,095 | 0.5% | 0 |
| test7-bookkeeping | 2176 | 581,634 | 834,992 | 17,725 | 3.0% | 0 |
| test8-clear | 2196 | 572,489 | 834,992 | 3,822 | 0.7% | 0 |

Worst field in any run: 836,304 instructions

## Opcode forms

164 forms run, 37 of them FP. Top 25:

| count | share | FP | form |
|---:|---:|:-:|---|
| 23,298,580,763 | 9.03% |  | `add #<simm8>,<REG_N>` |
| 19,834,441,785 | 7.69% |  | `bf <bdisp8>` |
| 16,556,363,497 | 6.42% |  | `mov.l @<REG_M>,<REG_N>` |
| 16,081,705,193 | 6.23% |  | `tst <REG_M>,<REG_N>` |
| 14,109,120,922 | 5.47% |  | `mov.l @(<disp4dw>,<REG_M>),<REG_N>` |
| 13,757,650,565 | 5.33% |  | `mov <REG_M>,<REG_N>` |
| 8,102,679,430 | 3.14% | y | `fmov.s @<REG_M>+,<FREG_N>` |
| 7,778,946,724 | 3.02% |  | `mov #<simm8hex>,<REG_N>` |
| 7,540,690,212 | 2.92% |  | `mov.l @<REG_M>+,<REG_N>` |
| 7,350,638,722 | 2.85% |  | `mov.l @(<PCdisp8d>),<REG_N>` |
| 6,132,036,703 | 2.38% |  | `mov.l <REG_M>,@(<disp4dw>,<REG_N>)` |
| 5,959,922,551 | 2.31% |  | `bt <bdisp8>` |
| 5,548,370,141 | 2.15% | y | `fmov <FREG_M>,<FREG_N>` |
| 4,937,686,787 | 1.91% |  | `add <REG_M>,<REG_N>` |
| 4,819,500,600 | 1.87% |  | `mov.l <REG_M>,@<REG_N>` |
| 4,163,952,549 | 1.61% |  | `mov.l <REG_M>,@-<REG_N>` |
| 3,643,700,801 | 1.41% |  | `or <REG_M>,<REG_N>` |
| 3,511,699,050 | 1.36% |  | `rts` |
| 3,458,802,016 | 1.34% |  | `jsr @<REG_N>` |
| 3,314,150,930 | 1.28% |  | `cmp/eq #<simm8hex>,R0` |
| 3,209,907,712 | 1.24% | y | `fmul <FREG_M_SD_F>,<FREG_N>` |
| 3,092,782,580 | 1.20% |  | `cmp/hi <REG_M>,<REG_N>` |
| 3,041,452,960 | 1.18% |  | `dt <REG_N>` |
| 2,862,398,846 | 1.11% | y | `fmov.s <FREG_M>,@(R0,<REG_N>)` |
| 2,556,610,585 | 0.99% |  | `bf.s <bdisp8>` |

FP-specific forms run (FSCA, FSRRA, FTRV, FIPR and friends): `fdiv <FREG_M_SD_F>,<FREG_N>` 289,173,621, `fipr <FV_M>,<FV_N>` 330,091,768, `frchg` 213,300,913, `fschg` 1,614,148,267, `fsqrt <FREG_N>` 31,480,552, `ftrv xmtrx,<FV_N>` 1,458,427,990 

FP ops by FPSCR mode: PR=0 SZ=0 FR=0: 17,273,844,418, PR=0 SZ=0 FR=1: 16,364,745,641, PR=0 SZ=1 FR=0: 6,090,195,941, PR=0 SZ=1 FR=1: 5,849,155,577, PR=1 SZ=0 FR=0: 31,625,016, PR=1 SZ=0 FR=1: 28,305,564, PR=1 SZ=1 FR=0: 11,001, PR=1 SZ=1 FR=1: 11,001 

## Device access by block (all runs)

| block | addresses | reads | writes |
|---|---:|---:|---:|
| Maple (JVS I/O) | 6 | 5,880,361,020 | 6,518,948 |
| SH-4 on-chip registers | 44 | 41,274,068 | 181,867,478 |
| AICA sound RAM | 1,855,184 | 53,725,241 | 122,413,114 |
| video RAM (64 KB groups) | 152 | 1,188 | 158,240,649 |
| NAOMI cart / GD | 16 | 65,992,700 | 1,034,949 |
| area 2 (NAOMI 2: Elan RAM/regs) | 219 | 4,804,037 | 39,739,828 |
| BIOS ROM | 524,487 | 42,622,552 | 128 |
| Holly system (DMA, interrupts) | 4 | 20,007,301 | 91 |
| flash / SRAM | 8,552 | 9,935,882 | 1,473,682 |
| other 00xxxxxx | 15 | 6,469,161 | 1,631,785 |
| other 02xxxxxx | 22 | 3,279,616 | 665,727 |
| G2 (AICA, modem) | 9 | 0 | 3,525,057 |
| PowerVR2 CLX2 registers | 15 | 2,799,311 | 318,594 |
| SH-4 store queues / P4 | 512 | 0 | 2,764,800 |
| G1 (BIOS/flash) | 16 | 1,616,123 | 1,028,781 |
| AICA RTC | 2 | 612,492 | 0 |
| NAOMI 2 Elan / G2 ext | 49 | 37,884 | 176,304 |
| other 1exxxxxx | 515 | 145 | 14,993 |
| other 1dxxxxxx | 512 | 0 | 14,848 |
| AICA registers | 4 | 178 | 257 |
| other 03xxxxxx | 1 | 58 | 58 |
| modem / NAOMI board | 2 | 50 | 0 |
| PVR DMA / control | 1 | 0 | 33 |
