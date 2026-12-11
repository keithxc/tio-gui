# Changelog

## v1.1.0 — UNRELEASED

Changes since [v1.0.1](docs/releases/v1.0.1.md), through application revision
`70e43db`. Local preflight builds carry the existing `1.0.1` version.

- Add a shared serial composer with escaped text, literal UTF-8 and HEX modes,
  byte/checksum previews, Sum8/XOR tails, history and completion-driven timed sends.
- Extend sequences with counted loops, per-step literal/byte-regex Expect,
  timeout policies and progress. Replace the fixed quick-button layout with
  editable named command groups, a wrapping bar or collapsible dock, and legacy migration.
- Add Text/HEX/HEX+ASCII views, directional frames, elapsed timestamps, RX/TX
  counters, a selectable frozen viewport, clipboard actions and guarded snippet saves.
- Add logical modem-signal lamps and accessible DTR/RTS/Break controls. Driver
  state and acknowledgements do not establish electrical voltage or timing.
- Fit the connected workspace into three rows and move lower-priority controls
  to overflow at narrow widths. Adapt dialogs to fonts and translations,
  refine light/dark rendering and keep binary/frozen-view scrollbars allocated.
- Cache line-console searches and rescan edited lines where safe. Historical
  macOS arm64 measurements put literal refresh at 37.375 ms before and
  0.070 ms after (p95, three tabs with 10,000 lines each).
- Report rejected native-log bytes and retain overflow errors for acknowledgement.
  Tighten capture retention, transfer file handling, settings imports, plugin
  resources and serial request ownership. Share frontend modules with GUI harnesses.

Linux offers the tio/VTE desktop and a native serial edition. macOS uses
native serial and libvterm. Windows gains the shared composer, sequences,
command dock and CRT display in its native COM frontend.

The macOS preflight passed 50/50 CTests and 10 acceptance checks, with one
Linux-only skip. The Linux and Windows packaging preflights await the x86-64 builder.
The [candidate release notes](docs/releases/v1.1.0-draft.md) include the
platform results, benchmark workload and remaining hardware acceptance checks.
