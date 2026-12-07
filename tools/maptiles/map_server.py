#!/usr/bin/env python3
"""The map picker (docs/maps/picker.html) on this computer, with the map files from a local copy.

    python tools/maptiles/map_server.py [--maproot M:/ratspeak-maps] [--plan M:/ratspeak-maps/iaplan]
        [--port 8765]

Then open http://localhost:8765/ in Chrome or Edge. The page sees this server and sends the files
it picked straight from the map tree (built/card, built/world) to the T-Deck: no downloads, no
choosing files. Each file is the same .tar as on archive.org / GitHub, packed on the fly from the
plan's member list (files.tsv from ia_layout.py plan).

    GET /local/files.json        {"tars": [names this copy has]}
    GET /local/tar/<name>        that .tar, streamed
    POST /local/members          ["name", ...] -> {name: [the packs in it]}: the page checks a card

Listens on localhost only.
"""
import argparse
import http.server
import json
import os
import sys
import tarfile
import urllib.parse

PAGE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "docs", "maps")


class Handler(http.server.SimpleHTTPRequestHandler):
    tars = {}                                  # name -> [(root key, rel), ...]
    roots = {}

    def __init__(self, *a, **k):
        super().__init__(*a, directory=PAGE, **k)

    def log_message(self, fmt, *args):
        if args and "/local/tar/" in str(args[0]):
            sys.stderr.write("%s\n" % (fmt % args))

    def do_GET(self):
        path = urllib.parse.unquote(urllib.parse.urlparse(self.path).path)
        if path == "/":
            self.send_response(302)
            self.send_header("Location", "/picker.html")
            self.end_headers()
            return
        if path == "/local/files.json":
            body = json.dumps({"tars": sorted(self.tars)}).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)
            return
        if path.startswith("/local/tar/"):
            name = path[len("/local/tar/"):]
            members = self.tars.get(name)
            if not members:
                self.send_error(404, "no such file in the plan")
                return
            missing = [rel for src, rel in members if not os.path.isfile(os.path.join(self.roots[src], rel))]
            if missing:
                self.send_error(404, "%d packs missing, e.g. %s" % (len(missing), missing[0]))
                return
            size = 1024                                  # end blocks
            for src, rel in members:                     # GNU tar: 512 header + data rounded up
                n = os.path.getsize(os.path.join(self.roots[src], rel))
                size += 512 + (n + 511) // 512 * 512 + (1024 if len(rel) > 99 else 0)
            size = (size + 10239) // 10240 * 10240       # tarfile pads to its record size
            self.send_response(200)
            self.send_header("Content-Type", "application/x-tar")
            self.send_header("Content-Length", str(size))
            self.end_headers()
            try:
                with tarfile.open(fileobj=self.wfile, mode="w|", format=tarfile.GNU_FORMAT) as tf:
                    for src, rel in members:
                        tf.add(os.path.join(self.roots[src], rel), arcname=rel, recursive=False)
            except (BrokenPipeError, ConnectionResetError):
                pass
            return
        super().do_GET()

    def do_POST(self):
        # POST /local/members  ["z14_N40W080_10x10.tar", ...]  ->  {name: ["ratdeckpro/packs3/...", ...]}
        if urllib.parse.urlparse(self.path).path != "/local/members":
            self.send_error(404)
            return
        try:
            names = json.loads(self.rfile.read(int(self.headers.get("Content-Length", "0") or 0)) or b"[]")
        except ValueError:
            self.send_error(400, "bad json")
            return
        body = json.dumps({n: [rel for _, rel in self.tars[n]] for n in names if n in self.tars}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--maproot", default="M:/ratspeak-maps")
    ap.add_argument("--plan", default=None, help="folder with files.tsv (default <maproot>/iaplan)")
    ap.add_argument("--port", type=int, default=8765)
    a = ap.parse_args()
    plan = os.path.join(a.plan or os.path.join(a.maproot, "iaplan"), "files.tsv")
    Handler.roots = {"us": os.path.join(a.maproot, "built", "card"), "world": os.path.join(a.maproot, "built", "world")}
    for line in open(plan):
        item, name, z, size, mem = line.rstrip("\n").split("\t")
        Handler.tars[name] = [tuple(m.split(":", 1)) for m in mem.split(" ")]
    print("%d files from %s; open http://localhost:%d/" % (len(Handler.tars), a.maproot, a.port), flush=True)
    with http.server.ThreadingHTTPServer(("127.0.0.1", a.port), Handler) as srv:
        srv.serve_forever()


if __name__ == "__main__":
    main()
