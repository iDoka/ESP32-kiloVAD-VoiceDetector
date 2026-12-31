# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT
#
# Runs kiloVAD and the VADNet of esp-sr over the same recordings on one board (ESP32-S3 or ESP32-P4, 16 MB of
# flash and PSRAM; -DIDF_TARGET chooses the chip, see sdkconfig.defaults) and prints every
# decision of both, for tools/compare_eval.py.  The recordings come from a flash partition written from an image
# that tools/make_audio_image.py builds.
#
#   idf.py -B <build dir outside the source tree> -DIDF_TARGET=esp32s3 \
#          -DKILOVAD_AUDIO_IMAGE=<path>/audio.bin build flash
#
# esp-sr and esp-dsp come from the component manager (main/idf_component.yml and the component pin the releases);
# it writes managed_components/ and dependencies.lock next to this file.  esp-sr cannot be built without the
# manager: its own dependencies are found under their registry names only.
cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../components")
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(kilovad_compare)

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    if(KILOVAD_AUDIO_IMAGE)
        # written by "idf.py flash" together with the application
        esptool_py_flash_to_partition(flash "audio" "${KILOVAD_AUDIO_IMAGE}")
    else()
        message(WARNING "no -DKILOVAD_AUDIO_IMAGE=<file>: the audio partition is left as it is on the board")
    endif()
endif()
