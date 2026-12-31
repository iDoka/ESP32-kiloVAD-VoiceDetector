# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT
#
# Runs the whole detector on an embedded recording with the C kernels and with the vector kernels and prints every
# score, for the comparison with the Python model (tools/check_target.py).  Meant for QEMU, works on a board too.
#
#   idf.py -B <build dir outside the source tree> -DKILOVAD_TEST_PCM=<path>/test.pcm build
cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../components")
# esp-dsp comes from the component manager.  For a build without it: -DKILOVAD_ESP_DSP_DIR=<checkout of esp-dsp>
if(KILOVAD_ESP_DSP_DIR)
    list(APPEND EXTRA_COMPONENT_DIRS "${KILOVAD_ESP_DSP_DIR}")
endif()
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(kilovad_pipeline_test)
