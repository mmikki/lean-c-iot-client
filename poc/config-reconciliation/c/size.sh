#!/bin/sh
# The C spike's cost on a Cortex-M4 at -Os, for each kind of device: code
# (the device and its CBOR, then the PSA hooks), what survives a restart,
# the RAM beside it, and the deepest stack frames. In the container:
#   scripts/podman.sh poc/config-reconciliation/c/size.sh
set -eu
cd "$(dirname "$0")/../../.."
src=poc/config-reconciliation/c
out=build/recon-c/m4
mkdir -p "$out"
cc="arm-none-eabi-gcc -std=c99 -Os -mcpu=cortex-m4 -mthumb -ffunction-sections -fdata-sections -fstack-usage"
cc="$cc -Wall -Wextra -Werror -I$src"
tf=third_party/mbedtls/tf-psa-crypto
psa="-I$tf/include -I$tf/drivers/builtin/include -Ithird_party/mbedtls/include"
psa="$psa -DTF_PSA_CRYPTO_USER_CONFIG_FILE=\\\"$PWD/src/tls/config/trim/tf-psa-crypto-user.h\\\""

code() {   # the text and data of objects, in bytes
    arm-none-eabi-size "$@" | awk 'NR > 1 { t += $1 + $2 } END { print t }'
}

printf '%-10s %7s %7s %7s %8s %7s %6s\n' device code psa store ram packet stack
for kind in gateway no-edits no-audit turbine mast; do
    case $kind in
    gateway)  d="" ;;
    no-edits) d="-DRECON_LOCAL_EDITS=0" ;;
    no-audit) d="-DRECON_AUDIT_EVENTS=0" ;;
    turbine)  d="-DRECON_MAX_DOMAINS=64 -DRECON_DOMAIN_BYTES=4096 -DRECON_AUDIT_EVENTS=500 -DRECON_MAX_PACKET=16384" ;;
    mast)     d="-DRECON_MAX_DOMAINS=4 -DRECON_DOMAIN_BYTES=256 -DRECON_LOCAL_EDITS=0 -DRECON_MAX_PACKET=512" ;;
    esac
    dir=$out/$kind
    mkdir -p "$dir"
    for f in recon_cbor recon_device; do
        $cc $d -c $src/$f.c -o "$dir/$f.o"
    done
    printf '#include "recon_device.h"\nchar store_size[sizeof(recon_store_t)];\nchar device_size[sizeof(recon_device_t)];\n' \
        > "$dir/sizes.c"
    $cc $d -c "$dir/sizes.c" -o "$dir/sizes.o"
    store=$((0x$(arm-none-eabi-nm -S "$dir/sizes.o" | awk '/store_size/ { print $2 }')))
    device=$((0x$(arm-none-eabi-nm -S "$dir/sizes.o" | awk '/device_size/ { print $2 }')))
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
        "$store" "$((device - store - packet))" "$packet" "$stack"
done
echo
echo "code: the device and its CBOR; psa: its PSA hooks (the hash alone without local edits),"
echo "beside Mbed TLS's SHA-256 and ECDSA, which TLS links already; store: what survives a restart;"
echo "ram: the rest of recon_device_t, without the message buffer (packet); stack: the deepest frame."
echo
echo "The deepest frames, the turbine's:"
sort -t"$(printf '\t')" -k2 -n "$out"/turbine/*.su | tail -5
