#!/usr/bin/env python3
"""Verify relocated signed runtimes from the shipped DMG and ZIP."""
import os
from pathlib import Path
import subprocess
import sys

assets, root = map(lambda value: Path(value).resolve(), sys.argv[1:])
root.mkdir(parents=True)
version = Path('VERSION').read_text().strip()
env = dict(os.environ, PATH='/usr/bin:/bin:/usr/sbin:/sbin', GSK_RENDERER='cairo')


def smoke(app):
    subprocess.run(['codesign', '--verify', '--deep', '--strict', str(app)], check=True)
    subprocess.run([str(app / 'Contents/MacOS/tio-gui'), '--version'], env=env, check=True, timeout=30)
    subprocess.run(['/usr/bin/python3', 'tests/macos_conversion_smoke.py', str(app)], env=env, check=True)


zip_root = root / 'zip'
subprocess.run(['ditto', '-x', '-k', str(assets / f'tio-gui-{version}-macos-arm64.zip'), str(zip_root)], check=True)
smoke(zip_root / 'tio-gui.app')
dmg = assets / f'tio-gui-{version}-macos-arm64.dmg'
subprocess.run(['hdiutil', 'verify', str(dmg)], check=True)
dmg_root = root / 'relocated disk image'
subprocess.run(['7zz', 'x', '-y', f'-o{dmg_root}', str(dmg), 'tio-gui.app/*'], check=True)
smoke(dmg_root / 'tio-gui.app')
