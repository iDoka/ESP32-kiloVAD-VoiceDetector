# kiloVAD port: verification

What was checked, where it ran, what came out, and how to run it again. Design: [DESIGN.md](./DESIGN.md); timing:
[BENCHMARK.md](./BENCHMARK.md); comparison with other detectors: [COMPARISON.md](./COMPARISON.md).

## The chain of references

1. **The float original**: the kiloVAD 2.1k checkpoint run by the reference code of the playground
   (`vad-compare/scripts`, PyTorch). It defines what "correct" means; the port is allowed to differ from it only
   by rounding.
2. **The Python model** `tools/kvq.py`: a bit-true model of the C core in numpy, with both front ends. It works on
   a whole recording at once, so it is also an independent check of the streaming logic of the C code. Its
   distance from the float original is measured as quality (share of decisions that differ, AUC, recall and false
   positive rate).
3. **The C core on a host** (`host/`, the same sources as the component): compared with the Python model score
   for score, with `==`.
4. **The C core on a target** (`test_apps/pipeline` in an emulator or on a board): compared with the Python
   model score for score.

The integer front end has to equal the model everywhere. The float front end has to equal it where the FFT is
the C one (host; the plain C FFT of the test on a target); with the assembly FFT of esp-dsp the scores may differ
in the last digits, and `tools/check_target.py` accepts a build if no score is further than 0.01 logit units from
the model (four times the largest difference seen).

## Checks of version 0.3.3

Version 0.3.3 changed comments only: the SPDX lines at the top of the source files and the banner that
`tools/gen_tables.py` writes. After the change (31.12.2026): the tables were generated again and differ from
those of 0.3.2 in the banner only (`tools/kilovad_q.json` is the same file byte for byte); both host checks
passed (`make check`: integer and float front end bit-exact with the model); `make test-build-all` (ESP32-S3
and ESP32-P4 with both front ends, ESP32-C3 integer) and `make example` built without a warning. Nothing was
run in an emulator or on a board for this version, and `test_apps/compare` was not built; the rows below are
those of 0.3.2 and earlier.

## Checks of version 0.3.2

Version 0.3.2 changed no code of the detector. It adds the runs on an ESP32-P4 board (31.12.2026; the rows
marked **ESP32-P4 board** in the boards table), a clock measurement and an FFT timing in `test_apps/pipeline`
with their lines in `tools/check_target.py`, and the ESP32-P4 configuration of `test_apps/compare`. The host
checks, the emulator runs of the ESP32-S3 and ESP32-C3 builds and the ESP32-P4 board runs were made with the
final sources of 0.3.2 (all passed, with the figures of the tables below); the ESP32-P4 emulator rows and the
rows of the ESP32-S3 and ESP32-C3 boards are those of 0.3.1: same code of the detector, the test application
has two more lines of output since.

## Checks of version 0.3.1

Version 0.3.1 changed the C kernels, the layer tables (one more field per layer) and the kernel self-test; its
scores are those of 0.3.0. All rows below were run again with the final code of 0.3.1, except the last row of
the boards table, which says what it ran.

### Host

| Check | Result |
|---|---|
| Integer front end (`-Wall -Wextra -Wshadow -Wconversion`, no warnings) against the Python model: TEN VAD test set, 30 files, chunks of 10, 20, 30, 50, 70, 170, 180 and 200 ms | 60 055 decisions, 0 differ |
| The same on every tenth ESC-50 clip (200 clips), chunks of 30 and 50 ms | 51 400 decisions, 0 differ |
| The same on levels and synthetic signals, chunks of 10, 30 and 70 ms: eight test recordings attenuated by 0 to 80 dB with DC offsets up to full scale, and twelve synthetic signals (silence, constants 1, −32768 and 12345, noise of one LSB, three LSB on a DC of 700, full-scale noise, full-scale squares at 8 kHz and 100 Hz, bursts between silence, a growing sine, one click) | 9 880 decisions, 0 differ |
| esp-sr shaped interface against a Python replica, 6 configurations (modes 0 to 4, chunks 10, 30, 50 ms, three pairs of trigger lengths), test set | 62 873 states, 0 differ |
| Float front end with the C FFT of esp-dsp 1.8.2, no fused multiply-add: the same four checks against the float32 model | 60 055 + 51 400 + 9 880 decisions and 62 873 states, 0 differ |
| Saturated activations in those runs | none |
| Integer front end with the byte table instead of count-leading-zeros (`-DKILOVAD_MSB_TABLE`, as the ESP32-C3 build): the whole check | 121 335 decisions and 62 873 states, 0 differ |
| Integer and float front end with the outputs of a 1x1 convolution computed one at a time (`-DKILOVAD_PW_PAIRS=0`, the form of the Xtensa builds; the default host build computes them in pairs, the form of the RISC-V builds): the whole check with each | 121 335 decisions and 62 873 states each, 0 differ |
| Integer and float front end under the undefined-behaviour and address sanitisers (`-O1 -fsanitize=undefined,address -fno-sanitize-recover=all`): the whole check with each | 121 335 decisions and 62 873 states each, 0 differ, no report of a sanitiser |

### Emulators

Instruction counting on (`-icount shift=0`); recording of 11.5 s of speech; chunks of 10, 30 and 50 ms, each with
the C kernels and with the vector kernels (where the chip has them). The kernel self-test makes 256 comparisons:
64 rounds, both kernels, each without and with a channel count in `cfg`; on the ESP32-S3 the C kernels compute
the outputs of a 1x1 convolution one at a time, on the ESP32-P4 in pairs.

| Check | Result |
|---|---|
| ESP32-S3, integer front end, QEMU release esp_develop_9.2.2_20260417 | kernel self-test 0; 6 x (1 133, 378 or 227) decisions, 0 differ; 384 interface states, 0 differ |
| ESP32-S3, float front end, same QEMU | plain C FFT against the model: 0 of 1 024 words differ; assembly FFT against plain C: 814 of 1 024 words differ, by at most 9.4e-8 of the largest value; scores: 47 / 12 / 6 of 1 133 / 378 / 227 differ, at most 0.0023 logit units, 0 decisions change; the same with C and vector kernels; 384 states, 0 differ |
| ESP32-C3, integer front end, RISC-V QEMU of the same release | 6 x (1 133, 378 or 227) decisions, 0 differ (the test runs every chunk size twice; on this chip both passes use the C kernels); 384 states, 0 differ |
| ESP32-P4, integer front end, vector kernels, QEMU built from the development branch ([HARDWARE.md](./HARDWARE.md)) | kernel self-test 0; 6 x (1 133, 378 or 227) decisions, 0 differ; 384 states, 0 differ |
| ESP32-P4, float front end with the P4 assembly FFT of esp-dsp, same emulator | the figures of the ESP32-S3: plain C FFT equal to the model, 47 / 12 / 6 scores differ by at most 0.0023, 0 decisions change, equal for C and vector kernels; 384 states, 0 differ |

### Boards

| Check | Result |
|---|---|
| **ESP32-S3 board** (chip revision v0.2, 240 MHz), integer front end: C and vector kernels, chunks of 10, 30 and 50 ms, against the Python model | 6 x (1 133, 378 or 227) decisions, 0 differ; 384 interface states, 0 differ |
| **ESP32-S3 board**, float front end: plain C FFT compiled without fused multiply-add (`test_apps/pipeline/main/ref_fft.c`) against the model's FFT, 2 x 512 words | 0 differ: the chip computes single-precision additions and multiplications as the model does |
| the assembly FFT of esp-dsp against that plain C FFT, same input | 814 of 1 024 words differ, by at most 9.4e-8 of the largest value |
| scores of the float front end against the model, same recording | chunk 10 ms: 47 of 1 133 scores differ, largest difference 0.0023, rms 0.00013 (logit units), 0 decisions change at probability 0.5; chunk 30 ms: 12 of 378, 0.0023, rms 0.00018, 0 change; chunk 50 ms: 6 of 227, 0.0011, rms 0.00007, 0 change; the same with C and with vector kernels; 384 interface states, 0 differ |
| Kernel self-test on the ESP32-S3 board | 0 differences in 256 comparisons |
| **ESP32-C3 board** (chip revision v0.4, 160 MHz), integer front end, C kernels, code in flash and code in RAM (`CONFIG_KILOVAD_PLACE_IN_RAM`) | 6 x (1 133, 378 or 227) decisions, 0 differ, and 384 interface states, 0 differ, in each of the two builds |
| **ESP32-P4 board** (chip revision v3.2, 400 MHz), kernel self-test: the vector kernels of `kilovad_kernels_p4.S` against the C kernels in their paired form, at the start of each of 20 runs (ten per front end: six with the code in flash, four with the code in RAM) | 0 differences in 256 comparisons, every time; no instruction trapped |
| **ESP32-P4 board**, integer front end: C and vector kernels, chunks of 10, 30 and 50 ms, against the Python model; code in flash (six runs) and in RAM (four runs) | 6 x (1 133, 378 or 227) decisions, 0 differ; 384 interface states, 0 differ; in every run |
| **ESP32-P4 board**, float front end: plain C FFT (`ref_fft.c`) against the model's FFT, 2 x 512 words | 0 differ |
| the ESP32-P4 assembly FFT of esp-dsp against that plain C FFT, same input | 814 of 1 024 words differ, by at most 9.4e-8 of the largest value |
| scores of the float front end against the model, same recording; code in flash (six runs) and in RAM (four runs) | the figures of the ESP32-S3 board and of the emulator: 47 of 1 133 scores differ (largest difference 0.0023, rms 0.00013), 12 of 378 (0.0023, 0.00018), 6 of 227 (0.0011, 0.00007), 0 decisions change at probability 0.5; the same with C and vector kernels; 384 interface states, 0 differ; in every run |
| **ESP32-P4 board**, `test_apps/compare` with esp-sr 3.0.0, PSRAM enabled: kiloVAD over the whole TEN VAD test set, float front end, vector kernels | 25 654 / 8 551 / 5 138 scores for chunks of 10 / 30 / 50 ms and the interface states of the five modes: every score and every state equal to those of the ESP32-S3 board, bit for bit (so the same quality figures: AUC 0.9311 / 0.9301 / 0.9299); `clean()` against a new instance: 0 of 1 206 states differ. VADNet in the same run does not repeat its ESP32-S3 states exactly: 6 to 18 of 8 184 frames differ per pass without trigger lengths ([COMPARISON.md](./COMPARISON.md#on-an-esp32-p4-board)) |
| **ESP32-S3 board**, `test_apps/compare` (built with esp-sr 3.0.0: the types of the interface come from the esp-sr headers): kiloVAD over the whole TEN VAD test set, float front end, vector kernels | run with 0.3.0: quality figures equal to the host evaluation of the float front end (AUC 0.9311 / 0.9301 / 0.9299 for chunks of 10 / 30 / 50 ms; recall 96.60 %, false positive rate 43.54 % at 0.5 and chunk 30 ms); `clean()` against a new instance: 0 states differ. The test set attenuated by 40 dB was run with 0.3.0 and again with 0.3.1 (built from the sources one edit before the final ones; that edit touched only the paired form of the C kernels, which an Xtensa build does not compile): kernel self-test 0, the same scores and states in both runs, `clean()` 0 states differ |

The chip's floating-point unit and its fused multiply-add round as the emulator's do: the figures of the float
front end on the board are the same as in QEMU, bit for bit. That holds for the ESP32-S3 and for the ESP32-P4;
and although the two chips use different assembly FFT kernels of esp-dsp, their scores over the whole test set
are equal bit for bit.

### Builds

| Check | Result |
|---|---|
| `examples/mic_vad` (ESP32-S3, float front end) | builds; not run |
| `make tables` | `kilovad_tables.c` differs from that of 0.3.0 in the 13 layer structures only (one more number each); no weight, bias or shift changed |
| Test application for the ESP32-S3, ESP32-C3 and ESP32-P4 through the `Makefile` (`make test-build`) | builds |
| Component manager: `espressif/esp-dsp` 1.8.2 and `espressif/esp-sr` 3.0.0 resolved from the registry by the build of `test_apps/compare` (ESP32-S3) | builds, runs on the board |

## Quality against the float original

Measured with version 0.3.0. Version 0.3.1 is compared with the same Python model and equals it score for score,
so these figures are its figures too.

`tools/evaluate.py`: common 10 ms grid, answer delay chosen for the best AUC; ESC-50 is all 2 000 clips, share of
decisions reported as speech.

| | Float original | Integer front end | Float front end |
|---|---|---|---|
| Decisions that differ from the original, test set, chunk 10 / 30 / 50 ms, threshold 0.5 | | 0.058 / 0.082 / 0.000 % | 0.062 / 0.082 / 0.019 % |
| the same at the thresholds 0.7626 and 0.9029 | | 0.000 to 0.058 % | 0.000 to 0.051 % |
| Decisions that differ from the original, ESC-50, chunk 50 ms, thresholds 0.5 / 0.7626 / 0.9029 | | 0.126 / 0.068 / 0.026 % | 0.134 / 0.066 / 0.024 % |
| AUC, chunk 10 ms (delay 80 ms) | 0.9311 | 0.9311 | 0.9311 |
| AUC, chunk 30 ms (delay 90 ms) | 0.9301 | 0.9301 | 0.9301 |
| AUC, chunk 50 ms (delay 100 ms) | 0.9300 | 0.9299 | 0.9299 |
| Recall / false positive rate at 0.5, chunk 30 ms | 96.59 / 43.23 % | 96.60 / 43.54 % | 96.60 / 43.54 % |
| Recall / false positive rate with the demo hysteresis, chunk 30 ms | 85.88 / 13.24 % | 85.91 / 13.24 % | 85.89 / 13.24 % |
| False positive rate at 90 % recall, chunk 50 ms | 19.79 % | 19.79 % | 19.79 % |
| ESC-50 at the threshold of 90 % recall, chunk 50 ms | 14.66 % | 14.67 % | 14.68 % |
| ESC-50 with the demo hysteresis, chunk 50 ms | 7.22 % | 7.25 % | 7.25 % |

The float model itself is sensitive at this level: adding a DC offset of 100 LSB to the input changes 1.1 % of
its decisions.

The same test set with the input attenuated (`tools/evaluate_levels.py`; int16 samples scaled and rounded; chunk
30 ms, 8 551 decisions; decisions that differ from the float original on the same input at 0.5, and AUC at a
delay of 90 ms):

| Input level | Float original, AUC | Integer front end | Float front end | Integer front end before 0.3.0 |
|---|---|---|---|---|
| 0 dB | 0.9301 | 0.082 %, 0.9301 | 0.082 %, 0.9301 | 0.082 %, 0.9301 |
| −20 dB | 0.9316 | 0.105 %, 0.9316 | 0.105 %, 0.9316 | 0.468 %, 0.9310 |
| −40 dB | 0.9324 | 0.117 %, 0.9324 | 0.117 %, 0.9324 | 1.895 %, 0.9292 |

The two front ends differ from each other in 0.000 / 0.047 / 0.023 % of the decisions at 0 / −20 / −40 dB
(before 0.3.0: 0.023 / 0.456 / 1.918 %). What changed in 0.3.0 and why:
[DESIGN.md, section 5](./DESIGN.md#5-format-change-in-version-030-block-exponent).

The esp-sr shaped interface on the same data (integer front end, chunk 30 ms; recall / false positive rate on the
test set with the best delay; ESC-50 as share of chunks in speech):

| Mode | 128 ms / 1000 ms (the esp-sr defaults) | ESC-50 | 60 ms / 240 ms |
|---|---|---|---|
| 0 | 99.8 / 89.3 % | 58.1 % | 99.7 / 75.2 % |
| 1 | 98.6 / 77.8 % | 17.4 % | 95.6 / 36.1 % |
| 2 | 96.8 / 75.4 % | 8.8 % | 93.4 / 29.8 % |
| 3 | 94.2 / 72.3 % | 4.2 % | 90.0 / 22.6 % |
| 4 | 90.3 / 65.2 % | 1.6 % | 82.8 / 15.2 % |

(Before 0.3.0 the ESC-50 column read 58.2 / 17.5 / 9.0 / 4.3 / 1.6 % of chunks, with 81.7 / 37.4 / 20.6 / 11.2 /
4.8 % of the clips having any speech; with trigger lengths of 60 / 240 ms 53.5 / 13.5 / 9.4 / 5.2 / 2.2 % of
chunks and 96.1 / 55.6 / 45.8 / 32.2 / 17.8 % of clips.) With the float front end every figure of this table
stays within 0.2 percentage points.

The one-second hold of the esp-sr defaults keeps the state in speech across the pauses of the test recordings,
which the labels count as non-speech; that is what the high false positive rates of the first column show.

## Earlier checks, not repeated

These were run on earlier versions of the code and are kept for the record. The code they covered was either
not changed since or was replaced and re-verified by the checks above.

| Check (version) | Result |
|---|---|
| 0.2: the integer front end after the rewrite of its per-decision part in 32-bit operations, old against new code in one host program (a test kept outside this folder, new code under the undefined-behaviour sanitiser): 3 840 states from synthetic input (silence, constant full scale, noise, square waves, clicks, bursts at twelve levels) and 6 120 states with random cache contents of every magnitude; the reciprocal for all 16.8 million divisors of its fast path; square root, logarithm and the high-word product on 20 million random values each | features and logarithms equal in every case. The per-decision code changed again in 0.3.0; the reciprocal, square root and logarithm routines did not |
| 0.2: ESP32-P4 kernel self-test with each of the eight rounding modes set in the CFG register beforehand (emulator) | 0 differences, register restored; without the kernel's protection the self-test reports 55 to 58 of 128 comparisons under six of the modes. The P4 kernels did not change since |
| 0.2: board, emulator and host checks of the integer front end with the fixed formats | all equal to the model of that version (0.2: 111 455 decisions and 62 873 states on the host) |
| 0.1: component manager resolving `espressif/esp-dsp` 1.8.2 for a project of its own, component compiled against it (not linked) | no errors; superseded by the build of `test_apps/compare` above |

## How to rerun

Everything goes through the `Makefile` at the top of the folder (`make help`); the commands behind the targets
are given for use by hand. `PY="python -I -B"` (isolated mode, no bytecode files next to the sources); the Python
used needs `numpy` and, for everything that involves the float original, `torch` and the playground
(`--playground DIR` or `KILOVAD_PLAYGROUND`).

```sh
# host build: integer front end, and with ESP_DSP_DIR (a checkout of esp-dsp v1.8.2) also the float front end
make host ESP_DSP_DIR=/some/scratch/esp-dsp BUILD=/some/scratch/build
#   = make -C host BUILD=/some/scratch/build/host ESP_DSP=/some/scratch/esp-dsp

# both bit-exact checks (about ten minutes each)
make check ESP_DSP_DIR=/some/scratch/esp-dsp BUILD=/some/scratch/build
#   = $PY tools/check_bitexact.py --cli /some/scratch/build/host/kilovad_cli   --work /some/scratch/build/check-int
#     $PY tools/check_bitexact.py --cli /some/scratch/build/host/kilovad_cli_f --work /some/scratch/build/check-float

# variants of the host build
make -C host BUILD=/some/scratch/tab DEFS=-DKILOVAD_MSB_TABLE
make -C host BUILD=/some/scratch/san OPT="-O1 -g -fsanitize=undefined,address -fno-sanitize-recover=all" \
     LDFLAGS="-fsanitize=undefined,address"

# quality against the float original
make quality BUILD=/some/scratch/build          # = $PY tools/evaluate.py --cli .../kilovad_cli --work ...
$PY tools/evaluate.py --cli /some/scratch/build/host/kilovad_cli_f --work /some/scratch/work
$PY tools/evaluate.py --cli /some/scratch/build/host/kilovad_cli --work /some/scratch/work --variants
make levels                                      # = $PY tools/evaluate_levels.py   (0, -20, -40 dB)

# tables from the checkpoint (restricted loader of the playground; never a plain unpickle)
$PY tools/calibrate.py && make tables            # = $PY tools/gen_tables.py

# a board, or QEMU, in one command (HARDWARE.md has the details and the variables)
make run-board PORT=/dev/ttyUSB0 TEST_PCM=/some/scratch/test.pcm BUILD=/some/scratch/build
make run-board PORT=/dev/ttyACM0 CHIP=esp32c3 CONSOLE=usb [IN_RAM=1] TEST_PCM=... BUILD=...
make run-board PORT=/dev/ttyUSB0 CHIP=esp32p4 [IN_RAM=1] TEST_PCM=... BUILD=...
make run-qemu CHIP=esp32s3 TEST_PCM=/some/scratch/test.pcm BUILD=/some/scratch/build      # or CHIP=esp32c3
#   = KILOVAD_TARGET=... tools/run_board.sh PORT|qemu BUILD_DIR

# the ESP32-P4 in the development-branch emulator: by hand, see HARDWARE.md
# kiloVAD and VADNet on one board: see COMPARISON.md
```

`evaluate.py` labels the binary it was given "fixed point" whichever front end it has. The test recording
`test.pcm` is any 16 kHz mono 16-bit raw file; the runs above used 11.5 s of speech from the test set.

## Not verified

- **Boards.** One board per chip, one chip revision each (ESP32-S3 v0.2, ESP32-C3 v0.4, ESP32-P4 v3.2), one
  clock and flash configuration, the detector alone on its core. The microphone example was compiled, not run.
- **ESP32-P4.** Revisions 3.0 and 3.1 were not run; chip revisions before 3.0 get the C kernels and a 360 MHz
  clock and were not built. The protection of the depthwise kernel against a foreign rounding mode in the CFG
  register was exercised in the emulator only; on the board the register had its reset value. The second core
  was idle in every run.
- **Other targets** were not built; the float front end on the ESP32 was not built.
- **Float front end.** The difference between the assembly FFT and the model was measured on one recording of
  11.5 s (and, indirectly, by the quality figures of the whole test set on the board). The float front end has
  no self-test and no fallback. Not checked at input levels other than 0, −20 and −40 dB, nor on inputs that
  drive a float out of range (int16 input cannot).
- **`CONFIG_DSP_ANSI`** (the C version of the esp-dsp FFT on a target) was not tried; see
  [HARDWARE.md](./HARDWARE.md).
- **Other tasks on the same core**: coexistence with tasks that use the floating-point unit or the vector unit
  (cost of the lazy save), and with library code that changes the CFG register of the P4 vector extension while
  a kernel runs in another task (the register is not per task).
- **`CONFIG_KILOVAD_PLACE_IN_RAM`** was run on the ESP32-C3 and on the ESP32-P4, not on the ESP32-S3.
- **Interface assumptions** marked in the interface table of [DESIGN.md](./DESIGN.md): channel layout of
  multi-channel input, rounding of the trigger times to chunks. Only one channel was exercised on a target.
- **Calibration data.** The number formats were calibrated on ten of the thirty test recordings and a fifth of
  ESC-50, so the quality figures are not from held-out data; no activation saturated on the rest.
- **Real microphones.** Input gain, DC offset and microphone noise on real hardware. The model is
  level-normalised but sensitive to DC.
- **The comparison with VADNet** has limits of its own, listed in [COMPARISON.md](./COMPARISON.md).
