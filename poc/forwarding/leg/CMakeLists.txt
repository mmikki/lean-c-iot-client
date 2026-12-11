# PoC-3, question 3: the forwarder's local leg in the client's loop, on
# libmosquitto (fwd-proto, option B) and on our own client over coreMQTT's
# codec (fwd-core, option C). Builds the client as a product links it (no
# unit tests, the default Mbed TLS configuration) and the prototypes on top.
#
#   cmake -S poc/forwarding/leg -B build/fwd-proto -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel
#   cmake --build build/fwd-proto && build/fwd-proto/test-local-leg
#
# The fuzz target, alone (clang, libFuzzer):
#
#   CC=clang cmake -S poc/forwarding/leg -B build/fwd-fuzz -G Ninja -DLL_FUZZ=ON
#   cmake --build build/fwd-fuzz && build/fwd-fuzz/fuzz-local-leg -max_total_time=60
cmake_minimum_required(VERSION 3.20)
project(fwd_proto LANGUAGES C)

set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../..)
file(GLOB COREMQTT_SOURCES ${ROOT}/third_party/coremqtt/source/core_mqtt*.c)
set(COREMQTT_INCLUDES ${ROOT}/third_party/coremqtt/source/include
    ${ROOT}/third_party/coremqtt/source/interface ${ROOT}/src/coremqtt)

option(LL_FUZZ "Only the libFuzzer target for local_leg.c (clang)" OFF)
if(LL_FUZZ)
    set(FUZZ_FLAGS -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -g -O1)
    add_executable(fuzz-local-leg fuzz_local_leg.c local_leg.c ${COREMQTT_SOURCES})
    target_include_directories(fuzz-local-leg PRIVATE ${COREMQTT_INCLUDES})
    target_compile_options(fuzz-local-leg PRIVATE ${FUZZ_FLAGS})
    target_link_options(fuzz-local-leg PRIVATE ${FUZZ_FLAGS})
    return()
endif()

set(IOTC_BUILD_TESTS OFF CACHE BOOL "" FORCE)
# The client's QoS 1 slots at least the forwarder's window (FWD-35): with
# the default 4, iotc_publish() refuses past 4 messages in flight.
set(FWD_WINDOW 16 CACHE STRING "The forwarder's window and the client's QoS 1 slots")
add_compile_definitions(IOTC_QOS1_SLOTS=${FWD_WINDOW})
add_subdirectory(${ROOT} iotc)

find_package(PkgConfig REQUIRED)
pkg_check_modules(MOSQUITTO REQUIRED IMPORTED_TARGET libmosquitto)

add_executable(fwd-proto fwd_proto.c)
target_include_directories(fwd-proto PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../../pal/linux)
target_link_libraries(fwd-proto PRIVATE iotc iotc_pal_linux PkgConfig::MOSQUITTO)
target_compile_options(fwd-proto PRIVATE -Wall -Wextra -Werror)

# Option C: the local leg (no I/O), its unit tests, and the forwarder.
add_library(local_leg STATIC local_leg.c)
target_link_libraries(local_leg PUBLIC coremqtt)
target_compile_options(local_leg PRIVATE -Wall -Wextra -Werror)

add_library(ll_unity STATIC ${ROOT}/third_party/unity/src/unity.c)
target_include_directories(ll_unity PUBLIC ${ROOT}/third_party/unity/src)
add_executable(test-local-leg test_local_leg.c)
target_link_libraries(test-local-leg PRIVATE local_leg ll_unity)
target_compile_options(test-local-leg PRIVATE -Wall -Wextra -Werror)

add_executable(fwd-core fwd_core.c)
target_include_directories(fwd-core PRIVATE ${ROOT}/pal/linux)
target_link_libraries(fwd-core PRIVATE iotc iotc_pal_linux local_leg)
target_compile_options(fwd-core PRIVATE -Wall -Wextra -Werror)
