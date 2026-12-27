# The client's code size on a Cortex-M4 at -Os (MEM-2), built as a device
# builds it: the root project without the unit tests, with Mbed TLS's trim
# configuration and a device's changes to it (config/tls13, or config/tls12
# for MEM-2's configuration). The PAL is stubbed (size_main.c), so only the
# client, coreMQTT and Mbed TLS are measured; each is its
# own library, so the linker map tells what each costs (mapsize.py). Run
# scripts/size.sh.
cmake_minimum_required(VERSION 3.20)
project(iotc_size C)

set(IOTC_SIZE_CONFIG "tls12" CACHE STRING "config/<name>: tls12 or tls13")
option(IOTC_SIZE_REG "With the registration module and the simple model (REG-1), on their own line" OFF)
option(IOTC_SIZE_RECON "With the registration module and the reconciled model (REG-1, RCN-1), on their own line" OFF)
option(IOTC_SIZE_HEALTH "With the health report (HLT-1), on its own line" OFF)
option(IOTC_SIZE_MODEM "And its part about the modem (HLT-6), with IOTC_SIZE_HEALTH" OFF)
set(IOTC_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(IOTC_TLS_CONFIG_DIR ${CMAKE_CURRENT_SOURCE_DIR}/config/${IOTC_SIZE_CONFIG})
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. iotc)

add_executable(iotc-size.elf size_main.c)
target_include_directories(iotc-size.elf PRIVATE ${P11KIT_INCLUDE_DIRS})
target_link_libraries(iotc-size.elf PRIVATE iotc iotc_log_compact)
if(IOTC_SIZE_REG)
    target_sources(iotc-size.elf PRIVATE size_reg.c)
    target_compile_definitions(iotc-size.elf PRIVATE IOTC_SIZE_REG)
    target_link_libraries(iotc-size.elf PRIVATE iotc_cfg_simple)
elseif(IOTC_SIZE_RECON)
    target_sources(iotc-size.elf PRIVATE size_recon.c)
    target_compile_definitions(iotc-size.elf PRIVATE IOTC_SIZE_REG)
    target_link_libraries(iotc-size.elf PRIVATE iotc_recon)
endif()
if(IOTC_SIZE_HEALTH)
    target_sources(iotc-size.elf PRIVATE size_health.c)
    target_compile_definitions(iotc-size.elf PRIVATE IOTC_SIZE_HEALTH)
    target_link_libraries(iotc-size.elf PRIVATE iotc_health)
    if(IOTC_SIZE_MODEM)
        target_compile_definitions(iotc-size.elf PRIVATE IOTC_SIZE_MODEM)
    endif()
endif()
target_link_options(iotc-size.elf PRIVATE --specs=nano.specs --specs=nosys.specs
    -Wl,--gc-sections -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/iotc-size.map)
