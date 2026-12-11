#!/usr/bin/env bash
# mTLS e2e runner.
#
#   run_mtls.sh happy              (C4/C5/C6 + web certs injected)
#   run_mtls.sh modfail [conf]     broker template: wrongca (default) or wrongsan
#   run_mtls.sh webinject          (W1: HTTPS bind + web UI fetch)
#
# QEMU (defaults): boots QEMU from OVMS_QEMU (if set), forwards host
#   127.0.0.1:8443 to guest 443 for the web check.
# Physical device: OVMS_CONSOLE=serial:/dev/ttyUSB0:115200, OVMS_QEMU unset,
#   OVMS_MODULE_BROKER=<host LAN IP>, OVMS_MODULE_HTTP=https://<module-ip>:443.
#
# Environment (also see run_mqtt5.sh):
#   OVMS_PKI_DIR       test PKI (default tests/work/pki; gen_pki.sh)
#   OVMS_MODULE_HTTP   base URL for the W1 HTTPS fetch

usage() {
  cat <<'EOF'
Run the mTLS end-to-end suite against mosquitto.

Usage: run_mtls.sh [happy|modfail [wrongca|wrongsan]|webinject] [-h|--help|-?]

  happy            install CA/client/webserver certs, connect over mTLS,
                   then verify rejection and recovery without the client key
  modfail [conf]   expect clean failure against an untrusted or wrong-SAN
                   broker certificate (conf: wrongca, the default, or wrongsan)
  webinject        install the webserver certificate, reset, fetch over HTTPS
  -h, --help, -?   show this help

Environment (see run_mqtt5.sh for the shared ones):
  OVMS_PKI_DIR       test PKI (default tests/work/pki; gen_pki.sh)
  OVMS_MODULE_HTTP   base URL for the W1 HTTPS fetch
EOF
}

case "${1:-}" in
  -h|--help|-\?) usage; exit 0 ;;
esac

set -u
PHASE=${1:-happy}
CONF=${2:-wrongca}
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=${OVMS_WORK:-$HERE/../work}
QEMU=${OVMS_QEMU:-}
IMAGE=${OVMS_QEMU_IMAGE:-$WORK/flash_image.bin}
# The guest persists its configuration into the image it boots, so run on a
# per-invocation copy and keep the merged image pristine. The webinject phase
# reboots the module (module reset) and relies on the same copy: the store
# keeps the injected certificates across that reset.
RUNIMAGE="$WORK/flash_run_mtls.bin"
EFUSE=${OVMS_QEMU_EFUSE:-$WORK/qemu_efuse.bin}
CONSOLE=${OVMS_CONSOLE:-tcp:127.0.0.1:5555}
MODULE_BROKER=${OVMS_MODULE_BROKER:-10.0.2.2}
PKI=${OVMS_PKI_DIR:-$WORK/pki}
MODULE_HTTP=${OVMS_MODULE_HTTP:-https://127.0.0.1:8443}

if [ ! -d "$PKI" ]; then
  echo "No PKI at $PKI - run test/gen_pki.sh first"
  exit 1
fi

mkdir -p "$WORK"
rm -f "$WORK/mosq_mtls.log" "$WORK/mtls_console.log"

# Kill a broker left over from an interrupted run of these suites.
pkill -f "mosquitto -c .*work/mosq" 2>/dev/null
sleep 1

case "$PHASE" in
  happy|webinject) TEMPLATE=mosq_mtls.conf.in ;;
  modfail)         TEMPLATE=mosq_$CONF.conf.in ;;
  *) echo "unknown phase $PHASE (happy|modfail|webinject)"; exit 2 ;;
esac

sed "s|@PORT@|8884|;s|@PKIDIR@|$PKI|" "$HERE/$TEMPLATE" > "$WORK/mosq_mtls_runtime.conf"
mosquitto -c "$WORK/mosq_mtls_runtime.conf" >"$WORK/mosq_mtls.log" 2>&1 &
MOSQ=$!
sleep 1
if ! kill -0 "$MOSQ" 2>/dev/null; then
  echo "mosquitto failed to start:"
  cat "$WORK/mosq_mtls.log"
  exit 1
fi

start_qemu() {
  "$QEMU" -M esp32 -m 4M \
    -drive file="$RUNIMAGE",if=mtd,format=raw \
    -drive file="$EFUSE",if=none,format=raw,id=efuse \
    -global driver=nvram.esp32.efuse,property=drive,value=efuse \
    -global driver=timer.esp32.timg,property=wdt_disable,value=true \
    -nic user,model=open_eth,hostfwd=tcp:127.0.0.1:8443-:443 \
    -chardev socket,id=ser0,host=127.0.0.1,port=5555,server=on,wait=off \
    -serial chardev:ser0 -display none -monitor none \
    >>"$WORK/qemu_stdout.log" 2>&1 &
}

QPID=""
if [ -n "$QEMU" ]; then
  pkill -f "qemu-system-xtensa -M esp32" 2>/dev/null
  sleep 1
  cp -f "$IMAGE" "$RUNIMAGE"
  start_qemu
  QPID=$!
fi

OVMS_CONSOLE="$CONSOLE" OVMS_MODULE_BROKER="$MODULE_BROKER" \
  OVMS_PKI_DIR="$PKI" OVMS_WORK="$WORK" \
  python3 "$HERE/mtls_e2e.py" "$PHASE"
RC=$?

if [ "$PHASE" = webinject ]; then
  OVMS_CONSOLE="$CONSOLE" OVMS_WORK="$WORK" python3 "$HERE/web_wait.py"
  WAIT_RC=$?
  echo "=== curl https (W1) ==="
  curl -k --max-time 120 -o "$WORK/w1_page.html" \
    -w "http_status=%{http_code}\n" "$MODULE_HTTP/" || true
  head -c 200 "$WORK/w1_page.html" 2>/dev/null; echo
  RC=$WAIT_RC
fi

[ -n "$QPID" ] && kill "$QPID"
kill "$MOSQ" 2>/dev/null
wait 2>/dev/null

echo "=== broker log (tail) ==="
tail -15 "$WORK/mosq_mtls.log" 2>/dev/null
echo "=== crash markers in console log ==="
grep -c -i "Guru Meditation\|assert failed\|esp_restart\|abort() was called\|Panic has been triggered" "$WORK/mtls_console.log" 2>/dev/null || true
exit $RC
