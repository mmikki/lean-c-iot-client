# The C spike's replay on QEMU's mps2-an386 (replay.c): one firmware for
# each kind of device record.py traced, as limits are build-time
# settings. On the client's firmware build: its board, FreeRTOS and Mbed
# TLS. Build and run with run.sh.
cmake_minimum_required(VERSION 3.20)
project(recon_replay C)

set(RECON_TRACES "" CACHE PATH "record.py's output: <kind>.cbor and <kind>.defines")
if(NOT EXISTS ${RECON_TRACES})
    message(FATAL_ERROR "no traces: run record.py, or run.sh")
endif()

set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../..)
set(SPIKE ${CMAKE_CURRENT_SOURCE_DIR}/../c)   # the PSA stubs
set(RECON ${ROOT}/src/recon)                    # the client's module: the device's side
set(BOARD ${ROOT}/boards/mps2-an386)   # for iotc_firmware()
add_subdirectory(${ROOT}/firmware firmware)

set(RECON_WARNINGS -Wall -Wextra -Werror -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes
    -Wcast-qual -Wwrite-strings -Wundef)

file(GLOB TRACES ${RECON_TRACES}/*.cbor)
foreach(trace ${TRACES})
    get_filename_component(kind ${trace} NAME_WE)
    file(READ ${RECON_TRACES}/${kind}.defines defines)
    string(STRIP "${defines}" defines)
    set(name replay-${kind})
    iotc_firmware(${name} replay.c ${RECON}/recon_device.c ${RECON}/recon_cbor.c ${RECON}/recon_psa.c
        ${SPIKE}/psa_stubs.c)
    target_include_directories(${name}.axf PRIVATE ${ROOT}/include/iotc/recon)
    target_compile_definitions(${name}.axf PRIVATE ${defines} RECON_TRACE="${trace}")
    target_compile_options(${name}.axf PRIVATE ${RECON_WARNINGS})
    target_link_libraries(${name}.axf PRIVATE tfpsacrypto iotc_pal_freertos_mbedtls test_entropy)
    set_source_files_properties(replay.c PROPERTIES OBJECT_DEPENDS ${trace})
endforeach()
