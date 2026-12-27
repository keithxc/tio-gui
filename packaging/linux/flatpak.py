#!/usr/bin/env python3
"""Export the verified portable runtime as a sideloadable Flatpak bundle."""
import sys as _host_sys
if _host_sys.platform == 'darwin':
    raise SystemExit('Run Linux packaging on a native Linux host.')
import sys
sys.dont_write_bytecode = True
sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[1]))
from package_safety import copy_tree, directory
import argparse
from pathlib import Path
import platform
import shutil
import subprocess

APP_ID = 'io.github.keithxc.tio_gui'
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('appdir', type=Path)
parser.add_argument('output', type=Path)
parser.add_argument('version')
parser.add_argument('--arch', choices=('x86_64', 'aarch64'), default=None,
                    help='Target Linux architecture (default: host machine)')
args = parser.parse_args()
arch = args.arch or platform.machine()
if arch not in ('x86_64', 'aarch64'):
    raise SystemExit(f'Unsupported Flatpak architecture: {arch}')
output = directory(args.output)
stage = output / 'flatpak-stage'
try:
    stage.mkdir()
except FileExistsError:
    raise SystemExit('Choose a fresh output directory; Flatpak stage already exists.')
files = stage / 'files'
copy_tree(args.appdir, files / 'opt/tio-gui', preserve=True)
(files / 'bin').mkdir()
(files / 'bin/tio-gui').write_text('#!/bin/sh\nexec /app/opt/tio-gui/AppRun "$@"\n')
(files / 'bin/tio-gui').chmod(0o755)
for subdir in ['applications', 'metainfo']:
    copy_tree(args.appdir / 'usr/share' / subdir, files / 'share' / subdir, preserve=True)
copy_tree(args.appdir / 'usr/share/icons/hicolor', files / 'share/icons/hicolor',
                preserve=True, ignore=shutil.ignore_patterns('index.theme', 'icon-theme.cache'))
(stage / 'metadata').write_text(f'''[Application]
name={APP_ID}
runtime=org.freedesktop.Platform/{arch}/25.08
command=tio-gui
''')
subprocess.run(['flatpak', 'build-finish', '--command=tio-gui', '--share=ipc', '--share=network',
                '--socket=wayland', '--socket=fallback-x11', '--device=all',
                '--filesystem=xdg-documents', str(stage)], check=True)
repo = output / 'flatpak-repo'
subprocess.run(['flatpak', 'build-export', f'--arch={arch}', str(repo), str(stage), 'stable'], check=True)
subprocess.run(['flatpak', 'build-bundle', f'--arch={arch}',
                '--runtime-repo=https://flathub.org/repo/flathub.flatpakrepo', str(repo),
                str(output / f'tio-gui-{args.version}-linux-{arch}.flatpak'), APP_ID, 'stable'], check=True)
