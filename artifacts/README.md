# Artifacts

Persistent project artifacts live here; generated build output does not.

- `downloads/` — SHA-256-pinned third-party source archives fetched by
  `scripts/build-deps.sh` (LVGL 9.2.2, libwally-core f7b0a15).  These stay
  in the checkout so `/tmp` wipes do not force re-downloads.  The tarballs
  themselves are ignored by git.
- Generated output belongs under the selected target root
  (`GOLDFISH_NEXUS_TMP`, default `/tmp/goldfish-nexus`):
  `artifacts/{build,deps,tests}`.  `scripts/*.sh --clean` removes and
  recreates only those three roots; everything else under the target's
  `artifacts/` is preserved.
- Future bare images will be published here as
  `goldfish-nexus-bare-<kind>-{dev,release}.img` with `.img.manifest`
  sidecars, matching kern-nexus.
