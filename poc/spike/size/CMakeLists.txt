# The spike's code size on a Cortex-M4 at -Os (MEM-2), for each Mbed TLS
# configuration. The client as src/main.c uses it, without logging, with
# the platform stubbed out (stubs.c). Each part is its own library, so the
# linker map tells what each costs (mapsize.py). Run scripts/size.sh.
cmake_minimum_required(VERSION 3.20)
project(spike_size C)

set(CMAKE_C_STANDARD 99)
set(SPIKE ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(THIRD ${SPIKE}/third_party)
set(SPIKE_CONFIG "trim" CACHE STRING "Mbed TLS configuration: default or trim")

add_compile_definitions(IOTC_P11_DRIVER_ENABLED)
# coreMQTT's buffer in client_t, as the firmware's (freertos/CMakeLists.txt).
add_compile_definitions(CLIENT_BUFFER_MAX=1024)
include_directories(${SPIKE}/driver)

set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
set(MBEDTLS_USER_CONFIG_FILE ${CMAKE_CURRENT_SOURCE_DIR}/config/${SPIKE_CONFIG}/mbedtls-user.h
    CACHE FILEPATH "" FORCE)
set(TF_PSA_CRYPTO_USER_CONFIG_FILE ${CMAKE_CURRENT_SOURCE_DIR}/config/${SPIKE_CONFIG}/tf-psa-crypto-user.h
    CACHE FILEPATH "" FORCE)
add_subdirectory(${THIRD}/mbedtls mbedtls EXCLUDE_FROM_ALL)

file(GLOB COREMQTT_SOURCES ${THIRD}/coremqtt/source/core_mqtt*.c)
add_library(coremqtt STATIC ${COREMQTT_SOURCES})
target_include_directories(coremqtt PUBLIC
    ${THIRD}/coremqtt/source/include ${THIRD}/coremqtt/source/interface ${SPIKE}/src)
target_compile_definitions(coremqtt PUBLIC POC_MQTT5=1 POC_SIZE_ONLY)

add_library(backoff STATIC ${THIRD}/backoff/source/backoff_algorithm.c)
target_include_directories(backoff PUBLIC ${THIRD}/backoff/source/include)

# Our code, in three parts: the state machine, the TLS transport and
# identity, and the bridge to the token. The stub POSIX headers come first.
set(OUR_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/include ${SPIKE}/src ${SPIKE}/driver /usr/include/p11-kit-1)
add_library(spike_core STATIC ${SPIKE}/src/client.c ${SPIKE}/src/mqtt_conn.c)
add_library(spike_tls STATIC ${SPIKE}/src/transport.c ${SPIKE}/src/identity.c)
add_library(spike_token STATIC ${SPIKE}/src/p11.c ${SPIKE}/driver/iotc_p11_driver.c)
foreach(lib spike_core spike_tls spike_token)
    target_include_directories(${lib} BEFORE PRIVATE ${OUR_INCLUDES})
    target_link_libraries(${lib} PUBLIC coremqtt backoff mbedtls mbedx509 tfpsacrypto)
endforeach()
target_compile_definitions(spike_token PRIVATE P11_NO_DLOPEN P11_BUILTIN_TOKEN=size_token_GetFunctionList)

add_executable(spike-size.elf main.c stubs.c)
target_include_directories(spike-size.elf BEFORE PRIVATE ${OUR_INCLUDES})
target_link_libraries(spike-size.elf PRIVATE spike_core spike_tls
    -Wl,--whole-archive spike_token -Wl,--no-whole-archive
    coremqtt backoff mbedtls mbedx509 tfpsacrypto)
target_link_options(spike-size.elf PRIVATE --specs=nano.specs --specs=nosys.specs
    -Wl,--gc-sections -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/spike-size.map)
