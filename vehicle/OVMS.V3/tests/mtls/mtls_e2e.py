#!/usr/bin/env python3
"""mTLS e2e validation over the OVMS console (QEMU or a device).

Phases (argv[1]):
  happy     install the CA, the client certificate/key and the webserver
            certificate into /store, reload the trust list, connect server v3
            over TLS (mTLS + MQTT5): expect the mTLS log line, MQTT login and
            alias evidence. Then remove the client key and confirm the broker
            rejects the module cleanly and it recovers when the key is back.
  modfail   connect against a broker whose server certificate is untrusted
            (mosq_wrongca.conf) or has a mismatched SAN (mosq_wrongsan.conf):
            the module must fail its own verification and retry without a
            reboot.
  webinject install only the webserver certificate/key, then `module reset`
            (the runner waits for the HTTPS bind and fetches the web UI).
"""
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from ovmsconsole import Console  # noqa: E402

CONSOLE = os.environ.get('OVMS_CONSOLE', 'tcp:127.0.0.1:5555')
BROKER = os.environ.get('OVMS_MODULE_BROKER', '10.0.2.2')
PKI = os.environ.get('OVMS_PKI_DIR', os.path.join(HERE, '..', 'work', 'pki'))
WORK = os.environ.get('OVMS_WORK', os.path.join(HERE, '..', 'work'))

con = Console(CONSOLE, os.path.join(WORK, 'mtls_console.log'))


def inject(ca=False, client=False, web=False):
    con.run('vfs mkdir -p /store/tls')
    con.run('vfs mkdir -p /store/trustedca')
    if ca:
        con.write_pem(os.path.join(PKI, 'ca.crt'),
                      '/store/trustedca/test-ca.pem')
    if client:
        con.write_pem(os.path.join(PKI, 'client.crt'),
                      '/store/tls/serverv3_client.crt')
        con.write_pem(os.path.join(PKI, 'client.key'),
                      '/store/tls/serverv3_client.key')
    if web:
        con.write_pem(os.path.join(PKI, 'wsserver.crt'),
                      '/store/tls/webserver.crt')
        con.write_pem(os.path.join(PKI, 'wsserver.key'),
                      '/store/tls/webserver.key')
    if ca:
        out = con.run('tls trust reload')
        print(out.decode('latin-1', 'replace')[-200:], flush=True)


def phase_happy():
    con.connect()
    print(f'connected to {CONSOLE}, phase=happy', flush=True)
    ok, _ = con.wait_for(b'OVMS#', 300, 'boot prompt')
    if not ok:
        sys.exit(1)
    con.settle()
    inject(ca=True, client=True, web=True)
    con.run('config set auto init no')
    con.run('config set vehicle id qemu01')
    con.run(f'config set server.v3 server {BROKER}')
    con.run('config set server.v3 port 8884')
    con.run('config set server.v3 tls yes')
    con.run('config set server.v3 mqtt5 yes')
    con.run('server v3 start')

    ok1, _ = con.wait_for(b'Using MQTT mTLS client certificate authentication',
                          90, 'C4: client certificate presented')
    ok2, _ = con.wait_for(b'OVMS V3 MQTT login successful',
                          300, 'C4/C5: MQTT login over TLS (handshake included)')
    out = con.run('server v3 status')
    connected = b'State: Connected' in out

    con.run('server v3 update all')
    time.sleep(3)
    con.run('server v3 update all')
    time.sleep(3)
    buf, _ = con.pump_until(b'', b'NEVER', 5)
    text = buf.decode('latin-1', 'replace')
    empties = [l for l in text.splitlines()
               if 'mg_mqtt_pub' in l and '[] <- [' in l]
    print(f'--- C5: {len(empties)} empty-topic (aliased) publishes seen', flush=True)

    # C6: broker requires the client certificate; take the key away.
    con.run('server v3 stop')
    con.run('vfs mv /store/tls/serverv3_client.key /store/tls/serverv3_client.key.off')
    con.run('server v3 start')
    okf, _ = con.wait_for(b'Connection failed',
                          300, 'C6: handshake rejected without client certificate')
    con.run('server v3 status')
    print('--- C6: console responsive after rejection', flush=True)

    # Restore: must reconnect cleanly.
    con.run('server v3 stop')
    con.run('vfs mv /store/tls/serverv3_client.key.off /store/tls/serverv3_client.key')
    con.run('server v3 start')
    okr, _ = con.wait_for(b'OVMS V3 MQTT login successful',
                          300, 'C6: reconnect after key restore')
    con.close()

    print('=== VERDICT happy ===', flush=True)
    print(f'  mTLS log line:        {"PASS" if ok1 else "FAIL"}', flush=True)
    print(f'  MQTT login over TLS:  {"PASS" if ok2 and connected else "FAIL"}', flush=True)
    print(f'  aliasing over TLS:    {"PASS" if len(empties) >= 10 else "FAIL"} ({len(empties)})', flush=True)
    print(f'  rejection w/o cert:   {"PASS" if okf else "FAIL"}', flush=True)
    print(f'  recovery w/ cert:     {"PASS" if okr else "FAIL"}', flush=True)
    ok = ok1 and ok2 and connected and len(empties) >= 10 and okf and okr
    print(f'  RESULT: {"PASS" if ok else "FAIL"}', flush=True)
    sys.exit(0 if ok else 1)


def phase_modfail():
    con.connect()
    print(f'connected to {CONSOLE}, phase=modfail', flush=True)
    ok, _ = con.wait_for(b'OVMS#', 300, 'boot prompt')
    if not ok:
        sys.exit(1)
    con.settle()
    inject(ca=True, client=False)
    con.run('config set auto init no')
    con.run('config set vehicle id qemu01')
    con.run(f'config set server.v3 server {BROKER}')
    con.run('config set server.v3 port 8884')
    con.run('config set server.v3 tls yes')
    con.run('server v3 start')
    okf, _ = con.wait_for(b'Connection failed',
                          300, 'C2/C3: module-side certificate verification failure')
    buf, hit = con.pump_until(b'', b'NEVER', 2)
    spurious = b'OVMS V3 MQTT login successful' in buf
    con.run('server v3 status')
    con.close()
    print('=== VERDICT modfail ===', flush=True)
    print(f'  verification failure:  {"PASS" if okf else "FAIL"}', flush=True)
    print(f'  no spurious login:     {"PASS" if not spurious else "FAIL"}', flush=True)
    ok = okf and not spurious
    print(f'  RESULT: {"PASS" if ok else "FAIL"}', flush=True)
    sys.exit(0 if ok else 1)


def phase_webinject():
    con.connect()
    print(f'connected to {CONSOLE}, phase=webinject', flush=True)
    ok, _ = con.wait_for(b'OVMS#', 300, 'boot prompt')
    if not ok:
        sys.exit(1)
    con.settle()
    inject(ca=False, client=False, web=True)
    # The webserver binds its HTTPS listener at boot; the store keeps the
    # injected certificate, so a soft reset brings it up on both QEMU and a
    # physical device.
    con.run('module reset')
    con.close()
    print('=== webinject done (module resetting; runner waits for the bind) ===',
          flush=True)


PHASES = {
    'happy': phase_happy,
    'modfail': phase_modfail,
    'webinject': phase_webinject,
}

if __name__ == '__main__':
    if any(a in ('-h', '--help', '-?') for a in sys.argv[1:]):
        print(__doc__.strip())
        sys.exit(0)
    name = sys.argv[1] if len(sys.argv) > 1 else 'happy'
    phase = PHASES.get(name)
    if phase is None:
        print(f'unknown phase {name!r} (happy|modfail|webinject)', flush=True)
        sys.exit(2)
    phase()
