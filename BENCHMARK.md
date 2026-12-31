# kiloVAD port: benchmarks on ESP32-S3, ESP32-C3 and ESP32-P4

Russian version: [BENCHMARK_ru.md](./BENCHMARK_ru.md).

All performance numbers of the port in one place: time per decision, load, stage breakdown, instruction counts,
heap and flash, per chip. Every number carries one of three labels:

- **measured**: microseconds of `esp_timer` on a board;
- **counted**: instructions executed in an emulator with instruction counting (`-icount shift=0`), exact;
- **estimated**: computed from counted instructions and cycles per instruction taken from elsewhere; the method
  is given next to the number.

Version 0.3.2 of the component, ESP-IDF v5.5.7, `-O2` (`CONFIG_COMPILER_OPTIMIZATION_PERF`), toolchain
esp-14.4.0. Accuracy is in [VERIFICATION.md](./VERIFICATION.md), the comparison with VADNet in
[COMPARISON.md](./COMPARISON.md), the design in [DESIGN.md](./DESIGN.md).

Version 0.3.2 changed no code of the detector: it adds the measurements on an ESP32-P4 board, which replace the
estimates this document had for that chip (the estimates are kept next to the measurements,
[below](#estimate-against-measurement)). The figures of the other two chips are those of 0.3.1.

Version 0.3.1 changed the C kernels only (same scores). Every figure with the C kernels, which includes every
figure of the ESP32-C3, was taken again with it; figures with the vector kernels, heap sizes and front-end stages
did not move and are those of 0.3.0, confirmed by the same runs. Figures of earlier versions are marked with
their version.

## Summary

One decision looks at the last 200 ms and is made once per chunk; the chunk (10, 30 or 50 ms here) sets how often
that happens. "Load" is the mean time per decision divided by the chunk period: the share of one core.

| Chip, clock | Front end, kernels | Chunk 10 ms | Chunk 30 ms | Chunk 50 ms | Label |
|---|---|---|---|---|---|
| ESP32-S3, 240 MHz | float, vector | 1.37 ms, 13.7 % | 1.66 ms, 5.5 % | 1.94 ms, 3.9 % | measured |
| ESP32-S3, 240 MHz | float, C | 2.78 ms, 27.8 % | 3.07 ms, 10.2 % | 3.35 ms, 6.7 % | measured |
| ESP32-S3, 240 MHz | integer, vector | 2.54 ms, 25.4 % | 3.24 ms, 10.8 % | 3.94 ms, 7.9 % | measured |
| ESP32-S3, 240 MHz | integer, C | 3.96 ms, 39.6 % | 4.65 ms, 15.5 % | 5.35 ms, 10.7 % | measured |
| ESP32-C3, 160 MHz | integer, C, code in flash | 7.43 ms, 74.3 % | 8.69 ms, 29.0 % | 9.97 ms, 19.9 % | measured |
| ESP32-C3, 160 MHz | integer, C, code in RAM | 6.59 ms, 65.9 % | 7.80 ms, 26.0 % | 9.00 ms, 18.0 % | measured |
| ESP32-P4, 400 MHz | float, vector | 0.93 ms, 9.3 % | 1.12 ms, 3.7 % | 1.30 ms, 2.6 % | measured |
| ESP32-P4, 400 MHz | float, C | 1.64 ms, 16.4 % | 1.83 ms, 6.1 % | 2.01 ms, 4.0 % | measured |
| ESP32-P4, 400 MHz | integer, vector | 1.42 ms, 14.2 % | 1.77 ms, 5.9 % | 2.13 ms, 4.3 % | measured |
| ESP32-P4, 400 MHz | integer, C | 2.13 ms, 21.3 % | 2.48 ms, 8.3 % | 2.84 ms, 5.7 % | measured |

![Time per decision at a chunk of 30 ms, measured on the boards](./img/kilovad-time-per-decision.svg)

Memory (measured: heap from the allocator on the target, flash and static RAM from the ESP-IDF size tool):

| Build | Heap per detector | Flash: code | Flash: tables | esp-dsp code linked | Static RAM |
|---|---|---|---|---|---|
| ESP32-S3, float front end, vector kernels | 34 484 | 8 221 | 13 983 | 255 | 4 |
| ESP32-S3, integer front end, vector kernels | 48 420 | 10 054 | 10 784 | 0 | 4 |
| ESP32-C3, integer front end | 48 420 | 10 978 | 11 248 | 0 | 0 |
| ESP32-C3, integer front end, `KILOVAD_PLACE_IN_RAM` | 48 420 | 0 | 0 | 0 | 22 012 (10 948 code in IRAM, 11 064 tables in DRAM) |
| ESP32-P4, float front end, vector kernels | 34 484 | 9 874 | 14 231 | 290 | 4 |
| ESP32-P4, integer front end, vector kernels | 48 420 | 12 212 | 11 252 | 0 | 4 |
| ESP32-P4, float front end, `KILOVAD_PLACE_IN_RAM` | 34 484 | 0 | 0 | 290 | 23 905 (9 838 code, 14 067 tables) |
| ESP32-P4, integer front end, `KILOVAD_PLACE_IN_RAM` | 48 420 | 0 | 0 | 0 | 23 246 (12 166 code, 11 080 tables) |

Bytes. The heap is one allocation per detector, taken from internal RAM (what it consists of:
[DESIGN.md, section 9](./DESIGN.md#9-memory-of-one-detector)). The whole image of `examples/mic_vad` (ESP32-S3,
float front end) is 209 344 bytes.

## ESP32-S3: measured on a board

**Conditions.** ESP32-S3 (QFN56), chip revision v0.2, 40 MHz crystal, CPU at 240 MHz; ESP-IDF v5.5.7, `-O2`;
flash in DIO mode at 80 MHz; instruction cache 16 KB (8 ways, 32-byte lines), data cache 32 KB (8 ways, 32-byte
lines), the defaults; code and tables executed from flash through the caches. The time is `esp_timer` (a hardware
timer, microseconds) around `kilovad_process()`, on a recording of 11.5 s of speech (1 133, 378 or 227 decisions),
with interrupts as in an ordinary application: the tick interrupt at 100 Hz and everything else a default
configuration enables, the task at the priority of the main task (1) on core 0, nothing else running. Mean over
all decisions, shortest and longest decision, and the mean as a share of the chunk period:

| Front end | Chunk | Vector kernels: mean (min, max), load | C kernels: mean (min, max), load |
|---|---|---|---|
| float | 10 ms | 1 367 µs (1 357, 1 667), 13.7 % | 2 781 µs (2 770, 3 284), 27.8 % |
| float | 30 ms | 1 656 µs (1 628, 1 971), 5.5 % | 3 067 µs (3 041, 3 313), 10.2 % |
| float | 50 ms | 1 944 µs (1 899, 2 206), 3.9 % | 3 354 µs (3 312, 3 664), 6.7 % |
| integer | 10 ms | 2 543 µs (2 523, 2 725), 25.4 % | 3 957 µs (3 936, 4 494), 39.6 % |
| integer | 30 ms | 3 240 µs (3 205, 3 418), 10.8 % | 4 651 µs (4 622, 4 793), 15.5 % |
| integer | 50 ms | 3 935 µs (3 892, 4 090), 7.9 % | 5 347 µs (5 303, 5 670), 10.7 % |

The longest decision is 0.2 to 0.5 ms above the shortest: an interrupt fell into it. Two runs of these builds
(before and after an unrelated change of the allocation call) gave the same means to the microsecond. The
columns of the vector kernels are those of version 0.3.0; the run of 0.3.1 gave the same means within 1 µs.

By stage, from the same runs (each stage timed separately and summed over the recording), next to the
instruction count of the stage from the emulator and the ratio of the two at 240 MHz:

| Stage | Time, measured | Instructions, counted | Cycles per instruction |
|---|---|---|---|
| Float front end, per 10 ms frame of input | 140 µs | 28 900 | 1.17 |
| Float front end, per decision (four edge frames, statistics, logarithm, normalisation) | 871 µs | 164 700 | 1.27 |
| Integer front end, per frame | 345 µs | 75 400 | 1.10 |
| Integer front end, per decision | 1 843 µs | 400 600 | 1.10 |
| Network, C kernels (0.3.0: 2 077 to 2 092 µs, 468 100, 1.07) | 1 771 to 1 785 µs | 391 900 | 1.09 |
| Network, vector kernels | 354 µs | 63 100 | 1.35 |

A decision at a chunk of N frames costs N frames, one per-decision part and one network pass: for the float
front end with the vector kernels about 140 N + 871 + 354 µs.

**Larger caches.** The comparison application ([COMPARISON.md](./COMPARISON.md)) runs the same detector on the
same board with a 32 KB instruction cache and a 64 KB data cache with 64-byte lines (the configuration Espressif
uses for its VADNet figures): float front end, vector kernels, the whole TEN VAD test set: 1 362 / 1 639 / 1 916
µs per decision for chunks of 10 / 30 / 50 ms (min 1 356 / 1 627 / 1 898, max 1 482 / 1 757 / 1 986), measured.
That is 0.4 to 1.4 % less than with the default caches.

**History of these figures** (same board, same conditions, measured):

| | Chunk 10 / 30 / 50 ms |
|---|---|
| Float front end, C kernels, 0.3.0 (padding lanes computed) | 3 087 / 3 373 / 3 661 µs |
| Integer front end, C kernels, 0.3.0 | 4 263 / 4 957 / 5 653 µs |
| Float front end, C kernels, before 0.3.0 (64-bit accumulator in the C kernels) | 3 826 / 4 112 / 4 399 µs |
| Integer front end, C kernels, before 0.3.0 | 4 915 / 5 590 / 6 266 µs |
| Integer front end, vector kernels, before 0.3.0 (fixed formats) | 2 456 / 3 133 / 3 810 µs |
| Integer front end, vector kernels, before the per-decision part was rewritten in 32-bit operations | 2 844 / 3 522 / 4 199 µs |

Version 0.3.0 made the integer front end 3 to 5 % slower (the block exponent; frame 335 → 345 µs, per-decision
part 1 764 → 1 843 µs) and the C kernels 26 % faster (network 2 817 → 2 077 µs). The float front end with the
vector kernels did not change. Version 0.3.1 made the C kernels another 15 % faster (the padding lanes are left
out; network 2 077 → 1 771 µs): a decision with them takes 8 to 10 % less with the float front end and 5 to 7 %
less with the integer one. Nothing else moved.

What the board figures do not cover: other tasks on the same core (cache contents, and the cost of saving the
floating-point registers when another task of the core uses them), a CPU frequency other than 240 MHz, another
flash mode, and chips other than the one board.

## ESP32-C3: measured on a board

**Conditions.** ESP32-C3 (QFN32), chip revision v0.4, 4 MB embedded flash, 40 MHz crystal, CPU at 160 MHz;
ESP-IDF v5.5.7, `-O2`; flash in DIO mode at 80 MHz; one 16 KB cache shared by code and constants (not
configurable); integer front end, C kernels (the chip has neither a floating-point unit nor a vector unit); the
primary console on the chip's own USB Serial/JTAG port; tick interrupt at 100 Hz, task at priority 1, nothing
else running. Same recording and same measurement as on the ESP32-S3.

| Placement | Chunk | Mean (min, max) | Load |
|---|---|---|---|
| Code and tables in flash (default) | 10 ms | 7 430 µs (7 304, 7 533) | 74.3 % |
| | 30 ms | 8 693 µs (8 513, 8 786) | 29.0 % |
| | 50 ms | 9 974 µs (9 751, 10 048) | 19.9 % |
| Code and tables in RAM (`CONFIG_KILOVAD_PLACE_IN_RAM=y`) | 10 ms | 6 587 µs (6 563, 6 608) | 65.9 % |
| | 30 ms | 7 796 µs (7 774, 7 817) | 26.0 % |
| | 50 ms | 9 004 µs (8 985, 9 023) | 18.0 % |

By stage (measured; instructions counted in the RISC-V QEMU; cycles per instruction at 160 MHz):

| Stage | In flash | In RAM | Instructions | Cycles per instruction: flash / RAM |
|---|---|---|---|---|
| Integer front end, per frame | 664 to 834 µs | 606 µs | 68 300 | 1.56 to 1.95 / 1.42 |
| Integer front end, per decision | 3 485 to 3 495 µs | 3 280 µs | 373 900 | 1.49 to 1.50 / 1.40 |
| Network, C kernels | 2 781 to 3 162 µs | 2 640 µs | 370 700 | 1.20 to 1.36 / 1.14 |
| Whole decision, chunk 10 / 30 / 50 ms | | | 813 000 / 950 000 / 1 086 000 | 1.46 to 1.47 / 1.30 to 1.33 |

With the code in flash the stage times spread (the frame costs 834 µs when one frame is processed per decision
and 664 µs when five are processed in a row; the network was timed twice in each run and gave 3 105 to 3 162 and
2 781 µs): the detector is larger than the cache, and what a stage costs depends on what ran before it. In RAM
every stage repeats to the microsecond. The option buys 10 to 11 % in this build.

The figures move with the layout of the image by about 1 %: with version 0.3.0, a second build of the same
sources that differed only in the allocation call gave 8 134 / 9 394 / 10 651 µs in flash and 7 449 / 8 667 /
9 885 µs in RAM against 8 200 / 9 469 / 10 742 and 7 351 / 8 559 / 9 768 µs, and the gain of the option was 7 to
8 % there.

On this chip a decision every 10 ms takes two thirds to three quarters of the core; a decision every 30 or 50
ms takes 26 to 29 % or 18 to 20 %. Of the 813 000 instructions of a 10 ms decision the network is 371 000 and
the per-decision part of the front end 374 000 (of which the four edge frames are 273 000).

**History** (same board, measured):

| | Chunk 10 / 30 / 50 ms | Stages: frame, per decision, network |
|---|---|---|
| 0.3.1, in flash | 7 430 / 8 693 / 9 974 µs (74.3 / 29.0 / 19.9 %) | 664 to 834, 3 485 to 3 495, 2 781 to 3 162 µs |
| 0.3.1, in RAM | 6 587 / 7 796 / 9 004 µs (65.9 / 26.0 / 18.0 %) | 606, 3 280, 2 640 µs |
| 0.3.0, in flash | 8 200 / 9 469 / 10 742 µs (82.0 / 31.6 / 21.5 %) | 675 to 882, 3 489 to 3 498, 3 508 to 3 871 µs |
| 0.3.0, in RAM | 7 351 / 8 559 / 9 768 µs (73.5 / 28.5 / 19.5 %) | 606, 3 280, 3 314 µs |
| 0.2, in flash | 9 353 / 10 677 / 12 004 µs (93.5 / 35.6 / 24.0 %) | 657 to 788, 3 352, 5 217 µs |
| 0.2, in RAM | 9 174 / 10 362 / 11 550 µs (91.7 / 34.5 / 23.1 %) | 607, 3 247, 5 228 µs |

Version 0.3.0 took 10 to 12 % off a decision with the code in flash and 15 to 20 % with the code in RAM: the C
kernels went from 675 800 to 471 000 instructions (5 217 → 3 508–3 871 µs in flash, 5 228 → 3 314 µs in RAM), the
front end grew by 3 % (the block exponent). Version 0.3.1 took another 7 to 9 % off a decision in flash and 8 to
10 % in RAM: the C kernels leave the padding lanes out and compute the outputs of a 1x1 convolution in pairs,
471 000 → 370 700 instructions, the network 3 314 → 2 640 µs in RAM (20 % less); the front end did not change.

**How the earlier guess came out.** Before a C3 board was available, the load was estimated from the
instruction counts with 1.0 to 1.2 cycles per instruction (the lower end is the floor, the upper end came from
the CoreMark scores of the data sheet: 407.22 CoreMark at 160 MHz in data sheet versions 1.1 and 1.2 against
326 100 instructions per iteration counted in the emulator, 1.20 cycles per instruction; 483.27 in version 2.3,
1.02). The guess for version 0.2 was 6.9 to 8.3 ms per 10 ms decision; the board gave 9.35 ms. **The guess was
too low**: the code ran at 1.33 (in RAM) to 1.35 (in flash) cycles per instruction, 13 % above the upper end,
with version 0.3.0 at 1.29 to 1.45 and with 0.3.1 at 1.30 to 1.47. The network alone is close to the guess (1.13
to 1.14 in RAM); the front end,
with its 64-bit arithmetic, multiplications and table look-ups, is at 1.4 and above. The data sheet figures were
quoted from a web search, the documents were not opened, and the build flags of those runs are not known.

## ESP32-P4: measured on a board

**Conditions.** ESP32-P4, chip revision v3.2, 40 MHz crystal, 16 MB of flash, 32 MB of PSRAM in the package
(not enabled in these builds); measured on 31.12.2026 with ESP-IDF v5.5.7, `-O2`, in the default configuration
of this ESP-IDF for the chip, which is built for revisions from 3.1 on
([HARDWARE.md](./HARDWARE.md#esp32-p4-board-and-emulator)); flash in DIO mode at 80 MHz; L2 cache 128 KB with
64-byte lines (the default); code and tables executed from flash; the float front end uses the ESP32-P4 assembly
FFT of esp-dsp; the console is UART0 through the USB-UART bridge of the board; tick interrupt at 100 Hz, task at
priority 1 on core 0, the second core idle. Same recording and same measurement as on the ESP32-S3.

**Clock.** Configured: 400 MHz, the default of this ESP-IDF for revisions from 3.0 on (360 MHz is its value for
the earlier revisions). Measured: 80 000 000 to 80 000 005 cycles of the core's cycle counter took 200 001 µs
of `esp_timer` in each of six readings (the line `KV clock` of the test), which is 400.00 MHz. An earlier form
of the same line, which waited on the timer instead of the counter, gave 79 999 688 to 80 000 273 cycles in
200 000 µs in twelve readings.

| Front end | Chunk | Vector kernels: mean (min, max), load | C kernels: mean (min, max), load |
|---|---|---|---|
| float | 10 ms | 932 µs (930, 1 111), 9.3 % | 1 643 µs (1 637, 2 192), 16.4 % |
| float | 30 ms | 1 117 µs (1 113, 1 287), 3.7 % | 1 828 µs (1 822, 2 072), 6.1 % |
| float | 50 ms | 1 301 µs (1 297, 1 452), 2.6 % | 2 013 µs (2 005, 2 258), 4.0 % |
| integer | 10 ms | 1 417 µs (1 408, 1 623), 14.2 % | 2 129 µs (2 119, 2 734), 21.3 % |
| integer | 30 ms | 1 771 µs (1 763, 1 945), 5.9 % | 2 484 µs (2 474, 2 763), 8.3 % |
| integer | 50 ms | 2 126 µs (2 117, 2 297), 4.3 % | 2 838 µs (2 829, 3 106), 5.7 % |

Three runs of each build (reset, the whole test again) gave the same means within 1 µs; the minimum and the
maximum are over the three. Two other builds of the same detector, which differ in the test application only
and so in the layout of the image (one before the clock line was added, one with its final form; three runs in
all), gave the same figures for the float front end and 0.2 to 0.4 % more for the integer one (2 137 to 2 138 /
2 492 to 2 493 / 2 847 to 2 848 µs with the C kernels, 1 421 / 1 776 / 2 131 µs with the vector kernels).

The longest decision is 0.16 to 0.62 ms above the shortest, and that is not an interrupt: with the code and the
tables in RAM (below) the spread is 10 to 21 µs. Each timed pass starts with cold caches (the test prints
between the passes), and the 24 KB of code and tables come from flash once; the first pass after the reset has
the largest value. Which decision of a pass is the longest was not recorded.

By stage, from the same runs, next to the instruction count of the stage from the emulator and the ratio of the
two at 400 MHz:

| Stage | Time, measured | Instructions, counted | Cycles per instruction |
|---|---|---|---|
| Float front end, per 10 ms frame of input | 92.6 to 93.7 µs | 33 500 | 1.11 to 1.12 |
| Float front end, per decision | 580 µs | 190 100 | 1.22 |
| Integer front end, per frame | 177 to 179 µs | 68 300 | 1.04 to 1.05 |
| Integer front end, per decision | 980 µs | 374 000 | 1.05 |
| Network, C kernels | 970 to 972 µs | 370 800 | 1.05 |
| Network, vector kernels | 259 µs | 86 000 | 1.20 |

For the float front end with the vector kernels a decision at a chunk of N frames costs about
93 N + 580 + 259 µs. The vector kernels make the network 3.7 times faster than the C kernels (5.0 times on the
ESP32-S3) and a decision 1.5 to 1.8 times faster with the float front end, 1.3 to 1.5 times with the integer one.
One FFT of a frame (256 complex points) takes 45.5 µs with the assembly kernel of esp-dsp and 63.6 to 64.0 µs
with the plain C FFT of the test (the line `KV fftbench`: 64 calls each, warm caches).

**Against the ESP32-S3.** The clock is 1.67 times faster; a decision at a chunk of 30 ms is 1.48 times faster
with the float front end and the vector kernels (1 656 → 1 117 µs), 1.68 times with float and the C kernels,
1.83 times with integer and vector, 1.87 times with integer and C. In cycles, the integer code costs less on the
P4 than on the S3 (network with the C kernels 388 000 against 425 000, integer front end per decision 392 000
against 442 000) and the float front end and the vector kernels cost more (per decision 232 000 against 209 000;
network with the vector kernels 103 600 against 85 000): those two need more instructions on the P4 (190 100
against 164 700 and 86 000 against 63 100).

**Code in RAM** (`CONFIG_KILOVAD_PLACE_IN_RAM`, three runs and a fourth of the final build, same means within
1 µs):

| Front end | Chunk | Vector kernels: mean (min, max) | C kernels: mean (min, max) |
|---|---|---|---|
| float | 10 ms | 932 µs (930, 941) | 1 647 µs (1 642, 1 656) |
| float | 30 ms | 1 116 µs (1 114, 1 124) | 1 832 µs (1 827, 1 839) |
| float | 50 ms | 1 301 µs (1 298, 1 309) | 2 016 µs (2 011, 2 022) |
| integer | 10 ms | 1 420 µs (1 412, 1 431) | 2 135 µs (2 125, 2 146) |
| integer | 30 ms | 1 773 µs (1 766, 1 782) | 2 489 µs (2 481, 2 501) |
| integer | 50 ms | 2 127 µs (2 119, 2 136) | 2 843 µs (2 835, 2 852) |

The means are within 0.3 % of the build in flash, in either direction: on this chip the option does not make a
decision faster. It removes the long first decisions (the longest decision is 941 µs instead of 1 111 µs for
float with the vector kernels, 1 656 µs instead of 2 192 µs with the C kernels) and costs 23 to 24 KB of
internal RAM. Stages in RAM: float front end 92.4 to 93.9 µs per frame and 582 µs per decision, integer 177 to
179 and 984 µs, network 975 µs with the C kernels and 259 to 260 µs with the vector kernels.

**The memory system, as far as these runs show it.** Flash (and PSRAM, when it is enabled) is reached through
an L2 cache shared by both cores (128, 256 or 512 KB; 128 KB here) and, in front of it, the L1 caches of each
core (the ROM header of ESP-IDF gives their limits as 16 KB for instructions and 64 KB for data). Internal RAM,
where the heap of the detector is, goes through the L1 caches too (`SOC_CACHE_INTERNAL_MEM_VIA_L1CACHE`). The
detector has 10 to 12 KB of code, 11 to 14 KB of tables and 34 to 48 KB of state, so that after the first
decision it runs from the L1 caches wherever the code is: flash and RAM give the same time. PSRAM is not used by
the detector. With PSRAM enabled and the flash configured for 16 MB (the comparison application, below) a
decision took 935 / 1 119 / 1 304 µs, 0.2 to 0.3 % more, and the same with an L2 cache of 512 KB.

**Next to VADNet.** The comparison application ([COMPARISON.md](./COMPARISON.md#on-an-esp32-p4-board)) ran
Espressif's `vadnet1_medium` on the same board: 1 882 µs per 32 ms frame (5.88 % of one core) with the default
L2 cache of 128 KB, 1 608 µs (5.03 %) with 256 KB and 1 065 µs (3.33 %) with 512 KB, measured; Espressif
publishes 1 321 µs (4.13 %) for a chip of revision v3.1 without the cache size in what was read. The time of
kiloVAD did not move with the L2 cache (float front end, vector kernels: 3.7 % at a chunk of 30 ms, 2.6 % at 50
ms). Before the board, the published ratio between the two chips (0.58) applied to the ESP32-S3 measurement
gave 0.97 ms for the 30 ms decision; the board gave 1.12 ms.

### Estimate against measurement

Before the board was there, this document gave an estimate, made as follows. Time = instructions counted in the
emulator x cycles per instruction / 400 MHz. Lower end: 1.01 cycles per instruction for everything, the best of
the esp-dsp C rows that Espressif measured on the ESP32-P4 (`docs/esp_bm_results.csv` of esp-dsp; 1.01 to 1.13
against instruction counts of the same functions on the ESP32-C3 emulator, a proxy). Upper end: the cycles per
instruction that the same stages were measured to take on the ESP32-S3 board (float front end 1.17 per frame and
1.27 per decision, integer front end 1.10, C kernels 1.09, vector kernels 1.35). The instruction counts
themselves (thousands per decision; QEMU built from the development branch of the Espressif fork,
[HARDWARE.md](./HARDWARE.md#esp32-p4-board-and-emulator)) are exact and are in the table.

| Front end, kernels | Chunk | Instructions, counted | Estimated | Measured | Lower end was | Upper end was | Cycles per instruction, measured |
|---|---|---|---|---|---|---|---|
| float, vector | 10 ms | 310 | 0.78 to 0.99 ms | 0.932 ms | 16 % too low | 6 % too high | 1.20 |
| float, vector | 30 ms | 377 | 0.95 to 1.19 ms | 1.117 ms | 15 % too low | 7 % too high | 1.19 |
| float, vector | 50 ms | 444 | 1.12 to 1.38 ms | 1.301 ms | 14 % too low | 6 % too high | 1.17 |
| float, C | 10 ms | 594 | 1.50 to 1.71 ms | 1.643 ms | 9 % too low | 4 % too high | 1.11 |
| float, C | 30 ms | 661 | 1.67 to 1.91 ms | 1.828 ms | 9 % too low | 4 % too high | 1.11 |
| float, C | 50 ms | 728 | 1.84 to 2.10 ms | 2.013 ms | 9 % too low | 4 % too high | 1.11 |
| integer, vector | 10 ms | 528 | 1.33 to 1.51 ms | 1.417 ms | 6 % too low | 7 % too high | 1.07 |
| integer, vector | 30 ms | 665 | 1.68 to 1.88 ms | 1.771 ms | 5 % too low | 6 % too high | 1.07 |
| integer, vector | 50 ms | 801 | 2.02 to 2.26 ms | 2.126 ms | 5 % too low | 6 % too high | 1.06 |
| integer, C (range not published before; same method) | 10 ms | 813 | 2.05 to 2.23 ms | 2.129 ms | 4 % too low | 5 % too high | 1.05 |
| integer, C (the same) | 30 ms | 950 | 2.40 to 2.60 ms | 2.484 ms | 3 % too low | 5 % too high | 1.05 |
| integer, C (the same) | 50 ms | 1 086 | 2.74 to 2.98 ms | 2.838 ms | 3 % too low | 5 % too high | 1.05 |

All nine published ranges contain the measured value. By stage, cycles per instruction:

| Stage | Lower end assumed | Upper end assumed (ESP32-S3 board) | Measured on the ESP32-P4 |
|---|---|---|---|
| Float front end, per frame | 1.01 | 1.17 | 1.11 to 1.12 |
| Float front end, per decision | 1.01 | 1.27 | 1.22 |
| Integer front end, per frame and per decision | 1.01 | 1.10 | 1.04 to 1.05 |
| Network, C kernels | 1.01 | 1.09 | 1.05 |
| Network, vector kernels | 1.01 | 1.35 | 1.20 |

Why the two ends were off, and by how much:

- **Cycles per instruction.** No stage reaches the 1.01 of the lower end. That figure is the best single esp-dsp
  loop; a whole stage has calls, branches, 64-bit arithmetic and table look-ups, and the least any stage takes
  is 1.04. Every stage takes less than on the ESP32-S3: 0.04 to 0.06 less for the integer code and the float
  front end, 0.15 less for the vector kernels. The ratios of the ESP32-S3 worked as a ceiling, 4 to 7 % above the
  measurement.
- **The vector unit.** This was the stage with no data at all, and the widest gap between the ends (1.01 to
  1.35). It runs at 1.20 cycles per instruction: the network takes 259 µs where the ends gave 217 and 290 µs.
  Because the network is a small part of a decision with the vector kernels (28 % at a chunk of 10 ms), an error
  of that size moved the whole decision by a few per cent only.
- **Caches.** The estimate assumed nothing about them and said that the other memory system could move the
  result in either direction. It does not: the time is the same with the code in flash and in RAM (above). What
  the caches add is the first decision after a pause, up to 0.6 ms longer, which no estimate from instruction
  counts shows.

How this compares with the other two chips: on the ESP32-S3 the estimate had calibration data of the same chip
and all six measurements fell inside it; on the ESP32-P4 it had the ratios of another chip as a ceiling and one
measured C figure as a floor, and all nine fell inside, nearer the ceiling for the float front end; on the
ESP32-C3 it had neither and was 13 % too low ([above](#esp32-c3-measured-on-a-board)).

## Instruction counts

Counted in the emulators (thousands per decision; the ESP32-S3 and ESP32-C3 in the Espressif QEMU release
esp_develop_9.2.2_20260417, the ESP32-P4 in the development-branch build). Rows without a version are 0.3.1;
"0.3.0" rows differ from them in the C kernels only; "0.2" rows are the code before version 0.3.0; "at first" is
the integer front end with the 64-bit per-decision part.

| Target, front end | Chunk 10 ms: C / vector kernels | 30 ms | 50 ms |
|---|---|---|---|
| ESP32-S3, float | 586 / 257 | 643 / 314 | 701 / 372 |
| ESP32-S3, float, 0.3.0 | 662 / 257 | 720 / 314 | 777 / 372 |
| ESP32-S3, float, 0.2 | 842 / 257 | 899 / 314 | 957 / 372 |
| ESP32-S3, integer | 868 / 539 | 1 019 / 690 | 1 170 / 841 |
| ESP32-S3, integer, 0.3.0 | 944 / 539 | 1 095 / 690 | 1 246 / 841 |
| ESP32-S3, integer, 0.2 | 1 103 / 519 | 1 249 / 664 | 1 394 / 809 |
| ESP32-S3, integer, at first | 1 183 / 598 | 1 329 / 744 | 1 474 / 889 |
| ESP32-C3, integer | 813 | 950 | 1 086 |
| ESP32-C3, integer, 0.3.0 | 913 | 1 050 | 1 186 |
| ESP32-C3, integer, 0.2 | 1 105 | 1 238 | 1 371 |
| ESP32-C3, integer, at first | 1 198 | 1 330 | 1 467 |
| ESP32-P4, float | 594 / 310 | 661 / 377 | 728 / 444 |
| ESP32-P4, float, 0.3.0 | 695 / 310 | 762 / 377 | 829 / 444 |
| ESP32-P4, float, 0.2 | 900 / 310 | 966 / 377 | 1 033 / 444 |
| ESP32-P4, integer | 813 / 528 | 950 / 665 | 1 086 / 801 |
| ESP32-P4, integer, 0.3.0 | 913 / 528 | 1 050 / 665 | 1 186 / 801 |
| ESP32-P4, integer, 0.2 | 1 106 / 516 | 1 238 / 648 | 1 371 / 781 |

By stage, version 0.3.1 (thousands of instructions):

| Stage | ESP32-S3 | ESP32-C3 | ESP32-P4 |
|---|---|---|---|
| Float front end, per frame | 28.9 | | 33.5 |
| Float front end, per decision | 164.7 | | 190.1 |
| Integer front end, per frame (0.2: 72.8 / 66.4 / 66.4) | 75.4 | 68.3 | 68.3 |
| Integer front end, per decision (0.2: 382.7 / 363.2 / 363.2) | 400.6 | 373.9 | 374.0 |
| Network, C kernels (0.3.0: 468.1 / 471.0 / 471.1; 0.2: 647.9 / 675.8 / 676) | 391.9 | 370.7 | 370.8 |
| Network, vector kernels | 63.1 | | 86.0 |

Per decision the network makes 189 calls of the dot product kernel with 1 344 outputs and 4 683 vectors, and 84
calls of the depthwise kernel with 126 groups of lanes and 1 394 vectors. The P4 vector kernels are longer than
the S3 ones by two instructions per vector (no zero-overhead loop) and by seven per output of a dot product. The
C kernels take 6.6 instructions per multiply-accumulate on RV32IMC (12 before 0.3.0), and from 0.3.1 they make
38 128 multiply-accumulates per decision instead of 48 616: the lanes that only pad the channel counts to
multiples of eight are left out.

What the two steps of version 0.3.1 gave, each measured (network with the C kernels, thousands of instructions
per decision; the forms that were not kept are from the same emulator runs):

| | ESP32-C3 and ESP32-P4 (RV32) | ESP32-S3 (Xtensa) |
|---|---|---|
| 0.3.0 | 471.0 | 468.1 |
| Padding lanes left out | 388.5 | 391.9 (**kept**) |
| and the outputs of a 1x1 convolution in pairs | 370.7 (**kept**) | 408.3 (not kept: off by default on Xtensa) |
| the same with a loop of its own for the last of an odd number of outputs | 365.5 (not kept: 0.5 KB of code for 5 200 instructions) | |
| Outputs in pairs without leaving the padding out | 464.3 | |
| Change, 0.3.0 to 0.3.1 | −21.3 % | −16.3 % |
| Code of the component, 0.3.0 to 0.3.1 | +522 bytes (C3), +800 bytes (P4) | +334 bytes |

Version 0.3.0 had estimated the two steps at 18 % of the network on the ESP32-C3 together (85 000 instructions,
0.6 ms per decision); they gave 21 % (100 300 instructions, 0.67 ms per decision with the code in RAM). The
split was not as estimated: leaving the padding out gives 17.5 %, the pairs 3.8 % on RISC-V and a loss on
Xtensa. The tables of the component grew by 36 bytes (the channel counts of the 13 layers).

### Finer breakdowns from earlier versions

These tables were taken on versions before 0.3.0, from a copy of the code with a timer call between the stages
(which adds about 0.1 to each); they still describe where the instructions go inside the front ends.

Float front end on the ESP32-S3, against the integer front end as it was at first (before the running sums and
the 32-bit rewrite), thousands of instructions:

| Stage | Integer, at first | Float front end |
|---|---|---|
| Per frame: window (with pre-emphasis) | 13.1 | 3.7 |
| Per frame: FFT kernel | 30.3 | 12.9 |
| Per frame: spectrum of the real frame, power, cross term | 16.6 | 5.2 |
| Per frame: mel | 11.2 | 4.2 |
| **Per frame, total** | **71.2** | **26.0** |
| Per 10 ms of audio: sums of the new block | | 3.3 |
| Per decision: mean and standard deviation of the window | 58.1 | 0.8 |
| Per decision: removal of the mean, logarithm | 99.1 | 28.2 |
| Per decision: normalisation of the bands | 85.3 | 31.7 |
| **Per decision, total** (without the four edge frames) | **242.6** | **60.7** |

The per-decision part of the integer front end, 64-bit form against the 32-bit form of version 0.2:

| Stage | ESP32-S3, 64-bit | ESP32-S3, 32-bit | ESP32-C3, 64-bit | ESP32-C3, 32-bit |
|---|---|---|---|---|
| Mean and standard deviation of the window (running sums) | 1.2 | 1.2 | 1.3 | 1.3 |
| Removal of the mean, logarithm | 99.1 | 53.0 | | 54.9 |
| Normalisation of the bands | 85.3 | 50.9 | | 54.1 |
| **Statistics, logarithm, normalisation** | **185** | **105** | **202** | **110** |
| Four edge frames | 278 | 278 | 253 | 253 |
| **Per decision, total** | **463** | **383** | **455** | **363** |

(The 64-bit split was not measured on the ESP32-C3; its sum is the measured total less the edge frames.) What
was left per value of the 1 344 in version 0.2: about 41 instructions for the removal of the mean and the
logarithm (47 in the 27 bands that the mean reaches, 28 in the others, by the compiler output for RV32IMC) and
about 40 for the normalisation (8 for the sums, 15 for the product with the reciprocal; the rest, some 360
instructions per band, is mostly the square root). Version 0.3.0 added about 18 000 instructions per decision on
the ESP32-S3 and 11 000 on the ESP32-C3 to this part (the four edge frames with their exponent, the shifts by
the exponent, the table of the mean term). Three 64-bit divisions per decision remain, in the statistics of the
window (1 300 instructions on the ESP32-C3).

## How good instruction counts are as a predictor

Before the first board run the load on the ESP32-S3 was estimated from the instruction counts with
cycles-per-instruction ratios taken from the esp-dsp benchmark data that Espressif measured on the chip
(`docs/esp_bm_results.csv`, ESP32-S3 rows measured 2025-03, `-O2`; the same functions were built from the same
esp-dsp commit and counted in the emulator) and from the published CoreMark score:

| Class | Rows | Cycles per instruction, calibration | Measured on the board in this port |
|---|---|---|---|
| Integer C loops (`dsps_fft2r_sc16_ansi` 64 to 1024 points, `dsps_dotprod_s16_ansi`, `dspm_mult_s16_ansi`, `dspi_dotprod_*_ansi`) | 15 | 1.00 to 1.05 | 1.04 to 1.09 (C kernels; 1.09 in version 0.3.1), 1.10 (integer front end) |
| Integer assembly, base instructions (`dsps_dotprod_s16`, MAC16) | 1 | 1.05 | |
| Vector assembly (`dsps_fft2r_sc16`, `dspm_mult_s16`, `dspi_dotprod_*`, ESP32-S3 versions) | 13 | 1.05 to 1.43 (one more row, 8x8 with offset: 2.57) | 1.35 (vector kernels) |
| Float assembly: `dsps_fft4r_fc32`, the kernel used here / `dsps_fft2r_fc32` | 2 | 1.02 / 1.09 | 1.17 per frame and 1.27 per decision for the float front end, |
| Float C loops: `dsps_fft4r_fc32_ansi` / `dsps_fft2r_fc32_ansi` | 2 | 1.36 / 1.50 | which is the assembly FFT and float C together |
| CoreMark, 613.86 at 240 MHz as published, `-O2` and the ESP-IDF default flags here, flags of the published run unknown | 1 | 1.34 | |

The estimate for the float front end made from these ratios, and what the board gave (load of one core; the
C-kernel columns are for the C kernels of version 0.2):

| Chunk | Vector kernels: estimate | measured | C kernels (0.2): estimate | measured |
|---|---|---|---|---|
| 10 ms | 12.7 to 14.5 % | 13.7 % | 37 to 39 % | 38.3 % |
| 30 ms | 5.2 to 5.8 % | 5.5 % | 13.3 to 14.0 % | 13.7 % |
| 50 ms | 3.7 to 4.1 % | 3.9 % | 8.5 to 9.0 % | 8.8 % |

All six measurements were inside the estimated ranges. The one class that was off on the ESP32-S3 is the integer
front end, measured at 1.10 cycles per instruction against the 1.00 to 1.05 of the integer C rows (64-bit
arithmetic and table look-ups are not what those rows do). On the ESP32-C3 no such calibration existed, and the
guess was 13 % too low (see above). On the ESP32-P4 the ratios measured on the ESP32-S3 were used as the upper
end and held as one: every stage was 4 to 11 % below them ([above](#estimate-against-measurement)). In short:
with calibration data of the same chip, or with the same stages measured on a slower-per-instruction chip as a
ceiling, the counts predicted the time within the stated range; without either, not.

## What was not done

The integer FFT (four edge frames per decision, 273 000 instructions on the ESP32-C3) was not optimised beyond
its first form; with the network at 371 000 instructions it is now the largest single item of a decision on that
chip after the network. `KILOVAD_PLACE_IN_RAM` was not measured on the ESP32-S3. The two steps for the C kernels
that this section listed in version 0.3.0 are done: see [Instruction counts](#instruction-counts).

## How to reproduce

With the ESP-IDF environment exported and a test recording (`test.pcm`: raw 16-bit mono 16 kHz; the figures
above used 11.5 s of speech from the TEN VAD test set). `KILOVAD_PYTHON` / `PYTHON` is a Python with `numpy`.
Details of the variables and of the console connectors: [HARDWARE.md](./HARDWARE.md).

| Numbers | Command |
|---|---|
| ESP32-S3 board, both front ends, C and vector kernels, stages | `make run-board PORT=<port> CHIP=esp32s3 TEST_PCM=<file> BUILD=<dir>` |
| ESP32-C3 board, code in flash | `make run-board PORT=<port> CHIP=esp32c3 CONSOLE=usb TEST_PCM=<file> BUILD=<dir>` |
| ESP32-C3 board, code in RAM | the same with `IN_RAM=1` |
| ESP32-P4 board, both front ends, C and vector kernels, stages, clock | `make run-board PORT=<port> CHIP=esp32p4 TEST_PCM=<file> BUILD=<dir>` |
| ESP32-P4 board, code in RAM | the same with `IN_RAM=1` |
| Instruction counts, ESP32-S3 and ESP32-C3 | `make run-qemu CHIP=esp32s3 TEST_PCM=<file> BUILD=<dir>`; `CHIP=esp32c3` |
| Instruction counts, ESP32-P4 | `make test-build CHIP=esp32p4 FRONTEND=float` (and `integer`), then the emulator by hand: [HARDWARE.md](./HARDWARE.md#esp32-p4-board-and-emulator) |
| Flash and static RAM of the component | `python -m esp_idf_size --archives <build dir>/*.map`, the row `libkilovad.a` |
| Heap per detector | the field `heap` of the `KV run` lines of any of the runs above |
| ESP32-S3 with the larger caches, next to VADNet | [COMPARISON.md](./COMPARISON.md#how-to-reproduce) |

Each run prints its tables at the end (`time per decision`, `stages`) and leaves `console.log` and `check.log`
in the build directory; in QEMU the unit of the same tables is thousands of instructions. The line `KV fft` of
the log times the FFT kernel on its first two calls, with cold caches (147 µs per call on the ESP32-S3 board
against 12 900 instructions); it is there for the comparison of the values, not as a timing. The timing of the
FFT is the line `KV fftbench` (64 calls of each FFT with warm caches), and `KV clock` is the cycle counter of
the CPU over 200 ms of `esp_timer`; both were added with the ESP32-P4 measurements and are not in the logs of
the other two boards.

The figure is `img/kilovad-time-per-decision.svg`, generated from `img/kilovad-time-per-decision.chart.json` by
`tools/render_figures.sh`.
