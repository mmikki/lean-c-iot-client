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
# tiny-test-harness 0.22.0 in a virtualenv on PATH, by commit,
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
# For a site behind one Linux device (app/site, docs/relay-guide.md): its relay,
# tunnel, firewall and name server, in network namespaces of the test's own.
# Every download tries again after a failure, and is checked: apt and pip try
# again by themselves, and apt checks Debian's signatures; the rest is pinned
# here, by SHA-256 or by commit. Debian's packages are the newest of its release.
# Run everything through scripts/podman.sh, which mounts the repository at
# /work.
FROM docker.io/library/debian:trixie-slim

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
       build-essential clang libclang-rt-19-dev clang-tidy cppcheck cmake ninja-build git ca-certificates curl \
       python3 python3-jsonschema python3-yaml python3-jinja2 \
       pkg-config libp11-kit-dev softhsm2 opensc openssl python3-cryptography libc-ares-dev mosquitto \
       python3-venv python3-setuptools python3-pytest python3-paho-mqtt python3-trustme python3-h11 \
       gcc-arm-none-eabi libnewlib-arm-none-eabi qemu-system-arm \
       qemu-system-x86 qemu-utils mmdebstrap e2fsprogs \
       ovmf $(dpkg --print-architecture | sed -n 's/^amd64$/grub-efi-amd64-bin/p') grub-common fdisk dosfstools mtools rauc squashfs-tools \
       swtpm tpm2-tools libtpm2-pkcs11-1 libtpm2-pkcs11-tools libtss2-tcti-swtpm0t64 \
       tpm2-abrmd libtss2-tcti-tabrmd0 dbus-daemon \
       python3-intelhex python3-click python3-cbor2 \
       haproxy wireguard-tools iproute2 nftables dnsmasq-base \
    && rm -rf /var/lib/apt/lists/* \
    && cp /usr/sbin/mosquitto /usr/local/bin/mosquitto-test

# The wheels' SHA-256 are PyPI's; python-pkcs11's are for amd64 and arm64.
# tiny-test-harness is the commit of the tag v0.22.0, built with Debian's
# setuptools, so that nothing else is downloaded; git doesn't try again by itself.
ARG HARNESS_COMMIT=424d2ef08243e63a46601a236563be8c6f6c89c4aa3dc6c5543f5815a7eb23aa
RUN python3 -m venv --system-site-packages /opt/venv \
    && printf '%s\n' \
       "h11==0.16.0 --hash=sha256:63cf8bbe7522de3bf65932fda1d9c2772064ffb3dae62d55932da54b31cb6c86" \
       "python-pkcs11==0.10.1 --hash=sha256:7270f8844463f2ac713df63a21d4a8c7111c57ca5edfb8bf34156e45d7cb855b --hash=sha256:6c05e23631b0e95585a7936392df12ac68fc5051e24f12a952bf536d5cf83baf" \
       > /tmp/wheels.txt \
    && /opt/venv/bin/pip install --no-cache-dir --disable-pip-version-check \
       --require-hashes --only-binary=:all: --no-deps -r /tmp/wheels.txt \
    && rm /tmp/wheels.txt \
    && n=1 \
    && until /opt/venv/bin/pip install --no-cache-dir --disable-pip-version-check --no-build-isolation --no-deps \
           "tiny-test-harness @ git+https://github.com/mmikki/tiny-test-harness@${HARNESS_COMMIT}"; do \
           [ "$n" -lt 5 ] || exit 1; sleep $((n * 5)); n=$((n + 1)); \
       done \
    && /opt/venv/bin/pip check
ENV PATH=/opt/venv/bin:$PATH

# curl, trying again after any failure: 5 times, 1 s to 16 s apart.
ARG GET="curl -fsSL --connect-timeout 30 --retry 5 --retry-all-errors"

ARG EMQX_VERSION=6.3.3
ARG EMQX_SHA256=b9efe1139f38c28fcf868b3e2ac9abf5d753e8503ec39f48c916243cf5278a7a
RUN [ "$(dpkg --print-architecture)" = amd64 ] || exit 0; \
    $GET -o /tmp/emqx.tar.gz \
       "https://www.emqx.com/downloads/enterprise/${EMQX_VERSION}/emqx-enterprise-${EMQX_VERSION}-debian13-amd64.tar.gz" \
    && echo "${EMQX_SHA256}  /tmp/emqx.tar.gz" | sha256sum -c - \
    && mkdir /opt/emqx && tar xzf /tmp/emqx.tar.gz -C /opt/emqx && rm /tmp/emqx.tar.gz

# AsyncAPI's own JSON Schema for 3.0.0, pinned, for check_api.py
# --asyncapi-schema.
ARG ASYNCAPI_SHA256=abe96881dbfaad495ccbb6bd8d3fb43ca18a13b9d7564849ccb66f39d5e5b20f
RUN mkdir /opt/asyncapi \
    && $GET -o /opt/asyncapi/3.0.0-without-id.json \
       https://raw.githubusercontent.com/asyncapi/spec-json-schemas/v6.11.1/schemas/3.0.0-without-%24id.json \
    && echo "${ASYNCAPI_SHA256}  /opt/asyncapi/3.0.0-without-id.json" | sha256sum -c - \
    && chmod a+r /opt/asyncapi/3.0.0-without-id.json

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
