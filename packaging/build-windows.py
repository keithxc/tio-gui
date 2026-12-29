#!/usr/bin/env python3
"""Cross compile with MinGW and stage a self-contained Windows NSIS installer.

Run inside a shell providing MinGW gcc/objdump, CMake, pkg-config, NSIS and
glib-compile-schemas, after fetch-mingw.py. No Windows emulation is needed.
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import struct
import sys
import importlib.util
import tempfile
sys.dont_write_bytecode = True
from package_safety import atomic_bytes, directory, lock, verified_asset
from windows_loaders_cache import write_windows_loaders_cache

repo = Path(__file__).resolve().parents[1]
path_spec = importlib.util.spec_from_file_location("tio_paths", repo / "packaging/build-paths.py")
path_api = importlib.util.module_from_spec(path_spec)
path_spec.loader.exec_module(path_api)
if sys.platform == 'darwin':
    raise SystemExit('Run Windows/Linux x86_64 builds on pk4; no macOS cross-build')
sysroot = Path(sys.argv[1]).resolve()
build = path_api.validate(Path(sys.argv[2]))
output = path_api.validate(Path(sys.argv[3]))
path_api.environment()
directory(build)
directory(output)
# Hold the shared CMake tree for the complete build/package operation.
build_lock = lock(build / '.build.lock')
build_lock.__enter__()
import atexit
atexit.register(lambda: build_lock.__exit__(None, None, None))
private_run = tempfile.TemporaryDirectory(prefix='windows-package-', dir=build)
atexit.register(private_run.cleanup)
private = Path(private_run.name)
prefix = sysroot / ("ucrt64" if (sysroot / "ucrt64").exists() else "mingw64")
icon_images = [(size, (repo / f"data/icons/hicolor/{size}x{size}/apps/io.github.keithxc.tio_gui.png").read_bytes()) for size in (16, 32, 48, 64, 128, 256)]
offset = 6 + 16 * len(icon_images)
icon = struct.pack("<HHH", 0, 1, len(icon_images))
for size, data in icon_images:
    icon += struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(data), offset)
    offset += len(data)
icon += b"".join(data for _, data in icon_images)
atomic_bytes(build / "tio-gui.ico", icon)
atomic_bytes(build / "icon.rc", ('1 ICON "' + (build / "tio-gui.ico").as_posix() + '"\n').encode())
environment = dict(os.environ, PKG_CONFIG_SYSROOT_DIR=str(sysroot),
                   PKG_CONFIG_LIBDIR=str(prefix / "lib/pkgconfig"), PKG_CONFIG_PATH="")
toolchain = build / "toolchain.cmake"
atomic_bytes(toolchain, ('set(CMAKE_SYSTEM_NAME Windows)\n'
                     'set(CMAKE_C_COMPILER x86_64-w64-mingw32-gcc)\n'
                     'set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)\n').encode())
subprocess.run(["cmake", "-S", str(repo), "-B", str(build), "-G", "Ninja",
                "-DTIO_GUI_SERIAL_ONLY=ON", "-DCMAKE_BUILD_TYPE=Release",
                "-DTIO_GUI_WINDOWS_ICON_RC=" + str(build / "icon.rc"),
                "-DCMAKE_EXE_LINKER_FLAGS=" + os.environ.get("TIO_WINDOWS_LDFLAGS", ""),
                "-DCMAKE_TOOLCHAIN_FILE=" + str(toolchain)], env=environment, check=True)
subprocess.run(["cmake", "--build", str(build)], env=environment, check=True)
stage = private / "stage"
(stage / "bin").mkdir(parents=True)
shutil.copy2(build / "tio-gui.exe", stage / "bin/tio-gui.exe")
pending = [stage / "bin/tio-gui.exe"]
# GSubprocess uses GLib's spawn helpers on Windows. DLL import traversal does
# not discover these executables, but runtime pixbuf setup and child processes
# need them even when the destination has no MSYS2 development installation.
for name in ("gdk-pixbuf-query-loaders.exe", "gspawn-win64-helper.exe", "gspawn-win64-helper-console.exe"):
    shutil.copy2(prefix / "bin" / name, stage / "bin" / name)
    pending.append(stage / "bin" / name)
for source in (prefix / "lib/gdk-pixbuf-2.0/2.10.0/loaders").glob("*.dll"):
    destination = stage / "lib/gdk-pixbuf-2.0/2.10.0/loaders" / source.name
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, destination); pending.append(destination)
write_windows_loaders_cache(stage)
available = {p.name.lower(): p for p in (prefix / "bin").glob("*.dll")}
if os.environ.get("TIO_WINDOWS_EXTRA_DLL_DIR"):
    available.update({p.name.lower(): p for p in Path(os.environ["TIO_WINDOWS_EXTRA_DLL_DIR"]).glob("*.dll")})
# Windows system imports; everything else must be packaged, including recursive imports.
system = set("kernel32.dll user32.dll gdi32.dll advapi32.dll shell32.dll ole32.dll oleaut32.dll "
             "ws2_32.dll msvcrt.dll ucrtbase.dll ntdll.dll comdlg32.dll comctl32.dll shlwapi.dll winmm.dll "
             "imm32.dll setupapi.dll cfgmgr32.dll version.dll winspool.drv secur32.dll crypt32.dll "
             "bcrypt.dll dnsapi.dll iphlpapi.dll dwmapi.dll dwrite.dll d2d1.dll d3d11.dll dxgi.dll "
             "opengl32.dll usp10.dll uxtheme.dll normaliz.dll winhttp.dll wtsapi32.dll hid.dll "
             "msimg32.dll psapi.dll d3d9.dll d3dcompiler_47.dll avrt.dll powrprof.dll propsys.dll "
             "userenv.dll shcore.dll dbghelp.dll authz.dll netapi32.dll wintrust.dll "
             "dcomp.dll dxva2.dll mf.dll mfplat.dll mfuuid.dll mfreadwrite.dll ksuser.dll "
             "mswsock.dll oleacc.dll cabinet.dll rpcrt4.dll winusb.dll ncrypt.dll gdiplus.dll bcryptprimitives.dll d3d12.dll".split())
copied = set()
missing = set()
while pending:
    binary = pending.pop()
    report = subprocess.check_output(["x86_64-w64-mingw32-objdump", "-p", str(binary)], text=True)
    for line in report.splitlines():
        if "DLL Name:" not in line: continue
        name = line.split("DLL Name:")[1].strip().lower()
        if name in copied or name in system or name.startswith(("api-ms-win-", "ext-ms-win-")): continue
        if name not in available:
            missing.add(name); continue
        source = available[name]; destination = stage / "bin" / source.name
        shutil.copy2(source, destination); copied.add(name); pending.append(destination)
if missing: raise SystemExit("Missing runtime dependencies: " + ", ".join(sorted(missing)))
for relative in ["share/glib-2.0/schemas", "share/icons/Adwaita", "share/icons/hicolor", "etc/fonts", "share/fontconfig", "share/licenses"]:
    if (prefix / relative).exists(): shutil.copytree(prefix / relative, stage / relative, dirs_exist_ok=True)
subprocess.run(["glib-compile-schemas", str(stage / "share/glib-2.0/schemas")], check=True)
shutil.copytree(build / "locale", stage / "share/locale", dirs_exist_ok=True)
# Pin the fallback font and its license; keep cached downloads across builds.
font_cache = path_api.validate(Path(os.environ.get("TIO_NATIVE_FONT_CACHE", str(path_api.paths('windows-x86_64')['cache'] / 'native-font'))))
font_cache.mkdir(parents=True, exist_ok=True)
font_base = "https://raw.githubusercontent.com/notofonts/noto-cjk/Sans2.004/"
font_assets = [
    ("NotoSansSC-Regular.otf", "Sans/SubsetOTF/SC/NotoSansSC-Regular.otf",
     "faa6c9df652116dde789d351359f3d7e5d2285a2b2a1f04a2d7244df706d5ea9", "share/fonts/NotoSansSC-Regular.otf"),
    ("OFL.txt", "LICENSE", "6a73f9541c2de74158c0e7cf6b0a58ef774f5a780bf191f2d7ec9cc53efe2bf2",
     "share/licenses/NotoSansSC/OFL.txt"),
]
for name, url_path, digest, relative in font_assets:
    source = font_cache / name
    data = verified_asset(font_base + url_path, source, digest, 32 * 1024 * 1024)
    destination = stage / relative
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(data)
(stage / "FONT-DEPENDENCIES.json").write_text(json.dumps([
    {"file": name, "url": font_base + url_path, "sha256": digest}
    for name, url_path, digest, _ in font_assets], indent=2) + "\n")
shutil.copy2(repo / "LICENSE", stage / "LICENSE.txt")
shutil.copy2(repo / "docs/serial-portable.md", stage / "README.txt")
shutil.copy2(sysroot / "manifest.json", stage / "BUILD-DEPENDENCIES.json")
version = (repo / "VERSION").read_text().strip()
installer = private / f"tio-gui-{version}-windows-x86_64-setup.exe"


def nsis(value):
    return str(value).replace("$", "$$").replace('"', '$\\"')


script = private / "installer.nsi"
lines = [
    'Unicode true', '!include "MUI2.nsh"', 'Name "tio-gui Serial"',
    'OutFile "' + nsis(installer) + '"',
    'InstallDir "$LOCALAPPDATA\\Programs\\tio-gui-serial"', 'RequestExecutionLevel user',
    'SetCompressor /SOLID lzma', '!insertmacro MUI_PAGE_WELCOME',
    '!insertmacro MUI_PAGE_LICENSE "' + nsis(repo / "LICENSE") + '"',
    '!insertmacro MUI_PAGE_DIRECTORY', '!insertmacro MUI_PAGE_INSTFILES',
    '!insertmacro MUI_PAGE_FINISH', '!insertmacro MUI_UNPAGE_CONFIRM',
    '!insertmacro MUI_UNPAGE_INSTFILES', '!insertmacro MUI_LANGUAGE "English"',
    'Section "Install"', 'SetOutPath "$INSTDIR"', 'File /r "' + nsis(stage) + '/*"',
    'CreateShortcut "$SMPROGRAMS\\tio-gui Serial.lnk" "$INSTDIR\\bin\\tio-gui.exe"',
    'CreateShortcut "$DESKTOP\\tio-gui Serial.lnk" "$INSTDIR\\bin\\tio-gui.exe"',
    'WriteUninstaller "$INSTDIR\\Uninstall.exe"',
    'WriteRegStr HKCU "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\tio-gui-serial" "DisplayName" "tio-gui Serial"',
    'WriteRegStr HKCU "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\tio-gui-serial" "DisplayVersion" "' + version + '"',
    'WriteRegStr HKCU "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\tio-gui-serial" "UninstallString" \'"$INSTDIR\\Uninstall.exe"\'',
    'SectionEnd', 'Section "Uninstall"',
    'Delete "$SMPROGRAMS\\tio-gui Serial.lnk"', 'Delete "$DESKTOP\\tio-gui Serial.lnk"',
    'DeleteRegKey HKCU "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\tio-gui-serial"',
]
for path in sorted(stage.rglob("*")):
    if path.is_file(): lines.append('Delete "$INSTDIR\\' + nsis(path.relative_to(stage)).replace('/', '\\') + '"')
for path in sorted((p for p in stage.rglob("*") if p.is_dir()), key=lambda p: len(p.parts), reverse=True):
    lines.append('RMDir "$INSTDIR\\' + nsis(path.relative_to(stage)).replace('/', '\\') + '"')
lines.extend(['Delete "$INSTDIR\\Uninstall.exe"', 'RMDir "$INSTDIR"', 'SectionEnd'])
script.write_text("\n".join(lines) + "\n")
subprocess.run(["makensis", "-V2", str(script)], check=True)
portable_zip = Path(shutil.make_archive(str(private / f"tio-gui-{version}-windows-x86_64-portable"), "zip", root_dir=stage))
with lock(output / '.windows-publish.lock'):
    for artifact in (installer, portable_zip):
        # Output may be on a different filesystem; publish verified local bytes.
        fd, temporary = tempfile.mkstemp(prefix='.publish-', dir=output)
        try:
            with os.fdopen(fd, 'wb') as stream, artifact.open('rb') as source:
                shutil.copyfileobj(source, stream)
            os.replace(temporary, output / artifact.name)
        finally:
            if os.path.exists(temporary): os.unlink(temporary)
print(output / installer.name)
print(output / portable_zip.name)
