# PoC-1, part 3: the client as FreeRTOS firmware for QEMU's mps2-an385.
# With Mbed TLS 4 the token is the PSA stub (src/psa_token.c); with Mbed TLS
# 3.6 it is corePKCS11. Build with scripts/build-freertos.sh:
#
#   cmake -S freertos -B build/fw-4 -G Ninja -DPOC_MBEDTLS=4 \
#       -DCMAKE_TOOLCHAIN_FILE=freertos/arm-none-eabi.cmake
cmake_minimum_required(VERSION 3.20)
project(poc_pkcs11_signing_fw C)

set(CMAKE_C_STANDARD 99)
set(POC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(THIRD ${POC_DIR}/third_party)
set(KERNEL ${THIRD}/freertos-kernel)
set(TCP ${THIRD}/freertos-plus-tcp/source)
set(POC_MBEDTLS "4" CACHE STRING "Mbed TLS version: 4, 4.1 (LTS) or 3.6")
set(MBEDTLS_DIR ${THIRD}/mbedtls-${POC_MBEDTLS})
# 4 and 4.1 share one configuration. POC_MBEDTLS_CONFIG picks another
# directory of the same files, such as mbedtls-4-trim (the spike's, MEM-1).
set(POC_MBEDTLS_CONFIG "" CACHE PATH "Mbed TLS 4 configuration directory; empty: mbedtls-4")
if(POC_MBEDTLS MATCHES "^4")
    set(POC_MBEDTLS_MAJOR 4)
    set(MBEDTLS_CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/mbedtls-4)
    if(POC_MBEDTLS_CONFIG)
        set(MBEDTLS_CONFIG ${POC_MBEDTLS_CONFIG})
    endif()
else()
    set(POC_MBEDTLS_MAJOR 3)
    set(MBEDTLS_CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/mbedtls-3.6)
endif()
set(COREPKCS11 ${THIRD}/corepkcs11/source)

# Visible to everything, Mbed TLS included: its dispatch layer includes
# iotc_p11_driver.h, and threading_alt.h includes FreeRTOS.h.
add_compile_definitions(IOTC_P11_DRIVER_ENABLED)
include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${MBEDTLS_CONFIG}
    ${CMAKE_CURRENT_SOURCE_DIR}/board/CMSIS
    ${POC_DIR}/driver
    ${KERNEL}/include
    ${KERNEL}/portable/GCC/ARM_CM3)

# --- Mbed TLS -------------------------------------------------------------
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
set(MBEDTLS_USER_CONFIG_FILE ${MBEDTLS_CONFIG}/mbedtls-user.h CACHE FILEPATH "" FORCE)
if(POC_MBEDTLS_MAJOR EQUAL 4)
    set(TF_PSA_CRYPTO_USER_CONFIG_FILE ${MBEDTLS_CONFIG}/tf-psa-crypto-user.h
        CACHE FILEPATH "" FORCE)
    set(CRYPTO_TARGET tfpsacrypto)
else()
    set(CRYPTO_TARGET mbedcrypto)
endif()
add_subdirectory(${MBEDTLS_DIR} mbedtls EXCLUDE_FROM_ALL)

# --- FreeRTOS and FreeRTOS-Plus-TCP --------------------------------------
add_library(freertos STATIC
    ${KERNEL}/tasks.c ${KERNEL}/list.c ${KERNEL}/queue.c
    ${KERNEL}/event_groups.c ${KERNEL}/timers.c
    ${KERNEL}/portable/GCC/ARM_CM3/port.c
    ${KERNEL}/portable/MemMang/heap_3.c)
target_compile_definitions(freertos PUBLIC HEAP3)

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

# --- The token -------------------------------------------------------------
if(POC_MBEDTLS_MAJOR EQUAL 4)
    # The stub token, as on Linux (poc-client-reentrant), without files.
    add_library(token STATIC ${POC_DIR}/src/psa_token.c)
    target_include_directories(token PRIVATE ${POC_DIR}/src ${POC_DIR}/driver)
    target_include_directories(token SYSTEM PRIVATE /usr/include/p11-kit-1)
    target_compile_definitions(token PRIVATE PSA_TOKEN_NO_FILES)
    target_compile_options(token PRIVATE -Wall -Wextra -Werror)
    set(TOKEN_FUNCTION_LIST psa_token_GetFunctionList)
else()
    # corePKCS11 with a read-only RAM store (corepkcs11/).
    add_library(token STATIC
        ${COREPKCS11}/portable/mbedtls/core_pkcs11_mbedtls.c
        ${COREPKCS11}/core_pki_utils.c
        ${COREPKCS11}/dependency/3rdparty/mbedtls_utils/mbedtls_utils.c
        corepkcs11/core_pkcs11_pal_ram.c)
    target_include_directories(token PRIVATE
        corepkcs11 ${COREPKCS11}/include
        ${COREPKCS11}/dependency/3rdparty/mbedtls_utils
        ${COREPKCS11}/dependency/3rdparty/pkcs11/published/2-40-errata-1)
    set(TOKEN_FUNCTION_LIST C_GetFunctionList)
    target_compile_definitions(token PUBLIC POC_TOKEN_COREPKCS11)
endif()
target_link_libraries(token PUBLIC ${CRYPTO_TARGET} freertos)

# --- The client ---------------------------------------------------------
# The bridge, as on Linux, without dlopen or hazard hooks.
add_library(iotc_p11_fw STATIC ${POC_DIR}/driver/iotc_p11_driver.c ${POC_DIR}/src/p11.c)
target_include_directories(iotc_p11_fw PUBLIC ${POC_DIR}/src ${POC_DIR}/driver)
# Only the PKCS#11 header, which is platform independent.
target_include_directories(iotc_p11_fw SYSTEM PUBLIC /usr/include/p11-kit-1)
target_compile_definitions(iotc_p11_fw PUBLIC P11_NO_DLOPEN
    P11_BUILTIN_TOKEN=${TOKEN_FUNCTION_LIST})
target_link_libraries(iotc_p11_fw PUBLIC token ${CRYPTO_TARGET})
target_compile_options(iotc_p11_fw PRIVATE -Wall -Wextra -Werror)

add_executable(poc-fw.axf
    fw_main.c fw_platform.c ${POC_DIR}/src/client.c
    board/startup.c board/syscalls.c)
target_compile_options(poc-fw.axf PRIVATE -Wall -Wextra)
target_link_libraries(poc-fw.axf PRIVATE
    -Wl,--whole-archive iotc_p11_fw -Wl,--no-whole-archive
    token mbedtls mbedx509 ${CRYPTO_TARGET} freertos_tcp freertos)
target_link_options(poc-fw.axf PRIVATE
    -T${CMAKE_CURRENT_SOURCE_DIR}/board/mps2_m3.ld -nostartfiles --specs=nosys.specs
    -Wl,--gc-sections -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/poc-fw.map)
add_custom_command(TARGET poc-fw.axf POST_BUILD
    COMMAND arm-none-eabi-size $<TARGET_FILE:poc-fw.axf>)
