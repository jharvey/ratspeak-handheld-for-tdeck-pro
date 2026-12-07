#!/usr/bin/env python3
"""Open an encrypted RatSpeak backup (data.rsb) on a PC, with its password.

    python tools/backup_open.py <folder with data.rsb, or the file> <out folder>   (asks for the password)
    python tools/backup_open.py <...> --check                                        only says whether it is whole

Writes the radio's files as they were on its flash (<out>/flash/...) and its settings
(<out>/nvs.txt, one line each: namespace, key, type, value in hex), as an open backup would.
Nothing is sent anywhere. Plain Python, no extra packages (slow but fine: a backup is small).

The format (src/boards/tdeck_Pro/security/BackupCrypt.h): "RSB1", salt (16), iterations (u32),
check (16), then records: length (u16, big endian), flags (bit 0 last, bit 1 deflated),
ChaCha20-Poly1305 of the bytes with the record number as nonce and the 3 bytes before as
associated data. Key: PBKDF2-HMAC-SHA256(password, salt, iterations, 32). Inside: entries
"F" <path length u16 BE> <path> <size u32 LE> <bytes>, "S" <length u16 BE> <line>, "E".
"""
import getpass
import hashlib
import hmac
import os
import struct
import sys
import zlib


def _rotl(v, c):
    return ((v << c) & 0xFFFFFFFF) | (v >> (32 - c))


def _block(key, counter, nonce):
    s = [0x61707865, 0x3320646E, 0x79622D32, 0x6B206574] + list(struct.unpack("<8I", key)) + [counter] + \
        list(struct.unpack("<3I", nonce))
    x = s[:]

    def qr(a, b, c, d):
        x[a] = (x[a] + x[b]) & 0xFFFFFFFF; x[d] = _rotl(x[d] ^ x[a], 16)
        x[c] = (x[c] + x[d]) & 0xFFFFFFFF; x[b] = _rotl(x[b] ^ x[c], 12)
        x[a] = (x[a] + x[b]) & 0xFFFFFFFF; x[d] = _rotl(x[d] ^ x[a], 8)
        x[c] = (x[c] + x[d]) & 0xFFFFFFFF; x[b] = _rotl(x[b] ^ x[c], 7)

    for _ in range(10):
        qr(0, 4, 8, 12); qr(1, 5, 9, 13); qr(2, 6, 10, 14); qr(3, 7, 11, 15)
        qr(0, 5, 10, 15); qr(1, 6, 11, 12); qr(2, 7, 8, 13); qr(3, 4, 9, 14)
    return struct.pack("<16I", *[(x[i] + s[i]) & 0xFFFFFFFF for i in range(16)])


def _poly1305(key, msg):
    r = int.from_bytes(key[:16], "little") & 0x0FFFFFFC0FFFFFFC0FFFFFFC0FFFFFFF
    s = int.from_bytes(key[16:], "little")
    acc, p = 0, (1 << 130) - 5
    for i in range(0, len(msg), 16):
        acc = (acc + int.from_bytes(msg[i:i + 16] + b"\x01", "little")) * r % p
    return ((acc + s) & ((1 << 128) - 1)).to_bytes(16, "little")


def _pad16(b):
    return b"\x00" * ((16 - len(b) % 16) % 16)


def aead_open(key, nonce, ad, data):
    ct, tag = data[:-16], data[-16:]
    otk = _block(key, 0, nonce)[:32]
    want = _poly1305(otk, ad + _pad16(ad) + ct + _pad16(ct) + struct.pack("<QQ", len(ad), len(ct)))
    if not hmac.compare_digest(tag, want):
        return None
    out = bytearray()
    for i in range(0, len(ct), 64):
        out += bytes(a ^ b for a, b in zip(ct[i:i + 64], _block(key, 1 + i // 64, nonce)))
    return bytes(out)


def noise_nonce(n):
    return b"\x00" * 4 + struct.pack("<Q", n)


def read_backup(data, password):
    """The plain contents, or raises ValueError saying what is wrong."""
    if len(data) < 40 or data[:4] != b"RSB1":
        raise ValueError("not a RatSpeak encrypted backup")
    salt, (iters,), check = data[4:20], struct.unpack("<I", data[20:24]), data[24:40]
    if not 1000 <= iters <= 1000000:
        raise ValueError("damaged header")
    key = hashlib.pbkdf2_hmac("sha256", password.encode("utf-8"), salt, iters, 32)
    if aead_open(key, b"\xff" * 12, b"", check) is None:
        raise ValueError("wrong password")
    out, at, n, last = bytearray(), 40, 0, False
    while not last:
        if at + 3 > len(data):
            raise ValueError("cut off after %d records" % n)
        head = data[at:at + 3]
        length, flags = head[0] << 8 | head[1], head[2]
        if length > 4096 or flags > 3 or at + 3 + length + 16 > len(data):
            raise ValueError("damaged at record %d" % n)
        plain = aead_open(key, noise_nonce(n), head, data[at + 3:at + 3 + length + 16])
        if plain is None:
            raise ValueError("record %d does not check out (changed or damaged)" % n)
        if flags & 2:
            plain = zlib.decompress(plain, -15)
        out += plain
        at += 3 + length + 16
        n += 1
        last = bool(flags & 1)
    if at != len(data):
        raise ValueError("%d bytes after the last record" % (len(data) - at))
    return bytes(out), n


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    check = "--check" in sys.argv
    if not args or (not check and len(args) < 2):
        sys.exit(__doc__)
    src = args[0]
    if os.path.isdir(src):
        src = os.path.join(src, "data.rsb")
    data = open(src, "rb").read()
    password = os.environ.get("RS_BACKUP_PASSWORD") or getpass.getpass("Backup password: ")
    try:
        plain, records = read_backup(data, password)
    except ValueError as e:
        sys.exit("%s: %s" % (src, e))
    files, lines, at = 0, [], 0
    outdir = None if check else args[1]
    while True:
        kind = plain[at:at + 1]
        at += 1
        if kind == b"E":
            break
        if kind == b"S":
            n = plain[at] << 8 | plain[at + 1]
            lines.append(plain[at + 2:at + 2 + n].decode("utf-8", "replace"))
            at += 2 + n
        elif kind == b"F":
            n = plain[at] << 8 | plain[at + 1]
            path = plain[at + 2:at + 2 + n].decode("utf-8", "replace")
            size = struct.unpack("<I", plain[at + 2 + n:at + 6 + n])[0]
            body = plain[at + 6 + n:at + 6 + n + size]
            at += 6 + n + size
            if not path.startswith("/") or ".." in path or len(body) != size:
                sys.exit("damaged entry: %r" % path)
            files += 1
            if outdir:
                dst = os.path.join(outdir, "flash", *path.strip("/").split("/"))
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                open(dst, "wb").write(body)
        else:
            sys.exit("damaged contents at byte %d" % at)
    if outdir:
        os.makedirs(outdir, exist_ok=True)
        open(os.path.join(outdir, "nvs.txt"), "w", encoding="utf-8", newline="\n").write("\n".join(lines) + "\n")
    print("%s: whole and the password is right: %d records, %d files, %d settings, %d KB in it (%d KB in the file)%s"
          % (src, records, files, len(lines), len(plain) // 1024, len(data) // 1024,
             "" if check else "; written to " + outdir))


if __name__ == "__main__":
    main()
