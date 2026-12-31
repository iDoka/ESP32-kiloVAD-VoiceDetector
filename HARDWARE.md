# kiloVAD port: chips, boards and what the detector asks of a task

Notes for bringing the component up on a chip: which chips are supported and how far each was taken, how to run
the test on a board, what the floating-point unit and the vector unit mean for the calling task, the ESP32-P4
board and emulator, and when to keep the detector in RAM. Timing is in [BENCHMARK.md](./BENCHMARK.md), the list of checks in
[VERIFICATION.md](./VERIFICATION.md).

## Chips

| Chip | Front end | Network kernels | How far it was taken |
|---|---|---|---|
| ESP32-S3 | float (default) or integer | vector (PIE) or C | Run on a board (chip revision v0.2, 240 MHz): scores checked against the model, time measured |
| ESP32-C3 | integer (no floating-point unit) | C | Run on a board (chip revision v0.4, 160 MHz): scores equal to the model, time measured |
| ESP32-P4, revision 3.0 and later | float (default) or integer | vector (Xespv2p2) or C | Run on a board (chip revision v3.2, 400 MHz): scores checked against the model with both front ends and both sets of kernels, time measured. Instruction counts from an emulator (QEMU built from a development branch) |
| ESP32-P4, earlier revisions | float or integer | C (the vector option is not offered) | Not built |
| Other ESP-IDF targets | integer, or float where the chip has a floating-point unit | C | Not built. The float front end on the ESP32 was not built either |

The component has no chip-specific code outside the two assembly files and the choice of the FFT kernel inside
esp-dsp; any target that ESP-IDF v5.5 supports should build the C kernels.

## Run the test on a board

```sh
. $IDF_PATH/export.sh
export KILOVAD_TEST_PCM=/some/scratch/test.pcm        # raw 16-bit mono 16 kHz; the file name must be test.pcm
export KILOVAD_PYTHON=/path/to/python-with-numpy      # for the check; default python3
tools/run_board.sh /dev/ttyUSB0 [BUILD_DIR]           # the serial port of the board; or: make run-board PORT=...
```

`KILOVAD_TARGET` selects the chip (`esp32s3` by default, `esp32c3`, `esp32p4`). The script builds
`test_apps/pipeline` once per front end (float, then integer; on the ESP32-C3 the integer one alone), flashes each
build with `idf.py flash`, resets the chip, captures the console until the line `KV done` (timeout 180 s) and
runs `tools/check_target.py` on the log; it ends with `run_board: all checks passed` or `run_board: FAILED`. The
build directories (default: under `$TMPDIR`), the sdkconfig files and the logs (`console.log`, `check.log` per
build) are outside the source tree. Flashing overwrites the bootloader, the partition table and the application
on the board, nothing else; the test firmware stays on the board. `tools/run_board.sh qemu` runs the same builds
in QEMU instead (ESP32-S3 and ESP32-C3; times are then thousands of instructions). Without `KILOVAD_ESP_DSP_DIR`
(a checkout of esp-dsp v1.8.2) the component manager fetches the library and writes `managed_components/` and
`dependencies.lock` next to the test application.

Other variables: `KILOVAD_CONSOLE` (`uart` or `usb`, see below), `KILOVAD_IN_RAM=1` (build with
`CONFIG_KILOVAD_PLACE_IN_RAM`), `KILOVAD_FRONTENDS` (which builds to run), `KILOVAD_TIMEOUT`.

Each build prints, and the check repeats and tabulates:

- `KV sys`: ESP-IDF version, chip, chip revision, cores, CPU frequency, tick rate, priority and core of the task;
  `KV cfg`: optimisation level, flash mode and speed, cache geometry;
- `KV clock`: a fifth of a second of the CPU's cycle counter and its length by `esp_timer`: the clock the core
  really runs at (in an emulator the line is not a clock);
- `KV selftest`: the result of the kernel self-test (0: the vector kernels agree with the C kernels) and the
  kernels in use; `KV frontend`: the front end built in;
- `KV run`: for chunks of 10, 30 and 50 ms, with C and with vector kernels: decisions, total time, shortest and
  longest decision, in microseconds of `esp_timer`, and the heap taken by one detector; measured with interrupts
  as in an ordinary application (tick interrupt on, task at the priority of the main task); there is no second
  measurement at a raised priority;
- `KV prof`: time per stage (front end per chunk, front end per decision, network with C kernels, network with
  vector kernels);
- `KV s`, `KV v`, `KV f`: every score, the states of the esp-sr shaped interface, and (float front end) the FFT
  words, which `check_target.py` compares with the Python model: equality for the integer front end, a largest
  score difference of 0.01 for the float front end with an assembly FFT.

The line `KV fft` times the FFT kernel on its first two calls, with cold caches; it is there for the comparison
of the values, not as a timing. `KV fftbench` (float front end) is the timing: 64 calls of the FFT kernel and of
the plain C FFT with warm caches.

### Which USB connector

A typical ESP32-S3 development board has two: one on a USB-to-UART bridge wired to UART0, one on the chip's own
USB Serial/JTAG controller. Small ESP32-C3 boards often have only the second.

- **`KILOVAD_CONSOLE=uart` (default).** The primary console is UART0 and the chip's USB port repeats the output
  (`CONFIG_ESP_CONSOLE_UART_DEFAULT=y`, `CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG=y`; both are the ESP-IDF
  defaults, see `components/esp_system/Kconfig` and "Standard I/O and Console Output", section "Secondary
  output", of the ESP-IDF Programming Guide, `docs/en/api-guides/stdio.rst`). **Use the UART connector with this
  setting.** The secondary console is output only and does not block: when the host is not reading, the driver
  waits 50 ms once and then drops the output until the host reads again (`TX_FLUSH_TIMEOUT_US` in
  `usb_serial_jtag_vfs.c`; "USB Serial/JTAG Controller Console", section "Data Buffering",
  `docs/en/api-guides/usb-serial-jtag-console.rst`), so lines can be missing from a log taken there. The UART
  console waits for every byte. The ESP32-S3 runs went this way.
- **`KILOVAD_CONSOLE=usb`.** The primary console is the chip's own USB Serial/JTAG port
  (`test_apps/pipeline/sdkconfig.usbconsole`: `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`). As primary console the
  port loses data only if the host stops reading for 50 ms; `tools/capture_console.py` reads all the time, resets
  the chip through the same port, and the test waits 1.5 s before it prints. The ESP32-C3 runs went this way, and
  every log was complete.

The ESP32-P4 board that was used has its USB connector on a USB-to-UART bridge wired to UART0 (GPIO 37 and 38);
its runs went with the default setting, and every log was complete.

## Threads, interrupts, cores

- Call the detector from a task, never from an interrupt handler.
- One detector object serves one audio stream and is not locked: calls for the same object must not overlap.
  Different objects can be used from different tasks at the same time; the component has no shared mutable state
  after the first `kilovad_create()` (which runs the kernel self-test once; create the first detector before
  several tasks start to create detectors concurrently).
- `kilovad_use_accel()` changes which kernels the detectors created afterwards get; call it before the detectors
  are created, not while another task creates one.
- `kilovad_process()` does not block, allocate or print. Its time per call is in [BENCHMARK.md](./BENCHMARK.md).
- A task that uses the float front end is pinned to its core by ESP-IDF, and so is a task that uses the vector
  kernels (next two sections).

## Floating-point unit

What ESP-IDF does with a task that uses `float`, from the ESP-IDF Programming Guide v5.5.7, API Reference, System
API, "FreeRTOS (IDF)", section "Floating Point Usage" (`docs/en/api-reference/system/freertos_idf.rst` in the
ESP-IDF tree; the section is shown for every chip with a floating-point unit, the ESP32-S3 and the ESP32-P4
among them):

- The registers of the floating-point unit are switched lazily. A context switch leaves them alone; they are
  saved to the stack of the task that used them only when a different task on the same core uses the unit, which
  raises an exception. If no other task of that core uses `float`, nothing is saved or restored.
- "When a task utilizes FPU by using a `float` type in its call flow, IDF FreeRTOS will automatically pin the
  task to the current core it is running on." A task that calls the detector with the float front end therefore
  stays on its core from the first call on, whatever affinity it was created with. (Both ports do this in their
  sources: `vPortTaskPinToCore` in `portable/riscv/portasm.S`, the comment "Used to pin unpinned tasks that use
  the FPU" in `portable/xtensa/port.c`.)
- "IDF FreeRTOS by default does not support the usage of FPU within an interrupt context." The option
  `CONFIG_FREERTOS_FPU_IN_ISR` lifts this for level-1 interrupts on the ESP32 and the ESP32-S3 only (its
  Kconfig entry); the detector should not be called from an interrupt handler in any case.
- `double` is computed in software on these chips. The component uses none in the detector path.

The performance chapter of the same guide (`docs/en/api-guides/performance/speed.rst`) advises against `float`
in general because "floating point calculations are always slower than integer calculations"; the instruction
counts and the board times in [BENCHMARK.md](./BENCHMARK.md) are the measured answer for this front end (it costs
less than half of the integer one). The integer front end does not use the unit in `kilovad_process()`; the
conversions between probabilities and scores (`kilovad_score_to_prob`, the thresholds of the esp-sr shaped
interface) are `float` in both builds.

## Vector unit

**ESP32-S3.** The vector registers are a coprocessor of the Xtensa core (`cop_ai`, save area 208 bytes,
`components/xtensa/esp32s3/include/xtensa/config/tie.h`) and are handled like the floating-point unit: saved
lazily into the coprocessor save area that every task has on its stack, and the first use pins the task to its
core ("CP operations are incompatible with unpinned tasks. Thus we pin the task to the current running core",
`portable/xtensa/portasm.S` of the FreeRTOS port). Nothing has to be done by the application. This holds for the
integer front end too, when the vector kernels are in use. The vector kernels were run on a board.

**ESP32-P4.** The extension is off until a task executes its first instruction of it; that traps, and ESP-IDF
enables the extension for the task, reserves the save area (about 220 bytes) on its stack and pins the task to
its core, as for the floating-point unit. One register of the extension, CFG (rounding mode and alignment
bits), is not part of that per-task context, and library code changes it; the depthwise kernel protects itself
against a foreign rounding mode and restores the register. Sources and details:
[DESIGN.md, section 7.3](./DESIGN.md#73-esp32-p4-vector-kernels). The vector kernels were run on a board (chip
revision v3.2), from a task that also uses the floating-point unit.

## ESP32-P4: board and emulator

The component builds for the ESP32-P4 (ESP-IDF v5.5.7) with the float front end, the P4 assembly FFT of esp-dsp
and the vector kernels of `kilovad_kernels_p4.S`; the integer front end can be selected as on the ESP32-S3.

### Chip revision

Revisions below 3.0 and from 3.0 on are different hardware for ESP-IDF, and one image serves one of the two
groups only (`components/esp_hw_support/port/esp32p4/Kconfig.hw_support` of ESP-IDF v5.5.7: "Support of ESP32-P4
rev. <3.0 and >=3.0 is mutually exclusive"):

| | Default configuration of ESP-IDF v5.5.7 | With `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y` |
|---|---|---|
| Chip revisions the image accepts | 3.1 to 3.99 (`CONFIG_ESP32P4_REV_MIN_301`; 3.0 can be chosen as the minimum) | 0.x and 1.x |
| CPU clock | 400 MHz | 360 MHz |
| Vector kernels of this component | built (`CONFIG_KILOVAD_USE_PIE`, default on) | not offered: C kernels |

Nothing has to be set for a chip of revision 3.1 or later: the test application has no ESP32-P4 specific
settings, and its image started on the v3.2 chip of the board as built. The second column was not built here.
Other versions of ESP-IDF may have another default; check the option in the Kconfig file named above.

### Board

The runs were made on a board with an ESP32-P4 of revision v3.2 (40 MHz crystal, 16 MB of flash, 32 MB of PSRAM
in the package) whose USB connector goes to a USB-to-UART bridge on UART0:

```sh
make run-board PORT=<serial port of the board> CHIP=esp32p4 TEST_PCM=/some/scratch/test.pcm BUILD=/some/scratch/build
make run-board PORT=<serial port of the board> CHIP=esp32p4 IN_RAM=1 TEST_PCM=... BUILD=...    # code and tables in RAM
```

Both front ends are built, flashed and checked one after the other, as on the ESP32-S3
([Run the test on a board](#run-the-test-on-a-board)). The test prints the configured clock (`KV sys`) and
measures the real one (`KV clock`: 400.00 MHz on this board). The pipeline test does not enable PSRAM and
configures 2 MB of flash, so that it runs on any ESP32-P4 board; the comparison application
(`test_apps/compare`, `CHIP=esp32p4`) needs the PSRAM and 16 MB of flash. Flashing used the default 460 800 baud
of `idf.py`; at 921 600 baud esptool lost the connection through this bridge right after the change of speed.

On the board the test application runs to its end with both front ends, with the code in flash and in RAM: the
kernel self-test passes (the vector kernels agree with the C kernels on 256 random comparisons), the integer
front end gives the scores of the model exactly with the C and with the vector kernels, and the float front end
gives the figures of the ESP32-S3 and of the emulator ([VERIFICATION.md](./VERIFICATION.md)). Times:
[BENCHMARK.md](./BENCHMARK.md#esp32-p4-measured-on-a-board).

### Emulator

The emulator is what counts instructions; it is also where the kernels ran before a board was available. **It
is not a released one.** The Espressif QEMU release installed with ESP-IDF (esp_develop_9.2.2_20260417) has no
ESP32-P4 machine. The release esp-develop-9.2.2-20261109 has the machine but not the vector extension: the test
application stops there with an illegal-instruction panic at the first vector instruction of the self-test. The
development branch `esp-develop` of github.com/espressif/qemu has both (the extension is in
`target/riscv/xespv2p2.decode`, `esp_pie_helper.c` and `insn_trans/trans_esp_pie.c.inc`, generated from the
encoding table of Xespv2p2); commit ce103f6a of 2026-12-30 was built from source for this (macOS on arm64,
`--target-list=riscv32-softmmu` with gnutls and FUSE disabled) and started by hand, because `idf.py qemu` of
ESP-IDF v5.5.7 does not know the chip (and `tools/run_board.sh qemu` refuses it for the same reason):

```sh
make test-build CHIP=esp32p4 FRONTEND=float TEST_PCM=/some/scratch/test.pcm BUILD=/some/scratch/build
cd /some/scratch/build/esp32p4/float
python -m esptool --chip esp32p4 merge_bin --output=flash.bin --fill-flash-size=4MB @flash_args
qemu-system-riscv32 -M esp32p4 -L <qemu sources>/pc-bios -drive file=flash.bin,if=mtd,format=raw \
    -nographic -icount shift=0 -serial file:console.log -monitor none
python -I -B <port>/tools/check_target.py --log console.log --pcm /some/scratch/test.pcm
```

There the test application runs to its end with both front ends and gives what the board gives. The emulated
chip reports revision 3.1 and 400 MHz; its `KV clock` line is not a clock.

**What the emulator showed and what the board added.** The emulator and the kernels were written from the same
manual, so agreement in the emulator showed that the kernels do what the manual says, with the operand forms the
assembler produces; it could not show that the silicon does the same (on the ESP32-S3 two instructions of the
vector extension behaved differently in QEMU and in the manual). The board run closed that gap for a chip of
revision v3.2: no instruction trapped, the self-test passed, and every score is the one of the emulator, for
the integer front end bit for bit and for the float front end with the same 47 / 12 / 6 scores that differ from
the model. No difference between the emulator and the silicon was found. On a chip the self-test at start-up
catches a kernel that computes something else and falls back to C; it cannot catch an instruction that traps.
`CONFIG_KILOVAD_USE_PIE=n` builds the C kernels alone.

## Code and tables in RAM

By default the code of the component (8 to 12 KB) and its constant tables (11 to 14 KB) stay in flash and are
read through the flash cache of the chip. `CONFIG_KILOVAD_PLACE_IN_RAM=y` links them into IRAM and DRAM instead
(`components/kilovad/linker.lf`). The scores are the same.

Whether it helps depends on the cache. The ESP32-C3 has one 16 KB cache for code and constants, smaller than the
detector: on the board the option took 7 to 11 % off every decision. The ESP32-S3 has 16 KB for code and 32 KB
for data in the default configuration (configurable up to 32 and 64 KB); the option was not measured there. On
the ESP32-P4 the option was measured and does not change the mean time of a decision (within 0.3 %): the
detector fits the L1 caches of the core. It only removes the longer first decision after a pause (up to 0.6 ms)
and takes 23 to 24 KB of internal RAM. The RAM the option takes is permanent, so it is off by default. Numbers: [BENCHMARK.md](./BENCHMARK.md).

The option moves the detector only. The FFT kernel of esp-dsp (float front end) and the C library stay where the
project puts them.

## Building for another target or by hand

```sh
cd test_apps/pipeline                     # or the application that uses the component
idf.py -B /some/scratch/build -DIDF_TARGET=esp32c3 -DSDKCONFIG=/some/scratch/build/sdkconfig \
       -DKILOVAD_TEST_PCM=/some/scratch/test.pcm build
idf.py -B /some/scratch/build -DSDKCONFIG=/some/scratch/build/sdkconfig \
       qemu --qemu-extra-args "-icount shift=0" > /some/scratch/console.log     # or flash a board and capture
python -I -B ../../tools/check_target.py --log /some/scratch/console.log --pcm /some/scratch/test.pcm
```

- The sdkconfig defaults of the test application are independent of the chip; `sdkconfig.defaults.esp32s3` adds
  the 240 MHz setting for that chip. Further fragments are combined with
  `-DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.integer"` (integer front end on a chip with a
  floating-point unit), `sdkconfig.usbconsole`, `sdkconfig.ram`.
- The component manager fetches esp-dsp and writes `dependencies.lock` and `managed_components/` into the
  project directory. To build without it, set `IDF_COMPONENT_MANAGER=0` and add
  `-DKILOVAD_ESP_DSP_DIR=<checkout of esp-dsp v1.8.2>` to the first `idf.py` call (the checkout directory must be
  named `esp-dsp`).
- With instruction counting (`-icount shift=0`) the `us` figures of the log are thousands of instructions; on a
  board they are microseconds.
- A build with the C version of the esp-dsp FFT on a target (`CONFIG_DSP_ANSI`) was not tried; there the
  component calls `dsps_fft4r_init_fc32(NULL, 256)`, which makes the library allocate a table of its own if the
  application has not initialised it, and an application that needs larger radix-4 FFTs of esp-dsp has to
  initialise the library before it creates a detector.
