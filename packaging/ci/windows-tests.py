#!/usr/bin/env python3
"""Verify every native Windows CTest executes; the workflow builds once."""
from pathlib import Path
import sys

from strict_ctest import run_suite

build = Path(sys.argv[1]).resolve()
required = {'settings-store', 'native-serial', 'payload', 'highlighter',
            'ui-adaptive-components', 'ui-text-audit', 'serial-agent',
            'release-update', 'release-loopback'}
run_suite(build, build / 'Testing/strict', required=required, timeout=60)
