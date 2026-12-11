# PoC-3, question 3: the forwarder's local leg on libmosquitto, in the
# client's loop. Builds the client as a product links it (no unit tests,
# the default Mbed TLS configuration) and the prototype on top.
#
#   cmake -S poc/forwarding/leg -B build/fwd-proto -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel
#   cmake --build build/fwd-proto
cmake_minimum_required(VERSION 3.20)
project(fwd_proto LANGUAGES C)

set(IOTC_BUILD_TESTS OFF CACHE BOOL "" FORCE)
# The client's QoS 1 slots at least the forwarder's window (FWD-35): with
# the default 4, iotc_publish() refuses past 4 messages in flight.
set(FWD_WINDOW 16 CACHE STRING "The forwarder's window and the client's QoS 1 slots")
add_compile_definitions(IOTC_QOS1_SLOTS=${FWD_WINDOW})
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../.. iotc)

find_package(PkgConfig REQUIRED)
pkg_check_modules(MOSQUITTO REQUIRED IMPORTED_TARGET libmosquitto)

add_executable(fwd-proto fwd_proto.c)
target_include_directories(fwd-proto PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../../pal/linux)
target_link_libraries(fwd-proto PRIVATE iotc iotc_pal_linux PkgConfig::MOSQUITTO)
target_compile_options(fwd-proto PRIVATE -Wall -Wextra -Werror)
