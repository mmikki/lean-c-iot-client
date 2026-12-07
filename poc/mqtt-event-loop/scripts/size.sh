#!/bin/sh
# Code size on a Cortex-M4 at -Os, as MEM-2 counts it: compile each file and
# print its .text + .rodata + .data. Objects only, nothing is linked.
set -eu
cd "$(dirname "$0")/.."
out=build/size
mkdir -p "$out"
cm=third_party/coremqtt/source
cflags="-Os -mcpu=cortex-m4 -mthumb -std=c99 -ffunction-sections -fdata-sections -DNDEBUG
        -I$cm/include -I$cm/interface -Isrc -DPOC_SIZE_ONLY"
for f in $cm/core_mqtt.c $cm/core_mqtt_state.c $cm/core_mqtt_serializer.c src/mqtt_conn.c; do
    arm-none-eabi-gcc $cflags -c "$f" -o "$out/$(basename "$f" .c).o"
done
arm-none-eabi-size -t "$out"/*.o
