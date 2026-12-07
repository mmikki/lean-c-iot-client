#!/bin/sh
# Fetch the pinned coreMQTT releases into third_party/: 5.0.2 for MQTT 5,
# the default, and 2.3.1 for MQTT 3.1.1. Safe to run again.
set -eu
cd "$(dirname "$0")/.."
mkdir -p third_party
fetch() { # tag dir
    if [ ! -d "third_party/$2" ]; then
        git -c advice.detachedHead=false clone -q --depth 1 --branch "$1" \
            https://github.com/FreeRTOS/coreMQTT.git "third_party/$2"
    fi
}
fetch v5.0.2 coremqtt-5
fetch v2.3.1 coremqtt-2
