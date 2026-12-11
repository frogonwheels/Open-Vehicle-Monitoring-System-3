"""Shared console access for OVMS integration tests.

Targets:
  tcp:HOST:PORT        a QEMU serial chardev socket (e.g. tcp:127.0.0.1:5555)
  serial:PORT[:BAUD]    a physical module over USB/serial (pyserial),
                       default baud 115200

The OVMS console under load can lag one command behind, so run() anchors on
the command's own echo and requires the prompt to appear after it; the echo,
the output and the prompt can arrive in a single read.
"""

import os
import socket
import time

PROMPT = b'OVMS#'


class Console:
    def __init__(self, target, log_path, prompt=PROMPT):
        self.target = target
        self.prompt = prompt
        # QEMU/TCG emulation throughput varies with host load: the module
        # can take seconds per console command when the guest is saturated
        # (the Duktape event queue backs up, the events task may even hit
        # its queue-timeout abort). Pace commands and allow long timeouts.
        self.pace = float(os.environ.get('OVMS_CMD_PACE', '0.3'))
        self.log = open(log_path, 'ab')
        self.dev = None
        if target.startswith('tcp:'):
            self.mode = 'tcp'
            host, port = target[4:].rsplit(':', 1)
            self.addr = (host, int(port))
        elif target.startswith('serial:'):
            self.mode = 'serial'
            parts = target[len('serial:'):].split(':')
            self.ser_port = parts[0]
            self.baud = int(parts[1]) if len(parts) > 1 else 115200
        else:
            raise ValueError('target must be tcp:HOST:PORT or serial:PORT[:BAUD]')

    def connect(self, retry_until=120):
        deadline = time.time() + retry_until
        last = None
        while time.time() < deadline:
            try:
                if self.mode == 'tcp':
                    self.dev = socket.create_connection(self.addr, timeout=3)
                    self.dev.settimeout(1.0)
                else:
                    import serial  # pyserial, physical device mode
                    self.dev = serial.Serial(self.ser_port, self.baud, timeout=1.0)
                return self
            except Exception as e:  # noqa: BLE001
                last = e
                time.sleep(1)
        raise ConnectionError(f'could not connect to {self.target!r}: {last}')

    def _read(self):
        if self.mode == 'tcp':
            return self.dev.recv(4096)  # raises socket.timeout when idle
        return self.dev.read(4096)     # returns b'' when idle

    def _send(self, data):
        if self.mode == 'tcp':
            self.dev.sendall(data)
        else:
            self.dev.write(data)

    def _pump(self, buf, check, timeout):
        """Read until check(buf) is true or the timeout expires."""
        end = time.time() + timeout
        while True:
            ok = check(buf)
            if ok:
                return buf, True
            if time.time() >= end:
                return buf, check(buf)
            try:
                d = self._read()
            except socket.timeout:
                continue
            except Exception:  # noqa: BLE001 - port gone
                break
            if not d:
                if self.mode == 'serial':
                    continue   # idle read, keep waiting
                break          # tcp EOF: the peer is gone
            buf += d
            self.log.write(d)
            self.log.flush()

    def pump_until(self, buf, needles, timeout):
        if isinstance(needles, bytes):
            needles = [needles]
        return self._pump(buf, lambda b: any(n in b for n in needles), timeout)

    def pump_until_after(self, buf, after, needle, timeout):
        def done(b):
            i = b.find(after)
            return i >= 0 and needle in b[i + len(after):]
        return self._pump(buf, done, timeout)

    def run(self, cmd, timeout=60):
        print(f'>>> {cmd}', flush=True)
        self._send(cmd.encode() + b'\r\n')
        buf, ok = self.pump_until_after(b'', cmd.encode()[:32], self.prompt, timeout)
        if not ok:
            raise RuntimeError(f'no prompt after {cmd!r}')
        if self.pace > 0:
            time.sleep(self.pace)
        return buf

    def wait_for(self, needle, timeout, desc):
        t0 = time.time()
        buf, ok = self.pump_until(b'', needle, timeout)
        dt = time.time() - t0
        print(f'--- {desc}: {"FOUND" if ok else "NOT FOUND (timeout)"} ({dt:.0f}s)',
              flush=True)
        return ok, buf

    def settle(self, timeout=300):
        """Wait for the module to get past the boot/auto-init churn.

        Commanding the module while auto-init, modem power-off transitions
        and service launches are still competing for the (slow, emulated)
        CPU can starve the events task until its queue-timeout watchdog
        aborts. "System considered stable" is the housekeeping marker ~2
        minutes after boot; not fatal if it never appears (e.g. a device
        that has been up for a long time).
        """
        return self.wait_for(b'System considered stable', timeout,
                             'module settled')

    def write_pem(self, local_path, target_path):
        """Copy a PEM file to the module line by line via vfs echo/append."""
        with open(local_path, 'r') as f:
            lines = [l.rstrip('\r\n') for l in f if l.strip()]
        local_size = sum(len(l) + 1 for l in lines)
        first = True
        for line in lines:
            verb = 'vfs echo' if first else 'vfs append'
            self.run(f'{verb} "{line}" {target_path}', timeout=120)
            first = False
        out = self.run(f'vfs stat {target_path}', timeout=120)
        print(f'--- wrote {target_path}: local {local_size} bytes\n'
              + out.decode('latin-1', 'replace')[-160:], flush=True)

    def close(self):
        try:
            if self.dev is not None:
                self.dev.close()
        finally:
            self.log.close()


if __name__ == '__main__':
    import sys
    if len(sys.argv) > 1 and sys.argv[1] not in ('-h', '--help', '-?'):
        sys.exit('ovmsconsole.py is a library; import Console from it')
    print(__doc__.strip())
