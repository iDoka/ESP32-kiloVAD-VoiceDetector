# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT
#
# Both front ends are listed; each file is empty unless its front end is selected (KILOVAD_FLOAT_FRONTEND).
set(srcs
    "src/kilovad.c"
    "src/kilovad_history.c"
    "src/kilovad_frontend.c"
    "src/kilovad_frontend_f.c"
    "src/kilovad_net.c"
    "src/kilovad_kernels.c"
    "src/kilovad_tables.c"
    "src/kilovad_vadn.c")

if(CONFIG_KILOVAD_USE_PIE AND CONFIG_IDF_TARGET_ESP32S3)
    list(APPEND srcs "src/kilovad_kernels_s3.S")
elseif(CONFIG_KILOVAD_USE_PIE AND CONFIG_IDF_TARGET_ESP32P4)
    list(APPEND srcs "src/kilovad_kernels_p4.S")
endif()

# esp-dsp supplies the FFT of the float front end.  The component manager fetches the release pinned in
# idf_component.yml; a build without the manager needs a checkout of it among the component directories.
idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "src"
                       PRIV_REQUIRES esp-dsp
                       LDFRAGMENTS "linker.lf")

# One IEEE operation per C operation in the float front end: no fused multiply-add.  This is what makes its
# results the same on every target and in the Python model (the assembly FFT of esp-dsp excepted).
set_source_files_properties("src/kilovad_frontend_f.c" PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")

# With esp-sr in the build, kilovad_vadn.h takes the interface types from its headers instead of declaring them.
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    idf_build_get_property(build_components BUILD_COMPONENTS)
    foreach(name espressif__esp-sr esp-sr)
        if(name IN_LIST build_components)
            idf_component_get_property(espsr_lib ${name} COMPONENT_LIB)
            idf_component_get_property(espsr_dir ${name} COMPONENT_DIR)
            target_link_libraries(${COMPONENT_LIB} PUBLIC ${espsr_lib})
            target_compile_definitions(${COMPONENT_LIB} PUBLIC KILOVAD_HAVE_ESP_SR=1)
            # the interface structure got four more members in esp-sr v3.0.0
            file(GLOB_RECURSE espsr_iface "${espsr_dir}/include/${IDF_TARGET}/esp_vadn_iface.h")
            if(espsr_iface)
                list(GET espsr_iface 0 espsr_iface)
                file(READ "${espsr_iface}" espsr_iface_text)
                string(FIND "${espsr_iface_text}" "get_channel_state" espsr_v3)
                if(NOT espsr_v3 EQUAL -1)
                    target_compile_definitions(${COMPONENT_LIB} PUBLIC KILOVAD_VADN_V3=1)
                endif()
            endif()
            break()
        endif()
    endforeach()
endif()
