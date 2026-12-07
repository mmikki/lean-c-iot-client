# PoC-2: coreMQTT in a strict event loop. Build with scripts/build.sh, which
# fetches coreMQTT first.
cmake_minimum_required(VERSION 3.20)
project(poc_mqtt_event_loop C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_EXTENSIONS ON)   # POSIX sockets and SOCK_NONBLOCK
set(COREMQTT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/coremqtt)
if(NOT EXISTS ${COREMQTT_DIR}/source/core_mqtt.c)
    message(FATAL_ERROR "coreMQTT is missing: run scripts/fetch.sh")
endif()

# coreMQTT as it is, with our core_mqtt_config.h.
add_library(coremqtt STATIC
    ${COREMQTT_DIR}/source/core_mqtt.c
    ${COREMQTT_DIR}/source/core_mqtt_state.c
    ${COREMQTT_DIR}/source/core_mqtt_serializer.c)
target_include_directories(coremqtt PUBLIC
    ${COREMQTT_DIR}/source/include ${COREMQTT_DIR}/source/interface src)

# Our code: CODE-1's warnings.
add_executable(poc-mqtt src/main.c src/client.c src/mqtt_conn.c src/transport.c src/log.c)
target_compile_options(poc-mqtt PRIVATE -Wall -Wextra -Werror)
target_link_libraries(poc-mqtt PRIVATE coremqtt)
