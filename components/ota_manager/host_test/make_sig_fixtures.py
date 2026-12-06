#!/usr/bin/env python3
"""Make main/sig_fixtures.h: signature blocks of the standard tool, for the
host tests of the image signature check.

    python make_sig_fixtures.py

Needs `espsecure` (esptool; the ESP-IDF Python environment has it). Two RSA
keys are made in a temporary folder, a small image is signed with each, and
the folder is removed: no private key outlives the run, and none is ever
written to this repo. The header holds public things alone (the image's
head, the signature blocks with their public keys, the keys' digests).

Run it again and every byte of the blocks changes (new keys, new salts);
the tests do not depend on the bytes, only on what the tool promises.

The script also checks, on what the tool wrote, every layout fact the
firmware's check rests on (ota_sig.h) and stops when one does not hold: a
tool version that writes another format is found here, not in the field.
"""
import hashlib
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

SECTOR = 4096
BLOCK = 1216
HEAD = 288
OUT = Path(__file__).resolve().parent / "main" / "sig_fixtures.h"


def espsecure(*args):
    r = subprocess.run([sys.executable, "-m", "espsecure", *args],
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit("espsecure %s failed:\n%s\n%s" % (args[0], r.stdout, r.stderr))
    return r.stdout


def head():
    """The first 288 bytes of an application image the session accepts
    (ota_image_head_check): the image magic, the chip id of an ESP32-S3, the
    descriptor's magic, a version and a project name."""
    h = bytearray((i * 31 + 7) & 0xFF for i in range(HEAD))
    h[0] = 0xE9
    h[12:14] = struct.pack("<H", 0x0009)
    h[32:36] = struct.pack("<I", 0xABCD5432)
    h[48:112] = bytes(64)
    h[48:48 + 7] = b"6.0.0-t"
    h[80:80 + 16] = b"wican-fw_obd_pro"
    return bytes(h)


def need(what, ok):
    if not ok:
        raise SystemExit("the tool's output is not what ota_sig.h describes: " + what)


def block_of(signed, body, index=0):
    sector = signed[-SECTOR:]
    blk = sector[index * BLOCK:(index + 1) * BLOCK]
    need("the block's magic and version", blk[0] == 0xE7 and blk[1] == 0x02)
    need("the digest of the bytes before the sector", blk[4:36] == hashlib.sha256(body).digest())
    need("the public exponent 65537", struct.unpack("<I", blk[420:424])[0] == 65537)
    need("the block's CRC", struct.unpack("<I", blk[1196:1200])[0] == (zlib.crc32(blk[:1196]) & 0xFFFFFFFF))
    need("16 zero bytes at the block's end", blk[1200:] == bytes(16))
    return blk


def c_array(name, data):
    lines = ["static const uint8_t %s[%d] =" % (name, len(data)), "{"]
    for i in range(0, len(data), 12):
        lines.append("    " + ", ".join("0x%02x" % b for b in data[i:i + 12]) + ",")
    lines.append("};")
    return "\n".join(lines)


def main():
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        image = t / "image.bin"
        image.write_bytes(head())
        signed, digest = {}, {}
        for k in ("a", "b"):
            key = t / ("key_%s.pem" % k)
            espsecure("generate_signing_key", "--version", "2", "--scheme", "rsa3072", str(key))
            espsecure("sign_data", "--version", "2", "--keyfile", str(key),
                      "--output", str(t / ("signed_%s.bin" % k)), str(image))
            espsecure("digest_sbv2_public_key", "--keyfile", str(key),
                      "--output", str(t / ("digest_%s.bin" % k)))
            signed[k] = (t / ("signed_%s.bin" % k)).read_bytes()
            digest[k] = (t / ("digest_%s.bin" % k)).read_bytes()
        # the tool's own two-block file: b first, a appended
        espsecure("sign_data", "--version", "2", "--append_signatures",
                  "--keyfile", str(t / "key_a.pem"),
                  "--output", str(t / "signed_ba.bin"), str(t / "signed_b.bin"))
        signed["ba"] = (t / "signed_ba.bin").read_bytes()

    body = signed["a"][:-SECTOR]
    need("a file of two sectors", all(len(s) == 2 * SECTOR for s in signed.values()))
    need("the image, then 0xFF up to the sector's start",
         body[:HEAD] == head() and set(body[HEAD:]) == {0xFF})
    blk_a = block_of(signed["a"], body)
    blk_b = block_of(signed["b"], body)
    need("0xFF behind the one block", set(signed["a"][-SECTOR:][BLOCK:]) == {0xFF})
    need("the key's digest is SHA-256 of the block's bytes 36..811",
         hashlib.sha256(blk_a[36:812]).digest() == digest["a"]
         and hashlib.sha256(blk_b[36:812]).digest() == digest["b"])
    # the appended file: each block stands for itself
    need("an appended signature leaves the first block as it was",
         block_of(signed["ba"], body, 0) == blk_b)
    blk_a2 = block_of(signed["ba"], body, 1)
    need("the appended block carries the same key", blk_a2[36:812] == blk_a[36:812])
    need("0xFF behind two blocks", set(signed["ba"][-SECTOR:][2 * BLOCK:]) == {0xFF})

    text = "\n\n".join([
        "/* Made by ../make_sig_fixtures.py with espsecure: do not edit, make it\n"
        " * again. Public material only: an image's head, two signature blocks\n"
        " * (each with its public key) and the digests of the two keys. The\n"
        " * private keys were removed with the folder they were made in.\n"
        " *\n"
        " * The signed file is FIX_HEAD, 0xFF up to 4096 bytes, then one sector:\n"
        " * a block (or two), then 0xFF up to 4096 bytes. FIX_BLOCK_A2 is key A's\n"
        " * block as the tool APPENDED it to a file key B had signed. */\n"
        "#pragma once\n\n#include <stdint.h>",
        c_array("FIX_HEAD", head()),
        c_array("FIX_BLOCK_A", blk_a),
        c_array("FIX_BLOCK_B", blk_b),
        c_array("FIX_BLOCK_A2", blk_a2),
        c_array("FIX_DIGEST_A", digest["a"]),
        c_array("FIX_DIGEST_B", digest["b"]),
    ]) + "\n"
    OUT.write_text(text, encoding="ascii", newline="\n")
    print("wrote %s (%d bytes); key digests %s... and %s..." % (
        OUT, len(text), digest["a"].hex()[:16], digest["b"].hex()[:16]))


if __name__ == "__main__":
    main()
