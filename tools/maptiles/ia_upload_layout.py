#!/usr/bin/env python3
"""Upload the archive.org map items planned by ia_layout.py (continent / zoom / grid square).

    python3 ia_upload_layout.py --plan plan_dir [--items ratspeak-maps-north-america,...] [--par 3]
                                [--dry-run]

Each file of files.tsv is packed into a tar in --stage (ratdeckpro/packs3/<z>/<X>/<Y>.rmp inside),
uploaded with the `ia` tool and deleted; --par at a time (archive.org caps each connection). A
file already in the item with the same size is skipped, so a stopped run can just be started
again. README.txt, places.txt and boxes.json go into every item; the item's metadata is set on its first
file. Log: --log (one line per step). Needs `ia configure` done once (the owner's login).
"""
import argparse
import concurrent.futures
import json
import os
import subprocess
import sys
import tarfile
import threading
import time

CONT_TITLE = {"north-america": "North America", "south-america": "South America", "europe": "Europe",
              "africa": "Africa", "asia": "Asia", "oceania": "Oceania", "antarctica": "Antarctica"}
LOCK = threading.Lock()


def log(path, msg):
    line = time.strftime("%m-%d %H:%M:%S ") + msg
    with LOCK:
        print(line, flush=True)
        with open(path, "a") as f:
            f.write(line + "\n")


def item_files(ia, item):
    """{name: size} of what the item has, {} if it does not exist yet."""
    try:
        out = subprocess.run([ia, "metadata", item], capture_output=True, text=True, timeout=120).stdout
        md = json.loads(out or "{}")
    except (subprocess.SubprocessError, ValueError):
        return {}
    return {f["name"]: int(f.get("size", 0) or 0) for f in md.get("files", [])}


README = """RatSpeak map packs on archive.org
================================

Offline maps for RatSpeak on the LilyGO T-Deck Pro (an off-grid Reticulum / LXMF messenger).
Project: https://github.com/jharvey/ratspeak-handheld-for-tdeck-pro

Items:  ratspeak-maps-<format>-<continent>   e.g. ratspeak-maps-rmp3-north-america
        format = the pack format (rmp3 here); a later format gets new items, never mixed.

Files:  z<zoom>_<corner>_<size>.tar
        corner = the box's south-west corner, as SRTM / Copernicus name their tiles:
                 N43W070 = latitude 43 N, longitude 70 W (S / E for south / east;
                 2 digits latitude, 3 digits longitude)
        size   = the box in degrees, 10x10 or 1x1
        z03-09_world.tar            zoom 3-9, the whole world (in every item)
        z10_N40W070_10x10.tar       zoom 10 (to 14): 40-50 N, 60-70 W
        z15_N43W070_1x1.tar         zoom 15: 43-44 N, 69-70 W
        The file for a position: round latitude and longitude down, to 10 for zoom 10-14,
        to 1 for zoom 15. Each map pack is in exactly one box (the one its centre is in), so
        when areas overlap (Maine, then New Hampshire, or "100 miles around here") take each
        file once. Look at the neighbouring boxes too near a box edge.

places.txt  the 1x1 boxes each country, state or province covers (Natural Earth borders);
boxes.json  the same for programs: per box its places, Maidenhead square and file names.

Inside every tar: ratdeckpro/packs3/<zoom>/<x>/<y>.rmp - one pack per 16 x 16 web-map tiles
(the usual z/x/y tile grid; 256 x 256 px, 1 bit per pixel, layers: base, labels, contours,
woods, ...). Unpack at the root of the radio's SD card. The format is RatSpeak's own (magic
"RMP3"); the reference decoder is src/boards/tdeck_Pro/MapView.cpp in the project, the tools
that make the packs are in tools/maptiles.

Sources and credits
  United States: U.S. Geological Survey, The National Map (public domain).
  Along the northern US border: Contains information licensed under the Open Government
    Licence - Canada (Natural Resources Canada, Canada Base Map).
  Rest of the world: (c) OpenStreetMap contributors, ODbL (openstreetmap.org/copyright),
    via the Protomaps world build.
  World contour lines: produced using Copernicus WorldDEM-90 (c) DLR e.V. 2010-2014 and
    (c) Airbus Defence and Space GmbH 2014-2018 provided under COPERNICUS by the European
    Union and ESA.
  Zoom 3-9 world map, places, borders: Natural Earth (public domain).
"""


def metadata(item):
    cont = CONT_TITLE.get(item.split("-", 3)[-1], item)
    desc = ("Offline map packs for RatSpeak on the LilyGO T-Deck Pro (an off-grid Reticulum / LXMF messenger): "
            "%s, zoom 3 to 15 where available. Files are named z<zoom>_<south-west corner>_<box size>: "
            "z03-09_world.tar is the whole world (small); z10_N40W070_10x10.tar to z14_N40W070_10x10.tar are "
            "zoom 10 to 14 for one 10 x 10 degree box (here 40-50 N, 60-70 W); z15_N43W070_1x1.tar is zoom 15 for "
            "one 1 x 1 degree box (43-44 N, 69-70 W); README.txt explains the scheme. For a position, round the latitude and longitude down (to 10, or "
            "to 1 for zoom 15). places.txt lists the boxes each country, state or province covers (boxes.json the "
            "same for programs, with the Maidenhead square of each box); a box on a border is one file, take it "
            "once. Unpack every tar at the root of the radio's SD card (ratdeckpro/packs3/...). Sources: United "
            "States: U.S. Geological Survey National Map (public domain; credit: U.S. Geological Survey), along the "
            "northern border Natural Resources Canada (Contains information licensed under the Open Government "
            "Licence - Canada). Rest of the world: (c) OpenStreetMap contributors (ODbL, openstreetmap.org/copyright), "
            "via the Protomaps world build; contour lines from the Copernicus DEM GLO-90 (produced using Copernicus "
            "WorldDEM-90 (c) DLR e.V. 2010-2014 and (c) Airbus Defence and Space GmbH 2014-2018 provided under "
            "COPERNICUS by the European Union and ESA). Low zooms and places: Natural Earth (public domain). "
            "Project: https://github.com/jharvey/ratspeak-handheld-for-tdeck-pro" % cont)
    return ["--metadata=mediatype:data", "--metadata=title:RatSpeak T-Deck Pro map packs: %s" % cont,
            "--metadata=subject:RatSpeak", "--metadata=subject:Reticulum", "--metadata=subject:T-Deck Pro",
            "--metadata=subject:offline maps", "--metadata=subject:OpenStreetMap", "--metadata=description:" + desc]


def build_tar(a, name, members, path):
    roots = {"us": os.path.join(a.maproot, "built", "card"), "world": os.path.join(a.maproot, "built", "world")}
    with tarfile.open(path, "w", format=tarfile.GNU_FORMAT) as t:
        for m in members:
            src, rel = m.split(":", 1)
            t.add(os.path.join(roots[src], rel), arcname=rel, recursive=False)


def upload(a, item, path, name, first):
    cmd = [a.ia, "upload", item, path, "--remote-name=" + name, "--retries", "10"]
    if first:
        cmd += metadata(item)
    for attempt in range(1, 4):
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode == 0:
            return True
        log(a.log, "upload try %d FAILED %s/%s: %s" % (attempt, item, name, (r.stderr or r.stdout)[-300:].replace("\n", " ")))
        time.sleep(300)
    return False


def job(a, item, name, size, members, first):
    path = os.path.join(a.stage, item + "__" + name)
    try:
        log(a.log, "pack %s/%s (%d packs, %.1f MB)" % (item, name, len(members), size / 1e6))
        build_tar(a, name, members, path)
        mb = os.path.getsize(path) / 1e6
        t0 = time.time()
        ok = upload(a, item, path, name, first)
        log(a.log, "%s %s/%s %.1f MB in %d s" % ("done" if ok else "GAVE UP", item, name, mb, time.time() - t0))
        return ok
    except Exception as e:                            # a pack read error, a full disk ...
        log(a.log, "FAILED %s/%s: %r" % (item, name, e))
        return False
    finally:
        if os.path.exists(path):
            os.remove(path)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--plan", required=True)
    ap.add_argument("--items", default="")
    ap.add_argument("--par", type=int, default=3)
    ap.add_argument("--maproot", default="/mnt/maps/ratspeak-maps")
    ap.add_argument("--stage", default=os.path.expanduser("~/iastage"))
    ap.add_argument("--ia", default=os.path.expanduser("~/ia-venv/bin/ia"))
    ap.add_argument("--log", default=os.path.expanduser("~/rscon/ia_layout_upload.log"))
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--skip-world-z14", action="store_true", help="leave out zoom 14 boxes made only of world packs")
    a = ap.parse_args()
    os.makedirs(a.stage, exist_ok=True)
    want = set(x for x in a.items.split(",") if x)
    rows = []
    for line in open(os.path.join(a.plan, "files.tsv")):
        item, name, z, size, mem = line.rstrip("\n").split("\t")
        if want and item not in want:
            continue
        members = mem.split(" ")
        if a.skip_world_z14 and int(z) == 14 and all(m.startswith("world:") for m in members):
            continue                                   # (world zoom 14 is still being compressed)
        rows.append((item, name, int(z), int(size), members))
    items = sorted(set(r[0] for r in rows))
    have = {i: item_files(a.ia, i) for i in items}
    todo = []
    for item, name, z, size, mem in rows:
        h = have[item].get(name)
        if h is not None and abs(h - size) < size * 0.02 + 1024 * 1024:   # (a tar is a little bigger than its packs)
            continue
        todo.append((item, name, size, mem))
    log(a.log, "%d items, %d files planned, %d to upload (%.2f GB)%s" % (
        len(items), len(rows), len(todo), sum(t[2] for t in todo) / 1e9, " DRY RUN" if a.dry_run else ""))
    if a.dry_run:
        for t in todo[:40]:
            print("  %s/%s %.1f MB" % (t[0], t[1], t[2] / 1e6))
        return 0
    # the index files first (small), one item at a time, so each item exists with its metadata
    for item in items:
        first = not have[item]
        readme = os.path.join(a.plan, "README.txt")
        with open(readme, "w") as f:
            f.write(README)
        for idx in ("README.txt", "places.txt", "boxes.json"):
            ok = upload(a, item, os.path.join(a.plan, idx), idx, first)
            log(a.log, "%s %s/%s" % ("done" if ok else "GAVE UP", item, idx))
            first = False
    todo.sort(key=lambda t: (t[0], t[1]))
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=a.par) as ex:
        futs = [ex.submit(job, a, item, name, size, mem, False) for item, name, size, mem in todo]
        for f in concurrent.futures.as_completed(futs):
            failed += 0 if f.result() else 1
    log(a.log, "ALL DONE, %d failed (run again to retry them)" % failed)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
