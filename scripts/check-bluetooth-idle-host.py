#!/usr/bin/env python3
"""Run the linked, post-initialization Bluetooth transport without a radio."""
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
driver = root / 'drivers/QcaBluetooth'
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'bluetooth-idle'
    subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-O1', '-g',
                    '-fsanitize=address,undefined', '-I', driver / 'include', '-I', driver / 'src',
                    driver / 'src/qbt_core.c', root / 'package/tests/bluetooth_idle_host.c',
                    '-o', exe], check=True)
    subprocess.run([exe], check=True, timeout=30)
