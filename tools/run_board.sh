#!/bin/sh
# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT
#
# run_board.sh -- build test_apps/pipeline for one chip, flash it, capture the console and check it.
#
#   tools/run_board.sh PORT [BUILD_DIR]      a board on serial port PORT
#   tools/run_board.sh qemu [BUILD_DIR]      the same builds in QEMU (times are then thousands of instructions)
#
# The chip is KILOVAD_TARGET (esp32s3 by default; esp32c3, esp32p4).  One build per front end is run, one after
# the other: float and integer where the chip has a floating-point unit, integer alone on the ESP32-C3.  Each
# prints the time per decision for chunks of 10, 30 and 50 ms with the vector kernels and with the C kernels, the
# time per stage and every score.  tools/check_target.py compares the scores with the Python model (integer front
# end: equal; float front end: within the tolerance stated there) and prints the time tables.
#
# Flashing writes the bootloader, the partition table and the application of the test (idf.py flash); whatever
# firmware is on the board is overwritten.
#
# Before:  . $IDF_PATH/export.sh
# Environment:
#   KILOVAD_TEST_PCM      the test recording, raw 16-bit mono 16 kHz, named test.pcm            (required)
#   KILOVAD_ESP_DSP_DIR   a checkout of esp-dsp v1.8.2; without it the component manager fetches the library
#                         and leaves managed_components/ and dependencies.lock next to the test application
#   KILOVAD_PYTHON        Python with numpy for the check (default: python3)
#   KILOVAD_TARGET        esp32s3 (default), esp32c3 or esp32p4
#   KILOVAD_CONSOLE       uart (default): the console is UART0, the connector of the USB-to-UART bridge, and the
#                         chip's own USB port repeats the output;  usb: the console is the chip's own USB
#                         Serial/JTAG port, for boards that have no other connector
#   KILOVAD_IN_RAM        1: build with CONFIG_KILOVAD_PLACE_IN_RAM (code and tables of the detector in RAM)
#   KILOVAD_FRONTENDS     which builds to run (default: "float integer", on the ESP32-C3 "integer")
#   KILOVAD_TIMEOUT       seconds to wait for the end of one run (default: 180 on a board, 900 in QEMU)
#   CMAKE_BUILD_PARALLEL_LEVEL   number of compile jobs (idf.py honours it)
# BUILD_DIR defaults to a directory under ${TMPDIR:-/tmp}; nothing is written into the source tree.
set -u

if [ $# -lt 1 ]; then
    sed -n '2,32p' "$0"
    exit 2
fi
target=$1
here=$(cd "$(dirname "$0")" && pwd)
app=$here/../test_apps/pipeline
build=${2:-${TMPDIR:-/tmp}/kilovad_board_build}
check_python=${KILOVAD_PYTHON:-python3}
chip=${KILOVAD_TARGET:-esp32s3}
console=${KILOVAD_CONSOLE:-uart}
case $chip in
    esp32s3|esp32p4) frontends=${KILOVAD_FRONTENDS:-float integer} ;;
    esp32c3) frontends=${KILOVAD_FRONTENDS:-integer} ;;
    *) echo "unknown KILOVAD_TARGET '$chip' (esp32s3, esp32c3, esp32p4)"; exit 2 ;;
esac
case $console in
    uart|usb) ;;
    *) echo "unknown KILOVAD_CONSOLE '$console' (uart, usb)"; exit 2 ;;
esac
if [ "$target" = qemu ] && [ "$chip" = esp32p4 ]; then
    echo "idf.py has no QEMU target for the ESP32-P4: see HARDWARE.md for the manual start"
    exit 2
fi

if [ -z "${IDF_PATH:-}" ] || [ ! -f "$IDF_PATH/tools/idf.py" ]; then
    echo "IDF_PATH is not set: run '. <esp-idf>/export.sh' first"
    exit 2
fi
if [ -z "${KILOVAD_TEST_PCM:-}" ] || [ ! -f "$KILOVAD_TEST_PCM" ]; then
    echo "KILOVAD_TEST_PCM must name the test recording (test.pcm)"
    exit 2
fi
if [ -n "${KILOVAD_ESP_DSP_DIR:-}" ]; then
    IDF_COMPONENT_MANAGER=0
    export IDF_COMPONENT_MANAGER
fi
idf() {
    python "$IDF_PATH/tools/idf.py" -C "$app" -B "$b" -DIDF_TARGET="$chip" -DSDKCONFIG="$b/sdkconfig" \
        -DSDKCONFIG_DEFAULTS="$defaults" \
        -DKILOVAD_TEST_PCM="$KILOVAD_TEST_PCM" ${KILOVAD_ESP_DSP_DIR:+-DKILOVAD_ESP_DSP_DIR="$KILOVAD_ESP_DSP_DIR"} "$@"
}

# idf.py starts QEMU as a child of a child: end the whole tree
kill_tree() {
    for child in $(pgrep -P "$1"); do
        kill_tree "$child"
    done
    kill "$1" 2>/dev/null
}

failed=0
for fe in $frontends; do
    b=$build/$chip/$fe
    log=$b/console.log
    defaults=$app/sdkconfig.defaults
    if [ "$console" = usb ]; then
        defaults="$defaults;$app/sdkconfig.usbconsole"
    fi
    if [ "${KILOVAD_IN_RAM:-0}" = 1 ]; then
        defaults="$defaults;$app/sdkconfig.ram"
        b=$b-ram
        log=$b/console.log
    fi
    case $fe in
        float) ;;
        integer) defaults="$defaults;$app/sdkconfig.integer" ;;
        *) echo "unknown front end '$fe' (float, integer)"; exit 2 ;;
    esac
    mkdir -p "$b"
    echo "== $chip, $fe front end: build in $b"
    if ! idf build > "$b/build.log" 2>&1; then
        tail -n 30 "$b/build.log"
        echo "build failed, full log: $b/build.log"
        exit 1
    fi
    rm -f "$log"
    if [ "$target" = qemu ]; then
        echo "== $fe front end: QEMU"
        timeout=${KILOVAD_TIMEOUT:-900}
        idf qemu --qemu-extra-args "-icount shift=0" > "$log" 2>&1 &
        pid=$!
        t=0
        while [ $t -lt "$timeout" ] && ! grep -q "^KV done" "$log" 2>/dev/null && kill -0 $pid 2>/dev/null; do
            sleep 2
            t=$((t + 2))
        done
        kill_tree $pid
        wait $pid 2>/dev/null
    else
        echo "== $fe front end: flash through $target"
        if ! idf -p "$target" flash > "$b/flash.log" 2>&1; then
            tail -n 20 "$b/flash.log"
            echo "flashing failed, full log: $b/flash.log"
            exit 1
        fi
        echo "== $fe front end: console"
        python "$here/capture_console.py" "$target" --log "$log" --timeout "${KILOVAD_TIMEOUT:-180}" || failed=1
    fi
    echo "== $fe front end: check of $log"
    $check_python -B "$here/check_target.py" --log "$log" --pcm "$KILOVAD_TEST_PCM" | tee "$b/check.log"
    grep -q "^RESULT: target output" "$b/check.log" || failed=1
done
if [ $failed -ne 0 ]; then
    echo "run_board: FAILED"
    exit 1
fi
echo "run_board: all checks passed"
