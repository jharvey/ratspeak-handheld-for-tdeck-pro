#!/usr/bin/env python3
"""Catalog for the map picker page (docs/maps/picker.html), from an ia_layout.py plan.

    python3 ia_catalog.py --plan plan_dir --out catalog.json [--check] [--mirror mirror.json]

catalog.json:
  {"format": "rmp3", "made": "...", "items": [item, ...],
   "files": {file name: [item index, bytes, on archive.org 0/1]},
   "places": {place: [1x1 box, ...]},
   "mirror": {file name: url}}          (copies elsewhere, e.g. GitHub release assets)
--check asks archive.org which files are up (ia list per item); without it all count as up.
The page works out file names itself: z03-09_world.tar, z<z>_<10-degree box>_10x10.tar for
zoom 10-14, z15_<1-degree box>_1x1.tar. File sizes are the packs' (a tar is ~1 % bigger).
"""
import argparse
import json
import os
import subprocess
import time


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--plan", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--mirror", default="")
    ap.add_argument("--ia", default=os.path.expanduser("~/ia-venv/bin/ia"))
    a = ap.parse_args()
    items, files = [], {}
    for line in open(os.path.join(a.plan, "files.tsv")):
        item, name, z, size, _ = line.split("\t", 4)
        if item not in items:
            items.append(item)
        if name == "z03-09_world.tar":
            if name in files:
                continue                       # the same file in every item: list it once
        files[name] = [items.index(item), int(size), 1]
    if a.check:
        up = {}
        for item in items:
            r = subprocess.run([a.ia, "list", item], capture_output=True, text=True)
            up[item] = set(r.stdout.split())
        for name, v in files.items():
            v[2] = 1 if name in up[items[v[0]]] or (name == "z03-09_world.tar" and any(name in s for s in up.values())) else 0
    boxes = json.load(open(os.path.join(a.plan, "boxes.json")))
    out = {"format": "rmp3", "made": time.strftime("%Y-%m-%d %H:%M"), "items": items, "files": files,
           "places": boxes["places"], "mirror": json.load(open(a.mirror)) if a.mirror else {}}
    with open(a.out, "w") as f:
        json.dump(out, f, separators=(",", ":"), sort_keys=True)
    print("%s: %d items, %d files (%d up), %d places, %d KB" % (a.out, len(items), len(files),
          sum(v[2] for v in files.values()), len(out["places"]), os.path.getsize(a.out) // 1024))


if __name__ == "__main__":
    main()
