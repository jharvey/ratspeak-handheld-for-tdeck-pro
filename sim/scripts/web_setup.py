#!/usr/bin/env python3
"""The setup page (S.7.10): a simulated radio serves it on 127.0.0.1, this script is the browser.

    python sim\\scripts\\web_setup.py   (from the repo root; RS_SIM_EXE=<ratspeak-sim.exe>)

HTTP steps: off until opened by keys, code, wrong codes close it, encryption, Host check, junk requests,
contacts / groups / own name (also seen on the radio's console), limits, close, Minimal mode, lock,
the QR codes on the screen (decoded from a screenshot), hotspot. Page steps: a headless Chrome or
Edge loads the page with the QR code's link and works it (skipped when neither is installed).
Exit 0 = PASS. Screenshots and log: RS_SIM_DATA or %TEMP%\\rs_web_setup.
"""
import base64, glob, http.client, json, os, re, shutil, socket, struct, subprocess, sys, tempfile, time, urllib.parse
import urllib.request

os.environ.setdefault("RS_SIM_DATA", os.path.join(tempfile.gettempdir(), "rs_web_setup"))
os.environ.setdefault("RS_SIM_AIR_PORT", "48513")
os.environ.setdefault("RS_SIM_WEB_PORT", "5971")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import groups_net as G

PORT = int(os.environ["RS_SIM_WEB_PORT"])
HOST = "127.0.0.1:%d" % PORT
A = ["%032x" % (0xA0000000000000000000000000000000 + i) for i in range(60)]


def raw(data, wait=3.0):
    """Send bytes, return all that comes back."""
    s = socket.create_connection(("127.0.0.1", PORT), timeout=wait)
    s.sendall(data)
    out = b""
    try:
        while True:
            d = s.recv(65536)
            if not d:
                break
            out += d
    except (socket.timeout, ConnectionError):
        pass
    s.close()
    return out


def chacha(key, ctr, nonce):
    i = list(struct.unpack("<4I", b"expand 32-byte k")) + list(struct.unpack("<8I", key)) + [ctr] + list(struct.unpack("<3I", nonce))
    x = i[:]

    def q(a, b, c, d):
        for p, r in ((0, 16), (1, 12), (0, 8), (1, 7)):
            if p == 0:
                x[a] = (x[a] + x[b]) & 0xFFFFFFFF
                v = x[d] ^ x[a]
                x[d] = (v << r | v >> (32 - r)) & 0xFFFFFFFF
            else:
                x[c] = (x[c] + x[d]) & 0xFFFFFFFF
                v = x[b] ^ x[c]
                x[b] = (v << r | v >> (32 - r)) & 0xFFFFFFFF
    for _ in range(10):
        for s in ((0, 4, 8, 12), (1, 5, 9, 13), (2, 6, 10, 14), (3, 7, 11, 15), (0, 5, 10, 15), (1, 6, 11, 12), (2, 7, 8, 13), (3, 4, 9, 14)):
            q(*s)
    return struct.pack("<16I", *[(a + b) & 0xFFFFFFFF for a, b in zip(x, i)])


def crypt(key, nonce, d):
    o = b""
    for p in range(0, len(d), 64):
        o += bytes(a ^ b for a, b in zip(d[p:p + 64], chacha(key, 1 + p // 64, nonce)))
    return o


def mac(key, nonce, ct):
    k = chacha(key, 0, nonce)
    r = int.from_bytes(k[:16], "little") & 0x0FFFFFFC0FFFFFFC0FFFFFFC0FFFFFFF
    s, a = int.from_bytes(k[16:32], "little"), 0
    for p in range(0, len(ct), 16):
        a = (a + int.from_bytes(ct[p:p + 16].ljust(16, b"\0") + b"\1", "little")) * r % ((1 << 130) - 5)
    a = (a + int.from_bytes(struct.pack("<QQ", 0, len(ct)) + b"\1", "little")) * r % ((1 << 130) - 5)
    return ((a + s) & ((1 << 128) - 1)).to_bytes(16, "little")


def x25519(k, u):
    k = bytearray(k)
    k[0] &= 248
    k[31] = k[31] & 127 | 64
    P = 2 ** 255 - 19
    kk, x1 = int.from_bytes(k, "little"), int.from_bytes(u, "little") & ((1 << 255) - 1)
    x2, z2, x3, z3, sw = 1, 0, x1, 1, 0
    for t in range(254, -1, -1):
        kt = kk >> t & 1
        sw ^= kt
        if sw:
            x2, x3, z2, z3 = x3, x2, z3, z2
        sw = kt
        A, B, C, D = (x2 + z2) % P, (x2 - z2) % P, (x3 + z3) % P, (x3 - z3) % P
        AA, BB, DA, CB = A * A % P, B * B % P, D * A % P, C * B % P
        E = (AA - BB) % P
        x3, z3, x2, z2 = (DA + CB) ** 2 % P, x1 * (DA - CB) ** 2 % P, AA * BB % P, E * (AA + 121665 * E) % P
    if sw:
        x2, x3, z2, z3 = x3, x2, z3, z2
    return (x2 * pow(z2, P - 2, P) % P).to_bytes(32, "little")


def http_post(path, headers, body=b"", host=HOST):
    c = http.client.HTTPConnection("127.0.0.1", PORT, timeout=15)
    c.request("POST", "/api/" + path, body, dict(headers, Host=host))
    r = c.getresponse()
    b = r.read()
    c.close()
    return r.status, b


class Tok:
    """A session, as the page has one. code: what was typed."""

    def __init__(self, code, host=HOST):
        mine = os.urandom(32)
        st, b = http_post("hello", {"X-Rs": "1"}, x25519(mine, b"\x09" + bytes(31)).hex().encode(), host=host)
        assert st == 200, st
        j = json.loads(b)
        self.s = j["s"]
        key = bytearray(x25519(mine, bytes.fromhex(j["p"])))
        for i in range(8):
            key[i] ^= ord(code[i])
        ks = crypt(bytes(key), bytes.fromhex(self.s), bytes(64))
        self.up, self.down, self.n = ks[:32], ks[32:], 0

    def record(self, what, data=None, n=None):
        if n is None:
            self.n += 1
            n = self.n
        non = b"\0" * 4 + struct.pack("<Q", n)
        ct = crypt(self.up, non, (what + "\n" + urllib.parse.urlencode(data or {})).encode())
        return n, ct + mac(self.up, non, ct)

    def send(self, n, body, host=HOST):
        st, b = http_post("x", {"X-S": self.s, "X-N": str(n)}, body, host)
        if st != 200:
            return st, b
        non = b"\0" * 4 + struct.pack("<Q", n)
        assert mac(self.down, non, b[:-16]) == b[-16:], "the answer's tag"
        self.wire = b
        return st, json.loads(crypt(self.down, non, b[:-16]))


def post(what, tok, data=None, host=HOST):
    return tok.send(*tok.record(what, data), host=host)


def refused():
    try:
        socket.create_connection(("127.0.0.1", PORT), timeout=3).close()
        return False
    except OSError:
        return True


# ---- screenshot and QR code --------------------------------------------------------------
def shot(sim, name):
    from PIL import Image
    sim.mark()
    sim.send("@M on")
    sim.expect(r"@HELLO (\d+) (\d+)", 10)
    time.sleep(3)
    sim.send("@M off")
    with sim.lock:
        part = sim.buf[sim.pos:]
    fb = bytearray(30 * 320)
    for l in part.splitlines():
        p = l.strip().split()
        if p[:1] == ["@FB"]:
            try:
                y, d = int(p[1]), base64.b64decode(p[4])
            except (ValueError, IndexError):
                continue
            fb[y * 30:y * 30 + len(d)] = d
    im = Image.frombytes("1", (240, 320), bytes(fb)).point(lambda v: 255 - v).convert("L")
    im.resize((480, 640), Image.NEAREST).save(os.path.join(G.DATA, name + ".png"))
    return im


def qr_text(im):
    """Text of the QR code in the picture (versions 2 to 4, level M, no error correction needed)."""
    px = im.load()
    W, H = im.size
    dark = lambda x, y: px[x, y] < 128
    # The QR area: between the header and the text below (rows 56..200), dark run of 7 modules.
    best = None
    for scale in (6, 5, 4, 3):
        for y in range(56, 120):
            x = 0
            while x < W - 7 * scale:
                if dark(x, y) and (x == 0 or not dark(x - 1, y)):
                    e = x
                    while e < W and dark(e, y):
                        e += 1
                    if e - x == 7 * scale and all(dark(x, y + k) for k in range(7 * scale)) and not dark(x, y + 7 * scale):
                        best = (x, y, scale)
                        break
                    x = e
                x += 1
            if best:
                break
        if best:
            break
    assert best, "no QR code found"
    x0, y0, sc = best
    # size: the right-hand finder ends at x0 + n * scale
    for n in (25, 29, 33):
        xr = x0 + (n - 7) * sc
        if all(dark(xr + k, y0) for k in range(7 * sc)) and not dark(xr - 1, y0) and not dark(xr + 7 * sc, y0):
            break
    else:
        raise AssertionError("QR size not found")
    m = [[1 if dark(x0 + c * sc + sc // 2, y0 + r * sc + sc // 2) else 0 for c in range(n)] for r in range(n)]
    ver = (n - 17) // 4
    fmt = 0
    for (r, c) in [(8, 0), (8, 1), (8, 2), (8, 3), (8, 4), (8, 5), (8, 7), (8, 8), (7, 8), (5, 8), (4, 8), (3, 8), (2, 8), (1, 8), (0, 8)]:
        fmt = fmt << 1 | m[r][c]
    fmt ^= 0x5412
    level, mask = fmt >> 13, fmt >> 10 & 7
    used = [[False] * n for _ in range(n)]
    def mark(r0, r1, c0, c1):
        for r in range(max(0, r0), min(n, r1)):
            for c in range(max(0, c0), min(n, c1)):
                used[r][c] = True
    mark(0, 9, 0, 9); mark(0, 9, n - 8, n); mark(n - 8, n, 0, 9)
    for i in range(n):
        used[6][i] = used[i][6] = True
    if ver >= 2:
        p = 4 * ver + 10
        mark(p - 2, p + 3, p - 2, p + 3)
    f = [lambda r, c: (r + c) % 2, lambda r, c: r % 2, lambda r, c: c % 3, lambda r, c: (r + c) % 3,
         lambda r, c: (r // 2 + c // 3) % 2, lambda r, c: r * c % 2 + r * c % 3,
         lambda r, c: (r * c % 2 + r * c % 3) % 2, lambda r, c: ((r + c) % 2 + r * c % 3) % 2][mask]
    bits, c, up = [], n - 1, True
    while c > 0:
        if c == 6:
            c -= 1
        for r in (range(n - 1, -1, -1) if up else range(n)):
            for cc in (c, c - 1):
                if not used[r][cc]:
                    bits.append(m[r][cc] ^ (1 if f(r, cc) == 0 else 0))
        up = not up
        c -= 2
    words = [int("".join(map(str, bits[i:i + 8])), 2) for i in range(0, len(bits) // 8 * 8, 8)]
    # data words and blocks by (version, level); level bits: 0 M, 1 L, 2 H, 3 Q
    total, blocks = {(2, 0): (28, 1), (2, 1): (34, 1), (2, 3): (22, 1), (3, 0): (44, 1), (3, 1): (55, 1),
                     (3, 3): (34, 2), (2, 2): (16, 1), (3, 2): (26, 2), (4, 2): (36, 4), (4, 0): (64, 2), (4, 1): (80, 1), (4, 3): (48, 2)}[(ver, level)]
    data = words[:total]
    if blocks > 1:
        data = [w for b in range(blocks) for w in data[b::blocks]]
    s = "".join("{:08b}".format(w) for w in data)
    assert s[:4] == "0100", "not byte mode"
    ln = int(s[4:12], 2)
    return bytes(int(s[12 + 8 * i:20 + 8 * i], 2) for i in range(ln)).decode()


# ---- a browser over the Chrome debugging protocol ------------------------------------------
def browser_exe():
    for p in (r"C:\Program Files\Google\Chrome\Application\chrome.exe",
              r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe",
              r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"):
        if os.path.exists(p):
            return p
    return shutil.which("chromium") or shutil.which("google-chrome")


class Browser:
    def __init__(self, exe, port):
        self.dir = tempfile.mkdtemp(prefix="rs_web_")
        self.dl = os.path.join(self.dir, "dl")
        os.mkdir(self.dl)
        self.p = subprocess.Popen([exe, "--headless=new", "--disable-gpu", "--no-first-run", "--remote-debugging-port=%d" % port,
                                   "--remote-allow-origins=*", "--user-data-dir=" + self.dir, "--window-size=400,900", "about:blank"],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        url = None
        for _ in range(60):
            try:
                tabs = json.load(urllib.request.urlopen("http://127.0.0.1:%d/json" % port, timeout=2))
                url = [t for t in tabs if t["type"] == "page"][0]["webSocketDebuggerUrl"]
                break
            except Exception:
                time.sleep(0.5)
        if not url:
            raise RuntimeError("browser did not start")
        path = url.split("/", 3)[3]
        self.s = socket.create_connection(("127.0.0.1", port), timeout=30)
        self.s.sendall(("GET /%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        "Sec-WebSocket-Key: MDEyMzQ1Njc4OWFiY2RlZg==\r\nSec-WebSocket-Version: 13\r\n\r\n" % (path, port)).encode())
        self.b = b""
        while b"\r\n\r\n" not in self.b:
            self.b += self.s.recv(4096)
        self.b = self.b.split(b"\r\n\r\n", 1)[1]
        self.id = 0
        self.errors = []
        self.cmd("Page.enable")
        self.cmd("Runtime.enable")
        self.cmd("Log.enable")

    def _need(self, n):
        while len(self.b) < n:
            d = self.s.recv(65536)
            if not d:
                raise RuntimeError("browser closed")
            self.b += d
        r, self.b = self.b[:n], self.b[n:]
        return r

    def _msg(self):
        out = b""
        while True:
            h = self._need(2)
            ln = h[1] & 127
            if ln == 126:
                ln = struct.unpack(">H", self._need(2))[0]
            elif ln == 127:
                ln = struct.unpack(">Q", self._need(8))[0]
            out += self._need(ln)
            if h[0] & 0x80:
                return json.loads(out.decode("utf-8", "replace")) if h[0] & 15 in (0, 1) else None

    def _send(self, method, params):
        self.id += 1
        d = json.dumps({"id": self.id, "method": method, "params": params}).encode()
        ln = len(d)
        hdr = bytes([0x81]) + (bytes([0x80 | ln]) if ln < 126 else bytes([0xFE]) + struct.pack(">H", ln) if ln < 65536
                               else bytes([0xFF]) + struct.pack(">Q", ln)) + b"\x00\x00\x00\x00"
        self.s.sendall(hdr + d)
        return self.id

    def cmd(self, method, **params):
        want = self._send(method, params)
        while True:
            m = self._msg()
            if not m:
                continue
            if m.get("method") == "Runtime.exceptionThrown":
                self.errors.append(json.dumps(m["params"])[:400])
            if m.get("method") == "Log.entryAdded" and m["params"]["entry"]["level"] == "error":
                self.errors.append(m["params"]["entry"]["text"] + " " + m["params"]["entry"].get("url", ""))
            if m.get("method") == "Page.javascriptDialogOpening":      # confirm(): yes
                self._send("Page.handleJavaScriptDialog", {"accept": True})
            if m.get("id") == want:
                if "error" in m:
                    raise RuntimeError("%s: %s" % (method, m["error"]))
                return m["result"]

    def js(self, code):
        r = self.cmd("Runtime.evaluate", expression="(async()=>{%s})()" % code, awaitPromise=True, returnByValue=True)
        if "exceptionDetails" in r:
            raise RuntimeError("page: " + json.dumps(r["exceptionDetails"])[:300])
        return r["result"].get("value")

    def until(self, expr, secs=15):
        end = time.time() + secs
        while time.time() < end:
            if self.js("return !!(%s)" % expr):
                return
            time.sleep(0.3)
        raise RuntimeError("page never reached: " + expr + " | message: " + str(self.js("return document.getElementById('msg').textContent")))

    def png(self, name, w, h, dark=False):
        self.cmd("Emulation.setDeviceMetricsOverride", width=w, height=h, deviceScaleFactor=1, mobile=w < 600)
        self.cmd("Emulation.setEmulatedMedia", features=[{"name": "prefers-color-scheme", "value": "dark" if dark else "light"}])
        time.sleep(0.4)
        wide = self.js("return document.documentElement.scrollWidth")
        open(os.path.join(G.DATA, name + ".png"), "wb").write(base64.b64decode(self.cmd("Page.captureScreenshot", format="png")["data"]))
        assert wide <= w, "page is %s wide in a %d window" % (wide, w)

    def close(self):
        try:
            self.s.close()
        except OSError:
            pass
        self.p.terminate()
        try:
            self.p.wait(10)
        except subprocess.TimeoutExpired:
            self.p.kill()
        shutil.rmtree(self.dir, ignore_errors=True)


def main():
    os.makedirs(G.DATA, exist_ok=True)
    sim = G.Sim("web", 5972)
    st = {}

    def opened(cmd="web on"):
        sim.mark()
        sim.send(cmd)
        st["pin"] = sim.expect(r"\[WEB\] code (\d{8})", 20).group(1)

    def login():
        st["tok"] = Tok(st["pin"])
        c, j = post("state", st["tok"])
        assert c == 200 and "contacts" in j, j

    try:
        sim.ident()
        sim.send("wiz skip")
        time.sleep(1)
        sim.send("name ME")
        time.sleep(2)

        def s1():
            assert refused(), "the page answers before it was opened"
            sim.send("wifi join Coffee-Shop")
            sim.expect(r"\[WIFI\] connected", 60)
            sim.mark()
            sim.keys("^", "^", "M", "S", "7", "V", "V", "V", "V", "V", "V", "V", "V", "V", "~")
            st["pin"] = sim.expect(r"\[WEB\] code (\d{8})", 20).group(1)
            b = raw(("GET / HTTP/1.1\r\nHost: %s\r\n\r\n" % HOST).encode())
            head, _, gz = b.partition(b"\r\n\r\n")
            assert b.startswith(b"HTTP/1.1 200") and b"Content-Encoding: gzip" in head, b[:300]
            import gzip as _gz
            page = _gz.decompress(gz)
            src = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "src", "boards", "tdeck_Pro",
                               "remote", "WebPage.inc")
            want = re.fullmatch(r'\s*R"rsweb\((.*)\)rsweb"\s*', open(src, encoding="utf-8", newline="").read(), re.S).group(1)
            assert page == want.encode("utf-8"), "the served page is not WebPage.inc: run tools/web_gzip.py"
            assert b"RatSpeak setup" in page and page.rstrip().endswith(b"</html>"), page[:200]
            assert b"Content-Security-Policy: default-src 'none'" in b and b"Access-Control" not in b
        G.step(1, "off until opened from M, S, 7, row 10; serves the page", s1)

        def s2():
            time.sleep(3)
            t = qr_text(shot(sim, "qr_wifi"))
            assert re.fullmatch(r"http://\d+\.\d+\.\d+\.\d+/#" + st["pin"], t), t
        G.step(2, "the QR code on the screen is the page's address with the code", s2)

        def s3():
            assert mac(bytes(range(0x80, 0xA0)), bytes.fromhex("070000004041424344454647"), b"") is not None
            assert x25519(bytes.fromhex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4"),
                          bytes.fromhex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c")).hex() == \
                "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552"
            assert http_post("hello", {})[0] == 403                          # what another site could send
            assert http_post("hello", {"X-Rs": "1"}, b"zz" * 32)[0] == 400
            assert http_post("hello", {"X-Rs": "1"}, b"00" * 32)[0] == 400       # a key that gives nothing
            assert http_post("hello", {"X-Rs": "1"})[0] == 400
            assert http_post("x", {"X-S": "0" * 24, "X-N": "1"}, bytes(40))[0] == 401
            assert http_post("state", {"X-Rs": "1"})[0] == 404
            assert http_post("hello", {"X-Rs": "1"}, b"09" + b"00" * 31, host="evil.example")[0] == 421
            bad = Tok("%08d" % ((int(st["pin"]) + 7) % 10 ** 8))
            assert post("state", bad)[0] == 403
            login()
            t = st["tok"]
            c, j = post("state", t)
            assert c == 200 and j["self"]["n"] == "ME" and j["contacts"] == [], j
            assert b"ME" not in t.wire and b"self" not in t.wire and b"contacts" not in t.wire
            n, rec = t.record("contact", {"h": A[0], "n": "Replay"})
            assert t.send(n, rec)[0] == 200
            assert t.send(n, rec)[0] == 409, "a repeated record"
            assert http_post("x", {"X-S": t.s, "X-N": str(n + 1)}, rec)[0] == 403, "a record under another number"
            n, rec = t.record("contactdel", {"h": A[0]}, n + 2)
            assert http_post("x", {"X-S": t.s, "X-N": str(n)}, rec[:-1] + bytes([rec[-1] ^ 1]))[0] == 403, "a changed record"
            assert t.send(n, rec)[0] == 200
            t.n = n
            old = t
            login()
            assert post("state", old)[0] == 401, "an old login still works"
        G.step(3, "code, encryption, replay, Host; a new login ends the old one", s3)

        def s4():
            for d in (b"\r\n\r\n", b"FOO / HTTP/1.1\r\n\r\n", b"GET /../x HTTP/1.1\r\nHost: " + HOST.encode() + b"\r\n\r\n",
                      b"GET " + b"A" * 5000, b"POST /api/state HTTP/1.1\r\nHost: " + HOST.encode() + b"\r\nContent-Length: 99999999999999\r\n\r\n",
                      b"POST /api/state HTTP/1.1\r\nHost: " + HOST.encode() + b"\r\nContent-Length: -5\r\n\r\n",
                      b"POST /api/x HTTP/1.1\r\nHost: " + HOST.encode() + b"\r\nContent-Length: 9000\r\nX-S: " + b"0" * 300 + b"\r\n\r\n",
                      b"POST /api/x HTTP/1.1\r\nHost: " + HOST.encode() + b"\r\nContent-Length: 5\r\nX-S: " + st["tok"].s.encode() + b"\r\nX-N: 900\r\n\r\nabcde",
                      b"POST /api/x HTTP/1.1\r\nHost: " + HOST.encode() + b"\r\nContent-Length: 5\r\nX-S: " + st["tok"].s.encode() + b"\r\nX-N: -7\r\n\r\nabcde",
                      bytes(range(256)) * 20, b"GET / HTTP/1.1\r\nHost: " + HOST.encode() + b"\r\n" + b"X: y\r\n" * 900 + b"\r\n"):
                b = raw(d, 2)
                assert not b.startswith(b"HTTP/1.1 200"), (d[:40], b[:80])
            idle = [socket.create_connection(("127.0.0.1", PORT), timeout=5) for _ in range(6)]   # these say nothing
            time.sleep(1)
            t0 = time.time()
            while True:                    # they hold it up for a few seconds at most
                try:
                    assert post("state", st["tok"])[0] == 200
                    break
                except OSError:
                    assert time.time() - t0 < 10, "held up by silent connections"
                    time.sleep(0.5)
            for i in idle:
                i.close()
        G.step(4, "junk, too long and silent connections do no harm", s4)

        def s5():
            t = st["tok"]
            j = post("contact", t, {"h": A[0], "n": "  My Dad \x07\u00e9 "})[1]
            assert j["contacts"] == [{"h": A[0], "n": "My Dad"}], j
            j = post("contact", t, {"h": A[0], "n": 'Quo"te\\ <b>&'})[1]
            assert j["contacts"][0]["n"] == "Quote b", j      # what the contact store keeps
            j = post("contact", t, {"h": A[1], "n": "N" * 60})[1]
            assert [c["n"] for c in j["contacts"] if c["h"] == A[1]] == ["N" * 23], j
            for bad in ({"h": A[2]}, {"h": A[2], "n": "   "}, {"h": A[2], "n": "12"}, {"h": A[2], "n": "<>&"}, {"h": "zz", "n": "x"}, {"h": A[2] + "0", "n": "x"},
                        {"h": j["self"]["h"], "n": "x"}, {"h": "526174537065616b47727000" + "01020304", "n": "x"}):
                assert "err" in post("contact", t, bad)[1], bad
            sim.ask("contacts", A[1] + " " + "N" * 23, 20)
            j = post("name", t, {"n": "Mom"})[1]
            assert j["self"]["n"] == "Mom", j
            assert "err" in post("name", t, {"n": ""})[1] and "err" in post("nonsense", t)[1]
        G.step(5, "contacts and the radio's own name", s5)

        def s6():
            t = st["tok"]
            j = post("group", t, {"n": "MyFam"})[1]
            g = j["groups"][0]
            assert g["n"] == "MyFam" and g["m"] == [] and re.fullmatch("[0-9a-f]{8}", g["id"]), j
            j = post("group", t, {"id": g["id"], "n": "MyFam", "m": A[0] + "," + A[1] + "," + A[0]})[1]
            assert j["groups"][0]["m"] == [A[0], A[1]], j
            j = post("group", t, {"id": g["id"], "n": "Family"})[1]
            assert j["groups"][0] == {"id": g["id"], "n": "Family", "m": [A[0], A[1]]}, j
            j = post("group", t, {"id": "11223344", "n": "YourFam", "m": A[1]})[1]
            assert j["groups"][1] == {"id": "11223344", "n": "YourFam", "m": [A[1]]}, j
            for bad in ({"id": "xyz", "n": "a"}, {"id": "00000000", "n": "a"}, {"id": g["id"], "n": ""},
                        {"id": g["id"], "n": "a", "m": "abc"}, {"id": g["id"], "n": "a", "m": A[0] + A[1]},
                        {"id": g["id"], "n": "a", "m": ",".join(A[:9])}, {"id": g["id"], "n": "a", "m": j["self"]["h"]}):
                assert "err" in post("group", t, bad)[1], bad
            assert post("state", t)[1]["groups"] == j["groups"], "a refused change changed something"
            j = post("contactdel", t, {"h": A[1]})[1]
            assert [c["h"] for c in j["contacts"]] == [A[0]] and [x["m"] for x in j["groups"]] == [[A[0]], []], j
            assert "err" in post("contactdel", t, {"h": A[1]})[1]
            j = post("groupdel", t, {"id": "11223344"})[1]
            assert len(j["groups"]) == 1 and "err" in post("groupdel", t, {"id": "11223344"})[1]
            sim.ask("grp", r'\[GRP\] 1: "Family" #' + g["id"] + " 1 members", 20)
        G.step(6, "groups: make, members, rename, delete; a deleted contact leaves them", s6)

        def s7():
            t = st["tok"]
            for i in range(2, 60):
                j = post("contact", t, {"h": A[i], "n": "Contact %02d" % i})[1]
                if "err" in j:
                    break
            assert "full" in j.get("err", ""), j
            j = post("state", t)[1]
            assert len(j["contacts"]) == j["maxc"] == 47, len(j["contacts"])
            for i in range(9):
                j = post("group", t, {"n": "G%d" % i, "m": ",".join(A[2:10])})[1]
            assert "full" in j.get("err", "")
            j = post("state", t)[1]
            assert len(j["groups"]) == 8
            for g in j["groups"][1:]:
                post("groupdel", t, {"id": g["id"]})
            for c in j["contacts"][3:]:
                post("contactdel", t, {"h": c["h"]})
            assert len(post("state", t)[1]["contacts"]) == 3
        G.step(7, "47 contacts and 8 groups fit; one more is refused", s7)

        exe = browser_exe()
        if exe:
            b = Browser(exe, 9333)

            def s8():
                sim.send("web off")
                opened()
                b.cmd("Page.navigate", url="http://%s/#%s" % (HOST, st["pin"]))
                b.until("document.getElementById('app')&&!document.getElementById('app').hidden&&document.querySelectorAll('#cl .card').length==3")
                assert b.js("return location.hash") == "", "the code stays in the address bar"
                b.js("$('an').value='My Mom \u00e9';$('ah').value=%s;$('aadd').click()" % json.dumps(" ".join(A[50][i:i + 4] for i in range(0, 32, 4)).upper()))
                b.until("S.contacts.some(c=>c.n==='My Mom e'&&c.h==='%s')" % A[50])
                b.js("$('gn').value='MyFam';$('gadd').click()")
                b.until("S.groups.some(g=>g.n==='MyFam')&&open")
                b.js("document.querySelector('#gl input[value=\"%s\"]').click();[...document.querySelectorAll('#gl button')].find(x=>x.textContent==='Save members').click()" % A[50])
                b.until("S.groups.find(g=>g.n==='MyFam').m.length===1&&!open")
                b.js("const c=[...document.querySelectorAll('#cl .card')].find(c=>c.textContent.includes('%s'));c.querySelector('input').value='My <img src=x onerror=boom()>';c.querySelector('button').click()" % A[50])
                b.until("S.contacts.some(c=>c.n.startsWith('My img'))")
                assert not b.js("return document.querySelector('#app img')!==null"), "a name became HTML"
                b.js("$('myname').value='Mom 2';$('mysave').click()")
                b.until("S.self.n==='Mom 2'&&$('who').textContent==='Mom 2'")
                b.png("page_phone", 390, 844)
                b.png("page_small", 320, 640)
                b.png("page_dark", 390, 844, dark=True)
                b.png("page_pc", 1200, 900)
                assert not b.errors, b.errors
            G.step(8, "the page in a browser: link of the QR code, add, group, rename", s8)

            def s9():
                f = {"ratspeak": 1, "self": {"h": A[40], "n": "Dad"},
                     "contacts": [{"h": A[41], "n": "Contact 02"}, {"h": A[42], "n": "My <img src=x onerror="}, {"h": "bad", "n": "x"},
                                  {"h": A[43], "n": "New"}, None],
                     "groups": [{"id": "aabbccdd", "n": "MyFam", "m": [A[43], "nope"]},
                                {"id": "zz", "n": "x", "m": []}]}
                b.js("await importFile(new File([%s],'x.json'))" % json.dumps(json.dumps(f)))
                j = b.js("return S")
                by = {c["h"]: c["n"] for c in j["contacts"]}
                assert by[A[40]] == "Dad" and by[A[43]] == "New", by
                assert by[A[41]] in ("Contact 02", "Contact 02 2"), by
                g = [x for x in j["groups"] if x["id"] == "aabbccdd"][0]
                assert g["n"] == "YourFam" and sorted(g["m"]) == sorted([A[43], A[40]]), g
                n = len(j["contacts"])
                b.js("await importFile(new File([%s],'x.json'))" % json.dumps(json.dumps(f)))
                assert len(b.js("return S")["contacts"]) == n, "loading twice adds twice"
                b.js("await importFile(new File(['{\"a\":1}'],'x.json'))")
                assert "not a file" in b.js("return $('msg').textContent")
                # its own file on a fresh radio: nothing is lost
                me = b.js("return JSON.stringify({ratspeak:1,self:S.self,contacts:S.contacts,groups:S.groups})")
                keep = json.loads(me)
                for g in j["groups"]:
                    b.js("await api('groupdel',{id:'%s'})" % g["id"])
                for c in j["contacts"]:
                    b.js("await api('contactdel',{h:'%s'})" % c["h"])
                b.js("S=await api('state');await importFile(new File([%s],'x.json'))" % json.dumps(me))
                j = b.js("return S")
                key = lambda l: sorted(json.dumps(x, sort_keys=True) for x in l)
                assert key(j["contacts"]) == key(keep["contacts"]) and key(j["groups"]) == key(keep["groups"]), j
                assert not b.errors, b.errors
            G.step(9, "save and load a file: names that clash, junk, twice, a whole copy", s9)

            def s10():
                sim.mark()
                b.js("$('done').click()")
                sim.expect(r"\[WEB\] closed \(finished\)", 15)
                b.until("$('app').hidden")
                assert refused()
            G.step(10, "Finish on the page switches it off", s10)
            b.close()
        else:
            print("SKIP steps 8-10: no Chrome or Edge")

        def s11():
            opened()
            sim.mark()
            for i in range(5):
                post("state", Tok("%08d" % ((int(st["pin"]) + 1 + i) % 10 ** 8)))
            sim.expect(r"\[WEB\] closed \(5 wrong codes\)", 10)
            assert refused()
            opened()
            sim.mark()
            sim.keys("^")
            sim.expect(r"\[WEB\] closed \(key\)", 10)
            assert refused()
        G.step(11, "five wrong codes or ^ close it", s11)

        def s12():
            opened("web hotspot")
            time.sleep(3)
            t = qr_text(shot(sim, "qr_hotspot"))
            assert re.fullmatch(r"WIFI:T:WPA;S:RatSpeak-[0-9A-F]{4};P:[a-z2-9]{10};;", t), t
            sim.keys("n")
            time.sleep(3)
            t = qr_text(shot(sim, "qr_hotspot_page"))
            assert re.fullmatch(r"http://\d+\.\d+\.\d+\.\d+/#" + st["pin"], t), t
            login()
            assert post("state", st["tok"])[0] == 200
            sim.mark()
            sim.keys("^")
            sim.expect(r"\[WEB\] hotspot off", 10)
            sim.send("wifi join Coffee-Shop")
            sim.expect(r"\[WIFI\] connected", 60)
        G.step(12, "own hotspot: two QR codes, then WiFi works again", s12)

        def s13():
            opened()
            sim.mark()
            sim.send("opmode 0")
            time.sleep(1)
            sim.send("web off")
            time.sleep(1)
            sim.mark()
            sim.send("web on")
            sim.expect(r"Not in this mode", 10)
            assert refused()
            sim.send("opmode 2")
        G.step(13, "not in Minimal mode", s13)

        def s14():
            def keys(text):
                for k in text.split():
                    sim.send("k " + k)
                    time.sleep(1.2)
            sim.send("wifi join Coffee-Shop")
            time.sleep(6)
            keys("n ^ ^ ^ ^ M S 4 2 5 tigerlily ~ tigerlily ~")
            sim.ask("lock", r"password=1", 20)
            sim.mark()
            sim.send("web on")
            sim.expect(r"lock password needed", 10)
            sim.send("web on wrongone")
            sim.expect(r"lock password needed", 10)
            assert refused()
            keys("^ ^ ^ ^ M S 7 V V V V V V V V V ~ wrongone ~")
            time.sleep(1)
            assert refused(), "opened with a wrong password"
            sim.mark()
            keys("~ tigerlily ~")
            st["pin"] = sim.expect(r"\[WEB\] code (\d{8})", 20).group(1)
            login()
            assert post("state", st["tok"])[0] == 200
            time.sleep(2)
            shot(sim, "qr_after_password")
            keys("^")
            sim.mark()
            sim.send("web on tigerlily")
            sim.expect(r"\[WEB\] code \d{8}", 20)
            sim.send("web off")
            keys("^ ^ ^ ^ M S 4 2 6 tigerlily ~")
            sim.ask("lock", r"password=0", 20)
        G.step(14, "with a lock password: asked on the radio before it opens", s14)
    except Exception as e:
        G.results.append((0, "setup", False, str(e)))
        print("FAIL setup:", e)
    finally:
        sim.close()
    ok = bool(G.results) and all(r[2] for r in G.results)
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
