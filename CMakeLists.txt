# lean-c-iot-client: a small MQTT client in C for IoT devices.
# Build and test through scripts/check.sh, or in the container:
#   scripts/podman.sh cmake --preset gcc
#   scripts/podman.sh cmake --build --preset gcc
#   scripts/podman.sh ctest --preset gcc
cmake_minimum_required(VERSION 3.20)
project(lean_c_iot_client VERSION 0.10.0 LANGUAGES C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(IOTC_BUILD_TESTS "Build the unit tests (TEST-1)" ON)
option(IOTC_MEASURE "The reference application reports Mbed TLS's pool peak and its stack (5d)" OFF)
option(IOTC_MQTT_V311 "MQTT 3.1.1 on coreMQTT 2.3.1, not MQTT 5 on 5.0.2 (MQTT-2)" OFF)
option(IOTC_TLS_SMALL_RECORDS "TLS 1.2 with records of at most 2 KiB, for a server known to honour max_fragment_length (TLS-9)" OFF)
option(IOTC_LTO "Link-time optimisation of the client and coreMQTT, not of Mbed TLS: less flash, with GCC" OFF)
option(IOTC_FWD "The forwarding module, Linux and MQTT 5 only (FWD-1; api-design.md, section 18)" OFF)
if(IOTC_FWD AND (IOTC_MQTT_V311 OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    message(FATAL_ERROR "IOTC_FWD needs Linux and the MQTT 5 build (api-design.md, section 18.5)")
endif()
option(IOTC_FUZZ "Build the fuzz targets for libFuzzer, with Clang (SEC-1; the fuzz preset)" OFF)
# A product's build-time settings, which iotc_config.h includes (MEM-3):
# for every target, as iotc_t's size depends on them. The fwd preset's
# is config/iotc_fwd_config.h.
set(IOTC_CONFIG_FILE "" CACHE FILEPATH "A header that overrides iotc_config.h's settings")
if(IOTC_CONFIG_FILE)
    add_compile_definitions(IOTC_CONFIG_FILE="${IOTC_CONFIG_FILE}")
endif()

# CODE-1: no warnings, with GCC and Clang. Applied to our code only, never
# to third_party/.
set(IOTC_WARNINGS -Wall -Wextra -Werror -Wpedantic -Wshadow -Wstrict-prototypes
    -Wmissing-prototypes -Wcast-qual -Wwrite-strings -Wundef -Wconversion -Wsign-conversion)

set(THIRD ${CMAKE_CURRENT_SOURCE_DIR}/third_party)

# iotc.h's IOTC_VERSION is project()'s, for the registration (REG-10).
file(STRINGS include/iotc/iotc.h IOTC_VERSION_LINE REGEX "^#define IOTC_VERSION ")
if(NOT IOTC_VERSION_LINE STREQUAL "#define IOTC_VERSION \"${PROJECT_VERSION}\"")
    message(FATAL_ERROR "iotc.h's IOTC_VERSION isn't ${PROJECT_VERSION}: ${IOTC_VERSION_LINE}")
endif()

# coreMQTT, as it is: coreMQTT 5.0.2 for MQTT 5, or
# 2.3.1 for the 3.1.1 build (D-3, MQTT-2). Our core_mqtt_config.h is on
# coreMQTT's public include path, because iotc.h includes core_mqtt.h
# (api-design.md, section 12, decision 1).
if(IOTC_MQTT_V311)
    set(COREMQTT_DIR ${THIRD}/coremqtt3)
else()
    set(COREMQTT_DIR ${THIRD}/coremqtt)
endif()
if(NOT EXISTS ${COREMQTT_DIR}/source/core_mqtt.c)
    message(FATAL_ERROR "coreMQTT is missing: run scripts/fetch.sh")
endif()
# With MQTT 5 the connect step sets coreMQTT's context itself, as this
# version's MQTT_Connect() and MQTT_Disconnect() do (D-14). Before another
# is named here: read what changed in the two, and see that
# test_connack_same and fuzz_connack pass (docs/maintaining.md, section 4).
if(NOT IOTC_MQTT_V311)
    file(STRINGS ${COREMQTT_DIR}/source/include/core_mqtt.h COREMQTT_VERSION_LINE REGEX "^#define MQTT_LIBRARY_VERSION ")
    if(NOT COREMQTT_VERSION_LINE MATCHES "\"v5\\.0\\.2\"")
        message(FATAL_ERROR "src/core/mqtt_conn.c is reviewed for coreMQTT v5.0.2 only (D-14): ${COREMQTT_VERSION_LINE}")
    endif()
endif()
file(GLOB COREMQTT_SOURCES ${COREMQTT_DIR}/source/core_mqtt*.c)
add_library(coremqtt STATIC ${COREMQTT_SOURCES})
target_include_directories(coremqtt PUBLIC
    ${COREMQTT_DIR}/source/include ${COREMQTT_DIR}/source/interface
    ${CMAKE_CURRENT_SOURCE_DIR}/src/coremqtt)
if(IOTC_MQTT_V311)
    # Everything that includes iotc.h must agree: iotc_t differs.
    target_compile_definitions(coremqtt PUBLIC IOTC_MQTT_V311=1)
endif()

# Mbed TLS 4.1.2 with TF-PSA-Crypto (D-4), patched by scripts/fetch.sh
# (UP-5). Its settings are src/tls/config/<name>/: trim, the default (D-15),
# or test, which adds a TLS server for the unit tests (api-design.md,
# section 13, decision 2). A build with the unit tests takes test.
if(NOT EXISTS ${THIRD}/mbedtls/tf-psa-crypto/CMakeLists.txt)
    message(FATAL_ERROR "Mbed TLS is missing: run scripts/fetch.sh")
endif()
# measure records the pool's peak, for the reference application's figures
# (IOTC_MEASURE, api-design.md, section 14, 5d).
if(IOTC_MEASURE)
    if(IOTC_BUILD_TESTS)
        message(FATAL_ERROR "IOTC_MEASURE needs IOTC_BUILD_TESTS=OFF: the unit tests need the test config")
    endif()
    set(IOTC_TLS_CONFIG measure)
elseif(IOTC_BUILD_TESTS)
    set(IOTC_TLS_CONFIG test)
else()
    set(IOTC_TLS_CONFIG trim)
endif()
# TF-PSA-Crypto's generated dispatch calls the identity's PKCS#11 driver,
# whose header it includes (src/identity/iotc_p11_driver.h, D-5).
add_compile_definitions(IOTC_P11_DRIVER_ENABLED)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/src/identity)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
set(TF_PSA_CRYPTO_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
# A build for a device may give a directory of its own, which includes
# trim's files and changes them (tests/size does).
if(NOT DEFINED IOTC_TLS_CONFIG_DIR)
    set(IOTC_TLS_CONFIG_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/tls/config/${IOTC_TLS_CONFIG})
endif()
set(MBEDTLS_USER_CONFIG_FILE ${IOTC_TLS_CONFIG_DIR}/mbedtls-user.h CACHE FILEPATH "" FORCE)
set(TF_PSA_CRYPTO_USER_CONFIG_FILE ${IOTC_TLS_CONFIG_DIR}/tf-psa-crypto-user.h CACHE FILEPATH "" FORCE)
add_subdirectory(${THIRD}/mbedtls ${CMAKE_CURRENT_BINARY_DIR}/mbedtls EXCLUDE_FROM_ALL)
if(IOTC_TLS_SMALL_RECORDS)
    # Everything that includes Mbed TLS's ssl.h must agree: its buffers differ.
    target_compile_definitions(mbedtls PUBLIC IOTC_TLS_SMALL_RECORDS=1)
endif()
# Mbed TLS's pool gives its allocator to src/tls/pool_watch.c, which notices when
# the pool runs out (IOTC_REASON_TLS_MEMORY). A build of Mbed TLS without
# this works too, and reports tls_verify or tls then.
set_property(SOURCE ${THIRD}/mbedtls/tf-psa-crypto/platform/memory_buffer_alloc.c
    TARGET_DIRECTORY platform APPEND PROPERTY COMPILE_DEFINITIONS
    mbedtls_platform_set_calloc_free=iotc_tls_set_calloc_free)

# The core. Built up step by step (docs/api-design.md, sections 10 and 12).
# No transport: the TLS transport comes in step 4, and the plain one is
# linked only into tests (src/core/transport.h).
add_library(iotc_core STATIC
    src/core/status.c
    src/core/client.c
    src/core/conn.c
    src/core/events.c
    src/core/mqtt_conn.c
    src/core/queue.c
    src/core/session.c
    src/core/modules.c
    src/profiles/generic.c
    src/profiles/aws_iot.c)
target_include_directories(iotc_core
    PUBLIC include pal/include
    PRIVATE src/core)
target_link_libraries(iotc_core PUBLIC coremqtt)
target_compile_options(iotc_core PRIVATE ${IOTC_WARNINGS})

# The identity on PKCS#11 (architecture, section 6). The token and the PSA
# driver over it are iotc_p11: TF-PSA-Crypto calls back into the driver, so
# it is linked wherever TF-PSA-Crypto is. PKCS#11's header is
# p11-kit's on Linux. The pool's watch is there for the same reason.
# iotc_identity: the checks at iotc_init(), and Mbed
# TLS's pool (MEM-3).
find_package(PkgConfig REQUIRED)
pkg_check_modules(P11KIT REQUIRED p11-kit-1)
add_library(iotc_p11 STATIC src/identity/p11.c src/identity/iotc_p11_driver.c src/tls/pool_watch.c)
target_include_directories(iotc_p11 PUBLIC include PRIVATE src/identity src/tls)
target_include_directories(iotc_p11 SYSTEM PRIVATE ${P11KIT_INCLUDE_DIRS})
target_link_libraries(iotc_p11 PUBLIC tfpsacrypto PRIVATE iotc_core)   # iotc_core: its headers
target_compile_options(iotc_p11 PRIVATE ${IOTC_WARNINGS})
# TF-PSA-Crypto's dispatch calls the driver: the two libraries need each
# other, and CMake repeats them on the link line for that.
target_link_libraries(tfpsacrypto PUBLIC iotc_p11)
add_library(iotc_crypto INTERFACE)
target_link_libraries(iotc_crypto INTERFACE mbedtls mbedx509 tfpsacrypto)

add_library(iotc_identity STATIC src/identity/identity.c src/tls/pool.c)
target_include_directories(iotc_identity PRIVATE src/core src/identity src/tls)
target_link_libraries(iotc_identity PUBLIC iotc_core iotc_crypto)
target_compile_options(iotc_identity PRIVATE ${IOTC_WARNINGS})
if(IOTC_BUILD_TESTS)
    # The unit tests' TLS server shares the pool (src/tls/config/test).
    target_compile_definitions(iotc_identity PRIVATE IOTC_TLS_POOL=131072)
endif()

# The TLS transport (architecture, section 5): the client's transport in
# every build but the core's unit tests. The build time is the earliest time
# certificates are checked against (TLS-8): SOURCE_DATE_EPOCH, for a
# reproducible build, or the time CMake runs.
if(DEFINED ENV{SOURCE_DATE_EPOCH})
    set(IOTC_BUILD_TIME $ENV{SOURCE_DATE_EPOCH})
else()
    string(TIMESTAMP IOTC_BUILD_TIME "%s" UTC)
endif()
add_library(iotc_tls STATIC src/tls/transport_tls.c)
target_include_directories(iotc_tls PRIVATE src/core src/tls)
target_link_libraries(iotc_tls PUBLIC iotc_identity)
target_compile_definitions(iotc_tls PRIVATE IOTC_BUILD_TIME=${IOTC_BUILD_TIME})
target_compile_options(iotc_tls PRIVATE ${IOTC_WARNINGS})

# The client, as a product links it: one archive of the core, the TLS
# transport and the identity. The core calls the other two
# (src/core/transport.h, src/core/identity.h) and they call it, so as
# separate archives they would need an order no linker line can keep; in
# one, the linker finds them all. The unit tests link the parts, so the
# core's own tests can take the plain transport and a fake identity.
add_library(iotc STATIC $<TARGET_OBJECTS:iotc_core> $<TARGET_OBJECTS:iotc_tls> $<TARGET_OBJECTS:iotc_identity>)
target_include_directories(iotc PUBLIC include pal/include)
target_link_libraries(iotc PUBLIC coremqtt iotc_crypto)

# Link-time optimisation, for a device short of flash (docs/memory.md): of
# the client and coreMQTT only. Mbed TLS is left out, as its code that takes
# the same time whatever the secret is was reviewed and tested as compiled
# file by file. Fat objects, so that any ar and a linker without the
# plugin can still use the libraries.
if(IOTC_LTO)
    if(NOT CMAKE_C_COMPILER_ID STREQUAL "GNU")
        message(FATAL_ERROR "IOTC_LTO needs GCC")
    endif()
    foreach(lib coremqtt iotc_core iotc_p11 iotc_identity iotc_tls)
        target_compile_options(${lib} PRIVATE -flto -ffat-lto-objects)
    endforeach()
endif()

# The log contract's code for PALs (LOG-2, LOG-3): the names, for a PAL that
# prints them, and the compact record, for one that prints numbers.
add_library(iotc_log_names STATIC pal/common/iotc_log_names.c)
target_include_directories(iotc_log_names PUBLIC include pal/include)
target_compile_options(iotc_log_names PRIVATE ${IOTC_WARNINGS})
add_library(iotc_log_json STATIC pal/common/iotc_log_json.c)
target_link_libraries(iotc_log_json PUBLIC iotc_log_names)
target_compile_options(iotc_log_json PRIVATE ${IOTC_WARNINGS})
add_library(iotc_log_compact STATIC pal/common/iotc_log_compact.c)
target_include_directories(iotc_log_compact PUBLIC include pal/include)
target_compile_options(iotc_log_compact PRIVATE ${IOTC_WARNINGS})

# coreJSON, as it is, for reading (REG-12). JSON_MAX_DEPTH matches the
# writer's limit; only objects and arrays are documents.
if(NOT EXISTS ${THIRD}/corejson/source/core_json.c)
    message(FATAL_ERROR "coreJSON is missing: run scripts/fetch.sh")
endif()
add_library(corejson STATIC ${THIRD}/corejson/source/core_json.c)
target_include_directories(corejson PUBLIC ${THIRD}/corejson/source/include)
target_compile_definitions(corejson PRIVATE JSON_MAX_DEPTH=8 JSON_VALIDATE_COLLECTIONS_ONLY)

# JSON: the writer and the reader (api-design.md, section 6).
add_library(iotc_json STATIC src/json/writer.c src/json/reader.c)
target_include_directories(iotc_json PUBLIC include)
target_link_libraries(iotc_json PRIVATE corejson)
target_compile_options(iotc_json PRIVATE ${IOTC_WARNINGS})

# The reference applications' commands (app/ref_commands.h) and their
# sensors, button and LED (app/ref_io.h), and their maintenance
# (app/ref_maint.h), the limits of both (app/ref_limit.h) and system monitor (app/ref_monitor.h), shared by the
# Linux and FreeRTOS ones, and unit-tested on their own.
add_library(iotc_ref_commands STATIC app/ref_commands.c app/ref_io.c app/ref_limit.c app/ref_maint.c
            app/ref_monitor.c app/ref_fetch.c app/update_rules.c)
target_include_directories(iotc_ref_commands PUBLIC app pal/include)
target_link_libraries(iotc_ref_commands PUBLIC iotc_json)
target_compile_options(iotc_ref_commands PRIVATE ${IOTC_WARNINGS})

# The registration module (REG-1): optional, on the public API and the
# module interface only (api-design.md, section 5). A configuration model
# fills its config section; an application links one of the two.
add_library(iotc_reg STATIC src/reg/reg.c src/reg/sections.c)
target_include_directories(iotc_reg PUBLIC include pal/include)
target_link_libraries(iotc_reg PUBLIC iotc_json coremqtt)
target_compile_options(iotc_reg PRIVATE ${IOTC_WARNINGS})

# The simple configuration model, for teaching (CFG-1 to CFG-10;
# api-design.md, section 25): JSON domains sent whole.
add_library(iotc_cfg_simple STATIC src/cfg_simple/cfg_simple.c src/cfg_simple/config.c src/cfg_simple/domains.c
    src/cfg_simple/store.c)
target_include_directories(iotc_cfg_simple PUBLIC include pal/include)
target_link_libraries(iotc_cfg_simple PUBLIC iotc_reg)
target_compile_options(iotc_cfg_simple PRIVATE ${IOTC_WARNINGS})

# Configuration reconciliation (docs/config-reconciliation.md): the
# default configuration model. Its limits are recon_config.h's, the same
# for the application and the module.
add_library(iotc_recon STATIC src/recon/recon.c src/recon/recon_device.c src/recon/recon_cbor.c src/recon/recon_own.c
    src/recon/recon_psa.c)
target_include_directories(iotc_recon PUBLIC include include/iotc/recon pal/include)
target_link_libraries(iotc_recon PUBLIC iotc_reg tfpsacrypto)
target_compile_options(iotc_recon PRIVATE ${IOTC_WARNINGS})

# The health report's module (HLT-2; api-design.md, section 48): optional,
# on the public API and the module interface only. The platform layer of a
# program that links it has pal_health() and pal_segments().
add_library(iotc_health STATIC src/health/health.c src/health/report.c src/health/modem.c)
target_include_directories(iotc_health PUBLIC include pal/include)
target_link_libraries(iotc_health PUBLIC iotc_json coremqtt)
target_compile_options(iotc_health PRIVATE ${IOTC_WARNINGS})
# Its interval as a domain of the reconciled model (iotc_health_recon.h).
add_library(iotc_health_recon STATIC src/health/domain.c)
target_link_libraries(iotc_health_recon PUBLIC iotc_health iotc_recon)
target_compile_options(iotc_health_recon PRIVATE ${IOTC_WARNINGS})

# The reference application's example driver for a modem (app/ref_modem.h;
# api-design.md, section 49.8).
add_library(iotc_ref_modem STATIC app/ref_modem.c)
target_include_directories(iotc_ref_modem PUBLIC app)
target_link_libraries(iotc_ref_modem PUBLIC iotc_health)
target_compile_options(iotc_ref_modem PRIVATE ${IOTC_WARNINGS})

# LittleFS, as it is, for the FreeRTOS PAL's store (CFG-6, RCN-14;
# api-design.md, section 24): no heap, no prints. Its asserts stay on in
# the host's tests.
if(NOT EXISTS ${THIRD}/littlefs/lfs.c)
    message(FATAL_ERROR "LittleFS is missing: run scripts/fetch.sh")
endif()
add_library(littlefs STATIC ${THIRD}/littlefs/lfs.c ${THIRD}/littlefs/lfs_util.c)
target_include_directories(littlefs SYSTEM PUBLIC ${THIRD}/littlefs)
target_compile_definitions(littlefs PUBLIC LFS_NO_MALLOC LFS_NO_DEBUG LFS_NO_WARN LFS_NO_ERROR)
# A Debug build is for the tests, which spend most of their time in it.
target_compile_options(littlefs PRIVATE $<$<CONFIG:Debug>:-O1>)

# The store on LittleFS over a flash (iotc_store_lfs.h): a PAL's, for a
# device without a file system.
add_library(iotc_store_lfs STATIC pal/common/iotc_store_lfs.c)
target_include_directories(iotc_store_lfs PUBLIC include pal/include)
target_link_libraries(iotc_store_lfs PUBLIC littlefs)
target_compile_options(iotc_store_lfs PRIVATE ${IOTC_WARNINGS})

# The forwarding module (api-design.md, section 18): portable, but built
# only for Linux.
if(IOTC_FWD)
    add_library(iotc_fwd STATIC src/fwd/fwd.c src/fwd/local_leg.c src/fwd/rules.c src/fwd/fwd_linux.c)
    target_include_directories(iotc_fwd PRIVATE src/fwd)
    target_link_libraries(iotc_fwd PUBLIC iotc_core iotc_recon iotc_pal_linux)
    target_compile_options(iotc_fwd PRIVATE ${IOTC_WARNINGS})
endif()

# The Linux PAL (architecture, section 7), with c-ares for name resolution
# (D-13): Debian's, as a Linux device's would be.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    pkg_check_modules(CARES REQUIRED IMPORTED_TARGET libcares)
    find_package(Threads REQUIRED)
    add_library(iotc_pal_linux STATIC pal/linux/iotc_pal_linux.c pal/linux/proxy.c pal/linux/resolver.c pal/linux/segments.c
        pal/linux/store.c)
    target_include_directories(iotc_pal_linux PUBLIC pal/linux)
    target_include_directories(iotc_pal_linux SYSTEM PRIVATE ${P11KIT_INCLUDE_DIRS})   # C_GetFunctionList's type
    target_link_libraries(iotc_pal_linux PUBLIC iotc_json iotc_log_json PRIVATE PkgConfig::CARES Threads::Threads
                          ${CMAKE_DL_LIBS})
    # Linux's own interfaces: eventfd, getrandom, SOCK_NONBLOCK; C99 hides them.
    target_compile_definitions(iotc_pal_linux PUBLIC _GNU_SOURCE)
    target_compile_options(iotc_pal_linux PRIVATE ${IOTC_WARNINGS})

    # iotc-update (api-design.md, section 38): the root program that installs
    # what iotc-ref is ordered to. Its decisions, and iotc-ref's side of its
    # socket, are apart, for the unit tests.
    add_library(iotc_update_rules STATIC app/linux/small_file.c app/linux/ref_update.c)
    target_include_directories(iotc_update_rules PUBLIC app/linux)
    target_link_libraries(iotc_update_rules PUBLIC iotc_ref_commands)
    target_compile_definitions(iotc_update_rules PRIVATE _GNU_SOURCE)
    target_compile_options(iotc_update_rules PRIVATE ${IOTC_WARNINGS})
    add_executable(iotc-update app/linux/iotc_update.c)
    target_link_libraries(iotc-update PRIVATE iotc_update_rules)
    target_compile_definitions(iotc-update PRIVATE _GNU_SOURCE)
    target_compile_options(iotc-update PRIVATE ${IOTC_WARNINGS})
    # A site gateway's domains (docs/site-contract.md), checked and left in
    # files: iotc-ref --site-dir, and the unit tests.
    add_library(iotc_ref_site STATIC app/linux/ref_site.c)
    target_link_libraries(iotc_ref_site PUBLIC iotc_update_rules PRIVATE iotc_recon)
    target_compile_options(iotc_ref_site PRIVATE ${IOTC_WARNINGS})
    # iotc-monitor (api-design.md, section 39): restarts a device that the
    # cloud has long been silent to.
    add_executable(iotc-monitor app/linux/iotc_monitor.c)
    target_link_libraries(iotc-monitor PRIVATE iotc_update_rules)
    target_compile_definitions(iotc-monitor PRIVATE _GNU_SOURCE)
    target_compile_options(iotc-monitor PRIVATE ${IOTC_WARNINGS})

    # The reference application (api-design.md, sections 14 and 25), one
    # for each configuration model: iotc-ref, reconciled, the default, and
    # iotc-ref-simple, for teaching. What they share is app/iotc_ref.c.
    set(ref_linux app/linux/ref_notify.c app/linux/ref_heard.c app/linux/ref_tty.c)
    add_executable(iotc-ref app/iotc_ref.c app/ref_recon.c ${ref_linux})
    target_link_libraries(iotc-ref PRIVATE iotc_ref_site iotc_health_recon iotc_recon iotc iotc_pal_linux iotc_ref_commands iotc_update_rules)
    add_executable(iotc-ref-simple app/iotc_ref.c app/ref_simple.c ${ref_linux})
    target_link_libraries(iotc-ref-simple PRIVATE iotc_health iotc_cfg_simple iotc iotc_pal_linux iotc_ref_commands iotc_update_rules)
    # TEST ONLY: the next version, which an update of the emulated Linux device
    # installs (boards/linux-vm).
    add_executable(iotc-ref-next app/iotc_ref.c app/ref_recon.c ${ref_linux})
    target_link_libraries(iotc-ref-next PRIVATE iotc_ref_site iotc_health_recon iotc_recon iotc iotc_pal_linux iotc_ref_commands iotc_update_rules)
    target_compile_definitions(iotc-ref-next PRIVATE APP_VERSION="1.1.0")
    foreach(app iotc-ref iotc-ref-simple iotc-ref-next)
        target_link_libraries(${app} PRIVATE iotc_ref_modem)
        target_compile_options(${app} PRIVATE ${IOTC_WARNINGS})
        if(IOTC_MEASURE)
            target_compile_definitions(${app} PRIVATE IOTC_REF_MEASURE)
        endif()
    endforeach()
    if(IOTC_FWD)
        target_link_libraries(iotc-ref PRIVATE iotc_fwd)   # --forwarder FILE, reconciled only
        target_compile_definitions(iotc-ref PRIVATE IOTC_REF_FWD)
    endif()
endif()

if(IOTC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests/unit)
endif()
if(IOTC_BUILD_TESTS OR IOTC_FUZZ)
    add_subdirectory(tests/fuzz)
endif()
