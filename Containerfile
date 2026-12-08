# Build and test environment for lean-c-iot-client: GCC and Clang (CODE-1),
# CMake and Ninja (CODE-3), cppcheck and clang-tidy (CODE-1), and Python
# with jsonschema for the device–cloud contract (api/check_api.py, D-17).
# Run everything through scripts/podman.sh, which mounts the repository at
# /work. Later steps add Mbed TLS's needs, SoftHSM2, Mosquitto and
# tiny-test-harness (docs/api-design.md, section 10).
FROM docker.io/library/debian:trixie-slim

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
       build-essential clang clang-tidy cppcheck cmake ninja-build git ca-certificates \
       python3 python3-jsonschema python3-yaml \
    && rm -rf /var/lib/apt/lists/*

# AsyncAPI's own JSON Schema for 3.0.0, pinned, for check_api.py
# --asyncapi-schema.
ADD https://raw.githubusercontent.com/asyncapi/spec-json-schemas/v6.11.1/schemas/3.0.0-without-%24id.json \
    /opt/asyncapi/3.0.0-without-id.json
RUN chmod a+r /opt/asyncapi/3.0.0-without-id.json

ENV PYTHONDONTWRITEBYTECODE=1
WORKDIR /work
