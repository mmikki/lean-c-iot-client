# The firmware for QEMU's mps2-an386 (api-design.md, section 17): the
# client built as a device builds it, the root project without its unit
# tests, with FreeRTOS. Build with scripts/firmware.sh, which runs
#
#   cmake -S firmware -B build/fw -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
#       -DCMAKE_TOOLCHAIN_FILE=boards/mps2-an386/arm-none-eabi.cmake
#
# Targets:
#   boot.axf      FreeRTOS starts, the log contract's first record, exit 0 (7a)
#   test_pal.axf  the FreeRTOS PAL's Unity tests, over QEMU's network (7b)
#   iotc_ref.axf  the reference firmware, iotc-ref on FreeRTOS (7d)
cmake_minimum_required(VERSION 3.20)
project(iotc_firmware C)

set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(BOARD ${ROOT}/boards/mps2-an386)
set(KERNEL ${ROOT}/third_party/freertos-kernel)
set(TCP ${ROOT}/third_party/freertos-plus-tcp/source)
if(NOT EXISTS ${KERNEL}/tasks.c OR NOT EXISTS ${TCP}/FreeRTOS_IP.c)
    message(FATAL_ERROR "FreeRTOS is missing: run scripts/fetch.sh")
endif()

# The client, as a device builds it. IOTC_FW_MEASURE builds the reference
# firmware that reports its memory (7e: scripts/memory.sh firmware, into
# build/fw-measure); IOTC_FW_TLS_POOL sets Mbed TLS's pool, in bytes.
# The firmware's is 36 KiB, not iotc_config.h's 38: with the store's
# buffers in the PAL (section 24), 38 KiB would take the client over
# MEM-1's 48 KiB (owner, 2026-12-15; api-design.md, 25.11).
option(IOTC_FW_MEASURE "The reference firmware reports its memory (7e)" OFF)
set(IOTC_FW_TLS_POOL "" CACHE STRING "Mbed TLS's pool in bytes; empty: the firmware's 36 KiB")
if(IOTC_FW_TLS_POOL)
    add_compile_definitions(IOTC_TLS_POOL=${IOTC_FW_TLS_POOL})
else()
    add_compile_definitions(IOTC_TLS_POOL=36864)
endif()
set(IOTC_BUILD_TESTS OFF CACHE BOOL "" FORCE)
if(IOTC_FW_MEASURE)
    set(IOTC_TLS_CONFIG_DIR ${CMAKE_CURRENT_SOURCE_DIR}/config/measure)
else()
    set(IOTC_TLS_CONFIG_DIR ${CMAKE_CURRENT_SOURCE_DIR}/config)
endif()
add_subdirectory(${ROOT} iotc)

# --- FreeRTOS -------------------------------------------------------------------
add_library(freertos STATIC
    ${KERNEL}/tasks.c ${KERNEL}/list.c ${KERNEL}/queue.c ${KERNEL}/timers.c ${KERNEL}/event_groups.c
    ${KERNEL}/portable/GCC/ARM_CM4F/port.c ${KERNEL}/portable/MemMang/heap_4.c)
target_include_directories(freertos PUBLIC ${BOARD} ${KERNEL}/include ${KERNEL}/portable/GCC/ARM_CM4F)

# --- FreeRTOS-Plus-TCP, with the MPS2 boards' Ethernet driver -------------------
set(MPS2_ETH ${TCP}/portable/NetworkInterface/MPS2_AN385)
file(GLOB TCP_SOURCES ${TCP}/*.c)
add_library(freertos_tcp STATIC ${TCP_SOURCES}
    ${TCP}/portable/BufferManagement/BufferAllocation_2.c
    ${MPS2_ETH}/NetworkInterface.c ${MPS2_ETH}/ether_lan9118/smsc9220_eth_drv.c)
target_include_directories(freertos_tcp SYSTEM PUBLIC ${TCP}/include ${TCP}/portable/Compiler/GCC)
target_include_directories(freertos_tcp PRIVATE ${MPS2_ETH}/ether_lan9118)
target_link_libraries(freertos_tcp PUBLIC freertos)

# --- The board ------------------------------------------------------------------
add_library(board STATIC ${BOARD}/board.c ${BOARD}/startup.c)
target_include_directories(board PUBLIC ${BOARD})
target_compile_options(board PRIVATE -Wall -Wextra -Werror)

# TEST ONLY: the store's flash, a host file through semihosting.
add_library(flash_file STATIC ${BOARD}/flash_file.c)
target_include_directories(flash_file PUBLIC ${BOARD} ${ROOT}/pal/include)
target_link_libraries(flash_file PUBLIC board littlefs)
target_compile_options(flash_file PRIVATE ${IOTC_WARNINGS})

add_library(board_net STATIC ${BOARD}/board_net.c)
target_link_libraries(board_net PUBLIC board freertos_tcp)
target_compile_options(board_net PRIVATE -Wall -Wextra -Werror)

# --- The FreeRTOS PAL (pal/freertos) ---------------------------------------------
set(PAL ${ROOT}/pal/freertos)

# The provisioning areas QEMU loads (area.h).
add_library(area STATIC ${PAL}/area.c)
target_include_directories(area PUBLIC ${PAL})
target_compile_options(area PRIVATE ${IOTC_WARNINGS})
add_library(iotc_pal_freertos STATIC ${PAL}/iotc_pal_freertos.c ${PAL}/resolver.c)
target_include_directories(iotc_pal_freertos PUBLIC ${PAL})
target_link_libraries(iotc_pal_freertos PUBLIC freertos_tcp iotc_json iotc_log_compact iotc_store_lfs)
target_compile_options(iotc_pal_freertos PRIVATE ${IOTC_WARNINGS})

# What Mbed TLS asks of the platform: for a firmware with TLS.
add_library(iotc_pal_freertos_mbedtls STATIC ${PAL}/mbedtls_hooks.c)
target_link_libraries(iotc_pal_freertos_mbedtls PUBLIC iotc_pal_freertos tfpsacrypto)
target_link_libraries(tfpsacrypto PUBLIC iotc_pal_freertos_mbedtls)   # its entropy and clock, after it
target_compile_options(iotc_pal_freertos_mbedtls PRIVATE ${IOTC_WARNINGS})

# The PKCS#11 software token on PSA (pal/freertos/token), for a board
# without a secure element.
find_package(PkgConfig REQUIRED)
pkg_check_modules(P11KIT REQUIRED p11-kit-1)
add_library(iotc_token STATIC ${PAL}/token/token.c ${PAL}/token/function_list.c)
target_include_directories(iotc_token PUBLIC ${PAL}/token)
target_include_directories(iotc_token SYSTEM PUBLIC ${P11KIT_INCLUDE_DIRS})
target_link_libraries(iotc_token PUBLIC area tfpsacrypto)
target_compile_options(iotc_token PRIVATE ${IOTC_WARNINGS})

# TEST ONLY: entropy from the test's seed (SEC-2).
add_library(test_entropy STATIC ${PAL}/test_entropy.c)
target_link_libraries(test_entropy PUBLIC iotc_pal_freertos)
target_compile_options(test_entropy PRIVATE ${IOTC_WARNINGS})

# Unity, on UART0.
add_library(unity_fw STATIC ${ROOT}/third_party/unity/src/unity.c)
target_include_directories(unity_fw PUBLIC ${ROOT}/third_party/unity/src)
target_compile_definitions(unity_fw PUBLIC UNITY_OUTPUT_CHAR=unity_putc
    "UNITY_OUTPUT_CHAR_HEADER_DECLARATION=unity_putc(int)" UNITY_SUPPORT_64)

function(iotc_firmware name)
    add_executable(${name}.axf ${ARGN})
    target_compile_options(${name}.axf PRIVATE ${IOTC_WARNINGS})
    target_link_libraries(${name}.axf PRIVATE -Wl,--whole-archive board -Wl,--no-whole-archive freertos)
    target_link_options(${name}.axf PRIVATE -T${BOARD}/mps2-an386.ld -nostartfiles --specs=nano.specs
        --specs=nosys.specs -Wl,--gc-sections -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${name}.map)
endfunction()

# MQTT-11's event layout on the devices' ABI, checked by compiling it
# (tests/abi/event_layout.h); nothing of it is linked.
add_library(event_layout OBJECT ${ROOT}/tests/abi/event_layout.c)
target_link_libraries(event_layout PRIVATE iotc)
target_compile_options(event_layout PRIVATE ${IOTC_WARNINGS})

iotc_firmware(boot boot.c)
target_link_libraries(boot.axf PRIVATE iotc_log_compact)

iotc_firmware(test_pal test_pal.c)
target_link_libraries(test_pal.axf PRIVATE iotc_pal_freertos test_entropy board_net area unity_fw)

iotc_firmware(iotc_ref ${ROOT}/app/freertos/iotc_ref_fw.c)
target_link_libraries(iotc_ref.axf PRIVATE iotc_recon iotc_reg iotc iotc_pal_freertos iotc_pal_freertos_mbedtls iotc_token
    test_entropy board_net area flash_file iotc_ref_commands)
if(IOTC_FW_MEASURE)
    target_compile_definitions(iotc_ref.axf PRIVATE IOTC_REF_MEASURE)
endif()
