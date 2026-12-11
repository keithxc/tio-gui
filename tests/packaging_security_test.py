#!/usr/bin/env python3
"""Safe packaging regressions. Optional --scratch enables filesystem cases."""
import sys
sys.dont_write_bytecode = True
import argparse
import hashlib
import importlib.util
import io
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

PACKAGING = Path(__file__).resolve().parents[1] / 'packaging'
sys.path.insert(0, str(PACKAGING))
import package_safety as safety
import macos_macho as macho


def module(name, filename):
    spec = importlib.util.spec_from_file_location(name, PACKAGING / filename)
    result = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result


paths = module('packaging_paths_test', 'build-paths.py')
mingw = module('packaging_mingw_test', 'fetch-mingw.py')
SCRATCH = None


class InputTests(unittest.TestCase):
    def test_bounded_stream(self):
        self.assertEqual(safety.bounded_read(io.BytesIO(b'normal'), 6), b'normal')
        with self.assertRaises(ValueError):
            safety.bounded_read(io.BytesIO(b'normal'), 5)
        self.assertEqual(safety.bounded_read(io.BytesIO(b''), 0), b'')

    def test_package_basename(self):
        filename = 'mingw-w64-ucrt-x86_64-gtk4-4.20.3-1-any.pkg.tar.zst'
        self.assertEqual(mingw.package_name(filename), filename)
        for value in ('gtk4.tar', 'packages/gtk4.pkg.tar.zst', ''):
            with self.subTest(value=value), self.assertRaises(ValueError):
                mingw.package_name(value)

    def test_standalone_components(self):
        with patch.object(paths, 'resolver', return_value=None):
            for task, target in (('/build', 'linux'), ('dev', 'nested/target'), ('..', 'linux')):
                with self.subTest(task=task, target=target), self.assertRaises(ValueError):
                    paths.paths(target, task)

    def test_standalone_containment(self):
        with patch.object(paths, 'resolver', return_value=None), patch.object(paths, 'structural', side_effect=lambda p: p):
            result = paths.paths('linux-x86_64', 'release')
        self.assertTrue(result['root'].is_relative_to(paths.FALLBACK_CACHE / paths.PROJECT))
        self.assertEqual(result['root'].name, 'linux-x86_64')

    def test_only_account_resolver_is_discovered(self):
        candidates = []
        def exists(path):
            candidates.append(path)
            return False
        with patch.object(paths, 'is_mm4', return_value=False), patch.dict('os.environ', {}, clear=True), patch.object(Path, 'is_file', exists):
            self.assertIsNone(paths.resolver())
        self.assertEqual(candidates, [paths.account_home() / 'mygit/tools/build-paths.py'])

    def test_cached_asset_returns_verified_bytes(self):
        data = b'ordinary pinned font fixture'
        with patch.object(safety, 'directory'), patch.object(Path, 'is_symlink', return_value=False), patch.object(Path, 'exists', return_value=True), patch.object(Path, 'open', return_value=io.BytesIO(data)), patch.object(safety.urllib.request, 'urlopen') as network:
            self.assertEqual(safety.verified_asset('https://example.invalid/font', Path('font'), hashlib.sha256(data).hexdigest(), 100), data)
            network.assert_not_called()

    def test_download_verifies_before_publication(self):
        data = b'ordinary download fixture'
        with patch.object(safety, 'directory'), patch.object(Path, 'is_symlink', return_value=False), patch.object(Path, 'exists', return_value=False), patch.object(safety.urllib.request, 'urlopen', return_value=io.BytesIO(data)), patch.object(safety, 'atomic_bytes') as publish:
            self.assertEqual(safety.verified_asset('https://example.invalid/font', Path('font'), hashlib.sha256(data).hexdigest(), 100), data)
            publish.assert_called_once_with(Path('font'), data)


class MachOTests(unittest.TestCase):
    def test_architecture_sections_and_install_id(self):
        report = '''/build/libsample.dylib:
/build/libsample.dylib (architecture arm64):
Load command 0
          cmd LC_ID_DYLIB
         name /old/build/libsample.dylib (offset 24)
Load command 1
          cmd LC_LOAD_DYLIB
         name @rpath/libglib.dylib (offset 24)
Load command 2
          cmd LC_RPATH
         path @loader_path/lib (offset 12)
/build/libsample.dylib (architecture x86_64):
Load command 0
          cmd LC_LOAD_DYLIB
         name @executable_path/lib/libglib.dylib (offset 24)
'''
        result = macho.load_commands(report)
        self.assertEqual(set(result), {'arm64', 'x86_64'})
        self.assertEqual(result['arm64']['loads'], ['@rpath/libglib.dylib'])
        self.assertEqual(result['arm64']['rpaths'], ['@loader_path/lib'])
        self.assertEqual(result['x86_64']['loads'], ['@executable_path/lib/libglib.dylib'])
        self.assertEqual(macho.load_commands(report.split('\n', 1)[1]), result)

    def test_loader_and_executable_contexts(self):
        original, executable = Path('/runtime/lib/plugin.dylib'), Path('/app/bin')
        self.assertEqual(macho.expand('@loader_path/data', original, executable), Path('/runtime/lib/data'))
        self.assertEqual(macho.expand('@executable_path/lib', original, executable), Path('/app/bin/lib'))
        contexts = macho.runpaths({'rpaths': ['@loader_path/lib']}, original, executable, (Path('/parent/lib'),))
        self.assertEqual(contexts, (Path('/runtime/lib/lib'), Path('/parent/lib')))

    def test_conflicting_runpaths_are_rejected(self):
        with patch.object(Path, 'is_file', return_value=True), patch.object(Path, 'resolve', lambda p: p):
            with self.assertRaises(ValueError):
                macho.resolve('@rpath/libsample.dylib', Path('/app/main'), Path('/app'), [Path('/first'), Path('/second')])

    def test_inherited_runpath_resolution(self):
        candidate = Path('/parent/lib/libsample.dylib')
        with patch.object(Path, 'is_file', lambda p: p == candidate), patch.object(Path, 'resolve', lambda p: p):
            self.assertEqual(macho.resolve('@rpath/libsample.dylib', Path('/app/plugin'), Path('/app'), [Path('/parent/lib')]), candidate)


class FilesystemTests(unittest.TestCase):
    def setUp(self):
        if SCRATCH is None:
            self.skipTest('Pass --scratch with a resolved task tests directory')
        self.temporary = tempfile.TemporaryDirectory(prefix='packaging-', dir=SCRATCH)
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)

    def test_atomic_file_replacement(self):
        target = self.root / 'manifest.json'
        safety.atomic_bytes(target, b'first')
        safety.atomic_bytes(target, b'second')
        self.assertEqual(target.read_bytes(), b'second')
        self.assertEqual(list(self.root.iterdir()), [target])

    def test_normal_relative_bundle_links(self):
        source = self.root / 'source'
        source.mkdir()
        (source / 'library').write_bytes(b'normal runtime')
        (source / 'alias').symlink_to('library')
        destination = self.root / 'bundle'
        safety.copy_tree(source, destination, preserve=True)
        self.assertTrue((destination / 'alias').is_symlink())
        self.assertEqual((destination / 'alias').read_bytes(), b'normal runtime')

    def test_absolute_internal_links_are_relocated(self):
        source = self.root / 'source'
        source.mkdir()
        (source / 'library').write_bytes(b'normal runtime')
        (source / 'alias').symlink_to(source / 'library')
        destination = self.root / 'bundle'
        safety.copy_tree(source, destination, preserve=True)
        self.assertFalse((destination / 'alias').readlink().is_absolute())
        self.assertEqual((destination / 'alias').resolve(), destination / 'library')

    def test_explicit_runtime_root_materialization(self):
        source, runtime = self.root / 'source', self.root / 'runtime'
        source.mkdir()
        runtime.mkdir()
        (runtime / 'schema').write_text('ordinary schema')
        (source / 'schema').symlink_to(runtime / 'schema')
        destination = self.root / 'bundle'
        safety.copy_tree(source, destination, approved=[runtime])
        self.assertFalse((destination / 'schema').is_symlink())
        self.assertEqual((destination / 'schema').read_text(), 'ordinary schema')

    def test_lock_reusable_after_completion(self):
        for _ in range(2):
            with safety.lock(self.root / 'package.lock'):
                pass


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--scratch', type=Path)
    options, remaining = parser.parse_known_args()
    if options.scratch:
        SCRATCH = paths.validate(options.scratch)
        SCRATCH.mkdir(parents=True, exist_ok=True)
    unittest.main(argv=[sys.argv[0], *remaining])
