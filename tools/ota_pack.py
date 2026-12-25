#!/usr/bin/env python3
"""Pack a flat application binary for the A9_CUS2 vendor bootloader and optionally send it over WiFi.

Needs: pip install pycryptodome

  tools/ota_pack.py build/src/applications/camera/camera.bin
  tools/ota_pack.py build/src/applications/camera/camera.bin --upload http://192.168.4.1

Use the flat .bin, not the *_crc.bin. The format is in docs/vendor_ota.md; the limits below are those of
the bootloader on this board, whose `download` partition starts at 0x132000.
"""
import argparse
import http.client
import os
import struct
import sys
import time
import urllib.parse
import zlib

from Crypto.Cipher import AES

KEY = b"0123456789ABCDEF0123456789ABCDEF"
IV = b"0123456789ABCDEF"

HEADER_SIZE = 0x60
ALGO_AES256 = 2
# The partition is 0xCC000 long, but its last sector is the RF calibration.
PACKAGE_MAX = 0xCB000

APP_START, APP_END = 0x10000, 0x120000


def crc16(data):
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x8005 if crc & 0x8000 else crc << 1) & 0xFFFF
    return crc


def fnv1a(data):
    value = 0x811C9DC5
    for byte in data:
        value = ((value ^ byte) * 0x01000193) & 0xFFFFFFFF
    return value


def check_image(raw):
    if len(raw) < 1024:
        raise ValueError("the image is too small")
    # The bootloader makes the same two checks on the start of the image.
    if crc16(raw[:32]) == int.from_bytes(raw[32:34], "big"):
        raise ValueError("this is a *_crc.bin image, pack the flat .bin")
    entry = struct.unpack_from("<I", raw, 32)[0]
    if not APP_START <= entry < APP_END:
        raise ValueError(f"not an application for flash 0x10000: the word at 0x20 is 0x{entry:08x}")


def pack(raw, version, timestamp):
    check_image(raw)
    # Whole flash blocks, so the bootloader writes nothing past raw_size.
    raw += b"\xff" * (-len(raw) % 32)
    if HEADER_SIZE + len(raw) > PACKAGE_MAX:
        raise ValueError(f"the image does not fit: {len(raw)} bytes, at most {PACKAGE_MAX - HEADER_SIZE}")

    body = AES.new(KEY, AES.MODE_CBC, IV).encrypt(raw)
    header = struct.pack(
        "<4sHHI16s24s24sIIII", b"RBL", ALGO_AES256, 0, timestamp, b"app", version.encode("ascii"),
        b"00010203040506070809", zlib.crc32(body), fnv1a(raw), len(raw), len(body))
    return header + struct.pack("<I", zlib.crc32(header)) + body


def upload(package, url):
    parts = urllib.parse.urlsplit(url if "://" in url else f"http://{url}")
    if parts.scheme != "http" or not parts.hostname:
        raise ValueError(f"not an http URL: {url}")
    path = parts.path if parts.path not in ("", "/") else "/ota"

    # The camera erases and writes as it receives, and checks everything before it answers.
    connection = http.client.HTTPConnection(parts.hostname, parts.port or 80, timeout=60)
    try:
        connection.request("PUT", path, package, {"Content-Type": "application/octet-stream"})
        response = connection.getresponse()
        text = response.read().decode("utf-8", "replace")
    finally:
        connection.close()
    print(f"{response.status}: {text}")
    return response.status == 200


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("image", help="flat application binary, camera.bin")
    parser.add_argument("-o", "--output", help="package file (default: the image name with .rbl)")
    parser.add_argument("--version", default="bk7252-cam", help="version text in the header, up to 23 characters")
    parser.add_argument("--upload", metavar="URL", help="send the package to the camera, e.g. http://192.168.4.1")
    args = parser.parse_args()

    if not args.version.isascii() or len(args.version) > 23:
        parser.error("--version takes up to 23 ASCII characters")

    with open(args.image, "rb") as file:
        raw = file.read()
    try:
        # The time makes every package differ from the installed one, which the bootloader requires.
        package = pack(raw, args.version, int(time.time()))
    except ValueError as error:
        sys.exit(f"{args.image}: {error}")

    output = args.output or os.path.splitext(args.image)[0] + ".rbl"
    with open(output, "wb") as file:
        file.write(package)
    print(f"{output}: {len(package)} bytes of at most {PACKAGE_MAX}")

    if args.upload:
        try:
            ok = upload(package, args.upload)
        except (OSError, ValueError, http.client.HTTPException) as error:
            sys.exit(f"upload failed: {error}")
        if not ok:
            sys.exit(1)


if __name__ == "__main__":
    main()
