#!/usr/bin/env python3
"""Exercise KeyboardCover.cpp buffer reuse, serialization, reentrancy and cleanup with synchronous host IOHID stubs."""
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = ROOT / 'kits/sheng' if (ROOT / 'kits/sheng').is_dir() else ROOT / 'package'
with tempfile.TemporaryDirectory() as tmp:
    codec = Path(tmp) / 'Wn8030.o'
    sanitize = ['-g', '-O1', '-fsanitize=address,undefined']
    subprocess.run(['cc', '-std=c11', *sanitize, '-c', str(PACKAGE / 'Wn8030.c'), '-o', str(codec)], check=True)
    probe = (PACKAGE / 'KeyboardProbe.cpp').read_text()

    def portion(start, stop):
        offset = probe.index(start)
        return probe[offset:probe.index(stop, offset)]

    (Path(tmp) / 'keyboard_probe.inc').write_text(
        portion('bool submitCoverReport(', '// The controller') +
        portion('void readHall()', 'kb_trace_kind traceKind('))
    (Path(tmp) / 'keyboard_frame.inc').write_text(
        portion('    case Wn8030Keyboard: case Wn8030Consumer:', '    case Wn8030Attach:'))
    for macos in (0, 1):
        for name in ('keyboard_cover_host', 'keyboard_idle_host'):
            exe = Path(tmp) / f'{name}-{macos}'
            subprocess.run(['c++', '-std=c++17', '-Wall', '-Wextra', '-Werror', *sanitize, f'-DXNU_TARGET_OS_OSX={macos}',
                            '-I', str(PACKAGE / 'tests/keyboard-hid'), '-I', tmp,
                            str(PACKAGE / 'tests' / f'{name}.cpp'), str(codec), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True, timeout=30)
