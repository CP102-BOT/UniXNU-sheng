#!/usr/bin/env python3
"""Host tests for the touch stack: GENI SPI register model, NVT protocol/chip model, touch core, board helpers.

Run without the cross-compiler on PATH. These are model tests; none touches hardware.
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = ROOT / 'kits/sheng' if (ROOT / 'kits/sheng').is_dir() else ROOT / 'package'
SPI = ROOT / 'drivers/QcomGeniSpi'
if not SPI.is_dir():
    SPI = ROOT.parent / 'UniXNU/drivers/QcomGeniSpi'
FW = Path('firmware/novatek/novatek_nt36532_n81a_fw_csot.bin')
FW = next((p for p in (ROOT / '.cache' / FW, ROOT / FW) if p.is_file()), None)
CASES = [
    ('geni-spi', [SPI / 'Test/geni-spi.c', SPI / 'GeniSpi.c'], []),
    ('nvt-protocol', ['drivers/ShengNovatekTouch/Test/nvt-protocol.c', 'drivers/ShengNovatekTouch/NvtProtocol.c'],
     [str(FW)] if FW else []),
    ('touch-core', ['drivers/ShengNovatekTouch/Test/touch-core.c', 'drivers/ShengNovatekTouch/NvtTouchCore.c'], []),
    ('touch-board', [PACKAGE / 'TouchBoardTests.c'], []),
    ('touch-doze', [PACKAGE / 'tests/touch_doze_host.c'], []),
]

with tempfile.TemporaryDirectory() as tmp:
    for name, sources, args in CASES:
        exe = Path(tmp) / name
        subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-O1', '-fsanitize=address,undefined',
                        *[str(ROOT / s) for s in sources], '-lm', '-o', str(exe)], check=True)
        out = subprocess.run([str(exe), *args], check=True, capture_output=True, text=True).stdout.strip().splitlines()
        print(f'{name}: {out[-1]}')
print('PASS: touch host tests (register/chip models only)')
