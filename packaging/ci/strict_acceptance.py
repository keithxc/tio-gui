#!/usr/bin/env python3
"""Retain unified acceptance output and reject unexpected top-level skips."""
import argparse
from pathlib import Path
import re
import subprocess
import sys

MACOS_SKIP = 'Linux/VTE CLI, GUI and tio PTY suites including search-zoom (requires Linux VTE build)'


def validate_output(output, platform):
    skips = re.findall(r'^SKIP: (.*)$', output, re.MULTILINE)
    expected = [] if platform == 'linux' else [MACOS_SKIP]
    if skips != expected:
        raise ValueError(f'Unexpected acceptance skips: expected {expected}, got {skips}')
    summaries = re.findall(r'^Acceptance: (\d+) PASS, (\d+) FAIL, (\d+) SKIP$', output, re.MULTILINE)
    if len(summaries) != 1:
        raise ValueError('Missing or duplicate acceptance summary')
    passed, failed, skipped = map(int, summaries[0])
    if passed == 0 or failed or skipped != len(expected):
        raise ValueError(f'Incomplete acceptance: {summaries[0]}')
    # CTest reports these separately from the shell's SKIP counter.
    if re.search(r'\*\*\*(?:Skipped|Not Run|Disabled)', output, re.IGNORECASE):
        raise ValueError('Acceptance contains an unexecuted CTest')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--platform', required=True, choices=('linux', 'macos'))
    parser.add_argument('--log', required=True, type=Path)
    parser.add_argument('builds', nargs='+')
    args = parser.parse_args()
    args.log.parent.mkdir(parents=True, exist_ok=True)
    with args.log.open('w') as log:
        process = subprocess.Popen(['sh', 'tests/acceptance.sh', '--no-build', *args.builds],
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                   text=True, errors='replace')
        for line in process.stdout:
            log.write(line)
            log.flush()
            sys.stdout.write(line)
            sys.stdout.flush()
        status = process.wait()
    validate_output(args.log.read_text(), args.platform)
    if status:
        raise SystemExit(f'Acceptance exited {status}; see {args.log}')


if __name__ == '__main__':
    main()
