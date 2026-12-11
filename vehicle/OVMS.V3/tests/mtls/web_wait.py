#!/usr/bin/env python3
"""After `module reset` (webinject phase): wait for the HTTPS listener bind."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from ovmsconsole import Console  # noqa: E402

CONSOLE = os.environ.get('OVMS_CONSOLE', 'tcp:127.0.0.1:5555')
WORK = os.environ.get('OVMS_WORK', os.path.join(HERE, '..', 'work'))

if any(a in ('-h', '--help', '-?') for a in sys.argv[1:]):
    print(__doc__.strip())
    sys.exit(0)

con = Console(CONSOLE, os.path.join(WORK, 'mtls_console.log'))
con.connect()
buf, ok = con.wait_for(b'Binding to port 443 (https)', 300,
                       'W1: HTTPS listener bound after reset')
con.close()
sys.exit(0 if ok else 1)
