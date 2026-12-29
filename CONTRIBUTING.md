# Contributing

Thank you for your interest. This is a hobby project, maintained on a
best-effort basis: there is no release schedule, and replies to issues and
pull requests may take a while.

New to the code? The README's table of documents says what each holds;
[docs/architecture.md](docs/architecture.md) and
[docs/api-design.md](docs/api-design.md) are the place to start.

## Running the checks

Everything runs in a container; the only requirement is
[Podman](https://podman.io/docs/installation). `scripts/check.sh` runs what
CI runs, and the README's "Building and checking" lists its steps:

```sh
scripts/check.sh changed      # the steps your change can affect the most
scripts/check.sh              # every default step
scripts/check.sh emqx         # the system tests against EMQX, as CI's emqx job
scripts/check.sh unit system  # any steps you name
```

Each step's output is kept in `build/check-<step>.log`.

## Pull requests

Every change reaches `main` through a pull request; nobody pushes to it,
the owner included.

- **Keep each pull request to one change,** with its tests, and update
  the documents it affects. A change to what the device sends or accepts
  changes `api/` too.
- **Begin the description with `Intent:`**: one line on what the change
  is for, and the plan, issue or section it comes from; and `Areas:`, the
  areas of [.github/evidence.toml](.github/evidence.toml) that it touches.
  Then what changed, how you checked it, and any judgement call you made
  without asking.
- **Read the evidence pack,** a comment that a script writes on each pull
  request: what the change touches, and what it weakens. Explain each of its
  flags by its ID under `## Explanation`
  ([how](https://github.com/mmikki/dev-process/blob/main/evidence/README.md)).
- **CI must pass**: the jobs `check`, `clang`, `system`, `device`, `linux`,
  `emqx`, `sanitizers`, `arm64` and `arm64-tpm`, and the evidence pack's `evidence`.
- **The owner approves it,** after its last push; a push after the
  approval voids it. Once approved and green, GitHub merges it as one
  squashed commit, with the pull request's title and description as its
  message: write them for the history.

The process, and why it is built this way, is in
[dev-process](https://github.com/mmikki/dev-process/blob/main/docs/release-process.md),
shared with the related projects; [docs/maintaining.md](docs/maintaining.md)
says how a release of this project is made.

## AI-assisted contributions

Most changes here are made by the owner's AI agent, under its own account,
`mmikki-agent`, and approved by the owner. Other AI-assisted contributions
are welcome on the same terms as any other:

- **You are responsible for every line.** Review and understand it, run
  the checks, and be ready to explain it.
- **Say so in the pull request,** and keep any co-author lines in the
  commits.

## Reporting problems

Report bugs and ideas as GitHub issues. Report security problems
privately, as [SECURITY.md](SECURITY.md) describes, not in public issues.

By contributing, you agree that your contribution is licensed under the
project's licence, Apache-2.0 ([LICENSE](LICENSE)).
