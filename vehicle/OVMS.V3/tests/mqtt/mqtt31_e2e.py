#!/usr/bin/env python3
"""MQTT 3.1.1 default regression check, driven over the OVMS console.

Same flow as the MQTT5 test but with server.v3 mqtt5 disabled: the CONNECT
must be protocol level 4, the CONNACK without MQTT5 properties, and no topic
aliases on any outbound PUBLISH.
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

con = Console(CONSOLE, os.path.join(WORK, 'mqtt31_console.log'))
con.connect()
print(f'connected to {CONSOLE}', flush=True)

buf, ok = con.pump_until(b'', b'OVMS#', 300)
print(f'--- boot prompt: {"FOUND" if ok else "TIMEOUT"}', flush=True)
if not ok:
    sys.exit(1)
# Let the module get past the boot/auto-init churn before commanding it.
con.settle()

con.run('config set auto init no')
con.run('config set vehicle id qemu01')
con.run(f'config set server.v3 server {BROKER}')
con.run('config set server.v3 port 11883')
# Pin the transport explicitly: this suite is the plaintext 3.1.1 case, and a
# module previously used for the mTLS suite would still have tls configured.
con.run('config set server.v3 tls no')
con.run('config set server.v3 mqtt5 no')
con.run('server v3 stop')
con.run('server v3 start')

print('--- waiting for MQTT connect (15s) ---', flush=True)
con.pump_until(b'', b'NEVER', 15)
con.run('server v3 status')
con.run('server v3 update all')
time.sleep(3)
con.run('server v3 update all')
time.sleep(3)
out = con.run('server v3 status')
connected = b'State: Connected' in out
con.close()

print('=== wire parse ===', flush=True)
res = subprocess.run(
    [sys.executable, os.path.join(HERE, 'mqtt_parse.py'), WORK],
    capture_output=True, text=True, cwd=WORK)
print(res.stdout, flush=True)

level4 = 'client protocol level: 4' in res.stdout
no_alias = 'MQTT5 aliasing observed: False' in res.stdout
ok = level4 and no_alias and connected
print(f'--- protocol level 4:  {"PASS" if level4 else "FAIL"}', flush=True)
print(f'--- no aliases:        {"PASS" if no_alias else "FAIL"}', flush=True)
print(f'--- status Connected:  {"PASS" if connected else "FAIL"}', flush=True)
print(f'RESULT: {"PASS" if ok else "FAIL"}', flush=True)
sys.exit(0 if ok else 1)
