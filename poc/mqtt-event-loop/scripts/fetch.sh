#!/bin/sh
# Fetch the pinned coreMQTT release into third_party/. Safe to run again.
set -eu
cd "$(dirname "$0")/.."
mkdir -p third_party
if [ ! -d third_party/coremqtt ]; then
    git -c advice.detachedHead=false clone -q --depth 1 --branch v2.3.1 \
        https://github.com/FreeRTOS/coreMQTT.git third_party/coremqtt
fi
