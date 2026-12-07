#!/bin/sh
# Fetch the pinned FreeRTOS kernel and FreeRTOS-Plus-TCP into third_party/,
# and corePKCS11 (the token with Mbed TLS 3.6), for the firmware
# (freertos/). Safe to run again.
set -eu
cd "$(dirname "$0")/.."
mkdir -p third_party

fetch() { # repo tag dir
    if [ ! -d "third_party/$3" ]; then
        git -c advice.detachedHead=false clone -q --depth 1 --branch "$2" \
            --recurse-submodules --shallow-submodules \
            "https://github.com/FreeRTOS/$1.git" "third_party/$3"
    fi
}

fetch FreeRTOS-Kernel V11.3.3 freertos-kernel
fetch FreeRTOS-Plus-TCP V4.4.2 freertos-plus-tcp
fetch corePKCS11 v3.6.4 corepkcs11
