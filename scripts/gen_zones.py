#!/usr/bin/env python3
"""Writes sdroot/system/time/zones from the host's tz database.

usage: gen_zones.py [<zoneinfo-dir>] > sdroot/system/time/zones

Each line is "<name> <rule>". The rule is the POSIX TZ string that ends every version 2+ TZif
file, i.e. the zone's current rules without its history.
"""

import os
import sys

root = sys.argv[1] if len(sys.argv) > 1 else "/usr/share/zoneinfo"
SKIP_DIRS = {"posix", "right"}
SKIP = {"posixrules", "localtime", "Factory"}

zones = {}
for path, dirs, files in os.walk(root):
    if path == root:
        dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
    for f in files:
        full = os.path.join(path, f)
        name = os.path.relpath(full, root)
        with open(full, "rb") as fh:
            data = fh.read()
        if name in SKIP or data[:4] != b"TZif" or data[4:5] < b"2":
            continue
        rule = data.rstrip(b"\n").rsplit(b"\n", 1)[-1].decode("ascii")
        zones[name] = rule

version = ""
try:
    with open(os.path.join(root, "tzdata.zi")) as fh:
        version = " " + fh.readline().split()[-1]
except OSError:
    pass
print(f"# Time zones from the tz database{version}, written by scripts/gen_zones.py.")
print("# <name> <POSIX TZ rule>")
for name in sorted(zones):
    print(name, zones[name])
