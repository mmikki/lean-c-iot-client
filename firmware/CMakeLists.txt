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
#   bootloader.axf  MCUboot, which starts one of two signed images (section 40)
#   boot_a.bin, boot_b.bin, iotc_ref_a.bin, iotc_ref_b.bin
#                 the firmware for each of the two places, to be signed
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
# buffers in the PAL (section 24), 38 KiB would have taken the client over
# MEM-1's budget, 48 KiB then (owner, 2026-12-15; api-design.md, 25.11). It
# stayed when the budget became 52 KiB (owner, 2026-12-24; docs/memory.md).
option(IOTC_FW_MEASURE "The reference firmware reports its memory (7e)" OFF)
set(IOTC_FW_TLS_POOL "" CACHE STRING "Mbed TLS's pool in bytes; empty: the firmware's 36 KiB")
if(IOTC_FW_TLS_POOL)
    add_compile_definitions(IOTC_TLS_POOL=${IOTC_FW_TLS_POOL})
elseif(IOTC_TLS_SMALL_RECORDS)
    add_compile_definitions(IOTC_TLS_POOL=24576)   # the receive buffer is 12 KiB smaller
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
target_sources(flash_file PRIVATE ${BOARD}/chip_flash.c)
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
add_library(iotc_pal_freertos STATIC ${PAL}/iotc_pal_freertos.c ${PAL}/resolver.c ${PAL}/segments.c)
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

# --- The boot loader and its images (firmware/bootloader, section 40) ----------------
set(BOOT ${CMAKE_CURRENT_SOURCE_DIR}/bootloader)
set(MCUBOOT ${ROOT}/third_party/mcuboot/boot/bootutil)
set(PSA ${ROOT}/third_party/mbedtls/tf-psa-crypto)
set(PSA_BUILT ${CMAKE_CURRENT_BINARY_DIR}/iotc/mbedtls/tf-psa-crypto)

# The public keys it accepts, PEM, the first the release's and the second a
# spare. None named: this build's own, for development and the tests.
set(IOTC_BOOT_KEYS "" CACHE STRING "The boot loader's public keys, PEM files; empty: made in build/fw/keys")
# The model that an image must be for: a UUID of the product's own.
set(IOTC_BOOT_MODEL "2f0c9a4e-6d1b-4c55-9a37-5e1f0b7c8d21" CACHE STRING "The model's UUID")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(COMMAND ${Python3_EXECUTABLE} ${BOOT}/make_keys.py ${CMAKE_CURRENT_BINARY_DIR}/keys ${IOTC_BOOT_KEYS}
    COMMAND_ERROR_IS_FATAL ANY)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/keys/model ${IOTC_BOOT_MODEL})
string(REPLACE "-" "" MODEL_BYTES ${IOTC_BOOT_MODEL})
string(REGEX REPLACE "(..)" "0x\\1," MODEL_BYTES ${MODEL_BYTES})

# The flash and the model, as MCUboot asks for them. The counter is the boot
# loader's (counter.c); the firmware has what that told it (handover.c).
set(BOOT_PORT ${BOOT}/flash_map.c ${BOOT}/model.c ${BOOT}/handover.c)
set_source_files_properties(${BOOT}/model.c PROPERTIES COMPILE_DEFINITIONS "IOTC_BOOT_MODEL=${MODEL_BYTES}")

# Its own PSA, as small as its work: not the client's.
file(GLOB BOOT_CRYPTO ${PSA}/core/*.c ${PSA}/extras/*.c ${PSA}/platform/*.c ${PSA}/utilities/*.c
    ${PSA}/drivers/builtin/src/*.c ${PSA}/drivers/p256-m/*.c ${PSA}/drivers/p256-m/p256-m/*.c)
list(APPEND BOOT_CRYPTO ${PSA_BUILT}/core/psa_crypto_driver_wrappers_no_static.c)
set_source_files_properties(${PSA_BUILT}/core/psa_crypto_driver_wrappers_no_static.c PROPERTIES GENERATED TRUE)
add_library(boot_crypto STATIC ${BOOT_CRYPTO})
add_dependencies(boot_crypto tfpsacrypto)   # which generates the drivers' dispatch
target_compile_definitions(boot_crypto PUBLIC TF_PSA_CRYPTO_CONFIG_FILE="${BOOT}/crypto_config.h")
target_include_directories(boot_crypto SYSTEM PUBLIC ${PSA}/include ${PSA_BUILT}/include
    ${PSA}/drivers/builtin/include)
target_include_directories(boot_crypto PRIVATE ${PSA_BUILT}/core ${PSA}/core ${PSA}/dispatch ${PSA}/extras
    ${PSA}/platform ${PSA}/utilities ${PSA}/drivers/builtin/src ${PSA}/drivers/everest/include
    ${PSA}/drivers/p256-m)

add_library(boot_mcuboot STATIC ${MCUBOOT}/src/loader.c ${MCUBOOT}/src/bootutil_loader.c
    ${MCUBOOT}/src/bootutil_misc.c ${MCUBOOT}/src/bootutil_area.c ${MCUBOOT}/src/bootutil_public.c
    ${MCUBOOT}/src/bootutil_find_key.c ${MCUBOOT}/src/bootutil_img_hash.c
    ${MCUBOOT}/src/bootutil_img_security_cnt.c ${MCUBOOT}/src/image_ecdsa.c ${MCUBOOT}/src/image_validate.c
    ${MCUBOOT}/src/swap_misc.c ${MCUBOOT}/src/swap_scratch.c ${MCUBOOT}/src/tlv.c ${MCUBOOT}/src/fault_injection_hardening.c
    ${CMAKE_CURRENT_BINARY_DIR}/keys/boot_keys.c)
target_include_directories(boot_mcuboot SYSTEM PUBLIC ${MCUBOOT}/include)
target_include_directories(boot_mcuboot PUBLIC ${BOOT}/include ${BOARD} PRIVATE ${MCUBOOT}/src)
target_compile_definitions(boot_mcuboot PUBLIC IOTC_BOOTLOADER)
target_link_libraries(boot_mcuboot PUBLIC boot_crypto)

add_executable(bootloader.axf ${BOOT}/main.c ${BOOT}/counter.c ${BOOT_PORT})
target_compile_options(bootloader.axf PRIVATE ${IOTC_WARNINGS})
target_link_libraries(bootloader.axf PRIVATE boot_mcuboot boot_crypto area flash_file
    -Wl,--whole-archive board -Wl,--no-whole-archive)
# 48 KB is what the chip has for it, write-protected (chip_flash.h).
target_link_options(bootloader.axf PRIVATE -Wl,--defsym=iotc_flash_origin=0 -Wl,--defsym=iotc_flash_length=0xC000
    -T${BOARD}/mps2-an386.ld -nostartfiles --specs=nano.specs --specs=nosys.specs -Wl,--gc-sections
    -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/bootloader.map)
option(IOTC_BOOT_MEASURE "The boot loader says how much of its heap it used" OFF)
if(IOTC_BOOT_MEASURE)
    target_compile_definitions(boot_crypto PUBLIC IOTC_BOOT_MEASURE)
endif()

# What a firmware knows of its own image.
add_library(running STATIC ${BOOT}/running.c)
target_include_directories(running PUBLIC ${BOOT} PRIVATE ${BOARD} ${ROOT}/pal/include)
target_include_directories(running SYSTEM PRIVATE ${MCUBOOT}/include)
target_include_directories(running PRIVATE ${BOOT}/include)
target_compile_options(running PRIVATE ${IOTC_WARNINGS})

# A firmware for each place, as plain bytes for imgtool to sign: linked after
# the image's header of 1 KB, which the Cortex-M33's vector table needs for
# its alignment, and leaving the place's last page to MCUboot's trailer.
set(CHIP_HEADER 0x400)
# MCUboot's check, in the firmware, with the client's own PSA: a bad image is
# refused before it costs a restart.
add_library(mcuboot_check STATIC ${MCUBOOT}/src/bootutil_misc.c ${MCUBOOT}/src/bootutil_area.c
    ${MCUBOOT}/src/bootutil_public.c ${MCUBOOT}/src/bootutil_find_key.c ${MCUBOOT}/src/bootutil_img_hash.c
    ${MCUBOOT}/src/image_ecdsa.c ${MCUBOOT}/src/image_validate.c ${MCUBOOT}/src/tlv.c
    ${MCUBOOT}/src/fault_injection_hardening.c ${CMAKE_CURRENT_BINARY_DIR}/keys/boot_keys.c ${BOOT}/counter_told.c
    ${BOOT_PORT})
target_include_directories(mcuboot_check SYSTEM PUBLIC ${MCUBOOT}/include)
target_include_directories(mcuboot_check PUBLIC ${BOOT}/include ${BOOT} ${BOARD} PRIVATE ${MCUBOOT}/src)
target_link_libraries(mcuboot_check PUBLIC tfpsacrypto flash_file)

function(iotc_firmware_images name)
    get_target_property(sources ${name}.axf SOURCES)
    get_target_property(libraries ${name}.axf LINK_LIBRARIES)
    foreach(place a b)
        set(at 0x10000)
        if(place STREQUAL b)
            set(at 0xA0000)
        endif()
        math(EXPR origin "${at} + ${CHIP_HEADER}" OUTPUT_FORMAT HEXADECIMAL)
        math(EXPR length "0x50000 - ${CHIP_HEADER} - 0x2000" OUTPUT_FORMAT HEXADECIMAL)
        set(image ${name}_${place})
        add_executable(${image}.axf ${sources})
        target_compile_options(${image}.axf PRIVATE ${IOTC_WARNINGS})
        target_link_libraries(${image}.axf PRIVATE ${libraries})
        target_link_options(${image}.axf PRIVATE -Wl,--defsym=iotc_flash_origin=${origin}
            -Wl,--defsym=iotc_flash_length=${length} -T${BOARD}/mps2-an386.ld -nostartfiles --specs=nano.specs
            --specs=nosys.specs -Wl,--gc-sections -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${image}.map)
        add_custom_command(TARGET ${image}.axf POST_BUILD
            COMMAND ${CMAKE_OBJCOPY} -O binary ${image}.axf ${image}.bin BYPRODUCTS ${image}.bin)
    endforeach()
endfunction()

# MQTT-11's event layout on the devices' ABI, checked by compiling it
# (tests/abi/event_layout.h); nothing of it is linked.
add_library(event_layout OBJECT ${ROOT}/tests/abi/event_layout.c)
target_link_libraries(event_layout PRIVATE iotc)
target_compile_options(event_layout PRIVATE ${IOTC_WARNINGS})

iotc_firmware(boot boot.c)
target_link_libraries(boot.axf PRIVATE iotc_log_compact running)
iotc_firmware_images(boot)

iotc_firmware(test_pal test_pal.c)
target_link_libraries(test_pal.axf PRIVATE iotc_pal_freertos test_entropy board_net area unity_fw)

# The reference firmware. Its image brings the CAs of the server it trusts, if
# any are named here: certificates, PEM or DER (docs/api-design.md, section 67).
# They are signed with the image, and its settings' CAs then count no more.
set(IOTC_FW_CAS "" CACHE STRING "The CAs the firmware trusts, up to 4, files with absolute paths; empty: those in its settings")
set(MAKE_CAS ${CMAKE_CURRENT_SOURCE_DIR}/make_cas.py)
set(FW_CAS ${CMAKE_CURRENT_BINARY_DIR}/cas)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${MAKE_CAS} ${IOTC_FW_CAS})

add_library(iotc_ref_app OBJECT ${ROOT}/app/freertos/iotc_ref_fw.c ${ROOT}/app/freertos/fw_update.c)
target_compile_options(iotc_ref_app PRIVATE ${IOTC_WARNINGS})
set(REF_LIBRARIES iotc_health_recon iotc_health iotc_recon iotc_reg iotc iotc_pal_freertos
    iotc_pal_freertos_mbedtls iotc_token test_entropy board_net area flash_file iotc_ref_commands mcuboot_check running)
target_link_libraries(iotc_ref_app PRIVATE ${REF_LIBRARIES})
if(IOTC_FW_MEASURE)
    target_compile_definitions(iotc_ref_app PRIVATE IOTC_REF_MEASURE)
endif()

# The reference firmware with these CAs in its image, and for each place.
function(iotc_ref_firmware name)
    execute_process(COMMAND ${Python3_EXECUTABLE} ${MAKE_CAS} ${FW_CAS}/${name}.c ${ARGN} COMMAND_ERROR_IS_FATAL ANY)
    iotc_firmware(${name} $<TARGET_OBJECTS:iotc_ref_app> ${FW_CAS}/${name}.c)
    target_include_directories(${name}.axf PRIVATE ${ROOT}/app/freertos)
    target_link_libraries(${name}.axf PRIVATE ${REF_LIBRARIES})
    iotc_firmware_images(${name})
    foreach(place a b)
        target_include_directories(${name}_${place}.axf PRIVATE ${ROOT}/app/freertos)
    endforeach()
endfunction()
iotc_ref_firmware(iotc_ref ${IOTC_FW_CAS})

# TEST ONLY: with CAs made here, whose keys the tests have
# (tests/firmware/test_image_cas.py).
execute_process(COMMAND ${Python3_EXECUTABLE} ${MAKE_CAS} --test ${FW_CAS} COMMAND_ERROR_IS_FATAL ANY)
iotc_ref_firmware(iotc_ref_two ${FW_CAS}/first.pem ${FW_CAS}/second.pem)
iotc_ref_firmware(iotc_ref_second ${FW_CAS}/second.pem)
iotc_ref_firmware(iotc_ref_other ${FW_CAS}/other.pem)
