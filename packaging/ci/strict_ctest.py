#!/usr/bin/env python3
"""Run every registered CTest and prove execution with a fresh JUnit report."""
import argparse
from collections import Counter
import json
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET


def registry_names(report):
    tests = report.get('tests', [])
    names = [test['name'] for test in tests]
    if not names or len(set(names)) != len(names):
        raise ValueError('CTest registry is empty or contains duplicate names')
    for test in tests:
        properties = {item['name']: item['value'] for item in test.get('properties', [])}
        if str(properties.get('DISABLED', False)).lower() not in ('false', 'off', '0'):
            raise ValueError(f"Disabled CTest: {test['name']}")
        if not test.get('command'):
            raise ValueError(f"CTest has no executable command: {test['name']}")
    return names


def validate_junit(path, names):
    root = ET.parse(path).getroot()
    cases = list(root.iter('testcase'))
    actual = Counter(case.get('name') for case in cases)
    expected = Counter(names)
    if actual != expected:
        raise ValueError(f'CTest execution coverage mismatch: expected {expected}, got {actual}')
    for case in cases:
        if case.get('status') != 'run' or any(case.find(tag) is not None for tag in ('skipped', 'failure', 'error')):
            raise ValueError(f"CTest did not pass by execution: {case.get('name')} ({case.get('status')})")
    for suite in root.iter('testsuite'):
        for attribute in ('disabled', 'skipped', 'failures', 'errors'):
            if int(suite.get(attribute, '0')) != 0:
                raise ValueError(f'JUnit reports {attribute}: {suite.get(attribute)}')


def run_suite(build, diagnostics, required=(), prefix=(), timeout=None):
    build = Path(build).resolve()
    diagnostics = Path(diagnostics).resolve()
    diagnostics.mkdir(parents=True, exist_ok=True)
    junit = diagnostics / 'ctest.xml'
    # A failed invocation must never be accepted using a previous run's report.
    junit.unlink(missing_ok=True)
    registry = subprocess.check_output(['ctest', '--test-dir', str(build), '--show-only=json-v1'], text=True)
    (diagnostics / 'ctest-registry.json').write_text(registry)
    names = registry_names(json.loads(registry))
    if not set(required).issubset(names):
        raise ValueError(f'Missing required CTests: {sorted(set(required) - set(names))}')
    command = [*prefix, 'ctest', '--test-dir', str(build), '--output-on-failure',
               '--no-tests=error', '--output-junit', str(junit),
               '--output-log', str(diagnostics / 'ctest.log')]
    if timeout is not None:
        command.extend(['--timeout', str(timeout)])
    result = subprocess.run(command)
    validate_junit(junit, names)
    if result.returncode:
        raise ValueError(f'CTest exited {result.returncode}')
    print(f'PASS: all {len(names)} registered CTests executed without skips', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('diagnostics', type=Path)
    parser.add_argument('--headless', action='store_true')
    args = parser.parse_args()
    prefix = []
    if args.headless:
        # Match the unified Linux acceptance display and D-Bus environment.
        prefix = ['dbus-run-session', '--', sys.executable,
                  str(Path(__file__).resolve().parents[2] / 'tests/headless.py')]
    run_suite(args.build, args.diagnostics, prefix=prefix)


if __name__ == '__main__':
    main()
