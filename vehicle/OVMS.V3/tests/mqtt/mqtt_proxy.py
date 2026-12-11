#!/usr/bin/env python3
"""Byte-capture MQTT proxy: the module connects to LISTEN, forwarded to
UPSTREAM, with both directions logged raw so the MQTT wire format can be
inspected offline (CONNECT/CONNACK and PUBLISH topic aliases).

Environment:
  OVMS_PROXY_BIND   listen address (default 0.0.0.0: works for the QEMU
                    slirp host and for a device on the LAN)
  OVMS_PROXY_PORT   listen port   (default 11883)
  OVMS_BROKER_PORT  upstream port (default 1884)
  OVMS_CAPTURE_DIR  where mqtt_c2b.bin / mqtt_b2c.bin are written
"""
import os
import socket
import sys
import threading

HERE = os.path.dirname(os.path.abspath(__file__))
BIND = os.environ.get('OVMS_PROXY_BIND', '0.0.0.0')
PORT = int(os.environ.get('OVMS_PROXY_PORT', '11883'))
UPSTREAM = ('127.0.0.1', int(os.environ.get('OVMS_BROKER_PORT', '1884')))
CAPTURE_DIR = os.environ.get('OVMS_CAPTURE_DIR',
                             os.path.join(HERE, '..', 'work'))
C2B_PATH = os.path.join(CAPTURE_DIR, 'mqtt_c2b.bin')
B2C_PATH = os.path.join(CAPTURE_DIR, 'mqtt_b2c.bin')

lock = threading.Lock()


def log_bytes(path, data):
    with lock:
        with open(path, 'ab') as f:
            f.write(data)


def pump(src, dst, path, label):
    try:
        while True:
            data = src.recv(8192)
            if not data:
                break
            log_bytes(path, data)
            dst.sendall(data)
    except OSError:
        pass
    finally:
        try:
            dst.shutdown(socket.SHUT_WR)
        except OSError:
            pass
        print(f'{label}: closed', flush=True)


def handle(client):
    try:
        upstream = socket.create_connection(UPSTREAM, timeout=10)
        # create_connection leaves the timeout in place: recv would raise
        # socket.timeout (an OSError) after 10 idle seconds and tear the
        # session down. Return the socket to blocking mode.
        upstream.settimeout(None)
    except OSError as e:
        print(f'upstream connect failed: {e}', flush=True)
        client.close()
        return
    print('capture session started', flush=True)
    t1 = threading.Thread(target=pump, args=(client, upstream, C2B_PATH, 'c2b'), daemon=True)
    t2 = threading.Thread(target=pump, args=(upstream, client, B2C_PATH, 'b2c'), daemon=True)
    t1.start()
    t2.start()
    t1.join()
    t2.join()
    upstream.close()
    client.close()


def main():
    if any(a in ('-h', '--help', '-?') for a in sys.argv[1:]):
        print(__doc__.strip())
        return 0
    os.makedirs(CAPTURE_DIR, exist_ok=True)
    open(C2B_PATH, 'wb').close()
    open(B2C_PATH, 'wb').close()
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((BIND, PORT))
    srv.listen(5)
    print(f'listening on {BIND}:{PORT} -> {UPSTREAM}', flush=True)
    while True:
        client, addr = srv.accept()
        print(f'connection from {addr}', flush=True)
        threading.Thread(target=handle, args=(client,), daemon=True).start()


if __name__ == '__main__':
    main()
