"""Initialize isolated build/test output before fixture or child creation."""
import importlib.util
import os
from pathlib import Path
import sys
sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location('tio_build_paths', Path(__file__).resolve().parents[1] / 'packaging/build-paths.py')
api = importlib.util.module_from_spec(spec)
spec.loader.exec_module(api)


def setup(*, unix_sockets=False):
    return api.environment(unix_sockets=unix_sockets)


if __name__ == '__main__':
    # The native tools UI binds a filesystem socket as part of its Modbus test.
    setup(unix_sockets=True)
    os.execv(sys.argv[1], sys.argv[1:])
