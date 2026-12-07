#!/bin/sh
# Fetch the pinned libraries into third_party/, and apply PoC-1's driver
# patch to Mbed TLS. Safe to run again.
set -eu
cd "$(dirname "$0")/.."
mkdir -p third_party
fetch() { # repository tag dir
    if [ ! -d "third_party/$3" ]; then
        git -c advice.detachedHead=false clone -q --depth 1 --branch "$2" \
            --recurse-submodules --shallow-submodules "$1" "third_party/$3"
    fi
}
fetch https://github.com/FreeRTOS/coreMQTT.git v5.0.2 coremqtt
fetch https://github.com/FreeRTOS/backoffAlgorithm.git v1.4.2 backoff
fetch https://github.com/Mbed-TLS/mbedtls.git v4.1.2 mbedtls   # D-4: the 4.1 LTS
# The firmware (freertos/): PoC-1's versions.
fetch https://github.com/FreeRTOS/FreeRTOS-Kernel.git V11.3.3 freertos-kernel
fetch https://github.com/FreeRTOS/FreeRTOS-Plus-TCP.git V4.4.2 freertos-plus-tcp

patch=$PWD/patches/tf-psa-crypto-mbedtls-4.1.2.patch
if git -C third_party/mbedtls/tf-psa-crypto apply --reverse --check "$patch" 2>/dev/null; then
    echo "mbedtls: patch already applied"
else
    git -C third_party/mbedtls/tf-psa-crypto apply "$patch"
    echo "mbedtls: patch applied"
fi
