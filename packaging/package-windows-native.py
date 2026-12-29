#!/usr/bin/env python3
"""Stage a self-contained Windows NSIS installer and portable ZIP from MSYS2.

Run natively inside an MSYS2 CLANGARM64 (arm64) or UCRT64 (x86_64) environment
with gtk4, json-glib, pcre2, nsis and llvm-objdump/objdump installed.
"""
import argparse
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from package_safety import atomic_bytes, directory, lock, verified_asset
from windows_loaders_cache import write_windows_loaders_cache

REPO = Path(__file__).resolve().parents[1]
FONT_BASE = 'https://raw.githubusercontent.com/notofonts/noto-cjk/Sans2.004/'
FONT_ASSETS = [
    ('NotoSansSC-Regular.otf', 'Sans/SubsetOTF/SC/NotoSansSC-Regular.otf',
     'faa6c9df652116dde789d351359f3d7e5d2285a2b2a1f04a2d7244df706d5ea9',
     'share/fonts/NotoSansSC-Regular.otf'),
    ('OFL.txt', 'LICENSE',
     '6a73f9541c2de74158c0e7cf6b0a58ef774f5a780bf191f2d7ec9cc53efe2bf2',
     'share/licenses/NotoSansSC/OFL.txt'),
]
SYSTEM_DLLS = set(
    'kernel32.dll user32.dll gdi32.dll advapi32.dll shell32.dll ole32.dll oleaut32.dll '
    'ws2_32.dll msvcrt.dll ucrtbase.dll ntdll.dll comdlg32.dll comctl32.dll shlwapi.dll winmm.dll '
    'imm32.dll setupapi.dll cfgmgr32.dll version.dll winspool.drv secur32.dll crypt32.dll '
    'bcrypt.dll dnsapi.dll iphlpapi.dll dwmapi.dll dwrite.dll d2d1.dll d3d11.dll dxgi.dll '
    'opengl32.dll usp10.dll uxtheme.dll normaliz.dll winhttp.dll wtsapi32.dll hid.dll '
    'msimg32.dll psapi.dll d3d9.dll d3dcompiler_47.dll avrt.dll powrprof.dll propsys.dll '
    'userenv.dll shcore.dll dbghelp.dll authz.dll netapi32.dll wintrust.dll '
    'dcomp.dll dxva2.dll mf.dll mfplat.dll mfuuid.dll mfreadwrite.dll ksuser.dll '
    'mswsock.dll oleacc.dll cabinet.dll rpcrt4.dll winusb.dll ncrypt.dll gdiplus.dll '
    'bcryptprimitives.dll d3d12.dll'.split()
)


def load_path_api():
    spec = importlib.util.spec_from_file_location('tio_paths', REPO / 'packaging/build-paths.py')
    api = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(api)
    return api


def resolve_msys_path(raw):
    if os.name == 'nt' and raw.startswith('/'):
        raw = subprocess.check_output(['cygpath', '-m', raw], text=True).strip()
    return Path(raw).resolve()


def resolve_prefix(raw):
    if raw:
        return resolve_msys_path(raw)
    if os.environ.get('MINGW_PREFIX'):
        return resolve_msys_path(os.environ['MINGW_PREFIX'])
    return Path(sys.executable).resolve().parents[1]


def find_tool(prefix, *names):
    for name in names:
        candidate = prefix / 'bin' / (name + ('.exe' if os.name == 'nt' else ''))
        if candidate.is_file():
            return str(candidate)
        found = shutil.which(name)
        if found:
            return found
    raise SystemExit('Missing required Windows packaging tool: ' + ' / '.join(names))


def prepare_icon(build_dir):
    directory(build_dir)
    images = [
        (size, (REPO / f'data/icons/hicolor/{size}x{size}/apps/io.github.keithxc.tio_gui.png').read_bytes())
        for size in (16, 32, 48, 64, 128, 256)
    ]
    offset = 6 + 16 * len(images)
    icon = struct.pack('<HHH', 0, 1, len(images))
    for size, data in images:
        icon += struct.pack('<BBBBHHII', size % 256, size % 256, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    icon += b''.join(data for _, data in images)
    ico_path = build_dir / 'tio-gui.ico'
    rc_path = build_dir / 'icon.rc'
    atomic_bytes(ico_path, icon)
    atomic_bytes(rc_path, ('1 ICON "' + ico_path.as_posix() + '"\n').encode())
    return rc_path


def nsis_escape(value):
    return str(value).replace('$', '$$').replace('"', '$\\"')


def parse_imported_dlls(report, binary_name=''):
    imports = []
    in_export = False
    self_name = binary_name.lower()
    for line in report.splitlines():
        stripped = line.strip()
        if re.match(r'^(Export Table|There is an export table)\b', stripped, re.IGNORECASE):
            in_export = True
            continue
        if re.match(r'^(The Import Tables|Delay Import Table|There is an import table)\b', stripped, re.IGNORECASE):
            in_export = False
            continue
        if in_export:
            continue
        match = re.search(r'\bDLL Name:\s*(\S+)', stripped, re.IGNORECASE)
        if match:
            name = match.group(1).strip().lower()
            if name and name != self_name:
                imports.append(name)
    return imports


def collect_dlls(stage, prefix, pending):
    objdump = find_tool(prefix, 'llvm-objdump', 'objdump')
    available = {p.name.lower(): p for p in (prefix / 'bin').glob('*.dll')}
    copied, missing = set(), set()
    while pending:
        binary = pending.pop()
        report = subprocess.check_output([objdump, '-p', str(binary)], text=True)
        for name in parse_imported_dlls(report, binary.name):
            if name in copied or name in SYSTEM_DLLS or name.startswith(('api-ms-win-', 'ext-ms-win-')):
                continue
            if name not in available:
                missing.add(name)
                continue
            source = available[name]
            destination = stage / 'bin' / source.name
            shutil.copy2(source, destination)
            copied.add(name)
            pending.append(destination)
    if missing:
        raise SystemExit('Missing runtime dependencies: ' + ', '.join(sorted(missing)))


def write_build_dependencies(stage, arch):
    packages = []
    pacman = shutil.which('pacman')
    if pacman:
        output = subprocess.check_output([pacman, '-Q'], text=True)
        for line in output.splitlines():
            parts = line.split(None, 1)
            if len(parts) == 2:
                packages.append({'name': parts[0], 'version': parts[1]})
    manifest = {
        'arch': arch,
        'msystem': os.environ.get('MSYSTEM', ''),
        'packages': packages,
    }
    (stage / 'BUILD-DEPENDENCIES.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')


def build_nsis_script(stage, installer, version, arch):
    label = 'tio-gui Serial (ARM64)' if arch == 'arm64' else 'tio-gui Serial'
    lines = [
        'Unicode true',
        '!include "MUI2.nsh"',
        '!include "x64.nsh"',
        '!include "LogicLib.nsh"',
        f'Name "{label}"',
        'OutFile "' + nsis_escape(installer) + '"',
        'InstallDir "$LOCALAPPDATA\\Programs\\tio-gui-serial"',
        'RequestExecutionLevel user',
        'SetCompressor /SOLID lzma',
        '!insertmacro MUI_PAGE_WELCOME',
        '!insertmacro MUI_PAGE_LICENSE "' + nsis_escape(REPO / 'LICENSE') + '"',
        '!insertmacro MUI_PAGE_DIRECTORY',
        '!insertmacro MUI_PAGE_INSTFILES',
        '!insertmacro MUI_PAGE_FINISH',
        '!insertmacro MUI_UNPAGE_CONFIRM',
        '!insertmacro MUI_UNPAGE_INSTFILES',
        '!insertmacro MUI_LANGUAGE "English"',
        'Function .onInit',
    ]
    if arch == 'arm64':
        lines.extend([
            '  ${IfNot} ${IsNativeARM64}',
            '    MessageBox MB_ICONSTOP "This package requires 64-bit Windows on ARM64." /SD IDOK',
            '    SetErrorLevel 1',
            '    Abort',
            '  ${EndIf}',
        ])
    lines.extend([
        '  SetRegView 64',
        'FunctionEnd',
        'Function un.onInit',
        '  SetRegView 64',
        'FunctionEnd',
        'Section "Install"',
        'SetOutPath "$INSTDIR"',
        'File /r "' + nsis_escape(stage) + '\\*"',
        'CreateShortcut "$SMPROGRAMS\\tio-gui Serial.lnk" "$INSTDIR\\bin\\tio-gui.exe"',
        'CreateShortcut "$DESKTOP\\tio-gui Serial.lnk" "$INSTDIR\\bin\\tio-gui.exe"',
        'WriteUninstaller "$INSTDIR\\Uninstall.exe"',
        'WriteRegStr HKCU "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\tio-gui-serial" "DisplayName" "' + label + '"',
        'WriteRegStr HKCU "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\tio-gui-serial" "DisplayVersion" "' + version + '"',
        'WriteRegStr HKCU "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\tio-gui-serial" "UninstallString" \'"$INSTDIR\\Uninstall.exe"\'',
        'SectionEnd',
        'Section "Uninstall"',
        'Delete "$SMPROGRAMS\\tio-gui Serial.lnk"',
        'Delete "$DESKTOP\\tio-gui Serial.lnk"',
        'DeleteRegKey HKCU "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\tio-gui-serial"',
    ])
    for path in sorted(stage.rglob('*')):
        if path.is_file():
            lines.append('Delete "$INSTDIR\\' + nsis_escape(path.relative_to(stage)).replace('/', '\\') + '"')
    for path in sorted((p for p in stage.rglob('*') if p.is_dir()), key=lambda p: len(p.parts), reverse=True):
        lines.append('RMDir "$INSTDIR\\' + nsis_escape(path.relative_to(stage)).replace('/', '\\') + '"')
    lines.extend(['Delete "$INSTDIR\\Uninstall.exe"', 'RMDir "$INSTDIR"', 'SectionEnd'])
    return '\n'.join(lines) + '\n'


def package_build(build_dir, output_dir, arch, prefix, font_cache):
    version = (REPO / 'VERSION').read_text(encoding='utf-8').strip()
    directory(output_dir)
    executable = build_dir / 'tio-gui.exe'
    if not executable.is_file():
        raise SystemExit(f'Missing built executable: {executable}')
    with lock(build_dir / '.package.lock'), tempfile.TemporaryDirectory(prefix=f'windows-{arch}-', dir=build_dir) as temp_name:
        private = Path(temp_name)
        stage = private / 'stage'
        (stage / 'bin').mkdir(parents=True)
        shutil.copy2(executable, stage / 'bin/tio-gui.exe')
        pending = [stage / 'bin/tio-gui.exe']
        for helper in ('gdk-pixbuf-query-loaders.exe', 'gspawn-win64-helper.exe', 'gspawn-win64-helper-console.exe'):
            source = prefix / 'bin' / helper
            if not source.is_file():
                raise SystemExit(f'Missing GLib/GTK runtime helper: {source}')
            shutil.copy2(source, stage / 'bin' / helper)
            pending.append(stage / 'bin' / helper)
        for loader in (prefix / 'lib/gdk-pixbuf-2.0/2.10.0/loaders').glob('*.dll'):
            destination = stage / 'lib/gdk-pixbuf-2.0/2.10.0/loaders' / loader.name
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(loader, destination)
            pending.append(destination)
        write_windows_loaders_cache(stage)
        collect_dlls(stage, prefix, pending)
        for relative in ('share/glib-2.0/schemas', 'share/icons/Adwaita', 'share/icons/hicolor',
                         'etc/fonts', 'share/fontconfig', 'share/licenses'):
            if (prefix / relative).exists():
                shutil.copytree(prefix / relative, stage / relative, dirs_exist_ok=True)
        compile_schemas = find_tool(prefix, 'glib-compile-schemas')
        subprocess.run([compile_schemas, str(stage / 'share/glib-2.0/schemas')], check=True)
        shutil.copytree(build_dir / 'locale', stage / 'share/locale', dirs_exist_ok=True)
        font_cache.mkdir(parents=True, exist_ok=True)
        for name, url_path, digest, relative in FONT_ASSETS:
            data = verified_asset(FONT_BASE + url_path, font_cache / name, digest, 32 * 1024 * 1024)
            destination = stage / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(data)
        (stage / 'FONT-DEPENDENCIES.json').write_text(json.dumps([
            {'file': name, 'url': FONT_BASE + url_path, 'sha256': digest}
            for name, url_path, digest, _ in FONT_ASSETS
        ], indent=2) + '\n', encoding='utf-8')
        shutil.copy2(REPO / 'LICENSE', stage / 'LICENSE.txt')
        shutil.copy2(REPO / 'docs/serial-portable.md', stage / 'README.txt')
        write_build_dependencies(stage, arch)
        installer = private / f'tio-gui-{version}-windows-{arch}-setup.exe'
        script = private / 'installer.nsi'
        script.write_text(build_nsis_script(stage, installer, version, arch), encoding='utf-8')
        makensis = find_tool(prefix, 'makensis')
        subprocess.run([makensis, '-V2', str(script)], check=True)
        portable_zip = Path(shutil.make_archive(
            str(private / f'tio-gui-{version}-windows-{arch}-portable'), 'zip', root_dir=stage))
        with lock(output_dir / f'.windows-{arch}-publish.lock'):
            for artifact in (installer, portable_zip):
                fd, temporary = tempfile.mkstemp(prefix='.publish-', dir=output_dir)
                try:
                    with os.fdopen(fd, 'wb') as stream, artifact.open('rb') as source:
                        shutil.copyfileobj(source, stream)
                    os.replace(temporary, output_dir / artifact.name)
                finally:
                    if os.path.exists(temporary):
                        os.unlink(temporary)
        print(output_dir / installer.name)
        print(output_dir / portable_zip.name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prepare-icon', type=Path, help='Generate tio-gui.ico and icon.rc in this build directory')
    parser.add_argument('build', nargs='?', type=Path)
    parser.add_argument('output', nargs='?', type=Path)
    parser.add_argument('--arch', choices=('x86_64', 'arm64'), default='arm64')
    parser.add_argument('--prefix', help='MSYS2 environment prefix (defaults to MINGW_PREFIX)')
    parser.add_argument('--font-cache', type=Path, help='Directory for pinned fallback font cache')
    args = parser.parse_args()
    path_api = load_path_api()
    if args.prepare_icon:
        target = path_api.validate(args.prepare_icon)
        print(prepare_icon(target))
        return
    if not args.build or not args.output:
        parser.error('build and output directories are required unless --prepare-icon is used')
    if os.name != 'nt':
        raise SystemExit('Run package-windows-native.py natively inside MSYS2 on Windows.')
    build_dir = path_api.validate(args.build)
    output_dir = path_api.validate(args.output)
    font_cache = path_api.validate(
        args.font_cache or Path(os.environ.get(
            'TIO_NATIVE_FONT_CACHE',
            str(path_api.paths(f'windows-{args.arch}')['cache'] / 'native-font'),
        ))
    )
    prefix = resolve_prefix(args.prefix)
    package_build(build_dir, output_dir, args.arch, prefix, font_cache)


if __name__ == '__main__':
    main()
