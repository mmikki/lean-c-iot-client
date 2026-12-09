# The firmware for QEMU's mps2-an386 (api-design.md, section 17): the
# client built as a device builds it, the root project without its unit
# tests, with FreeRTOS. Build with scripts/firmware.sh, which runs
#
#   cmake -S firmware -B build/fw -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
#       -DCMAKE_TOOLCHAIN_FILE=boards/mps2-an386/arm-none-eabi.cmake
#
# Targets:
#   boot.axf   FreeRTOS starts, the log contract's first record, exit 0 (7a)
cmake_minimum_required(VERSION 3.20)
project(iotc_firmware C)

set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(BOARD ${ROOT}/boards/mps2-an386)
set(KERNEL ${ROOT}/third_party/freertos-kernel)
if(NOT EXISTS ${KERNEL}/tasks.c)
    message(FATAL_ERROR "FreeRTOS is missing: run scripts/fetch.sh")
endif()

# The client, as a device builds it.
set(IOTC_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(IOTC_TLS_CONFIG_DIR ${CMAKE_CURRENT_SOURCE_DIR}/config)
add_subdirectory(${ROOT} iotc)

# --- FreeRTOS -------------------------------------------------------------------
add_library(freertos STATIC
    ${KERNEL}/tasks.c ${KERNEL}/list.c ${KERNEL}/queue.c ${KERNEL}/timers.c ${KERNEL}/event_groups.c
    ${KERNEL}/portable/GCC/ARM_CM4F/port.c ${KERNEL}/portable/MemMang/heap_4.c)
target_include_directories(freertos PUBLIC ${BOARD} ${KERNEL}/include ${KERNEL}/portable/GCC/ARM_CM4F)

# --- The board ------------------------------------------------------------------
add_library(board STATIC ${BOARD}/board.c ${BOARD}/startup.c)
target_include_directories(board PUBLIC ${BOARD})
target_compile_options(board PRIVATE -Wall -Wextra -Werror)

function(iotc_firmware name)
    add_executable(${name}.axf ${ARGN})
    target_compile_options(${name}.axf PRIVATE ${IOTC_WARNINGS})
    target_link_libraries(${name}.axf PRIVATE -Wl,--whole-archive board -Wl,--no-whole-archive freertos)
    target_link_options(${name}.axf PRIVATE -T${BOARD}/mps2-an386.ld -nostartfiles --specs=nano.specs
        --specs=nosys.specs -Wl,--gc-sections -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${name}.map)
endfunction()

iotc_firmware(boot boot.c)
target_link_libraries(boot.axf PRIVATE iotc_log_compact)
