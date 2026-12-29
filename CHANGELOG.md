# Changelog

## v1.1.2 — 2026-12-29

Polish, startup-performance, and visual-craft release across all 5 platforms
(`linux-x86_64`, `linux-aarch64`, `macos-arm64`, `windows-x86_64`, `windows-arm64`).
See the [v1.1.2 release notes](docs/releases/v1.1.2.md).

- Eliminate the Windows startup black console flash (`conhost.exe` /
  `gdk-pixbuf-query-loaders.exe`) by pre-generating `loaders.cache.in` at
  packaging time, caching `loaders.cache` on disk, and using Win32
  `CreateProcessW` + `CREATE_NO_WINDOW` for any fallback.
- Eliminate the Windows D-Bus session autolaunch stall and warning (`application_id=NULL`,
  `DBUS_SESSION_BUS_ADDRESS=""`, `GIO_USE_VFS=local`, `GTK_USE_PORTAL=0`) and prefer
  native Windows CJK/monospace fonts (`Microsoft YaHei UI` + `Cascadia Mono`/`Consolas`),
  cutting cold start from `9019 ms` to `4693 ms` and warm start from `2628 ms` to `~1.5 s`.
- Refine button/control optical breathing room and flush workspace edge alignment
  across light and dark themes; close dark-mode button bottom borders (including
  connected `Disconnect`), card borders (`@tio_card_border`), and separators; apply
  uniform 10px rounded corners on all four corners of CSD dialogs (`window.csd`).
- Fix scoped headerbar button CSS leaking into the `Tools` popover, oversized CSD
  dialog close buttons, bottom Quick Commands deck whitespace, Connection & Logging
  panel overflow, Send History width, Timed/HEX/Command Editor form alignment,
  Software Updates height, Highlight Rules & Workspace Preview viewport right-edge
  glyph clipping, checkbox `:focus-within` rings, and live `"Baud"` retranslation.
- Add real-geometry layout auditing (`tests/ui_geometry_audit.h`) to
  `ui-adaptive-matrix-test`, `ui-text-audit-test`, and the new 27-state live
  Windows UI audit harness (`tests/windows_ui_audit_test.c`).
- Adopt GPL-3.0 + NO CLAUDE exclusion and preserve verbatim `COPYING`.

## v1.1.1 — 2026-12-27

Formal stable release superseding [v1.0.1](docs/releases/v1.0.1.md), expanding the
release matrix to 5 platforms (`linux-x86_64`, `linux-aarch64`, `macos-arm64`,
`windows-x86_64`, `windows-arm64`). See the [v1.1.1 release notes](docs/releases/v1.1.1.md).

- Restrict window dragging and titlebar gestures strictly to empty space in the
  top `notebook > header` strip so console text selection can never trigger a window move.
- Add a shared serial composer with escaped text, literal UTF-8 and HEX modes,
  byte/checksum previews, Sum8/XOR tails, history and completion-driven timed sends.
- Extend sequences with counted/continuous loops, per-step literal/byte-regex Expect,
  timeout policies and progress. Replace the fixed quick-button layout with editable
  named command groups, a wrapping bar or collapsible right-hand dock, and legacy migration.
- Add Text/HEX/HEX+ASCII views, directional frames, elapsed timestamps, RX/TX
  counters, a selectable frozen viewport, clipboard actions, guarded snippet saves,
  and an Analyzer Binary frame inspector.
- Add logical modem-signal lamps and accessible DTR/RTS/Break controls. Driver
  state and acknowledgements do not establish electrical voltage or timing.
- Add the Telemetry Plotter (up to 6 channels, crosshair, CSV export), CRC-checked
  `.tio-cap` recording with offline replay, and built-in XMODEM checksum/CRC/1K transfers.
- Add rotating receive logs, custom CRT highlight rules, and portable workspace
  profile import/export with diff preview.
- Add localized GitHub Releases update checking (`libsoup-3.0` on Linux, `libcurl`
  on macOS, `WinHTTP` on Windows) with ETag caching, offline fallback, ignore/restore
  controls, and `TIO_GUI_DISABLE_UPDATE_CHECK=1`.
- Fit the connected workspace into three rows and move lower-priority controls
  to overflow at narrow widths; fix GTK 4.14 height-for-width measurement in
  `ui_wrap_layout.h`; adapt dialogs to fonts and all 6 app languages (`en`, `zh_CN`,
  `zh_TW`, `ja`, `ko`, `de`).
- Cache line-console searches and rescan edited lines where safe (p95 literal
  refresh improved from 37.375 ms to 0.070 ms across three 10,000-line tabs on
  macOS arm64).
- Report rejected native-log bytes and retain overflow errors for acknowledgement;
  harden capture retention, transfer file handling, settings imports, plugin
  resources and serial request ownership.
- Add native **Linux ARM64 (`aarch64`)** packaging (`tools-aarch64.json`, AppImage,
  DEB, RPM, Arch ARM, Flatpak, portable `.tar.xz`, Nix `aarch64-linux`) and native
  **Windows ARM64 (`arm64`)** packaging (`CLANGARM64`, NSIS `${IsNativeARM64}` guard,
  portable ZIP). Drop Intel (`x86_64`) macOS packaging (source-only).
