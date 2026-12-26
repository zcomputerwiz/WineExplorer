# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Capture a mapped X11 fixture window as displayed by the owned X server."""
import os
import re
import subprocess
import sys

from PIL import ImageGrab

xid, path = sys.argv[1:]
info = subprocess.check_output(["xwininfo", "-id", xid], text=True)
x, y, width, height = [int(re.search(rf"{field}:\s+(-?\d+)", info)[1])
                       for field in ("Absolute upper-left X", "Absolute upper-left Y", "Width", "Height")]
ImageGrab.grab(bbox=(x, y, x + width, y + height), xdisplay=os.environ["DISPLAY"]).save(path)
