# Evidence-based approval

**Status: accepted by the owner on 2026-12-19,** with the
recommendations of section 10. It covers lean-c-iot-client and
tiny-test-harness. It comes into force phase by phase (section 11);
until a phase is in place, [maintaining.md](maintaining.md) stays the
process for what that phase covers.

## 1. The problem

An AI agent now writes, tests and documents most changes. It works fast,
and it works well enough that reading every line stops being practical.
That is exactly how direction drifts: each change is reasonable, nobody
reads the sum, and months later the project is something nobody decided.

Today the guard is the owner's approval in a chat. It works, but:

- **It leaves no record** outside the conversation. Nothing in git or
  GitHub shows who approved what, or what they saw.
- **It isn't bound to anything.** "Commit and push" approves whatever the
  agent commits next, not a reviewed state.
- **The agent can act alone.** It works with the owner's own GitHub token,
  which is an admin: it could push to main, tag, change the rules. Only
  its instructions stop it.
- **The evidence is prose.** The owner reads the agent's own account of
  its work. The agent decides what to mention.
- **It needs a computer,** or at least a long chat on one.

The aim: the owner decides everything that matters, on a phone, from
evidence the agent can't shape, and does nothing mechanical. **The
approval counts, not the button.** Merging, tagging and publishing follow
from the approval by themselves.

## 2. Principles

1. **An approval is a record, bound to an exact state.** It names the
   commit it approves. A later push makes it void.
2. **Evidence is deterministic first.** Scripts compute what changed; the
   agent's explanation comes second, and a check makes sure it addresses
   every flag the scripts raised. The agent can explain, never omit.
3. **The agent can't judge its own change by its own rules.** The
   evidence for a pull request is computed with the scripts of the base
   branch, not the pull request's. A change to the evidence scripts or the
   gates is itself a flag, and takes effect only once approved.
4. **The agent can't approve, or merge past the rules.** GitHub enforces
   that: the agent works under its own identity, without admin rights,
   and the rules bind the owner's account too. The owner's admin token
   stays within the agent's reach for the rare task that needs it, behind
   a prompt to the owner, and every use of it is logged (section 13).
5. **Drift is measured against intent.** Every change names the approved
   plan it carries out. What it touches beyond that plan is flagged.
6. **A weakened gate is always red.** A test removed or skipped, a
   coverage floor lowered, a warning suppressed, a check taken out of CI:
   each is shown, whatever else the change does.
7. **Every approval leaves the owner with less to read, not more.** One
   card on top says whether there is anything to look at; details fold
   away below it.

## 3. Roles and identities

| Who | Can | Can't |
|---|---|---|
| **Owner** (mmikki) | Approve or ask for changes, on GitHub's mobile app or site. Change the rules. | Nothing is asked of them besides reading and approving. |
| **Agent** (its own GitHub account, Write role) | Push branches, open pull requests, turn on auto-merge, answer review comments, re-run CI, manage issues. With the owner's token, behind a prompt to the owner each time: admin tasks (section 13.3). | Approve, push to main, merge past the rules. Approve or merge with the owner's token: refused by the harness, and by its instructions. |
| **GitHub Actions** | Run the checks, compute the evidence, merge an approved pull request (auto-merge), tag and publish an approved release. | Act on a pull request nobody approved. |

**Why the agent needs its own account:** GitHub doesn't let anyone
approve their own pull request. As long as the agent works as the owner,
the owner can't use GitHub's review, which is the one approval that is
recorded, bound to a commit and enforced. tiny-test-harness's pull
requests today are opened and merged by the same account with no review.

Two ways to give the agent an identity (question A, section 10; the
machine user was chosen):

- **A machine user** (allowed by GitHub's terms, one per person), invited
  as a collaborator with the Write role on both repositories, with a token
  that expires. Simple to set up; `gh` and git use it as they use any
  account. Fine-grained tokens can't be used where the account is only a
  collaborator, which leaves a classic token with the `repo` scope: broad
  in kind, but the account can reach only these two repositories.
- **A GitHub App** installed on both repositories, with contents and pull
  request write permission, minting tokens that last an hour. Safer, more
  setup: the agent needs a small script to get each token.

## 4. The flow of a change

```mermaid
sequenceDiagram
    participant O as Owner (phone)
    participant A as Agent
    participant G as GitHub
    O->>A: approves a plan (in a plan PR or a section)
    A->>G: branch, commits, pull request with "Intent:"
    G->>G: checks; evidence from main's scripts
    G->>O: notification: the card
    O->>G: Approve (or comments)
    G->>G: auto-merge (squash) once approved and green
```

1. **Intent.** A change starts from a plan the owner approved, as today:
   a section of api-design.md, a roadmap item, an issue. Bigger plans
   come as a pull request of their own, approved like any other, so the
   approval is recorded. Each plan says which areas it expects to touch
   (section 6.6).
2. **Work.** The agent works on a branch, runs the checks locally, and
   opens a pull request. Its description begins with `Intent:` and the
   plan's reference, and ends with its explanation (section 7) and the
   judgement calls it made without asking.
3. **Evidence.** A workflow computes the evidence pack for the head commit
   and keeps it as one comment on the pull request, replaced at each
   push, and as the job's summary and a JSON artifact.
4. **Approval.** The agent requests the owner's review, which is what
   notifies them and lists the pull request among the review requests of
   GitHub's mobile app (a pull request by another account shows there
   only so). The owner reads the card and approves, or comments. A comment goes back to the agent, which pushes
   again; the push voids any approval.
5. **Merge.** The agent turned on auto-merge when it opened the pull
   request. GitHub squashes it into main once it is approved and every
   required check is green. Nobody presses merge.

**The ruleset on main** that makes this hold, in both repositories:

- a pull request is required, with one approval;
- a push dismisses an approval, and the last push must be approved by
  someone other than its pusher;
- the required checks include the evidence job;
- squash merges only, linear history, no deletion, no force push;
- no one on the bypass list.

The owner, as admin, can still change the ruleset: that is a human act,
and the next evidence pack shows it (section 6.4).

## 5. The flow of a release

1. **The release pull request.** The agent opens it as today's release
   commit: the version, the CHANGELOG section, the figures. Its evidence
   pack covers the whole release, from the last tag to the pull request's
   head, and adds the direction review (section 6.6) and the trends.
2. **The approval** is the same as for any change, on the same card.
3. **After the merge,** a release workflow on main sees that the version
   changed. It runs every gate, nightly ones included. Only if they pass,
   and only if the merged tree is the tree that was approved, it tags
   `vX.Y.Z`, creates the GitHub release with the CHANGELOG section as its
   notes, and attaches the evidence pack (Markdown and JSON). The release
   then carries a permanent record of what the owner approved.
4. **If a gate fails,** nothing is published. The agent reports, fixes in
   a new pull request, and the release pull request's successor goes
   through approval again.

A tag ruleset lets only the release workflow create `v*` tags. Actions'
own token can't be a ruleset's bypass actor (checked on 2026-12-19: the
bypass list takes roles, teams, users, GitHub Apps and deploy keys), so
the workflow pushes the tag with a deploy key kept as an Actions secret,
or with a GitHub App's token; phase 5 chooses.

One approval per release is the proposal. The alternative, a second
approval after the post-merge gates through a protected environment, is
question B.

## 6. The evidence pack

Computed by scripts, in this order on the phone. Each section has a light:
green (nothing to look at), amber (look), red (decide).

### 6.0 The card

The first screen, and often the only one needed:

```
Intent: api-design 33 (cloud-interop Q7)        risk: normal
Areas: core ▲ reg ▲ tests ▲ docs ▲
🟢 contract   🟢 boundaries   🟡 security   🟢 gates
🟢 verified 14/14 steps        blind spots: 2
Outside the plan: none            AI explanation covers 3/3 flags
```

Risk is computed: **low** (documents and tests only, no gate weakened),
**normal**, **high** (a breaking contract change, a security area, a
gate weakened), **process** (the gates, the evidence scripts, the
workflows, the rulesets). Every tier needs the owner's approval; the
tier tells them how closely to read.

### 6.1 The change map

- **A Mermaid diagram of the areas** the change touches, and of new or
  removed edges between them (section 6.3). Small: areas, not files.
- **A churn table per area:** files, lines added and removed, and markers
  for what is sensitive: identity and TLS, stored formats, configuration,
  the contract, CI and process.
- **The area map is a file in each repository,** paths to areas. A path
  in no area is itself a flag.

| | lean-c-iot-client | tiny-test-harness |
|---|---|---|
| Areas | core, each module (reg, recon, fwd), PAL Linux, PAL FreeRTOS, TLS and identity, reference app, firmware, tests by kind, docs, contract (`api/`), scripts, pins and patches | each module group (mqtt, proxy, pki, pkcs11, tpm, journal, reports, plugin, device and logs), examples, tests, docs, packaging |

### 6.2 The contract delta

The public API as each [maintaining.md](maintaining.md) defines it,
extracted and compared, old against new. Each item: added, changed or
removed, and breaking or not.

| lean-c-iot-client | tiny-test-harness |
|---|---|
| `include/iotc/`: functions, types, struct fields and sizes, enums, macros, from clang's AST | The Python API: `griffe check` reports breaking changes |
| `iotc_config.h`'s settings and their defaults (a default may change; it is listed) | The journal schema version and its record vocabulary |
| The AsyncAPI documents and their schemas: properties, required, enums, types | The pytest plugin: fixtures, options, environment variables |
| The log events and the compact log's numbers | The command-line tools' arguments |
| The forwarder's local file schema; the stored record formats | |

**A breaking item with no "Breaking" entry in the CHANGELOG fails the
check,** as does a schema change with no example that uses it.

### 6.3 The boundary delta

- **Which areas reach which:** the include graph (C) or import graph
  (Python), between areas. A new edge is amber; one that crosses a layer
  rule (the core reaching into a PAL's internals, a module bypassing the
  module interface) is red.
- **New outside dependencies:** pins and patches in `scripts/fetch.sh`,
  packages in `pyproject.toml`, container images, GitHub actions.
- **New ways in or out:** environment variables read, build options and
  presets, files the code writes, ports, subprocesses, network endpoints
  in tests.

### 6.4 The security delta

- **Sensitive areas touched**, by the area map: TLS and its verification,
  identity and PKCS#11, everything that parses what the network sends
  (MQTT, JSON, CBOR), the licence verifier, the cloud guide's policies
  (CLOUD-7), the requirements marked SEC.
- **A parser changed but its fuzz target not run** long enough: red.
- **Known vulnerabilities** in pinned versions: OSV for the Python
  dependencies; the advisories of coreMQTT and Mbed TLS (SECURITY.md
  lists them) for the C pins.
- **A secret scanner** (gitleaks) over the diff.
- **The workflows' own risk:** wider token permissions, an action not
  pinned by commit, a new trigger such as `pull_request_target`.
- **The gate log** (principle 6): tests removed, skipped or marked to
  fail; coverage floors lowered; suppressions added (cppcheck, clang-tidy,
  `noqa`, `type: ignore`); sanitizer or warning flags removed; steps
  removed from `check.sh` or CI; a ruleset or setting changed.

### 6.5 Verification and blind spots

- **The gates:** each step of `check.sh` (and the harness's own), its
  result and its log.
- **Changed lines no test runs,** from the coverage data, listed by file.
- **What CI can't test,** a list kept in each repository and shown when a
  change touches its area: real hardware (TEST-3), AWS IoT Core
  (milestone 3), a real TPM or secure element, timing on a device.
- **Known flakes** in what ran, with their history.
- **Confidence and blind spots:** the deterministic part above, then the
  agent's own: what it couldn't check, what it assumed.

### 6.6 Direction (the drift review)

The section that keeps the owner aware of where the project goes. Short
for a change; full for a release.

- **Intent trace:** each commit's plan. Commits with none are listed.
- **Outside the plan:** the areas touched that the plan didn't name.
- **Requirements:** status changes, changed text, new requirements, and
  requirements whose evidence tests changed.
- **Decisions:** owner decisions recorded since the last release, so a
  decision can't be reinterpreted quietly.
- **Trends, at a release:** code size against MEM-1 and MEM-2, tests,
  coverage, open questions, lines per area, dependencies, across the last
  releases. MEM-2's growth release by release is the kind of drift this
  is for.
- **The open list:** what was added to it and what was closed.

## 7. The agent's explanation

- **Written by the agent that made the change,** in the pull request's
  description, under its own heading, marked as the agent's. Not by an
  AI call in CI: that needs no API key in CI, costs nothing more, and the
  author answers for it.
- **It must name every amber and red flag** by its ID and say why. A check
  fails the pull request if one is missing. It may not argue a flag away;
  only the owner decides.
- **It lists the judgement calls** the agent made without asking.
- **A second opinion,** for high and process tiers: an independent review
  in a fresh session (`/code-review`), its findings added to the pack. An
  author explaining its own work tends to defend it.

## 8. Keeping the approvals meaningful

Fast agents produce many pull requests, and the real failure mode is the
owner approving without reading. Against it:

- **Risk tiers** (6.0) say where to look.
- **A limit on open pull requests** (say three): the agent waits rather
  than piling up work, so nothing ships faster than the owner reads.
- **Small steps,** one plan section each, as today.
- **A digest** once a week, as an issue: what merged, the direction
  section across those changes, and anything amber the owner approved.

## 9. Shared and per project

The machinery is the same in both repositories: the card, the flags, the
explanation check, the workflows. What differs is a small adapter per
project: the area map, the contract extractors, the layer rules, the
sensitive areas, the list of what CI can't test.

The proposal: the shared part lives in one place and each repository
**copies it, pinned to a version,** rather than calling another
repository's workflow at run time, which would make each repository's
gate depend on code outside it (question C).

## 10. Decisions

**Decided by the owner on 2026-12-19:** the recommendation of each, A
to D.


- **A. The agent's identity:** a machine user (simpler) or a GitHub App
  (short-lived tokens, more setup)? **Decided:** the machine user to
  start, the App if it proves worth it.
- **B. One approval per release, or two?** One: the release pull request
  is approved, and the release follows if every gate passes. Two: a
  second approval after the post-merge gates, through a protected
  environment. **Decided:** one; a failed gate already stops it.
- **C. Where the shared part lives:** in tiny-test-harness, in this
  repository, or in a third, small repository? **Decided:** a third, as
  neither project should carry the other's process.
- **D. Red items: approve, or approve and acknowledge?** The approval
  could have to name the red items ("ack S2, G1"), so none passes
  unread. **Decided:** only for the process tier.

## 11. Rollout

1. **Identities and rules:** the agent's account, the rulesets on main,
   auto-merge allowed. lean-c-iot-client moves from commits on main to
   pull requests, as tiny-test-harness already works.
2. **A first pack on tiny-test-harness:** the card, the churn table, the
   intent check, verification. Check on the owner's phone how GitHub's
   mobile app shows it: Mermaid, folded sections and tables may not render
   there as on the site (unverified).
3. **The contract delta and the gate log,** in both.
4. **The boundary and security deltas.**
5. **Release automation and the trends,** first on a patch release.

Each phase is a plan of its own, approved before it is built.

## 12. What it doesn't solve

- **A compromised owner account** approves anything. Two-factor
  authentication with a security key is the guard.
- **The owner's token within the agent's reach** could approve a pull
  request as the owner. Only the harness's rules and the agent's
  instructions stop it, and only the logs would show it (section 13.1).
  The owner accepted that on 2026-12-19, for the admin tasks it keeps
  possible.
- **The evidence reports what scripts can see.** A change that does the
  wrong thing within the plan, in the right area, with tests, passes
  every light. Only reading catches it: the explanation and the second
  opinion help, the tiers say where to read.
- **The agent still writes the plans** it later carries out. The plan's
  approval is where direction is set; it deserves the closest reading.

## 13. Phase 1: identities and rules

The plan of rollout phase 1, for the owner's approval.

### 13.1 Option 2: the agent's account, the owner's token behind a prompt

**Decided by the owner on 2026-12-19,** among four options:

1. One identity, as today: approval in chat, on instructions and logs
   alone. Nothing could show the owner approved.
2. **The agent's account by default, the owner's token behind a prompt
   (chosen).**
3. The agent's account only, the owner's credentials off the machine: the
   owner would do each admin task by hand in a browser.
4. The agent in a container with only its own token: setup, editor
   friction, and the owner runs the admin commands.

A second account of the owner's own, for approving on the phone, is not
an option: GitHub's terms allow one free account per person, besides a
machine account that only runs a machine.

What separates the agent from the owner in option 2:

- **The approval:** the owner approves on the phone, as themselves; the
  agent's pull requests are its own account's, so the review is the
  owner's and GitHub enforces it.
- **The rules bind everyone:** with nobody on the bypass list, the
  owner's token and SSH key can't push to main or merge without an
  approval either. Getting past them means changing a ruleset.
- **The owner's token is apart:** in a `gh` configuration of its own,
  used only through a wrapper, `gh-owner`. Claude Code asks the owner
  before each use, showing the command; its rules refuse approving and
  merging with it outright.
- **The owner's token is kept in a file,** not the system keyring: `gh`
  keys its keyring entries by host and account, not by configuration, so
  any process of the same Linux user reads them, and no rule can name
  them. A file has a path the rules can name.
- **Every use is visible:** the wrapper logs each, the weekly digest
  lists them, and Claude Code's transcripts hold them too.
- **A changed rule is noticed:** a scheduled workflow compares the
  rulesets and settings with a file in the repository, and opens an issue
  when they differ, which reaches the owner's phone.

What it leaves to trust: the harness's rules match commands by their
text, so they stop mistakes, not an agent determined to get round them
(Claude Code's own documentation says so: the same program run another
way isn't matched); the agent's instructions stop that. Claude Code's
sandbox could make it a limit of the operating system, the owner's file
unreadable to every command but `gh-owner`; not verified, and kept for
later if the rules prove too weak. The owner accepted it, as the agent
keeps every admin task within reach.

The cost: day-to-day work runs under the agent's account, as before. An
admin task, rare (making a repository public, turning on vulnerability
reporting, a ruleset), waits for one confirmation. Claude Code's Remote Control forwards permission
prompts to the Claude app, with a push notification if "Push when
actions required" is on, by its documentation; to be tried before
relying on it.

### 13.2 What only the owner can do

1. **Create the machine user,** say `mmikki-agent`, with its own email
   (a `+agent` address works), two-factor authentication, and a profile
   that says it is an AI agent operated by mmikki.
2. **Invite it** to both repositories with the Write role; the agent
   accepts with its token.
3. **Make its token:** a classic token with the `repo` and `workflow`
   scopes, expiring in 90 days, with a calendar reminder. A fine-grained
   token can't be used where its account is only a collaborator (GitHub's
   documentation lists it among their limits). The classic token's scopes
   are broad in kind, but the account reaches only these two
   repositories.
4. **Move their own login,** in this order, as `gh auth logout` deletes
   the account's keyring entry for every configuration:
    1. `gh auth logout` in the default configuration, which removes the
       owner's token from the keyring;
    2. `GH_CONFIG_DIR=~/.config/gh-owner gh auth login --insecure-storage`,
       signed in on the phone or in a browser, so the token is kept in
       that directory's `hosts.yml`, readable by the Linux user only;
    3. `gh auth login --with-token` with the agent's token, in the
       default configuration.
5. **A security key** as their second factor, if not already
   (section 12).

### 13.3 What the agent sets up

**On the machine,** shown to the owner before it takes effect:

- **The wrapper** `~/.local/bin/gh-owner`: runs `gh` with the owner's
  configuration, and appends the time and the command to
  `~/.local/state/gh-owner.log`.
- **Claude Code's rules,** in the user's settings, as they apply to both
  repositories:
    - ask before: `gh-owner`;
    - refuse: `gh-owner pr review`, `gh-owner pr merge`, and approving
      with `gh-owner api` (`Bash(gh-owner api *reviews*)`); reading or
      changing the owner's configuration (`Read(~/.config/gh-owner/**)`,
      which also covers `cat` and the like), the wrapper, its log, and
      the settings themselves (`Edit(~/.claude/settings.json)`, though
      Claude Code already asks before writing under `.claude`).
    - a hook before each command, which refuses any that names the
      owner's configuration or sets `GH_CONFIG_DIR`, however written:
      the patterns match a command's start and words, the hook its whole
      text. It fails closed.
- **git over HTTPS** with the agent's token (`gh auth setup-git`), in
  both clones, so the agent's pushes are its own account's: GitHub would
  not let the owner approve a push made with the owner's SSH key.
- **The agent's memory:** it pushes branches and opens pull requests, no
  longer pushes to main; admin tasks go through `gh-owner`.

**With `gh-owner`,** the first uses of it, each confirmed:

- **Settings, both repositories:** auto-merge allowed; squash merges
  only, with the pull request's title and description as the message;
  branches deleted after merge.
- **A ruleset on main, both repositories,** replacing tiny-test-harness's
  "Protect main": a pull request with one approval; approvals dismissed
  by a push; the last push approved by someone other than its pusher;
  conversations resolved; squash only; linear history; no deletion, no
  force push; no bypass. Required checks: lean-c-iot-client's `check`
  and `emqx`; tiny-test-harness's seven present ones.

**In pull requests,** the first ones under the new rules, approved on
the phone:

- **The watcher:** a scheduled workflow and the expected rules and
  settings, in each repository. Checked on 2026-12-19: a public
  repository's rulesets can be read by anyone, without their bypass
  lists; the merge settings need a token with contents write, which
  Actions' own token can have. Whether that token also sees the bypass
  lists is tried when the watcher is built; if not, the watcher shows
  them as unknown, and an empty list is checked by the owner once.
- **The written rules:** `CONTRIBUTING.md` and maintaining.md, in both,
  say how a change and a release go now; each pull request begins with
  `Intent:`; at most three are open at a time. This repository gets a
  `CLAUDE.md` with them, so every session follows them.

The evidence job, the tag ruleset and the release workflow come in later
phases. Until then, a pull request's description and CI are the
evidence, and the agent tags an approved release as maintaining.md says.

### 13.4 Done when

- A pull request by the machine user, approved by the owner on the
  phone, merges by itself.
- The same pull request, unapproved, or pushed to after its approval,
  doesn't.
- A push to main is refused, by the agent's account and by the owner's.
- `gh-owner` asks before it runs, and logs; `gh-owner pr review` is
  refused.
- A changed setting makes the watcher open an issue.

### 13.5 The test, on 2026-12-19

Done on this plan's own pull request, lean-c-iot-client #1:

- **Settings and rulesets** applied through `gh-owner`, each after the
  owner's confirmation; tiny-test-harness's ruleset was updated in place,
  so its main was never unprotected.
- **A push to main by the agent's account was refused:** "Changes must be
  made through a pull request". Not tried with the owner's account: the
  ruleset has no bypass, so it binds the same way.
- **The agent's account can't change a ruleset:** writing the same
  ruleset back answered 404.
- **`gh-owner`** logged its uses, and the hook refused `gh-owner auth`.
- **The owner's approval didn't count while the owner was the last
  pusher:** the branch had been pushed with the owner's SSH key, before
  the clones moved to the agent's token, and GitHub kept the pull
  request at "review required" with the owner's approval on it. The rule
  that the last push be approved by someone else works as planned.
- **The rest,** after the agent's push of this section: the push
  dismisses the approval; unapproved, the pull request waits; approved
  on the phone, it merges by itself. Its merging is the last item.
- **The watcher** comes in a pull request of its own, with its test.

What the test changed:

- **The agent requests the owner's review** on each pull request
  (section 4): without it, GitHub's Android app didn't list the pull
  request. `gh pr edit --add-reviewer` needs the `read:org` scope, which
  the agent's token leaves out, so the agent uses the REST API.
- **A deny rule was too broad:** `Bash(gh-owner api *merge*)` refused
  setting `allow_auto_merge`. The owner narrowed it, and its pair, to
  `pulls/*/merge` and `pulls/*/reviews`; the hook already covers both.
- **The hook reads all of a command's text,** a heredoc's included: a
  pull request's description that mentioned the owner's login was
  refused. The agent writes such text to a file instead; the hook stays
  as strict.
- **Found on the way, not caused by this change:** two system tests
  failed in CI, `test_a_clean_stop_sends_no_will` on EMQX and
  `test_sigterm_disconnects_and_exits_cleanly` on Mosquitto: the device
  logged its DISCONNECT sent, but the server never had it, and EMQX
  published the will. The cause was in tiny-test-harness, not the client:
  when the server was still sending to the device as it closed, writing
  to the device failed, and the harness's proxies closed both sides at
  once, dropping the device's last bytes unread (58 of them missing in
  the failing run's count). A script through the real `TcpProxy` lost
  them 29 times in 300. Fixed in tiny-test-harness 0.10.1 (its #28), the
  first change and release made under this process; the Containerfile
  uses it. It was most likely the flake of 0.4.0's release (api-design.md,
  section 32.12).
