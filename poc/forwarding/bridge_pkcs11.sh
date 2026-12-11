#!/bin/sh
# PoC-3, question 5: can Mosquitto's bridge use a key in a PKCS#11 token?
#
# Mosquitto 2.0's bridge has no engine or keyform option: it reads its key
# with OpenSSL from the file bridge_keyfile names. OpenSSL 3's
# pkcs11-provider can load a key from a PEM file that holds only a PKCS#11
# URI ("PKCS#11 PROVIDER URI"), so the bridge might use a token's key
# without knowing it. This script tries it end to end:
#
# - a SoftHSM2 token with a P-256 key generated in it, not extractable;
# - a test CA that signs the device's certificate for that key;
# - a "cloud" Mosquitto that requires a client certificate from the CA;
# - a local Mosquitto with a bridge to it, whose key file is the URI;
# - a message published locally that must arrive in the cloud.
#
#   scripts/podman.sh sh poc/forwarding/bridge_pkcs11.sh
#
# It installs pkcs11-provider in the container first (Debian trixie: 1.0).
# P11_EXTRA replaces the provider's extra configuration, by default
# "pkcs11-module-cache-keys = false": with the provider's key cache, the
# bridge can't sign again after its first connection (README, finding 17).
set -eu

MOSQUITTO=$(command -v mosquitto-test || command -v mosquitto)
MODULE=/usr/lib/softhsm/libsofthsm2.so
PROVIDER=/usr/lib/x86_64-linux-gnu/ossl-modules/pkcs11.so
PIN=1234
SERIAL=SN-0001

if [ ! -e "$PROVIDER" ]; then
    apt-get update -qq >/dev/null 2>&1
    apt-get install -y -qq pkcs11-provider >/dev/null 2>&1
fi

work=$(mktemp -d)
trap 'kill $(cat "$work"/*.pid 2>/dev/null) 2>/dev/null || true; rm -rf "$work"' EXIT
cd "$work"

echo "== the token"
mkdir tokens
printf 'directories.tokendir = %s/tokens\nobjectstore.backend = file\n' "$work" > softhsm2.conf
export SOFTHSM2_CONF=$work/softhsm2.conf
softhsm2-util --init-token --free --label idevid --so-pin 5678 --pin $PIN >/dev/null
pkcs11-tool --module $MODULE --token-label idevid --login --pin $PIN \
    --keypairgen --key-type EC:prime256v1 --label idevid --id 01 >/dev/null
pkcs11-tool --module $MODULE --token-label idevid --login --pin $PIN --list-objects --type privkey \
    | grep -i "label\|usage\|access"

echo "== OpenSSL with pkcs11-provider"
cat > openssl.cnf <<EOF
openssl_conf = openssl_init
[openssl_init]
providers = provider_sect
[provider_sect]
default = default_sect
pkcs11 = pkcs11_sect
[default_sect]
activate = 1
[pkcs11_sect]
module = $PROVIDER
pkcs11-module-path = $MODULE
pkcs11-module-token-pin = $PIN
${P11_EXTRA-pkcs11-module-cache-keys = false}
activate = 1
EOF
export OPENSSL_CONF=$work/openssl.cnf
URI="pkcs11:token=idevid;object=idevid;type=private"

# The key "file": a PEM holding only the URI (pkcs11-provider's
# PKCS11ProviderURI ::= SEQUENCE { desc VisibleString, uri UTF8String }).
# The provider checks desc: it must be "PKCS#11 Provider URI v1.0".
python3 - "$URI" > idevid.key.pem <<'EOF'
import base64, sys
def der(tag, body):
    n = len(body)
    length = bytes([n]) if n < 128 else bytes([0x80 | ((n.bit_length() + 7) // 8)]) + n.to_bytes((n.bit_length() + 7) // 8, "big")
    return bytes([tag]) + length + body
uri = sys.argv[1].encode()
seq = der(0x30, der(0x1A, b"PKCS#11 Provider URI v1.0") + der(0x0C, uri))
b64 = base64.encodebytes(seq).decode()
print("-----BEGIN PKCS#11 PROVIDER URI-----\n" + b64 + "-----END PKCS#11 PROVIDER URI-----")
EOF
cat idevid.key.pem
# openssl's CLI crashes on exit with pkcs11-provider 1.0 and SoftHSM2,
# after its work is done: check what it wrote, not its exit status.
openssl pkey -in idevid.key.pem -pubout -out idevid.pub.pem 2>/dev/null || true
grep -q "BEGIN PUBLIC KEY" idevid.pub.pem
echo "the key loads from the PEM file through the provider"

echo "== the certificates"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout ca.key -out ca.pem \
    -days 2 -subj "/CN=Test CA" -addext "basicConstraints=critical,CA:TRUE" \
    -addext "keyUsage=critical,keyCertSign,cRLSign" 2>/dev/null
openssl req -new -key idevid.key.pem -subj "/CN=device/serialNumber=$SERIAL" -out idevid.csr 2>/dev/null || true
openssl req -in idevid.csr -noout -verify 2>&1 | grep -q "verify OK"
openssl x509 -req -in idevid.csr -CA ca.pem -CAkey ca.key -CAcreateserial -days 2 -out idevid.pem 2>/dev/null
openssl req -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout server.key -out server.csr \
    -subj "/CN=localhost" 2>/dev/null
printf 'subjectAltName=DNS:localhost,IP:127.0.0.1\n' > san.ext
openssl x509 -req -in server.csr -CA ca.pem -CAkey ca.key -CAcreateserial -days 2 -extfile san.ext \
    -out server.pem 2>/dev/null
echo "device certificate signed for the token's key: $(openssl x509 -in idevid.pem -noout -subject)"

echo "== the brokers"
user=""
[ "$(id -u)" = 0 ] && user="user root"
cat > cloud.conf <<EOF
$user
listener 18883 127.0.0.1
cafile $work/ca.pem
certfile $work/server.pem
keyfile $work/server.key
require_certificate true
use_identity_as_username true
allow_anonymous false
log_dest file $work/cloud.log
log_type all
EOF
cat > local.conf <<EOF
$user
listener 11883 127.0.0.1
allow_anonymous true
persistence true
persistence_location $work/
log_dest file $work/local.log
log_type all
connection cloud
address 127.0.0.1:18883
remote_clientid $SERIAL
bridge_protocol_version mqttv50
bridge_cafile $work/ca.pem
bridge_certfile $work/idevid.pem
bridge_keyfile $work/idevid.key.pem
topic # out 1 cloud/out/ d2c/$SERIAL/fwd/
EOF
# A local program publishes; a cloud application must receive it.
cat > through.py <<'EOF'
import ssl, sys, time
import paho.mqtt.client as mqtt
serial, work = sys.argv[1], sys.argv[2]
got = []
cloud = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="cloud-app")
ctx = ssl.create_default_context(cafile=f"{work}/ca.pem")
ctx.load_cert_chain(f"{work}/server.pem", f"{work}/server.key")   # any certificate from the CA
cloud.tls_set_context(ctx)
cloud.on_message = lambda c, u, m: got.append((m.topic, m.payload))
cloud.connect("127.0.0.1", 18883)
cloud.subscribe(f"d2c/{serial}/fwd/#", 1)
cloud.loop_start()
time.sleep(0.5)
local = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="local-app")
local.connect("127.0.0.1", 11883)
local.loop_start()
local.publish("cloud/out/telemetry/7", b'{"t":21.5}', qos=1).wait_for_publish(5)
deadline = time.time() + 5
while not got and time.time() < deadline:
    time.sleep(0.1)
print("arrived in the cloud:", got or "NOTHING")
sys.exit(0 if got else 1)
EOF

# The cloud broker must not see the provider: it uses a plain key file.
start_cloud() {
    env -u OPENSSL_CONF "$MOSQUITTO" -c cloud.conf 2>/dev/null &
    echo $! > cloud.pid
}
start_cloud
sleep 0.5
"$MOSQUITTO" -c local.conf 2>/dev/null &
echo $! > local.pid
sleep 2

ok=0
echo "== a message through the bridge"
python3 through.py "$SERIAL" "$work" || ok=1

echo "== the cloud restarts: the bridge reconnects, signing with the token again"
kill "$(cat cloud.pid)"
wait "$(cat cloud.pid)" 2>/dev/null || true
sleep 1
start_cloud
sleep 8
cp local.log /tmp/local-after-restart.log 2>/dev/null || true
echo "-- the local broker after the cloud restarted:"; grep -v "PINGREQ\|PINGRESP\|Received PUBLISH from local-app\|Sending PUBLISH" local.log | tail -n 12
python3 through.py "$SERIAL" "$work" || ok=1
echo "the bridge's connections seen by the cloud: $(grep -c "connected from.*as $SERIAL" cloud.log)"

echo "== the local broker stops, with the provider loaded"
kill -TERM "$(cat local.pid)"
status=0
wait "$(cat local.pid)" || status=$?
rm -f local.pid
echo "exit status: $status"
if [ -s mosquitto.db ]; then echo "persistence database saved: $(wc -c < mosquitto.db) bytes"; else echo "persistence database NOT saved"; fi

echo "== what the bridge did in the cloud besides forwarding"
grep "SN-0001" cloud.log | grep -i "PUBLISH\|UNSUBSCRIBE\|SUBSCRIBE" | grep -v "fwd/telemetry" | sort -u -k2 | head -6
exit $ok
