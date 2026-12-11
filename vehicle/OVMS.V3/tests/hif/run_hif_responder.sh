#!/usr/bin/env bash
# Ioniq 5 poll-loop rig: boot the module under QEMU, load the I5 vehicle,
# start the CAN-over-TCP bridge in simulate mode (can log tcpserver) and
# run the live UDS responder (hif_responder.py). The check then "drives
# the car" from the responder's web API and verifies the module's metrics
# follow: v.e.on, v.p.speed, v.b.soc.
#
#   bash tests/hif/run_hif_responder.sh            # end-to-end check
#   bash tests/hif/run_hif_responder.sh --keep     # leave the rig running
#   bash tests/hif/run_hif_responder.sh --gdb      # start halted for idf.py gdb
#
# With --keep the rig stays up (default http://127.0.0.1:8090) to play with
# the module interactively; Ctrl-C tears everything down. The module's own
# services stay reachable through qemu-net.sh's standard forwards while the
# rig runs (web :8080, https :8443, ssh :2222, telnet :2323). With
# --gdb the CAN bridge moves to host port 13333, because the gdbstub owns
# 3333; attach with "idf.py gdb" and continue.
#
# QEMU is started through support/qemu-net.sh --serial-tcp, so the module
# console is on tcp:127.0.0.1:5555 (OVMS_HIF_CONSOLEPORT) for the driver.
#
# Environment:
#   OVMS_QEMU            qemu-system-xtensa binary (default: PATH)
#   OVMS_QEMU_IMAGE      source merged image (default tests/work/flash_image.bin)
#   OVMS_QEMU_EFUSE      efuse blob (default tests/work/qemu_efuse.bin)
#   OVMS_HIF_CANPORT     host port for the CAN bridge (3333, or 13333 with --gdb)
#   OVMS_HIF_WEBPORT     responder web UI port (8090)
#   OVMS_HIF_CONSOLEPORT module console port (5555)

usage() {
  cat <<'EOF'
Boot the module under QEMU and check the Ioniq 5 poll loop end to end.

Usage: run_hif_responder.sh [--keep] [--gdb] [-h|--help|-?]

  --keep           leave the rig running for interactive use (Ctrl-C stops)
  --gdb, -d        start QEMU halted for idf.py gdb; CAN bridge moves to 13333
  -h, --help, -?   show this help

Loads vehicle I5, starts the CAN-over-TCP bridge and the live UDS responder,
then drives the car and checks v.e.on, v.p.speed and v.b.soc.

Environment:
  OVMS_QEMU            qemu-system-xtensa binary (default: PATH)
  OVMS_QEMU_IMAGE      source merged image (default tests/work/flash_image.bin)
  OVMS_QEMU_EFUSE      efuse blob (default tests/work/qemu_efuse.bin)
  OVMS_HIF_CANPORT     host port for the CAN bridge (3333, 13333 with --gdb)
  OVMS_HIF_WEBPORT     responder web UI port (8090)
  OVMS_HIF_CONSOLEPORT module console port (5555)
EOF
}

set -u
TESTS=$(cd "$(dirname "$0")/.." && pwd)
V3=$(cd "$TESTS/.." && pwd)
WORK="$TESTS/work"
IMAGE="$WORK/hif_flash.bin"
IMAGE_SRC=${OVMS_QEMU_IMAGE:-$WORK/flash_image.bin}
CANPORT=${OVMS_HIF_CANPORT:-3333}
WEBPORT=${OVMS_HIF_WEBPORT:-8090}
CONSOLEPORT=${OVMS_HIF_CONSOLEPORT:-5555}
GDB=0

for arg in "$@"; do
  case "$arg" in
    -h|--help|-\?)
      usage
      exit 0
      ;;
    --keep)
      export HIF_KEEP=1
      ;;
    --gdb|-d)
      GDB=1
      ;;
  esac
done

if [ "$GDB" = 1 ] && [ "$CANPORT" = "3333" ]; then
  if [ -n "${OVMS_HIF_CANPORT:-}" ]; then
    echo "gdb uses host port 3333; set OVMS_HIF_CANPORT to another port," \
         "e.g. 13333" >&2
    exit 1
  fi
  CANPORT=13333
  echo "gdb uses host port 3333; CAN bridge host port moved to 13333"
fi

QEMU_ARGS=(--serial-tcp "$CONSOLEPORT"
           --hostfwd "tcp:127.0.0.1:${CANPORT}-:${CANPORT}"
           --flash-file "$IMAGE")
if [ "$GDB" = 1 ]; then
  QEMU_ARGS+=(--gdb)
fi

cp -f "$IMAGE_SRC" "$IMAGE"
pkill -f "qemu-system-xtensa -M esp32" 2>/dev/null
sleep 1
rm -f "$WORK/hif_console.log"

bash "$V3/support/qemu-net.sh" "${QEMU_ARGS[@]}" \
  >"$WORK/hif_qemu.log" 2>&1 &
QPID=$!

HIF_TESTS="$TESTS" HIF_CANPORT="$CANPORT" HIF_WEBPORT="$WEBPORT" \
HIF_CONSOLEPORT="$CONSOLEPORT" \
python3 - <<'PYEOF'
import json
import os
import re
import subprocess
import sys
import time
import urllib.request

TESTS = os.environ['HIF_TESTS']
CANPORT = os.environ['HIF_CANPORT']
WEBPORT = os.environ['HIF_WEBPORT']
CONSOLEPORT = os.environ['HIF_CONSOLEPORT']

sys.path.insert(0, TESTS)
from ovmsconsole import Console

con = Console('tcp:127.0.0.1:%s' % CONSOLEPORT, TESTS + '/work/hif_console.log')
con.connect()
if not con.wait_for(b'OVMS#', 300, 'boot prompt'):
    print('FAIL: no boot prompt')
    sys.exit(1)
con.settle()
time.sleep(3)

for cmd in ('vehicle module I5',
            'can can1 start active 500000',
            'can log start tcpserver simulate crtd tcp://0.0.0.0:%s' % CANPORT):
    out = con.run(cmd, timeout=120)
    print('>> %s' % cmd, flush=True)
    if out:
        print('   %s' % str(out).strip()[:160], flush=True)
    time.sleep(1)

resp = subprocess.Popen(
    [sys.executable, TESTS + '/hif/hif_responder.py',
     '--can-port', CANPORT, '--web-port', WEBPORT])

deadline = time.time() + 30
connected = False
while time.time() < deadline:
    try:
        j = json.load(urllib.request.urlopen(
            'http://127.0.0.1:%s/api/state' % WEBPORT, timeout=2))
        if j['stats']['connected']:
            connected = True
            break
    except Exception:
        pass
    time.sleep(1)
if not connected:
    print('FAIL: responder never connected to the module bridge')
    resp.terminate()
    sys.exit(1)

# Wake the vehicle: the I5 stays dormant without a 12V blip, and the
# emulated 12V under QEMU is constant, so polling never starts on its
# own. xhiq waken (CommandWakeup, hif_keep_awake=300) forces five
# minutes of full polling.
print('>> wakeup', flush=True)
out = con.run('xhiq waken', timeout=120)
if out:
    print('   %s' % str(out).strip()[:160], flush=True)

print('responder connected - driving the car (ignition, D, 72 km/h, SoC 55.5)',
      flush=True)

req = urllib.request.Request(
    'http://127.0.0.1:%s/api/set' % WEBPORT,
    data=json.dumps({'ignition': True, 'gear': 'D',
                     'speed': 72, 'soc': 55.5}).encode(),
    headers={'Content-Type': 'application/json'}, method='POST')
urllib.request.urlopen(req, timeout=5).read()

# Ping state polls IGMP bc03 every 2s (ignition -> car on -> running),
# then speed/SoC DIDs refresh at 1-2s. Generous margin for TCG:
time.sleep(90)

status = con.run('can can1 status', timeout=120) or b''
print('can1 status: %s' % str(status).strip()[:400], flush=True)

try:
    j = json.load(urllib.request.urlopen(
        'http://127.0.0.1:%s/api/state' % WEBPORT, timeout=5))
    print('responder stats: %s' % j['stats'], flush=True)
except Exception as e:
    print('responder stats unavailable: %s' % e, flush=True)

metrics = con.run('metrics list', timeout=120) or b''
if isinstance(metrics, bytes):
    metrics = metrics.decode('utf-8', 'replace')


def metric(name):
    m = re.search(r'^' + re.escape(name) + r'[ \t]+(.*)$',
                  str(metrics), re.M)
    return m.group(1).strip() if m else None


def truthy(v):
    return bool(v) and v.split()[0].lower() in ('yes', 'true', '1')


def numeric(v):
    if not v:
        return None
    m = re.match(r'^(-?\d+(?:\.\d+)?)', v.strip())
    return float(m.group(1)) if m else None


on = metric('v.e.on')
spd = metric('v.p.speed')
soc = metric('v.b.soc')
print('module metrics: v.e.on=%r v.p.speed=%r v.b.soc=%r' % (on, spd, soc),
      flush=True)

ok = truthy(on) and numeric(spd) == 72.0 and abs((numeric(soc) or -1) - 55.5) < 1.0

if ok and os.environ.get('HIF_KEEP'):
    print('PASS - rig left running:')
    print('  module:   http://127.0.0.1:8080/   (https :8443)')
    print('            ssh -p 2222 ovms@127.0.0.1 / telnet :2323')
    print('  responder web UI: http://127.0.0.1:%s/' % WEBPORT)
    print('  module console:   tcp://127.0.0.1:%s' % CONSOLEPORT)
    print('  (Ctrl-C here tears everything down)')
    try:
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        pass
    resp.terminate()
    sys.exit(0)

resp.terminate()
print('RESULT: %s' % ('PASS' if ok else 'FAIL'))
sys.exit(0 if ok else 3)
PYEOF
RC=$?

kill "$QPID" 2>/dev/null
sleep 2
kill -9 "$QPID" 2>/dev/null
wait "$QPID" 2>/dev/null

if [ "$RC" = "0" ]; then
  echo "hif responder rig: PASS"
elif [ "$RC" = "3" ]; then
  echo "hif responder rig: FAIL - see $WORK/hif_console.log"
fi
exit $RC
