#!/usr/bin/env python3
"""Fetch MSYS2 inputs authenticated by an independently supplied database pin.

Set TIO_MINGW_DB_SHA256 from trusted release configuration, not the downloaded
repository. Cached databases are verified against that pin on every invocation.
No package installation hooks are executed. Requires tar and zstd.
"""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
sys.dont_write_bytecode = True
from package_safety import atomic_bytes, bounded_read, directory, file_digest, lock

BASE = 'https://repo.msys2.org/mingw/ucrt64/'
DB_LIMIT = 32 * 1024 * 1024
PACKAGE_LIMIT = 512 * 1024 * 1024
EXPANDED_DB_LIMIT = 128 * 1024 * 1024


def package_name(filename):
    if not re.fullmatch(r'mingw-w64-ucrt-x86_64-[A-Za-z0-9+_.-]+\.pkg\.tar\.zst', filename):
        raise ValueError('Invalid MSYS2 package basename')
    return filename


def download(url, path, digest, limit):
    if path.is_symlink():
        raise ValueError(f'Linked cache entry: {path}')
    if path.exists() and file_digest(path, limit) == digest:
        return
    fd, temporary = tempfile.mkstemp(prefix='.download-', dir=path.parent)
    try:
        actual, size = hashlib.sha256(), 0
        with os.fdopen(fd, 'wb') as output, urllib.request.urlopen(url, timeout=60) as response:
            while chunk := response.read(1024 * 1024):
                size += len(chunk)
                if size > limit:
                    raise ValueError('Download exceeds size limit')
                actual.update(chunk)
                output.write(chunk)
        if actual.hexdigest() != digest:
            raise ValueError(f'Checksum mismatch: {path.name}')
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


def read_database(db):
    packages = {}
    with tempfile.TemporaryFile(dir=db.parent) as expanded:
        process = subprocess.Popen(['zstd', '-dc', str(db)], stdout=subprocess.PIPE)
        try:
            size = 0
            while chunk := process.stdout.read(1024 * 1024):
                size += len(chunk)
                if size > EXPANDED_DB_LIMIT:
                    raise ValueError('Expanded database exceeds size limit')
                expanded.write(chunk)
            if process.wait() != 0:
                raise ValueError('Database decompression failed')
        finally:
            process.stdout.close()
            if process.poll() is None:
                process.kill()
            process.wait()
        expanded.seek(0)
        with tarfile.open(fileobj=expanded, mode='r|') as archive:
            for member in archive:
                if not member.name.endswith('/desc'):
                    continue
                if not member.isfile() or member.size > 1024 * 1024:
                    raise ValueError('Invalid database descriptor')
                with archive.extractfile(member) as stream:
                    content = bounded_read(stream, 1024 * 1024).decode()
                fields = {}
                for block in content.strip().split('\n\n'):
                    lines = block.splitlines()
                    fields[lines[0].strip('%')] = lines[1:]
                package_name(fields['FILENAME'][0])
                if not re.fullmatch(r'[a-fA-F0-9]{64}', fields['SHA256SUM'][0]):
                    raise ValueError('Invalid package checksum')
                packages[fields['NAME'][0]] = fields
    return packages


def fetch(root, pin):
    directory(root)
    with lock(root / '.fetch.lock'):
        cache = directory(root / 'packages')
        db = root / 'ucrt64.db'
        download(BASE + 'ucrt64.db', db, pin, DB_LIMIT)
        packages = read_database(db)
        pending = ['mingw-w64-ucrt-x86_64-gtk4', 'mingw-w64-ucrt-x86_64-json-glib']
        providers = {}
        for name, package in packages.items():
            for provided in package.get('PROVIDES', []):
                providers[re.split(r'[<>=]', provided)[0]] = name
        selected = {}
        while pending:
            name = re.split(r'[<>=]', pending.pop())[0]
            name = name if name in packages else providers.get(name, name)
            if name in selected:
                continue
            if name not in packages:
                raise ValueError(f'Missing dependency: {name}')
            selected[name] = packages[name]
            pending.extend(packages[name].get('DEPENDS', []))
        manifest = []
        for name, package in sorted(selected.items()):
            filename = package_name(package['FILENAME'][0])
            path = cache / filename
            digest = package['SHA256SUM'][0].lower()
            print(filename, flush=True)
            download(BASE + filename, path, digest, PACKAGE_LIMIT)
            marker = root / (filename + '.extracted')
            if marker.is_symlink():
                raise ValueError('Linked extraction marker')
            if not marker.exists():
                subprocess.run(['tar', '--zstd', '-xf', str(path), '-C', str(root)], check=True)
                atomic_bytes(marker, b'')
            manifest.append(dict(name=name, version=package['VERSION'][0], sha256=digest, url=BASE + filename))
        atomic_bytes(root / 'manifest.json', (json.dumps(manifest, indent=2) + '\n').encode())
    print(root / 'ucrt64')


def main():
    spec = importlib.util.spec_from_file_location('tio_paths', Path(__file__).with_name('build-paths.py'))
    api = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(api)
    if sys.platform == 'darwin':
        raise SystemExit('Run Windows/Linux x86_64 builds on pk4; no macOS cross-build')
    pin = os.environ.get('TIO_MINGW_DB_SHA256', '')
    if not re.fullmatch(r'[a-fA-F0-9]{64}', pin):
        raise SystemExit('Set TIO_MINGW_DB_SHA256 to an independently trusted repository database SHA256')
    root = api.validate(Path(sys.argv[1]))
    api.environment()
    fetch(root, pin.lower())


if __name__ == '__main__':
    main()
