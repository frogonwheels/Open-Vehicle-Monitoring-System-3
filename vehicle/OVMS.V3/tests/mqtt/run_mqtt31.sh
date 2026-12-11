#!/usr/bin/env bash
# MQTT 3.1.1 default regression: same rig as run_mqtt5.sh, 3.1.1 driver.
# See run_mqtt5.sh for the environment contract.
set -u

usage() {
  cat <<'EOF'
Run the MQTT 3.1.1 default regression suite against mosquitto.

Usage: run_mqtt31.sh [-h|--help|-?]

Same rig and environment as run_mqtt5.sh, but checks that the CONNECT is
protocol level 4, the CONNACK has no MQTT5 properties and no PUBLISH uses
topic aliases.
EOF
}

case "${1:-}" in
  -h|--help|-\?) usage; exit 0 ;;
esac
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=${OVMS_WORK:-$HERE/../work}
QEMU=${OVMS_QEMU:-}
IMAGE=${OVMS_QEMU_IMAGE:-$WORK/flash_image.bin}
# The guest persists its configuration into the image it boots, so run on a
# per-invocation copy and keep the merged image pristine.
RUNIMAGE="$WORK/flash_run_mqtt31.bin"
EFUSE=${OVMS_QEMU_EFUSE:-$WORK/qemu_efuse.bin}
CONSOLE=${OVMS_CONSOLE:-tcp:127.0.0.1:5555}
MODULE_BROKER=${OVMS_MODULE_BROKER:-10.0.2.2}

mkdir -p "$WORK"
rm -f "$WORK"/mqtt_c2b.bin "$WORK"/mqtt_b2c.bin "$WORK"/mosq1884.log \
      "$WORK"/mqtt_proxy.log "$WORK"/mqtt31_console.log

# Kill a broker left over from an interrupted run of these suites.
pkill -f "mosquitto -c .*work/mosq" 2>/dev/null
sleep 1

sed "s|@PORT@|1884|" "$HERE/mosq.conf.in" > "$WORK/mosq_mqtt.conf"
mosquitto -c "$WORK/mosq_mqtt.conf" >"$WORK/mosq1884.log" 2>&1 &
MOSQ=$!
sleep 1

python3 "$HERE/mqtt_proxy.py" >"$WORK/mqtt_proxy.log" 2>&1 &
PROXY=$!
sleep 1

QPID=""
if [ -n "$QEMU" ]; then
  pkill -f "qemu-system-xtensa -M esp32" 2>/dev/null
  sleep 1
  cp -f "$IMAGE" "$RUNIMAGE"
  "$QEMU" -M esp32 -m 4M \
    -drive file="$RUNIMAGE",if=mtd,format=raw \
    -drive file="$EFUSE",if=none,format=raw,id=efuse \
    -global driver=nvram.esp32.efuse,property=drive,value=efuse \
    -global driver=timer.esp32.timg,property=wdt_disable,value=true \
    -nic user,model=open_eth \
    -chardev socket,id=ser0,host=127.0.0.1,port=5555,server=on,wait=off \
    -serial chardev:ser0 -display none -monitor none \
    >"$WORK/qemu_stdout.log" 2>&1 &
  QPID=$!
fi

OVMS_CONSOLE="$CONSOLE" OVMS_MODULE_BROKER="$MODULE_BROKER" \
  python3 "$HERE/mqtt31_e2e.py"
RC=$?

[ -n "$QPID" ] && kill "$QPID"
kill "$PROXY" "$MOSQ" 2>/dev/null
wait 2>/dev/null

echo "=== proxy log ==="
cat "$WORK/mqtt_proxy.log"
exit $RC
