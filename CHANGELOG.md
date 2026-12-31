# Change log

Versions of the component (`components/kilovad/idf_component.yml`). The scores of one version are compared bit
for bit with the Python model of the same version (`tools/kvq.py`).


## 0.3.2

No change to the code of the detector: the library of 0.3.2 is the library of 0.3.1. The version marks the first
runs on ESP32-P4 silicon and what was added to the test applications for them.

- **ESP32-P4 board** (chip revision v3.2, 400 MHz, ESP-IDF v5.5.7 in its default configuration for the chip).
  The vector kernels of `kilovad_kernels_p4.S` and the P4 assembly FFT of esp-dsp, which had run in an emulator
  only, pass on the chip without a change: kernel self-test 0, integer front end equal to the model with the C
  and with the vector kernels, float front end with the same figures as on the ESP32-S3 (and, over the whole
  test set, the same scores bit for bit).
- **Measured instead of estimated.** A decision takes 0.93 / 1.12 / 1.30 ms for chunks of 10 / 30 / 50 ms with
  the float front end and the vector kernels (9.3 / 3.7 / 2.6 % of one core), 1.64 / 1.83 / 2.01 ms with the C
  kernels, 1.42 / 1.77 / 2.13 ms and 2.13 / 2.48 / 2.84 ms with the integer front end. All published estimates
  contained the measured value (lower end 5 to 16 % too low, upper end 4 to 7 % too high). The table of both
  is in [BENCHMARK.md](./BENCHMARK.md#estimate-against-measurement).
- `CONFIG_KILOVAD_PLACE_IN_RAM` measured on the ESP32-P4: no gain in the mean (within 0.3 %); it removes the
  longer first decision only.
- `test_apps/pipeline`: the lines `KV clock` (cycle counter of the CPU against `esp_timer`: the clock the chip
  really runs at) and `KV fftbench` (the FFT kernel and the plain C FFT timed with warm caches);
  `tools/check_target.py` reports both.
- `test_apps/compare`: builds for the ESP32-S3 or the ESP32-P4 (`sdkconfig.defaults.esp32s3`,
  `sdkconfig.defaults.esp32p4`); `make compare-build` and `make compare-flash` take `CHIP` and build into
  `BUILD/compare/<chip>`. VADNet measured on the ESP32-P4 next to kiloVAD:
  [COMPARISON.md](./COMPARISON.md#on-an-esp32-p4-board).
- Documents: the ESP32-P4 rows of every table are measured ones; [HARDWARE.md](./HARDWARE.md#esp32-p4-board-and-emulator)
  describes the board run and the chip revision options of ESP-IDF.

## 0.3.1

The scores are those of 0.3.0, bit for bit, with both front ends; the Python model did not change.

- **C kernels: the padding lanes are left out.** The layer tables carry the real channel counts (`n_in`, `n_ch`;
  `tools/gen_tables.py`), the network passes them to the kernels in spare bits of `cfg`, and the C kernels
  compute 38 128 products per decision instead of 48 616. The vector kernels ignore the field and are unchanged.
- **C kernels: the outputs of a 1x1 convolution in pairs** where it pays (`KILOVAD_PW_PAIRS`: on by default
  except on Xtensa, where it was measured to cost 4 % of the network).
- Together: the network with the C kernels takes 370 700 instructions instead of 471 000 on the ESP32-C3 and
  ESP32-P4 (−21 %) and 391 900 instead of 468 100 on the ESP32-S3 (−16 %). On the ESP32-C3 board a decision
  takes 7.43 / 8.69 / 9.97 ms for chunks of 10 / 30 / 50 ms with the code in flash (0.3.0: 8.20 / 9.47 / 10.74)
  and 6.59 / 7.80 / 9.00 ms with the code in RAM (7.35 / 8.56 / 9.77). On the ESP32-S3 board with the C kernels:
  2.78 / 3.07 / 3.35 ms with the float front end (3.09 / 3.37 / 3.66) and 3.96 / 4.65 / 5.35 ms with the integer
  one (4.26 / 4.96 / 5.65). Figures with the vector kernels did not move. Cost: 0.3 KB of code on the ESP32-S3,
  0.5 KB on the ESP32-C3, 0.8 KB on the ESP32-P4, 36 bytes of tables. Details:
  [DESIGN.md, section 7.1](./DESIGN.md#71-c-kernels), [BENCHMARK.md](./BENCHMARK.md#instruction-counts).
- **Kernel self-test** runs every round a second time with a channel count in `cfg` and zero weights in the
  padding lanes, so the vector kernels are compared with the C kernels in the form the network uses.
- **Comparison with VADNet at −40 dB** ([COMPARISON.md](./COMPARISON.md#quieter-recordings-20-and-40-db)).
  `test_apps/compare` runs four more settings that take the energy gate and the trigger lengths of a detector
  apart; `tools/compare_eval.py` reports them as their own group. Logs of the earlier test are read as before.

## 0.3.0

Changes the scores of the integer front end (see below); the float front end and the network tables are
unchanged.

- **Integer front end: block exponent per frame.** The samples of every frame are shifted left by as many bits
  as its peak allows before the analysis, and the exponent is taken off after the logarithm; the standard
  deviation of the window is kept in Q12 instead of Q4. On quiet input the integer front end now follows the
  float original as closely as the float front end does: decisions that differ from the original at −20 / −40 dB
  went from 0.468 / 1.895 % to 0.105 / 0.117 % (0 dB: 0.082 %, unchanged). Costs 2 to 5 % more instructions in
  the front end and 6 176 bytes more heap per detector (48 420 bytes). Old and new formats, and how old scores
  relate to new ones: [DESIGN.md, section 5](./DESIGN.md#5-format-change-in-version-030-block-exponent).
- **C kernels with 32-bit accumulation.** The exact sum of the 16 x 16 products is carried in two 32-bit words.
  Same results; the network takes 30 % fewer instructions on the ESP32-C3 and 28 % fewer with the C kernels on
  the ESP32-S3. The vector kernels are unchanged.
- **New option `KILOVAD_PLACE_IN_RAM`**: code and tables of the detector in RAM instead of flash.
- **Allocation from internal RAM first.** With external RAM enabled, a detector no longer lands in PSRAM.
- **ESP32-C3 run on a board**; the test application is chip-independent (`KILOVAD_TARGET`), and its console can
  be the chip's own USB Serial/JTAG port (`KILOVAD_CONSOLE=usb`).
- **Comparison with the VADNet of esp-sr** on one ESP32-S3 board: `test_apps/compare`,
  `tools/make_audio_image.py`, `tools/compare_eval.py`, [COMPARISON.md](./COMPARISON.md). The build with esp-sr
  (interface types from its headers) is exercised by it.
- **Host checks** extended with attenuated, DC-shifted and synthetic signals.
- Top-level `Makefile`, `.gitignore`, `.gitattributes`; the documentation split into README, DESIGN,
  VERIFICATION, BENCHMARK, COMPARISON and HARDWARE, with Russian copies of README, BENCHMARK and COMPARISON.

## 0.2.0 and before

The version number was not raised between these steps; they are listed from the latest to the first. The
documents of this folder call the state before 0.3.0 "version 0.2".

- **Vector kernels for the ESP32-P4** (`kilovad_kernels_p4.S`, Xespv2p2, chip revision 3.0 and later), run in an
  emulator built from the development branch of the Espressif QEMU fork.
- **Per-decision part of the integer front end rewritten in 32-bit operations** (same scores): 17 % fewer
  instructions per decision on the ESP32-S3, 20 % fewer on the ESP32-C3.
- **First run on a board** (ESP32-S3, chip revision v0.2): `tools/run_board.sh`, `tools/capture_console.py`;
  time per decision and per stage measured, instruction-count estimates checked against it. Cause of the
  deviation of the integer front end on quiet input identified (fixed in 0.3.0).
- **Float front end** with the radix-4 FFT of esp-dsp, the default on chips with a floating-point unit; running
  sums for the statistics of the window in both front ends. Builds for the ESP32-C3 (integer front end) and the
  ESP32-P4, run in emulators.
- **First port**: integer front end with the exact front end of the published model, 16-bit network, C kernels
  and vector kernels for the ESP32-S3, the esp-sr shaped interface, the bit-true Python model, host and QEMU
  checks.
