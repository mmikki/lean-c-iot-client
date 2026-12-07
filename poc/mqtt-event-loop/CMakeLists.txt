# PoC-2: coreMQTT in a strict event loop. Build with scripts/build.sh, which
# fetches coreMQTT first.
#   POC_MQTT=5: coreMQTT 5.0.2, MQTT 5 (the default)
#   POC_MQTT=3: coreMQTT 2.3.1, MQTT 3.1.1
cmake_minimum_required(VERSION 3.20)
project(poc_mqtt_event_loop C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_EXTENSIONS ON)   # POSIX sockets and SOCK_NONBLOCK
set(POC_MQTT "5" CACHE STRING "MQTT version: 5 or 3 (3.1.1)")
if(POC_MQTT STREQUAL "5")
    set(COREMQTT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/coremqtt-5)
    file(GLOB COREMQTT_SOURCES ${COREMQTT_DIR}/source/core_mqtt*.c)
    set(POC_MQTT5 1)
elseif(POC_MQTT STREQUAL "3")
    set(COREMQTT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/coremqtt-2)
    file(GLOB COREMQTT_SOURCES ${COREMQTT_DIR}/source/core_mqtt*.c)
    set(POC_MQTT5 0)
else()
    message(FATAL_ERROR "POC_MQTT must be 5 or 3")
endif()
if(NOT COREMQTT_SOURCES)
    message(FATAL_ERROR "coreMQTT is missing: run scripts/fetch.sh")
endif()

# coreMQTT as it is, with our core_mqtt_config.h.
add_library(coremqtt STATIC ${COREMQTT_SOURCES})
target_include_directories(coremqtt PUBLIC
    ${COREMQTT_DIR}/source/include ${COREMQTT_DIR}/source/interface src)
target_compile_definitions(coremqtt PUBLIC POC_MQTT5=${POC_MQTT5})

# Our code: CODE-1's warnings.
add_executable(poc-mqtt src/main.c src/client.c src/mqtt_conn.c src/transport.c src/log.c)
target_compile_options(poc-mqtt PRIVATE -Wall -Wextra -Werror)
target_link_libraries(poc-mqtt PRIVATE coremqtt)
