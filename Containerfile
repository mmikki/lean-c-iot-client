# Build and test environment for lean-c-iot-client: GCC and Clang (CODE-1),
# CMake and Ninja (CODE-3), cppcheck and clang-tidy (CODE-1), Python
# with jsonschema for the device–cloud contract (api/check_api.py, D-17);
# Jinja2, which Mbed TLS needs to generate its PSA driver dispatch; and for
# the identity's tests (step 4), SoftHSM2, OpenSC's pkcs11-tool, OpenSSL,
# Python's cryptography for the test PKI, and
# p11-kit's PKCS#11 header; c-ares for the Linux PAL's name resolution
# (D-13); Mosquitto, the system tests' broker, also as mosquitto-test, a copy
# at another path that Ubuntu hosts' AppArmor profile for
# /usr/sbin/mosquitto doesn't confine (tiny-test-harness,
# docs/using-in-your-project.md). Run everything through scripts/podman.sh,
# which mounts the repository at /work. Step 5c adds tiny-test-harness
# (docs/api-design.md, section 14).
FROM docker.io/library/debian:trixie-slim

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
       build-essential clang clang-tidy cppcheck cmake ninja-build git ca-certificates \
       python3 python3-jsonschema python3-yaml python3-jinja2 \
       pkg-config libp11-kit-dev softhsm2 opensc openssl python3-cryptography libc-ares-dev mosquitto \
    && rm -rf /var/lib/apt/lists/* \
    && cp /usr/sbin/mosquitto /usr/local/bin/mosquitto-test

# AsyncAPI's own JSON Schema for 3.0.0, pinned, for check_api.py
# --asyncapi-schema.
ADD https://raw.githubusercontent.com/asyncapi/spec-json-schemas/v6.11.1/schemas/3.0.0-without-%24id.json \
    /opt/asyncapi/3.0.0-without-id.json
RUN chmod a+r /opt/asyncapi/3.0.0-without-id.json

ENV PYTHONDONTWRITEBYTECODE=1
WORKDIR /work
