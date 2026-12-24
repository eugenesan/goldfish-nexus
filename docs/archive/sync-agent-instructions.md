# Agent task: audit and harden Goldfish upstream synchronization

## Context and objective

The local `goldfish-nexus` repository imports only upstream Goldfish's `firmware/` subtree, preserving its split history. A persistent bare mirror of `https://github.com/getAlby/goldfish.git` lives at `artifacts/downloads/goldfish.git` (ignored by the project Git repository). `scripts/sync-upstream.sh` creates a temporary upstream worktree, runs `git subtree split --prefix=firmware`, updates a `firmware-split` ref in the bare mirror, then uses `git subtree pull` to merge upstream firmware changes into the project's `firmware/` directory. `scripts/env.sh` defines paths and mirror helper functions.

**Goal:** Audit the actual repository and implement small, safe improvements to this workflow. Preserve incremental merge ancestry, local Nexus changes, and the ability to run repeatedly without unnecessary commits. Do not switch to `git filter-repo`, rewrite existing history, or import unrelated upstream history into the project.

## First: inspect and verify assumptions

1. Read `scripts/sync-upstream.sh`, `scripts/env.sh`, project provenance documentation, `.gitignore`, and the repository's actual Git configuration. Do not assume the supplied snippets are still current.
2. Inspect the bare mirror's `remote.origin.fetch` and `remote.origin.mirror` settings, plus refs under `refs/heads/`, `refs/remotes/`, and any custom namespace. Determine exactly what `git fetch --prune origin` can remove or overwrite.
3. Inspect how the initial subtree was imported, whether `--squash` was used, and whether subsequent splits share ancestry. Record the current project HEAD, upstream revision, and split OID before modifying anything.
4. Check the installed Git and `git subtree` versions and their supported `pull`, `merge`, and ref syntax. **Do not assume** `git subtree merge` can take an arbitrary ref or that a custom ref is directly accepted by `git subtree pull`; verify locally.
5. Inspect any other scripts that use `firmware-split` or the mirror before changing the ref convention.

## Recommended changes

### A. Isolate generated split refs from mirror-managed refs (high priority)

A `git clone --mirror` typically configures `+refs/*:refs/*`; a pruned mirror fetch can remove a locally created `refs/heads/firmware-split` because upstream does not advertise it. The current script regenerates that branch after fetching, so this is not necessarily a present failure, but it is a fragile ownership boundary.

Implement a robust separation. Prefer one of these, after validating behavior:

- **Option 1:** Keep the generated split commit in the *project repository* under a private ref, then integrate it through a supported `git subtree` operation.
- **Option 2:** Keep the generated split ref in a separate non-mirrored repository or a custom namespace **only if** the mirror's fetch refspec/pruning behavior demonstrably protects it. Merely moving it from `refs/heads/` to `refs/goldfish-nexus/` is **not sufficient by itself** when the mirror uses `+refs/*:refs/*`.
- **Option 3:** Treat the mirror's generated ref as strictly ephemeral, recreating it after every fetch and never depending on its persistence. If this is the safest minimal approach, document why and add guards/tests instead of introducing unnecessary complexity.

Do not modify the mirror's fetch refspec casually: its purpose is to retain complete upstream branches and tags. Avoid changing refs or deleting objects in a way that jeopardizes existing provenance.

### B. Strengthen shell failure handling (medium priority)

- Consider `set -euo pipefail` for `scripts/sync-upstream.sh`; verify that sourced `env.sh` and called helpers work with `nounset`.
- Remove `2>/dev/null` from the `git subtree split` invocation so errors remain visible. Ensure failure is reported clearly and does not proceed to ref updates or merge.
- Detect unfinished merge, rebase, cherry-pick, or revert operations before starting; account for Git worktrees and use `git rev-parse --git-path` rather than hard-coded `.git/` paths.
- Preserve the existing clean-worktree requirement. Decide explicitly whether untracked files should block sync and document that behavior.
- Keep cleanup safe and reliable on normal exit, failures, and signals. Ensure temporary worktrees are removed and no stale worktree metadata remains; never delete a caller-owned directory.

### C. Make synchronization behavior explicit (medium priority)

- Confirm that repeated sync against the same upstream commit is a no-op and does not create redundant merge commits.
- Check what happens when `--ref` names an older commit, a tag, or a divergent/rebased upstream branch. A merge is not a reset; avoid silent rollback assumptions.
- Preserve normal three-way conflict handling. Conflicts may include delete/modify, rename, file mode, or structural conflicts, not just edits to identical lines.
- Consider logging the selected full upstream commit and split OID, and documenting how to diagnose or recover a failed merge.
- Do not automatically use `--allow-unrelated-histories` to handle an upstream rewrite.

### D. Reduce environment initialization side effects (low priority)

`env.sh` currently creates build/deps/tests/generated directories when sourced, even by Git maintenance scripts. If a small backward-compatible refactor is practical, separate variable/path initialization from build-directory creation, or provide an opt-out for non-build callers. Audit all callers before changing behavior. This is optional and should not delay synchronization correctness.

### E. Review mirror fetching (medium priority)

Inspect `gf_upstream_fetch()` (`git -C "$GF_UPSTREAM_BARE" fetch --quiet --prune origin`) and the actual mirror config. Preserve mirror semantics; do not add `--ff-only` mechanically, since mirror ref updates can legitimately be forced and fetch is not a merge. Verify that first-use cloning and `--fetch` both work, and that fetch failure leaves the project checkout unchanged.

## Validation and acceptance criteria

Use a disposable fixture with a small synthetic upstream repository containing `firmware/` and unrelated directories. Exercise the *actual scripts* where feasible, with `GF_UPSTREAM_BARE`/`GF_UPSTREAM_URL` overrides and isolated build paths. Do not fetch production upstream or mutate the real project merely to test.

Test at least:

1. Initial import and subsequent upstream-only firmware change: the change merges and unrelated directories never enter the project.
2. Local firmware edit and nonconflicting upstream edit: both survive.
3. Conflicting edits: script exits nonzero, reports the conflict, and leaves a recoverable Git merge state.
4. Repeated sync to identical split: no new commit.
5. Upstream change outside `firmware/` only: no firmware change or unnecessary commit.
6. `--fetch` with mirror pruning: generated refs are not accidentally relied on or silently lost.
7. `--ref` at a tag/older commit and a divergent upstream history: behavior is safe and documented.
8. Split failure, fetch failure, and interrupted operation: diagnostics are visible, no premature merge occurs, and temporary worktree cleanup is correct.
9. A dirty checkout or in-progress Git operation is rejected before changing project history.
10. Shell syntax checks (`bash -n`) and, if available, ShellCheck; run existing repository tests relevant to these scripts.

Where possible, compare Git object IDs and ancestry (`git merge-base`, `git log --graph`, `git ls-tree`) rather than only comparing file contents. If any case cannot be tested, explain why.

## Documentation updates

Update the project's provenance/synchronization documentation to reflect the *implemented* ref strategy and commands, not the original proposal. Clarify:

- The full upstream mirror and the firmware-only project history are separate.
- Split commits have `firmware/` contents at their root; the project keeps them under `firmware/` through subtree integration.
- Repeated deterministic splits share ancestry when the same history and split options are used.
- `--ref` chooses a revision to **merge**, not a version to reset to.
- Conflict recovery instructions, including `git status` and the appropriate merge abort/continue workflow.
- Upstream history rewrites require manual review.

## Guardrails and deliverables

- Make minimal, reviewable changes; preserve existing CLI flags (`--fetch`, `--ref`, `--help`) and project conventions.
- Do not change pinned dependency versions/hashes, kernel settings, or unrelated build behavior.
- Do not force-push, delete existing Git history, silently reset local changes, or alter the live upstream remote.
- Before destructive operations, inspect targets and operate only on disposable test repositories.
- Deliver: (1) concise audit findings with confirmed vs. hypothetical risks; (2) patch/diff; (3) tests run and results; (4) any remaining limitations and exact recovery steps.

**Priority:** Correctness of incremental subtree synchronization and safe ref ownership first; diagnostics and state guards second; optional environment cleanup last.
