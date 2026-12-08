#!/bin/sh
# Fetch the pinned third-party libraries into third_party/ (CODE-3).
#
# They are pinned here, by tag, not as git submodules: this repository uses
# SHA-256 object IDs, and git can't hold a submodule from a SHA-1 repository.
# Each library is added in the implementation step that first needs it
# (docs/api-design.md, section 10). Safe to run again.
set -eu
cd "$(dirname "$0")/.."
mkdir -p third_party
fetch() { # repository tag dir
    if [ -d "third_party/$3" ]; then
        have=$(git -C "third_party/$3" describe --tags --exact-match 2>/dev/null || echo "?")
        if [ "$have" != "$2" ]; then
            echo "third_party/$3 is at $have, not $2: remove it and run again" >&2
            exit 1
        fi
        return
    fi
    git -c advice.detachedHead=false clone -q --depth 1 --branch "$2" "$1" "third_party/$3"
    echo "third_party/$3: $2"
}
fetch https://github.com/ThrowTheSwitch/Unity.git v2.7.0 unity   # unit tests (api-design.md, section 11)
fetch https://github.com/FreeRTOS/coreJSON.git v3.3.1 corejson   # reading JSON (REG-12)
fetch https://github.com/FreeRTOS/coreMQTT.git v5.0.2 coremqtt   # MQTT 5 (D-3, MQTT-1)
fetch https://github.com/FreeRTOS/coreMQTT.git v2.3.1 coremqtt3   # MQTT 3.1.1 build (D-3, MQTT-2)
fetch https://github.com/FreeRTOS/backoffAlgorithm.git v1.4.2 backoff   # reconnect delays (CONN-3)
