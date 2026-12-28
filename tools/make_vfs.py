"""Clang VFS overlay giving case-insensitive lookup of SDK headers on Linux. Usage: make_vfs.py OUT DIR..."""
import json
import os
import sys


def tree(d):
    return [{"type": "directory", "name": e.name, "contents": tree(e.path)} if e.is_dir() else
            {"type": "file", "name": e.name, "external-contents": e.path}
            for e in sorted(os.scandir(d), key=lambda e: e.name)]


roots = [{"type": "directory", "name": os.path.abspath(d), "contents": tree(os.path.abspath(d))} for d in sys.argv[2:]]
with open(sys.argv[1], "w") as f:
    json.dump({"version": 0, "case-sensitive": "false", "overlay-relative": "false", "roots": roots}, f)
