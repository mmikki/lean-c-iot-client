#!/bin/sh
# The C spike's cost on a Cortex-M4 at -Os, for each kind of device: code
# (the device and its CBOR, then the PSA hooks), the storage its records
# take at most, the RAM beside it, and the deepest stack frames. In the container:
#   scripts/podman.sh poc/config-reconciliation/c/size.sh
set -eu
cd "$(dirname "$0")/../../.."
src=src/recon
inc=include/iotc/recon
out=build/recon-c/m4
mkdir -p "$out"
cc="arm-none-eabi-gcc -std=c99 -Os -mcpu=cortex-m4 -mthumb -ffunction-sections -fdata-sections -fstack-usage"
cc="$cc -Wall -Wextra -Werror -I$inc"
tf=third_party/mbedtls/tf-psa-crypto
psa="-I$tf/include -I$tf/drivers/builtin/include -Ithird_party/mbedtls/include"
psa="$psa -DTF_PSA_CRYPTO_USER_CONFIG_FILE=\\\"$PWD/src/tls/config/trim/tf-psa-crypto-user.h\\\""

size_of() {   # a symbol's size in an object, in bytes
    echo $((0x$(arm-none-eabi-nm -S "$1" | awk -v s="$2" '$4 == s { print $2 }')))
}

code() {   # the text and data of objects, in bytes
    arm-none-eabi-size "$@" | awk 'NR > 1 { t += $1 + $2 } END { print t }'
}

printf '%-10s %7s %7s %7s %8s %7s %6s\n' device code psa store ram packet stack
for kind in gateway no-edits no-audit turbine mast; do
    case $kind in
    gateway)  d="-DRECON_DOMAIN_BYTES=1024 -DRECON_MAX_PACKET=4096" ;;   # the PoC's defaults
    no-edits) d="-DRECON_DOMAIN_BYTES=1024 -DRECON_MAX_PACKET=4096 -DRECON_LOCAL_EDITS=0" ;;
    no-audit) d="-DRECON_DOMAIN_BYTES=1024 -DRECON_MAX_PACKET=4096 -DRECON_AUDIT_EVENTS=0" ;;
    turbine)  d="-DRECON_MAX_DOMAINS=64 -DRECON_DOMAIN_BYTES=4096 -DRECON_AUDIT_EVENTS=500 -DRECON_MAX_PACKET=16384" ;;
    mast)     d="-DRECON_MAX_DOMAINS=4 -DRECON_DOMAIN_BYTES=256 -DRECON_LOCAL_EDITS=0 -DRECON_MAX_PACKET=512" ;;
    esac
    dir=$out/$kind
    mkdir -p "$dir"
    for f in recon_cbor recon_device; do
        $cc $d -c $src/$f.c -o "$dir/$f.o"
    done
    {
        echo '#include "recon_device.h"'
        echo 'char device_size[sizeof(recon_device_t)];'
        echo 'char store_size[sizeof(recon_counts_t) + RECON_MAX_DOMAINS * (sizeof(recon_head_t) + RECON_DOMAIN_BYTES)'
        echo '#if RECON_AUDIT_EVENTS'
        echo '                + RECON_AUDIT_EVENTS * sizeof(recon_event_t)'
        echo '#endif'
        echo '];'
    } > "$dir/sizes.c"
    $cc $d -c "$dir/sizes.c" -o "$dir/sizes.o"
    store=$(size_of "$dir/sizes.o" store_size)
    device=$(size_of "$dir/sizes.o" device_size)
    packet=$(echo "$d" | sed -n 's/.*RECON_MAX_PACKET=\([0-9]*\).*/\1/p')
    packet=${packet:-4096}
    psa_code=-
    if [ "$kind" != no-edits ] && [ "$kind" != mast ]; then
        eval "$cc $d $psa -c $src/recon_psa.c -o $dir/recon_psa.o"
        psa_code=$(code "$dir/recon_psa.o")
    else
        eval "$cc $d $psa -c $src/recon_psa.c -o $dir/recon_psa.o"
        psa_code=$(arm-none-eabi-size -A "$dir/recon_psa.o" | awk '/recon_psa_hash/ { t += $2 } END { print t }')
    fi
    stack=$(cat "$dir"/*.su | sort -t"$(printf '\t')" -k2 -n | tail -1 | cut -f2)
    printf '%-10s %7s %7s %7s %8s %7s %6s\n' "$kind" "$(code "$dir/recon_cbor.o" "$dir/recon_device.o")" "$psa_code" \
        "$store" "$((device - packet))" "$packet" "$stack"
done
echo
echo "code: the device and its CBOR; psa: its PSA hooks (the hash alone without local edits),"
echo "beside Mbed TLS's SHA-256 and ECDSA, which TLS links already; store: the records at most,"
echo "each domain full; ram: recon_device_t without the message buffer (packet); stack: the deepest frame."
printf '#include "recon_device.h"\nchar head[sizeof(recon_head_t)];\nchar event[sizeof(recon_event_t)];\nchar counts[sizeof(recon_counts_t)];\n' \
    > "$out/records.c"
$cc -c "$out/records.c" -o "$out/records.o"
echo "records: a domain's header $(size_of "$out/records.o" head) B, then its content;" \
    "an event $(size_of "$out/records.o" event) B; the counters $(size_of "$out/records.o" counts) B (the gateway's)"
echo
echo "The deepest frames, the turbine's:"
sort -t"$(printf '\t')" -k2 -n "$out"/turbine/*.su | tail -5
