#!/usr/bin/env python3
"""Relay for the T-Deck Pro remote console over WiFi (firmware: remote/NetConsole.h).

Units dial out to this relay (Settings > WiFi > Remote console, or console
"netcon host <ip> 4404" / "netcon key <key>" / "netcon on"). The relay checks the shared
key both ways, logs every unit's console to <dir>/logs/<name>.log and lets local tools
talk to the units through a control socket (<dir>/ctl.sock, see rscon.py).

  python3 relay.py [--dir ~/rscon] [--port 4404]

The key is read from <dir>/key (one line, made by install.sh). Handshake:
  unit  -> relay   RSCON2 <name> <dest> <nonceU> <build>
  relay -> unit    AUTH2 <nonceR> <hmac(key, "relay|RSCON2|" name "|" dest "|" build "|" nonceU "|" nonceR)>
  unit  -> relay   OK <hmac(key, "unit|RSCON2|" name "|" dest "|" build "|" nonceR "|" nonceU)>
then console text both ways in encrypted records (ChaCha20-Poly1305, see class Sealed).

Each radio has its own key (firmware from 2026-12-03): the radio keeps only
  unit key = "u:" + the first 40 hex digits of hmac(key, "unit-key|" + its MAC)
(it turns the shared key it is given into that at once), and greets with RSCON3 / RSFW3 and its
MAC as a sixth word; everything after is as above with the unit key in place of the key, and
the MAC in the checked greeting ("RSCON3|" name "|" dest "|" build "|" mac). So a key read out of
one radio opens only that radio's link. The shared-key form (RSCON2 / RSFW2) is accepted only
while the file <dir>/allow_master exists. Remove it once every radio is updated.

The older unencrypted form (RSCON1 / RSFW1, firmware before 2026-12-01) is accepted only while
the file <dir>/allow_v1 exists. Remove it once every radio is updated.

Maps over WiFi: the unit (console "mapnet <set>") opens a connection with the greeting RSMAP3
(own key only), the same key check, then asks, one line at a time:
  SETS                 -> SET <name> <files> <bytes> ... END     (the folders in <dir>/maps)
  LIST <set>           -> F <path> <size> <crc32 hex> ... END    (path under the set: packs/...)
  GET <set> <path> <offset>  -> DATA <n> and n bytes, or NO <why>
  BYE
One map session at a time: a second unit gets BUSY (it tries again later), so a home line or a
phone's hotspot carries one radio's maps at a time (the same radio again takes over its old
session). A set is a folder (or a link to one, e.g. on
the NAS) holding packs/<z>/<X>/<Y>.rmp as on a card; its list with sizes and CRC-32s is kept
in <dir>/maps/.<set>.manifest, sent straight away and checked for changed files in the
background.

Firmware update over WiFi: the unit (console "fwnet") opens a second connection with the
greeting RSFW2 instead of RSCON2, the same key check, then
  relay -> unit    IMG <size> <sha256>  and the image   (<dir>/fw/image.bin, put there by
                                                        tools/fw_update.py; or NOIMG <why>)
  unit  -> relay   DONE ok | FAIL <why>
"""
import argparse
import asyncio
import collections
import ctypes
import ctypes.util
import hashlib
import zlib
import hmac
import os
import secrets
import threading
import time

LOG_MAX = 50 * 1024 * 1024


def ts():
    t = time.time()
    return time.strftime("%m-%d %H:%M:%S", time.localtime(t))


def mac(key, msg):
    return hmac.new(key.encode(), msg.encode(), hashlib.sha256).hexdigest()


def unit_key(key, unit_mac):
    """The key one radio keeps (firmware remote/NetConsole.cpp unitKey)."""
    return "u:" + mac(key, "unit-key|" + unit_mac.lower())[:40]


class ChaCha:
    """ChaCha20-Poly1305 from the system's OpenSSL (no Python package needed)."""

    def __init__(self):
        c = self.c = ctypes.CDLL(ctypes.util.find_library("crypto"))
        for f in ("EVP_CIPHER_CTX_new", "EVP_chacha20_poly1305"):
            getattr(c, f).restype = ctypes.c_void_p
        self.algo = ctypes.c_void_p(c.EVP_chacha20_poly1305())

    def _run(self, enc, key, nonce, ad, data, tag):
        c, n = self.c, ctypes.c_int(0)
        x = ctypes.c_void_p(c.EVP_CIPHER_CTX_new())
        try:
            out = ctypes.create_string_buffer(len(data) + 32)
            ok = c.EVP_CipherInit_ex(x, self.algo, None, key, nonce, enc) == 1
            if not enc:
                ok = ok and c.EVP_CIPHER_CTX_ctrl(x, 0x11, 16, tag) == 1            # set tag
            ok = ok and c.EVP_CipherUpdate(x, None, ctypes.byref(n), ad, len(ad)) == 1
            ok = ok and c.EVP_CipherUpdate(x, out, ctypes.byref(n), data, len(data)) == 1
            ok = ok and c.EVP_CipherFinal_ex(x, ctypes.byref(out, len(data)), ctypes.byref(n)) == 1
            if not ok:
                return None
            if enc:
                t = ctypes.create_string_buffer(16)
                if c.EVP_CIPHER_CTX_ctrl(x, 0x10, 16, t) != 1:                      # get tag
                    return None
                return out.raw[:len(data)] + t.raw
            return out.raw[:len(data)]
        finally:
            c.EVP_CIPHER_CTX_free(x)

    def seal(self, key, nonce, ad, data):
        return self._run(1, key, nonce, ad, data, None)

    def open(self, key, nonce, ad, data):
        return self._run(0, key, nonce, ad, data[:-16], data[-16:]) if len(data) > 16 else None


CHACHA = ChaCha()


class Sealed:
    """The records on an authenticated connection; write / drain / read / readline / close like
    the asyncio streams they wrap. Two bytes length, ciphertext + tag; a counter as the nonce."""
    MAX = 4096

    def __init__(self, reader, writer, key, word, nu, nr):
        self.r, self.w = reader, writer
        k = lambda d: hmac.new(key.encode(), ("key|%s|%s|%s|%s" % (d, word, nu, nr)).encode(), hashlib.sha256).digest()
        self.ktx, self.krx, self.ntx, self.nrx, self.buf = k("r2u"), k("u2r"), 0, 0, b""

    def write(self, data):
        for i in range(0, len(data), self.MAX):
            p = data[i:i + self.MAX]
            h = (len(p) + 16).to_bytes(2, "big")
            self.w.write(h + CHACHA.seal(self.ktx, bytes(4) + self.ntx.to_bytes(8, "little"), h, p))
            self.ntx += 1

    async def drain(self):
        await self.w.drain()

    async def _more(self):
        h = await self.r.readexactly(2)
        n = int.from_bytes(h, "big")
        if not 17 <= n <= self.MAX + 16:
            raise ConnectionError("bad record")
        p = CHACHA.open(self.krx, bytes(4) + self.nrx.to_bytes(8, "little"), h, await self.r.readexactly(n))
        if p is None:
            raise ConnectionError("changed record")
        self.nrx += 1
        self.buf += p

    async def read(self, n):
        if not self.buf:
            try:
                await self._more()
            except asyncio.IncompleteReadError:
                return b""
        d, self.buf = self.buf[:n], self.buf[n:]
        return d

    async def readline(self):
        while b"\n" not in self.buf:
            if len(self.buf) > 4096:
                raise ConnectionError("line too long")
            try:
                await self._more()
            except asyncio.IncompleteReadError:
                d, self.buf = self.buf, b""
                return d
        d, self.buf = self.buf.split(b"\n", 1)
        return d + b"\n"

    def close(self):
        self.w.close()


class Unit:
    def __init__(self, name, dest, ip, writer, logdir):
        self.name, self.dest, self.ip, self.writer = name, dest, ip, writer
        self.since = time.time()
        self.rx = 0
        self.lines = collections.deque(maxlen=5000)
        self.followers = set()
        self.partial = b""
        self.path = os.path.join(logdir, "%s.log" % name)
        self.log = open(self.path, "a", encoding="utf-8", errors="replace")

    def write_log(self, line):
        if self.log.closed:              # (the console link went while a firmware download still notes)
            return
        if self.log.tell() > LOG_MAX:
            self.log.close()
            os.replace(self.path, self.path + ".old")
            self.log = open(self.path, "a", encoding="utf-8", errors="replace")
        self.log.write("%s %s\n" % (ts(), line))
        self.log.flush()

    def feed(self, data):
        self.rx += len(data)
        buf = self.partial + data
        *done, self.partial = buf.split(b"\n")
        for raw in done:
            line = raw.rstrip(b"\r").decode("utf-8", "replace")
            self.lines.append((time.time(), line))
            if not line.startswith("@FB "):            # screen mirror rows: not worth logging
                self.write_log(line)
            for q in list(self.followers):
                try:
                    q.put_nowait(line)
                except asyncio.QueueFull:
                    pass

    def close(self, why):
        self.write_log("### relay: %s" % why)
        self.log.close()
        for q in list(self.followers):
            q.put_nowait(None)


class Relay:
    def __init__(self, d):
        self.dir = d
        self.logdir = os.path.join(d, "logs")
        os.makedirs(self.logdir, exist_ok=True)
        self.key = open(os.path.join(d, "key")).read().strip()
        self.units = {}                                  # dest -> Unit

    def find(self, what):
        w = what.lower()
        hits = [u for u in self.units.values() if u.name.lower() == w or u.dest.lower().startswith(w)]
        if not hits:
            hits = [u for u in self.units.values() if u.name.lower().startswith(w)]
        return hits[0] if len(hits) == 1 else None

    async def unit_conn(self, reader, writer):
        ip = writer.get_extra_info("peername")[0]
        sock = writer.get_extra_info("socket")
        if sock is not None:                              # notice a unit that vanished (reset, out of range)
            import socket
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_KEEPALIVE, 1)
            for opt, v in (("TCP_KEEPIDLE", 20), ("TCP_KEEPINTVL", 5), ("TCP_KEEPCNT", 3)):
                if hasattr(socket, opt):
                    sock.setsockopt(socket.IPPROTO_TCP, getattr(socket, opt), v)
        unit = None
        try:
            hello = (await asyncio.wait_for(reader.readline(), 10)).decode(errors="replace").split()
            v3 = (len(hello) == 6 and hello[0] in ("RSCON3", "RSFW3", "RSMAP3") and len(hello[5]) == 12 and
                  all(c in "0123456789abcdef" for c in hello[5]))
            v2 = (len(hello) == 5 and hello[0] in ("RSCON2", "RSFW2") and
                  os.path.exists(os.path.join(self.dir, "allow_master")))
            if not v3 and not v2 and not (len(hello) in (4, 5) and hello[0] in ("RSCON1", "RSFW1") and
                                          os.path.exists(os.path.join(self.dir, "allow_v1"))):
                if hello and hello[0] in ("RSCON2", "RSFW2"):
                    print(ts(), "refused", ip, hello[1] if len(hello) > 1 else "?", "(shared key: no allow_master)", flush=True)
                return
            key = unit_key(self.key, hello[5]) if v3 else self.key
            v2 = v2 or v3                                  # (the same encrypted link from here)
            name, dest, nu = hello[1:4]
            build = hello[4] if len(hello) >= 5 else "old(no-build-id)"
            if "/" in name or "\\" in name or name.startswith(".") or len(name) > 40:
                return                                    # the name becomes a log file's name
            nr = secrets.token_hex(16 if v2 else 8)
            say = "%s|%s|%s|%s|" % (hello[0], name, dest, build) if v2 else ""
            if v3:
                say = "%s|%s|%s|%s|%s|" % (hello[0], name, dest, build, hello[5])
            writer.write(("AUTH%s %s %s\n" % ("2" if v2 else "", nr,
                                              mac(key, "relay|%s%s|%s" % (say, nu, nr)))).encode())
            await writer.drain()
            ok = (await asyncio.wait_for(reader.readline(), 10)).decode(errors="replace").split()
            if len(ok) != 2 or ok[0] != "OK" or not hmac.compare_digest(ok[1], mac(key, "unit|%s%s|%s" % (say, nr, nu))):
                print(ts(), "refused", ip, name, "(wrong key)", flush=True)
                return
            if v2:
                reader = writer = Sealed(reader, writer, key, hello[0], nu, nr)
            if hello[0] == "RSMAP3":
                await self.serve_maps(reader, writer, name, ip)
                return
            if hello[0].startswith("RSFW"):
                await self.serve_fw(reader, writer, name, ip, build)
                return
            old = self.units.pop(dest, None)
            if old:
                old.writer.close()
                old.close("replaced by a new connection")
            unit = Unit(name, dest, ip, writer, self.logdir)
            unit.build = build
            unit.ip = ip + ("" if v2 else "(plain)")
            self.units[dest] = unit
            unit.write_log("### relay: connected from %s" % ip)
            print(ts(), "connected", name, dest, ip, build, "(own key)" if v3 else "(shared key)", flush=True)
            while True:
                data = await reader.read(4096)
                if not data:
                    break
                unit.feed(data)
        except (asyncio.TimeoutError, asyncio.IncompleteReadError, ConnectionError, OSError, ValueError) as e:
            if isinstance(e, ConnectionError) and str(e):
                print(ts(), "closed", ip, e, flush=True)
        finally:
            if unit and self.units.get(unit.dest) is unit:
                del self.units[unit.dest]
                unit.close("disconnected")
                print(ts(), "disconnected", unit.name, flush=True)
            writer.close()

    # ---- maps over WiFi --------------------------------------------------------------------
    def map_sets(self):
        d = os.path.join(self.dir, "maps")
        try:
            return sorted(n for n in os.listdir(d) if not n.startswith(".") and os.path.isdir(os.path.join(d, n)))
        except OSError:
            return []

    def manifest(self, name):
        """[(path, size, crc32)] of a set; kept in .<set>.manifest, made again when files changed."""
        root = os.path.join(self.dir, "maps", name)
        cache = os.path.join(self.dir, "maps", "." + name + ".manifest")
        files = []
        for dp, dn, fn in os.walk(root, followlinks=True):
            dn.sort()
            for f in sorted(fn):
                if f.endswith(".rmp"):
                    p = os.path.join(dp, f)
                    files.append((os.path.relpath(p, root).replace(os.sep, "/"), os.path.getsize(p), os.path.getmtime(p)))
        old = {}
        try:
            for line in open(cache):
                p, size, mtime, crc = line.split()
                old[p] = (int(size), float(mtime), crc)
        except (OSError, ValueError):
            pass
        out, changed = [], False
        for p, size, mtime in files:
            o = old.get(p)
            if o and o[0] == size and abs(o[1] - mtime) < 1:
                crc = o[2]
            else:
                crc = "%08x" % (zlib.crc32(open(os.path.join(root, p), "rb").read()) & 0xffffffff)
                changed = True
            out.append((p, size, mtime, crc))
        if changed or len(out) != len(old):
            with open(cache + ".tmp", "w") as f:
                for p, size, mtime, crc in out:
                    f.write("%s %d %.0f %s\n" % (p, size, mtime, crc))
            os.replace(cache + ".tmp", cache)
        return [(p, size, crc) for p, size, mtime, crc in out]

    def manifest_now(self, name):
        """The set's list without waiting: the kept .<set>.manifest if there is one (and a check
        for changed files started in the background), else made now. Walking a big set on the NAS
        takes minutes even with the list kept, longer than a radio waits for it."""
        cache = os.path.join(self.dir, "maps", "." + name + ".manifest")
        try:
            out = []
            for line in open(cache):
                p, size, mtime, crc = line.split()
                out.append((p, int(size), crc))
        except (OSError, ValueError):
            return self.manifest(name)
        busy = self.__dict__.setdefault("_manifest_busy", set())
        if name not in busy:
            busy.add(name)

            def refresh():
                try:
                    self.manifest(name)
                finally:
                    busy.discard(name)
            threading.Thread(target=refresh, daemon=True).start()
        return out

    async def serve_maps(self, reader, writer, name, ip):
        # the same radio again: its last session is dead (it gave up waiting), let this one in
        if getattr(self, "_map_busy", None) and self._map_busy != name:
            writer.write(b"BUSY %s\n" % self._map_busy.encode())
            await writer.drain()
            print(ts(), "maps", name, "busy: serving", self._map_busy, flush=True)
            return
        self._map_busy = name
        me = self._map_owner = object()
        sent, t0 = 0, time.time()
        try:
            print(ts(), "maps", name, ip, "connected", flush=True)
            while True:
                line = (await asyncio.wait_for(reader.readline(), 300)).decode(errors="replace").split()
                if not line or line[0] == "BYE":
                    break
                if line[0] == "SETS":
                    for s in self.map_sets():
                        m = await asyncio.get_running_loop().run_in_executor(None, self.manifest_now, s)
                        writer.write(("SET %s %d %d\n" % (s, len(m), sum(x[1] for x in m))).encode())
                    writer.write(b"END\n")
                elif line[0] == "LIST" and len(line) == 2 and line[1] in self.map_sets():
                    m = await asyncio.get_running_loop().run_in_executor(None, self.manifest_now, line[1])
                    for p, size, crc in m:
                        writer.write(("F %s %d %s\n" % (p, size, crc)).encode())
                        if len(m) > 200:
                            await writer.drain()
                    writer.write(b"END\n")
                elif line[0] == "GET" and len(line) == 4 and line[1] in self.map_sets() and line[3].isdigit():
                    root = os.path.realpath(os.path.join(self.dir, "maps", line[1]))
                    path = os.path.realpath(os.path.join(root, line[2]))
                    if not path.startswith(root + os.sep) or not path.endswith(".rmp") or not os.path.isfile(path):
                        writer.write(b"NO not in the set\n")
                    else:
                        data = open(path, "rb").read()[int(line[3]):]
                        writer.write(b"DATA %d\n" % len(data))
                        for i in range(0, len(data), 16384):
                            writer.write(data[i:i + 16384])
                            await writer.drain()
                        sent += len(data)
                else:
                    writer.write(b"NO what?\n")
                await writer.drain()
        except (asyncio.TimeoutError, ConnectionError, OSError) as e:
            print(ts(), "maps", name, "ended:", e or type(e).__name__, flush=True)
        finally:
            if self._map_owner is me:
                self._map_busy = None
            print(ts(), "maps", name, "done: %d KB in %.0f s" % (sent >> 10, time.time() - t0), flush=True)

    async def serve_fw(self, reader, writer, name, ip, build):
        """Sends <dir>/fw/image.bin (and its SHA-256) to a unit that asked for it."""
        path = os.path.join(self.dir, "fw", "image.bin")
        u = next((x for x in self.units.values() if x.name == name), None)
        note = (lambda s: u.write_log("### relay: " + s)) if u else (lambda s: None)
        try:
            data = open(path, "rb").read()
        except OSError:
            writer.write(b"NOIMG no image staged on the relay\n")
            await writer.drain()
            print(ts(), "fw", name, "asked, no image staged", flush=True)
            return
        sha = hashlib.sha256(data).hexdigest()
        # A unit that takes the image compressed, and can take up a broken download again, says
        # so first: "WANT z <offset in the compressed image> <sha of what it has, or ->".
        # An older unit says nothing: it gets the plain image.
        want = None
        try:
            first = (await asyncio.wait_for(reader.readline(), 2.5)).decode(errors="replace").split()
            if len(first) == 4 and first[0] == "WANT" and first[1] == "z" and first[2].isdigit():
                want = first
        except asyncio.TimeoutError:
            pass
        t0 = time.time()
        if want:
            cached = getattr(self, "_fwz", None)
            if not cached or cached[0] != sha:
                c = zlib.compressobj(9, zlib.DEFLATED, -15)
                cached = self._fwz = (sha, c.compress(data) + c.flush())
            z, off = cached[1], int(want[2])
            if (want[3] != "-" and want[3] != sha) or off > len(z) or (off and want[3] == "-"):
                writer.write(b"NOIMG the image on the relay changed: start again\n")
                await writer.drain()
                print(ts(), "fw", name, "wanted", want[2:], "but the image is", sha[:12], flush=True)
                return
            print(ts(), "fw", name, ip, "from", build, "sending", len(z) - off, "of", len(z), "compressed bytes for", len(data),
                  sha[:12], "(taken up again)" if off else "", flush=True)
            note("firmware download %s (%d bytes, %d compressed, from %d, sha %s)" % (
                "taken up again" if off else "started", len(data), len(z), off, sha[:12]))
            writer.write(("IMGZ %d %s %d %d\n" % (len(data), sha, len(z), off)).encode())
            data = z[off:]
        else:
            print(ts(), "fw", name, ip, "from", build, "sending", len(data), "bytes", sha[:12], flush=True)
            note("firmware download started (%d bytes, sha %s)" % (len(data), sha[:12]))
            writer.write(("IMG %d %s\n" % (len(data), sha)).encode())
        for i in range(0, len(data), 16384):
            writer.write(data[i:i + 16384])
            await writer.drain()
        res = (await asyncio.wait_for(reader.readline(), 120)).decode(errors="replace").strip()
        print(ts(), "fw", name, "result:", res or "(none)", "after %.0f s" % (time.time() - t0), flush=True)
        note("firmware download result: %s (%.0f s)" % (res or "none", time.time() - t0))

    async def ctl_conn(self, reader, writer):
        """One command per connection:
        list | send <unit> <text> | run <unit> <secs> <text> | follow <unit> | recent <unit> <n>"""
        try:
            parts = (await reader.readline()).decode(errors="replace").rstrip("\r\n").split(" ", 3)
            cmd = parts[0]
            out = lambda s: writer.write((s + "\n").encode())
            if cmd == "list":
                for u in self.units.values():
                    out("%-12s %s %-15s up %5d s  %5d KB  %s" % (u.name, u.dest, u.ip, time.time() - u.since,
                                                                 u.rx >> 10, getattr(u, "build", "?")))
                if not self.units:
                    out("(no units connected)")
                await writer.drain()
                return
            u = self.find(parts[1]) if len(parts) > 1 else None
            if not u:
                out("ERR no single connected unit matches %r" % (parts[1] if len(parts) > 1 else ""))
                await writer.drain()
                return
            if cmd == "recent":
                n = int(parts[2]) if len(parts) > 2 else 100
                for t, line in list(u.lines)[-n:]:
                    out("%s %s" % (time.strftime("%H:%M:%S", time.localtime(t)), line))
                await writer.drain()
                return
            if cmd == "send":
                text = " ".join(parts[2:])
                u.writer.write((text + "\n").encode())
                await u.writer.drain()
                out("ok")
                await writer.drain()
                return
            if cmd in ("run", "follow"):
                q = asyncio.Queue(maxsize=20000)
                u.followers.add(q)
                try:
                    secs = 1e9
                    if cmd == "run":
                        secs = float(parts[2])
                        text = parts[3] if len(parts) > 3 else ""
                        u.writer.write((text + "\n").encode())
                        await u.writer.drain()
                    end = time.time() + secs
                    while time.time() < end:
                        try:
                            line = await asyncio.wait_for(q.get(), max(0.05, end - time.time()))
                        except asyncio.TimeoutError:
                            break
                        if line is None:
                            out("### unit disconnected")
                            break
                        out(line)
                        await writer.drain()
                finally:
                    u.followers.discard(q)
                await writer.drain()
                return
            out("ERR unknown command")
            await writer.drain()
        except (ConnectionError, OSError, ValueError):
            pass
        finally:
            writer.close()


async def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", default=os.path.expanduser("~/rscon"))
    ap.add_argument("--port", type=int, default=4404)
    a = ap.parse_args()
    r = Relay(a.dir)
    sock = os.path.join(a.dir, "ctl.sock")
    if os.path.exists(sock):
        os.unlink(sock)
    s1 = await asyncio.start_server(r.unit_conn, "0.0.0.0", a.port)
    s2 = await asyncio.start_unix_server(r.ctl_conn, sock)
    os.chmod(sock, 0o600)
    print(ts(), "relay on port", a.port, "control", sock, flush=True)
    async with s1, s2:
        await asyncio.gather(s1.serve_forever(), s2.serve_forever())


if __name__ == "__main__":
    asyncio.run(main())
