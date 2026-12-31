# The port of voice activity detector kiloVAD for ESP32-S3, ESP32-C3 and ESP32-P4

Russian version: [README.md](./README_ru.md).

A port of the kiloVAD 2.1k voice activity detector (a convolutional network of 2 100 parameters on a 200 ms
window of 16 kHz audio) as an ESP-IDF component in plain C. It takes 16-bit samples and gives, for every chunk of
10 to 200 ms, a score for "speech in the last 200 ms".

![Time per decision, flash, internal RAM and PSRAM on an ESP32-S3, kiloVAD and VADNet](./img/kilovad-vadnet-cost-s3.svg)

kiloVAD next to VADNet, the voice activity detector of Espressif's esp-sr, measured on one ESP32-S3 board.
kiloVAD takes 24 % less processor time, 94 % less flash and 89 % less memory in all (internal RAM and PSRAM
together): it needs no PSRAM and takes 67 % more internal RAM. Details are in [COMPARISON.md](./COMPARISON.md).

**What it is.**

- One component, `components/kilovad`, with two interfaces: a small core (`kilovad.h`: samples in, score out)
  and an interface shaped like the VADNet of [esp-sr](https://github.com/espressif/esp-sr)
  (`kilovad_vadn.h`: an `esp_vadn_iface_t` with modes, thresholds and trigger lengths).
- The published model computed exactly: the same front end and the same weights, in 16-bit fixed point for the
  network. The front end exists twice: single-precision float with the radix-4 FFT of
  [esp-dsp](https://github.com/espressif/esp-dsp) (default on chips with a floating-point unit: ESP32-S3,
  ESP32-P4), and integers only (ESP32-C3 and any chip without one).
- The two convolution kernels of the network also written with the vector instructions of the ESP32-S3 and of
  the ESP32-P4, checked against the C kernels at start-up.
- A bit-true Python model of the whole detector, and scripts that check the C code against it on a host, in
  emulators and on boards.


## Status

Version 0.3.2, ESP-IDF v5.5.7. The figures are measured unless they are
marked as an estimate; the documents say how.

| | ESP32-S3 (board, 240 MHz) | ESP32-C3 (board, 160 MHz) | ESP32-P4 (board, chip revision v3.2, 400 MHz) |
|---|---|---|---|
| Front end / kernels | float / vector | integer / C | float / vector |
| Scores against the Python model | 4 % differ by at most 0.0023 logit units, no decision changes; integer front end: all equal | all equal | as on the ESP32-S3; integer front end: all equal |
| Time per decision, chunk 10 / 30 / 50 ms | 1.37 / 1.66 / 1.94 ms | 7.43 / 8.69 / 9.97 ms | 0.93 / 1.12 / 1.30 ms |
| Load of one core | 13.7 / 5.5 / 3.9 % | 74 / 29 / 20 % | 9.3 / 3.7 / 2.6 % |
| Heap per detector | 34 484 bytes | 48 420 bytes | 34 484 bytes |
| Flash (code and tables of the component) | 22.2 KB | 22.2 KB | 24.1 KB |

![Speech found at three input levels and false triggers at equal recall, kiloVAD and VADNet](./img/kilovad-vadnet-accuracy.svg)

The two panels answer different questions with different settings. Left: each detector as `create()` leaves it,
in its mode 1, with the trigger lengths of the esp-sr audio front end (128 ms of speech to switch on, 1000 ms of
pause to switch off); with that rule kiloVAD reports 78 % and VADNet 81 % of the pauses of this test set as
speech. Right: a decision per frame, both detectors set to the same recall of 90.5 %.

The numbers of this figure and how they were measured are in [COMPARISON.md](./COMPARISON.md).

- **Accuracy.** The port differs from the float original in 0.00 to 0.08 % of the decisions on the TEN VAD
  test set, with either front end, and in 0.11 to 0.12 % when the input is attenuated by 20 or 40 dB
  ([VERIFICATION.md](./VERIFICATION.md)). AUC on that set 0.930 (chunk 30 ms).
- **Against Espressif's VADNet** (`vadnet1_medium` of esp-sr 3.0.0, measured on the same ESP32-S3 board and the
  same recordings): at equal recall kiloVAD reports about half as many pauses between speech as speech (at
  90.5 % recall 21.3 % against 40.5 %); on noise without speech (a sample of ESC-50) the two are about equal
  (14.8 % against 16.0 %). With the input 40 dB quieter kiloVAD keeps its curve; VADNet reaches 85.6 % recall
  at most and, with the energy gate it is created with (−60 dBFS), finds a third of the speech (recall 34 %
  against 89 to 100 % in the modes of kiloVAD). kiloVAD takes 1.64 ms per 30 ms where VADNet takes 2.29 ms per 32 ms, and needs
  34 KB of internal RAM and no PSRAM where VADNet needs 21 KB and 306 KB of PSRAM
  ([COMPARISON.md](./COMPARISON.md)).
- **On the ESP32-C3** a decision every 10 ms takes three quarters of the core; a decision every 30 or 50 ms
  takes 29 % or 20 %. `CONFIG_KILOVAD_PLACE_IN_RAM` takes another 10 to 11 % off
  ([BENCHMARK.md](./BENCHMARK.md)).
- **On the ESP32-P4** (measured on a board with a chip of revision v3.2) a decision takes 0.93 to 1.30 ms: 9.3 %
  of one core for a decision every 10 ms, 3.7 % every 30 ms, 2.6 % every 50 ms. The vector kernels and the
  assembly FFT, written against the manual and an emulator, passed on the chip without a change, and the
  estimates made before the board contained every measured value
  ([BENCHMARK.md](./BENCHMARK.md#estimate-against-measurement)). Next to VADNet on the same board the order
  depends on the L2 cache of the chip: VADNet takes 1.88 ms per 32 ms with the default 128 KB and 1.07 ms with
  512 KB, kiloVAD 1.12 ms per 30 ms with either ([COMPARISON.md](./COMPARISON.md#on-an-esp32-p4-board)).

## Documents

| File | Content |
|---|---|
| [README.md](./README.md) | This file: what the component is, how to use it, options, interface |
| [DESIGN.md](./DESIGN.md) | How the model is computed: both front ends, fixed-point formats and their change in 0.3.0, network arithmetic, kernels, the esp-sr shaped interface in full, memory, table generation |
| [VERIFICATION.md](./VERIFICATION.md) | Every check that was run, its result, how to rerun it; quality against the float original; what is not verified |
| [BENCHMARK.md](./BENCHMARK.md) | Time, load, instruction counts, heap and flash per chip, with the conditions and the commands |
| [COMPARISON.md](./COMPARISON.md) | kiloVAD against the VADNet of esp-sr on one board, and against the WebRTC VAD of esp-sr from a host study |
| [HARDWARE.md](./HARDWARE.md) | Chips and how far each was taken, running the test on a board, console connectors, threads, floating-point unit, vector unit, the ESP32-P4 board and emulator, code in RAM |
| [CHANGELOG.md](./CHANGELOG.md) | Versions |
| [LICENSE.txt](./LICENSE.txt) | MIT licence of the port's own code; the weights are under CC BY-NC 4.0 ([Licences](#licences)) |

Russian copies: [README_ru.md](./README_ru.md), [BENCHMARK_ru.md](./BENCHMARK_ru.md),
[COMPARISON_ru.md](./COMPARISON_ru.md).

## Quick start

Add the component to a project: copy `components/kilovad` into the project's `components/` folder, or point
`EXTRA_COMPONENT_DIRS` at `components/` of this folder in the project's `CMakeLists.txt`:

```cmake
set(EXTRA_COMPONENT_DIRS "/path/to/ESP32-kiloVAD/components")
```

and require it from the component that uses it (`PRIV_REQUIRES kilovad`). The component depends on esp-dsp 1.8.2
(`idf_component.yml`), which the ESP-IDF component manager fetches at the first build; a build without the
manager needs a checkout of that release among the component directories. Nothing else is needed: the model is
compiled in (no model partition), and the tables are checked in.

The core, when the application does its own post-processing:

```c
#include "kilovad.h"

kilovad_t *vad = kilovad_create(0);            /* 0: the configured chunk; 1..20: frames of 10 ms */
const int chunk = kilovad_chunk_samples(vad);  /* 480 samples = 30 ms by default */
int16_t samples[480];

for (;;) {
    read_audio(samples, chunk);                /* 16 kHz, mono, 16 bit */
    int32_t score;                             /* logit(speech) - logit(non-speech), Q16 */
    if (kilovad_process(vad, samples, &score)) {        /* 0 until 200 ms have been seen */
        const float p = kilovad_score_to_prob(score);   /* probability of speech */
        const int speech = p > KILOVAD_PROB_ON;         /* or compare the score with a precomputed one */
    }
}
kilovad_destroy(vad);
```

The esp-sr shaped interface, with thresholds and trigger lengths; code written for VADNet runs after the handle
is replaced:

```c
#include "kilovad_vadn.h"

const esp_vadn_iface_t *vadn = &kilovad_vadn_iface;           /* or KILOVAD_VADN_HANDLE */
model_iface_data_t *vad = vadn->create("kilovad", VAD_MODE_1, 1, 128, 1000);
const int chunk = vadn->get_samp_chunksize(vad);              /* 480 samples = 30 ms by default */
...
vad_state_t state = vadn->detect(vad, samples);               /* VAD_SPEECH or VAD_SILENCE */
...
vadn->destroy(vad);
```

A complete application with an I2S microphone is in `examples/mic_vad` (compiled, not run on a board).

From this folder, with the ESP-IDF environment exported (`. $IDF_PATH/export.sh`):

```sh
make help                                              # all targets
make test-build CHIP=esp32s3 TEST_PCM=/some/dir/test.pcm          # build the test application
make run-board PORT=/dev/ttyUSB0 TEST_PCM=/some/dir/test.pcm      # build, flash, run, compare with the model
make example                                           # build examples/mic_vad
make host check ESP_DSP_DIR=/some/dir/esp-dsp          # host build and both bit-exact checks (needs the playground)
make clean                                             # remove everything temporary
```

Build directories are outside the source tree (`BUILD`, default under `$TMPDIR`).

## Interface

### Core: `kilovad.h`

| Call | Meaning |
|---|---|
| `kilovad_create(hop_frames)` | New detector; chunk of `hop_frames` x 10 ms (1 to 20), 0 for `CONFIG_KILOVAD_HOP_FRAMES`. `NULL` if out of range or out of memory. One allocation, from internal RAM first |
| `kilovad_destroy(vad)` | Free it |
| `kilovad_reset(vad)` | Forget the audio; the next score comes after another 200 ms |
| `kilovad_chunk_samples(vad)` | Samples that every `kilovad_process()` consumes |
| `kilovad_process(vad, samples, &score)` | Feed one chunk. Returns 1 and writes the score once 200 ms have been seen, else 0 |
| `kilovad_score_to_prob(score)`, `kilovad_prob_to_score(prob)` | Sigmoid and its inverse (`float`) |
| `kilovad_kernels_name()`, `kilovad_frontend_name()` | What was built in and is in use: `"C"`, `"ESP32-S3 PIE"`, …; `"integer"`, `"float, esp-dsp radix-4, ESP32-S3 assembly"`, … |
| `kilovad_selftest()` | Compare the vector kernels with the C kernels; 0 if they agree or none are built. Runs once on the first create; on a difference the C kernels are used |
| `kilovad_use_accel(enable)` | Allow or forbid the vector kernels for detectors created afterwards; returns 1 if they will be used |

The score is `int32_t`, Q16: the logit difference speech − non-speech. A decision always looks at the last
200 ms; the chunk only sets how often a decision is made, so the answer is late by the same amount for every
chunk size (best match with the labels at 80 to 100 ms). The probability of this checkpoint levels off near
0.954 on clear speech: a threshold above that never fires. `KILOVAD_PROB_ON` (0.9029) and `KILOVAD_PROB_OFF`
(0.7626) are the hysteresis thresholds of the kiloVAD demo.

### esp-sr shaped: `kilovad_vadn.h`

`kilovad_vadn_iface` is a filled `esp_vadn_iface_t` with the members of esp-sr 3.0.0. With esp-sr in the build
the types come from its headers; without it `kilovad_espsr_compat.h` declares them. In brief:

- `create(name, mode, channels, min_speech_ms, min_noise_ms)`: any name; `"kilovad_hop<N>"` selects a chunk of
  N x 10 ms. `get_samp_chunksize` is 160 x N (480 by default; VADNet: 512).
- `detect` gives `VAD_SPEECH` or `VAD_SILENCE` per chunk after: threshold(s) of the mode on the probability, the
  energy gate, then the trigger (`min_speech_ms` of speech to switch on, `min_noise_ms` of non-speech to switch
  off, rounded up to chunks).
- `set_det_threshold` (0.5 to 0.9999), `set_energy_threshold` (−100 to 0 dBFS, default −100: off), `get_energy`,
  `get_channel_state`, `get_triggered_channel`, `clean`, `destroy` as in esp-sr.
- Extra calls: `kilovad_vadn_set_hysteresis(model, on, off)`, `kilovad_vadn_get_prob(model, channel)`,
  `kilovad_vadn_get_score(model, channel, &score)`.

Deviations from VADNet that an application can notice:

- **Modes run the other way** (see the next section).
- **Chunk** of 480 samples instead of 512, and no model partition.
- **Out-of-range settings** are rejected (return 0, old value kept); VADNet clamps them.
- **Energy gate** off by default (VADNet: −60 dBFS).
- `detect_mfcc` and `get_mfcc_data` are not supported (they return `VAD_SILENCE` and `NULL`).
- Multi-channel input is taken as interleaved; esp-sr does not document its layout.

The full table, the post-processing order and what each mode gives on the test set:
[DESIGN.md, section 8](./DESIGN.md#8-the-esp-sr-shaped-interface).

### Modes: the numbering differs from what VADNet does

kiloVAD keeps the numbering that `esp_vad.h` states: "a more aggressive (higher mode) VAD is more restrictive in
reporting speech". A larger number is stricter:

| Mode | kiloVAD: probability on / off | VADNet of esp-sr 3.0.0 (`vadnet1_medium`), measured: threshold |
|---|---|---|
| `VAD_MODE_0` | 0.5 / 0.5 | 0.5 |
| `VAD_MODE_1` | 0.9029 / 0.7626 (the hysteresis of the kiloVAD demo) | 0.4 |
| `VAD_MODE_2` | 0.9029 / 0.9029 | 0.3 |
| `VAD_MODE_3` | 0.93 / 0.93 | 0.2 |
| `VAD_MODE_4` | 0.945 / 0.945 | 0.1 |

VADNet was measured on an ESP32-S3 board with esp-sr 3.0.0 (`get_det_threshold` after `create`, and the decisions
themselves): there a larger mode number has a lower threshold and reports **more** speech. That contradicts the
comment of `vad_mode_t` in `esp_vad.h` of the same release, agrees with the VADNet page of the esp-sr
documentation ("The larger the mode, the higher the speech trigger probability"), and may be changed upstream.
**Code that picked a VADNet mode by its measured behaviour gets the opposite tendency with the same number
here.**

The kiloVAD mode nearest to each VADNet mode at matched recall (TEN VAD test set, both detectors on the same
board, chunk 30 ms for kiloVAD; recall / false positive rate on pauses):

| VADNet mode | Raw decisions: VADNet | nearest kiloVAD mode | With trigger lengths 128 / 1000 ms: VADNet | nearest kiloVAD mode |
|---|---|---|---|---|
| 0 | 84.9 / 24.6 % | 1: 86.0 / 13.1 % | 94.7 / 78.4 % | 3: 94.2 / 72.3 % |
| 1 | 86.6 / 28.9 % | 1: 86.0 / 13.1 % | 95.5 / 80.5 % | 2: 96.8 / 75.4 % |
| 2 | 88.3 / 33.4 % | 1: 86.0 / 13.1 % | 95.8 / 82.1 % | 2: 96.8 / 75.4 % |
| 3 | 90.5 / 40.5 % | 1: 86.0 / 13.1 % | 97.6 / 84.5 % | 2: 96.8 / 75.4 % |
| 4 | 93.8 / 50.1 % | 0: 96.6 / 43.5 % | 99.0 / 86.2 % | 1: 98.6 / 77.8 % |

"Raw" is the decision per frame without the trigger (VADNet: the shortest trigger lengths it accepts, 32 ms of
speech and 64 ms of pause, energy gate off). The
five kiloVAD modes are further apart than the five VADNet modes, so several VADNet modes share one neighbour; a
recall in between is set with `set_det_threshold` or `kilovad_vadn_set_hysteresis`: on this test set kiloVAD has
the per-frame recall of VADNet modes 0 to 4 at the thresholds 0.85, 0.83, 0.80, 0.75 and 0.65. Details:
[COMPARISON.md](./COMPARISON.md#modes).

## Options

`idf.py menuconfig`, menu "kiloVAD":

| Option | Default | Meaning |
|---|---|---|
| `KILOVAD_HOP_FRAMES` | 3 | Default chunk in frames of 10 ms (1 to 20). One decision per chunk: sets the rate of decisions and the processor load, not the window (always 200 ms). The kiloVAD demo decides every 50 ms |
| `KILOVAD_FLOAT_FRONTEND` | y where the chip has a floating-point unit; not offered elsewhere | Float front end with the radix-4 FFT of esp-dsp. Off: the integer front end |
| `KILOVAD_USE_PIE` | y on the ESP32-S3 and on the ESP32-P4 from chip revision 3.0; not offered elsewhere | Vector kernels of the network, checked against the C kernels at start-up. Off: C kernels only |
| `KILOVAD_PLACE_IN_RAM` | n | Code (8 to 12 KB) into IRAM and tables (11 to 14 KB) into DRAM instead of flash. Faster where the flash cache is small (ESP32-C3); no faster on the ESP32-P4, where it only shortens the first decision after a pause |

A host build takes `-DKILOVAD_FLOAT_FRONTEND=1` and `-DKILOVAD_MSB_TABLE` instead (`host/Makefile`).

### Which front end

| | Float front end | Integer front end |
|---|---|---|
| Where | ESP32-S3, ESP32-P4 (default) | ESP32-C3 and other chips without a floating-point unit; selectable anywhere |
| Cost on the ESP32-S3, chunk 30 ms, vector kernels | 1.66 ms | 3.24 ms |
| Heap per detector | 34 484 bytes | 48 420 bytes |
| Against the float original | 0.00 to 0.08 % of the decisions differ at 0 dB, 0.11 to 0.12 % at −20 and −40 dB | the same |
| Against the Python model | equal with the C FFT; with the assembly FFT of esp-dsp 4 % of the scores differ in the last digits | bit for bit on every target |
| Calling task | uses the floating-point unit: pinned to its core by ESP-IDF | no floating point in `kilovad_process()` |

Choose the float front end where it exists, unless bit-identical scores across targets matter more than half the
processor time.

## What the calling task has to know

- Call the detector from a task, not from an interrupt handler. One detector serves one stream; calls for the
  same detector must not overlap.
- With the float front end, or with the vector kernels, the task is pinned to the core it runs on at its first
  call (ESP-IDF does this for every task that uses the floating-point unit or a coprocessor). On the ESP32-P4 the
  task's stack carries about 220 bytes more for the vector registers.
- One detector is one heap allocation of 34 to 48 KB in internal RAM; static RAM of the component is 4 bytes.
- Details and sources: [HARDWARE.md](./HARDWARE.md).

## Layout

| Path | Content |
|---|---|
| `components/kilovad/` | The component: front ends, network, kernels, tables, both interfaces, Kconfig, linker fragment |
| `examples/mic_vad/` | I2S microphone to speech / silence lines (compiled, not run) |
| `test_apps/pipeline/` | Runs a recording through the detector on the target; prints every score and the time per decision and per stage |
| `test_apps/compare/` | Runs kiloVAD and the VADNet of esp-sr over the same recordings on one board (fetches esp-sr through the component manager) |
| `host/` | Makefile and command line tool that build the same C core natively, with either front end; `espdsp_host/` holds stand-ins for the ESP-IDF headers that the C sources of esp-dsp include |
| `tools/kvq.py` | The bit-true Python model, the quantiser and the table mathematics |
| `tools/calibrate.py`, `gen_tables.py` | Checkpoint to `kilovad_tables.c` |
| `tools/check_bitexact.py` | Host build against the Python model |
| `tools/check_target.py`, `run_board.sh`, `capture_console.py` | Build the test, flash a board or start QEMU, capture the console, compare with the model |
| `tools/evaluate.py`, `evaluate_levels.py` | Quality against the float original, also at reduced input levels |
| `tools/make_audio_image.py`, `compare_eval.py` | Audio image for `test_apps/compare` and the evaluation of its log |
| `tools/render_figures.sh`, `summary_figures.py` | Rebuild the figures from their sources; the second draws the two composite figures of this file |
| `img/` | Figures of the documents with their sources |
| `Makefile` | Host checks, test builds per chip, board runs, clean-up (`make help`) |

The Python tools need the playground this port was made in (the `vad-compare/scripts` modules, the kiloVAD
checkpoint, the TEN VAD test set and ESC-50): pass `--playground DIR` or set `KILOVAD_PLAYGROUND`; they also need
`numpy`, and `torch` where the float original is involved. The component itself needs none of that.

## Not verified

The short list; the full one is in [VERIFICATION.md](./VERIFICATION.md#not-verified).

- ESP32-P4 chips of another revision than v3.2 (revisions before 3.0 get the C kernels and were not built);
  other chips than the three named were not built.
- One board per chip, one clock and flash configuration, the detector alone on its core.
- The microphone example was compiled, not run; input gain, DC offset and microphone noise on real hardware
  were not studied.
- Calibration of the number formats used part of the test data, so the quality figures are not from held-out
  data.

## Licences

Two licences apply to this folder: **MIT** for the port's own code and **CC BY-NC 4.0** for the weights of the
network. A library built from this folder contains the weights, so it may not be used commercially.

- **The port's own code: MIT** ([LICENSE.txt](./LICENSE.txt), Copyright (c) 2026 Dmitry Murzinov). This is
  everything in the folder except the weights: the C and assembly sources, the Python model and the tools, the
  build files, the documents and the figures. Every source file starts with the lines
  `SPDX-FileCopyrightText: 2026 Dmitry Murzinov` and `SPDX-License-Identifier: MIT`. The one exception is
  `kilovad_tables.c`, which holds tables of the port next to the weights and is marked
  `MIT AND CC-BY-NC-4.0`. The MIT terms alone apply only to a build with other weights.
- **kiloVAD weights: CC BY-NC 4.0**
  ([Creative Commons Attribution-NonCommercial 4.0 International](https://creativecommons.org/licenses/by-nc/4.0/),
  SPDX identifier `CC-BY-NC-4.0`). They come from the kiloVAD 2.1k checkpoint (`pruned_model.pth`) that the
  kiloVAD authors publish in their demo ([References](#references), 1 and 2) and were changed here: batch normalisation is folded into the convolutions and the values are
  rounded to 16-bit fixed point. Two files of this folder hold them: the network constants in
  `components/kilovad/src/kilovad_tables.c` and `tools/kilovad_q.json`.
- **esp-dsp** is Apache-2.0. Nothing of it is copied into this folder: the component manager fetches release
  1.8.2, and an ESP32-S3 image links 255 bytes of it (the FFT kernel). A product that ships the binary has to
  carry the Apache licence text and the library's notices; no source has to be published and the library is not
  modified. Two pieces of this port were written to give the same bits as C routines of esp-dsp and follow their
  order of operations: the real-spectrum step in `kilovad_frontend_f.c` (after `dsps_cplx2real_fc32`) and
  `test_apps/pipeline/main/ref_fft.c` (after `dsps_fft4r_fc32_ansi_`). The comments of both files name these
  routines; keep that attribution. Apache-2.0 is compatible with the MIT licence of the port.
- **esp-sr.** `kilovad_espsr_compat.h` re-declares the types of `esp_vad.h` and `esp_vadn_iface.h` for
  compatibility; no esp-sr code is included, and nothing of esp-sr is in this folder. Those headers are
  Apache-2.0; the esp-sr repository as a whole, with its libraries and models, is under the Espressif MIT
  licence, which grants its permissions "for use on all ESPRESSIF SYSTEMS products".
  `test_apps/compare` fetches esp-sr 3.0.0 at build time for a measurement on an Espressif chip
  ([COMPARISON.md](./COMPARISON.md) says what that licence allows).
- **Test data.** The TEN VAD test set and ESC-50 are not in this folder; the tools read them from the
  playground.

## References

1. Stephen Bauer, Sheila Seidel, Shanza Iftikhar, Scott Veidenheimer, Gorkem Ulkar. "VAD to the Bone: Ultra-Tiny
   Speech Activity Detection for Edge Deployment". arXiv:2607.25870, 28 July 2026; accepted for INTERSPEECH 2026.
   <https://arxiv.org/abs/2607.25870>. The publication that introduces kiloVAD.
2. kiloVAD demo, Hugging Face space `kiloVAD-demo/kiloVAD`:
   <https://huggingface.co/spaces/kiloVAD-demo/kiloVAD/tree/main>. The original source of the weights
   (`assets/pruned_2k_params/pruned_model.pth`) and of the float code this port follows; licence CC BY-NC 4.0.
3. esp-sr, the speech recognition library of Espressif with VADNet and the interface this port is shaped after
   (release 3.0.0 here): <https://github.com/espressif/esp-sr>.
4. esp-dsp, the signal processing library of Espressif whose radix-4 FFT the float front end calls (release
   1.8.2 here): <https://github.com/espressif/esp-dsp>.
5. TEN VAD, whose test set is the speech material of every accuracy figure:
   <https://github.com/TEN-framework/ten-vad>.
6. ESC-50, the set of environmental sounds used for the false triggers on noise:
   <https://github.com/karolpiczak/ESC-50>.
