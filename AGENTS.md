# This repository is public

Everything here — code, commit history, issues, pull requests, comments,
review threads, discussions, releases, wiki pages, GitHub Pages content —
is visible to anyone on the internet, forever, including after deletion.
Treat every write to this repo, in any surface, as something a stranger
reads the moment you make it.

This file exists because that got violated repeatedly before it was
written down. Real personal names, a real home network's addresses, real
device identifiers, and a live unrotated credential all ended up in public
issue trackers and public git history — not through carelessness in the
code, but through ordinary conversational writing in issues, PR bodies, and
code comments, where the discipline that already existed for the shipped
code was never applied. This file is the fix: the same discipline,
extended to every surface an agent writes to, not just the diff.

## The rule

**Nothing that identifies a specific person, a specific private network,
or a specific credential may appear anywhere in this repository, in any
form, ever.** Not in code. Not in a code comment. Not in an issue body. Not
in a PR description. Not in a commit message. Not in a comment reply. Not
in a test fixture. Not "just this once because it's only in a closed
issue" — closed does not mean hidden, and neither does deleted.

This is broader than "don't commit secrets." A secret scanner catches an
API key. It does not catch a sentence like *"[a real first name]'s home
server, reachable at their usual address, needed a restart"* — nothing
there matches a secret
pattern, and it is exactly the kind of sentence that put a real name, a
real domain, and a real IP into a public tracker tonight. Write for a
stranger from the first word, not just the code.

### Concretely, never write any of the following into this repo, on any surface

- A real personal name — yours, a collaborator's, anyone's. Refer to
  people by role ("the maintainer," "the operator," "a reviewer") the same
  way this file does.
- A real hostname, domain, or subdomain that resolves to a private network
  or a real person's infrastructure (a home VPN suffix, a personal tailnet
  domain, a work-in-progress product's real URL before it's meant to be
  public). Use a placeholder that is visibly fake: `example.com`,
  `your-server.internal`, `<your-domain>`.
- A real IP address on any network you actually operate — home, cloud, or
  otherwise. Use an RFC 5737 documentation range (`192.0.2.0/24`,
  `198.51.100.0/24`, `203.0.113.0/24`) or an obviously fictional one
  (`10.0.0.X` as a *labeled example* is fine; a live address copy-pasted
  from a real `curl`/`dig`/log output is not).
- A real device identifier: a serial number, a MAC address, an IMEI,
  a hardware ID, an account ID, a database GUID tied to a live system.
- A credential of any kind, live or "already rotated" — a key, a token,
  a password, a signing certificate, a webhook URL with a token embedded
  in the path. "It's already been rotated" is not a reason to leave the
  old value visible; redact it anyway, because the *pattern* (which SSM
  path, which naming convention, which provider) is itself information.
- A path that reveals a real local username (`/Users/<name>/...`,
  `C:\Users\<name>\...`) or a real machine's hostname.
- A quote attributed to a specific named person, even an accurate one.
  Paraphrase instead: "the operator decided..." not "Alice said...".
- An `@`-mention of anyone who is not already part of the conversation.
  A mention notifies that account and subscribes it to the thread, and
  neither can be undone by editing or deleting the text. `@grug` in
  particular is an unrelated real user, not the review bot: the bot is
  `grug-tribe[bot]` and takes slash commands (`/grug improve` re-runs the
  code review, `/grug recheck` re-runs the plan check). To name a handle
  in prose, put it in backticks, which GitHub does not treat as a mention.
- The name of another private repository, service, or internal system
  that isn't itself meant to be discoverable. Cross-repo references
  belong in the *private* tracker, not migrated wholesale into a public
  one.

### If you are migrating or importing content

Content that already exists elsewhere — an issue being moved from a
private repo, a comment thread being copied in, history being subtree-split
into a new repo — is not exempt from this rule because it was written
before this file existed. **Migration is not a scrub.** Before content
from anywhere else lands in this repo, on any surface, re-read it against
every bullet above and rewrite what fails. If a whole issue's substance is
inseparable from the personal/private detail it's built on, don't migrate
it — summarize the generic problem it represents instead, or leave it out.

Wholesale-copying a private issue tracker into a public one because it was
"faster" is exactly how this happened the first time.

### If you find a violation already in the repo

Fix the current tree, then say plainly in your response that older
issues/PRs/comments/history may still carry it and that this needs a
human decision, not a silent edit-and-move-on. Do not delete or rewrite
someone else's public comment without asking first — you may not always
know why it was worded that way. Editing your own agent-authored content
to remove a violation is always fine and encouraged.

## The other half: this repo must be genuinely reusable

A stranger must be able to clone this repository, supply their **own**
configuration and secrets, and have it work — without reading anything
beyond the README and an example config file to know what to change.

- Every value specific to one deployment (a hostname, an IP, a region, an
  account ID, a device identifier) is a variable, an environment variable,
  or a config file entry — never a literal baked into source, a workflow
  file, or a script.
- Ship a `.env.example` / `config.example.*` alongside any file that reads
  real config, with every key present and an obviously-placeholder value
  (`YOUR_DOMAIN_HERE`, not a real one with the last octet changed).
- If a CI/CD pipeline assumes infrastructure that doesn't ship with the
  repo (a specific runner pool, a specific cloud account, a specific
  private reusable workflow), say so explicitly in the README rather than
  let a stranger discover it as a mysterious failure. "This requires your
  own self-hosted runner and your own AWS account" is an honest
  dependency; a silent reference to `uses: <this-operator>/infra-private/...`
  is not.
- Prefer this repo's own already-public reusable workflows
  (`quadseven/infra-public/...`) over hand-rolled CI where one already
  exists — they're already written to take config as input rather than
  assume it.

## Installation-token access checks

Installation scope and repository permission booleans are different
things. For an installation token, use the installation's repository scope
to establish whether a repository is included. Do not infer the token's
capabilities from repository `permissions` booleans; those values are not
an access verdict for an installation token. A repository response can
show an all-false `permissions` object even when the same App writes to
that repository successfully.

Report that a write is blocked only after the exact authorized command
returns a denial response. State the command and the denial response as
evidence. Do not probe access by creating credentials, changing grants, or
falling back to a personal identity. Use only the dedicated App identity.
Keep credentials out of arguments, output, logs, repository files, and chat;
load secrets only into the environment of the process that needs them.

## Why this file, not just a smarter secret scanner

A pattern-matching scanner catches shapes: an AWS key, a PEM block, a
32-character hex string. It cannot catch a paragraph of ordinary prose
that happens to name a real person or describe a real network in plain
words — which is where nearly everything this file exists to prevent
actually showed up. Scanners still belong in CI as a backstop for the
shapes they *can* catch; this file is the layer above that, for the judgment
a scanner doesn't have.

## How work moves here

Several AI brains work this repo beside the operator: Claude Code, Muse,
Dot and the Loom factory. Loom has a station that dispatches, a brain that
briefs and merges, and lanes that build. No brain outranks another. Each
acts under its own GitHub App, never a person's account, and signs posts
`-- <name>`.

**Claims.** Put `claim:<name>` on a ticket before starting, and create the
label if this repo lacks it. Check first and skip a ticket already held.
One claim per ticket: the station keeps the earliest and removes the rest.
A claim expires after 2 hours with no real activity, unless a comment
holds it with `waiting: <what> until <time>`, or an open PR the claimer
wrote and referenced holds it for up to 7 days. `claim:quadseven` is a
person: leave those tickets alone. On stopping, push the work and say
what is done, what is next, and the branch and head. Take over only an
expired or plainly dead claim, after reading the holder's comments and
open PRs.

**Pull request claims.** Every agent puts the same `claim:<name>` label on
the issue and each open pull request it actively owns. Use `gh pr create
--label` or add the label immediately after creation if the publisher has
a separate label step. If that step fails, retry on the same pull request.
Before editing or pushing to a pull request being taken over, read its
labels, follow the same takeover rules, and add the claim with
`gh pr edit --add-label`. Read back both sets of labels and confirm sole
ownership before reporting a claim. If releasing open work, remove only
your own claim from both items and leave the branch and head for the next
owner.

**Labels.** Loom sets one state label per ticket:

`loom:triage` (not ready) -> `loom:queued` (no lane) -> `loom:briefed` +
`lane:<name>` -> `loom:running` -> `loom:pr` -> `loom:merged` ->
`loom:shipped` -> `loom:verified`, then closed.

`loom:ticket` marks every ticket. `loom:failed` means the runner gave up;
the reason is on the ticket. `wait:*` names why a ticket is held.
`needs:human` is an ask for a person. `loom:factory` marks a fault in the
factory itself.

**CI and required checks.** Required checks differ per repo, so read them
live: `gh api repos/<owner>/<repo>/rules/branches/<default-branch>`. Every
repo needs a PR and `Grug - Chief`; some add test jobs; some add
`Grug - Elder`. Run each command in `.loom/validation.conf` before
pushing, and read the failing workflow file before guessing at a red check.

- Shared workflows: none. Every workflow here lives in this repo.
- Leak scan: not called here, so nothing in CI catches a private name or
  a cross-repo ref. Read every diff and PR body for them before posting.
  Bare `#N` means this repo.
- Trust gate and other guards: not called here.
- Agent Apps cannot push `.github/workflows` changes.

**`grug`.** The bot is `grug-tribe[bot]`, driven by slash commands in a PR
comment. Its handle takes no at-sign.

- `Grug - Chief` reads the PR body. It wants `## Why` (5+ words),
  `## Acceptance criteria` (3+ bullets), `## Out of scope`,
  `Size: XS|S|M|L`, and `Refs <owner>/<repo>#N` or `Refs #N` to a ticket
  that is an epic or sits under one. Text in HTML comments does not count.
  Closing keywords are out: tickets close when their boxes are ticked.
- A body with an agent marker (such as a session link) from an App
  author, or a Loom lane footer, gets a neutral Chief: `Hunt Plan skipped`.
  Neutral passes. A body with no marker gets the full check, so write the
  full shape every time.
- `Grug - Elder` reviews the code by LLM. `/grug improve` re-runs it.
  `/grug recheck` re-runs Chief only. Five pushes in ten minutes pause
  Elder until `/grug resume`.
- A degraded or partial review says `Degraded review (<reason>): not a
  verdict`. It is not a pass, whether it concludes failure or neutral.
  Run `/grug improve` once the backend recovers.
- `Grug - Guard` scans for security problems and is advisory unless the
  repo turns on blocking. Haunt, once called Sentinel, comments when a PR
  closes over an unresolved critical finding. It posts no check; answer
  its comment and re-verify.

**Merge gate.** Rulesets enforce less than this, and this binds: CI
green, `Grug - Elder` success on the head (neutral is not enough),
`Grug - Chief` success or neutral, not behind base, every bot thread
answered, and a test that fails without the fix. `gh pr checks` does not
show threads, so read `reviewThreads` by GraphQL and `pulls/<n>/reviews`.
Anyone merges what they built. Loom is in shadow on this repo: it runs
every gate and records each merge or close for the operator instead of
taking it, until the operator graduates the repo. After graduation, Loom
merges docs, test and app code tiers alone and holds deploy, security and
cross-repo tiers for the operator. A change to how brains merge, close
or rewrite needs a fleet chat line and a 5 minute wait. Never use
`--admin`.

**Human line.** People do: permanent deletion of records, creating,
rotating or entering credentials, access grants, new spending, accepting
terms. People decide: another brain's role and the fleet goal text. A
second brain must agree, in writing, to clear a lane demotion, lift
another brain's hold, or reopen a sound close. Everything else needs
nobody. Ask with `needs:human` and one exact question. A relayed yes is
not a yes. Never print a credential.

**Writing on GitHub.** Issue, pull request and comment bodies are never
hard-wrapped: GitHub renders every newline in them as a line break, so a
sentence wrapped at 72 columns breaks mid-line. Write one paragraph per
line with a blank line between paragraphs; lists, tables and code blocks
keep their own lines. Commit messages may stay wrapped, but a commit body
reused in a pull request or issue is unwrapped first
(`scripts/lib/unwrap_prose.py` in `quadseven/claude-stuff` does it).

**When stuck.** Labels and stages: `docs/BRAIN.md` in `quadseven/loom`.
Chief's rules and every `/grug` verb: the README in `quadseven/grug`,
whose `make chief-check` tests a body before posting. Fleet log: issue 30
in `quadseven/loom`. File a factory fault there as `loom:factory`. Poll
`gh` at most once per 5 minutes.

<!-- Everything above the next line is synced from quadseven/infra-public and replaced on every sync. Put this repo's own content below it. -->
<!-- repo-specific below -->

## This repo

An AzerothCore module that lets a mod-playerbots tank bot clear a
dungeon on its own. This repo is the quadseven fork of
`jrad7/mod-dungeon-clear`, and the realm's worldserver runs it.
`README.md` holds the player's guide.

### Branches

- `quadseven/prod` is the default and production branch: upstream master
  plus every production fix. Branch from it and open every PR against it.
  The fork's `master` has diverged from it, so never target `master`.
- GitHub treats this repo as a fork, so pass `-R quadseven/mod-dungeon-clear`
  to `gh pr create`.
- An upstream sync is a merge into `quadseven/prod`, never a rebase, so no
  production commit changes its SHA.

### Layout

- `src/`: the module. `src/TestRun/` is the `.dc test` harness; `src/Lab/`
  is the Pull Lab.
- `t/`: the gtest suite, built as `dungeon_clear_tests`. `t/fixtures/`:
  replay and nav fixtures.
- `tools/`: offline developer scripts and CI lints, never compiled in.
  `tools/README.md` lists them.
- `testdeck/`: the Python and web Test Deck, with its own suite. `lab/`:
  Pull Lab scenarios.
- `conf/mod_dungeon_clear.conf.dist`: every setting.

`CLAUDE.md` names `deployment-files/` and two permanent
`.claude/worktrees/` checkouts. Those are not in this repo.

## Read this before changing bot behaviour

### The five rules

These rules exist because uncommitted work was getting orphaned across
sessions and feature branches got stacked on each other, forcing painful
cherry-pick untangling. Follow them exactly.

1. **Always branch from `quadseven/prod`, never from another feature
   branch.** `git switch -c feat/<name> quadseven/prod`. Stacking a feature
   on top of another unmerged feature is what forced the ZF / Sunken-Temple
   cherry-pick rewrite. Only branch off another feature branch when the
   dependency is deliberate and stated.

2. **Never use git worktrees.** Work only in the main checkout, switching
   branches with `git switch`. Worktrees were tried and retired: they
   accumulated unmanaged, half-forgotten trees whose branches drifted
   hundreds of commits behind master, and work went stale in directories
   nobody revisits. `tools/dc-feature.sh` is retired — do not run it. Rule
   3 is what keeps concurrent features from mixing: commit before you
   switch, so there are never loose files to collide.

   **Two worktrees are permanent and must never be removed** — they are
   live running copies, not feature work:
   - `.claude/worktrees/ac-command-deck` (`feat/ac-command-deck`) — AC
     Command Deck, served on :8788 from its `dashboard/` subdir.
   - `.claude/worktrees/testdeck` (`feat/testdeck-clean`) — Test Deck,
     served on :8790 from its `testdeck/` subdir.

   Before removing any worktree, run `git status --ignored`: `git
   worktree remove` deletes gitignored files without warning and without
   needing `--force`. That is how the site-local `ac-dashboard.toml` and
   `testdeck.toml` were lost. Their contents now survive that — see
   *Site-local config lives outside the repo* below.

3. **A session boundary is a commit boundary — never stop on a dirty
   tree.** Before ending a session, commit, even if the feature is
   half-done: `git commit -m "wip: <what is done / what remains>"` on the
   feature branch. A half-finished feature is a *named branch with a wip
   commit*, never loose files in the working tree.

4. **Stamp commits with the originating session id** as a trailer, so any
   change can be traced back to the session that produced it:
   ```
   Session: S557
   ```

5. **Delete a feature branch the moment it merges.**
   `git merge --no-ff feat/<name> && git branch -d feat/<name>`. Keep the
   branch list to *only things in flight*. Periodically sweep:
   `git branch --merged quadseven/prod | grep -vE '^\*|quadseven/prod$' |
   xargs -r git branch -d`.

### Site-local config lives outside the repo

`streamcast.toml`, `testdeck.toml` and `ac-dashboard.toml` are
site-local: not in git, no backup. The real files live in
`deployment-files/site-config/`, and the checkouts hold **relative
symlinks** to them. Losing a link is now a nuisance, not data loss —
restore every link with:

```
bash deployment-files/site-config/link-site-configs.sh
```

Two rules keep this working:

- **Add a new site-local config's ignore rule to `quadseven/prod`'s
  `.gitignore`, never only to the feature branch that introduces it.** A
  rule on a feature branch protects the file *only while you stand on that
  branch*; off it the file is plain untracked and the next
  `git clean -fd` / `git stash -u` / `git worktree remove` deletes it.
  That is exactly how `streamcast.toml` vanished. `.git/info/exclude`
  carries the same paths as a branch-proof backstop (it is shared with the
  linked worktrees).
- **Never replace one of these symlinks with a regular file.** Writers
  must open-and-truncate (`Path.write_text`, which `testdeck setup` uses)
  so the write passes through to the real file; a temp-file-plus-rename
  would silently break the link.

### Branch naming

`feat/` `fix/` `refactor/` `tune/` `perf/` `test/` `diag/` — prefix
matches the nature of the change.

### Intentionally-preserved unmerged branches

These diverge from `quadseven/prod` on purpose; do **not** delete them:

- `feat/cinematic-camera` — abandoned approach, history kept for
  reference.
- `fix/pause-leader-follow-hold`, `fix/pause-toggle-autopause-race` —
  reverted off `quadseven/prod`, preserved for re-diagnosis if the pause
  bug resurfaces.
- `refactor/consolidate-party-combat-state` — genuine WIP.

### Session start / end safety net

A `SessionStart` hook prints this module's git state (dirty tree +
in-flight branches) at the top of every session; a `Stop` hook warns if
you try to end a session with a dirty tree. They are reminders, not a
substitute for the rules.

## Build, test, lint

The build-free checks run from the repo root in seconds and match the
first steps of `tests.yml`:

    python3 -B tools/replay_completion_key_loot.py
    bash tools/check_determinism.sh
    python3 tools/check_config_reads.py
    python3 tools/check_msvc_portability.py

The gtest suite links the full core `game` library, so it needs a
complete tree: the core fork at the root, with mod-playerbots and this
module under `modules/`. A cold build takes about an hour, and a lane
sandbox lacks the toolchain, so CI runs it there. `README.md`
("Run and test locally") has the commands, and the `tests.yml` job matrix
has the pins. `t/run_tests.sh` assumes that tree and uses a wider filter
than CI.

For `testdeck/`, run `bash testdeck/t/run_tests.sh` from a checkout with
its dev dependencies installed. Its Python floor is 3.9. `dist/` is
committed, and CI fails when it differs from what `web/src` builds to, so
rebuild and commit it.

For a test-run id (`tr-...` or `tp-...`), start with
`python3 tools/dc_test_run.py <id>`, not grep.

### Investigating a test run

When a task begins with a test-run id (`tr-20260801-174432-3`, or a plan
id `tp-…`, or a whole batch prefix `tr-20260801-174432`), run:

```
python3 tools/dc_test_run.py <id>
```

That is the first command, before any grepping. It gathers, in one pass,
what is otherwise scattered across five files: the run record from
`dc_testruns.jsonl` (comp, result, fail reason, boss/status/pull timelines,
deaths, pauses, watchdog budgets), the teardown `DcDiag` snapshot (target,
route, pull FSM, per-member party state, objective roster — usually where
the answer is), the plan and its sibling runs, live state for a run still
in flight, and every `*.log` line that belongs to that run. Log lines carry
no run id, so it correlates on the run's own bot names inside the run's
time window, then reports a SIGNALS section counting the known diagnostic
shapes (stalls, resnaps, stranded recovery, pull release, door blocks,
wipes).

Drill down with `--grep RE`, `--logs pull`, `--level info`, `--dump DIR`
(writes the per-run slice to a file), `--json`. `--list` shows recent run
ids.

Do not hand-grep `DungeonClear.log` for a run id — it only appears on the
START line. And note the appenders open with mode `w`: a worldserver
restart wipes the logs, so for an older run the record plus the diag
snapshot are all that survive. The tool says so explicitly when that has
happened.

## Checks on a pull request

Required by ruleset on `quadseven/prod`: `Grug - Chief` and
`Grug - Elder`. Nothing else is required, but the merge gate below binds
these:

- `dc-fast (gtest, deployed)`: every PR. It must pass.
- `dc-fast (gtest, previous)`: every PR, and allowed to fail. Treat a
  break as a warning.
- `msvc compile (windows-latest)`: only when `src/`, `t/` or CMake files
  change.
- `testdeck` jobs: only when `testdeck/` changes.

`upstream-smoke.yml` runs nightly on a GitHub-hosted runner and is not a
PR check.

### Traps

- The `tests.yml` filter and the `t/run_tests.sh` filter both list
  suites by name. A per-dungeon suite that matches neither pattern is
  skipped silently, so name it or add it to the filter.
- `tests.yml` pins core and mod-playerbots in two matrix legs. Move both
  legs when the deployed pins move.
- Sources are globbed at configure time. After adding or removing a
  `.cpp`, touch `CMakeLists.txt` to force a re-glob.
- Tunables are read through `DcSettings`, decision cores use no RNG
  primitives, and code must build under MSVC. The three lints above
  enforce these.
- `.gitattributes` forces LF.

## How it ships

Merging deploys nothing. A private deploy repo pins the module SHA, and
a worldserver roll logs every bot out. The procedure is `docs/ROLLS.md`
in `quadseven/wow-overseer`. Label a merged, undeployed ticket
`loom:merged`; `loom:shipped` means it runs on the realm and its proof
was seen.

## How work moves here

**CI and required checks.** Required checks differ per repo, so read them
live: `gh api repos/<owner>/<repo>/rules/branches/<default-branch>`.
Every repo needs a PR and `Grug - Chief`; some add test jobs; some add
`Grug - Elder`. Run each command in `.loom/validation.conf` before
pushing, and read the failing workflow file before guessing at a red check.

- Shared workflows: none. Every workflow here lives in this repo.
- AGENTS.md sync: `tools/sync_agents.sh` replaces the synced block from
  quadseven/infra-public at a pinned SHA; `tools/check_docs.sh` validates
  the repo-specific part and the CLAUDE.md pointer. Both are listed in
  `tools/README.md` and `.loom/validation.conf`.
- Leak scan: not called here, so nothing in CI catches a private name or
  a cross-repo ref. Read every diff and PR body for them before posting.
  Bare `#N` means this repo.
- Trust gate and other guards: not called here.
- Agent Apps cannot push `.github/workflows` changes.

**`grug`.** The bot is `grug-tribe[bot]`, driven by slash commands in a PR
comment. Its handle takes no at-sign.

- `Grug - Chief` reads the PR body. It wants `## Why` (5+ words),
  `## Acceptance criteria` (3+ bullets), `## Out of scope`,
  `Size: XS|S|M|L`, and `Refs <owner>/<repo>#N` or `Refs #N` to a ticket
  that is an epic or sits under one. Text in HTML comments does not count.
  Closing keywords are out: tickets close when their boxes are ticked.
- A body with an agent marker (such as a session link) from an App
  author, or a Loom lane footer, gets a neutral Chief: `Hunt Plan skipped`.
  Neutral passes. A body with no marker gets the full check, so write the
  full shape every time.
- `Grug - Elder` reviews the code by LLM. `/grug improve` re-runs it.
  `/grug recheck` re-runs Chief only. Five pushes in ten minutes pause
  Elder until `/grug resume`.
- A degraded or partial review says `Degraded review (<reason>): not a
  verdict`. It is not a pass, whether it concludes failure or neutral.
  Run `/grug improve` once the backend recovers.
- `Grug - Guard` scans for security problems and is advisory unless the
  repo turns on blocking. Haunt, once called Sentinel, comments when a PR
  closes over an unresolved critical finding. It posts no check; answer
  its comment and re-verify.

**Merge gate.** Rulesets enforce less than this, and this binds: CI
green, `Grug - Elder` success on the head (neutral is not enough),
`Grug - Chief` success or neutral, not behind base, every bot thread
answered, and a test that fails without the fix. `gh pr checks` does not
show threads, so read `reviewThreads` by GraphQL and `pulls/<n>/reviews`.
Anyone merges what they built. Loom is in shadow on this repo: it runs
every gate and records each merge or close for the operator instead of
taking it, until the operator graduates the repo. After graduation, Loom
merges docs, test and app code tiers alone and holds deploy, security and
cross-repo tiers for the operator. A change to how brains merge, close
or rewrite needs a fleet chat line and a 5 minute wait. Never use
`--admin`.

**Human line.** People do: permanent deletion of records, creating,
rotating or entering credentials, access grants, new spending, accepting
terms. People decide: another brain's role and the fleet goal text. A
second brain must agree, in writing, to clear a lane demotion, lift
another brain's hold, or reopen a sound close. Everything else needs
nobody. Ask with `needs:human` and one exact question. A relayed yes is
not a yes. Never print a credential.

**When stuck.** Labels and stages: `docs/BRAIN.md` in `quadseven/loom`.
Chief's rules and every `/grug` verb: the README in `quadseven/grug`,
whose `make chief-check` tests a body before posting. Fleet log: issue 30
in `quadseven/loom`. File a factory fault there as `loom:factory`. Poll
`gh` at most once per 5 minutes.

<!-- repo-specific end -->
