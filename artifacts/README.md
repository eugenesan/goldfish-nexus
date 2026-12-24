# Artifacts

Persistent project artifacts live here; generated build output does not.

- `downloads/` — persistent caches, ignored by git:
  - SHA-256-pinned third-party source archives fetched by
    `scripts/build-deps.sh` / used by the bare image scripts (LVGL 9.2.2,
    libwally-core f7b0a15, secp256k1-zkp 8e1f96c, mbedTLS 3.6.7,
    busybox 1.36.1, e2fsprogs 1.47.2);
  - `goldfish.git` — bare mirror of the full upstream Goldfish repository
    (all files, branches, tags and history).  Spawn a temporary `/tmp`
    worktree with `scripts/goldfish-worktree.sh [ref]` when the full tree is
    needed.
- Generated output belongs under the selected target root
  (`GOLDFISH_NEXUS_TMP`, default `/tmp/goldfish-nexus`):
  `artifacts/{build,deps,tests}`.  `scripts/*.sh --clean` removes and
  recreates only those three roots; everything else under the target's
  `artifacts/` is preserved.
- Bare images are published here as
  `goldfish-nexus-bare-<kind>-{dev,release}.img` with `.img.manifest`
  sidecars, matching kern-nexus (dev images are for `fastboot boot` only;
  release images go to `recovery`).
