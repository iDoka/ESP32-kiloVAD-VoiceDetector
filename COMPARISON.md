# kiloVAD against the VADNet of esp-sr on one ESP32-S3 board

Russian version: [COMPARISON_ru.md](./COMPARISON_ru.md).

Espressif ships its own neural voice activity detector, VADNet, in [esp-sr](https://github.com/espressif/esp-sr)
and publishes its processor and memory cost, but no accuracy figures. Here both detectors ran on the same
ESP32-S3 board over the same recordings, their decisions were recorded frame by frame, and one script evaluated
them against the same labels. Every figure of kiloVAD and VADNet below is a measurement from that one device,
unless it is marked "published". The third detector, the WebRTC VAD that esp-sr also contains, was not run on
the board: its column comes from an earlier study on a computer and is marked so.

## Summary

| | kiloVAD 2.1k, this port 0.3.0 | VADNet `vadnet1_medium`, esp-sr 3.0.0 | WebRTC VAD (measured on a computer) |
|---|---|---|---|
| Where it ran | ESP32-S3 board | the same board | computer, source WebRTC |
| Input per call | 10 to 200 ms, here 30 ms; looks at the last 200 ms | 32 ms (512 samples) | 10, 20 or 30 ms, here 30 ms |
| Output | score per call (any threshold afterwards), or a state | state per frame, no score | state per frame |
| **Pauses reported as speech at 80 / 85 / 90 % recall** | **9.1 / 13.0 / 20.9 %** | **15.9 / 25.1 / 38.9 %** | no setting this low |
| The same at the recall of WebRTC mode 3, 92.8 % | 26.4 % | 46.7 % | 45.0 % |
| at the recall of WebRTC modes 2 / 1 / 0: 94.6 / 97.7 / 98.5 % | 32.9 / 51.2 / 62.2 % | no setting this high (93.8 % at most) | 49.1 / 57.1 / 62.4 % |
| Recordings 20 dB quieter, at 80 / 85 / 90 % recall | 8.9 / 12.4 / 20.4 % | 13.0 / 19.4 / 32.0 % | not measured |
| Recordings 40 dB quieter, the same (energy gate of VADNet off) | 8.9 / 12.6 / 20.0 % | 15.1 / 19.0 % / not reached: 85.6 % recall at most | not measured |
| Recordings 40 dB quieter, recall of the default modes with 128 / 1000 ms | 89 to 100 % | 34 to 35 % (energy gate as created, −60 dBFS) | not measured |
| Area under the operating curve | 0.920 through the same 14 recall levels (0.930 with every threshold) | 0.886 (14 thresholds) | 4 points, no curve |
| Mode of the examples, decision per frame: recall / pauses as speech | mode 1 (hysteresis of the kiloVAD demo): 86.0 / 13.1 % | mode 1 (the setting its documentation shows): 86.6 / 28.9 % | mode 3 (the example of `esp_vad.h`): 92.8 / 45.0 % |
| The same modes with the trigger lengths of the audio front end, 128 / 1000 ms | 98.6 / 77.8 % | 95.5 / 80.5 % | 93 to 99 % of the pauses, modes 0 to 3 (rule reproduced from the documentation) |
| ESC-50 sample (no speech), frames reported as speech at the settings of 90.5 % recall | 14.8 % | 16.0 % | all 2 000 clips, mode 3: 62.6 % |
| Answer delay that fits the labels best | 80 to 100 ms | 180 to 240 ms | 50 ms |
| Time per call | 1 639 µs per 30 ms | 2 294 µs per 32 ms (published: 2 264) | not measured |
| Time per second of audio, load of one core | 54.6 ms, 5.5 % | 71.7 ms, 7.2 % (published: 7.08 %) | not measured |
| The same two rows on an ESP32-P4 board (400 MHz) | 1 119 µs per 30 ms; 37.3 ms, 3.7 % | 1 882 / 1 608 / 1 065 µs per 32 ms with an L2 cache of 128 / 256 / 512 KB; 58.8 / 50.3 / 33.3 ms, 5.9 / 5.0 / 3.3 % (published: 1 321 µs, 4.13 %) | not measured |
| Internal RAM per detector | 34 484 bytes | 20 628 bytes (published: 20.1 KB) | not measured |
| PSRAM | none | 306 376 bytes (published: 299.2 KB) | none |
| Flash | 22.2 KB of code and tables (version 0.3.1; 21.8 KB in 0.3.0), no model file | 84 KB of code and a model file of 287 KB in its own partition | no model file |
| Weights | 2 100 parameters | model file of 286 700 bytes | none (Gaussian mixtures) |
| Training data, as published | not stated in the files this port was made from | about 15 000 hours: 5 000 Chinese, 5 000 English, 5 000 multilingual | not a trained network |
| Licence | weights: CC BY-NC 4.0 (non-commercial); code of the port: MIT | Espressif MIT License: for use on Espressif products | BSD-style (source WebRTC) |

![Pauses reported as speech against recall, both detectors, as recorded and 20 dB quieter](./img/kilovad-vadnet-curves.svg)

What follows from the numbers:

1. **At equal recall kiloVAD takes fewer pauses between speech for speech.** Over the range both detectors reach (recall 66 to
   94 %) VADNet reports 1.4 to 2.0 times as many pause frames as speech; at 90 % recall 38.9 % against 20.9 %.
   Towards low recall the two converge (a factor of 1.2 at 55 % recall, equal at 14 %).
2. **VADNet has no setting above 93.8 % recall per frame** (its lowest threshold is 0.1; 85.6 % when the input
   is 40 dB quieter); kiloVAD has a score and reaches any recall. With the trigger lengths of the esp-sr audio
   front end both reach 99 %.
3. **With the trigger lengths 128 / 1000 ms both report most pauses of this test set as speech** (65 to 89 %):
   the rule holds the state for a second after speech, and most pauses of the set are shorter. The difference
   between the detectors shrinks to 5 to 9 points at similar recall.
4. **Quiet input.** kiloVAD normalises its input per window and its curve does not move with the level: at
   90 % recall it takes 20.9 / 20.4 / 20.0 % of the pauses for speech at 0 / −20 / −40 dB. VADNet moves. 20 dB
   quieter it gets better on pauses (32.0 % at 90 % recall), and kiloVAD stays ahead by a factor of 1.4 to 1.8.
   40 dB quieter (speech at −59 dBFS) the thresholds of its modes give it 8 to 14 points less recall, no setting reaches
   more than 85.6 % per frame, and at equal recall it takes 1.5 to 2.5 times as many pauses for speech as
   kiloVAD (15.1 against 8.9 % at 80 % recall).
5. **At −40 dB the default energy gate of VADNet silences it.** `create()` sets the gate to −60 dBFS, and 90 %
   of the frames of that material are below it: recall is 32 % per frame at the lowest threshold and 34 to 35 %
   in every mode with the trigger lengths, against 86 % and 95 % with the gate off. At −20 dB the same gate
   costs up to 2 points of recall. A product that expects input this quiet has to lower the gate
   (`set_energy_threshold`). kiloVAD has its gate off by default and gives 89 to 100 % in its modes.
6. **Noise without speech** (ESC-50 sample): at settings of equal recall the two report about the same share of
   frames as speech (16.0 % for VADNet and 14.8 % for kiloVAD at the settings of 90.5 % recall), and the two
   halves of the sample differ by more than the detectors do. The advantage of kiloVAD on the test set is in
   the pauses between speech, not in noise alone.
7. **Cost.** Per second of audio kiloVAD with a 30 ms chunk takes 24 % less processor time than VADNet
   (54.6 against 71.7 ms); with a 10 ms chunk it takes 1.9 times as much (136 ms), with 50 ms about half
   (38.3 ms). kiloVAD takes 14 KB more internal RAM and no PSRAM; VADNet took 306 KB of PSRAM. In flash kiloVAD
   is 22 KB against 84 KB of code plus a 287 KB model file. On an ESP32-P4 the order depends on the L2 cache of
   the chip, through which VADNet reads its 306 KB in PSRAM and which kiloVAD does not need: kiloVAD with a 30 ms
   chunk takes 37.3 ms per second of audio, VADNet 58.8, 50.3 or 33.3 ms with 128 KB (the ESP-IDF default), 256
   or 512 KB of L2 cache, and a larger L2 cache is taken out of the internal RAM
   ([On an ESP32-P4 board](#on-an-esp32-p4-board)).
8. **The mode numbers mean opposite things**: see [Modes](#modes).

What the numbers do not say: how the detectors compare on other speech and noise than these two sets, on other
boards, or inside the audio front end of esp-sr with its other stages. See
[Limits of this comparison](#limits-of-this-comparison).

## What was compared

| | kiloVAD | VADNet |
|---|---|---|
| Version | component 0.3.0 of this folder (the −40 dB set also with 0.3.1: the same scores, bit for bit), float front end, vector kernels | esp-sr 3.0.0 from the component registry (commit `77f8309a37fae911809bb6385efc94506b70256e`), model `vadnet1_medium` (reports itself as `vadnet1_mediumv1_Speech_1_0.5_0.1`, quantised) |
| Called through | `kilovad.h` (scores) and `kilovad_vadn_iface` (states) | `esp_vadn_iface_t` from `esp_vadn_handle_from_name()`, the model from the `model` partition |
| Chunk | 160, 480 and 800 samples for the scores; 480 for the interface | 512 samples |

**Board and configuration.** ESP32-S3 (QFN56), chip revision v0.2, 8 MB of embedded octal PSRAM at 80 MHz, CPU
at 240 MHz, ESP-IDF v5.5.7, `-O2`, instruction cache 32 KB, data cache 64 KB with 64-byte lines: the
configuration Espressif names for its own VADNet figures (theirs: chip revision v0.1). Tick 100 Hz, the test
runs in the main task at priority 1, nothing else running; 289 423 bytes of internal heap and 8 386 156 bytes of
PSRAM free at start.

**Recordings.** They are written to a flash partition and read from there, so both detectors get the same
samples:

- the TEN VAD test set: 30 recordings, 262 s, with its labels;
- the same set 20 dB and 40 dB quieter. The 16-bit samples of the recordings are multiplied by 0.1 or 0.01 and
  rounded to 16 bits again on the computer (`tools/make_audio_image.py --gain-db`), so the scaling comes after
  the quantisation of the originals and is followed by a second one: at −40 dB the peaks are ±328, 6.6 bits of
  resolution are gone, and the rounding noise of one LSB is part of the signal. This is what a 16-bit capture
  at too low a gain gives, not what a wider converter attenuated later would give. Level of the whole set: −19.3
  / −39.3 / −59.3 dBFS rms; share of 32 ms frames below −60 dBFS: 1.3 / 11.8 / 90.3 %;
- a sample of ESC-50 (environmental sounds, no speech): 100 clips of 5 s, the first two clips of every one of
  the 50 classes in the order of `meta/esc50.csv`, as two images of 50 clips.

**Runs.** Every clip starts from a new instance of the detector. Only the call of the detector is timed
(`esp_timer`), over all frames of all clips.

- VADNet gives a state and no score, so one pass over the recordings gives one point. Passes: the five modes
  with the trigger lengths of the esp-sr audio front end (128 ms of speech, 1000 ms of pause) and the energy
  gate as `create()` leaves it (−60 dBFS); the detection threshold at 14 values from 0.1 to 0.9999 with the
  shortest trigger lengths and the energy gate off (−100 dBFS); the same 14 thresholds with 128 / 1000 ms. From
  version 0.3.1 of the test, four more settings take the gate and the trigger lengths apart: the thresholds 0.1
  and 0.5 per frame with the gate as created, and with 128 / 1000 ms with the gate off. They were run on the
  −40 dB set only.
- kiloVAD prints its score per decision for chunks of 10, 30 and 50 ms (any threshold is then applied on the
  computer), and is run through its esp-sr shaped interface in the five modes with 128 / 1000 ms.

"Decision per frame" for VADNet is not quite that: asked for 32 ms of speech and 32 ms of pause it reports
32 ms and 64 ms, so it switches on after one frame and off after two. That keeps one extra frame of speech at
the end of every segment.

**Evaluation** (`tools/compare_eval.py`, the protocol and labels of `tools/evaluate.py` and of the earlier host
studies): the decisions are put on a 10 ms grid, shifted by an answer delay, and compared with the labels.
Recall is the share of speech ticks reported as speech; the false positive rate is the share of pause ticks
reported as speech. The delay is chosen per detector: for a score the one with the largest AUC, for a state the
one with the largest recall minus false positive rate, from 0 to 500 ms in steps of 10 ms. For the operating
curve of VADNet one delay is used for all thresholds (190 ms), and values between its thresholds are linear
interpolations. "Matched recall" takes the point of the kiloVAD curve with the same recall.

**WebRTC VAD** is the third column where the protocol is the same: the same test set, labels, grid and delay
rule, in the host study `vad-compare/vad_comparison.md`, section 10, of the playground this port was made in.
It ran there as source WebRTC through the Python package `webrtcvad` on a computer, frame 30 ms, modes 0 to 3,
restarted for every recording; it is not the build inside esp-sr, and mode 4 of esp-sr does not exist in source
WebRTC and was not measured.

## Accuracy on the test set

### Operating curves

False positive rate on pauses at matched recall, recordings as they are (kiloVAD: chunk 30 ms):

| VADNet threshold | Recall | Pauses as speech: VADNet | kiloVAD | Ratio |
|---|---|---|---|---|
| 0.1 (mode 4) | 93.8 % | 50.1 % | 29.9 % | 1.7 |
| 0.15 | 92.3 % | 44.8 % | 24.9 % | 1.8 |
| 0.2 (mode 3) | 90.5 % | 40.5 % | 21.3 % | 1.9 |
| 0.3 (mode 2) | 88.3 % | 33.4 % | 17.8 % | 1.9 |
| 0.4 (mode 1) | 86.6 % | 28.9 % | 15.1 % | 1.9 |
| 0.5 (mode 0) | 84.8 % | 24.7 % | 12.6 % | 2.0 |
| 0.6 | 82.9 % | 21.7 % | 11.3 % | 1.9 |
| 0.7 | 81.5 % | 18.7 % | 10.1 % | 1.9 |
| 0.8 | 79.8 % | 15.6 % | 9.1 % | 1.7 |
| 0.9 | 76.0 % | 10.8 % | 7.0 % | 1.5 |
| 0.95 | 72.1 % | 9.0 % | 5.4 % | 1.7 |
| 0.98 | 66.3 % | 6.1 % | 4.3 % | 1.4 |
| 0.995 | 55.4 % | 2.9 % | 2.3 % | 1.2 |
| 0.9999 | 13.7 % | 0.15 % | 0.15 % | 1.0 |

At fixed recall (VADNet interpolated between its thresholds):

| Recall | 60 % | 65 % | 70 % | 75 % | 80 % | 85 % | 90 % | 93 % | 95 % |
|---|---|---|---|---|---|---|---|---|---|
| kiloVAD, as recorded | 2.9 % | 4.0 % | 4.8 % | 6.5 % | 9.1 % | 13.0 % | 20.9 % | 26.7 % | 34.0 % |
| VADNet, as recorded | 4.2 % | 5.7 % | 7.9 % | 10.3 % | 15.9 % | 25.1 % | 38.9 % | 47.3 % | not reached |
| kiloVAD, 20 dB quieter | 2.9 % | 3.8 % | 4.6 % | 6.1 % | 8.9 % | 12.4 % | 20.4 % | 26.3 % | 33.5 % |
| VADNet, 20 dB quieter | 4.5 % | 5.6 % | 7.9 % | 9.8 % | 13.0 % | 19.4 % | 32.0 % | 41.9 % | not reached |
| kiloVAD, 40 dB quieter | 2.8 % | 3.7 % | 4.8 % | 6.0 % | 8.9 % | 12.6 % | 20.0 % | 26.9 % | 34.0 % |
| VADNet, 40 dB quieter | 6.8 % | 8.0 % | 10.0 % | 12.8 % | 15.1 % | 19.0 % | not reached | not reached | not reached |

One number per curve. kiloVAD has a score: its AUC is 0.9311 / 0.9301 / 0.9299 for chunks of 10 / 30 / 50 ms
(0.9327 / 0.9316 / 0.9316 at −20 dB and 0.9329 / 0.9324 / 0.9320 at −40 dB), equal to what the same build gives on a computer. VADNet has
none; the nearest thing is the area under the curve through its 14 points: 0.8858 (0.8952 at −20 dB, 0.8695 at −40 dB). The area
under the kiloVAD curve cut down to the same 14 recall levels is 0.9196 (0.9217 and 0.8980), which is the fair
figure to put next to it. At −40 dB both areas are smaller because the points of VADNet end at 85.6 % recall and
the curve is closed by a straight line from there. The states of VADNet are nested: no frame is speech at a higher threshold and
non-speech at a lower one.

Each detector at its own thresholds, decision per frame, at the best delay of each point:

| | Recall | Pauses as speech | Best delay |
|---|---|---|---|
| kiloVAD, probability above 0.5 (mode 0), chunk 10 / 30 / 50 ms | 96.5 / 96.6 / 96.5 % | 43.0 / 43.5 / 43.7 % | 80 / 90 / 100 ms |
| kiloVAD, hysteresis 0.9029 / 0.7626 (mode 1), chunk 10 / 30 / 50 ms | 85.9 / 85.9 / 86.4 % | 13.8 / 13.2 / 13.4 % | |
| kiloVAD modes 2 / 3 / 4, chunk 30 ms | 78.6 / 70.6 / 58.3 % | 8.1 / 4.9 / 2.7 % | 90 to 100 ms |
| VADNet modes 0 / 1 / 2 / 3 / 4 (thresholds 0.5 / 0.4 / 0.3 / 0.2 / 0.1) | 84.9 / 86.6 / 88.3 / 90.5 / 93.8 % | 24.6 / 28.9 / 33.4 / 40.5 / 50.1 % | 190 to 200 ms |

(The hysteresis row is evaluated at the delay of the best AUC; the mode 1 row of the summary, 86.0 / 13.1 %, at
the best delay of that point.)

### With the trigger lengths of the audio front end

128 ms of speech to switch on, 1000 ms of pause to switch off; VADNet with its energy gate at −60 dBFS, kiloVAD
with its gate off:

| Mode | VADNet: recall / pauses as speech (delay) | kiloVAD: recall / pauses as speech (delay) |
|---|---|---|
| 0 | 94.7 / 78.4 % (310 ms) | 99.8 / 89.3 % (250 ms) |
| 1 | 95.5 / 80.5 % (300 ms) | 98.6 / 77.8 % (250 ms) |
| 2 | 95.8 / 82.1 % (260 ms) | 96.8 / 75.4 % (260 ms) |
| 3 | 97.6 / 84.5 % (250 ms) | 94.2 / 72.3 % (300 ms) |
| 4 | 99.0 / 86.2 % (250 ms) | 90.8 / 65.3 % (340 ms) |

The VADNet threshold swept with these trigger lengths: from 99.0 / 86.2 % at 0.1 through 94.7 / 78.4 % at 0.5,
86.5 / 67.7 % at 0.9 and 73.5 / 49.3 % at 0.995 to 26.7 / 17.5 % at 0.9999; area under that curve 0.636. The
trigger rule is made for cutting phrases, not for accuracy per frame, and on this set it glues most pauses to
the speech around them for either detector.

### Quieter recordings: −20 and −40 dB

Same harness, same protocol, the same board. The −40 dB set was run twice, with version 0.3.0 of the port and
with 0.3.1 (the second time with the four extra settings described below), and gave the same states and scores
both times.

| | As recorded | 20 dB quieter | 40 dB quieter |
|---|---|---|---|
| Level of the set, rms; 32 ms frames below −60 dBFS | −19.3 dBFS; 1.3 % | −39.3 dBFS; 11.8 % | −59.3 dBFS; 90.3 % |
| kiloVAD, pauses as speech at 80 / 85 / 90 % recall | 9.1 / 13.0 / 20.9 % | 8.9 / 12.4 / 20.4 % | 8.9 / 12.6 / 20.0 % |
| VADNet per frame, gate off, the same | 15.9 / 25.1 / 38.9 % | 13.0 / 19.4 / 32.0 % | 15.1 / 19.0 % / not reached |
| Largest recall VADNet reaches per frame (threshold 0.1) | 93.8 % | 93.9 % | 85.6 % |
| kiloVAD AUC, chunk 30 ms | 0.9301 | 0.9316 | 0.9324 |
| Area under the 14 points of VADNet; kiloVAD through the same recalls | 0.8858; 0.9196 | 0.8952; 0.9217 | 0.8695; 0.8980 |
| Best delay: kiloVAD, chunk 10 / 30 / 50 ms; VADNet curve | 80 / 90 / 100 ms; 190 ms | 80 / 90 / 100 ms; 190 ms | 80 / 90 / 100 ms; 180 ms |
| kiloVAD above 0.5, chunk 30 ms: recall / pauses as speech | 96.6 / 43.5 % | 96.4 / 42.1 % | 95.8 / 37.8 % |
| kiloVAD mode 1 (hysteresis), per decision | 86.0 / 13.1 % | 85.7 / 12.2 % | 84.5 / 10.8 % |
| VADNet mode 0 (0.5), per frame, gate off | 84.9 / 24.6 % | 85.9 / 21.6 % | 71.1 / 10.5 % |
| VADNet mode 4 (0.1), per frame, gate off | 93.8 / 50.1 % | 93.9 / 44.5 % | 85.6 / 19.5 % |
| VADNet modes 0 to 4 with 128 / 1000 ms and the −60 dBFS gate: recall | 94.7 / 95.5 / 95.8 / 97.6 / 99.0 % | 92.8 / 94.0 / 95.2 / 96.2 / 97.5 % | 34.5 / 34.4 / 34.8 / 34.8 / 34.9 % |
| the same: pauses as speech | 78.4 / 80.5 / 82.1 / 84.5 / 86.2 % | 76.6 / 77.0 / 77.7 / 79.8 / 80.4 % | 25.5 / 26.8 / 26.8 / 27.1 / 27.1 % |
| the same: share of all frames reported as speech | 88 to 94 % | 86 to 91 % | 31 to 32 % |
| kiloVAD modes 0 to 4 with 128 / 1000 ms: recall | 99.8 / 98.6 / 96.8 / 94.2 / 90.8 % | 99.8 / 98.6 / 96.6 / 94.4 / 90.9 % | 99.8 / 98.5 / 97.3 / 94.3 / 89.4 % |
| the same: pauses as speech | 89.3 / 77.8 / 75.4 / 72.3 / 65.3 % | 89.0 / 77.9 / 75.5 / 72.1 / 65.1 % | 88.2 / 78.2 / 75.4 / 70.7 / 61.7 % |

![Pauses reported as speech against recall, both detectors, as recorded and 40 dB quieter](./img/kilovad-vadnet-curves-m40.svg)

**kiloVAD** normalises its input per window and does not depend on the level (the port follows the float
original equally at −20 and −40 dB, [VERIFICATION.md](./VERIFICATION.md)). Its curve is the same at the three
levels; the point of a fixed threshold moves a little at −40 dB (above 0.5: 95.8 / 37.8 % against 96.6 /
43.5 %), because rounding the attenuated samples to 16 bits changes the signal.

**VADNet at −40 dB: two separate effects.** The four extra settings of the −40 dB run take them apart
(recall / pauses as speech):

| VADNet, 40 dB quieter | Energy gate −60 dBFS, as `create()` leaves it | Energy gate off (−100 dBFS) |
|---|---|---|
| Decision per frame, threshold 0.1 | 32.5 / 6.5 % | 85.6 / 19.5 % |
| Decision per frame, threshold 0.5 | 25.1 / 4.3 % | 71.1 / 10.5 % |
| 128 / 1000 ms, threshold 0.1 (mode 4) | 34.9 / 27.1 % | 95.3 / 75.9 % |
| 128 / 1000 ms, threshold 0.5 (mode 0) | 34.5 / 25.5 % | 87.1 / 65.3 % |

1. **The energy gate.** With the gate at −60 dBFS the detector reports a third of the speech whatever the
   threshold: this is a collapse, not an operating curve (the threshold sweep with the gate has an area of 0.54,
   and its recall runs from 35 % at 0.1 to 15 % at 0.995). The material explains it: 90 % of its 32 ms frames
   are below −60 dBFS. How VADNet measures the energy of a frame is not documented; the −60 dBFS is what
   `get_energy_threshold()` returns after `create()`. With the gate off the modes work again. At −20 dB, where
   12 % of the frames are below the gate, it costs up to 2 points of recall.
2. **A level-dependent stage inside.** With the gate off, the same threshold gives less recall and fewer false
   alarms than at 0 dB (0.5: 71.1 / 10.5 % against 84.9 / 24.6 %), the curve ends at 85.6 % recall instead of
   93.8 %, and at matched recall it is worse than at 0 dB up to 75 % recall (6.8 against 4.2 % at 60 %) and
   better above (19.0 against 25.1 % at 85 %). Whether this is the network or its feature stage cannot be told
   from outside. At −20 dB the shift went the other way (fewer pauses taken for speech at the same recall).

At matched recall VADNet takes 1.5 to 2.5 times as many pauses for speech as kiloVAD at −40 dB over the recall
range of its thresholds 0.1 to 0.8 (58 to 86 %), and 3 to 6 times as many at its higher thresholds (24 to 51 %
recall), where both figures are small (1.4 against 0.2 % at 24 % recall).

### Against the WebRTC VAD of the host study

WebRTC VAD gives one point per mode. kiloVAD and VADNet are read off their curves at the recall of each point
(recordings as they are):

| WebRTC mode | Recall | Pauses as speech: WebRTC (computer) | kiloVAD (board) | VADNet (board) |
|---|---|---|---|---|
| 0 | 98.5 % | 62.4 % | 62.2 % | not reached |
| 1 | 97.7 % | 57.1 % | 51.2 % | not reached |
| 2 | 94.6 % | 49.1 % | 32.9 % | not reached |
| 3 | 92.8 % | 45.0 % | 26.4 % | 46.7 % |

In the host study the float original of kiloVAD with a step of 100 ms gave 65.2 / 57.4 / 33.9 / 29.1 % at these
recalls; the figures here are the port with a chunk of 30 ms. On all 2 000 clips of ESC-50 the WebRTC modes 0
to 3 reported 74.9 / 73.4 / 68.5 / 62.6 % of the frames as speech in that study, kiloVAD at the same recall 54.1
/ 46.9 / 27.9 / 22.7 %; VADNet was not run on all of ESC-50, see the sample below. The WebRTC detector adapts
to noise over time and was restarted for every recording, which may be to its disadvantage on long steady
noise.

## False triggers on noise: a sample of ESC-50

ESC-50 has no speech, so every frame reported as speech is a false trigger. The sample is 100 clips of 5 s (500 s),
two of each of the 50 classes; the figures are shares of all frames of the sample, each clip from a new
instance.

Settings that give equal recall on the test set, decision per frame (kiloVAD: chunk 30 ms, one threshold):

| Recall on the test set | VADNet threshold | kiloVAD threshold | Frames as speech: VADNet | kiloVAD |
|---|---|---|---|---|
| 93.8 % | 0.1 | 0.649 | 20.9 % | 21.5 % |
| 92.3 % | 0.15 | 0.702 | 17.8 % | 17.9 % |
| 90.5 % | 0.2 | 0.752 | 16.0 % | 14.8 % |
| 88.2 % | 0.3 | 0.801 | 12.9 % | 11.4 % |
| 86.5 % | 0.4 | 0.829 | 10.7 % | 9.5 % |
| 84.8 % | 0.5 | 0.853 | 8.8 % | 7.8 % |
| 82.9 % | 0.6 | 0.873 | 7.3 % | 6.4 % |
| 81.5 % | 0.7 | 0.885 | 5.9 % | 5.4 % |
| 79.8 % | 0.8 | 0.896 | 4.4 % | 4.6 % |
| 76.0 % | 0.9 | 0.914 | 2.8 % | 3.2 % |
| 72.1 % | 0.95 | 0.926 | 1.7 % | 2.4 % |
| 66.3 % | 0.98 | 0.937 | 0.7 % | 1.6 % |
| 55.4 % | 0.995 | 0.947 | 0.2 % | 0.5 % |
| 13.6 % | 0.9999 | 0.954 | 0.0 % | 0.0 % |

kiloVAD at its own thresholds, chunk 10 / 30 / 50 ms: 32.7 / 32.7 / 32.5 % of the decisions above 0.5, 7.3 / 6.6 / 6.4 % with the hysteresis of the demo, 13.4 / 14.0 / 13.2 % at the threshold of 90 % recall.

The modes with the trigger lengths 128 / 1000 ms (VADNet with its energy gate at −60 dBFS); share of frames in
the state "speech" and share of clips with at least one such frame:

| Mode | VADNet: frames | clips | kiloVAD: frames | clips |
|---|---|---|---|---|
| 0 | 16.5 % | 37 % | 54.1 % | 80 % |
| 1 | 20.0 % | 41 % | 16.3 % | 37 % |
| 2 | 23.2 % | 45 % | 8.9 % | 22 % |
| 3 | 26.4 % | 49 % | 3.0 % | 9 % |
| 4 | 35.2 % | 68 % | 0.03 % | 1 % |

The detectors are close here: at the settings of 90.5 % recall VADNet reports 16.0 % of the noise frames as
speech and kiloVAD 14.8 %; between 81 and 90 % recall kiloVAD is lower by 0.5 to 1.5 points, below 80 % VADNet
is lower by 0.2 to 0.9 points. The two halves of the sample differ from each other by more than the detectors
do (at 90.5 % recall kiloVAD 17.6 and 12.0 %, VADNet 18.0 and 14.0 %), so this sample shows no difference
between them. With the trigger lengths the picture follows the modes: VADNet goes from 16.5 % in mode 0 up to
35.2 % in mode 4, kiloVAD from 54.1 % in mode 0 down to 0.03 % in mode 4. Per frame, VADNet at its threshold
0.5 has a false trigger somewhere in 54 % of the clips and at 0.1 in 85 %.

For reference, the float original of kiloVAD on all 2 000 clips of ESC-50 gives 14.7 % at the threshold of
90 % recall and 7.2 % with the hysteresis of the demo (chunk 50 ms, [VERIFICATION.md](./VERIFICATION.md)); the
sample gives 13.2 % and 6.4 %.

## Modes

The two detectors share `vad_mode_t` and number their modes in opposite directions:

| Mode | kiloVAD: probability on / off | VADNet of esp-sr 3.0.0, measured: threshold |
|---|---|---|
| `VAD_MODE_0` | 0.5 / 0.5 | 0.5 |
| `VAD_MODE_1` | 0.9029 / 0.7626 | 0.4 |
| `VAD_MODE_2` | 0.9029 / 0.9029 | 0.3 |
| `VAD_MODE_3` | 0.93 / 0.93 | 0.2 |
| `VAD_MODE_4` | 0.945 / 0.945 | 0.1 |

kiloVAD follows the comment of `vad_mode_t` in `esp_vad.h`: "A more aggressive (higher mode) VAD is more
restrictive in reporting speech". VADNet of esp-sr 3.0.0 does the opposite: `get_det_threshold()` after
`create()` returns the thresholds above, and its decisions follow them (recall per frame 84.9 % in mode 0,
93.8 % in mode 4). That agrees with the VADNet page of the esp-sr documentation ("The larger the mode, the
higher the speech trigger probability") and contradicts the header; it was observed on esp-sr 3.0.0 and may be
changed upstream. kiloVAD keeps its numbering.

**Code that picked a VADNet mode by its measured behaviour gets the opposite tendency with the same number
here.** The kiloVAD mode with the nearest recall to each VADNet mode:

| VADNet mode | Per frame: VADNet | nearest kiloVAD mode | With 128 / 1000 ms: VADNet | nearest kiloVAD mode |
|---|---|---|---|---|
| 0 | 84.9 / 24.6 % | 1: 86.0 / 13.1 % | 94.7 / 78.4 % | 3: 94.2 / 72.3 % |
| 1 | 86.6 / 28.9 % | 1: 86.0 / 13.1 % | 95.5 / 80.5 % | 2: 96.8 / 75.4 % |
| 2 | 88.3 / 33.4 % | 1: 86.0 / 13.1 % | 95.8 / 82.1 % | 2: 96.8 / 75.4 % |
| 3 | 90.5 / 40.5 % | 1: 86.0 / 13.1 % | 97.6 / 84.5 % | 2: 96.8 / 75.4 % |
| 4 | 93.8 / 50.1 % | 0: 96.6 / 43.5 % | 99.0 / 86.2 % | 1: 98.6 / 77.8 % |

(Recall / pauses as speech.) The five VADNet modes span 9 points of recall per frame, the five kiloVAD modes 38
points, so four VADNet modes share one neighbour. The exact recall of a VADNet mode is reached with a threshold
instead of a mode: on this test set kiloVAD has the recall of VADNet modes 0 to 4 at the probabilities 0.85,
0.83, 0.80, 0.75 and 0.65 (one threshold, chunk 30 ms; `set_det_threshold`), where it reports 12.6, 15.1, 17.8,
21.3 and 29.9 % of the pauses as speech. On the quiet recordings the
neighbours per frame are the same; with the trigger lengths they are modes 3, 3, 3, 2, 2.

Other differences of the two interfaces that the runs showed (the full mapping is in
[DESIGN.md, section 8](./DESIGN.md#8-the-esp-sr-shaped-interface)):

| | VADNet of esp-sr 3.0.0, measured | kiloVAD |
|---|---|---|
| `set_det_threshold` | returns 0 for every value, in range or not, and sets the value clamped to 0.1 … 0.9999 (the header documents 0.5 to 0.9999 and a return of 1 on success) | returns 1 and sets 0.5 … 0.9999; returns 0 and keeps the old value otherwise |
| `set_energy_threshold` | returns 1 for every value and clamps to −100 … 0 dBFS | returns 1 inside −100 … 0 dBFS; returns 0 and keeps the old value otherwise |
| Energy gate after `create()` | −60 dBFS | −100 dBFS (off) |
| `clean()` | not the state of a new instance: 25 of 1 130 frames of the first four clips differ from a new instance (in two of the four clips, from the fourth or fifth frame on) | equal to a new instance: 0 of 1 206 frames differ |
| Shortest trigger lengths | 32 ms of speech, 64 ms of pause | one chunk each |
| Samples per call | 512 | 480 by default (160 x N) |

## Cost on the board

| | kiloVAD | VADNet, measured | VADNet, published by Espressif |
|---|---|---|---|
| Time per call: mean (min, max) | 1 362 µs (1 356, 1 482) per 10 ms; 1 639 µs (1 627, 1 757) per 30 ms; 1 916 µs (1 898, 1 986) per 50 ms | 2 294 µs (1 566, 3 653) per 32 ms | 2 264 µs per 32 ms |
| Time per second of audio | 136.2 / 54.6 / 38.3 ms | 71.7 ms | 70.8 ms |
| Load of one core | 13.6 / 5.5 / 3.8 % | 7.17 % | 7.08 % |
| Through the esp-sr shaped interface | 1 635 µs per 30 ms | | |
| Calls timed | 25 654 / 8 551 / 5 138 | 8 184 per pass, 33 passes | the 10th to the 120th call |
| Internal RAM taken by `create()` | 34 484 bytes (34 600 through the interface) | 20 628 bytes, and 320 bytes for the list of models | 20.1 KB |
| PSRAM taken by `create()` | 0 | 306 376 bytes | 299.2 KB |
| Flash: code and constants linked | 21 801 bytes | 84 237 bytes | |
| Flash: model | compiled in (13 947 of the bytes above) | 286 700 bytes; the partition image is 288 069 bytes | |

- The measured VADNet figures confirm the published ones: 20 628 bytes are 20.1 KiB, 306 376 bytes are
  299.2 KiB, and the time per frame is 1.3 % above the published 2 264 µs (their board: chip revision v0.1;
  their average: 111 calls; here: all frames of 30 recordings, each from a new instance). On the quiet
  recordings the mean was 2 305 µs.
- The time of VADNet per call ranges from 1 566 to 3 653 µs; its documentation says that `detect()` finishes one
  inference in three steps. kiloVAD takes the same time for every call (the spread is an interrupt).
- The flash figure of VADNet is the sum of the libraries that the test application links for it: the deep
  learning library 65 957, the VADNet code 5 154, the speech features 4 356, the FFT 3 611, the model unpacker
  2 879 and the JSON parser 2 280 bytes. An application that uses other parts of esp-sr shares most of these.
- Whether VADNet runs without PSRAM was not tried.
- Espressif also publishes figures for other chips: 1 986 µs per frame (6.21 %) on an ESP32-S31 at 320 MHz and
  1 321 µs (4.13 %) on an ESP32-P4 v3.1 at 400 MHz, with the same memory. Both detectors were measured on an
  ESP32-P4 here: next section. Nothing was measured on the ESP32-S31.

## On an ESP32-P4 board

The same application, built for the ESP32-P4 (`CHIP=esp32p4`), ran the test set as recorded on 31.12.2026.

**Board and configuration.** ESP32-P4, chip revision v3.2, CPU at 400 MHz, 16 MB of flash (DIO, 80 MHz), 32 MB
of PSRAM in the package (16-line mode, 200 MHz), ESP-IDF v5.5.7 in its default configuration for the chip,
`-O2`; component 0.3.2 (the code of 0.3.1), float front end with the ESP32-P4 assembly FFT of esp-dsp, vector
kernels; esp-sr 3.0.0 with its `esp32p4` libraries (the ones for chip revisions from 3.0 on). Tick 100 Hz, the
main task at priority 1, the second core idle. Flash and PSRAM are read through the L2 cache of the chip: 128 KB
with 64-byte lines in the first full run (the default of ESP-IDF), 512 KB with 128-byte lines in a second full
run, 256 KB with 64-byte lines in a short run of two VADNet passes.

| | kiloVAD | VADNet, measured | VADNet, published by Espressif |
|---|---|---|---|
| Time per call, L2 cache 128 KB: mean (min, max) | 935 µs (932, 979) per 10 ms; 1 119 µs (1 116, 1 152) per 30 ms; 1 304 µs (1 300, 1 344) per 50 ms | 1 881 to 1 885 µs (1 216, 2 739) per 32 ms | 1 321 µs per 32 ms (chip revision v3.1; cache configuration not found) |
| The same, L2 cache 256 KB | not measured | 1 608 µs (1 000, 2 418) | |
| The same, L2 cache 512 KB | 935 µs (932, 948); 1 119 µs (1 116, 1 141); 1 303 µs (1 300, 1 322) | 1 065 µs (623, 2 067) | |
| Time per second of audio | 93.5 / 37.3 / 26.1 ms for chunks of 10 / 30 / 50 ms | 58.8 / 50.3 / 33.3 ms with 128 / 256 / 512 KB | 41.3 ms |
| Load of one core | 9.4 / 3.7 / 2.6 % | 5.88 / 5.03 / 3.33 % | 4.13 % |
| Through the esp-sr shaped interface | 1 116 µs per 30 ms, with 128 and with 512 KB | | |
| Calls timed | 25 654 / 8 551 / 5 138 per run | 8 184 per pass; 37 passes with 128 KB, 37 with 512 KB, 2 with 256 KB | |
| Internal RAM taken by `create()` | 34 484 bytes (34 600 through the interface) | 20 616 to 20 660 bytes, and 320 bytes for the list of models | 20.1 KB |
| PSRAM taken by `create()` | 0 | 306 376 bytes | 299.2 KB |
| Internal heap free at the start with an L2 cache of 128 / 256 / 512 KB | 547 899 / 416 959 / 154 583 bytes | | |

- **VADNet on this chip is as fast as its L2 cache is large.** It keeps 306 KB in PSRAM, and a frame walks
  through them. With the 128 KB that ESP-IDF sets by default a frame takes 1 882 µs, 42 % above the published
  1 321 µs; with 256 KB 1 608 µs (22 % above); with 512 KB 1 065 µs (19 % below). The published figure lies
  between the last two. Which cache size, PSRAM speed and board it was taken with was not found in what was
  read of the esp-sr documentation, so these runs neither confirm nor contradict it. (On the ESP32-S3, with the
  cache configuration Espressif names, the measurement was within 1.3 % of the published one.)
- **The larger L2 cache is paid for in internal RAM.** The free internal heap at the start goes from 548 KB to
  417 KB and 155 KB: 131 KB less with 256 KB of cache, 393 KB less with 512 KB.
- **kiloVAD does not depend on it.** Its times are the same with 128 and 512 KB, and within 0.3 % of the
  pipeline test without PSRAM (932 / 1 117 / 1 301 µs, [BENCHMARK.md](./BENCHMARK.md#esp32-p4-measured-on-a-board)):
  the detector runs from the L1 caches of the core.
- **Which one is cheaper depends on that setting.** Per second of audio, with the default L2 cache kiloVAD with
  a 30 ms chunk takes 37 % less processor time than VADNet (37.3 against 58.8 ms). With 512 KB VADNet takes 11 %
  less than kiloVAD with a 30 ms chunk (33.3 against 37.3 ms) and 28 % more than kiloVAD with a 50 ms chunk
  (26.1 ms). Against the published 41.3 ms kiloVAD with a 30 ms chunk is 10 % lower.
- **Against the ESP32-S3** (240 MHz): kiloVAD with a 30 ms chunk is 1.46 times faster on the P4 (1 639 → 1 119
  µs), VADNet 1.22 times with 128 KB of L2 cache and 2.15 times with 512 KB (2 294 → 1 882 or 1 065 µs).
- **Results of kiloVAD.** Every score (25 654 / 8 551 / 5 138 for the three chunks) and every state of the five
  modes equals the ESP32-S3 run bit for bit, in both full runs, so every accuracy figure of this document holds
  on the P4 as it stands. `clean()` against a new instance: 0 of 1 206 frames differ.
- **Results of VADNet.** The two full runs on the P4 gave the same states. Against the ESP32-S3 run they differ
  in up to 27 of the 8 184 frames of a pass (6 to 18 without trigger lengths), and its figures move in the
  first decimal: pauses reported as speech at 80 / 85 / 90 % recall 15.85 / 25.35 / 38.65 % on the P4 against
  15.91 / 25.06 / 38.91 % on the S3 (kiloVAD: 9.14 / 12.99 / 20.87 % on both), area under the curve 0.8860
  against 0.8858.
  `clean()` leaves the same 25 of 1 130 frames different from a new instance.
- **Not run on the P4:** the quieter sets and the ESC-50 sample.

## Licence of esp-sr

esp-sr and the model files in it come under one licence file, the "ESPRESSIF MIT License": the usual MIT
permissions (use, copy, modify, merge, publish, distribute, sublicense, sell), granted "for use on all
ESPRESSIF SYSTEMS products", free of charge, with the copyright and permission notice to be kept in copies. The
measurement here ran on an Espressif chip. Nothing of esp-sr is in this folder: no source, no library, no model
file; `test_apps/compare` names the release in its manifest and the ESP-IDF component manager downloads it when
that application is built. What is published here are measurements and descriptions of behaviour.

## Limits of this comparison

- **One test set.** 30 recordings, 262 s, and for noise 100 clips of 5 s. The numbers describe these recordings.
- **The test set is not held out for kiloVAD's port.** The number formats of the port were calibrated on part
  of it; the port differs from the float original in 0.00 to 0.08 % of the decisions, so the effect on the
  comparison is of that size. Whether either network saw these recordings in training is not known.
- **VADNet outside its audio front end.** It was called directly through `esp_vadn_iface_t`. In an esp-sr
  application it runs inside the audio front end after other stages, which were not part of this test.
- **Per-frame decisions of VADNet carry one frame of hold** (64 ms of pause to switch off), see above.
- **One board per chip**, one frequency and flash configuration each; kiloVAD with its float front end and
  vector kernels only (its other builds are in [BENCHMARK.md](./BENCHMARK.md)). The accuracy figures, the quieter
  sets and the noise sample come from the ESP32-S3 board; the ESP32-P4 board ran the test set as recorded. The
  cache configuration was varied on the P4 only.
- **Answer delay is fitted per detector**, so a detector is not charged for answering late; the delays are in
  the tables.
- **WebRTC VAD** was measured on a computer from source WebRTC, not from the build of esp-sr; its cost on the
  chip was not measured.
- **Run-to-run differences**: the first full run used `clean()` between clips instead of new instances; VADNet
  then gave 16.7 / 26.1 / 37.5 % at 80 / 85 / 90 % recall instead of 15.9 / 25.1 / 38.9 %. kiloVAD gives the
  same bits either way.
- **Quiet material is the test set scaled digitally.** Its noise is the rounding to 16 bits; a quiet signal from
  a microphone has other noise, and a path with more than 16 bits keeps more of the signal. The gate figures of
  VADNet depend on that level and say nothing about its network.

## How to reproduce

The comparison application downloads esp-sr 3.0.0 and its dependencies (about 325 MB) into `managed_components/`
next to its sources at the first build; `make clean` removes them. It needs an ESP32-S3 board with 16 MB of
flash and octal PSRAM (the default, `CHIP=esp32s3`), or an ESP32-P4 board with 16 MB of flash and PSRAM and a
chip revision this ESP-IDF builds for by default (`CHIP=esp32p4`; [HARDWARE.md](./HARDWARE.md#chip-revision)). `<playground>` is the folder with the test sets (see [README.md](./README.md#layout)).

```sh
# 1. audio images: the test set, the same 20 and 40 dB quieter, two ESC-50 samples
python -I -B tools/make_audio_image.py --set testset --out <dir>/testset.bin --playground <playground>
python -I -B tools/make_audio_image.py --set testset --gain-db -20 --out <dir>/testset_m20.bin --playground <playground>
python -I -B tools/make_audio_image.py --set testset --gain-db -40 --out <dir>/testset_m40.bin --playground <playground>
python -I -B tools/make_audio_image.py --set esc50 --out <dir>/esc50_a.bin --playground <playground>
python -I -B tools/make_audio_image.py --set esc50 --skip-per-class 1 --out <dir>/esc50_b.bin --playground <playground>

# 2. build with one image, flash (application, model partition and audio partition), record the console
make compare-flash PORT=<port> [CHIP=esp32p4] AUDIO_IMAGE=<dir>/testset.bin BUILD=<build dir>
python tools/capture_console.py <port> --log <dir>/testset.log --marker "CMP done" --timeout 3600

# 3. evaluate
python -I -B tools/compare_eval.py --log <dir>/testset.log --image <dir>/testset.bin.json \
    --json <dir>/testset.json --playground <playground>
python -I -B tools/compare_eval.py --log <dir>/esc50_a.log --image <dir>/esc50_a.bin.json \
    --testset-json <dir>/testset.json --playground <playground>
```

One run takes about 4 minutes to flash (14 MB of audio) and 14 minutes on the board (ESP32-S3; on the ESP32-P4
3 minutes at 460 800 baud and 13 minutes). The larger L2 caches of the ESP32-P4 runs were set with one more
line of configuration (`CONFIG_CACHE_L2_CACHE_256KB=y` or `CONFIG_CACHE_L2_CACHE_512KB=y`) in a second defaults
file given to `idf.py` with `-DSDKCONFIG_DEFAULTS="sdkconfig.defaults;<that file>"`; the Makefile has no
variable for it. The figure is
`img/kilovad-vadnet-curves.svg`, generated from `img/kilovad-vadnet-curves.chart.json` by
`tools/render_figures.sh`.
