# tio-gui

> A lightweight serial workspace for [`tio`](https://github.com/tio/tio) and native OS serial ports, designed for embedded software engineers working with Embedded Linux, RTOS, and MCU boards.
>
> **Website & Showcase:** [https://keithxc.github.io/tio-gui/](https://keithxc.github.io/tio-gui/)

`tio-gui` is a GTK4 desktop console for serial devices. Linux uses tio/VTE by default and also supports native serial. macOS uses POSIX serial with libvterm. Windows has a dedicated GTK4 frontend for native COM ports.

<picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/hero-console-dark.png"><img src="docs/assets/hero-console-light.png" width="1240" height="750" alt="Connected serial console with highlighted boot output, a connection strip and a send strip."></picture>

## What's new in v1.1.2

Tabs, connection controls and the send strip occupy three rows around the connected serial output. With optional panels collapsed, the layout tests require the terminal to occupy at least **86.5% of the inner window height on macOS** and **82.6% on Linux** at 720 and 760 logical pixels. The light and dark console captures above use 668 of 750 pixels for the highlighted viewport (**89.1%**). [Light console](docs/assets/hero-console-light.png) · [Dark console](docs/assets/hero-console-dark.png)

| Dual HEX + ASCII | Quick Commands |
| --- | --- |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/feature-dual-dark.png"><img src="docs/assets/feature-dual-light.png" alt="Serial frames with hexadecimal bytes and their ASCII equivalents side by side."></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/feature-dock-dark.png"><img src="docs/assets/feature-dock-light.png" alt="A named command group in the dock to the right of the live console."></picture> |
| Read hexadecimal bytes alongside their ASCII representation. [Light](docs/assets/feature-dual-light.png) · [Dark](docs/assets/feature-dual-dark.png) | Switch named command groups in a SecureCRT-style dock. [Light](docs/assets/feature-dock-light.png) · [Dark](docs/assets/feature-dock-dark.png) |

| Expect sequences | Narrow-width overflow |
| --- | --- |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/feature-expect-dark.png"><img src="docs/assets/feature-expect-light.png" alt="A two-step sequence with literal Expect conditions and per-step timeouts."></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/feature-overflow-dark.png"><img src="docs/assets/feature-overflow-light.png" alt="Narrow connected window with the overflow menu open."></picture> |
| Wait for a reply or timeout before advancing to the next serial write. [Light](docs/assets/feature-expect-light.png) · [Dark](docs/assets/feature-expect-dark.png) | Open **⋯** to reach controls that no longer fit on the connection strip. [Light](docs/assets/feature-overflow-light.png) · [Dark](docs/assets/feature-overflow-dark.png) |

Repeat the composer payload at a timed interval, send Break or set DTR/RTS. The signal lamps show the driver’s logical state. The [adaptive layout tests](docs/ADAPTIVE_UI_FRAMEWORK.md) check translated controls, popovers and dialogs across fonts, themes and window sizes.

On macOS arm64 with three 10,000-line tabs, incremental literal-search refresh fell from **37.375 ms to 0.070 ms at p95** (about 534×). The [v1.1.2 release notes](docs/releases/v1.1.2.md) give the feature summary, 5-platform package matrix and hardware acceptance boundaries. [Download stable v1.1.2](https://github.com/keithxc/tio-gui/releases/tag/v1.1.2)

## Status

A standalone **Windows/macOS serial edition** is available through
`-DTIO_GUI_SERIAL_ONLY=ON` (the default on those platforms). It uses native serial
APIs. **macOS 1.1.2** brings the Linux serial tools into the shared workspace,
including sequences, CRC/delays, recording/replay, analysis/plugins, Modbus RTU,
file transfers and a libvterm terminal. Developer ID signed and notarized DMG/ZIP packages are available for Apple
Silicon/macOS 26+ (also installable via Homebrew Cask:
`brew install --cask keithxc/tap/tio-gui`). **Windows 1.1.2** (`x64` and `ARM64`) includes a
native serial frontend shipped as both a per-user NSIS installer and a portable ZIP. See
[installation, scope and hardware checks](docs/serial-portable.md).
The Linux tio/VTE edition described below remains the default Linux build.

Current source also includes an **experimental remote serial client** for
iPad/Android and desktop browsers, backed by an optional headless serial agent.
The USB cable stays on the gateway computer; this does not provide local USB
access on the tablet. See [build and use the remote client](docs/remote-serial.md).
It is available from source and the separate `serial-agent` Nix package; desktop
applications do not start the remote gateway automatically.

The [cross-platform delivery backlog](docs/cross-platform.md) records platform
differences and acceptance gates. [Linux distribution preparation](docs/linux-distribution.md)
and [Windows validation](docs/windows-validation.md) cover repository submissions
and the build checks. Those checks must run before their targets are called
validated; adding a workflow does not establish support for every Linux distribution.

### Release matrix

| Target | Packages | Release availability |
| --- | --- | --- |
| Linux `x86_64` | AppImage, DEB, RPM, Arch `.pkg.tar.zst`, Flatpak, portable `.tar.xz`, Nix (`x86_64-linux`) | Published (`v1.1.2`) |
| Linux ARM64 (`aarch64`) | AppImage, DEB, RPM, Arch ARM `.pkg.tar.zst`, Flatpak, portable `.tar.xz`, Nix (`aarch64-linux`) | Published (`v1.1.2`) |
| macOS Apple Silicon (`arm64`, macOS 26+) | Signed & notarized DMG, ZIP, Homebrew Cask | Published (`v1.1.2`) |
| macOS Intel (`x86_64`) | Source build only | Not qualified / not packaged |
| Windows `x64` (`x86_64`) | Per-user NSIS Setup (`.exe`), portable ZIP | Published (`v1.1.2`, unsigned) |
| Windows ARM64 (`arm64`) | Per-user NSIS Setup (`.exe`), portable ZIP (`CLANGARM64`) | Published (`v1.1.2`, unsigned) |

The Linux baseline validated in 0.3.7 targets x86-64 Linux with tio 3.9. Software acceptance covers real
PTY serial transport, Modbus RTU peers, and GTK controls; electrical hardware
limits are recorded in [the acceptance report](docs/acceptance.md).

## Features

### Devices and connection

- Show common `/dev/ttyACM*` and `/dev/ttyUSB*` devices by default, with ACM devices first
- Optionally reveal every `/dev/tty*` device from the window menu
- Select common baud rates, including 1,500,000 baud, or enter a custom rate
- Configure data bits, stop bits, parity, flow control, and local echo per session, in that
  session's own settings expander
- Control DTR/RTS low, high or pulse and send Break through tio. Configure initial
  line levels, pulse duration and RS-485 in the session settings. Hardware and
  driver support determine whether an adapter can apply these options. Candidate
  line indicators report configured/driver-acknowledged state, not measured electrical levels.
- Set the `tio` output character delay and output line delay for slow or fragile receivers
- Start and stop a `tio` session inside an embedded terminal
- Configure automatic reconnection, same/new/latest device selection, exclusions and
  optional notifications/sound. Connection status reflects the serial descriptor
  actually open in tio, with observed reconnect counts and the last disconnect reason.
  Device selection remains delegated to tio.
- Report missing devices, permissions, and process failures clearly

### Sessions

- Run several serial devices at once, one session per tab, each with its own `tio` process,
  terminal, log and settings; a background tab keeps capturing while another is in front
- `Ctrl+T` opens a session, `Ctrl+W` closes one, `Ctrl+PgUp`/`Ctrl+PgDn` and
  `Alt+1`…`Alt+9` switch between them. Drag tabs to reorder; right-click the name to rename.
- Tools → Compare sessions shows two raw logs with common filtering and pause/follow
- Connecting to a port another session already holds is refused with a plain message, and the
  device list marks those ports as in use
- Closing a connected tab or the whole window asks first and drains pending recordings
- Reopen the previous tabs by default, including their order and individual settings;
  restored tabs do not connect on their own. Disable **Reopen sessions on startup**
  in application settings to start with one tab. Existing saved opt-outs are respected;
  if an older installation always starts with one tab, enable this setting before
  closing the application window. Closing individual tabs removes them from the workspace.

### Connection profiles

- Save the device, serial settings, logging options, and quick buttons as a named profile
- Switch profiles, update the active one, duplicate it, or delete it from the toolbar
- Profiles also remember the matching `/dev/serial/by-id` name, so a saved entry keeps working
  after the kernel renumbers `/dev/ttyUSB*`

### Terminal

- Clear both the visible terminal and its scrollback history without sending data to the device
- Search the scrollback with `Ctrl+Shift+F`, including case-sensitive and regular-expression matching
- Follow new output while the view sits at the bottom, and pause following once you scroll up;
  a button reports new output and returns to the bottom
- Selecting text also pauses following in both the terminal and highlight view. Each view
  keeps its own position; new data keeps arriving below while you inspect or copy earlier
  output. Scroll to the bottom, press Enter, or click the bottom button to resume
  (resuming clears the selection). Enter retains normal terminal / send-bar behavior.
  Ctrl+Shift+C copies the selection from the visible view. Retention remains limited to
  10,000 lines, so the oldest output eventually expires during long captures.
- Read the device, baud rate, framing, flow control, connected time, and log size from the status bar
- See received bytes, line count and throughput taken from the serial stream itself, not from
  the rendered terminal, so they stay correct with hex output or timestamps switched on

### Sending

- Send commands from a dedicated bottom input bar or interact directly with the terminal
- Browse the last 100 sent commands with `Up` and `Down`, or pick one from the history list
- Choose the line ending appended to each send: none, LF, CR, or CR+LF
- Organize multiple named Quick Command groups with text or HEX payloads, control-byte
  insertion, line endings, CRC-8/SMBUS, CRC-16/MODBUS or CRC-32/ISO-HDLC, and
  a byte preview before saving. CRC is computed before the line ending; multi-byte
  checksums are appended little-endian. Invalid input prevents saving.
- Optionally delay a quick send by up to 60 seconds; disconnect cancels it
- Periodic auto-send repeats the composer payload at a configured interval, counts
  confirmed writes and stops scheduling on disconnect
- Import/export button groups independently of device and logging settings
- Quick sends use the raw socket so binary values, including Ctrl-T, arrive intact
- Build and save named send sequences with reorderable text/HEX steps, line endings,
  CRC and post-send delays. Optional Expect matches only new RX after send acceptance:
  literal text escapes or bounded byte regex, a 1–60,000 ms timeout, and abort/continue
  behavior. Patterns are limited to 1,024 bytes and regex RX to 8 KiB. Delay follows
  Expect and write completion. Run once or loop; pause, resume or stop per session.
  Disconnect stops the sequence. Closing the sequence editor leaves it running.
- Choose text, HEX or Dual HEX + ASCII receive presentation

### Logging

- Enable timestamps and session logging to a user-selected directory
- Name the log file explicitly or let tio-gui generate a dated name per session
- Choose a device-first or date-first filename rule, or build a custom filename with
  `{device}`, `{date}`, and `{time}` placeholders and inspect the result before connecting
- Append to an existing log or start a new one, and optionally strip control characters
- Open the log directory from the session's settings and see the current log file and its size
- Get a one-time warning when the current log passes a configurable size

### Interface

- Keep the main workspace focused on frequent switches: window-wide appearance, language,
  backup and project details sit in the top-left menu, and everything describing one
  connection sits in that session's own expander
- Follow the desktop theme by default, or explicitly select the light or dark appearance
- Export complete INI backups or portable profiles/buttons/sequences with machine paths,
  device identities and send history removed. Import requires all sessions disconnected.
- Open About for application/tio/GTK/VTE/kernel versions, license and project links;
  copy diagnostics without hostname, local paths or captured device content.
- Select any timestamp format supported by `tio`: 24-hour clock, time since start,
  delta since the previous line, ISO 8601, or Unix epoch, with a live preview
- Open the GitHub project and inspect the application version directly from the settings menu
- Open **Tools → Check for updates…** to compare your version with the latest stable GitHub
  release, read the advisory and open the release page. A small header button announces
  optional and recommended updates. You can ignore a version and restore its notice here.
  Critical advisories stay visible below the header until you update.
- Automatic checks are enabled by default. Turn them off in the update dialog or choose
  **Check Now** for a manual check. Only the public GitHub Releases endpoint is contacted.
  The last successful result stays available offline.
- Choose system default, Simplified Chinese, Traditional Chinese, English, Japanese, Korean or German.
  Core controls update immediately; reopen tools or restart to refresh all existing controls.
- Keyboard shortcuts: `Ctrl+Shift+L` clear, `Ctrl+Shift+C`/`Ctrl+Shift+V` copy and paste,
  `Ctrl+Shift+F` search, `F5` connect, `F6` disconnect. Plain control characters such as
  `Ctrl+C` are never intercepted and always reach the device
- A second launch opens a session in the running window instead of a competing one
- Install a Wayland-compatible desktop entry and branded `tio` application icon

`tio-gui` stays focused on serial workflows (UART / USB-serial / RS-485).
General-purpose network, wireless and fieldbus protocol debuggers (TCP/UDP, MQTT, Modbus TCP, CAN/DBC, BLE)
are intentionally excluded. See [the native serial guide](docs/serial-portable.md) for macOS
and Windows platform boundaries.

## Build on NixOS

```sh
nix develop
build="$(python3 packaging/build-paths.py --purpose work)/cmake"
cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build "$build"
"$build/tio-gui"
```

Build the packaged application:

```sh
package="$(python3 packaging/build-paths.py --purpose dist)/nix-result"
mkdir -p "$(dirname "$package")"
nix build --out-link "$package"
"$package/bin/tio-gui"
```

The project version is maintained in `VERSION`. Check an installed build with
`tio-gui --version`.

Updated 2026-10-13: `packaging/build-paths.py` uses the shared mygit resolver when
available and a user-cache path otherwise. Build/package/test outputs must remain
outside source repositories. `TIO_BUILD_TASK` selects a run; `--platform` selects
its target. Acceptance tests use its work/cache/tests/logs directories; Windows
font downloads use `TIO_NATIVE_FONT_CACHE` or the resolved Windows cache. Package
and dependency-fetch commands reject source-local output arguments. Existing
`.cache` contents may contain retained evidence and are not removed by these
commands. Use the workspace's configured native build host for each platform.

Translatable strings live in `po/tio-gui.pot`. After adding or changing a string, run
`cmake --build "$build" --target update-pot` and merge the result into each catalogue in `po/`.

The [1.1.2 release](https://github.com/keithxc/tio-gui/releases/tag/v1.1.2)
provides `x86_64` and `aarch64` Linux AppImage, DEB, RPM, Arch `.pkg.tar.zst`, portable tarball
and sideloadable Flatpak packages. They include tio 3.9, private runtime
libraries and Latin/CJK fonts. The AppImage uses a static type-2 runtime and
does not require Nix or user namespaces for startup; without FUSE, add
`--appimage-extract-and-run`. Software rendering is the default.

Nix/NixOS users should use the flake (`x86_64-linux` and `aarch64-linux`). The older developer-only
`nix build .#appimage` recipe still requires user namespaces and is not the
portable AppImage published in 1.1.2. Reproduce release packages on `x86_64` or `aarch64`
Linux with `packaging/linux/package.sh /absolute/build/root` (which also builds the `.flatpak` bundle).
See [installation and acceptance boundaries](docs/linux-distribution.md).
These downloadable files do not imply acceptance into AUR, Nixpkgs or Flathub.

The release workflow prepares a draft from a version tag. Publish the draft only
after uploading and verifying all platform packages and their checksums.

## Build on other Linux distributions

Install a C17 compiler, CMake, gettext, pkg-config, GTK4 ≥4.12, VTE for GTK4 ≥0.74,
PCRE2, libsoup 3, JSON-GLib and `tio` 3.9. File transfer uses lrzsz; analysis plugins
require bubblewrap, QuickJS and Lua 5.4. Then run:

```sh
build="$(python3 packaging/build-paths.py --purpose work)/cmake"
cmake -S . -B "$build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$build"
"$build/tio-gui"
```

## Architecture

The GUI launches one `tio` per session as a separate child process attached to that session's VTE
pseudo-terminal. This describes the Linux tio/VTE edition. The native serial editions instead use OS serial APIs; macOS uses the GTK/libvterm workspace and Windows its separate GTK4 frontend with Win32 COM.

Each session also asks `tio` for a unix socket with `--socket` and attaches to it. That socket carries
the bytes as received, unaffected by `--output-mode` or `--timestamp`, and `tio`'s own messages never
appear on it. So one session has three independent streams: the pty that VTE renders, the log file
`tio` writes, and this raw tap. Anything that needs the actual bytes — received counters,
highlighting, filtering, recording and plotting — reads the tap rather than scraping the screen. A socket
path that would not fit in `sun_path` is dropped rather than passed on, because `tio` refuses to start
at all on a long one and connecting matters more than the counters.

The Linux GTK/VTE desktop stores preferences in
`$XDG_CONFIG_HOME/tio-gui/config.ini` (normally `~/.config/tio-gui/config.ini`)
and its `.bk` peer. Native serial editions use `serial.ini` and `serial.ini.bk`.
Saves alternate between the two files; startup validates their checksums and
loads the newest valid snapshot using a wrapping 64-bit counter. See
[settings storage and recovery](docs/settings-storage.md) before editing or
backing up these files; either peer may hold the newest settings.
On Windows the configuration directory normally resolves to
`%LOCALAPPDATA%\tio-gui`.
These are local, plaintext INI files, not a cloud synchronization service.
The file holds general options
(including the theme) under `[general]`, the starting values for a new session under `[defaults]`,
the send history under `[send]`, one `[profile:<name>]` group per saved profile, and one `[tab:<n>]`
group per session that was open at exit. Files written by 0.1.x and 0.2.x are migrated automatically
on first start. Session logs default to the user's `Documents/tio-gui` directory.
The Linux desktop refreshes its complete tab snapshot on normal window close.
The two-file store protects saved snapshots; unsaved edits still require a
normal save, and there is no general autosave timer.

The same configuration directory holds `update-cache.json`. It records the
last successful release check, its ETag and advisory, the ignored tag and the
automatic-check preference. The updater sends the ETag on subsequent requests.
Serial data, device names and session settings stay on the machine.

Settings are split by what they belong to. The window menu holds what there is one of per window:
theme, language, update checks, configuration backup, the device filter and the log size warning.
Everything that describes one link — framing, flow control, delays, local echo, timestamp format,
log filename and log options — sits in that session's own expander, because each tab configures its
own connection.

One window holds every session. Starting tio-gui again opens another tab in it. Developers can set
`TIO_GUI_NON_UNIQUE=1` to run an isolated preview beside an existing window without activating or
controlling it.

The Nix development shell defaults to the `zh_TW.UTF-8` locale for the maintainer's local debugging. Source strings, documentation, packaged defaults, and GitHub communication remain English; release builds follow the user's system locale.

Enabling session logging also enables ISO 8601 line timestamps with millisecond precision. tio-gui always
passes an absolute `--log-file` path, including for automatically named logs, so it can show and monitor
the file it started. `tio` 3.9 does not provide size-based log rotation; tio-gui therefore only warns once
when a log passes the configured size. The separate raw recorder rotates closed parts safely, without truncating tio logs.

## Serial log analysis

Open **Analyze…** for per-session filtering, level counts, expandable JSON/key/value
fields and live numeric curves. Plot JSON paths, key/value names, CSV `col1`/`col2`,
or named regex captures; choose up to three comma-separated fields and click Plot.
Hide individual curves with the legend checkboxes. Selecting text or an entry
pauses following; enable Follow to catch up. Capture and tio logging continue.
Export filtered CSV includes discovered fields and protects spreadsheet formulas.

Open **Telemetry Plotter** in Analyze to graph incoming UART lines such as
`temp=23.50, vref=3.300`, `temp:23.50` or `23.50,3.300`. Up to six
channels share a bounded sample history. Lock the Y range to compare runs at
the same scale, freeze the trace to inspect a sample with the crosshair, or
export the retained samples as CSV. Freezing the plot leaves serial I/O running.

The analyzer retains at most 10,000 normalized lines / 8 MiB, limits each line to
16 KiB, and shows the latest 1000 matches. Counters cover all lines since analysis
was cleared. Numeric curves retain at most 5000 points each. Regex matching and
JSON nesting are bounded. This view is for line-oriented logs, not terminal screen
emulation or byte-exact archival.

## Recording and serial tools

Use the session's recording controls to save RX, TX and serial control events
in a `.tio-cap` file. Timestamps are microseconds relative to the first event.
A CRC on each record and a checked footer on each part detect corruption and
truncation. Linux and macOS support configurable part size, duration and
retention. Open a recording or retained part from Analyze or **Tools → Open
recording / replay…**. Play at 1× or 5×, pause, or step through one event at a
time in a read-only view. Older `.tiocap` files remain readable. Recording
and analyzer retention are separate. Socket attachment has a startup gap; recording
cannot recover earlier bytes.

The session expander contains DTR/RTS/Break, RS-485, reconnect policy, Modbus RTU
(functions 01–06 over the active serial session, zero-based addresses, validated CRC
and echo responses, no automatic retry) and XMODEM/YMODEM/ZMODEM file transfers.
Transfers support cancellation and timeouts; receive into an empty directory.
The built-in XMODEM sender and receiver support 128-byte checksum, 128-byte
CRC and 1 KiB CRC blocks. XMODEM carries no original file length. Leave the
receive size unspecified to preserve every byte, or enter the known byte
count to remove final-block padding while preserving trailing binary data.

The **Tools** menu focuses strictly on serial workflows across Linux and macOS:

| Tool | Scope |
| --- | --- |
| Compare sessions | Read-only latest 200 raw log entries per side, shared filter and pause/follow |
| Open recording / replay | Offline recording playback with single-event stepping, filtering and curve plots |
| Custom highlight rules | Up to 32 user-defined bounded regex rules applied across all serial tabs |

Analyze can save declarative parser rules and run manually reviewed Lua/JavaScript
transformations on one entry snapshot. Plugins have no device API and run in a
bounded sandbox. See [plugin API and examples](docs/plugins.md).

## Command line and acceptance

```sh
tio-gui /dev/ttyUSB0 --baud 115200         # open a new tab and connect
tio-gui --device /dev/ttyACM0 -b 250000 --no-connect
tio-gui --help
nix develop --command sh tests/acceptance.sh
```

The runner builds the VTE and native editions on Linux and the native edition
on macOS. It runs CTest and PTY regressions, including Bash/Readline editing,
and uses Xvfb when available on Linux for GUI checks such as search and
Ctrl+wheel zoom.
Each suite reports PASS, SKIP with a reason, or FAIL. A failure produces a
nonzero exit status. The serial peers are test fixtures.

## Semantic highlighting

An optional line-oriented highlight view consumes the raw tap and uses these conservative defaults:

The highlight view accepts keyboard input through VTE, including Enter, arrows and control
keys. Mouse selection stays local for copying, and unfinished lines (such as shell prompts)
are displayed immediately. Carriage returns overwrite the current line, so progress such as
`10%\r20%\r100%` updates in place. Backspace, ANSI erase-in-line (`CSI K`), and
horizontal cursor movement (`CSI G`, `CSI C`, `CSI D`, and `` CSI ` ``) are supported,
including sequences split across reads. LF (including CR+LF) completes a line;
the analysis log records its final content on LF. CR-only output is treated as
updates to the current line, not as separate log records.
This is a line-oriented log view; horizontal positions count Unicode characters
rather than terminal display cells. Full-screen terminal programs
and cursor-addressed screen updates still require the ordinary terminal view.

The ordinary terminal uses a blinking block cursor. The highlight view shows a
blinking caret at the current remote line position while focused and following
output. Selecting text, browsing history, or leaving the view hides this caret;
remote `CSI ?25l` / `CSI ?25h` also hide/show it. Cursor blinking does not add log
characters or make the highlight buffer editable.

- red: `ERROR`, `FAIL`, `FAILED`, `FATAL`, `PANIC`, `CRITICAL`, `ASSERT`
- yellow: `WARN`, `WARNING`, `TIMEOUT`, `RETRY`
- green: `PASS`, `PASSED`, `OK`, `SUCCESS`, `READY`
- blue: `INFO`, `NOTICE`
- grey: `DEBUG`, `TRACE`
- accent colours: dates and durations, IP and email addresses, URLs, file paths, key/value
  keys, command options, decimal numbers, hexadecimal values or addresses, literals and brackets

Matching is case-insensitive and word-boundary aware to avoid false positives such as highlighting
`OK` inside another word. The renderer consumes the raw tap instead of modifying the terminal stream
or `tio` log output. It discards other terminal control sequences and bounds its scrollback, line length and
matches per rule so malformed device output cannot grow memory without limit. User-defined
regular-expression rules can be layered on after the safe defaults.

### Process isolation

`tio-gui` only signals the exact child process that it started. It never searches for, reconfigures, or terminates `tio` sessions launched by the user or by other applications. If another session already owns a serial device, `tio-gui` reports the resulting conflict instead of interfering with that session.

## License

GPL-3.0-only. See `LICENSE`.


Console reading controls: hold Ctrl and scroll the mouse wheel to change the font
size (6–40pt). The size is shared across tabs and remembered after restarting.
Ctrl+Shift+F opens search in the current terminal/highlight view. Type to locate,
use Enter/F3 for the next match and Shift+Enter/Shift+F3 for the previous match;
Escape closes search. Case-sensitive and regular-expression modes are available.
The highlight view marks all matches and displays current/total, refreshing for
new output without moving your reading position. Search pauses following; use
Back to bottom to resume. Ordinary terminal mode uses VTE's native search and
reports whether a match was found.

### Guarded local output (2026-11-18)

Use `python3 packaging/build-native.py --test` for native CMake/CTest work. It
sets the build tree to `work/cmake.noindex`, actual compiler caches and temporary
directories, and an explicit CTest log. `--build` accepts an existing resolved
root without adding a second project/checkout layout. On mm4 explicit output
arguments also pass the shared disk guard; a missing resolver, wrong disk or low
reserve fails before creating output or starting tools. Other hosts retain their
local cache/temp behavior. Build and package Linux/Windows x86_64 artifacts on pk4.

`package-macos.py` requires the input build tree to have a `.noindex` ancestor;
its fresh app stage also has that suffix. Python acceptance entrypoints initialize
the guarded temporary/cache environment; screenshot and test-root overrides are
validated before use. `TIO_BUILD_TASK` selects the run.

These guarantees apply to these wrappers. Direct CMake/CTest/Swift commands,
IDE/GUI builds and manually launched applications need separate output/cache
arguments; environment variables alone do not intercept them. Nix store outputs
and managed runtime/dependency installation paths retain their existing ownership.
No existing build trees or caches are moved or deleted.

Socket-sensitive Python tests on mm4 use a short validated temporary root at
`<resolved-shared-root>/tio/<checkout-run-user-hash>`, not the long platform
cache path. The hash separates the physical checkout, run/cache and user; each
fixture retains its own tempfile suffix. The same exact-output disk guard runs
before mkdir. A root too long for Darwin Unix sockets fails without `/tmp`
fallback. Other hosts retain their previous temporary-directory behavior.

## License

**GNU GPL-3.0 + No Claude (`LicenseRef-GPL-3.0-No-Claude`)**. See [LICENSE](LICENSE) for the full license terms and No Claude exclusion, and [COPYING](COPYING) for the unmodified verbatim GNU General Public License v3.0 text.
