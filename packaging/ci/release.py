#!/usr/bin/env python3
"""Release identity and deterministic asset manifests; never calls GitHub APIs."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

REPO = Path(__file__).resolve().parents[2]


def identity():
    commit = subprocess.check_output(['git', 'rev-parse', 'HEAD^{commit}'], text=True).strip()
    expected = os.environ['GITHUB_SHA']
    if commit != expected:
        raise SystemExit(f'Checkout {commit} differs from event commit {expected}')
    version = (REPO / 'VERSION').read_text().strip()
    if not re.fullmatch(r'\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?', version):
        raise SystemExit('Invalid VERSION')
    ref = os.environ['GITHUB_REF']
    if ref.startswith('refs/tags/') and ref != 'refs/tags/v' + version:
        raise SystemExit('Tag must exactly match vVERSION')
    if os.environ['GITHUB_EVENT_NAME'] == 'push' and ref != 'refs/tags/v' + version:
        raise SystemExit('Release push requires an explicit version tag')
    attempt(os.environ['GITHUB_RUN_ATTEMPT'])
    return dict(commit=commit, version=version, ref=ref,
                repository=os.environ['GITHUB_REPOSITORY'],
                event=os.environ['GITHUB_EVENT_NAME'], run_id=os.environ['GITHUB_RUN_ID'],
                run_attempt=os.environ['GITHUB_RUN_ATTEMPT'])


def digest(path):
    result = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            result.update(chunk)
    return result.hexdigest()


def assets(root, version, platform):
    suffixes = {
        'macos': ['macos-arm64.dmg', 'macos-arm64.zip'],
        'windows': ['windows-x86_64-setup.exe', 'windows-x86_64-portable.zip'],
        'linux': ['linux-x86_64.AppImage', 'linux-x86_64.AppImage.zsync',
                  'linux-x86_64.tar.xz', 'linux-x86_64.deb', 'linux-x86_64.rpm',
                  'linux-x86_64.pkg.tar.zst', 'linux-runtime-sources.tar.xz'],
    }
    names = sorted(f'tio-gui-{version}-{suffix}' for suffix in suffixes[platform])
    for name in names:
        path = root / name
        if path.is_symlink() or not path.is_file() or not path.stat().st_size:
            raise SystemExit(f'Missing/invalid package: {path}')
    return {name: digest(root / name) for name in names}


def attempt(value):
    if not isinstance(value, str) or not re.fullmatch(r'[1-9][0-9]*', value):
        raise SystemExit(f'Invalid run attempt: {value!r}')
    return int(value)


def verify_record(record, current, platform, actual):
    producing = record.get('identity', {})
    produced_attempt = attempt(producing.get('run_attempt'))
    if produced_attempt > attempt(current['run_attempt']):
        raise SystemExit(f'{platform}: provenance comes from a future attempt')
    expected_identity = dict(current, run_attempt=producing['run_attempt'])
    if record != dict(identity=expected_identity, platform=platform, assets=actual):
        raise SystemExit(f'{platform}: provenance or asset checksum mismatch')


def assemble(root, info):
    combined = {}
    platforms = {}
    for platform in ['linux', 'macos', 'windows']:
        record = json.loads((root / f'{platform}-provenance.json').read_text())
        actual = assets(root, info['version'], platform)
        verify_record(record, info, platform, actual)
        platforms[platform] = record
        combined.update(actual)
    (root / 'PROVENANCE.json').write_text(json.dumps(
        dict(identity=info, platforms=platforms, assets=combined), sort_keys=True, indent=2) + '\n')
    for path in root.iterdir():
        if path.name not in {*combined, 'PROVENANCE.json', 'linux-provenance.json',
                             'macos-provenance.json', 'windows-provenance.json', 'SHA256SUMS'}:
            raise SystemExit(f'Unexpected release asset: {path.name}')
    for path in root.glob('*provenance.json'):
        combined[path.name] = digest(path)
    combined['PROVENANCE.json'] = digest(root / 'PROVENANCE.json')
    (root / 'SHA256SUMS').write_text(''.join(
        f'{combined[name]}  {name}\n' for name in sorted(combined)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=['identity', 'record', 'assemble'])
    parser.add_argument('root', nargs='?', type=Path)
    parser.add_argument('--platform', choices=['linux', 'macos', 'windows'])
    args = parser.parse_args()
    info = identity()
    if args.mode == 'identity':
        print(json.dumps(info, sort_keys=True))
        return
    if args.mode == 'record':
        manifest = dict(identity=info, platform=args.platform,
                        assets=assets(args.root, info['version'], args.platform))
        (args.root / f'{args.platform}-provenance.json').write_text(
            json.dumps(manifest, sort_keys=True, indent=2) + '\n')
        return
    assemble(args.root, info)


if __name__ == '__main__':
    main()
