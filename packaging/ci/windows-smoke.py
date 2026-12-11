#!/usr/bin/env python3
"""Native Windows installer/portable relocation smoke without MSYS2 on PATH."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import zipfile

assets = Path(sys.argv[1]).resolve()
root = Path(sys.argv[2]).resolve()
version = Path('VERSION').read_text().strip()
root.mkdir(parents=True)
portable = root / 'relocated portable'
with zipfile.ZipFile(assets / f'tio-gui-{version}-windows-x86_64-portable.zip') as archive:
    if archive.testzip():
        raise SystemExit('Corrupt portable ZIP')
    archive.extractall(portable)
env = dict(os.environ, PATH=os.environ['SystemRoot'] + r'\System32',
           GSK_RENDERER='cairo', GTK_A11Y='none',
           XDG_CONFIG_HOME=str(root / 'config'), XDG_DATA_HOME=str(root / 'data'))
for key in ['GTK_PATH', 'GTK_DATA_PREFIX', 'GDK_PIXBUF_MODULE_FILE',
            'GSETTINGS_SCHEMA_DIR', 'GI_TYPELIB_PATH', 'FONTCONFIG_FILE']:
    env.pop(key, None)


def smoke(directory):
    font = directory / 'share/fonts/NotoSansSC-Regular.otf'
    manifest = json.loads((directory / 'FONT-DEPENDENCIES.json').read_text())
    if hashlib.sha256(font.read_bytes()).hexdigest() != manifest[0]['sha256']:
        raise SystemExit('Bundled font hash mismatch')
    executable = directory / 'bin/tio-gui.exe'
    subprocess.run([str(executable), '--version'], env=env, check=True, timeout=30)
    process = subprocess.Popen([str(executable)], env=env)
    try:
        time.sleep(8)
        if process.poll() is not None:
            raise SystemExit(f'Packaged GUI exited early: {process.returncode}')
        # A process alive without a window is not successful GUI startup.
        shell = [str(Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'), '-NoProfile', '-Command',
                 f'(Get-Process -Id {process.pid}).MainWindowHandle']
        handle = subprocess.check_output(shell, env=env, text=True).strip()
        if int(handle) == 0:
            raise SystemExit('Packaged GUI has no native window')
    finally:
        if process.poll() is None:
            process.terminate()
            process.wait(timeout=20)


smoke(portable)
installed = root / 'installed app'
installer = assets / f'tio-gui-{version}-windows-x86_64-setup.exe'
# NSIS requires /D to be the last argument, unquoted in its raw command line.
subprocess.run(f'"{installer}" /S /D={installed}', env=env, check=True, timeout=120)
try:
    smoke(installed)
    relocated = root / 'relocated installed'
    shutil.copytree(installed, relocated)
    smoke(relocated)
finally:
    uninstaller = installed / 'Uninstall.exe'
    if uninstaller.exists():
        subprocess.run([str(uninstaller), '/S'], env=env, check=True, timeout=120)
        for _ in range(100):
            if not (installed / 'bin/tio-gui.exe').exists():
                break
            time.sleep(0.1)
        if (installed / 'bin/tio-gui.exe').exists():
            raise SystemExit('Uninstall did not remove application')
print('PASS native Windows portable, install, relocation, GUI and uninstall')
