"""Small packaging primitives: private writes, bounded inputs and scoped locks."""
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import tempfile
import time
import urllib.request


def component(value):
    if not value or value in ('.', '..') or '/' in value or '\\' in value or '\x00' in value:
        raise ValueError('Expected one nonempty path component')
    return value


def directory(path):
    path = Path(path).absolute()
    for part in (path, *path.parents):
        if part.is_symlink():
            raise ValueError(f'Linked output directory: {part}')
    path.mkdir(parents=True, exist_ok=True)
    return path


def atomic_bytes(path, data):
    path = Path(path)
    directory(path.parent)
    fd, temporary = tempfile.mkstemp(prefix='.' + path.name + '-', dir=path.parent)
    try:
        with os.fdopen(fd, 'wb') as stream:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


def bounded_read(stream, limit):
    chunks, size = [], 0
    while True:
        chunk = stream.read(min(1024 * 1024, limit + 1 - size))
        if not chunk:
            return b''.join(chunks)
        size += len(chunk)
        if size > limit:
            raise ValueError('Packaging input exceeds size limit')
        chunks.append(chunk)


def file_digest(path, limit):
    digest, size = hashlib.sha256(), 0
    with Path(path).open('rb') as stream:
        while chunk := stream.read(1024 * 1024):
            size += len(chunk)
            if size > limit:
                raise ValueError('Packaging input exceeds size limit')
            digest.update(chunk)
    return digest.hexdigest()


def verified_asset(url, path, digest, limit):
    """Return the same bounded bytes verified and subsequently staged."""
    path = Path(path)
    directory(path.parent)
    if path.is_symlink():
        raise ValueError(f'Linked cache file: {path}')
    if path.exists():
        with path.open('rb') as stream:
            data = bounded_read(stream, limit)
        if hashlib.sha256(data).hexdigest() == digest:
            return data
    with urllib.request.urlopen(url, timeout=60) as response:
        data = bounded_read(response, limit)
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f'Checksum mismatch: {path.name}')
    atomic_bytes(path, data)
    return data


@contextmanager
def lock(path):
    path = Path(path)
    directory(path.parent)
    if path.is_symlink():
        raise ValueError(f'Linked lock: {path}')
    fd = os.open(path, os.O_RDWR | os.O_CREAT | getattr(os, 'O_NOFOLLOW', 0), 0o600)
    try:
        if not stat.S_ISREG(os.fstat(fd).st_mode):
            raise ValueError('Lock must be a regular file')
        if os.name == 'nt':
            import msvcrt
            if os.fstat(fd).st_size == 0:
                os.write(fd, b'0')
            os.lseek(fd, 0, os.SEEK_SET)
            msvcrt.locking(fd, msvcrt.LK_LOCK, 1)
        else:
            import fcntl
            fcntl.flock(fd, fcntl.LOCK_EX)
        yield
    finally:
        os.close(fd)


def check_tree(source, approved=()):
    """Reject cycles/escapes; approved roots are explicit runtime inputs only."""
    source = Path(source).resolve(strict=True)
    roots = (source, *(Path(p).resolve(strict=True) for p in approved))

    def visit(path, ancestors):
        resolved = path.resolve(strict=True)
        if not any(resolved == root or resolved.is_relative_to(root) for root in roots):
            raise ValueError(f'Copy escapes approved roots: {path}')
        if not resolved.is_dir() and not resolved.is_file():
            raise ValueError(f'Unsupported copy input: {path}')
        if resolved.is_dir():
            if resolved in ancestors:
                raise ValueError(f'Copy cycle: {path}')
            for child in resolved.iterdir():
                visit(child, ancestors | {resolved})
    visit(source, set())


def copy_tree(source, target, *, approved=(), preserve=False, **kwargs):
    check_tree(source, () if preserve else approved)
    result = shutil.copytree(source, target, symlinks=preserve, **kwargs)
    if preserve:
        source_root, target_root = Path(source).resolve(), Path(target)
        for path in target_root.rglob('*'):
            if path.is_symlink() and Path(os.readlink(path)).is_absolute():
                original = source_root / path.relative_to(target_root)
                relative = original.resolve(strict=True).relative_to(source_root)
                path.unlink()
                path.symlink_to(os.path.relpath(target_root / relative, path.parent))
    return result


MACOS_STAGE_MARKER = '.tio-gui-completed-stage.json'


@contextmanager
def _directory_fd(path):
    """Anchor every component without following even an ancestor symlink."""
    path = Path(path).absolute()
    if '..' in path.parts or not hasattr(os, 'O_NOFOLLOW'):
        raise ValueError('Cleanup requires a physical directory path')
    fd = os.open(path.anchor, os.O_RDONLY | os.O_DIRECTORY)
    try:
        for part in path.parts[1:]:
            child = os.open(part, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=fd)
            os.close(fd)
            fd = child
        yield fd
    finally:
        os.close(fd)


def _regular_bytes(fd, name):
    child = os.open(name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK, dir_fd=fd)
    with os.fdopen(child, 'rb') as stream:
        info = os.fstat(stream.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_uid != os.getuid() or info.st_nlink != 1:
            raise ValueError('Expected an owned, single-link regular file')
        return bounded_read(stream, 16384)


def _stage_scope(repo, build, output):
    return dict(owner='tio-gui-macos-stage-v1', repo=str(Path(repo).resolve()),
                build=str(Path(build).absolute()), output=str(Path(output).absolute()), uid=os.getuid())


def complete_macos_stage(repo, build, output, stage, artifacts):
    """Call under the publication lock, ONLY after archives and checks succeed.

    This marker is deliberately written after DMG/ZIP creation, so it is never
    shipped. Old unmarked stages cannot acquire ownership through discovery.
    """
    stage, build = Path(stage), Path(build)
    if stage.parent != build:
        raise ValueError('Stage must be an immediate build child')
    with _directory_fd(stage) as fd:
        info = os.fstat(fd)
        record = dict(_stage_scope(repo, build, output), stage=stage.name,
                      device=info.st_dev, inode=info.st_ino, completed_ns=time.time_ns(),
                      artifacts=[component(Path(p).name) for p in artifacts])
        atomic_bytes(stage / MACOS_STAGE_MARKER, (json.dumps(record) + '\n').encode())


def _stage_record(fd, name, scope):
    info = os.fstat(fd)
    try:
        record = json.loads(_regular_bytes(fd, MACOS_STAGE_MARKER))
    except RecursionError as error:
        raise ValueError('Excessively nested stage marker') from error
    if (not isinstance(record, dict) or any(record.get(k) != v for k, v in scope.items())
            or info.st_uid != scope['uid'] or record.get('stage') != name
            or record.get('device') != info.st_dev or record.get('inode') != info.st_ino
            or type(record.get('completed_ns')) is not int or record['completed_ns'] <= 0):
        raise ValueError('Stage ownership mismatch')
    artifacts = record.get('artifacts')
    if (not isinstance(artifacts, list) or len(artifacts) != 2
            or any(not isinstance(p, str) or component(p) != p or not p.startswith('tio-gui-')
                   for p in artifacts) or [Path(p).suffix for p in artifacts] != ['.dmg', '.zip']):
        raise ValueError('Unexpected stage artifacts')
    return record


def _stage_directories(fd, device, *, writable=False):
    """Inspect physical directories only; never chmod files or symlink targets."""
    info = os.fstat(fd)
    if info.st_dev != device or info.st_uid != os.getuid():
        raise ValueError('Unowned directory or mount in stage')
    names = os.listdir(fd)
    if any(name in names for name in ('.keep', '.git')):
        raise ValueError('Protected stage')
    if writable and stat.S_IMODE(info.st_mode) & 0o700 != 0o700:
        os.fchmod(fd, stat.S_IMODE(info.st_mode) | 0o700)
    for name in names:
        info = os.stat(name, dir_fd=fd, follow_symlinks=False)
        if stat.S_ISDIR(info.st_mode):
            child = os.open(name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=fd)
            try:
                if not os.path.samestat(info, os.fstat(child)):
                    raise ValueError('Stage changed during inspection')
                _stage_directories(child, device, writable=writable)
            finally:
                os.close(child)


def remove_private_stage(stage, identity):
    """Remove only a known allocation, or a revalidated completed stage.

    No path-based chmod/onerror retry: rmtree must provide its fd-based symlink
    protection. Permission repair is limited to owned physical directories.
    """
    if not shutil.rmtree.avoids_symlink_attacks:
        return False
    stage = Path(stage)
    try:
        with _directory_fd(stage.parent) as parent:
            fd = os.open(stage.name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=parent)
            try:
                info = os.fstat(fd)
                if (info.st_dev, info.st_ino) != identity:
                    return False
                _stage_directories(fd, info.st_dev)
                _stage_directories(fd, info.st_dev, writable=True)
                if not os.path.samestat(info, os.stat(stage.name, dir_fd=parent, follow_symlinks=False)):
                    return False
                shutil.rmtree(stage.name, dir_fd=parent)
                return True
            finally:
                os.close(fd)
    except (OSError, ValueError, NotImplementedError, TypeError, RecursionError):
        return False


def macos_stage_idle(stage, output, artifacts):
    """An empty, warning-free lsof exit 1 is the only idle result.

    Inspect the exact stage and its archive files (including mounted images),
    never a build/output parent that may contain another repository's work.
    """
    try:
        with _directory_fd(output) as fd:
            for name in artifacts:
                info = os.stat(component(name), dir_fd=fd, follow_symlinks=False)
                if not stat.S_ISREG(info.st_mode) or info.st_uid != os.getuid():
                    return False
        for selection in (['+D', str(stage)], ['--', *(str(Path(output) / p) for p in artifacts)]):
            result = subprocess.run(['/usr/sbin/lsof', '-nP', '-F', 'p', *selection],
                                    capture_output=True, text=True, timeout=15)
            if result.returncode != 1 or result.stdout or result.stderr:
                return False
        return True
    except (OSError, ValueError, subprocess.SubprocessError):
        return False


def retain_macos_stages(repo, build, output, current):
    """Under the publication lock retain newest TWO completed stages plus use.

    Discovery is limited to immediate children of this build and exact marker
    owner/repo/build/output identity. Ambiguity always retains a stage.
    """
    build, output, current = Path(build), Path(output), Path(current)
    removed = []
    try:
        scope = _stage_scope(repo, build, output)
        with _directory_fd(output) as fd:
            pointer = Path(_regular_bytes(fd, 'app-bundle-path.txt').decode().strip())
        if pointer.name != 'tio-gui.app' or pointer.parent.parent != build:
            return removed
        with _directory_fd(build) as parent:
            candidates = []
            for name in os.listdir(parent):
                if not name.startswith('dmg-stage-') or not name.endswith('.noindex'):
                    continue
                fd = None
                try:
                    fd = os.open(name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=parent)
                    record = _stage_record(fd, name, scope)
                    candidates.append((record['completed_ns'], name, record))
                except (OSError, ValueError, UnicodeError, RecursionError):
                    continue
                finally:
                    if fd is not None:
                        os.close(fd)
            candidates.sort(key=lambda item: (item[0], item[1]), reverse=True)
            for _, name, record in candidates[2:]:
                stage = build / name
                if stage in (current, pointer.parent):
                    continue
                try:
                    with _directory_fd(stage) as fd:
                        if _stage_record(fd, name, scope) != record:
                            continue
                        _stage_directories(fd, record['device'])
                    if not macos_stage_idle(stage, output, record['artifacts']):
                        continue
                    # Revalidate marker and identity after the activity probe.
                    with _directory_fd(stage) as fd:
                        if _stage_record(fd, name, scope) != record:
                            continue
                    if remove_private_stage(stage, (record['device'], record['inode'])):
                        removed.append(stage)
                except (OSError, ValueError, UnicodeError, RecursionError):
                    continue
    except (OSError, ValueError, UnicodeError):
        pass
    return removed
