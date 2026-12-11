#!/usr/bin/env python3
"""Ioniq 5 / EV6 (OVMS 'I5' vehicle module) live UDS responder + web UI.

Emulates the ECU side of the OVMS Hyundai Ioniq 5 poll table over the
module's CAN-over-TCP bridge:

    [module console] can log start tcpserver simulate crtd tcp://0.0.0.0:<port>

The tcpserver forwards the module's CAN traffic - including the poller's
ISO-TP/UDS requests - to this script, and in simulate mode parses frames
this script sends back, injecting them into the module's CAN stack as
received frames (canformat::Serve -> MyCan.IncomingFrame). That closes the
poll loop with no CAN hardware: works against a module under QEMU
(forward the port with -nic user,hostfwd=tcp:127.0.0.1:<port>-:<port>) and
against a real module alike.

DID payload layouts mirror the decoders in
vehicle/OVMS.V3/components/vehicle_hyundai_ioniq5/src/hif_can_poll.cpp
(the UDS 62 <did> header is stripped by the poller before decoding, so
only the DID data is modelled here). Unmodelled DIDs get a clean UDS
negative response (7F 22 31) so the poller moves on.

Usage:
  python3 hif_responder.py [--can-host H] [--can-port P]
                           [--web-host H] [--web-port P]

Then open http://<web-host>:<web-port>/ and drive the car.
"""

import argparse
import json
import os
import re
import socket
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

RAW = bool(os.environ.get('HIF_RAW'))

# Poll table (request id -> ECU name, response id); vehicle_ioniq_polls
REQUEST_IDS = {
    0x7b3: ('AirCon', 0x7bb),
    0x7e2: ('VMCU', 0x7ea),
    0x7e4: ('BMC', 0x7ec),
    0x7a0: ('BCM', 0x7a8),
    0x770: ('IGMP', 0x778),
    0x7c6: ('CM', 0x7ce),
}
RESPONSE_IDS = {v[1] for v in REQUEST_IDS.values()}

GEAR_CODES = {'P': 0x00, 'N': 0x06, 'D': 0x05, 'R': 0x07}

DEFAULT_STATE = {
    'ignition': False,
    'gear': 'P',
    'throttle': 0.0,
    'speed': 0,
    'cabin_temp': 21.0,
    'ext_temp': 14.0,
    'odo_km': 12345,
    'soc': 64.0,
    'soh': 100.0,
    'avail_power': 30000,
    'charge_current_request': 0,
    'bms_relay': False,
    'battery_current': 0.0,
    'battery_voltage': 356.0,
    'max_temp': 24,
    'min_temp': 22,
    'module_temps': [23, 23, 23, 23, 23],
    'inlet_temp': 22,
    'hood': False,
    'doors': {'fl': False, 'fr': False, 'rl': False, 'rr': False,
              'trunk': False},
    'locks': {'fl': True, 'fr': True, 'rl': True, 'rr': True},
    'belt_driver': False,
    'belt_passenger': False,
    'belt_back_left': False,
    'belt_back_right': False,
    'belt_back_middle': False,
}


def be16(v):
    v = max(0, min(0xffff, int(v)))
    return bytes([(v >> 8) & 0xff, v & 0xff])


def be24(v):
    v = max(0, min(0xffffff, int(v)))
    return bytes([(v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff])


def be32(v):
    v = max(0, min(0xffffffff, int(v)))
    return bytes([(v >> 24) & 0xff, (v >> 16) & 0xff,
                  (v >> 8) & 0xff, v & 0xff])


def enc_temp(t):
    # decoder: value / 2.0 - 40
    v = int(round((float(t) + 40.0) * 2.0))
    return max(0, min(0xff, v))


def did_payload(did, c):
    """Encode one DID's data (after the 62 <did> header), or None to NRC."""
    if did == 0xbc03:  # IGMP: doors + IGN1/IGN2 + belts (hif_can_poll:852)
        b4 = 0
        if c['doors']['rr']:
            b4 |= 0x01
        if not c['locks']['rr']:
            b4 |= 0x02
        if c['doors']['rl']:
            b4 |= 0x04
        if not c['locks']['rl']:
            b4 |= 0x08
        if c['doors']['fr']:
            b4 |= 0x10
        if c['doors']['fl']:
            b4 |= 0x20
        if c['doors']['trunk']:
            b4 |= 0x80
        b5 = 0
        if c['hood']:
            b5 |= 0x01
        if c['belt_driver']:
            b5 |= 0x02
        if c['belt_passenger']:
            b5 |= 0x04
        if c['ignition']:
            b5 |= 0x60  # drivable
        return bytes([0, 0, 0, 0, b4, b5])

    if did == 0xbc04:  # IGMP: front locks + rear belts (hif_can_poll:916)
        b4 = 0
        if not c['locks']['fl']:
            b4 |= 0x08  # driver door unlocked = !bit3
        if not c['locks']['fr']:
            b4 |= 0x04  # passenger door unlocked = !bit2
        b7 = 0
        if c['belt_back_left']:
            b7 |= 0x04
        if c['belt_back_middle']:
            b7 |= 0x08
        if c['belt_back_right']:
            b7 |= 0x10
        return bytes([0, 0, 0, 0, b4, 0, 0, b7])

    if did == 0x0100:  # AirCon: cabin temp@5, ext temp@6, speed@29
        d = bytearray(30)
        d[5] = enc_temp(c['cabin_temp'])
        d[6] = enc_temp(c['ext_temp'])
        d[29] = max(0, min(0xff, int(c['speed'])))
        return bytes(d)

    if did == 0xe004:  # VMCU: throttle@9 (=pct*2), gear@14 (low nibble)
        d = bytearray(15)
        d[9] = max(0, min(0xff, int(round(c['throttle'] * 2))))
        d[14] = GEAR_CODES.get(c['gear'], 0)
        return bytes(d)

    if did == 0x0101:  # BMC diag page 1 (hif_can_poll:432)
        d = bytearray(57)
        d[4] = max(0, min(0xff, int(round(c['soc'] * 2))))
        d[5:7] = be16(c['avail_power'])
        d[7:9] = be16(int(round(float(c['charge_current_request']) * 10)))
        d[9] = 0x01 if c['bms_relay'] else 0x00
        cur = int(round(float(c['battery_current']) * 10))
        cur = max(-0x8000, min(0x7fff, cur)) & 0xffff
        d[10:12] = bytes([(cur >> 8) & 0xff, cur & 0xff])
        d[12:14] = be16(int(round(float(c['battery_voltage']) * 10)))
        d[14] = max(0, min(0xff, int(c['max_temp'])))
        d[15] = max(0, min(0xff, int(c['min_temp'])))
        for i, t in enumerate(c['module_temps'][:5]):
            d[16 + i] = max(0, min(0xff, int(t)))
        d[22] = max(0, min(0xff, int(c['inlet_temp'])))
        d[23] = 198           # cell volt max 3.96 V
        d[24] = 1
        d[25] = 195           # cell volt min 3.90 V
        d[26] = 96
        d[46:50] = be32(3600)  # cumulative operating time
        d[50] = 0x04 if c['ignition'] else 0x00
        return bytes(d)

    if did == 0x0105:  # BMC diag page 5: SOH/SOC + pack temps (hif_can_poll:621)
        d = bytearray(43)
        for i in range(7):  # pack temps 5..11
            d[9 + i] = max(0, min(0xff, int(c['min_temp'])))
        d[23] = max(0, min(0xff, int(c['max_temp'])))
        d[25:27] = be16(int(round(float(c['soh']) * 10)))
        d[27] = 1           # cell det max no
        d[28:30] = be16(395)
        d[30] = 96          # cell det min no
        d[31] = max(0, min(0xff, int(round(c['soc'] * 2))))
        for i in range(4):  # pack temps 12..15
            d[39 + i] = max(0, min(0xff, int(c['max_temp'])))
        return bytes(d)

    if did == 0xB002:  # Cluster: odometer km BE24 @6
        d = bytearray(12)
        d[6:9] = be24(c['odo_km'])
        return bytes(d)

    return None


DIR_RE = re.compile(r'^[0-9]?[RT](11|29)$')  # optional bus digit: '1T11', 'R11'
NAME_RE = re.compile(r'^[A-Za-z_]+$')
HEX_RE = re.compile(r'^[0-9a-fA-F]+$')


def parse_crtd(line):
    """Parse one crtd line -> ('R'|'T', can_id, data) or None."""
    toks = line.split()
    d = None
    for i, tok in enumerate(toks):
        if DIR_RE.match(tok):
            d = tok[-3]  # direction char (after any bus digit)
            rest = toks[i + 1:]
            break
    if d is None or not rest:
        return None
    if NAME_RE.match(rest[0]):  # TX_Queue/TX_Fail lines: <bus>CER <TypeName> T11 ...
        rest = rest[1:]
    if not rest or not HEX_RE.match(rest[0]):
        return None
    try:
        can_id = int(rest[0], 16)
        data = bytes(int(x, 16) for x in rest[1:9])
    except ValueError:
        return None
    return (d[0], can_id, data)


class Responder:
    def __init__(self, host, port):
        self.can_host = host
        self.can_port = port
        self.lock = threading.RLock()
        self.state = json.loads(json.dumps(DEFAULT_STATE))
        self.stats = {'connected': False, 'requests': 0, 'responses': 0,
                      'nacks': 0, 'flowctrl': 0, 'echo': 0, 'other': 0}
        self.log = []
        self.stop = threading.Event()
        self.sock = None
        self.fc_events = {}     # request id -> (Event, (bs, stmin))
        self.queues = {reqid: [] for reqid in REQUEST_IDS}
        self.qevents = {reqid: threading.Event() for reqid in REQUEST_IDS}

    # -- model / logging --------------------------------------------------
    def snapshot(self):
        with self.lock:
            return json.loads(json.dumps(self.state))

    def set_state(self, updates):
        with self.lock:
            s = self.state
            for k, v in updates.items():
                if k not in s:
                    continue
                if isinstance(s[k], dict) and isinstance(v, dict):
                    for dk, dv in v.items():
                        if dk in s[k] and isinstance(dv, bool):
                            s[k][dk] = dv
                elif isinstance(v, bool):
                    s[k] = v
                elif k == 'gear':
                    s[k] = v if v in GEAR_CODES else s[k]
                elif isinstance(s[k], (int, float)):
                    s[k] = type(s[k])(max(0, min(1e9, float(v))))
                elif isinstance(s[k], list) and isinstance(v, list):
                    s[k] = [type(x)(x) for x in v[:len(s[k])]]
            return json.loads(json.dumps(self.state))

    def logline(self, msg):
        with self.lock:
            stamp = time.strftime('%H:%M:%S')
            self.log.append('%s %s' % (stamp, msg))
            del self.log[:-200]
        print('%s %s' % (stamp, msg), flush=True)

    def bump(self, key):
        with self.lock:
            self.stats[key] += 1

    # -- crtd / ISO-TP ----------------------------------------------------
    def send_frame(self, can_id, data):
        line = '%d.%06d 1R11 %x %s\n' % (
            int(time.time()), int(time.time() * 1e6) % 1000000,
            can_id, ' '.join('%02x' % b for b in data))
        if RAW:
            print('raw> %s' % line.strip()[:100], flush=True)
        self.sock.sendall(line.encode())

    def fc_arrived(self, reqid, bs, stmin):
        with self.lock:
            ev = self.fc_events.setdefault(reqid, (threading.Event(), None))
            self.fc_events[reqid] = (ev[0], (bs, stmin))
            ev[0].set()

    @staticmethod
    def stmin_sleep(stmin):
        if stmin <= 0x7f:
            time.sleep(stmin / 1000.0)
        elif 0xf1 <= stmin <= 0xf9:
            time.sleep((stmin - 0xf0) * 0.0001)

    def send_isotp(self, reqid, msg):
        rxid = REQUEST_IDS[reqid][1]
        if len(msg) <= 7:
            self.send_frame(rxid, bytes([len(msg)]) + msg)
            return True
        # Arm the flow-control wait BEFORE sending the first frame: over
        # localhost the FC can arrive (on the reader thread) before this
        # thread reaches wait(), and clearing at that point would swallow
        # the already-set event.
        with self.lock:
            ev = self.fc_events.setdefault(reqid,
                                           (threading.Event(), None))
            ev[0].clear()
        self.send_frame(rxid, bytes([0x10 | (len(msg) >> 8), len(msg) & 0xff])
                        + msg[:6])
        if not ev[0].wait(1.0):
            self.logline('no flow control from %03x - dropped reply' % reqid)
            return False
        with self.lock:
            bs, stmin = self.fc_events[reqid][1]
        seq, off = 1, 6
        sent_since_fc = 0
        while off < len(msg):
            if bs and sent_since_fc >= bs:
                with self.lock:
                    ev = self.fc_events.setdefault(reqid,
                                                   (threading.Event(), None))
                    ev[0].clear()
                if not ev[0].wait(1.0):
                    return False
                with self.lock:
                    bs, stmin = self.fc_events[reqid][1]
                sent_since_fc = 0
            self.send_frame(rxid, bytes([0x20 | (seq & 0x0f)])
                            + msg[off:off + 7])
            off += 7
            seq = (seq + 1) & 0x0f
            sent_since_fc += 1
            if stmin:
                self.stmin_sleep(stmin)
        return True

    # -- request workers: one per ECU request id ---------------------------
    def _work(self, reqid):
        queue = self.queues[reqid]
        event = self.qevents[reqid]
        while not self.stop.is_set():
            event.wait(1.0)
            if self.stop.is_set():
                return
            with self.lock:
                if not queue:
                    event.clear()
                    continue
                did, ts = queue.pop(0)
            if time.time() - ts > 1.5:
                # Stale: the poller has moved on; a reply now would
                # mismatch its current outstanding poll.
                self.logline('%s DID %04x -> stale, skipped'
                             % (REQUEST_IDS[reqid][0], did))
                continue
            c = self.snapshot()
            payload = did_payload(did, c)
            ecu = REQUEST_IDS[reqid][0]
            if payload is None:
                self.bump('nacks')
                self.logline('%s DID %04x -> NRC 0x31' % (ecu, did))
                msg = bytes([0x7f, 0x22, 0x31])
            else:
                self.bump('responses')
                self.logline('%s DID %04x -> %d byte reply'
                             % (ecu, did, len(payload)))
                msg = bytes([0x62, did >> 8, did & 0xff]) + payload
            self.send_isotp(reqid, msg)

    def queue_request(self, reqid, did):
        self.bump('requests')
        with self.lock:
            queue = self.queues[reqid]
            for q_did, _ in queue:
                if q_did == did:
                    return  # duplicate request already queued
            queue.append((did, time.time()))
        self.qevents[reqid].set()

    # -- socket reader ------------------------------------------------------
    def run(self):
        for reqid in REQUEST_IDS:
            threading.Thread(target=self._work, args=(reqid,),
                             daemon=True).start()
        while not self.stop.is_set():
            try:
                self.sock = socket.create_connection(
                    (self.can_host, self.can_port), timeout=5)
                self.sock.settimeout(1.0)
                with self.lock:
                    self.stats['connected'] = True
                self.logline('connected to %s:%d'
                             % (self.can_host, self.can_port))
                buf = b''
                while not self.stop.is_set():
                    try:
                        d = self.sock.recv(4096)
                    except socket.timeout:
                        continue
                    if not d:
                        break
                    buf += d
                    while b'\n' in buf:
                        raw, buf = buf.split(b'\n', 1)
                        self.handle_line(raw.decode('utf-8', 'replace'))
            except OSError:
                pass
            finally:
                with self.lock:
                    self.stats['connected'] = False
                if self.sock:
                    try:
                        self.sock.close()
                    except OSError:
                        pass
                    self.sock = None
            if not self.stop.is_set():
                self.logline('disconnected - retrying in 2s')
                self.stop.wait(2.0)

    def handle_line(self, line):
        if RAW:
            print('raw< %s' % line.strip()[:100], flush=True)
        parsed = parse_crtd(line)
        if parsed is None:
            return
        direction, can_id, data = parsed
        if can_id in RESPONSE_IDS:
            self.bump('echo')
            return
        if can_id not in REQUEST_IDS or not data:
            self.bump('other')
            return
        ft = data[0] >> 4
        if ft == 0x0:  # ISO-TP single frame request
            length = data[0] & 0x0f
            payload = data[1:1 + length]
            if len(payload) >= 3 and payload[0] == 0x22:  # UDS ReadDataByIdentifier
                did = (payload[1] << 8) | payload[2]
                self.queue_request(can_id, did)
        elif ft == 0x3:  # flow control for our multi-frame reply
            self.bump('flowctrl')
            self.fc_arrived(can_id, data[1], data[2])
        # first/consecutive frames of multi-frame requests: none in the
        # I5 poll table; ignore.


class WebUI(BaseHTTPRequestHandler):
    responder = None
    web_port = 8090

    def log_message(self, fmt, *args):
        pass

    def _json(self, obj, code=200):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        r = self.responder
        if self.path == '/api/state':
            with r.lock:
                out = {'state': r.state, 'stats': r.stats,
                       'log': r.log[-40:]}
            self._json(out)
        elif self.path == '/' or self.path.startswith('/index'):
            body = PAGE.encode()
            self.send_response(200)
            self.send_header('Content-Type', 'text/html; charset=utf-8')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        else:
            self.send_error(404)

    def do_POST(self):
        r = self.responder
        if self.path == '/api/set':
            length = int(self.headers.get('Content-Length', 0))
            try:
                updates = json.loads(self.rfile.read(length).decode())
            except (ValueError, UnicodeDecodeError):
                self._json({'error': 'bad json'}, 400)
                return
            state = r.set_state(updates)
            r.logline('web set: %s' % json.dumps(updates))
            self._json({'state': state})
        else:
            self.send_error(404)


PAGE = """<!DOCTYPE html>
<html><head><title>Ioniq 5 responder</title>
<style>
body{font-family:sans-serif;background:#111;color:#eee;max-width:900px;margin:12px auto}
h1{font-size:1.3em} h2{font-size:1.05em;border-bottom:1px solid #444;margin-top:20px}
label{display:inline-block;margin:3px 12px 3px 0}
input[type=range]{width:140px;vertical-align:middle}
.gear button{background:#333;color:#eee;border:1px solid #555;border-radius:4px;padding:4px 10px;margin-right:4px;cursor:pointer}
.gear button.sel{background:#0a6}
#log{background:#000;color:#7f7;padding:8px;height:150px;overflow-y:auto;font-family:monospace;font-size:12px;white-space:pre}
#conn{font-weight:bold} .ok{color:#7f7} .bad{color:#f77}
.row{margin:4px 0} .val{color:#7cf}
</style></head><body>
<h1>OVMS Ioniq 5 - live UDS responder</h1>
<p>Connection: <span id="conn">-</span> &nbsp;
 requests <span class="val" id="s_req">0</span>,
 replies <span class="val" id="s_rsp">0</span>,
 NRC <span class="val" id="s_nack">0</span>,
 FC <span class="val" id="s_fc">0</span></p>

<h2>Drivetrain</h2>
<div class="row">
 <label><input type="checkbox" id="ignition"> ignition ON</label>
 <span class="gear" id="gear">
  <button onclick="gear('P')">P</button>
  <button onclick="gear('N')">N</button>
  <button onclick="gear('D')">D</button>
  <button onclick="gear('R')">R</button>
 </span>
</div>
<div class="row"><label>speed <input type="range" id="speed" min="0" max="180" oninput="num('speed',this.value)"> <span class="val" id="v_speed"></span> km/h</label>
<label>throttle <input type="range" id="throttle" min="0" max="100" oninput="num('throttle',this.value)"> <span class="val" id="v_throttle"></span>%</label></div>

<h2>Battery (BMC 0x0101)</h2>
<div class="row"><label>SoC <input type="range" id="soc" min="0" max="100" step="0.5" oninput="num('soc',this.value)"> <span class="val" id="v_soc"></span>%</label>
<label>voltage <input type="range" id="battery_voltage" min="300" max="450" oninput="num('battery_voltage',this.value)"> <span class="val" id="v_battery_voltage"></span>V</label>
<label>current <input type="range" id="battery_current" min="-200" max="200" oninput="num('battery_current',this.value)"> <span class="val" id="v_battery_current"></span>A</label></div>
<div class="row"><label>available power <input type="range" id="avail_power" min="0" max="150000" step="1000" oninput="num('avail_power',this.value)"> <span class="val" id="v_avail_power"></span>W</label>
<label>charge request <input type="range" id="charge_current_request" min="0" max="200" oninput="num('charge_current_request',this.value)"> <span class="val" id="v_charge_current_request"></span>A</label></div>

<h2>Environment</h2>
<div class="row"><label>cabin <input type="range" id="cabin_temp" min="15" max="30" step="0.5" oninput="num('cabin_temp',this.value)"> <span class="val" id="v_cabin_temp"></span>&deg;C</label>
<label>outside <input type="range" id="ext_temp" min="-10" max="40" oninput="num('ext_temp',this.value)"> <span class="val" id="v_ext_temp"></span>&deg;C</label>
<label>odometer <input type="number" id="odo_km" style="width:90px" onchange="num('odo_km',this.value)"> km</label></div>

<h2>Doors, locks, belts</h2>
<div class="row" id="doors"></div>
<div class="row" id="locks"></div>
<div class="row" id="belts"></div>

<h2>Bus log</h2>
<div id="log"></div>

<script>
let cur = {};
const DOORS=['fl','fr','rl','rr','trunk'], LOCKS=['fl','fr','rl','rr'];
const BELTS=['belt_driver','belt_passenger','belt_back_left','belt_back_right','belt_back_middle'];
function build(ids, box, group){
  box.innerHTML = ids.map(id =>
    `<label><input type="checkbox" id="${group}_${id}" onchange="flag('${group}','${id}',this.checked)"> ${id}</label>`).join('');
}
build(DOORS, document.getElementById('doors'), 'doors');
build(LOCKS, document.getElementById('locks'), 'locks');
build(BELTS, document.getElementById('belts'), 'belts');

function set(upd){ fetch('/api/set',{method:'POST',body:JSON.stringify(upd)}).then(r=>r.json()).then(apply); }
function gear(g){ set({gear:g}); }
function num(k,v){ set({[k]: parseFloat(v)}); }
function flag(g,k,v){ set({[g]:{[k]:v}}); }

function apply(j){
  cur = j.state;
  const s = j.stats;
  const c = document.getElementById('conn');
  c.textContent = s.connected ? 'connected' : 'disconnected';
  c.className = s.connected ? 'ok' : 'bad';
  s_req.textContent = s.requests; s_rsp.textContent = s.responses;
  s_nack.textContent = s.nacks; s_fc.textContent = s.flowctrl;
  for (const [k,v] of Object.entries(cur)){
    const el = document.getElementById(k), vv = document.getElementById('v_'+k);
    if (el && el.type === 'range' && document.activeElement !== el) el.value = v;
    if (el && el.type === 'checkbox' && k in cur) el.checked = !!v;
    if (el && el.type === 'number' && document.activeElement !== el) el.value = v;
    if (vv) vv.textContent = v;
  }
  document.getElementById('ignition').checked = !!cur.ignition;
  document.querySelectorAll('.gear button').forEach(
    b => b.classList.toggle('sel', b.textContent === cur.gear));
  DOORS.forEach(d => document.getElementById('doors_'+d).checked = !!cur.doors[d]);
  LOCKS.forEach(d => document.getElementById('locks_'+d).checked = !!cur.locks[d]);
  BELTS.forEach(b => document.getElementById('belts_'+b).checked = !!cur[b]);
  document.getElementById('log').textContent = j.log.join('\\n');
  const lg = document.getElementById('log'); lg.scrollTop = lg.scrollHeight;
}
document.getElementById('ignition').onchange = e => set({ignition: e.target.checked});
function tick(){ fetch('/api/state').then(r=>r.json()).then(apply).catch(()=>{}); }
tick(); setInterval(tick, 1000);
</script></body></html>
"""


def main():
    ap = argparse.ArgumentParser(
        description=__doc__.splitlines()[0],
        epilog='Then open http://<web-host>:<web-port>/ and drive the car.')
    ap.add_argument('--can-host', default='127.0.0.1',
                    help='host of the module CAN-over-TCP bridge (127.0.0.1)')
    ap.add_argument('--can-port', type=int, default=3333,
                    help='port of the module CAN-over-TCP bridge (3333)')
    ap.add_argument('--web-host', default='127.0.0.1',
                    help='responder web UI bind address (127.0.0.1)')
    ap.add_argument('--web-port', type=int, default=8090,
                    help='responder web UI port (8090)')
    if '-?' in sys.argv[1:]:
        ap.print_help()
        return
    args = ap.parse_args()

    r = Responder(args.can_host, args.can_port)
    WebUI.responder = r

    server = ThreadingHTTPServer((args.web_host, args.web_port), WebUI)
    print('web UI: http://%s:%d/' % (args.web_host, args.web_port),
          flush=True)
    threading.Thread(target=server.serve_forever, daemon=True).start()

    try:
        r.run()
    except KeyboardInterrupt:
        pass
    finally:
        r.stop.set()


if __name__ == '__main__':
    main()
