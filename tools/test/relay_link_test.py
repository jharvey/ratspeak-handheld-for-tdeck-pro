#!/usr/bin/env python3
"""The encrypted link of the remote console relay (tools/netcon/relay.py), with a pretend radio.

    python3 tools/test/relay_link_test.py      (Linux, needs OpenSSL's libcrypto; no radio)

Good session both ways, firmware download, wrong key, changed / repeated / cut record, changed
greeting, and the old unencrypted form (refused unless <dir>/allow_v1 exists). Per-radio keys
(RSCON3 / RSFW3 with the MAC): good session and download with the unit key, refused with the
shared key, with another radio's unit key or a changed MAC; the shared-key form (RSCON2) only
while <dir>/allow_master exists. Exit 0 = PASS.
"""
import hashlib, hmac, importlib.util, os, secrets, socket, subprocess, sys, tempfile, time, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
RELAY = os.environ.get("RS_RELAY") or os.path.join(HERE, "..", "netcon", "relay.py")
spec = importlib.util.spec_from_file_location("relay", RELAY)
relay = importlib.util.module_from_spec(spec)
spec.loader.exec_module(relay)
KEY, PORT = "testkey0123456789abc", 4499
D = tempfile.mkdtemp()
open(D + "/key", "w").write(KEY + "\n")
os.makedirs(D + "/fw")
IMG = secrets.token_bytes(70000)
open(D + "/fw/image.bin", "wb").write(IMG)
open(D + "/allow_master", "w").close()                  # the RSCON2 tests first


class Radio:
    def __init__(self, key=KEY, word="RSCON2", sent=None, mac=None):
        self.s = socket.create_connection(("127.0.0.1", PORT), timeout=5)
        self.f = self.s.makefile("rb")
        nu = secrets.token_hex(16)
        real = "%s RADIO 00112233 %s b1" % (word, nu) + (" " + mac if mac else "")
        self.s.sendall(((sent or real) + "\n").encode().replace(b"NU", nu.encode()))
        h = "%s|RADIO|00112233|b1" % word + ("|" + mac if mac else "")
        a = self.f.readline().decode().split()
        assert a and a[0] == "AUTH2", a
        nr = a[1]
        m = lambda x: hmac.new(key.encode(), x.encode(), hashlib.sha256).hexdigest()
        assert a[2] == m("relay|%s|%s|%s" % (h, nu, nr)), "relay's check is wrong"
        self.s.sendall(("OK %s\n" % m("unit|%s|%s|%s" % (h, nr, nu))).encode())
        k = lambda d: hmac.new(key.encode(), ("key|%s|%s|%s|%s" % (d, word, nu, nr)).encode(), hashlib.sha256).digest()
        self.kt, self.kr, self.nt, self.nr = k("u2r"), k("r2u"), 0, 0

    def seal(self, t):
        h = (len(t) + 16).to_bytes(2, "big")
        r = h + relay.CHACHA.seal(self.kt, bytes(4) + self.nt.to_bytes(8, "little"), h, t)
        self.nt += 1
        return r

    def get(self):
        h = self.f.read(2)
        if len(h) < 2:
            return None
        c = self.f.read(int.from_bytes(h, "big"))
        p = relay.CHACHA.open(self.kr, bytes(4) + self.nr.to_bytes(8, "little"), h, c)
        self.nr += 1
        return p


def ctl(line):
    s = socket.socket(socket.AF_UNIX)
    s.connect(D + "/ctl.sock")
    s.sendall((line + "\n").encode())
    s.settimeout(5)
    return s.makefile().read()


def closed(r):
    r.s.settimeout(3)
    try:
        while True:
            if not r.s.recv(4096):
                return True
    except ConnectionError:
        return True
    except socket.timeout:
        return False


def check(what, ok):
    print("PASS" if ok else "FAIL", what, flush=True)
    results.append(ok)


def refuses(f):
    try:
        f()
        return False
    except (AssertionError, OSError):
        return True


results = []
p = subprocess.Popen([sys.executable, RELAY, "--dir", D, "--port", str(PORT)], stdout=subprocess.DEVNULL)
try:
    time.sleep(1)
    r = Radio()
    r.s.sendall(r.seal(b"hello from the radio\n") + r.seal(b"second li") + r.seal(b"ne\n"))
    time.sleep(0.5)
    check("console text arrives", "second line" in ctl("recent RADIO 10") and "hello from" in ctl("recent RADIO 10"))
    ctl("send RADIO id now")
    check("a command arrives", r.get() == b"id now\n")
    r.s.sendall(r.seal(b"x" * 1024 + b"\n"))
    bad = bytearray(r.seal(b"changed\n"))
    bad[5] ^= 1
    r.s.sendall(bytes(bad))
    check("a changed record closes it", closed(r) and "changed" not in ctl("list"))
    r = Radio()
    rec = r.seal(b"once\n")
    r.s.sendall(rec + rec)
    check("a repeated record closes it", closed(r))
    r = Radio()
    r.seal(b"dropped")
    r.s.sendall(r.seal(b"after a dropped one\n"))
    check("a dropped record closes it", closed(r))
    r = Radio()
    r.s.sendall(b"\xff\xff" + bytes(100))
    check("a too long record closes it", closed(r))
    check("wrong key", refuses(lambda: Radio(key="nope")))
    check("a changed greeting", refuses(lambda: Radio(sent="RSCON2 OTHER 00112233 NU b1")))
    check("a name that is a path", refuses(lambda: Radio(sent="RSCON2 ../x 00112233 NU b1")))
    r = Radio(word="RSFW2")
    buf = b""
    while len(buf) < len(IMG) and (d := r.get()):
        buf += d
        if buf.startswith(b"IMG") and b"\n" in buf[:100] and len(buf.split(b"\n", 1)[1]) >= len(IMG):
            break
    head, body = buf.split(b"\n", 1)
    check("firmware download", body == IMG and head.decode().split()[2] == hashlib.sha256(IMG).hexdigest())

    def v1():
        s = socket.create_connection(("127.0.0.1", PORT), timeout=5)
        s.sendall(b"RSCON1 OLD 00112233 %s b\n" % secrets.token_hex(8).encode())
        assert s.makefile().readline().startswith("AUTH ")
    check("old unencrypted form refused", refuses(v1))
    open(D + "/allow_v1", "w").close()
    check("... accepted with allow_v1", not refuses(v1))

    # Per-radio keys.
    M1, M2 = "1020ba3515aa", "1020ba3515bb"
    UK1 = relay.unit_key(KEY, M1)
    check("unit key form", UK1.startswith("u:") and len(UK1) == 42 and UK1 != relay.unit_key(KEY, M2))
    r = Radio(key=UK1, word="RSCON3", mac=M1)
    r.s.sendall(r.seal(b"per-radio key works\n"))
    time.sleep(0.5)
    check("RSCON3 with its own key: console text arrives", "per-radio key works" in ctl("recent RADIO 10"))
    ctl("send RADIO ping3")
    check("RSCON3: a command arrives", r.get() == b"ping3\n")
    r = Radio(key=UK1, word="RSFW3", mac=M1)
    buf = b""
    while len(buf) < len(IMG) and (d := r.get()):
        buf += d
        if buf.startswith(b"IMG") and b"\n" in buf[:100] and len(buf.split(b"\n", 1)[1]) >= len(IMG):
            break
    ok3 = b"\n" in buf and buf.split(b"\n", 1)[1] == IMG
    if not ok3:
        print("   got %d bytes: %r" % (len(buf), buf[:80]))
    check("RSFW3 firmware download", ok3)
    check("RSCON3 with the shared key refused", refuses(lambda: Radio(key=KEY, word="RSCON3", mac=M1)))
    check("RSCON3 with another radio's key refused", refuses(lambda: Radio(key=relay.unit_key(KEY, M2), word="RSCON3", mac=M1)))
    check("RSCON3 with a MAC that is not hex refused", refuses(lambda: Radio(key=UK1, word="RSCON3", mac="zz20ba3515aa")))
    # Maps over WiFi (RSMAP3).
    os.makedirs(D + "/maps/testset/packs/9/1", exist_ok=True)
    PACK = secrets.token_bytes(50000)
    open(D + "/maps/testset/packs/9/1/2.rmp", "wb").write(PACK)

    def lines(r, cmd):
        r.s.sendall(r.seal(cmd.encode() + b"\n"))
        out, buf = [], b""
        while True:
            while b"\n" not in buf:
                buf += r.get()
            l, buf = buf.split(b"\n", 1)
            if l == b"END":
                return out, buf
            out.append(l.decode())
    m = Radio(key=UK1, word="RSMAP3", mac=M1)
    sets, _ = lines(m, "SETS")
    check("maps: the set is listed", sets == ["SET testset 1 50000"])
    files, _ = lines(m, "LIST testset")
    check("maps: the file list with CRC-32", files == ["F packs/9/1/2.rmp 50000 %08x" % (zlib.crc32(PACK) & 0xffffffff)])

    def get(r, path, off):
        r.s.sendall(r.seal(("GET testset %s %d\n" % (path, off)).encode()))
        buf = b""
        while b"\n" not in buf:
            buf += r.get()
        head, buf = buf.split(b"\n", 1)
        if not head.startswith(b"DATA "):
            return head
        n = int(head.split()[1])
        while len(buf) < n:
            buf += r.get()
        return buf
    check("maps: a file from an offset", get(m, "packs/9/1/2.rmp", 30000) == PACK[30000:])
    check("maps: nothing outside the set", get(m, "../../key", 0).startswith(b"NO"))
    check("maps: only .rmp files", get(m, "packs/9/1", 0).startswith(b"NO"))

    def busy():
        b = Radio(key=relay.unit_key(KEY, M2), word="RSMAP3", mac=M2)
        return b.get()
    check("maps: one radio at a time (the second gets BUSY)", (busy() or b"").startswith(b"BUSY"))
    m.s.sendall(m.seal(b"BYE\n"))
    time.sleep(0.5)
    check("maps: the shared key is refused", refuses(lambda: Radio(key=KEY, word="RSMAP3", mac=M1)))
    os.remove(D + "/allow_master")
    check("RSCON2 (shared key) refused without allow_master", refuses(lambda: Radio()))
    check("RSCON3 still accepted", not refuses(lambda: Radio(key=UK1, word="RSCON3", mac=M1)))
finally:
    p.terminate()
print("PASS" if all(results) else "FAIL")
sys.exit(0 if all(results) else 1)
