#!/usr/bin/env python3
"""MQTT5 aliasing e2e, driven over the OVMS console (QEMU or a device).

Assumes the runner has started mosquitto and the byte-capture proxy and that
the module can reach them at OVMS_MODULE_BROKER (10.0.2.2 under QEMU slirp,
the host's LAN IP for a physical device). Configures the module for MQTT5,
connects, transmits all metrics twice (so the same topics are republished
and the second pass must use empty topics + TOPIC_ALIAS), raises two
notifications, then parses the captured wire streams.
"""
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from ovmsconsole import Console  # noqa: E402

CONSOLE = os.environ.get('OVMS_CONSOLE', 'tcp:127.0.0.1:5555')
BROKER = os.environ.get('OVMS_MODULE_BROKER', '10.0.2.2')
WORK = os.environ.get('OVMS_WORK', os.path.join(HERE, '..', 'work'))

if any(a in ('-h', '--help', '-?') for a in sys.argv[1:]):
    print(__doc__.strip())
    sys.exit(0)

con = Console(CONSOLE, os.path.join(WORK, 'mqtt5_console.log'))
con.connect()
print(f'connected to {CONSOLE}', flush=True)

buf, ok = con.pump_until(b'', b'OVMS#', 300)
print(f'--- boot prompt: {"FOUND" if ok else "TIMEOUT"}', flush=True)
if not ok:
    sys.exit(1)
# Let the module get past the boot/auto-init churn before commanding it
# (see Console.settle in tests/ovmsconsole.py).
con.settle()

con.run('config set auto init no')
con.run('config set vehicle id qemu01')
con.run(f'config set server.v3 server {BROKER}')
con.run('config set server.v3 port 11883')
# Pin the transport explicitly: this suite is the plaintext MQTT5 case, and a
# module previously used for the mTLS suite would still have tls configured.
con.run('config set server.v3 tls no')
con.run('config set server.v3 mqtt5 yes')
con.run('server v3 stop')
con.run('server v3 start')

print('--- waiting for MQTT connect (15s) ---', flush=True)
con.pump_until(b'', b'NEVER', 15)

con.run('server v3 status')
con.run('server v3 update all')
time.sleep(3)
con.run('server v3 update all')
time.sleep(3)
con.run('notify raise text info qtest hello-one')
con.run('notify raise text info qtest hello-two')
time.sleep(5)

con.pump_until(b'', b'NEVER', 8)
out = con.run('server v3 status')
connected = b'State: Connected' in out
con.close()

print('=== wire parse ===', flush=True)
res = subprocess.run([sys.executable, os.path.join(HERE, 'mqtt_parse.py'), WORK],
                     cwd=WORK)
ok = (res.returncode == 0) and connected
print(f'--- final status Connected: {"PASS" if connected else "FAIL"}', flush=True)
print(f'RESULT: {"PASS" if ok else "FAIL"}', flush=True)
sys.exit(0 if ok else 1)
