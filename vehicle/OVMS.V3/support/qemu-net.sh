#!/usr/bin/env bash
# Boot the OVMS module under QEMU with the console services reachable from
# the host. The default mode wraps idf.py qemu (which builds the app, merges
# the flash image and generates the efuse image); --serial-tcp runs QEMU
# directly with the console on a TCP socket for scripted use.
#
# Usage:
#   support/qemu-net.sh [options] [idf.py qemu arguments]
#
# Options handled here (everything else is passed to idf.py qemu):
#
#   --hostfwd SPEC        add a host forward to the QEMU user-mode NIC; may be
#                         repeated. SPEC is the value after hostfwd=, e.g.
#                         tcp:127.0.0.1:3333-:3333
#   --no-default-hostfwd  do not add the default SSH/telnet/web forwards
#   --serial-tcp [PORT]   scripted mode: run QEMU directly with the guest
#                         console on tcp:127.0.0.1:PORT (default 5555) instead
#                         of stdio. This bypasses idf.py qemu: the flash image
#                         is merged with "idf.py merge-bin" (or taken from
#                         --flash-file) and the target's default efuse image
#                         is generated as needed. QEMU replaces this script,
#                         so signals sent to it reach QEMU directly.
#   --gdb / -d            passed to idf.py qemu; in --serial-tcp mode the
#                         gdbstub is added here instead (QEMU starts halted).
#
#   The serial console stays interactive on stdio in the default mode, as
#   with plain "idf.py qemu". This script only injects --qemu-extra-args with
#   the NIC forwards, and skips that if you pass your own --qemu-extra-args.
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
#                                  and .key - see tests/README.md, mTLS suite)
#
# Environment:
#   IDF_PATH          ESP-IDF checkout (needed for the default / interactive
#                     idf.py modes; --serial-tcp with --flash-file runs the
#                     QEMU binary directly and works without it)
#   IDF_TOOLS_PATH    tools location, passed through to IDF
#   OVMS_QEMU         qemu-system-xtensa binary to use; its directory is
#                     prepended to PATH so idf.py qemu picks it up too
#   OVMS_HOSTFWD      replace the default hostfwd list (comma-separated
#                     hostfwd=... entries, as passed to QEMU)
#   OVMS_QEMU_EXTRA   additional QEMU arguments appended verbatim
#   OVMS_SERIAL_PORT  default --serial-tcp port (5555)
#   OVMS_QEMU_EFUSE   efuse image for --serial-tcp
#                     (tests/work/qemu_efuse.bin)
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
PROJ="$HERE/.."

usage() {
  cat <<'EOF'
Boot the OVMS module under QEMU with the console services on the host.

Usage: support/qemu-net.sh [options] [idf.py qemu arguments]

Options:
  --hostfwd SPEC        add a host forward (repeatable), e.g.
                        tcp:127.0.0.1:3333-:3333
  --no-default-hostfwd  skip the default ssh/telnet/web forwards
  --serial-tcp [PORT]   run QEMU directly with the console on a TCP socket
                        (default port 5555) instead of stdio
  --flash-file IMAGE    boot an existing merged image (keeps its store)
  --gdb, -d             add the gdbstub; QEMU starts halted
  -h, --help, -?        show this help

Anything else is passed to "idf.py qemu".

Environment:
  IDF_PATH          ESP-IDF checkout (not needed for --serial-tcp with
                    --flash-file)
  IDF_TOOLS_PATH    ESP-IDF tools directory
  OVMS_QEMU         qemu-system-xtensa binary to use
  OVMS_HOSTFWD      replace the default hostfwd list
  OVMS_QEMU_EXTRA   additional QEMU arguments
  OVMS_SERIAL_PORT  default --serial-tcp port (5555)
  OVMS_QEMU_EFUSE   efuse image for --serial-tcp

Default mode forwards ssh :2222, telnet :2323, web :8080 and https :8443.
EOF
}

HOSTFWD_EXTRA=()
DEFAULT_FWD=1
SERIAL_TCP=0
SERIAL_PORT=${OVMS_SERIAL_PORT:-5555}
FLASH_FILE=""
GDB=0
IDF_ARGS=()
while [ $# -gt 0 ]; do
  case "$1" in
    -h|--help|-\?)
      usage
      exit 0
      ;;
    --hostfwd)
      [ $# -ge 2 ] || { echo "--hostfwd needs an argument" >&2; exit 2; }
      HOSTFWD_EXTRA+=("$2")
      shift 2
      ;;
    --hostfwd=*)
      HOSTFWD_EXTRA+=("${1#--hostfwd=}")
      shift
      ;;
    --no-default-hostfwd)
      DEFAULT_FWD=0
      shift
      ;;
    --serial-tcp)
      SERIAL_TCP=1
      if [ $# -ge 2 ] && [[ "$2" =~ ^[0-9]+$ ]]; then
        SERIAL_PORT=$2
        shift 2
      else
        shift
      fi
      ;;
    --serial-tcp=*)
      SERIAL_TCP=1
      SERIAL_PORT=${1#--serial-tcp=}
      shift
      ;;
    --flash-file)
      [ $# -ge 2 ] || {
        echo "--flash-file needs an argument" >&2
        exit 2
      }
      FLASH_FILE=$2
      IDF_ARGS+=("$1" "$2")
      shift 2
      ;;
    --flash-file=*)
      FLASH_FILE=${1#--flash-file=}
      IDF_ARGS+=("$1")
      shift
      ;;
    --gdb|-d)
      GDB=1
      IDF_ARGS+=("$1")
      shift
      ;;
    *)
      IDF_ARGS+=("$1")
      shift
      ;;
  esac
done

# ESP-IDF is only needed for the idf.py paths: the interactive launcher and
# merging a fresh flash image. --serial-tcp with --flash-file runs the QEMU
# binary directly.
HAVE_IDF=0
if [ -n "${IDF_PATH:-}" ]; then
  if [ -n "${IDF_TOOLS_PATH:-}" ]; then
    export IDF_TOOLS_PATH
  fi
  # shellcheck disable=SC1091
  . "$IDF_PATH/export.sh" >/dev/null
  HAVE_IDF=1
fi

# export.sh puts the IDF toolchain first on PATH; re-assert a caller-supplied
# QEMU build afterwards so both this script and idf.py qemu pick it.
if [ -n "${OVMS_QEMU:-}" ]; then
  PATH="$(cd "$(dirname "$OVMS_QEMU")" && pwd):$PATH"
  export PATH
fi

QEMU_BIN=$(command -v qemu-system-xtensa || true)

# Warn about the known-broken QEMU build (see tests/README.md).
if [ -n "$QEMU_BIN" ] && \
   "$QEMU_BIN" --version 2>/dev/null | head -1 | grep -q "20260417"; then
  echo "WARNING: this QEMU build (esp_develop_9.2.2_20260417) has broken ESP32"
  echo "flash emulation - the store partition will fail to mount. Use a build"
  echo "from esp_develop_9.2.2_20261109 or newer, or check a binary with:"
  echo "  tests/probe_qemu.sh <path-to-qemu-system-xtensa>"
  echo
fi

# The ESP-IDF QEMU integration hardcodes the gdbstub to host port 3333.
if [ "$GDB" = 1 ]; then
  for f in "${HOSTFWD_EXTRA[@]}"; do
    case "$f" in
      *:3333-*)
        echo "hostfwd '$f' collides with the QEMU gdbstub on host port 3333;" \
             "use a different host port" >&2
        exit 1
        ;;
    esac
  done
fi

HOSTFWD=${OVMS_HOSTFWD:-}
if [ "$DEFAULT_FWD" = 1 ] && [ -z "${OVMS_HOSTFWD:-}" ]; then
  HOSTFWD="hostfwd=tcp:127.0.0.1:2222-:22,hostfwd=tcp:127.0.0.1:2323-:23,hostfwd=tcp:127.0.0.1:8080-:80,hostfwd=tcp:127.0.0.1:8443-:443"
fi
for f in "${HOSTFWD_EXTRA[@]}"; do
  if [ -n "$HOSTFWD" ]; then
    HOSTFWD="$HOSTFWD,hostfwd=$f"
  else
    HOSTFWD="hostfwd=$f"
  fi
done
NIC="user,model=open_eth"
if [ -n "$HOSTFWD" ]; then
  NIC="$NIC,$HOSTFWD"
fi

cd "$PROJ"

# Scripted mode: QEMU directly, console on a TCP socket. idf.py qemu only
# offers a stdio console in the foreground, which a test driver cannot use.
if [ "$SERIAL_TCP" = 1 ]; then
  if [ -z "$QEMU_BIN" ]; then
    echo "qemu-system-xtensa not found; set OVMS_QEMU or source export.sh" >&2
    exit 1
  fi
  if [ -z "$FLASH_FILE" ]; then
    if [ "$HAVE_IDF" = 0 ]; then
      echo "--serial-tcp without --flash-file needs IDF_PATH for idf.py merge-bin" >&2
      exit 1
    fi
    FLASH_FILE="$PROJ/build/qemu_flash.bin"
    FLASHSIZE=$(sed -n 's/^CONFIG_ESPTOOLPY_FLASHSIZE="\([^"]*\)".*/\1/p' \
      "$PROJ/sdkconfig" | head -1)
    [ -n "$FLASHSIZE" ] || FLASHSIZE=16MB
    idf.py merge-bin --fill-flash-size "$FLASHSIZE" -o "$FLASH_FILE" >/dev/null
  fi
  if [ ! -f "$FLASH_FILE" ]; then
    echo "flash image not found: $FLASH_FILE" >&2
    exit 1
  fi

  EFUSE=${OVMS_QEMU_EFUSE:-$PROJ/tests/work/qemu_efuse.bin}
  if [ ! -f "$EFUSE" ]; then
    python3 "$PROJ/tests/gen_efuse.py" "$EFUSE" >/dev/null
  fi

  GDB_ARGS=()
  if [ "$GDB" = 1 ]; then
    GDB_ARGS+=(-gdb tcp::3333 -S)
    echo "gdbstub on tcp:127.0.0.1:3333; QEMU waits for the debugger"
  fi

  echo "serial console: tcp:127.0.0.1:$SERIAL_PORT"
  exec "$QEMU_BIN" -M esp32 -m 4M \
    -drive "file=$FLASH_FILE,if=mtd,format=raw" \
    -drive "file=$EFUSE,if=none,format=raw,id=efuse" \
    -global driver=nvram.esp32.efuse,property=drive,value=efuse \
    -global driver=timer.esp32.timg,property=wdt_disable,value=true \
    -nic "$NIC" \
    ${GDB_ARGS[@]+"${GDB_ARGS[@]}"} \
    -chardev "socket,id=ser0,host=127.0.0.1,port=$SERIAL_PORT,server=on,wait=off" \
    -serial chardev:ser0 -display none -monitor none
fi

if [ "$HAVE_IDF" = 0 ]; then
  echo "IDF_PATH is not set - point it at your ESP-IDF checkout, e.g."
  echo "  export IDF_PATH=\$HOME/esp/esp-idf"
  exit 1
fi

# Pass the caller's own --qemu-extra-args through untouched.
OWN_EXTRA=0
for arg in "${IDF_ARGS[@]}"; do
  if [ "$arg" = "--qemu-extra-args" ] || [[ "$arg" == --qemu-extra-args=* ]]; then
    OWN_EXTRA=1
  fi
done

if [ "$OWN_EXTRA" = 1 ]; then
  if [ "${#HOSTFWD_EXTRA[@]}" -gt 0 ]; then
    echo "NOTE: own --qemu-extra-args given; --hostfwd was not applied." >&2
  fi
  idf.py qemu "${IDF_ARGS[@]}"
  exit $?
fi

EXTRA_ARGS="-nic $NIC"
if [ -n "${OVMS_QEMU_EXTRA:-}" ]; then
  EXTRA_ARGS="${EXTRA_ARGS} ${OVMS_QEMU_EXTRA}"
fi

echo "SSH     : ssh -p 2222 ovms@127.0.0.1   (any password until one is set)"
echo "telnet  : telnet 127.0.0.1 2323"
echo "web UI  : http://127.0.0.1:8080/   (https on :8443 once a cert is installed)"
echo
idf.py qemu --qemu-extra-args="$EXTRA_ARGS" "${IDF_ARGS[@]}"
