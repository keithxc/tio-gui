# Wave 9 deterministic correctness stress tests

Build only `wave9-parser-test`, `wave9-expect-test`,
`wave9-persistence-test`, and `wave9-benchmark-test`, then run:

```sh
ctest --test-dir "$BUILD" -R '^wave9-' --output-on-failure -j 1
```

Use a resolved external build directory. Native and VTE desktop configurations
register identical shared-logic targets. Agent-only and Windows configurations
retain their existing dependencies and do not register these targets.
No display, serial hardware, installation or running application is required.
The sources are C17 and use the production GLib/GTK/PCRE2 implementations.

- Parser: every two-way split plus fixed varying chunks, ANSI/VT line editing,
  OSC/CSI cancellation/recovery, malformed/incomplete UTF-8, UTF-8 line bounds,
  512 seeded binary streams with varied read boundaries, HEX/text escapes and six checksum IDs with
  known check-vector and empty-input oracles and all line-ending combinations.
- Expect: production configuration parser and runner; only clock/source
  registration is substituted. Binary literal/regex read splits, overlapping
  literal prefixes, stale/pre-accept RX, exact deadline, no next-step tail reuse,
  regex 8192-byte boundary, repeat/pause transitions and malformed config.
- Persistence: seven actual groups with 18 commands each, every supported mode,
  ending/CRC/color, JSON files, every truncated JSON prefix, malformed schemas,
  settings INI, portable INI, alternating checksummed INI with damaged-slot
  recovery and atomic failure. Legacy four-slot INI is tested separately because
  that format cannot represent multiple groups. All fixture files stay beneath
  the build directory and are removed on success.
- Benchmark: 100,000 input lines through the real highlighter, 1,000 checkpoints,
  split partial lines, cached incremental literal searches checked at every
  checkpoint against independent string scans and exact offsets. The complete
  retained suffix is checked, including the 10,000-line and 2 Mi-character caps.
  A separate wide-line phase exercises the character cap. Times measure feed,
  incremental search and cached search calls, excluding oracle construction;
  correctness alone determines success, with a 120-second CTest watchdog.

The benchmark's `wave9 benchmark:` record is in CTest's
`Testing/Temporary/LastTest.log` (or visible with `ctest -V`). It does not measure
GUI rendering, resident process memory or full terminal-screen emulation.
