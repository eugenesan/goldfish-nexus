#!/usr/bin/env bash
# Deploy goldfish-nexus.
#
#   bash scripts/dev/deploy.sh fastboot [IMAGE]   fastboot boot a dev image (default artifacts/goldfish-nexus-bare-dev.img)
#   bash scripts/dev/deploy.sh recovery [IMAGE]   flash a release image to recovery (asks)
#
# Never flashes boot.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"
source "$ROOT/scripts/env.sh"
MODE="${1:-fastboot}"

case "$MODE" in
  fastboot)
    IMG="${2:-$ROOT/artifacts/goldfish-nexus-bare-dev.img}"
    [ -f "$IMG" ] || { echo "no image: $IMG" >&2; exit 1; }
    if ! fastboot devices | grep -q .; then
      adb reboot bootloader 2>/dev/null || true
      sleep 3
    fi
    fastboot devices
    fastboot boot "$IMG"
    ;;
  recovery)
    IMG="${2:-$ROOT/artifacts/goldfish-nexus-bare-release.img}"
    [ -f "$IMG" ] || { echo "no image: $IMG" >&2; exit 1; }
    echo "This writes the recovery partition only: $IMG"
    printf "Type RECOVERY to continue: "
    read answer
    [ "$answer" = "RECOVERY" ] || { echo "aborted"; exit 1; }
    if ! fastboot devices | grep -q .; then
      adb reboot bootloader 2>/dev/null || true
      sleep 3
    fi
    fastboot devices
    fastboot flash recovery "$IMG"
    ;;
  *)
    echo "usage: $0 [fastboot|recovery]" >&2
    exit 2
    ;;
esac
