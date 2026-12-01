import sys as _build_sys
_build_sys.dont_write_bytecode = True
from build_environment import setup as _setup_build_environment
_setup_build_environment()
#!/usr/bin/env python3
import os, socket, subprocess, sys, tempfile, threading, time

def crc(data):
    value = 0xffff
    for byte in data:
        value ^= byte
        for _ in range(8): value = (value >> 1) ^ (0xa001 if value & 1 else 0)
    return value.to_bytes(2, 'little')

for failure in ('crc', 'exception', 'timeout'):
    with tempfile.TemporaryDirectory(prefix='mf-') as root:
        path = root + '/s'
        server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        server.bind(path); server.listen(1); server.settimeout(5)
        def peer():
            conn, _ = server.accept()
            with conn:
                request = b''
                while len(request) < 8:
                    chunk = conn.recv(8 - len(request))
                    if not chunk: return
                    request += chunk
                if failure == 'crc':
                    body = bytes.fromhex('01 03 04 12 34 AB CD')
                    bad = bytearray(body + crc(body)); bad[-1] ^= 0xff
                    conn.sendall(bad)
                elif failure == 'exception':
                    body = bytes.fromhex('01 83 02')
                    conn.sendall(body + crc(body))
                else:
                    time.sleep(3)
        thread = threading.Thread(target=peer); thread.start()
        try:
            subprocess.run(
                [sys.argv[1], '-p', '/modbus/roundtrip'],
                env={**os.environ, 'TIO_TEST_MODBUS_ENDPOINT': path, 'TIO_TEST_EXPECT_ERROR': '1'},
                check=True, timeout=6,
            )
            print('PASS Modbus RTU rejects', failure)
        finally:
            thread.join(); server.close()
