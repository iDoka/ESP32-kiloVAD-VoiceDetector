# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT
#
# Host build of the C core for the bit-exactness tests.
#
# The objects go to $(BUILD), outside the source tree by default (object files record absolute paths).
#   make                              integer front end: $(BUILD)/kilovad_cli
#   make ESP_DSP=/path/to/esp-dsp     also the float front end: $(BUILD)/kilovad_cli_f
#   make BUILD=/some/dir
#   make OPT="-O1 -g -fsanitize=undefined,address" LDFLAGS="-fsanitize=undefined,address"     another optimisation
#   make DEFS=-DKILOVAD_MSB_TABLE     the byte table instead of count-leading-zeros, as on the ESP32-C3
#
# The float front end takes its FFT from esp-dsp (the release named in components/kilovad/idf_component.yml).  A
# host build compiles the C version of that FFT from a checkout of the library, with the few ESP-IDF headers it
# asks for replaced by the stand-ins in espdsp_host/.  Floating-point contraction is switched off everywhere, so
# the result does not depend on whether the host has a fused multiply-add.

BUILD ?= $(or $(TMPDIR),/tmp)/kilovad-host-build
CC ?= cc
OPT ?= -O2 -g0
DEFS ?=
# -ffp-contract=off is not optional: with it the float front end gives the bits of the Python model
CFLAGS := $(OPT) $(DEFS) -std=c11 -ffp-contract=off -D_POSIX_C_SOURCE=200112L
WARN := -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion
SRC_DIR := ../components/kilovad
SRCS := kilovad.c kilovad_history.c kilovad_frontend.c kilovad_frontend_f.c kilovad_net.c kilovad_kernels.c \
        kilovad_tables.c kilovad_vadn.c
HDRS := $(wildcard $(SRC_DIR)/src/*.h) $(wildcard $(SRC_DIR)/include/*.h)
OBJS := $(addprefix $(BUILD)/int/,$(SRCS:.c=.o)) $(BUILD)/kilovad_cli.o
TARGETS := $(BUILD)/kilovad_cli

ifneq ($(ESP_DSP),)
DSP_INC := -Iespdsp_host -I$(ESP_DSP)/modules/common/include -I$(ESP_DSP)/modules/fft/include
DSP_SRCS := dsps_fft4r_fc32_ansi.c dsps_fft4r_bitrev_tables_fc32.c dsps_fft2r_fc32_ansi.c \
            dsps_fft2r_bitrev_tables_fc32.c
OBJS_F := $(addprefix $(BUILD)/float/,$(SRCS:.c=.o)) $(addprefix $(BUILD)/dsp/,$(DSP_SRCS:.c=.o)) \
          $(BUILD)/dsp/dsp_host.o $(BUILD)/kilovad_cli.o
TARGETS += $(BUILD)/kilovad_cli_f
endif

all: $(TARGETS)

$(BUILD)/int $(BUILD)/float $(BUILD)/dsp:
	mkdir -p $@

$(BUILD)/int/%.o: $(SRC_DIR)/src/%.c $(HDRS) | $(BUILD)/int
	$(CC) $(CFLAGS) $(WARN) -I$(SRC_DIR)/include -I$(SRC_DIR)/src -c $< -o $@

$(BUILD)/float/%.o: $(SRC_DIR)/src/%.c $(HDRS) | $(BUILD)/float
	$(CC) $(CFLAGS) $(WARN) -DKILOVAD_FLOAT_FRONTEND=1 -I$(SRC_DIR)/include -I$(SRC_DIR)/src $(DSP_INC) -c $< -o $@

$(BUILD)/dsp/%.o: $(ESP_DSP)/modules/fft/float/%.c | $(BUILD)/dsp
	$(CC) $(CFLAGS) -w $(DSP_INC) -c $< -o $@

$(BUILD)/dsp/dsp_host.o: espdsp_host/dsp_host.c | $(BUILD)/dsp
	$(CC) $(CFLAGS) $(WARN) -c $< -o $@

$(BUILD)/kilovad_cli.o: kilovad_cli.c $(wildcard $(SRC_DIR)/include/*.h) | $(BUILD)/int
	$(CC) $(CFLAGS) $(WARN) -I$(SRC_DIR)/include -c $< -o $@

$(BUILD)/kilovad_cli: $(OBJS)
	$(CC) $(LDFLAGS) $(OBJS) -lm -o $@

$(BUILD)/kilovad_cli_f: $(OBJS_F)
	$(CC) $(LDFLAGS) $(OBJS_F) -lm -o $@

clean:
	rm -rf $(BUILD)

.PHONY: all clean
