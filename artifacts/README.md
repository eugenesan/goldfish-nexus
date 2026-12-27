# Artifacts

Persistent project artifacts live here; generated build output does not.

- `downloads/` — persistent caches, ignored by git:
  - SHA-256-pinned third-party source archives fetched by
    `scripts/build-deps.sh` / used by the bare image scripts (LVGL 9.2.2,
    libwally-core f7b0a15, secp256k1-zkp 8e1f96c, busybox 1.38.0);
    shared crypto (`components/crypto`) uses software SHA-256, vendored
    public-domain SHA-1 and libwally's `wally_aes` (no extra archive);
  - Upstream Goldfish is *not* mirrored here any more: it lives in the
    `goldfish/` submodule (fork `eugenesan/goldfish`, sparse+blobless via
    `scripts/setup-upstream.sh`).
- Generated output belongs under the selected target root
  (`GOLDFISH_NEXUS_TMP`, default `/tmp/goldfish-nexus`):
  `artifacts/{build,deps,tests}`.  `scripts/*.sh --clean` removes and
  recreates only those three roots; everything else under the target's
  `artifacts/` is preserved.
- Bare images are published here as
  `goldfish-nexus-bare-7.3-{dev,release}.img` with `.img.manifest`
  sidecars, matching kern-nexus (dev images are for `fastboot boot` only;
  release images go to `recovery`).
