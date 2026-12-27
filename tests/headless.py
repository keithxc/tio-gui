#!/usr/bin/env python3
"""Run GUI acceptance on a private X server, independent of desktop focus."""
import sys as _build_sys
_build_sys.dont_write_bytecode = True
from build_environment import setup as _setup_build_environment
_setup_build_environment()
import os
import select
import shutil
import subprocess
import sys

server = subprocess.Popen(
    ["Xvfb", "-displayfd", "1", "-screen", "0", "1600x1000x24", "-nolisten", "tcp", "-noreset"],
    stdout=subprocess.PIPE, text=True,
)
try:
    if not select.select([server.stdout], [], [], 10)[0]:
        raise RuntimeError("Private X server did not start")
    display = server.stdout.readline().strip()
    if not display.isdigit():
        raise RuntimeError("Private X server returned no display number")
    gdk_debug = os.environ.get("GDK_DEBUG", "")
    if "no-portals" not in gdk_debug.split(","):
        gdk_debug = f"{gdk_debug},no-portals" if gdk_debug else "no-portals"
    env = {**os.environ, "DISPLAY": ":" + display, "GDK_BACKEND": "x11", "TIO_GUI_HEADLESS": "1",
           "LC_ALL": "C.UTF-8", "GDK_DEBUG": gdk_debug,
           "GTK_A11Y": "none", "GTK_IM_MODULE": "simple", "GSK_RENDERER": "cairo"}
    # Keep the pointer outside test windows between clients, including GTK tooltip popups.
    xdotool = shutil.which("xdotool")
    if xdotool:
        try:
            subprocess.run([xdotool, "mousemove", "1599", "999"], env=env, check=True)
        except subprocess.CalledProcessError as exc:
            raise RuntimeError("Failed to position pointer on private X server") from exc
    sys.exit(subprocess.run(sys.argv[1:], env=env).returncode)
finally:
    server.terminate()
    try:
        server.wait(timeout=5)
    except subprocess.TimeoutExpired:
        server.kill()
        server.wait()
