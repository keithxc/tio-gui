#!/usr/bin/env python3
"""Safe packaging regressions. Optional --scratch enables filesystem cases."""
import sys
sys.dont_write_bytecode = True
import argparse
import ast
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import stat
import subprocess
import tempfile
import unittest
from unittest.mock import patch
from types import SimpleNamespace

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


class StageActivityTests(unittest.TestCase):
    def idle(self, result=None, error=None):
        opened = patch.object(safety, '_directory_fd')
        with opened, patch.object(safety.os, 'stat', return_value=SimpleNamespace(st_mode=stat.S_IFREG, st_uid=os.getuid())), patch.object(safety.subprocess, 'run', return_value=result, side_effect=error) as probe:
            idle = safety.macos_stage_idle(Path('/owned/build/stage'), Path('/owned/output'), ['tio-gui-fixture.dmg', 'tio-gui-fixture.zip'])
        return idle, probe

    def test_only_empty_warning_free_lsof_exit_one_is_idle(self):
        for code, stdout, stderr, expected in ((1, '', '', True), (0, 'p123\n', '', False),
                                               (0, '', '', False), (1, '', 'cannot stat', False),
                                               (2, '', '', False), (1, 'partial result', '', False)):
            with self.subTest(code=code, stdout=stdout, stderr=stderr):
                idle, _ = self.idle(SimpleNamespace(returncode=code, stdout=stdout, stderr=stderr))
                self.assertEqual(idle, expected)

    def test_activity_failures_retain_stage(self):
        for error in (FileNotFoundError('lsof unavailable'), PermissionError('restricted'),
                      subprocess.TimeoutExpired('lsof', 15)):
            with self.subTest(error=error):
                self.assertFalse(self.idle(error=error)[0])

    def test_open_image_or_unknown_image_activity_retains_stage(self):
        empty = SimpleNamespace(returncode=1, stdout='', stderr='')
        for image in (SimpleNamespace(returncode=0, stdout='p123\n', stderr=''),
                      SimpleNamespace(returncode=1, stdout='', stderr='cannot inspect image')):
            with self.subTest(image=image):
                idle, probe = self.idle(error=[empty, image])
                self.assertFalse(idle)
                self.assertEqual(probe.call_count, 2)

    def test_permission_repair_uses_directory_fd_and_never_opens_links(self):
        info = SimpleNamespace(st_dev=1, st_uid=os.getuid(), st_mode=stat.S_IFDIR | 0o500)
        with patch.object(safety.os, 'fstat', return_value=info), patch.object(safety.os, 'listdir', return_value=['ordinary-link']), patch.object(safety.os, 'stat', return_value=SimpleNamespace(st_mode=stat.S_IFLNK)), patch.object(safety.os, 'open') as opened, patch.object(safety.os, 'fchmod') as chmod:
            safety._stage_directories(42, 1, writable=True)
            opened.assert_not_called()
            chmod.assert_called_once_with(42, 0o700)
        with patch.object(safety.os, 'fstat', return_value=info), patch.object(safety.os, 'listdir', return_value=['.keep']), patch.object(safety.os, 'fchmod') as chmod:
            with self.assertRaises(ValueError):
                safety._stage_directories(42, 1, writable=True)
            chmod.assert_not_called()

    def test_probe_scope_includes_stage_and_exact_archive_files(self):
        idle, probe = self.idle(SimpleNamespace(returncode=1, stdout='', stderr=''))
        self.assertTrue(idle)
        self.assertEqual([call.args[0] for call in probe.call_args_list], [
            ['/usr/sbin/lsof', '-nP', '-F', 'p', '+D', '/owned/build/stage'],
            ['/usr/sbin/lsof', '-nP', '-F', 'p', '--', '/owned/output/tio-gui-fixture.dmg', '/owned/output/tio-gui-fixture.zip']])
        self.assertTrue(all(call.kwargs['timeout'] == 15 for call in probe.call_args_list))

    def test_linked_or_missing_archive_is_not_idle(self):
        with patch.object(safety, '_directory_fd'), patch.object(safety.os, 'stat', return_value=SimpleNamespace(st_mode=stat.S_IFLNK)), patch.object(safety.subprocess, 'run') as probe:
            self.assertFalse(safety.macos_stage_idle(Path('/stage'), Path('/output'), ['fixture.dmg']))
            probe.assert_not_called()
        with patch.object(safety, '_directory_fd', side_effect=FileNotFoundError):
            self.assertFalse(safety.macos_stage_idle(Path('/stage'), Path('/output'), ['fixture.dmg']))

    def test_publication_orders_marker_pointer_and_retention_under_lock(self):
        tree = ast.parse((PACKAGING / 'package-macos.py').read_text())
        publication = next(node for node in tree.body if isinstance(node, ast.With)
                           and isinstance(node.items[0].context_expr, ast.Call)
                           and getattr(node.items[0].context_expr.func, 'id', '') == 'lock')
        # Evaluate only the publication block with benign stand-ins, never run
        # the packaging entry point, signing, archive tools or actual cleanup.
        events = []
        class PublicationLock:
            def __enter__(self): events.append('lock')
            def __exit__(self, *args): events.append('unlock')
        class PrivateOutput:
            def iterdir(self): return [Path('/private/fixture.dmg'), Path('/private/fixture.zip')]
        namespace = dict(lock=lambda _: PublicationLock(), release_output=Path('/release'),
                         output=PrivateOutput(), repo=Path('/repo'), build=Path('/build'),
                         stage=Path('/build/stage'), app=Path('/build/stage/tio-gui.app'),
                         dmg=Path('/private/fixture.dmg'), zip_path=Path('/private/fixture.zip'),
                         os=SimpleNamespace(replace=lambda *args: events.append('artifact')),
                         complete_macos_stage=lambda *args: events.append('marker'),
                         atomic_bytes=lambda *args: events.append('pointer'),
                         retain_macos_stages=lambda *args: events.append('retain'), completed=False)
        code = compile(ast.Module(body=[publication], type_ignores=[]), '<publication-fixture>', 'exec')
        exec(code, namespace)
        self.assertEqual(events, ['lock', 'artifact', 'artifact', 'marker', 'pointer', 'retain', 'unlock'])
        self.assertTrue(namespace['completed'])
        # Marker creation follows all archive/check subprocesses in the script.
        self.assertFalse(any(isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute)
                             and isinstance(node.func.value, ast.Name) and node.func.value.id == 'subprocess'
                             for statement in tree.body[tree.body.index(publication):] for node in ast.walk(statement)))
        for failure in ('complete_macos_stage', 'atomic_bytes'):
            events.clear()
            namespace['completed'] = False
            original = namespace[failure]
            def fail(*args): raise OSError('benign publication failure')
            namespace[failure] = fail
            with self.assertRaises(OSError):
                exec(code, namespace)
            namespace[failure] = original
            self.assertFalse(namespace['completed'])
            self.assertNotIn('retain', events)

    def test_retention_policy_without_filesystem_writes(self):
        build, output = Path('/owned/build'), Path('/owned/output')
        names = [f'dmg-stage-fixture-{i}.noindex' for i in range(9)]
        records = {name: dict(completed_ns=i, device=1, inode=i, artifacts=['tio-gui-fixture.dmg', 'tio-gui-fixture.zip'])
                   for i, name in enumerate(names)}
        # 0 protected, 1 unmarked, 2 active/unknown, 3 pointed to, 4 current,
        # 5 and 6 disposable, 7 and 8 newest. Unrelated children are ignored.
        def record(fd, name, scope):
            if name == names[1]:
                raise FileNotFoundError('unmarked fixture')
            return records[name]
        def protected(fd, device):
            if fd == build / names[0]:
                raise ValueError('protected fixture')
        def idle(stage, *args): return stage != build / names[2]
        # A context-manager stand-in gives each descriptor its path identity.
        from contextlib import contextmanager
        @contextmanager
        def directory(path): yield path
        with patch.object(safety, '_directory_fd', directory), patch.object(safety, '_regular_bytes', return_value=(str(build / names[3] / 'tio-gui.app') + '\n').encode()), patch.object(safety.os, 'listdir', return_value=[*names, 'unrelated-build', '.macos-package-fixture']), patch.object(safety.os, 'open', side_effect=lambda name, flags, dir_fd: dir_fd / name), patch.object(safety.os, 'close'), patch.object(safety, '_stage_record', side_effect=record), patch.object(safety, '_stage_directories', side_effect=protected), patch.object(safety, 'macos_stage_idle', side_effect=idle), patch.object(safety, 'remove_private_stage', return_value=True) as remove:
            removed = safety.retain_macos_stages(Path('/repo'), build, output, build / names[4])
        self.assertEqual(removed, [build / names[6], build / names[5]])
        self.assertEqual([call.args[0] for call in remove.call_args_list], removed)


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


class StageRetentionTests(unittest.TestCase):
    setUp = FilesystemTests.setUp

    def fixtures(self, count=5):
        self.build, self.output, self.repo = [self.root / p for p in ('build.noindex', 'output', 'repo')]
        for path in (self.build, self.output, self.repo):
            path.mkdir()
        self.artifacts = [self.output / ('tio-gui-fixture' + suffix) for suffix in ('.dmg', '.zip')]
        for artifact in self.artifacts:
            artifact.write_text('benign archive fixture, not an actual package')
        stages = []
        for index in range(count):
            stage = self.build / f'dmg-stage-fixture-{index}.noindex'
            (stage / 'tio-gui.app/Contents').mkdir(parents=True)
            (stage / 'tio-gui.app/Contents/fixture').write_text('benign staged file')
            with patch.object(safety.time, 'time_ns', return_value=index + 1):
                safety.complete_macos_stage(self.repo, self.build, self.output, stage, self.artifacts)
            stages.append(stage)
        self.point(stages[-1])
        return stages

    def point(self, stage):
        safety.atomic_bytes(self.output / 'app-bundle-path.txt', (str(stage / 'tio-gui.app') + '\n').encode())

    def retain(self, current, idle=True):
        with safety.lock(self.output / '.macos-publish.lock'), patch.object(safety, 'macos_stage_idle', return_value=idle):
            return safety.retain_macos_stages(self.repo, self.build, self.output, current)

    def test_newest_two_are_by_completion_and_preserve_pointer(self):
        stages = self.fixtures()
        # Directory timestamps (changed by Finder or app use) are not completion.
        os.utime(stages[0], ns=(999999999999, 999999999999))
        pointer = (self.output / 'app-bundle-path.txt').read_bytes()
        self.assertEqual(set(self.retain(stages[-1])), set(stages[:3]))
        self.assertTrue(all(stage.exists() for stage in stages[-2:]))
        self.assertEqual((self.output / 'app-bundle-path.txt').read_bytes(), pointer)

    def test_protected_unmarked_and_current_stages_are_preserved(self):
        stages = self.fixtures(7)
        (stages[0] / 'tio-gui.app/Contents/.keep').touch()
        (stages[1] / '.git').write_text('benign protected fixture')
        (stages[2] / safety.MACOS_STAGE_MARKER).unlink()
        self.point(stages[3])
        # Both an older pointer target and the explicit current allocation stay.
        self.assertEqual(self.retain(stages[4]), [])
        self.assertTrue(all(stage.exists() for stage in stages))

    def test_active_and_unknown_stages_are_preserved(self):
        stages = self.fixtures()
        self.assertEqual(self.retain(stages[-1], idle=False), [])
        self.assertTrue(all(stage.exists() for stage in stages))

    def test_owner_scope_excludes_other_repo_build_and_output(self):
        stages = self.fixtures(6)
        for stage, field in zip(stages[:3], ('repo', 'build', 'output')):
            marker = stage / safety.MACOS_STAGE_MARKER
            record = json.loads(marker.read_text())
            record[field] = str(self.root / ('another-' + field))
            marker.write_text(json.dumps(record))
        sibling = self.root / 'sibling-build.noindex'
        sibling.mkdir()
        (sibling / 'ordinary-file').write_text('another build is never scanned')
        self.assertEqual(self.retain(stages[-1]), [stages[3]])
        self.assertTrue(all(stage.exists() for stage in stages[:3]))
        self.assertTrue((sibling / 'ordinary-file').exists())

    def test_malformed_linked_and_nonregular_markers_are_not_owned(self):
        stages = self.fixtures(6)
        (stages[0] / safety.MACOS_STAGE_MARKER).write_text('{benign invalid JSON')
        marker = stages[1] / safety.MACOS_STAGE_MARKER
        marker.rename(self.root / 'marker-fixture')
        marker.symlink_to(self.root / 'marker-fixture')
        marker = stages[2] / safety.MACOS_STAGE_MARKER
        marker.unlink()
        marker.mkdir()
        self.assertEqual(self.retain(stages[-1]), [stages[3]])
        self.assertTrue(all(stage.exists() for stage in stages[:3]))

    def test_missing_malformed_or_linked_pointer_disables_retention(self):
        stages = self.fixtures()
        pointer = self.output / 'app-bundle-path.txt'
        pointer.unlink()
        self.assertEqual(self.retain(stages[-1]), [])
        pointer.write_text(str(self.root / 'unrelated/tio-gui.app'))
        self.assertEqual(self.retain(stages[-1]), [])
        pointer.unlink()
        outside = self.root / 'pointer-fixture'
        outside.write_text(str(stages[0] / 'tio-gui.app'))
        pointer.symlink_to(outside)
        self.assertEqual(self.retain(stages[-1]), [])
        self.assertTrue(all(stage.exists() for stage in stages))

    def test_cleanup_unlinks_symlinks_without_touching_targets_or_modes(self):
        stages = self.fixtures(3)
        outside = self.root / 'innocent-directory'
        outside.mkdir()
        sentinel = outside / 'innocent-file'
        sentinel.write_text('benign outside fixture')
        sentinel.chmod(0o400)
        (outside / '.keep').touch()
        (stages[0] / 'file-link').symlink_to(sentinel)
        (stages[0] / 'directory-link').symlink_to(outside, target_is_directory=True)
        (stages[0] / 'broken-link').symlink_to(self.root / 'absent')
        nested = stages[0] / 'tio-gui.app/Contents'
        (nested / 'fixture').chmod(0o400)
        nested.chmod(0o500)
        self.assertEqual(self.retain(stages[-1]), [stages[0]])
        self.assertEqual(sentinel.read_text(), 'benign outside fixture')
        self.assertEqual(stat.S_IMODE(sentinel.stat().st_mode), 0o400)
        self.assertTrue((outside / '.keep').exists())

    def test_stage_and_ancestor_symlinks_are_never_cleaned(self):
        stages = self.fixtures(3)
        original = stages[0]
        moved = self.root / 'innocent-stage.noindex'
        original.rename(moved)
        original.symlink_to(moved, target_is_directory=True)
        self.assertEqual(self.retain(stages[-1]), [])
        identity = (moved.stat().st_dev, moved.stat().st_ino)
        self.assertFalse(safety.remove_private_stage(original, identity))
        alias = self.root / 'build-link'
        alias.symlink_to(self.build, target_is_directory=True)
        self.assertFalse(safety.remove_private_stage(alias / stages[-1].name,
                         (stages[-1].stat().st_dev, stages[-1].stat().st_ino)))
        self.assertTrue((moved / safety.MACOS_STAGE_MARKER).exists())

    def test_identity_and_marker_changes_during_probe_are_preserved(self):
        stages = self.fixtures(3)
        marker = stages[0] / safety.MACOS_STAGE_MARKER
        def changed(*args):
            marker.write_text('{}')
            return True
        with safety.lock(self.output / '.macos-publish.lock'), patch.object(safety, 'macos_stage_idle', side_effect=changed):
            self.assertEqual(safety.retain_macos_stages(self.repo, self.build, self.output, stages[-1]), [])
        self.assertTrue(stages[0].exists())
        self.assertFalse(safety.remove_private_stage(stages[0], (-1, -1)))

    def test_no_unsafe_rmtree_fallback(self):
        stages = self.fixtures(3)
        with patch.object(safety.shutil.rmtree, 'avoids_symlink_attacks', False):
            self.assertEqual(self.retain(stages[-1]), [])
        self.assertTrue(stages[0].exists())

    def test_link_swap_at_rmtree_does_not_traverse_target(self):
        stages = self.fixtures(3)
        actual_rmtree = safety.shutil.rmtree
        moved = self.root / 'innocent-moved-stage'
        def swapped(name, *, dir_fd):
            stages[0].rename(moved)
            stages[0].symlink_to(moved, target_is_directory=True)
            return actual_rmtree(name, dir_fd=dir_fd)
        with patch.object(safety.shutil, 'rmtree', side_effect=swapped) as remove:
            remove.avoids_symlink_attacks = True
            self.assertEqual(self.retain(stages[-1]), [])
        self.assertTrue((moved / 'tio-gui.app/Contents/fixture').is_file())


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--scratch', type=Path)
    options, remaining = parser.parse_known_args()
    if options.scratch:
        SCRATCH = paths.validate(options.scratch)
        SCRATCH.mkdir(parents=True, exist_ok=True)
    unittest.main(argv=[sys.argv[0], *remaining])
