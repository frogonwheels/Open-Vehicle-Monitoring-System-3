# Integration tests

Reusable end-to-end tests that drive an OVMS V3 module over its console —
either **QEMU** (serial chardev over TCP) or a **physical device** (USB
serial via pyserial). Everything the tests generate (logs, captures, PKI,
flash images) lives under `tests/work/` (git-ignored), *not* in `/tmp`: a
systemd-tmpfs `/tmp` is wiped on every reboot/WSL restart.

## One-time preparation

```bash
cd vehicle/OVMS.V3
idf.py build                       # QEMU config: CONFIG_OVMS_QEMU_OPENETH=y
idf.py merge-bin --fill-flash-size 16MB -o tests/work/flash_image.bin

cd tests
python3 gen_efuse.py               # -> tests/work/qemu_efuse.bin
bash gen_pki.sh                    # -> tests/work/pki/
```

Requirements: `mosquitto` (broker), `openssl` (PKI), and `pyserial` when
driving a physical device. QEMU must be the Espressif fork
**`esp-develop-9.2.2-20261109` or newer** — the release whose ESP32 fixes
(interrupt matrix, TCG threads, CPENABLE) make flash writes work; the older
build pinned by IDF v5.5's tool index (`esp_develop_9.2.2_20260417`) fails
the store partition's wear-levelling format. Pass the binary explicitly via
`OVMS_QEMU=<path>` (IDF only puts the stale pinned build on PATH).
`tests/probe_qemu.sh [path]` boots the image for ~45 s and reports whether
the store mounts, to check any QEMU build quickly.

```bash
# QEMU check (boots, formats a blank store, reports mount/panic status):
bash tests/probe_qemu.sh /path/to/qemu-system-xtensa
# suites (a shell that has sourced export.sh, with a working QEMU binary):
OVMS_QEMU=/path/to/qemu-system-xtensa bash tests/mtls/run_mtls.sh happy
```

## Target selection

The suites are parameterised by environment variables:

| Variable             | QEMU (default)              | Physical device                        |
| -------------------- | --------------------------- | -------------------------------------- |
| `OVMS_CONSOLE`       | `tcp:127.0.0.1:5555`        | `serial:/dev/ttyUSB0:115200`           |
| `OVMS_QEMU`          | path to `qemu-system-xtensa` | *(unset — module is already running)* |
| `OVMS_QEMU_IMAGE`    | `tests/work/flash_image.bin` | *(unused)*                             |
| `OVMS_QEMU_EFUSE`    | `tests/work/qemu_efuse.bin`  | *(unused)*                             |
| `OVMS_MODULE_BROKER` | `10.0.2.2` (slirp host)     | this host's LAN IP                     |
| `OVMS_MODULE_HTTP`   | `https://127.0.0.1:8443`    | `https://<module-ip>:443`              |

If `OVMS_QEMU` is unset the runner assumes the module is already up and
reachable (a device, or a QEMU you started yourself), and only drives the
console. For a device: flash a **normal** (non-QEMU) build, configure WiFi,
and give the host's LAN IP as `OVMS_MODULE_BROKER` so the module can reach
the test broker and capture proxy on this machine.

## Suites

### MQTT 5 aliasing (`tests/mqtt/`)

```bash
bash tests/mqtt/run_mqtt5.sh            # MQTT5: CONNECT, alias registration and reuse
bash tests/mqtt/run_mqtt31.sh           # 3.1.1 default: level-4 CONNECT, no aliases
```

Starts mosquitto plus a byte-capture proxy (`mqtt_proxy.py`), points the
module's `server.v3` at the proxy, then verifies on the wire
(`mqtt_parse.py`): protocol level, `TOPIC_ALIAS_MAXIMUM` negotiation,
first-pass aliases with full topics, later passes with empty topics, and
plain-topic fall-back once the alias capacity is used up.

### mTLS / TLS (`tests/mtls/`)

```bash
bash tests/mtls/run_mtls.sh happy                 # C4/C5/C6, see below
bash tests/mtls/run_mtls.sh modfail wrongca       # C3: untrusted server CA
bash tests/mtls/run_mtls.sh modfail wrongsan      # C2: mismatched SAN
bash tests/mtls/run_mtls.sh webinject             # W1: HTTPS web UI
```

- `happy`: installs the CA (`/store/trustedca/`) and the client
  certificate/key (`/store/tls/serverv3_client.crt/.key`) over the console,
  reloads the trust list, connects `server.v3` with `tls yes` + `mqtt5 yes`
  against a broker with `require_certificate true`. Expects the mTLS log
  line, MQTT login (handshake ~12 s under QEMU TCG with EC P-256), alias
  evidence over TLS; then removes the client key (broker must reject, module
  must survive and retry) and restores it (must reconnect).
- `modfail`: the module must reject the broker's certificate itself
  (`alert unknown ca` / `alert bad certificate`) and keep retrying without
  a reboot.
- `webinject`: installs `/store/tls/webserver.crt/.key`, `module reset`,
  waits for the HTTPS bind and fetches the web UI over TLS.

### openeth boot-race crash (`tests/openeth_boot_race_repro.sh`)

```bash
bash tests/openeth_boot_race_repro.sh        # up to 3 boots, stops at the first crash
```

Reproduces the ESP-IDF RX-path NULL deref described in the top-level README
(QEMU notes): a 200 ms connect hammer against the forwarded web port from
`t=0` gives slirp a frame backlog that is delivered the instant the emulated
MAC enables RX, and a frame landing in the `netif_add()` client-data window
panics the module. Useful as a regression check when the esp-idf pin moves:
with the upstream fix in place every boot comes up clean. On a crash it
prints the symbolized backtrace and the panic block; the full console log
stays in `tests/work/openeth_crash_console.log`.

### Ioniq 5 poll-loop rig (`tests/hif/`)

```bash
bash tests/hif/run_hif_responder.sh           # end-to-end check, tears down
bash tests/hif/run_hif_responder.sh --keep    # leave running; URLs printed
```

Boots the module under QEMU, loads the `I5` vehicle and starts the CAN
bridge (`can log start tcpserver simulate crtd tcp://0.0.0.0:3333`, then runs
`hif_responder.py` - a live UDS responder for the Ioniq 5 poll table
(IGMP doors/ignition, VMCU drive status, BMC battery pages 1 and 5, AirCon,
cluster odometer; DID layouts mirror the `hif_can_poll.cpp` decoders,
unmodelled DIDs get a clean NRC so the poller moves on). The module's
ISO-TP requests are forwarded over the bridge; the responder's replies
are injected as received frames, closing the poll loop with no CAN
hardware (QEMU builds complete esp32can TX inline for this - see
`components/esp32can`). The check drives the car from the responder's
web API and verifies the module's `v.e.on` / `v.p.speed` / `v.b.soc`
metrics follow. With `--keep` the rig stays up: the web UI (default
http://127.0.0.1:8090) sets ignition, gear, doors, belts, temperatures,
SoC and battery values live, and the module reacts exactly as it would
on the road - also usable against a real module (point `--can-host` at
it and run the same `can log` command on its console).

The QEMU side is `support/qemu-net.sh --serial-tcp`: the rig calls it with a
host forward for the CAN bridge and boots the merged image with the console
on `tcp:127.0.0.1:5555` for the scripted driver. The default host forwards
stay in place, so while the rig runs the module's own services are reachable
on the usual host ports (web :8080, https :8443, ssh :2222, telnet :2323).
`qemu-net.sh` itself is vehicle-agnostic; its rig-relevant options are
`--hostfwd` (add a host forward, repeatable), `--no-default-hostfwd` (drop
the defaults) and `--serial-tcp` (console on a socket instead of stdio). For
manual work, `run_hif_responder.sh --keep` leaves the rig up and prints the
console and web URLs.

`run_hif_responder.sh --gdb` boots halted for `idf.py gdb`. The gdbstub owns
host port 3333, so the rig moves the CAN bridge to 13333 (override with
`OVMS_HIF_CANPORT`); `qemu-net.sh` itself rejects a `--hostfwd` on host port
3333 when gdb is enabled.

## Notes

- The console under load can lag one command behind; `tests/ovmsconsole.py`
  anchors every command on its own echo before accepting the prompt.
- QEMU boots the guest on a per-invocation copy of the merged image, so runs
  never contaminate each other through persisted configuration and
  `tests/work/flash_image.bin` stays pristine. Regenerate it any time with
  `idf.py merge-bin`.
- The test PKI is EC P-256: under QEMU's TCG emulation the handshake takes
  ~12 s; RSA-2048 (e.g. the SSH host keygen) takes minutes.
- Each QEMU run starts from the merged image, so the module boots with a
  blank store (full auto-init, ~35 s to the prompt) and everything the test
  writes via `vfs echo/append` persists in the image copy for that run.
- Certificate and key files on the module are plain text and are written
  line-by-line with `vfs echo` / `vfs append`; `vfs stat` digests are
  printed so integrity is visible in the logs.
