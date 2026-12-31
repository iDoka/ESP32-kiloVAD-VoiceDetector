# kiloVAD port: design and number formats

How the component computes what the kiloVAD 2.1k model computes, in which number formats, and why. The user's
view (interface, options, quick start) is in [README.md](./README.md); measured time and memory are in
[BENCHMARK.md](./BENCHMARK.md); how each statement here was checked is in [VERIFICATION.md](./VERIFICATION.md).

Contents: [1. The model](#1-the-model) · [2. Rearrangements](#2-rearrangements-that-do-not-change-the-result) ·
[3. Float front end](#3-float-front-end) · [4. Integer front end](#4-integer-front-end) ·
[5. Format change in 0.3.0](#5-format-change-in-version-030-block-exponent) ·
[6. Network arithmetic](#6-network-arithmetic) · [7. Kernels](#7-kernels) ·
[8. esp-sr shaped interface](#8-the-esp-sr-shaped-interface) · [9. Memory](#9-memory-of-one-detector) ·
[10. Tables](#10-how-the-tables-are-generated) · [11. Source map](#11-source-map)

## 1. The model

kiloVAD 2.1k is a convolutional network of 2 100 parameters that looks at 200 ms of 16 kHz audio and gives two
logits (non-speech, speech). The published model computes every window from scratch:

1. pre-emphasis `y[i] = x[i-1] - 0.97 x[i]` over the 3 200 samples of the window (3 201 values);
2. mean and standard deviation of those values; the window is normalised with them;
3. an STFT with reflect padding: 21 frames of 400 samples every 160 samples, Hann window, 512-point FFT;
4. power, 64 mel bands (HTK triangles, 0 to 8 kHz), natural logarithm with a floor of 1e-5;
5. every band is normalised over the 21 frames (mean removed, divided by the standard deviation);
6. the network: a 64 to 18 adapter, depthwise and 1x1 convolutions along time, a residual branch, a classifier.

The port keeps this front end exactly; it does not replace it with a streaming approximation. A streaming variant
(every frame computed once from its true neighbours) changes 3.99 % of the decisions of the float model on the
test set; leaving out the removal of the window mean alone changes 0.44 %. On a microcontroller the exact form is
affordable.

The score of the port is the logit difference speech − non-speech in Q16 (`int32_t`); the probability of speech
is its sigmoid. A decision always looks at the last 200 ms. The chunk size (1 to 20 frames of 10 ms) only sets
how often a decision is made.

## 2. Rearrangements that do not change the result

The speed comes from four rearrangements of the published computation. Each is exact.

- **Nothing is divided by the standard deviation.** Dividing the window by its standard deviation only moves
  the constant under the logarithm: `log(P / s^2 + 1e-5) = log(P + 1e-5 s^2) - log(s^2)`, and the last term is
  the same for the 21 frames of a band, so the band normalisation removes it. The floor under the logarithm
  becomes `1e-5 s^2`, which follows the level of the window.
- **Seventeen frames are cached.** The frames 2 to 18 of a window touch neither the reflected samples nor the
  window ends, so their mel power does not depend on where the window starts. It is computed once per frame and
  kept in a ring of 17 rows. A decision computes only the frames that are new since the last decision and the
  four edge frames (0, 1, 19, 20).
- **The window mean is removed in the frequency domain.** Subtracting a constant from the window changes the
  spectrum of a frame by that constant times the spectrum of the Hann window, which is non-zero in the lowest
  bins only. The power after the subtraction is `P - 2 mu C + mu^2 D`, with one cached cross term `C` per frame
  and band and one constant `D` per band, for the 27 lowest bands; the other 37 bands do not see the mean.
- **The statistics are running sums.** The mean and the standard deviation are taken over the 3 201
  pre-emphasised samples; 3 199 of them depend on a pair of neighbouring samples only. Their sum and sum of
  squares are integers and are carried from window to window exactly: the sums of every 10 ms block are computed
  once, added when the block arrives and subtracted when it leaves (`kilovad_history.c`). Both front ends use
  this.

The price of the exact form is the four edge frames per decision: a third of the instructions of a 30 ms decision
with the float front end and the vector kernels.

## 3. Float front end

`kilovad_frontend_f.c`; the default where the chip has a floating-point unit (ESP32-S3, ESP32-P4).

- **Window.** The pre-emphasis and the conversion from int16 are folded into the multiplication by the Hann
  window.
- **FFT.** The 512 real samples of the padded frame are taken as 256 complex points and go through
  `dsps_fft4r_fc32` of esp-dsp, the radix-4 float FFT: assembly on the ESP32-S3 and the ESP32-P4 (and on the
  ESP32), C elsewhere. The table of the transform is a constant of this component, so its values do not depend
  on the `cosf()` of a C library and the table an application may have set up in esp-dsp is left alone; with the
  assembly kernels `dsps_fft4r_init_fc32()` is not needed and not called.
- **Real spectrum.** esp-dsp offers `dsps_cplx2real_fc32` for the step from that transform to the spectrum of the
  real frame (assembly on Xtensa, C on RISC-V) and `dsps_bit_rev4r_fc32` for the order of the output. Their
  arithmetic is written out in the component instead, in one pass that also computes the power and the cross
  term: nothing is stored in between, the code is the same C on every target, and the reversal tables of all FFT
  sizes of the library (10.6 KB of constants that `dsps_bit_rev4r_fc32` links) stay out of the image.
- **Mel.** Between two neighbouring centre frequencies only two triangles are non-zero and they add up to one,
  so one multiplication per bin serves both bands (256 multiplications instead of 500).
- **Logarithm.** The exponent and the top eight mantissa bits are taken from the bits of the float; the table
  is the one of the integer front end. The result is Q10, `int32_t`.
- **Normalisation.** `1 / (std + eps)` of a band by fixed Newton iterations (reciprocal square root, then
  reciprocal): no division, no library call.

Every operation outside the FFT kernel is one IEEE single-precision operation in a fixed order: the file is
compiled with `-ffp-contract=off`, and the Python model repeats the operations one by one in float32. A host
build with the C version of the FFT therefore equals the model score for score. The assembly FFT kernels use
fused multiply-add; their output differs in the last bits, which moves 4 % of the scores by at most 0.0023 logit
units and no decision (measured on a board, see [VERIFICATION.md](./VERIFICATION.md)).

The float front end has no fixed-point formats to choose: single precision has 24 bits of mantissa at every
level, so it follows the float original on quiet input as well as on loud input.

## 4. Integer front end

`kilovad_frontend.c`, built when `KILOVAD_FLOAT_FRONTEND` is off; the only one on chips without a floating-point
unit (ESP32-C3), and the variant that equals the Python model bit for bit on every target.

### 4.1 Formats

| Value | Format | Type |
|---|---|---|
| Samples | integer | `int16_t` |
| Pre-emphasised sample `Y = 32768 x[i-1] - 31785 x[i]` | Q15, exact; magnitude below 2^31 | `int32_t` |
| The same for the statistics of the window | Q4, `(Y + 1024) >> 11` | running sums `int32_t`, `uint64_t` |
| Block exponent `e` of a frame | 0 to 15: the left shift that puts the largest sample of the frame just below 2^20 | `uint8_t`, kept with the frame |
| Frame sample after normalisation | Q(4 + e), magnitude at most 2^20 | `int32_t` |
| Spectrum `2 X[k]` | Q(4 + e); twiddle factors Q30, one high-word multiplication per product | `int32_t` |
| Power of a bin | `|2X|^2 >> 10`: LSB^2 of the input scaled by 2^(2e) | `int64_t` |
| Mel power | 2^-12 LSB^2 scaled by 2^(2e) | `int64_t` |
| Cross term with the window spectrum | its unit scaled by 2^e | `int64_t` |
| Mean of the window `mu` | Q4 times 2^16, magnitude at most 2^30 | `int32_t` |
| Standard deviation of the window | Q12, `isqrt(var << 16) + 1342` (1342 is 1e-5 of full scale) | `int64_t` |
| Floor under the logarithm | `std^2 * 687195`, kept times 2^32 so that it can be brought to any exponent | `int64_t` |
| log2 of the mel power | Q10, of the power in 2^-12 LSB^2 (the exponent is taken off after the logarithm): about −30 720 to 65 535 | `int32_t` |
| Feature | Q12, magnitude at most 4.36 | `int16_t` |

### 4.2 Analysis of a frame

Per frame of 400 samples (the same code for cached and for edge frames):

1. the pre-emphasised samples are computed exactly in Q15, and the bits of their magnitudes are collected with
   an OR;
2. `e = clip(30 - msb(bits), 0, 15)`, or 15 for an all-zero frame;
3. every sample is brought to Q(4 + e): a rounding right shift by `11 - e` when `e < 11`, a left shift by
   `e - 11` otherwise. A frame at full scale has `e = 0` and is in Q4, exactly as before version 0.3.0; a frame
   whose largest sample is one LSB is shifted left by 15 bits;
4. Hann window (Q15), a real 512-point FFT through a complex 256-point one (own C code), power shifted right by
   10 bits, mel bands and cross term as 64-bit sums.

The exponent is stored next to the cached mel row (`exp[17]`, and `eexp[4]` for the edge frames).

### 4.3 Per decision

For every one of the 21 frames, in the scale of that frame:

- the floor under the logarithm at exponent `e` is `floor32 >> (32 - 2e)`;
- bands 27 to 63 (the mean does not reach them): `v = max(mel + floor_e, 1)`, `lg = log2_q10(v) - (2e << 10)`;
- bands 0 to 26: the mean `mu` has to be brought to the scale of the frame, `m = mu << e`, and has to stay
  within 31 bits. Its own headroom is `e_mu = clip(29 - msb(|mu|), 0, 15)`. The frame is worked on at
  `ed = min(e, e_mu)`: if the mean is large against the frame, the frame is brought down (`mel >> 2 (e - ed)`,
  `cross >> (e - ed)`) instead of the mean being brought up. Then
  `v = max(max(mel' - 2 mu C + mu^2 D, 0) + floor_ed, 1)` and `lg = log2_q10(v) - (2 ed << 10)`.

A frame is brought down only in a window with a large mean and a small alternating part in that frame, that is,
where the term `mu^2 D` dominates the low bands anyway.

Then, per band over the 21 frames: `d = 21 lg - sum(lg)`, `den = 16 sqrt(sum(d^2) / 20) + eps`,
`feature = d * 2^40 / den >> 24` (rounded).

This part (1 344 values per decision) is written for a 32-bit CPU without a floating-point unit, with the
ESP32-C3 (RV32IMC) as the reference. The values are the model's 64-bit ones; the code computes them in 32-bit
steps:

- the mean is a 32-bit variable and the 64-bit cross term is read as two words, so the product is two
  32 x 32 multiplications (the compiler turned the 64-bit form into six);
- the two clamps fold into one comparison (`max(max(a, 0) + f, 1) = max(a + f, max(f, 1))`), and the part of the
  sum that does not depend on the frame (`mu^2 D + floor`) is tabulated per band for every exponent that occurs
  in the window (`quad[16][27]`, filled on demand);
- the logarithm takes the position of the highest bit from the non-zero word (a byte table where the CPU has no
  count-leading-zeros instruction, selected with `KILOVAD_MSB_TABLE`) instead of from a 64-bit value;
- the sum of squared deviations of a band comes from `441 * sum(l^2) - 21 * sum(l)^2`, one pass with 32-bit
  products; its square root is digit by digit with a 32-bit remainder;
- `2^40 / den` is two 32-bit divisions; the 64-bit division is kept for bands that hardly move (`den <= 512`,
  where the reciprocal does not fit 31 bits), which is where digital silence ends up;
- the product with the reciprocal is one 32 x 32 -> 64 multiplication per value.

Three 64-bit divisions per decision remain, in the statistics of the window. The four edge frames of a decision
are frame analysis (window, FFT, mel), not part of this.

## 5. Format change in version 0.3.0: block exponent

**What changed.** Up to version 0.2 the integer front end worked in fixed formats: the pre-emphasised samples
were rounded to Q4 before anything else, the power of a bin was shifted right by 10 bits, and the logarithm was
taken of a mel power in 2^-12 LSB^2. From version 0.3.0 on every frame carries a block exponent (section 4): its
samples are shifted left by as many bits as its peak allows before the analysis, and the exponent is taken off
after the logarithm. At the same time the standard deviation of the window, which sets the floor under the
logarithm, went from Q4 to Q12.

**Why.** The old formats had a fixed absolute resolution. The floor under the logarithm follows the level of the
window, and on quiet input it was only a few counts: its median over the windows of the test set was 9 127
counts at 0 dB, 92 at −20 dB and 1 at −40 dB, where 91 % of the windows had a floor below 16 counts. A weak band
then had a mel power of a few counts, and its logarithm moved in coarse steps. The result was a deviation from
the float original that grew as the input got quieter. Shifting the attenuated samples left before they entered
the unchanged integer model removed the deviation (at −40 dB: 1.895 % of the decisions differ from the float
original, 0.561 % after a shift by 2 bits, 0.175 % by 4 bits and 0.117 % by 6 bits), which pointed at the fix.

**Old and new formats.**

| Value | Up to 0.2 | From 0.3.0 |
|---|---|---|
| Pre-emphasised sample | Q4, rounded (`int32_t`) | Q15, exact; Q4 only for the window statistics |
| Frame sample entering the analysis | Q4 | Q(4 + e), e = 0 to 15 per frame |
| Spectrum, power, mel power, cross term | fixed scale | scaled by 2^e, 2^(2e), 2^(2e), 2^e; e stored with the frame |
| Standard deviation of the window | Q4: `isqrt(var) + 5` | Q12: `isqrt(var << 16) + 1342` (as in the float front end) |
| Floor under the logarithm | `(std_q4^2 * 687195) >> 32`, an integer number of counts | the same product kept with 32 fraction bits, brought to the exponent of each frame |
| Mean of the window in the low bands | Q4 times 2^16, used as is | brought to the scale of the frame, or the frame brought down to the scale of the mean |
| log2 of the mel power | Q10, 0 to 65 535 (`uint16_t`) | Q10, about −30 720 to 65 535 (`int32_t`) |
| Features, network, score | Q12, 16-bit, Q16 | unchanged |
| Network tables (`kilovad_tables.c`, `tools/kilovad_q.json`) | | unchanged, not regenerated |
| Float front end | | unchanged |

One exponent per frame rather than per window: a cached frame then never has to be rescaled when the window
moves on, the peak of a window does not have to be tracked, and a quiet frame next to a loud one keeps its own
resolution.

**How old scores relate to new ones.** They are not equal, and they are not meant to be: the port's reference is
the float original, and the new scores are closer to it at every level. For a frame at full scale (`e = 0`) the
mel power is the same number as before. What differs at every level is the floor (it now comes from a standard
deviation with eight more fraction bits and is no longer truncated to whole counts), and on quieter frames the
mel power itself gains up to 30 bits of resolution. Measured on the test set (chunk 30 ms, 8 551 scores, the
Python models of both versions on the same input):

| Input level | Scores equal bit for bit | Median difference | 95 % of the differences below | Largest difference | Decisions at 0.5 that differ |
|---|---|---|---|---|---|
| 0 dB | 5.45 % | 0.0005 | 0.0067 | 0.125 | 0.023 % |
| −20 dB | 2.99 % | 0.0013 | 0.032 | 2.06 | 0.456 % |
| −40 dB | 1.13 % | 0.012 | 0.34 | 3.35 | 1.941 % |

(Differences in logit units; a logit unit is 65 536 counts of the score.) At normal level the two versions
agree to a few thousandths of a logit; the large differences are the quiet windows that version 0.2 got wrong.
Scores recorded with version 0.2 can be compared with version 0.3.0 at the level of decisions and of quality
figures, not bit for bit. `tools/kvq.py` is the definition of the new format; the
bit-exact checks of host, emulators and boards were repeated against it ([VERIFICATION.md](./VERIFICATION.md)).

**What it bought** (TEN VAD test set, chunk 30 ms, 8 551 decisions; share of decisions at probability 0.5 that
differ from the float original on the same input):

| Input level | Integer front end, 0.2 | Integer front end, 0.3.0 | Float front end |
|---|---|---|---|
| 0 dB | 0.082 % | 0.082 % | 0.082 % |
| −20 dB | 0.468 % | 0.105 % | 0.105 % |
| −40 dB | 1.895 % | 0.117 % | 0.117 % |

On ESC-50 (all 2 000 clips, chunk 50 ms, thresholds 0.5 / 0.7626 / 0.9029) the differing decisions went from
0.410 / 0.244 / 0.097 % to 0.126 / 0.068 / 0.026 % (float front end: 0.134 / 0.066 / 0.024 %). The two front
ends now differ from each other in 0.000 / 0.047 / 0.023 % of the decisions at 0 / −20 / −40 dB (before: 0.023 /
0.456 / 1.918 %).

**What it costs.** Instructions, counted in the emulators (thousands):

| | ESP32-C3, 0.2 | ESP32-C3, 0.3.0 | ESP32-S3, 0.2 | ESP32-S3, 0.3.0 |
|---|---|---|---|---|
| Per frame of 10 ms | 66.4 | 68.3 | 72.8 | 75.4 |
| Per decision (four edge frames, statistics, logarithm, normalisation) | 363.2 | 373.9 | 382.7 | 400.6 |

That is 2 to 3 % more for the frame (the OR over the samples and the variable shift) and 3 to 5 % more per
decision (the four edge frames, the shifts by the exponent, the table of the mean term). On the ESP32-S3 board
the frame went from 335 to 345 µs and the per-decision part from 1 764 to 1 842 µs. The heap of one detector
with the integer front end grew from 42 244 to 48 420 bytes: the logarithms are 32-bit now (2 688 bytes) and the
table of the mean term per exponent takes 3 456 bytes. The code of the integer front end grew by about 1.1 KB on
the ESP32-S3 and 1.4 KB on the RISC-V chips.

## 6. Network arithmetic

Features are 16-bit. The network has 16-bit weights and 16-bit activations with one power-of-two scale per
tensor, batch normalisation folded in, rounding folded into the biases. Sixteen bits, because with them the port
stays within 0.1 % of the float decisions and because the vector units multiply 16-bit lanes anyway. Measured on
the test set (10 ms chunks, 25 654 decisions, changed decisions at the threshold 0.5):

| Variant | Changed decisions | AUC (delay 120 ms) |
|---|---|---|
| 16-bit activations and weights (this port) | 0.062 % | 0.9177 |
| the same without removal of the window mean | 0.479 % | 0.9175 |
| 8-bit weights | 3.47 % | 0.9160 |
| 8-bit activations | 3.21 % | 0.9139 |
| 8-bit activations and weights | 3.35 % | 0.9126 |

The 8-bit rows use the same simple scheme (one scale per tensor, and half the headroom for 8-bit activations,
which then saturate in a few hundred places); a tuned per-channel scheme would do better, but not better than
16 bits. Network constants take 4.3 KB, all tables of the component 10.6 KB.

The layers, in the order of the forward pass (`TOPOLOGY` in `tools/kvq.py`, `kilovad_net.c`): adapter (1x1,
64 to 18), a depthwise convolution over 11 frames with its 1x1, two 1x1 blocks, a residual branch of two
depthwise (17 taps) and 1x1 pairs added to a 1x1 skip path, a dilated depthwise convolution (29 taps, dilation 2)
with its 1x1, a last 1x1, and the classifier. Channels are padded with zeros to multiples of eight lanes.

## 7. Kernels

All arithmetic of the network is in two kernels with one contract (`kilovad_priv.h`):

- `pw`: `out[o] = clamp16((bias[o] + sum_i x[i] * w[o][i]) >> shift)`, optionally `max(0, .)`: the 1x1
  convolutions, the 64 to 18 adapter, the classifier input;
- `dw`: `out[c] = clamp16((sum_k x[k][c] * w[k][c]) >> shift)`: the taps of a depthwise convolution, lane by
  lane.

The sums are exact (at most 64 products below 2^30 each). Every implementation gives the same bits. Per decision
the network makes 189 calls of `pw` with 1 344 outputs and 4 683 vectors of eight lanes, and 84 calls of `dw`
with 126 groups of lanes and 1 394 vectors.

The last argument of both kernels, `cfg`, packs the shift, the ReLU flag and the number of vectors. From version
0.3.1 it also carries the real channel count in bits the vector kernels mask off (bits 24 to 31 for `pw`, 16 to
23 for `dw`; 0 means all lanes). It is a hint: the caller promises that the weights of the lanes from that count
on are zero, and a kernel may leave those lanes out.

At the first use (or on `kilovad_selftest()`) the vector kernels are compared with the C kernels on 64 rounds of
pseudo-random data including full-scale values, each round twice: with random weights in every lane and no
channel count, and with a random channel count and zeros in the weights of the lanes from it on, which is the
form the network uses. The outputs are preset, so a lane that a kernel should write and does not is a
difference. On any difference the C kernels are used.
`kilovad_use_accel(0)` switches to the C kernels at run time, `kilovad_kernels_name()` tells which are active.

### 7.1 C kernels

`kilovad_kernels.c`. The 16 x 16 product fits 32 bits; the sum does not. From version 0.3.0 the sum is carried
in two 32-bit words instead of one 64-bit accumulator: per product `s += (uint32_t)p; h += p >> 16;`, and at the
end `sum = h * 65536 + (uint32_t)(s - (h << 16))`. This is exact (`s` is the sum modulo 2^32, `h` the sum of the
high parts, and the low 16 bits of the products add up to less than 2^32 for up to 65 536 products). On RV32IMC
it is 6.6 instructions per product instead of 12; the network went from 676 000 to 471 000 instructions on the
ESP32-C3 and from 648 000 to 468 000 on the ESP32-S3.

Version 0.3.1 added two steps that keep every bit of the result:

- **The padding lanes are left out.** The channel counts of the network (64, 18, 14, 5, 3, 1, 2 and 4) are
  mostly not multiples of eight, and the weights of the padded lanes are zero. The layer tables carry the real
  count (`n_in` of a 1x1 convolution, `n_ch` of a depthwise one, written by `tools/gen_tables.py`), the network
  passes it in `cfg`, and the C kernels loop over the real lanes only; `dw` writes zeros into its padded output
  lanes. Of the 48 616 products per decision of the padded form 38 128 are real. Alone this step takes the
  network on the ESP32-C3 from 471 000 to 388 500 instructions and on the ESP32-S3 from 468 100 to 391 900.
- **Two outputs per pass over the input** (`KILOVAD_PW_PAIRS`). A 1x1 convolution computes its outputs in pairs,
  so an input value is loaded once for two products. The last of an odd number of outputs is computed twice
  rather than in a loop of its own: that loop saves 5 000 instructions per decision and costs 0.5 KB of code. On
  RISC-V the network then takes 370 700 instructions. On Xtensa the registers do not suffice for two sums at
  once, and the paired form took 4 % more instructions than the single one (408 300 against 391 900), so there
  the default is off.

The inner loops are unrolled by four with a remainder loop. Before the two steps were made they were estimated
at 18 % of the network on the ESP32-C3 together; measured, the first gives 17.5 % and the second 3.8 % on RISC-V
(21.3 % together) and the first alone 16.3 % on Xtensa. The cost is 0.3 KB of code on the ESP32-S3, 0.5 KB on
the ESP32-C3 and 0.8 KB on the ESP32-P4, and 36 bytes of tables. `-DKILOVAD_PW_PAIRS=0` or `=1` overrides the
default.

### 7.2 ESP32-S3 vector kernels

`kilovad_kernels_s3.S`, about 50 instructions, built on `EE.VMULAS.S16.ACCX`, `EE.VMULAS.S16.QACC` and
`EE.SRCMB.S16.QACC`, after the pattern of esp-dsp's 16-bit FIR and matrix routines and the instruction
descriptions of the ESP32-S3 technical reference manual. The esp-dsp routines themselves do not fit: its dot
product has neither bias nor a chosen shift, and its fixed-point FFT is 16-bit with a halving in every stage,
which loses the quiet signals that the per-band normalisation of this model amplifies. The integer FFT therefore
stays in C.

One instruction pair was avoided on purpose. Preloading the bias with `EE.LD.ACCX.IP` and finishing with
`EE.SRS.ACCX` (as esp-dsp does) is the shorter kernel, but the Espressif QEMU release used here
(esp_develop_9.2.2_20260417) handles negative values in ACCX differently from the reference manual; its sources
were corrected on 2026-12-29, after the latest release. The kernel reads ACCX and does bias, shift and saturation
with base instructions, which the emulator and the manual agree on.

### 7.3 ESP32-P4 vector kernels

`kilovad_kernels_p4.S`: the same two kernels with the vector extension Xespv2p2 of the ESP32-P4, chip revisions
3.0 and later; same contract, same self-test and fallback, same option `KILOVAD_USE_PIE`. They were executed in
an emulator and then on a board with a chip of revision v3.2, with the same results and without a change to the
kernels ([HARDWARE.md](./HARDWARE.md#esp32-p4-board-and-emulator)). What they rest on, with the source of each
point:

- **Instructions:** `esp.vld.128.ip/.xp`, `esp.vst.128.ip`, `esp.zero.xacc`, `esp.vmulas.s16.xacc`,
  `esp.movx.r.xacc.l/.h`, `esp.zero.qacc`, `esp.vmulas.s16.qacc`, `esp.srcmb.s16.qacc`, `esp.movx.r/w.cfg`.
  Semantics from the ESP32-P4 Technical Reference Manual v1.0, chapter 4 "Processor Instruction Extensions
  (PIE)"; operand forms from the assembler of the toolchain (esp-14.4.0), which differs from the manual in two
  places: it takes no saturation operand on the multiply-accumulate instructions (it encodes "saturate") and no
  rounding operand on `esp.srcmb.s16.qacc` (it encodes "dynamic", see below).
- **Registers:** only x8..x15 and x24..x31 can be operands of the extension (manual, 4.4.1.1.1). The accumulator
  of the dot product, XACC, has 40 bits, the eight lane accumulators of QACC 64 bits each (40 on the ESP32-S3).
- **Alignment:** a 128-bit access is forced to a 16-byte boundary unless the bits `mis_ld` / `mis_st` of the CFG
  register of the extension are set (manual, 4.4.3). The buffers of the component are 16-byte aligned.
- **Rounding:** the shift of `esp.srcmb.s16.qacc` rounds as the field `vxrm` of CFG says when the instruction is
  encoded "dynamic" (manual, 4.4.5); 0, the reset value, is floor, which is what the C kernel computes. CFG is
  not in the per-task context of ESP-IDF (`pie_save_regs` in `portable/riscv/portasm.S` of its FreeRTOS port
  saves the Q registers, QACC, XACC, UA_STATE, SAR, SAR_BYTES and FFT_BIT_WIDTH), and esp-dsp writes it without
  restoring (`dsps_dotprod_s16_arp4.S` sets `mis_ld`). The depthwise kernel therefore sets `vxrm` to floor if it
  finds another mode and restores the register before it returns. In the emulator the self-test passes under
  each of the eight modes with this protection and fails under six of them without it; on the board the kernels
  ran with the reset value of the register only.
- **What a task has to do:** nothing. The extension is off until a task executes its first instruction of it;
  that traps, and the port enables the extension for the task, reserves the save area (about 220 bytes) on its
  stack and pins the task to its core, as for the floating-point unit (`rtos_save_pie_coproc` in `vectors.S` of
  the `riscv` component, `port.c` of the FreeRTOS port; manual, 2.7.2.3). The kernels must not be called from an
  interrupt handler.
- **Loops** are ordinary branches (five instructions per vector). The hardware loop of the chip would save two;
  esp-dsp has it commented out in its 16-bit dot product for the P4, and it was left out here too. The P4
  kernels are longer than the S3 ones by two instructions per vector and by seven per output of a dot product.
- **Earlier chip revisions** (`CONFIG_ESP32P4_SELECTS_REV_LESS_V3`) have another version of the extension, which
  the toolchain assembles from the same mnemonics with another meaning of the last operand of
  `esp.srcmb.s16.qacc`; nothing could execute it here, so the option is not offered for them and the C kernels
  are built.

## 8. The esp-sr shaped interface

`kilovad_vadn.c` fills an `esp_vadn_iface_t` (`kilovad_vadn_iface`). With esp-sr in the build the types come from
the esp-sr headers (the component's `CMakeLists.txt` looks for `espressif__esp-sr` / `esp-sr`, defines
`KILOVAD_HAVE_ESP_SR`, and detects the four members added in v3.0.0); this path is built and run by
`test_apps/compare` with esp-sr 3.0.0. Without esp-sr, `kilovad_espsr_compat.h` declares the same types with the
same names and the v3.0.0 member order, so application code written for VADNet compiles unchanged.

| Member | Behaviour here | Difference from VADNet (esp-sr 3.0.0; "measured" is from the board run of [COMPARISON.md](./COMPARISON.md)) |
|---|---|---|
| `create(name, mode, channels, min_speech_ms, min_noise_ms)` | `"kilovad"` or `NULL`: configured chunk; `"kilovad_hop<N>"`: chunk of N x 10 ms | The model is compiled in, not read from a model partition; `esp_srmodel_filter` is not involved |
| `get_samp_chunksize` | 160 x N samples (480 by default) | VADNet: 512 (32 ms) |
| `get_channel_num`, `get_samp_rate` | As given to `create`; 16 000 | None |
| `set_det_threshold`, `get_det_threshold` | One probability threshold, 0.5 to 0.9999 (the documented range), replaces the thresholds of the mode; returns 1, or 0 and keeps the old value outside the range | Measured: VADNet returns 0 for every value and clamps to 0.1 … 0.9999. The probability of this checkpoint levels off near 0.954: a higher threshold never fires |
| `detect(model, samples)` | One chunk; channels interleaved; speech if any channel is in speech | Interleaving is an assumption, esp-sr does not document its multi-channel layout |
| `get_triggered_channel` | First channel in speech at the latest `detect` that reported speech | Assumption, as above |
| `detect_mfcc`, `get_mfcc_data` | `VAD_SILENCE`, `NULL` | Not supported: kiloVAD computes log-mel features of its own |
| `clean` | Forgets the audio and the state: equal to a new instance | Measured: after `clean` VADNet does not always give the states of a new instance (25 of 1 130 frames differ on four recordings) |
| `destroy` | Frees everything | None |
| `get_channel_state` (v3) | State of one channel | None |
| `set_energy_threshold`, `get_energy_threshold` (v3) | Gate in dBFS, −100 to 0 (the documented range); returns 1, or 0 and keeps the old value outside the range. Default −100: off in practice | Measured: VADNet returns 1 and clamps to −100 … 0; its default is −60 dBFS |
| `get_energy` (v3) | Mean square of the samples (LSB^2), averaged over the `min_speech_ms` span | The header documents the same unit; the averaging window is described, not specified |

Post-processing, in this order for every chunk: the score is turned into a raw decision with the two thresholds
of the mode (on above the first, off below the second); the raw decision counts as speech only while the energy
gate is open; `min_speech_ms` of consecutive speech chunks switch the state to speech and `min_noise_ms` of
consecutive other chunks switch it back. Both times are rounded up to whole chunks (128 ms is 5 chunks of 30 ms).

Modes. `esp_vad.h` says "a more aggressive (higher mode) VAD is more restrictive in reporting speech", and the
modes here follow that sentence. **The VADNet of esp-sr 3.0.0 does the opposite** (measured: its thresholds are
0.5, 0.4, 0.3, 0.2, 0.1 for the modes 0 to 4, so a higher mode reports more speech; the VADNet page of the esp-sr
documentation says the same: "The larger the mode, the higher the speech trigger probability"). Code that
picked a VADNet mode by its measured behaviour gets the opposite tendency with the same number here; the nearest
kiloVAD mode for each VADNet mode is tabulated in [README.md](./README.md#modes-the-numbering-differs-from-what-vadnet-does).

| Mode | Probability on / off | Raw decision on the test set, float model: recall / false positive rate |
|---|---|---|
| `VAD_MODE_0` | 0.5 / 0.5 | 96.6 % / 43.2 % |
| `VAD_MODE_1` | 0.9029 / 0.7626, the hysteresis of the kiloVAD demo | 85.9 % / 13.2 % |
| `VAD_MODE_2` | 0.9029 / 0.9029 | about 78 % / 8.5 % |
| `VAD_MODE_3` | 0.93 / 0.93 | about 70 % / 5.3 % |
| `VAD_MODE_4` | 0.945 / 0.945 | about 58 % / 2.6 % |

Extra calls: `kilovad_vadn_set_hysteresis(model, on, off)` for any pair of thresholds,
`kilovad_vadn_get_prob(model, channel)` and `kilovad_vadn_get_score(model, channel, &score)`.

## 9. Memory of one detector

Static RAM of the component: 4 bytes. Everything else is one zeroed, 16-byte aligned allocation per detector
(`kilovad_create`), taken from internal RAM first and from any other heap only if internal RAM has no room
(`kv_alloc` in `kilovad_port.h`); without this rule a build with external RAM enabled puts every allocation
above 16 KB into PSRAM.

| Part | Float front end | Integer front end |
|---|---|---|
| History: 2 x 3 200 samples (the ring stored twice, so that the window is contiguous) and the block sums | 13 144 | 13 144 |
| Frame cache: mel power and cross term of 17 + 4 frames | 7 644 (float) | 15 288 (int64), and 21 exponents |
| Work buffers of a frame (samples, FFT, power) | 3 248 | 6 056 |
| Table of the mean term per exponent | | 3 456 |
| Logarithms of the window, 21 x 64 x 32 bit | 5 376 | 5 376 |
| Features, 21 x 64 x 16 bit, and the activations of the network | 5 040 | 5 040 |
| **Total with padding, as taken from the heap (measured on the target)** | **34 484 bytes** | **48 420 bytes** |

A channel of the esp-sr shaped interface is one detector plus its trigger state and the energy history (about
0.1 KB for one channel with the default trigger lengths). The stack use of
`kilovad_process` is small (no large local arrays); with the vector unit of the ESP32-P4 the task's stack carries
the save area of the unit (about 220 bytes), with the floating-point unit the usual save area of ESP-IDF.

## 10. How the tables are generated

All constants of the component are in `components/kilovad/src/kilovad_tables.c` and `.h`, generated and checked
in. Nothing is computed at start-up, and the component needs neither the checkpoint nor Python.

1. `tools/calibrate.py` runs the float model (weights from the kiloVAD 2.1k checkpoint with batch normalisation
   folded in) over the first ten recordings of the TEN VAD test set and every fifth clip of ESC-50 and records
   the largest absolute value of every tensor in `tools/calibration.json`.
2. `tools/gen_tables.py` quantises the network (`kvq.quantize`: a power-of-two scale per tensor from the
   calibrated peak with a headroom factor of 4, a power-of-two scale per layer for the weights, biases as
   `int64` with the rounding constant folded in), computes the tables of both front ends (`kvq.frontend_tables`:
   Hann window, twiddle factors, bit reversal, mel coefficients, spectrum of the window for the removal of the
   mean, the logarithm table; `kvq.float_tables` for the float front end), and writes `kilovad_tables.c`,
   `kilovad_tables.h` and `tools/kilovad_q.json`, the same integer network for the Python model.

The checkpoint is read only through the restricted loader of the playground (`torch.load` with
`weights_only=True` and an allow-list, `vad-compare/scripts/safe_load.py`), never by unpickling arbitrary
objects. Two constants of the integer front end are written by hand in `kilovad_priv.h` and `tools/kvq.py` and
have to agree: `KV_EXP_MAX` (15) and `KV_FLOOR_K` (687 195).

`make tables` regenerates the files; a regeneration from the same checkpoint gives the same bytes.

## 11. Source map

| File | Content |
|---|---|
| `components/kilovad/include/kilovad.h` | Core interface: samples in, score out |
| `components/kilovad/include/kilovad_vadn.h` | The `esp_vadn_iface_t` implementation and three extra calls |
| `components/kilovad/include/kilovad_espsr_compat.h` | The esp-sr types, for builds without esp-sr |
| `src/kilovad.c` | Detector object: front end, network, chunk handling |
| `src/kilovad_history.c` | Ring of the last 200 ms and the running sums |
| `src/kilovad_frontend.c`, `kilovad_frontend_f.c` | Integer and float front end (each file is empty unless selected) |
| `src/kilovad_net.c` | Forward pass in terms of the two kernels |
| `src/kilovad_kernels.c`, `kilovad_kernels_s3.S`, `kilovad_kernels_p4.S` | The kernels, self-test and selection |
| `src/kilovad_tables.c`, `.h` | Generated constants |
| `src/kilovad_vadn.c` | Thresholds, energy gate, trigger, channels |
| `src/kilovad_port.h` | Allocation, and what differs between ESP-IDF and a host build |
| `src/kilovad_priv.h` | Formats, structures, the kernel contract |
| `linker.lf` | Placement of code and tables in RAM for `KILOVAD_PLACE_IN_RAM` |
| `tools/kvq.py` | The bit-true Python model of both front ends and of the network; the definition of the formats |
