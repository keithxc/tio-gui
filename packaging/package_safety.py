"""Small packaging primitives: private writes, bounded inputs and scoped locks."""
from contextlib import contextmanager
import hashlib
import os
from pathlib import Path
import shutil
import stat
import tempfile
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
