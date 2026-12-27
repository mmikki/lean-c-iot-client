#!/bin/sh
# Fetch the pinned third-party libraries into third_party/ (CODE-3).
#
# They are pinned here, by commit: a tag can be moved, and a commit names its
# contents, its submodules' too. The tag beside it says which release it is.
# They aren't git submodules: this repository uses
# SHA-256 object IDs, and git can't hold a submodule from a SHA-1 repository.
# Each library is added in the implementation step that first needs it
# (docs/api-design.md, section 10). A download that fails is tried again, 5
# times in all, and one cut short leaves nothing behind. Safe to run again.
# To move a library: the new release's commit is the last line of
#   git ls-remote REPOSITORY 'refs/tags/TAG' 'refs/tags/TAG^{}'
set -eu
cd "$(dirname "$0")/.."
mkdir -p third_party
again() { # command...: until it works, 5 times at most, 5 s to 20 s apart
    n=1
    until "$@"; do
        [ "$n" -lt 5 ] || return 1
        echo "failed, trying again: $*" >&2
        sleep $((n * 5))
        n=$((n + 1))
    done
}
fetch() { # repository tag commit dir [submodules]; the tag is for the reader
    if [ -d "third_party/$4" ]; then
        if [ "$(git -C "third_party/$4" rev-parse HEAD)" != "$3" ]; then
            echo "third_party/$4 is not at $2, $3: remove it and run again" >&2
            exit 1
        fi
        return
    fi
    new=third_party/.new-$4   # until it is whole
    rm -rf "$new"
    git init -q --object-format=sha1 "$new"
    again git -C "$new" fetch -q --depth 1 "$1" "$3"
    git -C "$new" -c advice.detachedHead=false checkout -q "$3"
    if [ -n "${5:-}" ]; then
        again git -C "$new" submodule update -q --init --recursive --depth 1
    fi
    mv "$new" "third_party/$4"
    echo "third_party/$4: $2"
}
fetch https://github.com/ThrowTheSwitch/Unity.git v2.7.0 b6763fbd9cedfacaa89e2ad9fd00d615a234e355 unity   # unit tests (api-design.md, section 11)
fetch https://github.com/FreeRTOS/coreJSON.git v3.3.1 cffa492da18c890181d64462f8af63992a69d3b0 corejson   # reading JSON (REG-12)
fetch https://github.com/FreeRTOS/coreMQTT.git v5.0.2 04845c6a8e5f9cf2d232f1c6e80baeb81302e690 coremqtt   # MQTT 5 (D-3, MQTT-1)
fetch https://github.com/FreeRTOS/coreMQTT.git v2.3.1 2beef04725328923e05e576b884212d53ec97af7 coremqtt3   # MQTT 3.1.1 build (D-3, MQTT-2)
fetch https://github.com/Mbed-TLS/mbedtls.git v4.1.2 8808d31cdffb1a2c82645a531a96a0f26dd3e8c3 mbedtls submodules   # TLS (D-4: the 4.1 LTS, with TF-PSA-Crypto)
fetch https://github.com/FreeRTOS/FreeRTOS-Kernel.git V11.3.3 89592801dd8b73329a7583719b7e3567b50910e5 freertos-kernel   # the firmware (step 7), the spike's
fetch https://github.com/FreeRTOS/FreeRTOS-Plus-TCP.git V4.4.2 b86ad086e9870099bb0ac18a75dcb7f6dd508cc7 freertos-plus-tcp   # its network stack (PAL-4, MEM-6)
fetch https://github.com/littlefs-project/littlefs.git v2.11.3 6cb4e86540eca0d9ba62500a298385c9d863c8be littlefs   # FreeRTOS's store (CFG-6, RCN-14; api-design.md, section 24)
# The firmware's boot loader (api-design.md, section 40): 2.5.2, which has no
# tag (2026-12-23), by the commit of its release notes. Take the tag when there is one.
fetch https://github.com/mcu-tools/mcuboot.git 2.5.2 8465473a2e3b0f07de46d62447b87538675e2065 mcuboot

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
