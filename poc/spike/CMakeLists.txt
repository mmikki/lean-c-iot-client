# Spike: the whole path. coreMQTT 5.0.2, backoffAlgorithm 1.4.2 and the
# Mbed TLS 4.1 LTS, with PoC-1's PKCS#11 driver, in PoC-2's event loop.
# Build with scripts/build.sh, which fetches and patches the libraries first.
cmake_minimum_required(VERSION 3.20)
project(spike C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_EXTENSIONS ON)   # POSIX sockets and SOCK_NONBLOCK
set(THIRD ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
if(NOT EXISTS ${THIRD}/coremqtt OR NOT EXISTS ${THIRD}/mbedtls OR NOT EXISTS ${THIRD}/backoff)
    message(FATAL_ERROR "Libraries are missing: run scripts/fetch.sh")
endif()

# Mbed TLS's dispatch layer includes iotc_p11_driver.h, so the driver's
# directory and its enable macro must be visible to the library too.
add_compile_definitions(IOTC_P11_DRIVER_ENABLED)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/driver)

set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
# The Mbed TLS configuration: default (Mbed TLS's, with what the spike needs)
# or trim (MEM-1, MEM-2). config/<name>/ holds its two user files.
set(SPIKE_CONFIG "default" CACHE STRING "Mbed TLS configuration: default or trim")
set(MBEDTLS_USER_CONFIG_FILE ${CMAKE_CURRENT_SOURCE_DIR}/config/${SPIKE_CONFIG}/mbedtls-user.h CACHE FILEPATH "" FORCE)
set(TF_PSA_CRYPTO_USER_CONFIG_FILE ${CMAKE_CURRENT_SOURCE_DIR}/config/${SPIKE_CONFIG}/tf-psa-crypto-user.h
    CACHE FILEPATH "" FORCE)
add_subdirectory(${THIRD}/mbedtls mbedtls EXCLUDE_FROM_ALL)

# coreMQTT and backoffAlgorithm as they are, with our core_mqtt_config.h.
file(GLOB COREMQTT_SOURCES ${THIRD}/coremqtt/source/core_mqtt*.c)
add_library(coremqtt STATIC ${COREMQTT_SOURCES})
target_include_directories(coremqtt PUBLIC
    ${THIRD}/coremqtt/source/include ${THIRD}/coremqtt/source/interface src)
target_compile_definitions(coremqtt PUBLIC POC_MQTT5=1)

add_library(backoff STATIC ${THIRD}/backoff/source/backoff_algorithm.c)
target_include_directories(backoff PUBLIC ${THIRD}/backoff/source/include)

find_package(PkgConfig REQUIRED)
pkg_check_modules(P11KIT REQUIRED p11-kit-1)

# PoC-1's bridge: the driver and the PKCS#11 layer.
add_library(iotc_p11 STATIC driver/iotc_p11_driver.c src/p11.c)
target_include_directories(iotc_p11 PUBLIC src driver ${P11KIT_INCLUDE_DIRS})
target_link_libraries(iotc_p11 PUBLIC tfpsacrypto ${CMAKE_DL_LIBS})
target_compile_options(iotc_p11 PRIVATE -Wall -Wextra -Werror)

# c-ares for name resolution (D-13): Debian's, as a Linux device's would be.
pkg_check_modules(CARES REQUIRED IMPORTED_TARGET libcares)

# Our code: CODE-1's warnings. The driver's objects are linked whole: the
# library calls back into them.
add_executable(spike-client src/main.c src/client.c src/mqtt_conn.c src/transport.c
    src/identity.c src/resolver.c src/heap.c src/log.c)
target_compile_options(spike-client PRIVATE -Wall -Wextra -Werror)
target_link_libraries(spike-client PRIVATE coremqtt backoff
    -Wl,--whole-archive iotc_p11 -Wl,--no-whole-archive
    mbedtls mbedx509 tfpsacrypto PkgConfig::CARES)
