#!/usr/bin/env bash
# Fast boot probe: start QEMU on the image, capture ~45s of console,
# report whether the store mounts / wl fails / what crashed.
#   probe_qemu.sh [qemu-binary]     (default: the IDF tool QEMU)

usage() {
  cat <<'EOF'
Boot the merged image under QEMU for ~45 s and summarise the console.

Usage: probe_qemu.sh [qemu-binary] [-h|--help|-?]

  qemu-binary      qemu-system-xtensa to use (default: from PATH)
  -h, --help, -?   show this help

Expects tests/work/flash_image.bin and tests/work/qemu_efuse.bin; boots a
copy, so the merged image is not modified. Reports boot lines, store mount
/ format, wl failures, panics and FPU coprocessor crashes.
EOF
}

case "${1:-}" in
  -h|--help|-\?) usage; exit 0 ;;
esac

set -u
QEMU_BIN=${1:-qemu-system-xtensa}
WORK=$(cd "$(dirname "$0")" && pwd)/work

pkill -f "qemu-system-xtensa -M esp32" 2>/dev/null
sleep 1
rm -f "$WORK/probe_console.log"
# Boot on a copy: the probe boots a blank store and the format run would
# dirty the merged image.
cp -f "$WORK/flash_image.bin" "$WORK/flash_probe.bin"

"$QEMU_BIN" -M esp32 -m 4M \
  -drive file="$WORK/flash_probe.bin",if=mtd,format=raw \
  -drive file="$WORK/qemu_efuse.bin",if=none,format=raw,id=efuse \
  -global driver=nvram.esp32.efuse,property=drive,value=efuse \
  -global driver=timer.esp32.timg,property=wdt_disable,value=true \
  -nic user,model=open_eth \
  -chardev socket,id=ser0,host=127.0.0.1,port=5555,server=on,wait=off \
  -serial chardev:ser0 -display none -monitor none \
  >"$WORK/probe_qemu_stdout.log" 2>&1 &
QPID=$!

python3 - "$WORK/probe_console.log" <<'PYEOF'
import socket
import sys
import time

log = open(sys.argv[1], 'wb')
end = time.time() + 45
s = None
while time.time() < end and s is None:
    try:
        s = socket.create_connection(('127.0.0.1', 5555), timeout=3)
        s.settimeout(1.0)
    except OSError:
        time.sleep(0.5)
if s is None:
    sys.exit(1)
s.settimeout(1.0)
while time.time() < end:
    try:
        d = s.recv(4096)
    except socket.timeout:
        continue
    if not d:
        break
    log.write(d)
    log.flush()
s.close()
PYEOF

kill "$QPID" 2>/dev/null
wait "$QPID" 2>/dev/null

echo "=== boot lines ==="
grep -a -c "cpu_start: Pro cpu start user code" "$WORK/probe_console.log"
echo "=== wl failures ==="
grep -a -c "wl_mount: init" "$WORK/probe_console.log"
echo "=== store mounts ==="
grep -a -c "Mounted /store" "$WORK/probe_console.log"
echo "=== formatting ==="
grep -a -c "Formatting FATFS" "$WORK/probe_console.log"
echo "=== panics ==="
grep -a -c "Panic has been triggered" "$WORK/probe_console.log"
echo "=== FPU coproc crashes ==="
grep -a -c "Coprocessor exception" "$WORK/probe_console.log"
