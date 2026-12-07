# PoC-1: PKCS#11 signing in Mbed TLS. Build with scripts/build.sh, which
# fetches and patches Mbed TLS first.
#
#   cmake -S . -B build/4 -G Ninja -DMBEDTLS_DIR=third_party/mbedtls-4
cmake_minimum_required(VERSION 3.20)
project(poc_pkcs11_signing C)

set(CMAKE_C_STANDARD 99)
set(MBEDTLS_DIR "" CACHE PATH "Patched Mbed TLS source tree (3.6 or 4.x)")
if(NOT MBEDTLS_DIR)
    message(FATAL_ERROR "Set MBEDTLS_DIR")
endif()
get_filename_component(MBEDTLS_DIR "${MBEDTLS_DIR}" ABSOLUTE)

# Mbed TLS's dispatch layer includes iotc_p11_driver.h, so the driver's
# directory and its enable macro must be visible to the library too.
set(DRIVER_DIR ${CMAKE_CURRENT_SOURCE_DIR}/driver)
add_compile_definitions(IOTC_P11_DRIVER_ENABLED)
include_directories(${DRIVER_DIR})

set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)

if(EXISTS ${MBEDTLS_DIR}/tf-psa-crypto)
    set(MBEDTLS_USER_CONFIG_FILE ${CMAKE_CURRENT_SOURCE_DIR}/config/mbedtls-4-user.h
        CACHE FILEPATH "" FORCE)
    set(TF_PSA_CRYPTO_USER_CONFIG_FILE ${CMAKE_CURRENT_SOURCE_DIR}/config/tf-psa-crypto-user.h
        CACHE FILEPATH "" FORCE)
    set(CRYPTO_TARGET tfpsacrypto)
else()
    set(MBEDTLS_USER_CONFIG_FILE ${CMAKE_CURRENT_SOURCE_DIR}/config/mbedtls-3.6-user.h
        CACHE FILEPATH "" FORCE)
    set(CRYPTO_TARGET mbedcrypto)
endif()
add_subdirectory(${MBEDTLS_DIR} mbedtls EXCLUDE_FROM_ALL)

find_package(PkgConfig REQUIRED)
pkg_check_modules(P11KIT REQUIRED p11-kit-1)

# The bridge alone, so its size can be measured (PoC-1, question 4).
add_library(iotc_p11 STATIC driver/iotc_p11_driver.c src/p11.c)
target_include_directories(iotc_p11 PUBLIC src driver ${P11KIT_INCLUDE_DIRS})
target_link_libraries(iotc_p11 PUBLIC ${CRYPTO_TARGET} ${CMAKE_DL_LIBS})
target_compile_options(iotc_p11 PRIVATE -Wall -Wextra -Werror)

add_executable(poc-client src/main.c)
# The library calls back into the driver, so link the driver's objects
# whole rather than relying on the order of static libraries.
target_link_libraries(poc-client PRIVATE
    -Wl,--whole-archive iotc_p11 -Wl,--no-whole-archive
    mbedtls mbedx509 ${CRYPTO_TARGET})
target_compile_options(poc-client PRIVATE -Wall -Wextra -Werror)
