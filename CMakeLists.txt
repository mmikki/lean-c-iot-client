# lean-c-iot-client: a small MQTT client in C for IoT devices.
# Build and test through scripts/check.sh, or in the container:
#   scripts/podman.sh cmake --preset gcc
#   scripts/podman.sh cmake --build --preset gcc
#   scripts/podman.sh ctest --preset gcc
cmake_minimum_required(VERSION 3.20)
project(lean_c_iot_client VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(IOTC_BUILD_TESTS "Build the unit tests (TEST-1)" ON)

# CODE-1: no warnings, with GCC and Clang. Applied to our code only, never
# to third_party/.
set(IOTC_WARNINGS -Wall -Wextra -Werror -Wpedantic -Wshadow -Wstrict-prototypes
    -Wmissing-prototypes -Wcast-qual -Wwrite-strings -Wundef)

set(THIRD ${CMAKE_CURRENT_SOURCE_DIR}/third_party)

# The core. Built up step by step (docs/api-design.md, section 10).
add_library(iotc_core STATIC src/core/status.c)
target_include_directories(iotc_core
    PUBLIC include pal/include
    PRIVATE src/core)
target_compile_options(iotc_core PRIVATE ${IOTC_WARNINGS})

if(IOTC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests/unit)
endif()
