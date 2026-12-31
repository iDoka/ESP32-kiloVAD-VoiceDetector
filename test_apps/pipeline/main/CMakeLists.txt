# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    if(NOT KILOVAD_TEST_PCM)
        message(FATAL_ERROR "pass -DKILOVAD_TEST_PCM=<path>/test.pcm (16-bit mono, 16 kHz); the file name must be test.pcm")
    endif()
endif()

idf_component_register(SRCS "pipeline_main.c" "ref_fft.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES kilovad esp_timer heap esp_hw_support esp_system
                       EMBED_FILES "${KILOVAD_TEST_PCM}")

# the profile at the end of the run calls the stages of the detector one by one through the private header
idf_component_get_property(kilovad_dir kilovad COMPONENT_DIR)
target_include_directories(${COMPONENT_LIB} PRIVATE "${kilovad_dir}/src")

# the yardstick FFT: one IEEE operation per C operation
set_source_files_properties("ref_fft.c" PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
