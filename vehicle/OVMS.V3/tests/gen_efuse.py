#!/usr/bin/env python3
"""Write the default ESP32 eFuse blob for the Espressif QEMU fork.

QEMU's esp32 machine needs an efuse state file for the
`-global driver=nvram.esp32.efuse,property=drive,value=efuse` option; the
file is what `idf.py qemu` generates (see IDF's
tools/idf_py_actions/qemu_ext.py). This script extracts the current default
from the ESP-IDF checkout when available and falls back to the known
ESP-IDF 5.3.1 bytes otherwise.

Usage: gen_efuse.py [output]        (default: tests/work/qemu_efuse.bin)
"""
import binascii
import os
import re
import sys

# ESP-IDF 5.3.1 esp32 default (chip revision 3), from qemu_ext.py:
FALLBACK_HEX = (
    '00000000000000000000000000800000000000000000100000000000000000000000000000000000'
    '00000000000000000000000000000000000000000000000000000000000000000000000000000000'
    '00000000000000000000000000000000000000000000000000000000000000000000000000000000'
    '00000000'
)


def extract_from_idf(idf_path):
    src = os.path.join(idf_path, 'tools', 'idf_py_actions', 'qemu_ext.py')
    try:
        with open(src) as f:
            text = f.read()
    except OSError:
        return None
    m = re.search(r"esp32.: QemuTarget\(.*?binascii\.unhexlify\(\s*(.*?)\s*\)",
                  text, re.S)
    if m is None:
        return None
    hexstr = re.sub(r"[']", '', m.group(1))
    return binascii.unhexlify(''.join(hexstr.split()))


def main():
    if len(sys.argv) > 1 and sys.argv[1] in ('-h', '--help', '-?'):
        print(__doc__.strip())
        return 0
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), 'work', 'qemu_efuse.bin')
    data = extract_from_idf(os.environ.get('IDF_PATH', '')) \
        or binascii.unhexlify(FALLBACK_HEX)
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    with open(out, 'wb') as f:
        f.write(data)
    print(f'wrote {len(data)} byte efuse blob to {out}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
