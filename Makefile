# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT
#
# Makefile of the kiloVAD port: host checks, test builds for the three chips, board runs, clean-up.
#
#   make help
#
# The targets that build for a chip need the ESP-IDF environment of the caller (". $IDF_PATH/export.sh" before
# make).  Nothing is built inside the source tree: everything goes to $(BUILD).

BUILD ?= $(or $(TMPDIR),/tmp)/kilovad_build
PYTHON ?= python3
# chip and front end of the test build
CHIP ?= esp32s3
FRONTEND ?= $(if $(filter esp32c3,$(CHIP)),integer,float)
# the test recording embedded into the test application: raw 16-bit mono 16 kHz, file name test.pcm
TEST_PCM ?= $(KILOVAD_TEST_PCM)
# a checkout of esp-dsp v1.8.2; without it the component manager fetches the library (into the source tree)
ESP_DSP_DIR ?= $(KILOVAD_ESP_DSP_DIR)
# the folder that holds kiloVAD/, ten-vad/, ESC-50-master/ and vad-compare/; default: the parent of this folder
PLAYGROUND ?= $(KILOVAD_PLAYGROUND)
# serial port of the board; console: uart (USB-to-UART bridge) or usb (the chip's own USB port)
PORT ?=
CONSOLE ?= uart
# 1: code and tables of the detector in RAM (CONFIG_KILOVAD_PLACE_IN_RAM)
IN_RAM ?= 0
# audio image for the comparison with VADNet (tools/make_audio_image.py)
AUDIO_IMAGE ?=

# idf.py of the exported ESP-IDF environment; if the shell has only IDF_PATH and the tools on PATH, it is started
# through python
IDF_PY ?= $(if $(shell command -v idf.py 2> /dev/null),idf.py,$(if $(wildcard $(IDF_PATH)/tools/idf.py),python $(IDF_PATH)/tools/idf.py,))

HOST := $(BUILD)/host
PG := $(if $(PLAYGROUND),--playground $(PLAYGROUND),)
PY := $(PYTHON) -I -B
APP := test_apps/pipeline
TB := $(BUILD)/$(CHIP)/$(FRONTEND)$(if $(filter 1,$(IN_RAM)),-ram,)
# fragments of the sdkconfig defaults, relative to the application folder
DEFAULTS := sdkconfig.defaults$(if $(filter integer,$(FRONTEND)),;sdkconfig.integer,)$(if $(filter usb,$(CONSOLE)),;sdkconfig.usbconsole,)$(if $(filter 1,$(IN_RAM)),;sdkconfig.ram,)
IDF_ARGS = -DIDF_TARGET=$(CHIP) $(if $(ESP_DSP_DIR),-DKILOVAD_ESP_DSP_DIR=$(ESP_DSP_DIR),)
# with a checkout of esp-dsp the component manager is not needed, and nothing is written into the source tree
NO_MANAGER = $(if $(ESP_DSP_DIR),IDF_COMPONENT_MANAGER=0,)
RUN_ENV = KILOVAD_TARGET=$(CHIP) KILOVAD_CONSOLE=$(CONSOLE) KILOVAD_IN_RAM=$(IN_RAM) KILOVAD_TEST_PCM=$(TEST_PCM) \
          KILOVAD_PYTHON="$(PYTHON) -I" $(if $(ESP_DSP_DIR),KILOVAD_ESP_DSP_DIR=$(ESP_DSP_DIR),) \
          $(if $(FRONTENDS),KILOVAD_FRONTENDS="$(FRONTENDS)",)

help:
	@echo "Host (no ESP-IDF needed; PYTHON needs numpy, torch and the playground, see VERIFICATION.md):"
	@echo "  make host                 build the C core for the host: $(HOST)/kilovad_cli, with ESP_DSP_DIR also kilovad_cli_f"
	@echo "  make check                both bit-exact checks against the Python model (integer, and float with ESP_DSP_DIR)"
	@echo "  make check-int | check-float"
	@echo "  make quality              quality against the float original (tools/evaluate.py, integer build)"
	@echo "  make levels               both front ends at 0, -20 and -40 dB (tools/evaluate_levels.py)"
	@echo "  make tables               regenerate the constant tables from the checkpoint (tools/gen_tables.py)"
	@echo "Chips (run '. \$$IDF_PATH/export.sh' first):"
	@echo "  make test-build CHIP=esp32s3|esp32c3|esp32p4 FRONTEND=float|integer TEST_PCM=<dir>/test.pcm"
	@echo "  make test-build-all TEST_PCM=...      the five builds: esp32s3 and esp32p4 with both front ends, esp32c3 integer"
	@echo "  make run-board PORT=<port> [CHIP=...] [CONSOLE=usb] [IN_RAM=1] [FRONTENDS=\"float integer\"] TEST_PCM=..."
	@echo "                            build, flash, capture the console, compare with the model (tools/run_board.sh)"
	@echo "  make run-qemu [CHIP=esp32s3|esp32c3] TEST_PCM=...      the same in QEMU: instruction counts"
	@echo "  make example              build examples/mic_vad for the ESP32-S3"
	@echo "  make compare-build [CHIP=esp32s3|esp32p4] AUDIO_IMAGE=<image>"
	@echo "                            build the comparison with VADNet (fetches esp-sr into the source tree)"
	@echo "  make compare-flash PORT=<port> [CHIP=...] [BAUD=<rate>] AUDIO_IMAGE=<image>     flash it with the audio image"
	@echo "Housekeeping:"
	@echo "  make clean                remove $(BUILD) and everything temporary in the source tree"
	@echo "Variables: BUILD=$(BUILD)  PYTHON=$(PYTHON)  ESP_DSP_DIR=$(ESP_DSP_DIR)  PLAYGROUND=$(PLAYGROUND)"

# the build directory carries a marker, and clean removes only a directory that has it
$(BUILD)/.kilovad_build:
	mkdir -p $(BUILD)
	touch $@

need-idf:
	@test -n "$(IDF_PY)" || { echo "idf.py not found (not on PATH, and IDF_PATH does not point to an ESP-IDF tree): run '. <esp-idf>/export.sh' in this shell first"; exit 2; }

need-pcm:
	@test -n "$(TEST_PCM)" -a -f "$(TEST_PCM)" || { echo "TEST_PCM (or KILOVAD_TEST_PCM) must name the test recording, a file called test.pcm"; exit 2; }

host: $(BUILD)/.kilovad_build
	$(MAKE) -C host BUILD=$(HOST) $(if $(ESP_DSP_DIR),ESP_DSP=$(ESP_DSP_DIR),)

check-int: host
	$(PY) tools/check_bitexact.py --cli $(HOST)/kilovad_cli --work $(BUILD)/check-int $(PG)

check-float: host
	@test -n "$(ESP_DSP_DIR)" || { echo "the float front end needs ESP_DSP_DIR=<checkout of esp-dsp v1.8.2>"; exit 2; }
	$(PY) tools/check_bitexact.py --cli $(HOST)/kilovad_cli_f --work $(BUILD)/check-float $(PG)

check: check-int $(if $(ESP_DSP_DIR),check-float,)

quality: host
	$(PY) tools/evaluate.py --cli $(HOST)/kilovad_cli --work $(BUILD)/quality $(PG)

levels:
	$(PY) tools/evaluate_levels.py $(PG)

tables:
	$(PY) tools/gen_tables.py $(PG)

test-build: need-idf need-pcm $(BUILD)/.kilovad_build
	$(NO_MANAGER) $(IDF_PY) -C $(APP) -B $(TB) $(IDF_ARGS) -DSDKCONFIG=$(TB)/sdkconfig -DSDKCONFIG_DEFAULTS="$(DEFAULTS)" \
	    -DKILOVAD_TEST_PCM=$(TEST_PCM) build

test-build-all:
	$(MAKE) test-build CHIP=esp32s3 FRONTEND=float
	$(MAKE) test-build CHIP=esp32s3 FRONTEND=integer
	$(MAKE) test-build CHIP=esp32c3 FRONTEND=integer
	$(MAKE) test-build CHIP=esp32p4 FRONTEND=float
	$(MAKE) test-build CHIP=esp32p4 FRONTEND=integer

run-board: need-idf need-pcm $(BUILD)/.kilovad_build
	@test -n "$(PORT)" || { echo "PORT=<serial port of the board> is required"; exit 2; }
	$(RUN_ENV) sh tools/run_board.sh $(PORT) $(BUILD)

run-qemu: need-idf need-pcm $(BUILD)/.kilovad_build
	$(RUN_ENV) sh tools/run_board.sh qemu $(BUILD)

example: need-idf $(BUILD)/.kilovad_build
	$(NO_MANAGER) $(IDF_PY) -C examples/mic_vad -B $(BUILD)/example -DSDKCONFIG=$(BUILD)/example/sdkconfig \
	    $(if $(ESP_DSP_DIR),-DKILOVAD_ESP_DSP_DIR=$(ESP_DSP_DIR),) build

compare-build: need-idf $(BUILD)/.kilovad_build
	IDF_COMPONENT_MANAGER=1 $(IDF_PY) -C test_apps/compare -B $(BUILD)/compare/$(CHIP) -DIDF_TARGET=$(CHIP) \
	    -DSDKCONFIG=$(BUILD)/compare/$(CHIP)/sdkconfig $(if $(AUDIO_IMAGE),-DKILOVAD_AUDIO_IMAGE=$(AUDIO_IMAGE),) build

compare-flash: compare-build
	@test -n "$(PORT)" || { echo "PORT=<serial port of the board> is required"; exit 2; }
	IDF_COMPONENT_MANAGER=1 $(IDF_PY) -C test_apps/compare -B $(BUILD)/compare/$(CHIP) -DIDF_TARGET=$(CHIP) \
	    -DSDKCONFIG=$(BUILD)/compare/$(CHIP)/sdkconfig -p $(PORT) $(if $(BAUD),-b $(BAUD),) flash

# Everything temporary: the build directory (only if this Makefile made it) and what tools leave in the tree.
clean:
	@if [ -f "$(BUILD)/.kilovad_build" ]; then echo "rm -rf $(BUILD)"; rm -rf "$(BUILD)"; \
	 elif [ -e "$(BUILD)" ]; then echo "$(BUILD) was not made by this Makefile: left alone"; fi
	find . -name __pycache__ -type d -prune -exec rm -rf {} +
	find . \( -name "*.pyc" -o -name "*.pyo" -o -name "sdkconfig" -o -name "sdkconfig.old" -o -name "dependencies.lock" \
	    -o -name ".DS_Store" \) -type f -exec rm -f {} +
	find . \( -name managed_components -o -name build -o -name .pytest_cache \) -type d -prune -exec rm -rf {} +

.PHONY: help need-idf need-pcm host check check-int check-float quality levels tables test-build test-build-all \
        run-board run-qemu example compare-build compare-flash clean
