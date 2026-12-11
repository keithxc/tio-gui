#!/usr/bin/env python3
"""Guarded native CMake/CTest entrypoint; Linux/Windows x86_64 belongs on pk4."""
import argparse
import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile
sys.dont_write_bytecode = True
from package_safety import directory, lock
spec = importlib.util.spec_from_file_location('build_paths', Path(__file__).with_name('build-paths.py'))
api = importlib.util.module_from_spec(spec)
spec.loader.exec_module(api)
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--build', type=Path)
parser.add_argument('--configuration', default='RelWithDebInfo', choices=['Debug', 'Release', 'RelWithDebInfo', 'MinSizeRel'])
parser.add_argument('--test', action='store_true')
args = parser.parse_args()
values = api.paths()
build = api.validate(args.build or values['work'] / 'cmake.noindex', app=sys.platform == 'darwin')
api.environment(values)
with lock(build / '.build.lock'):
    subprocess.run(['cmake', '-S', str(api.REPO), '-B', str(build), '-DCMAKE_BUILD_TYPE=' + args.configuration], check=True)
    subprocess.run(['cmake', '--build', str(build), '--config', args.configuration], check=True)
    if args.test:
        directory(values['tests'])
        logs = tempfile.mkdtemp(prefix='ctest-', dir=values['tests'])
        print('CTest logs: ' + logs, flush=True)
        subprocess.run(['ctest', '--test-dir', str(build), '-C', args.configuration, '--output-on-failure', '--output-log', str(Path(logs) / 'ctest.log')], check=True)
