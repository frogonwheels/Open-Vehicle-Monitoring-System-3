#!/usr/bin/env bash
# Boot the OVMS module under QEMU with the console services reachable from
# the host, on top of idf.py qemu (which builds the app, merges the flash
# image and generates the efuse image).
#
# Usage:
#   contrib/qemu-net.sh [idf.py qemu arguments]
#
#   The serial console stays interactive on stdio, as with plain
#   "idf.py qemu". Any arguments given here are passed through; this script
#   only injects --qemu-extra-args with the port forwards (skipped if you
#   pass your own --qemu-extra-args).
#
#   Use --flash-file IMAGE to boot an existing merged image instead of a
#   freshly generated one: then the module keeps its configuration between
#   runs (a fresh image reformats the store on first boot, ~15 s).
#
# Connect once the module has booted to the OVMS# prompt:
#   ssh -p 2222 ovms@127.0.0.1     SSH console (any password until one is set)
#   telnet 127.0.0.1 2323          telnet console
#   http://127.0.0.1:8080/         web UI
#   https://127.0.0.1:8443/        web UI over TLS (needs /store/tls/webserver.crt
#                                  and .key - see test/README.md, mTLS suite)
#
# Environment:
#   IDF_PATH          ESP-IDF checkout (no default: set it, or source
#                     export.sh yourself and the script will reuse it)
#   IDF_TOOLS_PATH    tools location, passed through to IDF
#   OVMS_HOSTFWD      override the default hostfwd list
#   OVMS_QEMU_EXTRA   additional QEMU arguments appended verbatim
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
PROJ="$HERE/../vehicle/OVMS.V3"

if [ -z "${IDF_PATH:-}" ]; then
  echo "IDF_PATH is not set - point it at your ESP-IDF checkout, e.g."
  echo "  export IDF_PATH=\$HOME/esp/esp-idf"
  exit 1
fi

if [ -n "${IDF_TOOLS_PATH:-}" ]; then
  export IDF_TOOLS_PATH
fi

# Shell out to export.sh for the IDF environment (PATH: idf.py, qemu, tools).
# shellcheck disable=SC1091
. "$IDF_PATH/export.sh" >/dev/null

if ! command -v qemu-system-xtensa >/dev/null 2>&1; then
  echo "qemu-system-xtensa is not on the PATH."
  echo "ESP-IDF v5.5 ships it as an on-request tool:"
  echo "  python3 \"\$IDF_PATH/tools/idf_tools.py\" --non-interactive install qemu-xtensa"
  exit 1
fi

# Warn about the known-broken QEMU build (see test/README.md).
if qemu-system-xtensa --version 2>/dev/null | head -1 | grep -q "20260417"; then
  echo "WARNING: this QEMU build (esp_develop_9.2.2_20260417) has broken ESP32"
  echo "flash emulation - the store partition will fail to mount. Use a build"
  echo "from esp_develop_9.2.2_20261109 or newer, or check a binary with:"
  echo "  test/probe_qemu.sh <path-to-qemu-system-xtensa>"
  echo
fi

HOSTFWD=${OVMS_HOSTFWD:-"hostfwd=tcp:127.0.0.1:2222-:22,hostfwd=tcp:127.0.0.1:2323-:23,hostfwd=tcp:127.0.0.1:8080-:80,hostfwd=tcp:127.0.0.1:8443-:443"}

EXTRA_ARGS="-nic user,model=open_eth,${HOSTFWD}"
if [ -n "${OVMS_QEMU_EXTRA:-}" ]; then
  EXTRA_ARGS="${EXTRA_ARGS} ${OVMS_QEMU_EXTRA}"
fi

cd "$PROJ"

# Pass the caller's own --qemu-extra-args through untouched.
for arg in "$@"; do
  if [ "$arg" = "--qemu-extra-args" ] || [[ "$arg" == --qemu-extra-args=* ]]; then
    exec idf.py qemu "$@"
  fi
done

echo "SSH     : ssh -p 2222 ovms@127.0.0.1   (any password until one is set)"
echo "telnet  : telnet 127.0.0.1 2323"
echo "web UI  : http://127.0.0.1:8080/   (https on :8443 once a cert is installed)"
echo
exec idf.py qemu --qemu-extra-args="$EXTRA_ARGS" "$@"
