# Working in lean-c-iot-client

The rules every project shares are in dev-process's
`docs/agent-rules.md`, imported here from a clone beside this one
(`git clone https://github.com/mmikki/dev-process ../dev-process` if it
is missing):

@../dev-process/docs/agent-rules.md

How a change and a release go in this project: docs/maintaining.md,
sections 2 and 3.

## This repository

- **Its checks:** `scripts/check.sh` runs on the host and starts the
  container itself; never run two at once. While working, run
  `scripts/check.sh changed`: CI is the full gate. CI runs its default steps
  as the jobs `check`, `clang`, `system`, `device` and `linux`, at the same
  time, beside the jobs `emqx` and `sanitizers` (`scripts/check.sh sanitizers`),
  and `arm64` and `arm64-tpm`, which repeat some steps on 64-bit Arm. `scripts/podman.sh` runs a
  command in the container, with the repository at `/work`; temporary
  files go under `build/`.
- **Never commit** `.vscode/`, `crash-*` files, or
  `docs/config-reconciliation-answers.md`.
- **The configuration models:** the reconciled model is the default;
  the simple model is for teaching only.
