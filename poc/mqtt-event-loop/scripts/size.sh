#!/bin/sh
# Code size on a Cortex-M4 at -Os (MEM-2), for each coreMQTT version:
# - coreMQTT as linked by a program that uses it as the client does
#   (size/), with unused code removed;
# - the connect step (src/mqtt_conn.c), which the client adds.
# No logging. Run in the container: scripts/podman.sh scripts/size.sh
set -eu
cd "$(dirname "$0")/.."
cflags="-Os -mcpu=cortex-m4 -mthumb -std=c99 -ffunction-sections -fdata-sections -DNDEBUG
        -DPOC_SIZE_ONLY -Isrc -Isize"
for v in 5 3; do
    if [ "$v" = 5 ]; then cm=third_party/coremqtt-5/source; m5=1; else cm=third_party/coremqtt-2/source; m5=0; fi
    out=build/size/mqtt$v
    rm -rf "$out"; mkdir -p "$out"
    inc="-I$cm/include -I$cm/interface -DPOC_MQTT5=$m5"
    for f in "$cm"/core_mqtt*.c; do
        arm-none-eabi-gcc $cflags $inc -c "$f" -o "$out/$(basename "$f" .c).o"
    done
    arm-none-eabi-ar rcs "$out/libcoremqtt.a" "$out"/core_mqtt*.o
    arm-none-eabi-gcc $cflags $inc "size/size$v.c" "$out/libcoremqtt.a" --specs=nano.specs \
        --specs=nosys.specs -Wl,--gc-sections -Wl,-Map="$out/map.txt" -o "$out/size.elf" >/dev/null 2>&1
    arm-none-eabi-gcc $cflags $inc -c src/mqtt_conn.c -o "$out/mqtt_conn.o"
    echo "MQTT $v (Cortex-M4, -Os, bytes):"
    python3 size/mapsize.py "$out/map.txt"
    printf '  %-32s %6s\n' "connect step, mqtt_conn.o" \
        "$(arm-none-eabi-size "$out/mqtt_conn.o" | awk 'NR==2 {print $1 + $2}')"
done
