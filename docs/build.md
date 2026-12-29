# Build, test and device workflow

All generated output goes under the selected target root
`GOLDFISH_NEXUS_TMP` in exactly `artifacts/{build,deps,tests}`; persistent
SHA-256-pinned downloads live in the checkout's `artifacts/downloads/` (see
`artifacts/README.md`, `scripts/README.md`).  The default target root is
`/tmp/goldfish-nexus`; it may also be inside the checkout, e.g.
`GOLDFISH_NEXUS_TMP=.` confines output to `./artifacts/{build,deps,tests}`
and `GOLDFISH_NEXUS_TMP="$PWD/.gf-build"` uses `.gf-build/artifacts/...`.
`--clean` removes only those generated roots/targets and preserves sibling
artifacts.  Generated headers/objects are never written loose into source
files; upstream sources are never modified (`version.h` is under the target
root).

## Host (simulator-first)

```sh
bash scripts/build-deps.sh        # pinned LVGL/libwally sources (busybox for dev images)
bash scripts/build-sim.sh         # -> $GOLDFISH_NEXUS_TMP/artifacts/build/pio/sim/program
bash scripts/run-sim.sh           # interactive X11 window (set DISPLAY)
bash scripts/run-sim.sh --shots   # 228 deterministic PPM frames
bash scripts/run-tests.sh         # 186 Unity tests + SeedKeeper/nexus5/provisioning host suites
PYTHON=$(bash scripts/setup-e2e.sh) PYTHON="$PYTHON" bash scripts/run-e2e.sh -q   # 164 e2e
```

The simulator's SeedKeeper card is virtual by default: an in-memory
mock backend (deterministic card, PIN `123456`) under the real
SeedKeeper protocol stack, so the menus work with no reader attached.
For a real card in a USB CCID reader (via pcscd), build with
`bash scripts/build-sim.sh --pcsc` and run with
`GOLDFISH_NFC_PCSC=1 bash scripts/run-sim.sh`.  The Nexus build uses
the phone's BCM2079x NFC directly.

Wrappers source `scripts/env.sh`; set `GOLDFISH_NEXUS_PIO_BIN` to reuse
an existing PlatformIO.  Non-build callers can set
`GOLDFISH_NEXUS_ENV_NO_MKDIR=1` when sourcing `env.sh`.

## GitHub Actions CI

`.github/workflows/ci.yml` runs only on version tag pushes (`v*` or numeric like `0.0.1-rc1`) and manual dispatch (not on every branch push or PR):
- `host`: sparse `goldfish` checkout, simulator build, host unit and e2e
  suites, and two deterministic screenshot runs compared with `diff`;
- `release-image`: clones `eugenesan/linux-msm8974` branch
  `qcom-msm8974-7.3.y-wipe`, verifies its HEAD matches the pinned commit in
  `components/nexus5/kernel-commit`, runs `scripts/setup-toolchain.sh`
  (pins in `scripts/setup-toolchain.conf`;
  `scripts/setup-toolchain.sh --update` refreshes snapshot/package pins) to
  install the pinned Ubuntu 26.04 snapshot toolchain, validates the
  version tag (`v?X.Y.Z` or `v?X.Y.Z-pre`), builds `--clean --release` once
  with ccache enabled, checks manifest vs image SHA-256, attests the built
  bytes, uploads `goldfish-nexus-release.img`, its `.manifest`, and
  `SHA256SUMS`, and creates GitHub build-provenance attestations.  Actions
  are pinned by commit hash in the workflow.  Tag pushes (including numeric
  tags like `0.0.1-rc1`) create a GitHub Release marked **Pre-release**
  pending local validation; target version detection accepts both `v*` and
  numeric tags.  Validation is by comparing
  a local clean build of the same tag/commits (with the same pinned
  toolchain) against the CI artifact's image SHA-256 and logical hash.
  Verify a downloaded artifact with
  `gh attestation verify goldfish-nexus-release.img --repo eugenesan/goldfish-nexus`
  (and likewise for the manifest/SHA256SUMS) plus `sha256sum -c SHA256SUMS`.
  The workflow needs the current outer, goldfish fork, and kernel branch
  commits pushed so it can fetch them.  The manifest records exact
  gcc/ld/make/python versions.  Release runners install the pinned Ubuntu
  26.04 snapshot toolchain (`scripts/setup-toolchain.sh`, snapshot
  `20261225T000000Z` and explicit package versions).  `setup-toolchain.conf`
  records both the requested packages and their complete resolved dependency
  closure with exact versions; the closure is installed explicitly so apt
  downgrades/upgrades preinstalled runner dependencies (such as a newer PPA
  git) instead of keeping versions that conflict with the snapshot pins.
  The base runner image itself is not digest-pinned, so for local
  reproduction run `bash scripts/setup-toolchain.sh` on Ubuntu 26.04 (or
  match its package versions).  To move the pin forward when Ubuntu packages
  update, run `bash scripts/setup-toolchain.sh --update` (refreshes the
  snapshot, requested pins and full dependency closure in
  `scripts/setup-toolchain.conf` from a fresh snapshot; review/install with
  `bash scripts/setup-toolchain.sh`).  Both CI and local builds use ccache
  normally; no cache-disable or duplicate-build gate is used.  `v0.6.0-rc0` is not for
  use; publish a new release after hardware validation.

## Release process (exact steps)

A release is an outer-repository **version tag** whose commits are already
pushed.  The tag push triggers `.github/workflows/ci.yml`; a normal branch push
does not run CI.  Prepare and test the tag-versioned build locally **before**
pushing anything; do not publish or deliver an image until the CI pre-release
has passed the local-vs-CI hash check (and hardware validation for
release-affecting changes).

### Scripted alternative

`scripts/release.sh` automates the local preparation and verification steps
below.  It intentionally does **not** call `scripts/setup-toolchain.sh`;
install/verify the matching pinned toolchain first (see `Build` above), then:

```sh
bash scripts/release.sh prep vX.Y.Z-rc1 [annotation] # steps 1–2: preflight, tagged local build (+ CI reference)
bash scripts/release.sh push vX.Y.Z-rc1            # step 3: push prepared source/tag (no toolchain needed)
bash scripts/release.sh fetch vX.Y.Z-rc1           # step 5: download + checksums + attestations (gh; no build dir needed)
bash scripts/release.sh verify vX.Y.Z-rc1          # step 6: compare fetched CI assets with local tag build
bash scripts/release.sh promote vX.Y.Z-rc1         # step 7 GitHub Pre-release -> release
```

`prep <tag> --skip-tests` skips the host tests/screenshots for a rebuild-only
rerun.  `prep` runs one clean tag-versioned release build and saves it as the
reference for `verify`; `--two-builds` additionally runs a second local clean
build and requires both images/manifests to match byte-for-byte (optional
local reproducibility testing).  The release gate is the local tag build vs
the CI artifact in step 6.  Only `prep` requires the cross toolchain.  `push`,
`fetch`, `verify`, and `promote` do not; `fetch` needs `gh` and downloads into
`artifacts/ci-release/<tag>` (or `GOLDFISH_NEXUS_CI_DIR`).  That directory can
be fetched on a remote gh-enabled host and copied/synced to the dev host
where `prep` saved the local candidate under
`$GOLDFISH_NEXUS_TMP/artifacts/tests/release-prep/<tag>/local.img(.manifest)`;
`verify` then compares the two without requiring `gh` or the toolchain.  Hardware testing/delivery (`fastboot boot`/`fastboot flash`)
and final hardware validation remain manual.  The detailed manual steps below
remain the reference and can be followed individually.

1. **Freeze and run local preflight (no push yet).**
   ```sh
   git status --short
   git -C goldfish status --short
   git -C ../linux status --short
   git -C ../linux branch --show-current
   git -C ../linux rev-parse HEAD
   cat components/nexus5/kernel-commit
   ```
   All three trees must be clean, the kernel branch must be
   `qcom-msm8974-7.3.y-wipe`, and its HEAD must equal
   `components/nexus5/kernel-commit` (`scripts/env.sh` enforces branch tip and
   pin).  Run the local gates:
   ```sh
   bash scripts/build-sim.sh
   bash scripts/run-tests.sh
   PY="$(bash scripts/setup-e2e.sh)"; PYTHON="$PY" bash scripts/run-e2e.sh -q
   bash scripts/run-sim.sh --shots /tmp/opencode/shots-a
   bash scripts/run-sim.sh --shots /tmp/opencode/shots-b
   diff -r /tmp/opencode/shots-a /tmp/opencode/shots-b
   bash scripts/setup-toolchain.sh   # pinned Ubuntu 26.04 toolchain if not installed
   ```
   Hardware-validate release-affecting changes (see `security.md` §7 for the
   failsafe-wipe matrix) before creating the release tag.

2. **Create the tag locally and test the exact tag-versioned candidate (still
   no push).**
   The tag must match `v?X.Y.Z` or `v?X.Y.Z-<suffix>` (for example
   `v0.6.1-rc1`, `v0.6.1`, or `0.6.1-rc1`); do not reuse the withdrawn
   `v0.6.0-rc0`.  Annotated tags are recommended (`git tag -a … -m …`), but a
   lightweight `git tag vX.Y.Z-rc1` also works; annotation is only tag metadata
   and does not control CI — **pushing the tag to `origin` is what triggers
   CI**.
   ```sh
   git tag -a vX.Y.Z-rc1 -m "goldfish-nexus vX.Y.Z-rc1"
   bash scripts/build-image.sh --clean --release   # version.h derives from the local tag
   python3 scripts/image-fingerprint.py artifacts/goldfish-nexus-release.img
   ```
   For the release reference, run one clean release build (ccache stays
   enabled); optionally run it twice (`bash scripts/release.sh prep vX.Y.Z-rc1
   --two-builds`) as a local reproducibility test when both images must match
   byte-for-byte.  The required release reproducibility check is the local tag
   build against CI in step 6.  Record the local image SHA-256 and logical
   words; these are the reference for the CI comparison.  Optionally
   hardware-check this exact candidate without flashing:
   ```sh
   fastboot boot artifacts/goldfish-nexus-release.img   # hold Vol+ through the 3 s gate
   ```
   Do **not** push or tag remotely if any local test or build fails.  (Building
   before step 3 is important because `version.h` embeds `git describe` output:
   a pre-tag build has a different version string/hash than the tag build.)

3. **Only after local checks pass, push source commits and the tag.**
   CI fetches all three repositories remotely:
   ```sh
   git -C ../linux push eugenesan qcom-msm8974-7.3.y-wipe
   git -C goldfish push origin master
   git push origin master
   git push origin vX.Y.Z-rc1
   ```
   The outer gitlink commit for `goldfish/` must be pushed to the fork, and
   the kernel branch tip must be the pinned commit; CI clones the kernel branch
   with `--depth 1` and fails if `HEAD != kernel-commit`.  Only the tag push
   starts CI; `workflow_dispatch` can run a build-only preflight (it uploads
   the artifact but does not create a release):
   ```sh
   gh workflow run ci.yml --ref master
   ```

4. **Wait for CI (`host` then `release-image`).**
   - `host`: sparse goldfish checkout, simulator build, 186 Unity + host
     suites, 164 e2e tests, two 228-frame screenshot runs compared with
     `diff`.
   - `release-image`: installs `scripts/setup-toolchain.sh` (pins in
     `scripts/setup-toolchain.conf`), clones the kernel branch and checks the
     pinned HEAD, validates the tag, runs `scripts/build-image.sh --clean
     --release` **once** with ccache enabled, writes image + manifest +
     `SHA256SUMS`, checks manifest/image SHA-256 equality, creates GitHub
     build-provenance attestations, uploads the `goldfish-nexus-release`
     artifact, and on a tag runs `gh release create ... --prerelease`.
   ```sh
   gh run list --workflow ci.yml --limit 5
   gh run watch <run-id>
   ```

5. **Download and verify the CI pre-release artifact.**
   ```sh
   mkdir -p dist
   gh release download vX.Y.Z-rc1 --dir dist
   (cd dist && sha256sum -c SHA256SUMS)
   for f in goldfish-nexus-release.img \
            goldfish-nexus-release.img.manifest SHA256SUMS; do
     gh attestation verify "dist/$f" --repo eugenesan/goldfish-nexus
   done
   ```

6. **Compare the CI artifact with the local tag build from step 2.**
   ```sh
   sha256sum artifacts/goldfish-nexus-release.img dist/goldfish-nexus-release.img
   python3 scripts/image-fingerprint.py artifacts/goldfish-nexus-release.img dist/goldfish-nexus-release.img
   cat artifacts/goldfish-nexus-release.img.manifest dist/goldfish-nexus-release.img.manifest
   ```
   Compare the local image SHA-256 **and** logical hash/words against the CI
   artifact/manifest, and compare manifest commit IDs (`outer_commit`,
   `goldfish_commit`, `kernel_commit`) and recorded toolchain versions.  A
   mismatch means do not release.  (The local and CI builds use separate ccache
   stores; ccache remains enabled in both.)

7. **Deliver and hardware-check the exact validated release, then promote.**
   Test the exact validated CI release image without flashing first (never
   flash a dev image):
   ```sh
   fastboot boot goldfish-nexus-release.img   # hold Vol+ through the 3 s gate
   ```
   For delivery, only when told, flash the **release** image to `recovery`
   (default) or both `boot` and `recovery` (recommended mitigation when the
   user chooses Android co-existence):
   ```sh
   fastboot flash recovery goldfish-nexus-release.img
   # optional mitigation: fastboot flash boot goldfish-nexus-release.img
   ```
   Compare About `Recovery (logical)` (and `Boot (logical)` when installed
   there) against the manifest logical SHA-256; record the Device fingerprint.
   CI always publishes tags as **Pre-release** pending these checks.  Once
   steps 5–7 pass:
   ```sh
   gh release edit vX.Y.Z-rc1 --prerelease=false
   ```
   (Or untick **Pre-release** on the GitHub Release page.)  If CI or validation
   fails, do not promote and do not overwrite/reuse the failed tag or artifact;
   fix the issue and create a new version tag (and a fresh pre-release).  Never
   retag a validated release.

## Nexus 5 target (Linux 7.3 only)

The kernel comes from the [`eugenesan/linux-msm8974` branch
`qcom-msm8974-7.3.y-wipe`](https://github.com/eugenesan/linux-msm8974/tree/qcom-msm8974-7.3.y-wipe) (clone next to this checkout as
`../linux` or set `KERNEL_TREE`) and must match the commit pinned in
`components/nexus5/kernel-commit` (`env.sh`/`build-kernel.sh` enforce both
the branch tip and the pin; update the pin file after reviewing a kernel
change).  It is driven through `scripts/build-kernel.sh`
(`components/nexus5/kernel-configs/7.3.config`, `all.banlist` enforced;
release requires `CONFIG_UNIX` and `CONFIG_MEMFD_CREATE` for the camera
process, plus the power-supply/battery/extcon drivers used by the battery
indicator: `CONFIG_POWER_SUPPLY`, `CONFIG_BATTERY_MAX17040`,
`CONFIG_CHARGER_QCOM_SMBB`, `CONFIG_CHARGER_BQ24190`, `CONFIG_EXTCON`,
`CONFIG_EXTCON_QCOM_SPMI_MISC`).  The signer is a static ARM CMake build (`components/goldfish/`).

```sh
bash scripts/build-image.sh --dev       # goldfish-nexus-dev.img
bash scripts/build-image.sh --release   # goldfish-nexus-release.img
SKIP_KERNEL=1 bash scripts/build-image.sh --dev   # reuse the built kernel
fastboot boot artifacts/goldfish-nexus-dev.img   # dev: NEVER flash boot
```

Release images are delivered to `recovery` only, and only when told.
A manifest is written only by `--clean` builds and records full
outer/goldfish/kernel commit IDs, kernel config variant, `SOURCE_DATE_EPOCH`
and toolchain identity/versions (gcc/ld/make/python); non-clean builds skip
the manifest.  Deterministic kernel timestamp/user/host, initramfs mtimes
(`gen_init_cpio -t`), `gzip -9n`, and a fixed kernel release string
(`CONFIG_LOCALVERSION_AUTO` is disabled and `LOCALVERSION` is explicitly
empty, so full local trees with tags and CI's depth-1 tagless clone both
produce `7.3.11-msm8974`) are used for reproducibility.  `build-kernel.sh`
converts the outer `SOURCE_DATE_EPOCH` into `KBUILD_BUILD_TIMESTAMP` and then
removes `SOURCE_DATE_EPOCH` from the compiler environment: ccache hashes it,
so exporting the outer commit's epoch made every outer commit invalidate the
whole kernel cache instead of just the version-string objects.  Host-only Kconfig
probes are also pinned (`RUSTC=false`, `BINDGEN=false`, `PAHOLE=false`,
`PYTHON3=python3 -S`) so a developer's host rustc/lxml/pahole installation
cannot change the embedded `.config`/IKCONFIG or kernel bytes versus CI; the
kernel build hard-fails if those probe outputs leak into `.config`.  Kernel
source/output paths are also mapped in debug info (`/kernel`, `/build`) so the
linker's `--build-id=sha1` (which hashes those sections) is identical across
checkout paths.  For a
reproducible release check use `bash scripts/setup-toolchain.sh` (or an
environment matching the manifest toolchain) and
`bash scripts/build-image.sh --clean --release` (ccache is used normally).
To validate a CI release, compare the local clean-build image SHA-256 and
logical hash against the CI artifact/manifest.  Compare a flashed image
against its published manifest (full SHA-256; see `security.md`).  Release boot cmdline is quiet (`loglevel=3`, no
earlycon) and the release kernel disables DEVMEM/DEVPORT/DEBUG_FS with
usercopy/slab/dmesg hardening; the dev kernel keeps dev interfaces.
Dev images include the bare serial shell, busybox, `--selftest`
(`sha`, `vectors`, `cam`, `sk <PIN>`), `/tmp/goldfish/ui_cmd` FIFO hooks
(`goto`, `screen`, `short`, `long`, `scanstats`, `preview`, SeedKeeper
flow commands) and a three-endpoint ACM gadget (shell / transfer /
log; see `scripts/dev/README.md`).  The dev kernel is the no-wipe
variant (`7.3-dev.config`: no poweroff-wipe intercept); release keeps
`7.3.config`.  Both configs enable hard/soft-lockup detection with
panic-on-lockup; temporarily setting `CONFIG_QCOM_RAM_WIPE_ON_POWEROFF=y`
and `CONFIG_QCOM_RAM_WIPE_TEST_TRIGGER=y` exposes dev-only
`/sys/kernel/wipe/test` (`irq` = panic from hrtimer hard-IRQ context,
`hang` = spin with local IRQs disabled) for lockup/panic hardware tests.
The session timeout defaults to off in dev builds.  Release builds use a
3 s Vol+ startup gate (`goldfish_bare.gate_ms=<n>` or `GF_BARE_GATE_MS`
can override it for diagnostics).  Start the delivered signer only from a complete
power-off with USB disconnected; heavy dev uses no-wipe kernels.

Returning a running dev device to fastboot: clear the wipe marker
first (`devmem 0x100f0000 32 0` in the busybox shell), then use
`scripts/dev/reboot-fastboot.sh` (native reboot with adb fallback).
Device helpers from kern-nexus, adapted for goldfish fastboot/recovery
images, live in `scripts/dev/` (see its README).

## Upstream tracking (submodule)

`goldfish/` is a submodule of our fork (`eugenesan/goldfish`, branch
`master`, based on upstream `v0.6.0` (`1f3aa8b`)) with getAlby/goldfish as fetch-only remote
`upstream` inside it.  Initialize a fresh clone with:

```sh
bash scripts/setup-upstream.sh   # sparse (firmware/ only) + blobless clone
```

**Do not use `--recurse-submodules`** (or plain `git submodule update
--init`): they fetch full objects for all refs (~289-437 MiB) without
sparse checkout.  The setup script clones blobless+single-branch into
`.git/modules/goldfish`, applies sparse checkout, and wires remotes.

```sh
# daily firmware work (inside goldfish/)
git -C goldfish fetch upstream
git -C goldfish rebase upstream/master        # meld/lazygit work normally here
git -C goldfish push origin master            # fork (SSH machine)
git add goldfish && git commit -m "firmware: bump submodule"   # outer gitlink
# upstream PRs: branch off upstream/master in goldfish/, cherry-pick the
# portable commits from master, push a topic branch to the fork, open PR.
```

Fork `master` and the outer repo are pushed (SSH remotes in both).
`.gitmodules` still carries the HTTPS fork URL — flip it to
`git@github.com:eugenesan/goldfish.git` + `git submodule sync goldfish`
when convenient.

Fetch refspec note for PR branches: a fresh single-branch clone leaves
`origin` fetching only `master`, so `origin/<pr-branch>` tracking refs do not
exist and `git push --force-with-lease origin <pr-branch>` fails with
`stale info`.  Widen it once after setup (the setup script preserves an
already-widened refspec and prints a reminder):

```sh
git -C goldfish config remote.origin.fetch '+refs/heads/*:refs/remotes/origin/*'
git -C goldfish fetch origin
git -C goldfish push --force-with-lease origin <pr-branch>
```

Full rationale/history: `design.md`.
