# Security policy

## Reporting a vulnerability

Please report vulnerabilities privately, through GitHub's private
vulnerability reporting: on the repository's **Security** tab, choose
**Report a vulnerability**. Don't open a public issue for one.

Say what is affected (the commit, the build preset, Linux or FreeRTOS), how
to reproduce it, and what an attacker gains. You'll get an answer within
14 days. Once a fix is in, the advisory is published with credit to you,
unless you'd rather not be named.

## Supported versions

Only the latest release is supported (see [CHANGELOG.md](CHANGELOG.md)).
Fixes go to `main` and come out in the next release; there are no
branches for older releases.

## The libraries the client uses

The client is pinned to tagged releases of its libraries, in
[`scripts/fetch.sh`](scripts/fetch.sh) (CODE-3). We follow the security
releases of the two that face the network (SEC-3):

| Library | Pinned | Where its advisories appear |
|---|---|---|
| coreMQTT | v5.0.2 (MQTT 5), v2.3.1 (MQTT 3.1.1) | [FreeRTOS/coreMQTT security advisories](https://github.com/FreeRTOS/coreMQTT/security/advisories) |
| Mbed TLS, with TF-PSA-Crypto | v4.1.2, the 4.1 LTS | [Mbed TLS security advisories](https://mbed-tls.readthedocs.io/en/latest/security-advisories/) |

When either publishes a security release that affects a version pinned
here, `scripts/fetch.sh` moves to the fixed release, and the change says
which advisory it answers. The patches in [`patches/`](patches/) are
checked against each new release.

The others (coreJSON, the FreeRTOS kernel, FreeRTOS-Plus-TCP, littlefs and
Unity) are updated when their releases fix something the client uses.

A problem we find in a library is reported to its project privately, if it
is a vulnerability, and listed in
[docs/upstream-issues.md](docs/upstream-issues.md) once it is public.
