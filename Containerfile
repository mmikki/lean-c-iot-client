# Build and test environment for lean-c-iot-client: GCC and Clang (CODE-1),
# with Clang's runtime for libFuzzer and the sanitizers (SEC-1),
# CMake and Ninja (CODE-3), cppcheck and clang-tidy (CODE-1), Python
# with jsonschema for the device–cloud contract (api/check_api.py, D-17);
# Jinja2, which Mbed TLS needs to generate its PSA driver dispatch; and for
# the identity's tests (step 4), SoftHSM2, OpenSC's pkcs11-tool, OpenSSL,
# Python's cryptography for the test PKI, and
# p11-kit's PKCS#11 header; c-ares for the Linux PAL's name resolution
# (D-13); Mosquitto, the system tests' broker, also as mosquitto-test, a copy
# at another path that Ubuntu hosts' AppArmor profile for
# /usr/sbin/mosquitto doesn't confine (tiny-test-harness,
# docs/using-in-your-project.md). For the system tests (tests/system),
# tiny-test-harness 0.20.0 in a virtualenv on PATH, from its release tag,
# with python-pkcs11 for its SoftToken; pytest, paho-mqtt, trustme and h11
# come from Debian. For the firmware (step 7): the Arm compiler with
# newlib, and QEMU for the mps2-an386 board; scripts/size.sh uses the
# compiler too. For the system tests with a TPM's token (IOTC_TOKEN=tpm,
# tiny-test-harness's TpmToken): swtpm, tpm2-abrmd on a D-Bus session bus,
# tpm2-pkcs11 and its tpm2_ptool, and tpm2-tools, which tpm2_ptool runs.
# EMQX, the system tests' second broker (docs/api-design.md, section 27),
# pinned, from its release for Debian 13 on amd64, in /opt/emqx: since 5.9
# under the Business Source License 1.1, which the project's use, running it
# in its tests, neither distributing nor shipping it, is within (27.6).
# For the firmware's update: what MCUboot's imgtool needs, which signs its
# images (third_party/mcuboot, docs/api-design.md, section 40).
# For the Linux device in QEMU: QEMU for x86-64, UEFI firmware, GRUB, RAUC,
# and what makes its disk. That device and EMQX are for x86-64: on arm64, where
# the client's own tests run too (docs/api-design.md, section 46), they are left out.
# Run everything through scripts/podman.sh, which mounts the repository at
# /work.
FROM docker.io/library/debian:trixie-slim

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
       build-essential clang libclang-rt-19-dev clang-tidy cppcheck cmake ninja-build git ca-certificates \
       python3 python3-jsonschema python3-yaml python3-jinja2 \
       pkg-config libp11-kit-dev softhsm2 opensc openssl python3-cryptography libc-ares-dev mosquitto \
       python3-venv python3-pytest python3-paho-mqtt python3-trustme python3-h11 \
       gcc-arm-none-eabi libnewlib-arm-none-eabi qemu-system-arm \
       qemu-system-x86 qemu-utils mmdebstrap e2fsprogs \
       ovmf $(dpkg --print-architecture | sed -n 's/^amd64$/grub-efi-amd64-bin/p') grub-common fdisk dosfstools mtools rauc squashfs-tools \
       swtpm tpm2-tools libtpm2-pkcs11-1 libtpm2-pkcs11-tools libtss2-tcti-swtpm0t64 \
       tpm2-abrmd libtss2-tcti-tabrmd0 dbus-daemon \
       python3-intelhex python3-click python3-cbor2 \
    && rm -rf /var/lib/apt/lists/* \
    && cp /usr/sbin/mosquitto /usr/local/bin/mosquitto-test

RUN python3 -m venv --system-site-packages /opt/venv \
    && /opt/venv/bin/pip install --no-cache-dir --disable-pip-version-check \
       "tiny-test-harness @ git+https://github.com/mmikki/tiny-test-harness@v0.20.0" "python-pkcs11>=0.10"
ENV PATH=/opt/venv/bin:$PATH

ARG EMQX_VERSION=6.3.3
ARG EMQX_SHA256=b9efe1139f38c28fcf868b3e2ac9abf5d753e8503ec39f48c916243cf5278a7a
RUN [ "$(dpkg --print-architecture)" = amd64 ] || exit 0; \
    python3 -c "import sys, urllib.request; urllib.request.urlretrieve(sys.argv[1], '/tmp/emqx.tar.gz')" \
       "https://www.emqx.com/downloads/enterprise/${EMQX_VERSION}/emqx-enterprise-${EMQX_VERSION}-debian13-amd64.tar.gz" \
    && echo "${EMQX_SHA256}  /tmp/emqx.tar.gz" | sha256sum -c - \
    && mkdir /opt/emqx && tar xzf /tmp/emqx.tar.gz -C /opt/emqx && rm /tmp/emqx.tar.gz

# AsyncAPI's own JSON Schema for 3.0.0, pinned, for check_api.py
# --asyncapi-schema.
ADD https://raw.githubusercontent.com/asyncapi/spec-json-schemas/v6.11.1/schemas/3.0.0-without-%24id.json \
    /opt/asyncapi/3.0.0-without-id.json
RUN chmod a+r /opt/asyncapi/3.0.0-without-id.json

# The system of the Linux device that tests run in QEMU (boards/linux-vm,
# docs/api-design.md, sections 36 and 45): a minimal Debian with systemd, the
# TPM's PKCS#11 library and the small kernel for virtual machines, which scripts/linux-vm.sh makes a disk of.
RUN [ "$(dpkg --print-architecture)" = amd64 ] || exit 0; \
    mkdir /opt/linux-vm \
    && mmdebstrap --variant=minbase --skip=check/empty \
       --include=systemd,systemd-sysv,udev,initramfs-tools,linux-image-cloud-amd64,libc-ares2,softhsm2,libtpm2-pkcs11-1,libtss2-tcti-device0t64,grub-common,e2fsprogs,dbus,rauc,rauc-service \
       trixie /opt/linux-vm/root \
    && rm -rf /opt/linux-vm/root/var/cache/apt /opt/linux-vm/root/var/lib/apt/lists

ENV PYTHONDONTWRITEBYTECODE=1
WORKDIR /work
