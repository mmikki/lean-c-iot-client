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
fetch() { # repository tag dir [--recurse-submodules]
    if [ -d "third_party/$3" ]; then
        if ! git -C "third_party/$3" tag --points-at HEAD | grep -qx "$2"; then
            echo "third_party/$3 is not at $2: remove it and run again" >&2
            exit 1
        fi
        return
    fi
    git -c advice.detachedHead=false clone -q --depth 1 --branch "$2" ${4:+--recurse-submodules --shallow-submodules} \
        "$1" "third_party/$3"
    echo "third_party/$3: $2"
}
fetch_commit() { # repository commit dir: for what has no tag
    if [ -d "third_party/$3" ]; then
        if [ "$(git -C "third_party/$3" rev-parse HEAD)" != "$2" ]; then
            echo "third_party/$3 is not at $2: remove it and run again" >&2
            exit 1
        fi
        return
    fi
    git init -q --object-format=sha1 "third_party/$3"
    git -C "third_party/$3" fetch -q --depth 1 "$1" "$2"
    git -C "third_party/$3" -c advice.detachedHead=false checkout -q FETCH_HEAD
    echo "third_party/$3: $2"
}
fetch https://github.com/ThrowTheSwitch/Unity.git v2.7.0 unity   # unit tests (api-design.md, section 11)
fetch https://github.com/FreeRTOS/coreJSON.git v3.3.1 corejson   # reading JSON (REG-12)
fetch https://github.com/FreeRTOS/coreMQTT.git v5.0.2 coremqtt   # MQTT 5 (D-3, MQTT-1)
fetch https://github.com/FreeRTOS/coreMQTT.git v2.3.1 coremqtt3   # MQTT 3.1.1 build (D-3, MQTT-2)
fetch https://github.com/Mbed-TLS/mbedtls.git v4.1.2 mbedtls submodules   # TLS (D-4: the 4.1 LTS, with TF-PSA-Crypto)
fetch https://github.com/FreeRTOS/FreeRTOS-Kernel.git V11.3.3 freertos-kernel   # the firmware (step 7), the spike's
fetch https://github.com/FreeRTOS/FreeRTOS-Plus-TCP.git V4.4.2 freertos-plus-tcp   # its network stack (PAL-4, MEM-6)
fetch https://github.com/littlefs-project/littlefs.git v2.11.3 littlefs   # FreeRTOS's store (CFG-6, RCN-14; api-design.md, section 24)
# The firmware's boot loader (api-design.md, section 40): 2.5.2, which has no
# tag (2026-12-23), by the commit of its release notes. Take the tag when there is one.
fetch_commit https://github.com/mcu-tools/mcuboot.git 8465473a2e3b0f07de46d62447b87538675e2065 mcuboot

# PoC-1's change to TF-PSA-Crypto's driver dispatch, so the PKCS#11 driver
# signs (D-5; docs/upstream-issues.md, UP-5).
patch=$PWD/patches/tf-psa-crypto-mbedtls-4.1.2.patch
if ! git -C third_party/mbedtls/tf-psa-crypto apply --reverse --check "$patch" 2>/dev/null; then
    git -C third_party/mbedtls/tf-psa-crypto apply "$patch"
    echo "third_party/mbedtls: patched (UP-5)"
fi

# One more DISCONNECT reason code coreMQTT 5.0.2 should accept, 0x9F,
# connection rate exceeded (docs/upstream-issues.md, UP-10).
patch=$PWD/patches/coremqtt-5.0.2.patch
if ! git -C third_party/coremqtt apply --reverse --check "$patch" 2>/dev/null; then
    git -C third_party/coremqtt apply "$patch"
    echo "third_party/coremqtt: patched (UP-10)"
fi

# The emulated board's network driver reads a word too many after some frames,
# and so loses the next one (docs/upstream-issues.md, UP-18).
patch=$PWD/patches/freertos-plus-tcp-4.4.2.patch
if ! git -C third_party/freertos-plus-tcp apply --reverse --check "$patch" 2>/dev/null; then
    git -C third_party/freertos-plus-tcp apply "$patch"
    echo "third_party/freertos-plus-tcp: patched (UP-18)"
fi
