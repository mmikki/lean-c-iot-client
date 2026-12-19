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
a tag. Before it, every box below is checked, and the release commit's
message says so. The list is what 0.2.0 needed and nearly missed: each
item is there because a release once depended on it.

### 2.1 Before the release commit

**The documents match the code.**

- [ ] Each document that describes behaviour (`docs/*.md`, the README,
  the guides) is read against the code that changed since the last
  release, not only the parts the change touched: `git diff
  vLAST..HEAD --stat` lists the code; each heading of a document whose
  subject changed is checked.
- [ ] The contract (`api/`) matches what the device sends and accepts:
  `scripts/check.sh api asyncapi` passes, and each new field is in a
  schema and an example.
- [ ] `docs/requirements.md`: each requirement's evidence names tests
  that exist and test it, for each configuration model the requirement
  covers; a requirement changed by the release says so in its text.
- [ ] `docs/log-events.md` lists every log event and vocabulary value
  the code emits.
- [ ] Links resolve: no Markdown link points at a file or heading that
  is gone.

**The tests cover what is new.**

- [ ] **System tests:** the default product (`iotc-ref` with its
  default model) has the system tests the earlier default had, case for
  case: the connection, registration, each message type, refusals,
  storage lost or damaged, a restart. Each other model keeps its own.
- [ ] **Unit tests:** each source file new or changed is at least 90%
  of lines and 80% of branch outcomes, or `scripts/coverage_floors.txt`
  says why not. Floors are raised to the new figures, rounded down. No
  floor leans on a suite that `scripts/check.sh` doesn't run.
- [ ] **Fuzzing:** every parser of data from the network, from storage or
  from a tool has a fuzz target in `tests/fuzz`, in the `fuzz` preset's
  targets and in `scripts/check.sh`'s list, with seeds that reach its
  deep paths; each run long enough to stop finding (minutes, not the
  default 30 s) once before the release.
- [ ] **The fuzz corpora kept:** what those runs learned goes back into
  the seeds, minimised, so CI and the next release start from it, not
  from the seeds alone. For each target `t`:
  `build/fuzz/tests/fuzz/t -merge=1 tests/fuzz/corpus/t build/fuzz/corpus/t`
  in `scripts/podman.sh`, and the new files committed.
- [ ] **The second broker:** `scripts/check.sh emqx` passes on the
  release commit, as CI's `emqx` job does: the system tests marked
  `emqx` against EMQX, on both MQTT versions. A test new since the last
  release that is about the server's behaviour (connecting, sessions,
  refusals, the access rules) is marked `emqx`, or says why not.
- [ ] **Proofs of concept** whose code the client ships
  (`poc/config-reconciliation`) pass, on each device, as the `poc` step.
- [ ] A bug a test finds is fixed with a test that would have found it,
  and a fuzzer's crash becomes a seed.

**The budgets hold.**

- [ ] MEM-1: `scripts/memory.sh firmware` (on the host) is within 48 KiB
  *with the pool as built*, not only at the pool's peak.
- [ ] `scripts/size.sh`: each line's figure is known, and those that
  moved are explained.

### 2.2 The release commit

- [ ] The version in `include/iotc/iotc.h` (`IOTC_VERSION`), in
  `CMakeLists.txt` (`project()`), and in the examples that show it
  (`api/schemas/register.schema.json`, `api/asyncapi.yaml`,
  `docs/cloud-guide.md`), and the unit test that writes them
  (`tests/unit/test_json_vectors.c`).
- [ ] `CHANGELOG.md`: the Unreleased section becomes the version's, with
  the date and a one-line summary; **Breaking** lists every change an
  integrator must make, each with what to do; the known limits carry
  this release's figures from `scripts/memory.sh` and `scripts/size.sh`;
  the links at the end compare the right tags.
- [ ] The README's status, if it has changed.
- [ ] `scripts/check.sh` passes, every step, after the last change.

### 2.3 After the owner approves

- [ ] Push the commit; wait for CI to pass on it.
- [ ] An annotated tag `vX.Y.Z` on it, pushed; then a GitHub release
  from the tag, with the version's CHANGELOG section as its notes:

   ```sh
   git tag -a v0.1.0 -m "lean-c-iot-client 0.1.0"
   git push origin v0.1.0
   gh release create v0.1.0 --title "lean-c-iot-client 0.1.0" --notes-file notes.md
   ```

The tag goes on the release commit, unless something the release must
carry lands on main before the tag: then, with the owner's approval, the
tag goes on a later commit. Every commit between the release commit and
that one must belong in the release, and what they change that the
CHANGELOG would list goes in the version's section, not Unreleased.
CI must pass on the commit tagged, not only on the release commit.
0.4.0 was tagged that way, on 28f2fd2: the licence came after the
release commit, and a release without it gives nobody the right to use
the code.
