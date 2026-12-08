# contrib

Developer conveniences around the OVMS V3 firmware tree. See the header of
each script for usage.

- **`qemu-net.sh`** — boot the module under QEMU (`idf.py qemu`) with the
  console services reachable from the host: SSH on `127.0.0.1:2222`, telnet
  on `:2323`, the web UI on `:8080` (HTTPS on `:8443` once a webserver
  certificate is installed). The serial console stays interactive on stdio.
  Requires `IDF_PATH`; pass `--flash-file IMAGE` to keep configuration
  between runs.

  ```bash
  export IDF_PATH=$HOME/esp/esp-idf
  contrib/qemu-net.sh
  ```

  Note: use an Espressif QEMU build from `esp_develop_9.2.2_20261109` or
  newer — the build pinned by older IDF tool indexes breaks the store
  partition mount. `test/probe_qemu.sh <binary>` checks any build in about
  a minute.
