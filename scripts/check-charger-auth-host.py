#!/usr/bin/env python3
"""Exercise charger challenge responses with CommonCrypto or OpenSSL as the peer."""
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = ROOT / 'kits/sheng' if (ROOT / 'kits/sheng').is_dir() else ROOT / 'package'
with tempfile.TemporaryDirectory() as directory:
    executable = Path(directory) / 'charge-auth'
    subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-O1', '-g',
                    '-fsanitize=address,undefined', str(PACKAGE / 'tests/charge_auth_host.c'),
                    str(PACKAGE / 'ShengChargeAuth.c'), '-o', str(executable),
                    *([] if sys.platform == 'darwin' else ['-lcrypto'])], check=True)
    subprocess.run([str(executable)], check=True)

    # Compile the driver's own observation and counter code against a completed sample.
    tmp = Path(directory)
    source = (PACKAGE / 'ShengBattery.cpp').read_text()
    methods = []
    for signature in ('bool observeCable(', 'void handle(', 'void counters('):
        start = source.index('    ' + signature)
        methods.append(source[start:source.index('\n    }', start) + 6])
    (tmp / 'charge_cable_methods.inc').write_text('\n'.join(methods) + '\n')
    flags = ['-Wall', '-Wextra', '-Werror', '-O1', '-g', '-fsanitize=address,undefined',
             '-I', str(tmp), '-I', str(PACKAGE)]
    objects = []
    for stem in ('ShengBattmgr', 'ShengChargeAuth'):
        obj = tmp / (stem + '.o')
        subprocess.run(['cc', '-std=c11', *flags,
                        *(['-Dweak_import=weak'] if sys.platform.startswith('linux') else []),
                        '-c', str(PACKAGE / (stem + '.c')), '-o', str(obj)], check=True)
        objects.append(str(obj))
    bridge = tmp / 'charge-cable'
    subprocess.run(['c++', '-std=c++17', *flags, str(PACKAGE / 'tests/charge_cable_host.cpp'),
                    *objects, '-o', str(bridge)], check=True)
    subprocess.run([str(bridge)], check=True)
