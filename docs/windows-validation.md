# Windows development and validation

Updated 2026-10-03: add native Windows CI and separate the current serial frontend
from the remaining desktop feature-parity and hardware work.

## Current scope

Windows builds `src/serial_windows_main.c`, the native serial frontend retained
from 0.3.7. It supports port discovery, framing, same-COM reconnect, direct input,
text/HEX sends, four basic quick buttons, raw receive logs, profiles, search,
zoom, Chinese/English and themes. See [native serial editions](serial-portable.md)
for the available packages and their limits.

The richer `src/serial_main.c` frontend is currently selected only for macOS and
the optional native Linux build. Windows does not yet include its libvterm
terminal, sequence editor, capture/replay, analyzer, Modbus, file transfers or
sandboxed analysis plugins. Do not advertise desktop feature parity until those
paths are implemented and tested on Windows.

## Native Windows build (`x86_64` UCRT64 and `arm64` CLANGARM64)

Install [MSYS2](https://www.msys2.org/) and open its **UCRT64** terminal on x64
Windows, or its **CLANGARM64** terminal on Windows 11 ARM64. Use the
matching MinGW CMake and dependencies; MSYS2's POSIX CMake builds a different kind
of application. The upstream [CMake guide](https://www.msys2.org/docs/cmake/) and
[CI example](https://github.com/msys2/setup-msys2/blob/master/examples/cmake.yml)
describe this environment.

For **Windows 11 ARM64 (`CLANGARM64`)**, install the `mingw-w64-clang-aarch64-*`
equivalents (`clang`, `lld`, `llvm`, `cmake`, `ninja`, `pkgconf`, `gtk4`,
`pcre2`, `json-glib`, `gettext-tools`, `python`, `openssl`, plus `nsis` for
packaging), configure with `-DCMAKE_C_COMPILER=clang -DCMAKE_RC_COMPILER=windres`,
and package natively with `packaging/package-windows-native.py`:

```sh
icon_rc=$(python packaging/package-windows-native.py --prepare-icon build-arm64)
cmake -S . -B build-arm64 -G Ninja -DTIO_GUI_SERIAL_ONLY=ON \
  -DTIO_GUI_BUILD_AGENT=ON -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=clang -DCMAKE_RC_COMPILER=windres \
  -DTIO_GUI_WINDOWS_ICON_RC="$icon_rc"
cmake --build build-arm64 --parallel 2
python packaging/ci/windows-tests.py build-arm64
python packaging/package-windows-native.py build-arm64 dist-arm64 --arch arm64
```

```sh
pacman -Syu
pacman -S --needed \
  mingw-w64-ucrt-x86_64-gcc \
  mingw-w64-ucrt-x86_64-cmake \
  mingw-w64-ucrt-x86_64-ninja \
  mingw-w64-ucrt-x86_64-pkgconf \
  mingw-w64-ucrt-x86_64-gtk4 \
  mingw-w64-ucrt-x86_64-pcre2 \
  mingw-w64-ucrt-x86_64-json-glib \
  mingw-w64-ucrt-x86_64-gettext-tools \
  mingw-w64-ucrt-x86_64-python \
  mingw-w64-ucrt-x86_64-openssl

cmake -S . -B build-windows -G Ninja \
  -DTIO_GUI_SERIAL_ONLY=ON -DTIO_GUI_BUILD_AGENT=ON \
  -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-windows --parallel 2
ctest --test-dir build-windows --output-on-failure --timeout 60
./build-windows/tio-gui.exe --version
./build-windows/tio-gui.exe
```

If the first update asks you to close the terminal, reopen UCRT64 and complete
the update before installing the remaining packages. This is a development
build: run it from UCRT64 so the matching DLLs are available. Copying the `.exe`
alone does not create a portable package.

For an agent-only build without GTK, use a separate build directory:

```sh
cmake -S . -B build-agent -G Ninja \
  -DTIO_GUI_BUILD_AGENT=ON -DTIO_GUI_BUILD_DESKTOP=OFF \
  -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-agent --parallel 2
ctest --test-dir build-agent --output-on-failure --timeout 60
./build-agent/tio-serial-agent.exe --version
```

This target needs GLib/GIO and JSON-GLib at runtime. Its stdin/stdout protocol is
for the remote gateway; it does not open a network listener itself. Agent tests
exercise the protocol on Windows, while PTY transport cases run only on POSIX
hosts. USB communication still requires Windows driver and hardware validation.

`.github/workflows/windows.yml` builds both the desktop frontend and serial agent
on `windows-latest` (`UCRT64`, x64) and `windows-11-arm` (`CLANGARM64`, ARM64),
then runs `packaging/ci/windows-tests.py` (including `release-update` and
`release-loopback`) on pushes and pull requests. When invoked with `package: true`,
it produces and smoke-tests both `windows-x86_64` (cross-compiled via Nix MinGW
and smoked on `windows-latest`) and `windows-arm64` (packaged and smoked natively
on `windows-11-arm`). A green CI run is not evidence of successful communication
with a physical serial adapter.

## Existing installer pipeline

`packaging/fetch-mingw.py`, `packaging/windows-shell.nix` and
`packaging/build-windows.py` form the existing Linux-to-Windows x86-64 NSIS
pipeline. It records dependency checksums and recursively bundles DLL imports.
`tests/windows_package_smoke.py` checks installation, relocation, font resources,
software tests, application startup, normal shutdown and uninstall under Wine.

The cross-compiler and downloaded GTK dependencies both target UCRT64.
When refreshing the sysroot, set `TIO_MINGW_DB_SHA256` to the digest of
the MSYS2 UCRT64 repository database from trusted build configuration.
The fetcher verifies the database, including a cached copy, before it
uses the package checksums. An already prepared sysroot can be used for
incremental cross-builds without contacting the repository.

### Development checks on 2026-10-03

An isolated Linux x86-64 build using MinGW GCC 15.3, GTK 4.22.4, GLib 2.88.3 and
JSON-GLib 1.10.8 successfully compiled the retained desktop frontend, the serial
agent and the three Windows C test executables. These checks used the existing
MINGW64 sysroot.

The [first native UCRT64 CI run](https://github.com/keithxc/tio-gui/actions/runs/37131772236)
at `fde4e22` then passed desktop and agent compilation, all six registered CTest
groups, and both executable version checks (`0.4.2`). POSIX PTY cases are skipped
on Windows; the integration group verifies that skip explicitly. This does not
establish installer, GUI interaction or physical COM-port acceptance.

## Remaining checkpoints

1. Share terminal, sequence, capture/replay, analysis and Modbus code with the
   native desktop frontend. Add Windows GUI regression coverage before removing
   the retained frontend.
2. Implement portable transfer and plugin backends. The current transfer bridge
   uses Unix-domain sockets and POSIX file descriptors; the Linux plugin runner
   uses seccomp. Selecting `serial_main.c` in CMake alone is insufficient.
3. Validate the built installer on Windows, including a standard-user account,
   paths containing spaces and Chinese characters, installation/upgrade/removal,
   light/dark themes, DPI scaling, clipboard and Chinese IME input.
4. Run byte-exact TX/RX loopback with a physical adapter, including all 256 byte
   values, sustained traffic and log-write failure. Test framing and custom baud
   rates against hardware that supports them.
5. Check USB removal/reinsert, COM number changes, two identical adapters, sleep
   and wake, busy-port errors, DTR/RTS/Break and RTS/CTS. Record the Windows build,
   adapter model/driver, application revision and observed results.
6. Prepare the final signed or explicitly unsigned package and its immutable
   checksums before submitting package-manager manifests. CI diagnostics are not
   release assets and do not establish Windows ARM64 or older Windows support.
