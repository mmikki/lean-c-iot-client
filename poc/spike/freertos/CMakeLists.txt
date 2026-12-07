# Spike on FreeRTOS: the spike's client (src/) as firmware for QEMU's
# mps2-an385 (Cortex-M3), with FreeRTOS-Plus-TCP under a POSIX socket layer
# (sockets.c) and PoC-1's stub token (psa_token.c). Build with
# scripts/build-freertos.sh:
#
#   cmake -S freertos -B build/fw-trim -G Ninja -DSPIKE_CONFIG=trim \
#       -DCMAKE_TOOLCHAIN_FILE=freertos/arm-none-eabi.cmake
cmake_minimum_required(VERSION 3.20)
project(spike_fw C)

set(CMAKE_C_STANDARD 99)
set(SPIKE ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(THIRD ${SPIKE}/third_party)
set(KERNEL ${THIRD}/freertos-kernel)
set(TCP ${THIRD}/freertos-plus-tcp/source)
set(SPIKE_CONFIG "trim" CACHE STRING "Mbed TLS configuration: config/<name> here")
# The network stack's configuration (FreeRTOSIPConfig.h, MEM-6): small, or
# demo (PoC-1's, from FreeRTOS's demo).
set(SPIKE_NET "small" CACHE STRING "FreeRTOS-Plus-TCP configuration: small or demo")
if(SPIKE_NET STREQUAL "demo")
    add_compile_definitions(SPIKE_NET_DEMO)
endif()
set(CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/config/${SPIKE_CONFIG})
if(NOT EXISTS ${KERNEL} OR NOT EXISTS ${TCP})
    message(FATAL_ERROR "FreeRTOS is missing: run scripts/fetch.sh")
endif()

# Visible to everything, Mbed TLS included: its dispatch layer includes
# iotc_p11_driver.h.
add_compile_definitions(IOTC_P11_DRIVER_ENABLED)
include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/board/CMSIS
    ${SPIKE}/driver
    ${KERNEL}/include
    ${KERNEL}/portable/GCC/ARM_CM3)

# --- Mbed TLS -------------------------------------------------------------
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
set(MBEDTLS_USER_CONFIG_FILE ${CONFIG}/mbedtls-user.h CACHE FILEPATH "" FORCE)
set(TF_PSA_CRYPTO_USER_CONFIG_FILE ${CONFIG}/tf-psa-crypto-user.h CACHE FILEPATH "" FORCE)
add_subdirectory(${THIRD}/mbedtls mbedtls EXCLUDE_FROM_ALL)

# --- FreeRTOS and FreeRTOS-Plus-TCP --------------------------------------
add_library(freertos STATIC
    ${KERNEL}/tasks.c ${KERNEL}/list.c ${KERNEL}/queue.c
    ${KERNEL}/event_groups.c ${KERNEL}/timers.c
    ${KERNEL}/portable/GCC/ARM_CM3/port.c
    rtos_heap.c)   # heap_3, counted (MEM-6)

file(GLOB TCP_SOURCES ${TCP}/*.c)
add_library(freertos_tcp STATIC ${TCP_SOURCES}
    ${TCP}/portable/BufferManagement/BufferAllocation_2.c
    ${TCP}/portable/NetworkInterface/MPS2_AN385/NetworkInterface.c
    ${TCP}/portable/NetworkInterface/MPS2_AN385/ether_lan9118/smsc9220_eth_drv.c)
target_include_directories(freertos_tcp PUBLIC
    ${TCP}/include
    ${TCP}/portable/Compiler/GCC
    ${TCP}/portable/NetworkInterface/MPS2_AN385/ether_lan9118)
target_link_libraries(freertos_tcp PUBLIC freertos)

# --- coreMQTT and backoffAlgorithm, as on Linux -----------------------------
file(GLOB COREMQTT_SOURCES ${THIRD}/coremqtt/source/core_mqtt*.c)
add_library(coremqtt STATIC ${COREMQTT_SOURCES})
target_include_directories(coremqtt PUBLIC
    ${THIRD}/coremqtt/source/include ${THIRD}/coremqtt/source/interface ${SPIKE}/src)
target_compile_definitions(coremqtt PUBLIC POC_MQTT5=1)

add_library(backoff STATIC ${THIRD}/backoff/source/backoff_algorithm.c)
target_include_directories(backoff PUBLIC ${THIRD}/backoff/source/include)

# --- The client -------------------------------------------------------------
# The POSIX declarations (size/include) come before newlib's. The token is
# linked in (P11_BUILTIN_TOKEN), with no dlopen().
set(OUR_INCLUDES ${SPIKE}/size/include ${SPIKE}/src ${SPIKE}/driver /usr/include/p11-kit-1)

add_library(token STATIC psa_token.c)
target_include_directories(token BEFORE PRIVATE ${OUR_INCLUDES})
target_compile_definitions(token PRIVATE PSA_TOKEN_NO_FILES)
target_link_libraries(token PUBLIC tfpsacrypto)

add_library(iotc_p11_fw STATIC ${SPIKE}/driver/iotc_p11_driver.c ${SPIKE}/src/p11.c)
target_include_directories(iotc_p11_fw BEFORE PRIVATE ${OUR_INCLUDES})
target_compile_definitions(iotc_p11_fw PRIVATE P11_NO_DLOPEN P11_BUILTIN_TOKEN=psa_token_GetFunctionList)
target_link_libraries(iotc_p11_fw PUBLIC token tfpsacrypto)

# coreMQTT's buffer (src/client.h): the application's largest incoming
# packet decides it.
set(SPIKE_MQTT_BUFFER "1024" CACHE STRING "coreMQTT's buffer in client_t, bytes")
add_compile_definitions(CLIENT_BUFFER_MAX=${SPIKE_MQTT_BUFFER})

add_executable(spike-fw.axf
    fw_main.c fw_platform.c sockets.c resolver.c
    ${SPIKE}/src/client.c ${SPIKE}/src/mqtt_conn.c ${SPIKE}/src/transport.c
    ${SPIKE}/src/identity.c ${SPIKE}/src/heap.c ${SPIKE}/src/log.c
    board/startup.c board/syscalls.c)
target_include_directories(spike-fw.axf BEFORE PRIVATE ${OUR_INCLUDES})
set_source_files_properties(fw_main.c fw_platform.c sockets.c resolver.c
    ${SPIKE}/src/client.c ${SPIKE}/src/mqtt_conn.c ${SPIKE}/src/transport.c
    ${SPIKE}/src/identity.c ${SPIKE}/src/heap.c
    PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")
target_link_libraries(spike-fw.axf PRIVATE coremqtt backoff
    -Wl,--whole-archive iotc_p11_fw -Wl,--no-whole-archive
    token mbedtls mbedx509 tfpsacrypto freertos_tcp freertos)
target_link_options(spike-fw.axf PRIVATE
    -T${CMAKE_CURRENT_SOURCE_DIR}/board/mps2_m3.ld -nostartfiles --specs=nosys.specs
    -Wl,--gc-sections -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/spike-fw.map)
add_custom_command(TARGET spike-fw.axf POST_BUILD
    COMMAND arm-none-eabi-size $<TARGET_FILE:spike-fw.axf>)
