#!/usr/bin/env bash
# Reproduce the ESP-IDF openeth/esp_netif boot-race crash under QEMU: a
# host client hammering the forwarded web port during boot delivers frames
# the moment the emulated MAC enables RX; one landing while lwIP
# netif_add() has cleared the netif client data panics the module. Root
# cause, scope and hardware immunity: README QEMU notes, esp-idf issue
# draft in tests/work/.
#
# Usage: bash tests/openeth_boot_race_repro.sh [n_boots]
# Env:   OVMS_QEMU, OVMS_QEMU_IMAGE, OVMS_QEMU_EFUSE as for the suites.
# Scratch (per-boot image copies, console log) goes to tests/work/.

usage() {
  cat <<'EOF'
Reproduce the ESP-IDF openeth/esp_netif RX boot-race crash under QEMU.

Usage: openeth_boot_race_repro.sh [n_boots] [-h|--help|-?]

  n_boots           boots to try (default 3); stops at the first crash
  -h, --help, -?    show this help

Hammers the forwarded web port from t=0 so a frame lands while the netif is
being added, then symbolizes the panic. Exits 3 when a crash reproduces.

Environment:
  OVMS_QEMU         qemu-system-xtensa binary (default from PATH)
  OVMS_QEMU_IMAGE   merged image (default tests/work/flash_image.bin)
  OVMS_QEMU_EFUSE   efuse blob (default tests/work/qemu_efuse.bin)
EOF
}

case "${1:-}" in
  -h|--help|-\?) usage; exit 0 ;;
esac

set -u
TESTS=$(cd "$(dirname "$0")" && pwd)
WORK="$TESTS/work"
QEMU=${OVMS_QEMU:-qemu-system-xtensa}
IMAGE=${OVMS_QEMU_IMAGE:-$WORK/flash_image.bin}
EFUSE=${OVMS_QEMU_EFUSE:-$WORK/qemu_efuse.bin}
ELF="$TESTS/../build/ovms3.elf"
A2L=$(ls /home/ovms3/.espressif/tools/xtensa-esp-elf/*/xtensa-esp-elf/bin/xtensa-esp32-elf-addr2line 2>/dev/null | sort | tail -1)
NBOOTS=${1:-3}

reproduced=0
for boot in $(seq 1 "$NBOOTS"); do
  cp -f "$IMAGE" "$WORK/openeth_crash_flash.bin"
  pkill -f "qemu-system-xtensa -M esp32" 2>/dev/null
  sleep 1
  rm -f "$WORK/openeth_crash_console.log"

  "$QEMU" -M esp32 -m 4M \
    -drive file="$WORK/openeth_crash_flash.bin",if=mtd,format=raw \
    -drive file="$EFUSE",if=none,format=raw,id=efuse \
    -global driver=nvram.esp32.efuse,property=drive,value=efuse \
    -global driver=timer.esp32.timg,property=wdt_disable,value=true \
    -nic user,model=open_eth,hostfwd=tcp:127.0.0.1:8080-:80 \
    -chardev socket,id=ser0,host=127.0.0.1,port=5555,server=on,wait=off \
    -serial chardev:ser0 -display none -monitor none \
    >"$WORK/openeth_crash_qemu.log" 2>&1 &
  QPID=$!

  echo "boot $boot/$NBOOTS: hammering 127.0.0.1:8080 from t=0, watching the console..."
  python3 - <<'PYEOF'
import re
import socket
import subprocess
import sys
import threading
import time

WORK = '/home/ovms3/esp/Open-Vehicle-Monitoring-System-3/vehicle/OVMS.V3/tests/work'
ELF = WORK + '/../build/ovms3.elf'
LOG = WORK + '/openeth_crash_console.log'

# addr2line: newest installed xtensa toolchain
import glob
cands = sorted(glob.glob('/home/ovms3/.espressif/tools/xtensa-esp-elf/'
                         '*/xtensa-esp-elf/bin/xtensa-esp32-elf-addr2line'))
A2L = cands[-1] if cands else None

log = open(LOG, 'wb')
stop = threading.Event()

def hammer():
    # "browser tab on steroids": short TCP connects every 200 ms from t=0,
    # so slirp has a frame backlog ready the moment the MAC enables RX.
    while not stop.is_set():
        try:
            c = socket.create_connection(('127.0.0.1', 8080), timeout=1)
            c.sendall(b'GET / HTTP/1.0\r\n\r\n')
            try:
                c.recv(64)
            except OSError:
                pass
            c.close()
        except OSError:
            pass
        stop.wait(0.2)

threading.Thread(target=hammer, daemon=True).start()

s = None
deadline = time.time() + 30
while time.time() < deadline and s is None:
    try:
        s = socket.create_connection(('127.0.0.1', 5555), timeout=3)
        s.settimeout(1.0)
    except OSError:
        time.sleep(0.5)
if s is None:
    stop.set()
    print('NOSERIAL: is another QEMU holding the ports?', flush=True)
    sys.exit(1)

buf = b''
end = time.time() + 420
crash = False
attached = 0

while time.time() < end:
    try:
        d = s.recv(4096)
        if d:
            buf += d
            log.write(d)
            log.flush()
    except socket.timeout:
        pass
    if b'Guru Meditation' in buf:
        crash = True
        time.sleep(20)  # let the panic dump + reboot banner finish
        try:
            while True:
                d = s.recv(4096)
                if not d:
                    break
                log.write(d)
                log.flush()
        except (socket.timeout, OSError):
            pass
        break
    if not attached and b'ethernet attached to netif' in buf:
        # netif bring-up is the danger zone; past it this boot is clean.
        attached = time.time() + 90
    if attached and time.time() > attached:
        break

stop.set()

if crash:
    text = buf.decode('utf-8', 'replace')
    m = re.search(r'Backtrace:((?:\s+0x[0-9a-f]+:0x[0-9a-f]+)+)', text)
    if m and A2L:
        addrs = [tok.split(':')[0] for tok in m.group(1).split()]
        out = subprocess.run([A2L, '-pfiaCe', ELF] + addrs[:8],
                             capture_output=True, text=True)
        print('=== symbolized backtrace ===', flush=True)
        print(out.stdout, flush=True)
    print('CRASH', flush=True)
    sys.exit(3)

print('CLEAN' if attached else 'TIMEOUT', flush=True)
sys.exit(0)
PYEOF
  rc=$?
  kill "$QPID" 2>/dev/null
  sleep 2
  kill -9 "$QPID" 2>/dev/null
  wait "$QPID" 2>/dev/null

  if [ "$rc" = "3" ]; then
    reproduced=1
    echo "boot $boot: CRASH reproduced"
    break
  fi
  echo "boot $boot: no crash (rc=$rc)"
done

echo
if [ "$reproduced" = "1" ]; then
  echo "=== panic block ==="
  grep -a -B2 -A16 "Guru Meditation" "$WORK/openeth_crash_console.log" | head -40
  echo
  echo "=== bring-up context before the panic ==="
  grep -a -E "qemu-eth|netif_glue|RX frame dropped|attached to netif|link up" \
    "$WORK/openeth_crash_console.log" | tail -10
else
  echo "no crash in $NBOOTS boot(s) - either the upstream fix is in, or"
  echo "the window was missed; retry before drawing conclusions."
fi
