#!/usr/bin/env python3
"""Sign a firmware image (ECDSA P-256), so radios take it over WiFi.

  python tools/sign_fw.py image.bin            # adds (or replaces) the signature, in place
  python tools/sign_fw.py --check image.bin    # is the signature good for security/FwKey.h?
  python tools/sign_fw.py --make-key           # once: a new key; prints the public half for FwKey.h

The signature is the last 76 bytes of the file: "RSSIGv1\\0", security level (u32, little endian),
r and s (32 bytes each). Signed: SHA-256 over everything before r, the security level included.
The security level is kFwSecurityLevel in security/FwKey.h; a radio refuses a lower one over WiFi.

The private key is %USERPROFILE%/.ratspeak-keys/fw_sign.pem (RS_FW_KEY = another place). It stays
on the PC: not in the repo, not on the build VM. Whoever has it can make firmware the radios
accept; if it is lost, radios need one USB flash of firmware with a new FwKey.h.
Needs openssl (comes with Git for Windows). tools/vm_build.py signs by itself.
"""
import argparse
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KEY = os.environ.get("RS_FW_KEY") or os.path.join(os.path.expanduser("~"), ".ratspeak-keys", "fw_sign.pem")
HDR = os.path.join(ROOT, "src", "boards", "tdeck_Pro", "security", "FwKey.h")
MAGIC, TRAILER = b"RSSIGv1\0", 76


def openssl(*args, **kw):
    exe = shutil.which("openssl") or r"C:\Program Files\Git\mingw64\bin\openssl.exe"
    r = subprocess.run([exe] + list(args), capture_output=True, **kw)
    if r.returncode:
        sys.exit("openssl: " + r.stderr.decode(errors="replace"))
    return r.stdout


def public_point(pem):
    der = openssl("ec", "-in", pem, "-pubout", "-outform", "DER")
    return der[-65:]                                   # 04 x y


def header_values():
    t = open(HDR).read()
    key = bytes(int(x, 16) for x in re.search(r"kFwPublicKey\[65\] = \{([^}]*)\}", t)[1].replace(",", " ").split())
    return key, int(re.search(r"kFwSecurityLevel = (\d+)", t)[1])


def body(data):
    return data[:-TRAILER] if len(data) > TRAILER and data[-TRAILER:-TRAILER + 8] == MAGIC else data


def der_ints(sig):
    def one(i):
        n = sig[i + 1]
        return int.from_bytes(sig[i + 2:i + 2 + n], "big"), i + 2 + n
    r, i = one(2)
    s, _ = one(i)
    return r, s


def sign(path):
    key, level = header_values()
    if public_point(KEY) != key:
        sys.exit("the key in %s is not the one in FwKey.h" % KEY)
    data = body(open(path, "rb").read())
    msg = data + MAGIC + struct.pack("<I", level)
    with tempfile.NamedTemporaryFile(delete=False) as f:
        f.write(msg)
    try:
        r, s = der_ints(openssl("dgst", "-sha256", "-sign", KEY, f.name))
    finally:
        os.unlink(f.name)
    out = msg + r.to_bytes(32, "big") + s.to_bytes(32, "big")
    with open(path + ".new", "wb") as f:
        f.write(out)
    os.replace(path + ".new", path)
    check(path)
    print("signed %s, security level %d" % (path, level))


# P-256, only to check a signature here (public data: no need to be constant time).
P = 0xFFFFFFFF00000001000000000000000000000000FFFFFFFFFFFFFFFFFFFFFFFF
N = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
GX = 0x6B17D1F2E12C4247F8BCE6E563A440F277037D812DEB33A0F4A13945D898C296
GY = 0x4FE342E2FE1A7F9B8EE7EB4A7C0F9E162BCE33576B315ECECBB6406837BF51F5


def add(a, b):
    if a is None or b is None:
        return a or b
    if a[0] == b[0] and (a[1] + b[1]) % P == 0:
        return None
    m = ((3 * a[0] * a[0] - 3) * pow(2 * a[1], P - 2, P) if a == b else (b[1] - a[1]) * pow(b[0] - a[0], P - 2, P)) % P
    x = (m * m - a[0] - b[0]) % P
    return x, (m * (a[0] - x) - a[1]) % P


def mul(k, a):
    r = None
    while k:
        if k & 1:
            r = add(r, a)
        a = add(a, a)
        k >>= 1
    return r


def check(path):
    data = open(path, "rb").read()
    if body(data) is data:
        sys.exit("%s: not signed" % path)
    key, _ = header_values()
    r, s = int.from_bytes(data[-64:-32], "big"), int.from_bytes(data[-32:], "big")
    h = int.from_bytes(hashlib.sha256(data[:-64]).digest(), "big")
    if not (0 < r < N and 0 < s < N):
        sys.exit("%s: BAD signature" % path)
    w = pow(s, N - 2, N)
    q = (int.from_bytes(key[1:33], "big"), int.from_bytes(key[33:], "big"))
    pt = add(mul(h * w % N, (GX, GY)), mul(r * w % N, q))
    if pt is None or pt[0] % N != r:
        sys.exit("%s: BAD signature" % path)
    return struct.unpack("<I", data[-68:-64])[0]


def make_key():
    if os.path.exists(KEY):
        sys.exit("%s exists: not replaced" % KEY)
    os.makedirs(os.path.dirname(KEY), exist_ok=True)
    pem = openssl("ecparam", "-name", "prime256v1", "-genkey", "-noout")
    fd = os.open(KEY, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    os.write(fd, pem)
    os.close(fd)
    pt = public_point(KEY)
    print("made %s. Public half:" % KEY)
    print(",\n    ".join(", ".join("0x%02x" % b for b in pt[i:i + 13]) for i in range(0, 65, 13)))


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image", nargs="?")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--make-key", action="store_true")
    a = ap.parse_args()
    if a.make_key:
        make_key()
    elif not a.image:
        ap.error("which image?")
    elif a.check:
        print("good signature, security level %d" % check(a.image))
    else:
        sign(a.image)
