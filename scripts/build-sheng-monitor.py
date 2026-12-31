#!/usr/bin/env python3
"""Build the standalone sheng menu extra on macOS. No install or login item."""
import argparse
import os
from pathlib import Path
import plistlib
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = ROOT / 'package'
NAME = 'ShengMonitor'
WARNINGS = ['-std=c++17', '-Wall', '-Wextra', '-Werror']
MAC = ['xcrun', 'clang++', *WARNINGS, '-fobjc-arc', '-arch', 'arm64',
       '-mmacosx-version-min=13.0', '-O2', str(PACKAGE / 'ShengMonitor.mm')]


def source_label(unixnu):
    header = unixnu / 'package/UniXNUPkg/Library/UniXNULib/Internal.h'
    version = None
    if header.is_file():
        version = re.search(r'^\s*#define\s+UNIXNU_VERSION_STRING\s+"([0-9A-Za-z.+-]+)"',
                            header.read_text(encoding='utf-8'), re.MULTILINE)
    label = 'UniXNU 源码 ' + (version.group(1) if version else '未知')
    try:
        revision = subprocess.check_output(
            ['git', 'describe', '--always', '--dirty', '--abbrev=8', '--exclude=*'],
            cwd=ROOT, text=True, stderr=subprocess.DEVNULL).strip()
        if re.fullmatch(r'[0-9a-f]{8,40}(-dirty)?', revision):
            label += '   ·   sheng ' + revision
    except (OSError, subprocess.CalledProcessError):
        pass
    return label


def info(unixnu):
    return dict(CFBundleName=NAME, CFBundleDisplayName='UniXNU 系统监控',
                CFBundleIdentifier='org.unixnu.sheng.monitor', CFBundleExecutable=NAME,
                CFBundlePackageType='APPL', CFBundleVersion='1', CFBundleShortVersionString='1.0',
                LSMinimumSystemVersion='13.0', LSUIElement=True, NSHighResolutionCapable=True,
                UniXNUSource=source_label(unixnu))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--unixnu', type=Path, default=ROOT.parent / 'UniXNU',
                        help='UniXNU checkout providing the loader source version')
    parser.add_argument('--check', action='store_true',
                        help='run portable host tests, plus AppKit syntax checks on macOS')
    parser.add_argument('--output', type=Path, default=ROOT / 'build/monitor')
    args = parser.parse_args()
    metadata = plistlib.dumps(info(args.unixnu))
    if args.check:
        decoded = plistlib.loads(metadata)
        assert decoded['LSUIElement'] and decoded['CFBundleExecutable'] == NAME
        print(decoded['UniXNUSource'], flush=True)
        with tempfile.TemporaryDirectory() as tmp:
            test = Path(tmp) / 'monitor-host'
            subprocess.run([os.environ.get('CXX', 'c++'), *WARNINGS,
                            PACKAGE / 'tests/monitor_host.cpp', '-o', test], check=True)
            subprocess.run([test], check=True)
        if sys.platform == 'darwin':
            subprocess.run([*MAC, '-fsyntax-only'], check=True)
        else:
            print('SKIP AppKit SDK check (requires macOS)')
        return
    if sys.platform != 'darwin':
        parser.error('building ShengMonitor.app requires macOS with Xcode command line tools')
    app = args.output.resolve() / (NAME + '.app')
    contents = app / 'Contents'
    binaries = contents / 'MacOS'
    binaries.mkdir(parents=True, exist_ok=True)
    (contents / 'Info.plist').write_bytes(metadata)
    subprocess.run([*MAC, '-framework', 'AppKit', '-framework', 'Foundation',
                    '-o', binaries / NAME], check=True)
    subprocess.run(['codesign', '--force', '--sign', '-', '--pagesize', '16384', app], check=True)
    subprocess.run(['codesign', '--verify', '--strict', app], check=True)
    print(app)


if __name__ == '__main__':
    main()
