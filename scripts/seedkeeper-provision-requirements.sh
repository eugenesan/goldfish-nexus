#!/usr/bin/env bash
# Host-side requirements check/installer for SeedKeeper card provisioning.
#
# Host-only: this script is never shipped to or executed on the signer.
# Dependency trees are independent so a user only needs the flow they use:
#   gp    - Java GlobalPlatformPro (cached gp.jar) + PC/SC base (for GP ops)
#   pygp  - Python/pyscard + pinned pygp/pysatochip + pinned prebuilt CAP
#           (full seedkeeper-provision.py flow)
#   cap   - JDK + ant + ant-javacard.jar + jc304_kit + applet source (--build-cap)
#
# Default action is --check-only (inspect and report without changing the
# host).  With no --tree, check-only reports all three trees; --install
# defaults to the pygp tree.
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DOWNLOAD_ROOT="${GOLDFISH_NEXUS_DOWNLOADS:-$ROOT/artifacts/downloads}"
SK_CACHE="$DOWNLOAD_ROOT/seedkeeper"
DOWNLOADER="$ROOT/scripts/seedkeeper-provision-downloads.py"
DEFAULT_GP_JAR="$SK_CACHE/java/gp.jar"
DEFAULT_ANT_JAR="$SK_CACHE/java/ant-javacard.jar"
DEFAULT_JC304_KIT="$SK_CACHE/java/jc304_kit"
DEFAULT_APPLET_SRC="$SK_CACHE/src/Seedkeeper-Applet"

# Pinned host dependencies (Ubuntu 26.04).  The apt route is used for pyscard
# (Ubuntu 26.04 python3-pyscard 2.3.1, matching SeedSigner's pyscard==2.3.1
# pin); Python packages come from the pinned download cache and are installed
# locally without pip network access.
PCSC_APT=(pcscd libpcsclite1 pcsc-tools)
PY_APT=(python3 python3-pip python3-pyscard python3-setuptools)
GP_APT=(default-jre-headless)
CAP_APT=(default-jdk-headless ant)

MODE="check"
STRICT=0
WITH_GP_JAVA=0
WITH_BUILD=0
SELECTED_TREES=()
CHECK_TREES=()
STRICT_TREES=()

usage() {
  cat <<'EOF'
Usage: seedkeeper-provision-requirements.sh [options]

Host-only Ubuntu 26.04 provisioning requirements helper for SeedKeeper cards.
Dependency trees are independent:

  gp    Java GlobalPlatformPro flow: PC/SC base + Java runtime + gp.jar
  pygp  Python provisioning-script flow: PC/SC base + pyscard + pinned
        pycryptodomex / pygp / pysatochip + pinned prebuilt SeedKeeper CAP
        (needed by seedkeeper-provision.py)
  cap   Optional CAP build flow: JDK + ant + ant-javacard.jar + jc304_kit
        (best effort on Ubuntu 26.04; modern JDKs may be refused)

Options:
  --check-only       inspect without changing the host (default)
  --install          install only the selected tree(s); default tree: pygp
  --tree NAMES       select dependency tree(s): gp, pygp, cap (comma-separated
                     or repeated; 'all' = gp,pygp,cap). Default check: all
                     trees are reported; default install: pygp.
  --with-gp-java     alias that adds the gp tree (kept for compatibility)
  --with-build-tools alias that adds the cap tree (kept for compatibility)
  --strict           with --check-only: exit nonzero if a checked tree is
                     missing requirements (no --tree: the default pygp tree;
                     with --tree: the selected trees)
  --help, -h         show this help

Pinned artifacts (tree pygp) are explicitly fetched and SHA-256 verified by
scripts/seedkeeper-provision-downloads.py into artifacts/downloads/seedkeeper/
and only then installed locally with pip --no-index (never directly from a
PIP/network URL):
  prebuilt SeedKeeper CAP (SeedKeeper-0.2-official.cap),
  pycryptodomex 3.23.0, pygp@e316f6b, pysatochip@d77e311, cryptography 51.0.1,
  pyopenssl 26.5.1, ecdsa 0.19.2, pyaes 1.6.1, cffi 2.1.1, pycparser 3.12,
  six 1.17.0, certifi 2026.1.4 (pyscard 2.3.1 comes from apt).
Extra CAP build inputs (tree cap): cached ant-javacard.jar, jc304_kit and
Seedkeeper-Applet source (overridable with ANT_JAVACARD_JAR, JC304_KIT,
SEEDKEEPER_APPLET_SRC).  GP jar default: GP_JAR or cached java/gp.jar.
EOF
}

add_one_tree() {
  local t="$1" existing
  case "$t" in
    gp|pygp|cap) ;;
    *) echo "unknown dependency tree '$t' (expected gp, pygp, cap or all)" >&2; exit 2 ;;
  esac
  for existing in "${SELECTED_TREES[@]:-}"; do
    [ "$existing" = "$t" ] && return 0
  done
  SELECTED_TREES+=("$t")
}

add_tree_arg() {
  local raw="$1" part
  IFS=',' read -r -a parts <<< "$raw"
  if [ "${#parts[@]}" -eq 0 ]; then
    echo "empty --tree value" >&2; exit 2
  fi
  for part in "${parts[@]}"; do
    case "$part" in
      all)
        add_one_tree gp
        add_one_tree pygp
        add_one_tree cap
        ;;
      *) add_one_tree "$part" ;;
    esac
  done
}

while [ $# -gt 0 ]; do
  case "$1" in
    --check-only) MODE="check" ;;
    --install) MODE="install" ;;
    --tree)
      shift
      [ $# -gt 0 ] || { echo "--tree needs a value" >&2; exit 2; }
      add_tree_arg "$1"
      ;;
    --tree=*)
      add_tree_arg "${1#--tree=}"
      ;;
    --with-gp-java) WITH_GP_JAVA=1 ;;
    --with-build-tools) WITH_BUILD=1 ;;
    --strict) STRICT=1 ;;
    --help|-h) usage; exit 0 ;;
    *) echo "unknown option: $1" >&2; usage >&2; exit 2 ;;
  esac
  shift
done

if [ "$MODE" = "check" ] && { [ "$WITH_GP_JAVA" = 1 ] || [ "$WITH_BUILD" = 1 ]; }; then
  echo "note: --with-gp-java/--with-build-tools are only meaningful with --install" >&2
fi

have() { command -v "$1" >/dev/null 2>&1; }

has_tree() {
  local want="$1" t
  for t in "${CHECK_TREES[@]:-}"; do
    [ "$t" = "$want" ] && return 0
  done
  return 1
}

in_list() {
  local want="$1"; shift
  local t
  for t in "$@"; do
    [ "$t" = "$want" ] && return 0
  done
  return 1
}

run_apt() {
  local args=("$@")
  local sudo=()
  if [ "$(id -u)" -ne 0 ]; then
    if have sudo; then
      sudo=(sudo)
    else
      echo "ERROR: --install needs root or sudo to run apt-get" >&2
      exit 1
    fi
  fi
  echo "+ ${sudo[*]} apt-get ${args[*]}"
  "${sudo[@]}" apt-get "${args[@]}"
}

selected_has() {
  local want="$1"
  in_list "$want" "${SELECTED_TREES[@]:-}"
}

install_trees() {
  if [ "${#SELECTED_TREES[@]}" -eq 0 ]; then
    SELECTED_TREES=(pygp)
    [ "$WITH_GP_JAVA" = 1 ] && add_one_tree gp
    [ "$WITH_BUILD" = 1 ] && add_one_tree cap
  else
    [ "$WITH_GP_JAVA" = 1 ] && add_one_tree gp
    [ "$WITH_BUILD" = 1 ] && add_one_tree cap
  fi
  if ! have apt-get; then
    echo "ERROR: apt-get not found; --install targets Ubuntu 26.04" >&2
    exit 1
  fi

  local apt_pkgs=()
  local needs_pcsc=0
  if selected_has gp || selected_has pygp; then
    needs_pcsc=1
    apt_pkgs+=("${PCSC_APT[@]}")
  fi
  if selected_has gp; then
    apt_pkgs+=("${GP_APT[@]}")
  fi
  if selected_has pygp; then
    apt_pkgs+=("${PY_APT[@]}")
  fi
  if selected_has cap; then
    apt_pkgs+=("${CAP_APT[@]}")
  fi
  # de-duplicate preserving first-seen order
  local uniq_pkgs=() p existing skip
  for p in "${apt_pkgs[@]}"; do
    skip=0
    for existing in "${uniq_pkgs[@]:-}"; do
      [ "$existing" = "$p" ] && { skip=1; break; }
    done
    [ "$skip" = 0 ] && uniq_pkgs+=("$p")
  done

  echo "Selected dependency tree(s): ${SELECTED_TREES[*]}"
  echo "Refreshing apt package lists before installing system packages..."
  run_apt update
  if selected_has gp || selected_has pygp; then
    echo "Installing PC/SC base system packages: ${PCSC_APT[*]}"
  fi
  if selected_has gp; then
    echo "Installing Java runtime for the GP tree: ${GP_APT[*]}"
  fi
  if selected_has pygp; then
    echo "Installing Python/PC-SC bindings for the pygp tree: ${PY_APT[*]}"
  fi
  if selected_has cap; then
    echo "Installing CAP build system packages for the cap tree: ${CAP_APT[*]}"
  fi
  echo "Installing system packages: ${uniq_pkgs[*]}"
  run_apt install -y --no-install-recommends "${uniq_pkgs[@]}"
  echo "Installed system packages: ${uniq_pkgs[*]}"

  if [ "$needs_pcsc" = 1 ]; then
    echo "Checking PC/SC daemon availability before enabling anything..."
    if have systemctl; then
      # Ubuntu ships pcscd socket-activated with --auto-exit: the service can
      # be inactive while idle even though PC/SC access works via pcscd.socket.
      if systemctl is-active --quiet pcscd.socket || \
         systemctl is-active --quiet pcscd; then
        echo "PC/SC daemon is already active (pcscd.service or pcscd.socket)."
      else
        local unit=pcscd
        if systemctl list-unit-files --type=socket 2>/dev/null | \
             grep -q '^pcscd\.socket'; then
          unit=pcscd.socket
        fi
        echo "Enabling/starting PC/SC daemon unit: $unit"
        if [ "$(id -u)" -eq 0 ]; then
          echo "+ systemctl enable --now $unit"
          systemctl enable --now "$unit"
        elif have sudo; then
          echo "+ sudo systemctl enable --now $unit"
          sudo systemctl enable --now "$unit"
        fi
        echo "Started PC/SC daemon unit: $unit"
      fi
    fi
  fi

  if selected_has pygp; then
    if [ ! -f "$DOWNLOADER" ]; then
      echo "ERROR: pinned artifact downloader not found: $DOWNLOADER" >&2
      exit 1
    fi
    echo "Fetching and SHA-256 verifying pinned CAP and Python artifacts into $SK_CACHE ..."
    python3 "$DOWNLOADER" --fetch capfile,pygp
    echo "Verified pinned CAP: $SK_CACHE/cap/SeedKeeper-0.2-official.cap"
    local py_files=()
    mapfile -t py_files < <(python3 "$DOWNLOADER" --paths pygp)
    if [ "${#py_files[@]}" -eq 0 ]; then
      echo "ERROR: pinned Python cache produced no local files" >&2
      exit 1
    fi
    local user_site
    user_site="$(python3 -m site --user-site 2>/dev/null || echo '~/.local')"
    echo "Installing verified local Python packages into the user environment ($user_site) with pip --no-index ..."
    python3 -m pip install --user --break-system-packages --no-index --no-deps \
      --no-build-isolation --no-cache-dir "${py_files[@]}"
    echo "Installed verified local Python packages into the user environment ($user_site)."
  fi

  if selected_has gp; then
    echo "Fetching and SHA-256 verifying pinned GP jar into $SK_CACHE/java ..."
    python3 "$DOWNLOADER" --fetch gp
    echo "Fetched/verified GP jar: $DEFAULT_GP_JAR"
  fi
  if selected_has cap; then
    echo "Fetching and SHA-256 verifying pinned CAP build inputs (ant-javacard.jar, jc304_kit, Seedkeeper-Applet source) into $SK_CACHE ..."
    python3 "$DOWNLOADER" --fetch cap
    echo "Fetched/verified CAP build inputs: $DEFAULT_ANT_JAR, $DEFAULT_JC304_KIT, $DEFAULT_APPLET_SRC"
  fi
  echo "Finished installing selected dependency tree(s): ${SELECTED_TREES[*]}"
  echo "Re-run with --check-only to verify."
}

report() {
  local status="$1" name="$2" detail="${3:-}"
  printf '%-7s %-18s %s\n' "[$status]" "$name" "$detail"
}

check_python_import() {
  local label="$1" code="$2"
  local out
  echo "Checking Python import for pygp tree: $label"
  if ! have python3; then
    report MISS "$label" "python3 not found"
    return 1
  fi
  if out="$(python3 -c "$code" 2>&1)"; then
    report OK "$label" "$out"
    return 0
  fi
  report MISS "$label" "$(printf '%s' "$out" | tail -n 1)"
  return 1
}


check_only() {
  local os_ok=0 pcsc_missing=0 py_missing=0 gp_missing=0 cap_missing=0
  local cap_jdk_warn=0

  echo "SeedKeeper host provisioning requirements (Ubuntu 26.04 expected)"
  if [ "${#SELECTED_TREES[@]}" -gt 0 ]; then
    CHECK_TREES=("${SELECTED_TREES[@]}")
    STRICT_TREES=("${SELECTED_TREES[@]}")
  else
    CHECK_TREES=(gp pygp cap)
    STRICT_TREES=(pygp)
  fi
  echo "Dependency tree(s) checked: ${CHECK_TREES[*]}"

  echo "Checking host OS release ..."
  local os_name="unknown" os_id="unknown" os_ver="unknown"
  if [ -r /etc/os-release ]; then
    # shellcheck disable=SC1091
    . /etc/os-release
    os_name="${PRETTY_NAME:-unknown}"
    os_id="${ID:-unknown}"
    os_ver="${VERSION_ID:-unknown}"
  fi
  if [ "$os_id" = "ubuntu" ] && [ "${os_ver%%.*}" = "26" ]; then
    report OK "os" "$os_name (Ubuntu 26.04)"
    os_ok=1
  else
    report WARN "os" "$os_name (expected Ubuntu 26.04; best effort)"
  fi

  if has_tree gp || has_tree pygp; then
    echo "Checking PC/SC daemon state (pcscd.service / pcscd.socket) ..."
    if have systemctl; then
      local svc_state sock_state
      svc_state="$(systemctl is-active pcscd 2>/dev/null || true)"
      sock_state="$(systemctl is-active pcscd.socket 2>/dev/null || true)"
      if [ "$svc_state" = "active" ]; then
        if [ "$sock_state" = "active" ]; then
          report OK "pcscd" "active (pcscd.service and pcscd.socket; service may auto-exit when idle)"
        else
          report OK "pcscd" "active (pcscd.service)"
        fi
      elif [ "$sock_state" = "active" ]; then
        report OK "pcscd" "pcscd.socket active (socket-activated; service starts on demand)"
      else
        report MISS "pcscd" "neither pcscd.service nor pcscd.socket is active (service=$svc_state socket=$sock_state)"
        pcsc_missing=1
      fi
    else
      report MISS "pcscd" "systemctl not found"
      pcsc_missing=1
    fi

    if have pcsc_scan; then
      echo "Checking PC/SC readers with pcsc_scan -r (bounded 8s) ..."
      local scan rc
      scan="$(timeout 8s pcsc_scan -r 2>&1)"
      rc=$?
      if [ "$rc" -eq 124 ]; then
        report WARN "reader" "pcsc_scan timed out (bounded 8s)"
        pcsc_missing=1
      elif printf '%s\n' "$scan" | grep -Eq '^[[:space:]]*[0-9]+:'; then
        local readers
        readers="$(printf '%s\n' "$scan" | grep -E '^[[:space:]]*[0-9]+:' | tr '\n' '; ' | sed 's/; $//')"
        report OK "reader" "$readers"
      else
        report MISS "reader" "no PC/SC reader visible via pcsc_scan -r"
        pcsc_missing=1
      fi
    else
      report MISS "reader" "pcsc_scan not found"
      pcsc_missing=1
    fi
  fi

  if has_tree pygp; then
    echo "Checking pinned artifact cache and Python dependencies for the pygp tree ..."
    if ! have python3; then
      report MISS "pinned cache" "python3 not found"
      py_missing=1
    elif [ ! -f "$DOWNLOADER" ]; then
      report MISS "pinned cache" "downloader not found: $DOWNLOADER"
      py_missing=1
    else
      local cache_out cache_rc=0
      cache_out="$(python3 "$DOWNLOADER" --check capfile,pygp 2>&1)" || cache_rc=$?
      while IFS= read -r line; do
        [ -n "$line" ] && echo "  $line"
      done <<< "$cache_out"
      if [ "$cache_rc" -eq 0 ]; then
        report OK "pinned cache" "capfile + pygp artifacts SHA-256 verified"
      else
        report MISS "pinned cache" "missing/corrupt cached artifact(s); run --install --tree pygp"
        py_missing=1
      fi
    fi
    check_python_import "smartcard" \
      "import smartcard; print(getattr(smartcard, '__version__', 'import ok'))" || py_missing=1
    check_python_import "pysatochip" \
      "from pysatochip.CardConnector import CardConnector; import pysatochip; print(getattr(pysatochip, '__version__', 'import ok'))" || py_missing=1
    check_python_import "pygp (3rdIteration)" \
      "import pygp; assert hasattr(pygp, 'install_capfile') and hasattr(pygp, 'delete_package'); print(getattr(pygp, '__version__', 'pinned fork import ok'))" || py_missing=1
    check_python_import "pycryptodomex" \
      "from Cryptodome.Cipher import AES; import Cryptodome; print(getattr(Cryptodome, '__version__', 'import ok'))" || py_missing=1
  fi

  if has_tree gp; then
    echo "Checking Java runtime and gp.jar for the GP tree ..."
    if have java; then
      report OK "java (runtime)" "$(java -version 2>&1 | head -n 1)"
    else
      report MISS "java (runtime)" "not installed (install GP tree: default-jre-headless)"
      gp_missing=1
    fi
    local gp_jar=""
    if [ -n "${GP_JAR:-}" ]; then
      [ -f "$GP_JAR" ] && gp_jar="$GP_JAR"
    else
      [ -f "$DEFAULT_GP_JAR" ] && gp_jar="$DEFAULT_GP_JAR"
    fi
    if [ -n "$gp_jar" ]; then
      report OK "gp.jar" "$gp_jar"
    else
      report MISS "gp.jar" "not in pinned cache ($DEFAULT_GP_JAR); run --install --tree gp or set GP_JAR"
      gp_missing=1
    fi
  fi

  if has_tree cap; then
    echo "Checking CAP build tools for the cap tree ..."
    if have java; then
      report OK "java" "$(java -version 2>&1 | head -n 1)"
    else
      report MISS "java" "not installed (install cap tree: default-jdk-headless)"
      cap_missing=1
    fi
    if have javac; then
      report OK "javac" "$(javac -version 2>&1 | head -n 1)"
    else
      report MISS "javac" "not installed (install cap tree: default-jdk-headless)"
      cap_missing=1
    fi
    if have ant; then
      report OK "ant" "$(ant -version 2>&1 | head -n 1)"
    else
      report MISS "ant" "not installed (install cap tree: ant)"
      cap_missing=1
    fi
    if have java; then
      local major
      major="$(java -version 2>&1 | sed -n 's/.*version "\([0-9][0-9]*\).*/\1/p' | head -n 1)"
      if [ -n "$major" ] && [ "$major" -ge 17 ] 2>/dev/null; then
        report WARN "build tools" "JDK $major detected; SeedKeeper-Applet's ant-javacard/jc304_kit tooling targets the JDK 8 era and may refuse modern JDKs — use the pinned prebuilt CAP by default"
        cap_jdk_warn=1
      fi
    fi
    echo "Checking CAP build extra inputs (ant-javacard.jar, jc304_kit, applet source) ..."
    local ant_jar="" jckit="" applet_src=""
    if [ -n "${ANT_JAVACARD_JAR:-}" ]; then
      [ -f "$ANT_JAVACARD_JAR" ] && ant_jar="$ANT_JAVACARD_JAR"
    else
      [ -f "$DEFAULT_ANT_JAR" ] && ant_jar="$DEFAULT_ANT_JAR"
    fi
    if [ -n "$ant_jar" ]; then
      report OK "ant-javacard.jar" "$ant_jar"
    else
      report MISS "ant-javacard.jar" "not in pinned cache ($DEFAULT_ANT_JAR); run --install --tree cap or set ANT_JAVACARD_JAR"
      cap_missing=1
    fi
    if [ -n "${JC304_KIT:-}" ]; then
      [ -f "$JC304_KIT/lib/tools.jar" ] && jckit="$JC304_KIT"
    else
      [ -f "$DEFAULT_JC304_KIT/lib/tools.jar" ] && jckit="$DEFAULT_JC304_KIT"
    fi
    if [ -n "$jckit" ]; then
      report OK "jc304_kit" "$jckit"
    else
      report MISS "jc304_kit" "not in pinned cache ($DEFAULT_JC304_KIT); run --install --tree cap or set JC304_KIT"
      cap_missing=1
    fi
    if [ -n "${SEEDKEEPER_APPLET_SRC:-}" ]; then
      [ -f "$SEEDKEEPER_APPLET_SRC/src/main/java/org/seedkeeper/applet/SeedKeeper.java" ] && applet_src="$SEEDKEEPER_APPLET_SRC"
    else
      [ -f "$DEFAULT_APPLET_SRC/src/main/java/org/seedkeeper/applet/SeedKeeper.java" ] && applet_src="$DEFAULT_APPLET_SRC"
    fi
    if [ -n "$applet_src" ]; then
      report OK "applet source" "$applet_src"
    else
      report MISS "applet source" "not in pinned cache ($DEFAULT_APPLET_SRC); run --install --tree cap or set SEEDKEEPER_APPLET_SRC"
      cap_missing=1
    fi
  fi

  echo
  echo "Dependency tree summary:"
  local missing=0
  for t in "${CHECK_TREES[@]}"; do
    case "$t" in
      gp)
        if [ "$os_ok" = 1 ] && [ "$pcsc_missing" = 0 ] && [ "$gp_missing" = 0 ]; then
          report OK "tree gp" "ready (PC/SC base + Java runtime + gp.jar)"
        else
          report MISS "tree gp" "missing PC/SC/Java/gp.jar pieces above"
          missing=1
        fi
        ;;
      pygp)
        if [ "$os_ok" = 1 ] && [ "$pcsc_missing" = 0 ] && [ "$py_missing" = 0 ]; then
          report OK "tree pygp" "ready (PC/SC base + Python/pygp/pysatochip)"
        else
          report MISS "tree pygp" "missing PC/SC/Python pieces above"
          missing=1
        fi
        ;;
      cap)
        if [ "$cap_missing" = 0 ]; then
          if [ "$cap_jdk_warn" = 1 ]; then
            report WARN "tree cap" "tools present (best effort; JDK warning above)"
          else
            report OK "tree cap" "ready (JDK/javac/ant + ant-javacard.jar + jc304_kit)"
          fi
        else
          report MISS "tree cap" "missing CAP build tools/inputs above"
          missing=1
        fi
        ;;
    esac
  done
  echo "Note: Java/GP and CAP-build trees are optional; the pinned prebuilt CAP provisioning flow needs only the pygp tree."

  if [ "$STRICT" = 1 ]; then
    local strict_missing=0
    for t in "${STRICT_TREES[@]}"; do
      case "$t" in
        gp) [ "$os_ok" = 1 ] && [ "$pcsc_missing" = 0 ] && [ "$gp_missing" = 0 ] || strict_missing=1 ;;
        pygp) [ "$os_ok" = 1 ] && [ "$pcsc_missing" = 0 ] && [ "$py_missing" = 0 ] || strict_missing=1 ;;
        cap) [ "$cap_missing" = 0 ] || strict_missing=1 ;;
      esac
    done
    [ "$strict_missing" = 0 ] && return 0
    return 1
  fi
  return 0
}

if [ "$MODE" = "install" ]; then
  install_trees
  exit $?
fi

check_only
exit $?
