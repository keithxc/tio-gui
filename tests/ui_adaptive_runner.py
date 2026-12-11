#!/usr/bin/env python3
"""Run the GTK gate with a private config store, including real VTE settings."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from build_environment import setup

paths = setup(unix_sockets=True)
base = Path(os.environ.get("MYGIT_TESTS_DIR", paths["tests"]))
base.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(prefix="ui-matrix-", dir=base) as root:
    env = dict(os.environ, XDG_CONFIG_HOME=root, XDG_DATA_HOME=root + "/data",
               TIO_MATRIX_ISOLATED_CONFIG=root, GSETTINGS_BACKEND="memory")
    env.pop("TIO_GUI_LANGUAGE", None)
    sys.exit(subprocess.call(sys.argv[1:], env=env))
