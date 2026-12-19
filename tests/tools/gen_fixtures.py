#!/usr/bin/env python3
"""Generate the static test fixtures for the Quirewise Image SDK.

Only the Python standard library is used (struct, zlib, binascii).  Run from
anywhere:

    python tests/tools/gen_fixtures.py

Writes PNG/APNG/binary fixtures to tests/fixtures/ and the M2 host
QWIR text fixture (Canvas 32x16, one shared 16x16 opaque-red Rgba8Image,
two placements at (0,0,order=0) and (16,0,order=1)).

The fixtures are committed so C and Dart tests do not need Python at run time;
this script records exactly how the binary PNG files were produced.
"""
from __future__ import annotations

import binascii
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.normpath(os.path.join(HERE, "..", "fixtures"))
SIG = b"\x89PNG\r\n\x1a\n"


def chunk(kind: bytes, payload: bytes) -> bytes:
    return (
        struct.pack(">I", len(payload))
        + kind
        + payload
        + struct.pack(">I", binascii.crc32(kind + payload) & 0xFFFFFFFF)
    )


def png(width, height, bit_depth, color_type, raw_rows, extra_before_idat=b"",
        extra_after_idat=b"", idat_split=1):
    """Build a PNG. raw_rows is a list of already-filtered row bytes."""
    ihdr = struct.pack(">IIBBBBB", width, height, bit_depth, color_type, 0, 0, 0)
    raw = b"".join(raw_rows)
    compressed = zlib.compress(raw, 9)
    out = SIG + chunk(b"IHDR", ihdr) + extra_before_idat
    if idat_split <= 1:
        out += chunk(b"IDAT", compressed)
    else:
        step = max(1, len(compressed) // idat_split)
        parts = [compressed[i:i + step] for i in range(0, len(compressed), step)]
        for part in parts:
            out += chunk(b"IDAT", part)
    out += extra_after_idat + chunk(b"IEND", b"")
    return out


def rows_for_rgba8(width, height, pixels):
    out = []
    for y in range(height):
        row = bytearray([0])
        for x in range(width):
            row.extend(pixels[y * width + x])
        out.append(bytes(row))
    return out


def rows_for_rgb8(width, height, pixels):
    out = []
    for y in range(height):
        row = bytearray([0])
        for x in range(width):
            row.extend(pixels[y * width + x])
        out.append(bytes(row))
    return out


def rows_for_gray8(width, height, pixels):
    out = []
    for y in range(height):
        row = bytearray([0])
        for x in range(width):
            row.append(pixels[y * width + x])
        out.append(bytes(row))
    return out


def rows_for_gray_alpha8(width, height, pixels):
    out = []
    for y in range(height):
        row = bytearray([0])
        for x in range(width):
            row.extend(pixels[y * width + x])
        out.append(bytes(row))
    return out


def write(name, data):
    path = os.path.join(OUT, name)
    with open(path, "wb") as handle:
        handle.write(data)
    print(f"wrote {name}: {len(data)} bytes")


def build():
    os.makedirs(OUT, exist_ok=True)

    # 2x2 RGBA8, straight alpha, deliberately includes A=0 with non-zero RGB
    # and a fully opaque sample; exercises preservation of unassociated colour
    # and tight row packing.
    transparent = [(255, 0, 0, 0), (0, 255, 0, 64), (0, 0, 255, 128), (10, 20, 30, 255)]
    write("transparent-2x2.png",
          png(2, 2, 8, 6, rows_for_rgba8(2, 2, transparent), idat_split=2))

    # RGB8 (colour type 2): opens as RGBA8 with A=255.
    write("rgb-2x1.png", png(2, 1, 8, 2, rows_for_rgb8(2, 1, [(1, 2, 3), (250, 251, 252)])))

    # Grey8 (colour type 0): opens as R=G=B=grey, A=255.
    write("gray-2x1.png", png(2, 1, 8, 0, rows_for_gray8(2, 1, [0, 255])))

    # Grey+alpha8 (colour type 4): alpha preserved.
    write("gray-alpha-2x1.png",
          png(2, 1, 8, 4, rows_for_gray_alpha8(2, 1, [(128, 0), (200, 255)])))

    # Indexed colour (colour type 3) with an 8-bit palette and tRNS alpha for
    # entry 0: opens as RGBA8 with straight alpha.
    palette = bytes([10, 20, 30, 40, 50, 60])
    trns = bytes([0])
    write("palette-alpha-2x1.png",
          png(2, 1, 8, 3, [bytes([0, 0, 1])],
              extra_before_idat=chunk(b"PLTE", palette) + chunk(b"tRNS", trns)))

    # Static RGBA 3x2 used for the encode/openBytes round-trip checks.
    sample = [(255, 0, 0, 255), (0, 128, 64, 200), (1, 2, 3, 4),
              (250, 251, 252, 253), (100, 50, 25, 0), (7, 8, 9, 10)]
    write("sample-3x2.png", png(3, 2, 8, 6, rows_for_rgba8(3, 2, sample)))

    # 16-bit RGBA (colour type 6, bit depth 16): a valid PNG that the SDK must
    # reject instead of reducing to 8 bits.
    row16 = bytearray([0])
    for value in (0x0102, 0x0304, 0x0506, 0x0708):
        row16.extend(struct.pack(">H", value))
    ihdr16 = struct.pack(">IIBBBBB", 1, 1, 16, 6, 0, 0, 0)
    write("depth16-1x1.png",
          SIG + chunk(b"IHDR", ihdr16) + chunk(b"IDAT", zlib.compress(bytes(row16))) +
          chunk(b"IEND", b""))

    # 1-bit grey PNG: valid legacy PNG, but not 8-bit-per-channel.
    ihdr1 = struct.pack(">IIBBBBB", 1, 1, 1, 0, 0, 0, 0)
    write("lowdepth-1x1.png",
          SIG + chunk(b"IHDR", ihdr1) + chunk(b"IDAT", zlib.compress(b"\x00\x80")) +
          chunk(b"IEND", b""))

    # 2-frame APNG: must be rejected as animated/multi-frame, never decoded as
    # its first frame.  Frames are 2x2 RGBA with different colours.
    frame0 = zlib.compress(b"".join(rows_for_rgba8(2, 2, [(255, 0, 0, 255)] * 4)))
    frame1 = zlib.compress(b"".join(rows_for_rgba8(2, 2, [(0, 0, 255, 255)] * 4)))
    ihdr_apng = struct.pack(">IIBBBBB", 2, 2, 8, 6, 0, 0, 0)
    actl = struct.pack(">II", 2, 0)
    fctl0 = struct.pack(">IIIIIHHBB", 0, 2, 2, 0, 0, 1, 10, 0, 0)
    fctl1 = struct.pack(">IIIIIHHBB", 1, 2, 2, 0, 0, 1, 10, 0, 0)
    fdat1 = struct.pack(">I", 2) + frame1
    apng = (SIG + chunk(b"IHDR", ihdr_apng) + chunk(b"acTL", actl) + chunk(b"fcTL", fctl0) +
            chunk(b"IDAT", frame0) + chunk(b"fcTL", fctl1) + chunk(b"fdAT", fdat1) +
            chunk(b"IEND", b""))
    write("animated-2x2.apng", apng)

    # Truncated PNG: valid IHDR then a cut-off IDAT/IEND stream.
    good = png(2, 2, 8, 6, rows_for_rgba8(2, 2, transparent))
    write("truncated.png", good[: len(good) - 18])

    # A non-PNG input.
    write("not-a-png.bin", b"this is not a PNG file\n")

    # QWIR text host fixture per CONTRACT.md section 2.
    red = "ff0000ff" * (16 * 16)
    host = (
        "qwir 0.1;\n"
        "\n"
        f'block $b0 : bytes = hex "{red}";\n'
        "\n"
        "module image {\n"
        "  export @canvas, @source, @first, @second;\n"
        "  @canvas : org.quirewise.image:Canvas@1 {\n"
        "    width = 32px;\n"
        "    height = 16px;\n"
        "  }\n"
        "  @source : org.quirewise.image:Rgba8Image@1 {\n"
        "    width = 16px;\n"
        "    height = 16px;\n"
        "    rgba = $b0[0,1024];\n"
        "  }\n"
        "  @first : org.quirewise.image:Placement@1 {\n"
        "    canvas = @canvas;\n"
        "    image = @source;\n"
        "    x = 0px;\n"
        "    y = 0px;\n"
        "    order = 0;\n"
        "  }\n"
        "  @second : org.quirewise.image:Placement@1 {\n"
        "    canvas = @canvas;\n"
        "    image = @source;\n"
        "    x = 16px;\n"
        "    y = 0px;\n"
        "    order = 1;\n"
        "  }\n"
        "}\n"
    )
    write("host-32x16.qwir", host.encode("utf-8"))


if __name__ == "__main__":
    build()
