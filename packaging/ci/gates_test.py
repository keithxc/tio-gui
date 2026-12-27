#!/usr/bin/env python3
"""Isolated regression fixtures for release gates; no native build or GUI run."""
import argparse
import ast
import contextlib
import io
import json
from pathlib import Path, PureWindowsPath
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import release
import strict_acceptance
import strict_ctest

OUTPUT = None
IDENTITY = dict(commit='a' * 40, version='1.2.3', ref='refs/tags/v1.2.3',
                repository='owner/tio-gui', event='push', run_id='1234', run_attempt='3')
SUFFIXES = {
    'linux-x86_64': release.linux_suffixes('x86_64'),
    'linux-aarch64': release.linux_suffixes('aarch64'),
    'macos-arm64': ['macos-arm64.dmg', 'macos-arm64.zip'],
    'windows-x86_64': ['windows-x86_64-setup.exe', 'windows-x86_64-portable.zip'],
    'windows-arm64': ['windows-arm64-setup.exe', 'windows-arm64-portable.zip'],
}


def junit(names=('one', 'two'), status='run', child='', suite=''):
    return ('<testsuite ' + suite + '>' + ''.join(
        f'<testcase name="{name}" status="{status}">{child}</testcase>' for name in names)
        + '</testsuite>')


class Fixture(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='gate-', dir=OUTPUT)
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)

    def report(self, content):
        path = self.root / 'ctest.xml'
        path.write_text(content)
        return path

    def test_junit_success(self):
        strict_ctest.validate_junit(self.report(junit()), ['one', 'two'])

    def test_junit_rejects_unexecuted_and_failed(self):
        for status, child in [('notrun', '<skipped/>'), ('disabled', ''),
                              ('notrun', ''), ('run', '<failure/>'), ('run', '<error/>'),
                              ('run', '<skipped/>')]:
            with self.subTest(status=status, child=child), self.assertRaises(ValueError):
                strict_ctest.validate_junit(self.report(junit(status=status, child=child)), ['one', 'two'])
        with self.assertRaises(ValueError):
            strict_ctest.validate_junit(self.report(junit().replace(' status="run"', '')), ['one', 'two'])

    def test_junit_exact_registry_multiset(self):
        for names in [('one',), ('one', 'one'), ('one', 'two', 'extra')]:
            with self.subTest(names=names), self.assertRaises(ValueError):
                strict_ctest.validate_junit(self.report(junit(names)), ['one', 'two'])

    def test_junit_suite_skip_even_if_cases_claim_run(self):
        with self.assertRaises(ValueError):
            strict_ctest.validate_junit(self.report(junit(suite='skipped="1"')), ['one', 'two'])

    def test_registry_rejects_disabled_missing_or_duplicates(self):
        good = {'name': 'one', 'command': ['/fake/test']}
        self.assertEqual(strict_ctest.registry_names({'tests': [good]}), ['one'])
        for tests in [[], [good, good], [{'name': 'one'}],
                      [dict(good, properties=[{'name': 'DISABLED', 'value': True}])]]:
            with self.subTest(tests=tests), self.assertRaises(ValueError):
                strict_ctest.registry_names({'tests': tests})

    def test_run_removes_stale_junit_before_failed_invocation(self):
        self.report(junit(('one',)))
        registry = json.dumps({'tests': [{'name': 'one', 'command': ['/fake/test']}]})
        def failed_command(command):
            self.assertFalse((self.root / 'ctest.xml').exists())
            return SimpleNamespace(returncode=1)
        with patch.object(strict_ctest.subprocess, 'check_output', return_value=registry), \
             patch.object(strict_ctest.subprocess, 'run', side_effect=failed_command), \
             self.assertRaises(FileNotFoundError):
            strict_ctest.run_suite(self.root, self.root)

    def test_run_requires_requested_registry_coverage(self):
        registry = json.dumps({'tests': [{'name': 'one', 'command': ['/fake/test']}]})
        with patch.object(strict_ctest.subprocess, 'check_output', return_value=registry), \
             patch.object(strict_ctest.subprocess, 'run') as run, self.assertRaises(ValueError):
            strict_ctest.run_suite(self.root, self.root, required={'missing'})
        run.assert_not_called()

    def test_run_executes_ctest_once_without_build(self):
        registry = json.dumps({'tests': [{'name': 'one', 'command': ['/fake/test']}]})
        def execute(command):
            self.assertEqual(command[0], 'ctest')
            self.assertIn('--output-junit', command)
            self.report(junit(('one',)))
            return SimpleNamespace(returncode=0)
        with patch.object(strict_ctest.subprocess, 'check_output', return_value=registry), \
             patch.object(strict_ctest.subprocess, 'run', side_effect=execute) as run, \
             contextlib.redirect_stdout(io.StringIO()):
            strict_ctest.run_suite(self.root, self.root)
        self.assertEqual(run.call_count, 1)

    def test_nonzero_ctest_exit_rejected_with_passing_report(self):
        registry = json.dumps({'tests': [{'name': 'one', 'command': ['/fake/test']}]})
        def execute(command):
            self.report(junit(('one',)))
            return SimpleNamespace(returncode=1)
        with patch.object(strict_ctest.subprocess, 'check_output', return_value=registry), \
             patch.object(strict_ctest.subprocess, 'run', side_effect=execute), self.assertRaises(ValueError):
            strict_ctest.run_suite(self.root, self.root)

    def test_acceptance_linux_and_macos_skip_contract(self):
        # TAP subcases are intentional parameterization, not shell suite skips.
        strict_acceptance.validate_output('ok 1 subcase # SKIP\nAcceptance: 42 PASS, 0 FAIL, 0 SKIP\n', 'linux')
        strict_acceptance.validate_output('SKIP: ' + strict_acceptance.MACOS_SKIP +
                                          '\nAcceptance: 42 PASS, 0 FAIL, 1 SKIP\n', 'macos')

    def test_acceptance_rejects_missing_dependency_and_false_summary(self):
        outputs = ['SKIP: Linux/plugin (missing optional dependencies: qjs)\nAcceptance: 42 PASS, 0 FAIL, 1 SKIP\n',
                   'Acceptance: 42 PASS, 0 FAIL, 1 SKIP\n', 'Acceptance: 0 PASS, 0 FAIL, 0 SKIP\n',
                   'Acceptance: 42 PASS, 1 FAIL, 0 SKIP\n', 'truncated output\n',
                   '1/1 Test #1: one ***Skipped\nAcceptance: 42 PASS, 0 FAIL, 0 SKIP\n',
                   'Acceptance: 42 PASS, 0 FAIL, 0 SKIP\n' * 2]
        for output in outputs:
            with self.subTest(output=output), self.assertRaises(ValueError):
                strict_acceptance.validate_output(output, 'linux')
        with self.assertRaises(ValueError):
            strict_acceptance.validate_output('Acceptance: 42 PASS, 0 FAIL, 0 SKIP\n', 'macos')

    def test_windows_smoke_uses_absolute_system_powershell(self):
        # Evaluate only the shell executable expression, without running smoke.
        tree = ast.parse((Path(__file__).parent / 'windows-smoke.py').read_text())
        assignments = [node for node in ast.walk(tree) if isinstance(node, ast.Assign)
                       and any(isinstance(target, ast.Name) and target.id == 'shell'
                               for target in node.targets)]
        self.assertEqual(len(assignments), 1)
        expression = ast.Expression(assignments[0].value.elts[0])
        executable = eval(compile(expression, '<powershell path fixture>', 'eval'),
                          {'Path': PureWindowsPath,
                           'os': SimpleNamespace(environ={'SystemRoot': r'C:\Windows'})})
        self.assertEqual(executable, r'C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe')

    def prepare_release(self, attempts=('1', '2', '3', '1', '2')):
        records = {}
        for (platform, suffixes), attempt in zip(SUFFIXES.items(), attempts):
            for suffix in suffixes:
                (self.root / f'tio-gui-1.2.3-{suffix}').write_text(f'fixture-{suffix}')
            records[platform] = dict(identity=dict(IDENTITY, run_attempt=attempt), platform=platform,
                                     assets=release.assets(self.root, '1.2.3', platform))
            (self.root / f'{platform}-provenance.json').write_text(json.dumps(records[platform]))
        return records

    def test_assembly_accepts_mixed_attempts_and_preserves_producers(self):
        records = self.prepare_release()
        release.assemble(self.root, IDENTITY)
        combined = json.loads((self.root / 'PROVENANCE.json').read_text())
        self.assertEqual(combined['identity'], IDENTITY)
        self.assertEqual(combined['platforms'], records)
        checksums = dict(line.split('  ')[::-1] for line in (self.root / 'SHA256SUMS').read_text().splitlines())
        for name, digest in checksums.items():
            self.assertEqual(release.digest(self.root / name), digest)
        self.assertIn('PROVENANCE.json', checksums)
        for platform in release.PLATFORMS:
            self.assertIn(f'{platform}-provenance.json', checksums)

    def test_provenance_rejects_future_and_malformed_attempts(self):
        for value in ['4', '0', '-1', '01', '1.0', '', None, 1, True]:
            record = dict(identity=dict(IDENTITY, run_attempt=value), platform='linux-x86_64', assets={})
            with self.subTest(attempt=value), self.assertRaises(SystemExit):
                release.verify_record(record, IDENTITY, 'linux-x86_64', {})

    def test_provenance_rejects_wrong_identity_fields(self):
        for key in ['run_id', 'commit', 'ref', 'version', 'repository', 'event']:
            record = dict(identity=dict(IDENTITY, **{key: 'different'}), platform='linux-aarch64', assets={})
            with self.subTest(key=key), self.assertRaises(SystemExit):
                release.verify_record(record, IDENTITY, 'linux-aarch64', {})

    def test_assembly_rejects_changed_package_checksum(self):
        records = self.prepare_release()
        for platform in ('linux-x86_64', 'linux-aarch64', 'windows-arm64'):
            with self.subTest(platform=platform):
                filename = next(iter(records[platform]['assets']))
                original = (self.root / filename).read_text()
                (self.root / filename).write_text('tampered')
                with self.assertRaises(SystemExit):
                    release.assemble(self.root, IDENTITY)
                self.assertFalse((self.root / 'SHA256SUMS').exists())
                (self.root / filename).write_text(original)

    def test_assembly_rejects_wrong_platform_or_manifest_checksum(self):
        records = self.prepare_release()
        record = records['linux-aarch64']
        for mutated in [dict(record, platform='windows-arm64'), dict(record, assets={})]:
            (self.root / 'linux-aarch64-provenance.json').write_text(json.dumps(mutated))
            with self.subTest(record=mutated), self.assertRaises(SystemExit):
                release.assemble(self.root, IDENTITY)

    def test_linux_aarch64_tools_manifest_matches_required_keys(self):
        repo = Path(__file__).resolve().parents[2]
        x64 = json.loads((repo / 'packaging/linux/tools.json').read_text(encoding='utf-8'))
        arm64 = json.loads((repo / 'packaging/linux/tools-aarch64.json').read_text(encoding='utf-8'))
        self.assertEqual(set(x64), set(arm64))
        for key in ('sharun', 'appimagetool', 'appimage-runtime', 'nfpm.tar.gz'):
            self.assertNotEqual(x64[key]['sha256'], arm64[key]['sha256'])
            self.assertRegex(arm64[key]['sha256'], r'^[0-9a-f]{64}$')

    def test_windows_native_dll_parser_skips_export_table_self_name(self):
        import importlib.util
        repo = Path(__file__).resolve().parents[2]
        packaging_dir = str(repo / 'packaging')
        sys.path.insert(0, packaging_dir)
        try:
            spec = importlib.util.spec_from_file_location('pkg_win_native', repo / 'packaging/package-windows-native.py')
            mod = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(mod)
        finally:
            sys.path.remove(packaging_dir)
        sample = (
            'The Import Tables:\n'
            '  DLL Name: libgtk-4-1.dll\n'
            '  DLL Name: KERNEL32.dll\n'
            'Export Table:\n'
            '  DLL Name: libpixbufloader-png.dll\n'
            'Delay Import Table:\n'
            '  DLL Name: libpng16-16.dll\n'
        )
        self.assertEqual(
            mod.parse_imported_dlls(sample, 'libpixbufloader-png.dll'),
            ['libgtk-4-1.dll', 'kernel32.dll', 'libpng16-16.dll'],
        )


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    OUTPUT = args.output.resolve()
    OUTPUT.mkdir(parents=True, exist_ok=True)
    unittest.main(argv=[sys.argv[0]], verbosity=2)
