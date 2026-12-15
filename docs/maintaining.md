# Maintaining lean-c-iot-client

How versions are numbered, and how a release is made.

## 1. The public API

The version number follows [Semantic Versioning](https://semver.org/spec/v2.0.0.html)
for these, the public API:

- **The headers in `include/iotc/`:** their functions, types, constants
  and macros, and what each is documented to do. Two exceptions:
    - `iotc_private.h` holds the client's complete type only so the
      application can allocate it. Its fields aren't part of the API;
      its size may change in any release.
    - `iotc_config.h`'s settings are part of the API, but their default
      values aren't: a release may change a default, and lists it.
- **The device–cloud interface:** [api/asyncapi.yaml](../api/asyncapi.yaml),
  what every device shares, [api/asyncapi-recon.yaml](../api/asyncapi-recon.yaml),
  the configuration, and [api/asyncapi-simple.yaml](../api/asyncapi-simple.yaml),
  the simple model kept for teaching, with their schemas in
  `api/schemas/`, which the cloud's side is built against.
- **The log events** in [log-events.md](log-events.md), and the
  compact log's numbers (`pal/include/iotc_log_ids.h`), which tests and
  monitoring read.
- **The forwarder's local file**, `api/schemas/fwd-local.schema.json`.

Not part of it: everything under `src/`, the platform layers' internals
(`pal/linux`, `pal/freertos`), the reference application and firmware,
and the scripts.

Before 1.0, a minor release may change the public API. Every such change
is listed under "Breaking" in [CHANGELOG.md](../CHANGELOG.md), with what
code that uses it must change. A patch release changes none of it.

`IOTC_VERSION` in `include/iotc/iotc.h` is the version. CMake's
`project()` must give the same, and checks it at configure time; the
device reports it in its registration (REG-10).

## 2. Releases

The owner decides when to release. A release is one commit on main, then
a tag:

1. **The release commit:**
    - the version in `include/iotc/iotc.h` (`IOTC_VERSION`), in
      `CMakeLists.txt` (`project()`), and in the examples that show it
      (`api/schemas/register.schema.json`, `docs/cloud-guide.md`);
    - `CHANGELOG.md`: the Unreleased section becomes the version's, with
      the date, a one-line summary, and the links at the end;
    - the README's status, if it has changed.
2. **The checks:** `scripts/check.sh` passes, and so do
   `scripts/memory.sh firmware` and `scripts/size.sh`, whose figures go in
   the CHANGELOG's known limits.
3. **After the owner approves:** push the commit; when CI passes, an
   annotated tag `vX.Y.Z` on it, pushed; then a GitHub release from the
   tag, with the version's CHANGELOG section as its notes:

   ```sh
   git tag -a v0.1.0 -m "lean-c-iot-client 0.1.0"
   git push origin v0.1.0
   gh release create v0.1.0 --title "lean-c-iot-client 0.1.0" --notes-file notes.md
   ```
