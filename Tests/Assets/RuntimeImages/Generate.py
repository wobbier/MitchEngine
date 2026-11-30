#!/usr/bin/env python3
"""Writes the png test images of Tests/Source/RuntimeImageTests.cpp (runtime images, ME-423).

Plain python (zlib + struct, no modules to install), so every colour type, bit depth and texel
value is exact, and a rerun gives the same bytes.
Usage: Generate.py <out dir> <work dir>
Run it through Generate.sh, which also makes the jpgs (ImageMagick) from the source pngs this
script leaves in the work dir.
"""
import struct
import sys
import zlib


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)


def png(width, height, colour_type, depth, rows, palette=None, idat_split=0, trns=None):
    """rows: one bytes object per row, already packed for the colour type and depth."""
    raw = b"".join(b"\x00" + row for row in rows)
    packed = zlib.compress(raw, 9)
    out = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, depth, colour_type, 0, 0, 0))
    if palette is not None:
        out += chunk(b"PLTE", bytes(palette))
    if trns is not None:
        out += chunk(b"tRNS", bytes(trns))
    if idat_split:
        for at in range(0, len(packed), idat_split):
            out += chunk(b"IDAT", packed[at:at + idat_split])
    else:
        out += chunk(b"IDAT", packed)
    return out + chunk(b"IEND", b"")


def quadrants(width, height, colours, pack):
    """colours: top left, top right, bottom left, bottom right."""
    rows = []
    for y in range(height):
        row = b""
        for x in range(width):
            row += pack(colours[(2 if y >= height // 2 else 0) + (1 if x >= width // 2 else 0)])
        rows.append(row)
    return rows


def halves(width, height, left, right, pack):
    return quadrants(width, height, [left, right, left, right], pack)


def pack8(colour):
    return bytes(colour)


def pack16(colour):
    return b"".join(struct.pack(">H", c) for c in colour)


def write(path, data):
    with open(path, "wb") as out:
        out.write(data)


def main():
    out, work = sys.argv[1], sys.argv[2]

    # The four colours every quadrant image uses: top left, top right, bottom left, bottom right.
    quad = [(200, 30, 40), (20, 180, 60), (30, 60, 220), (240, 220, 10)]

    # 8-bit RGB, 300x200: not square, not a power of two.
    write(out + "/Rgb.png", png(300, 200, 2, 8, quadrants(300, 200, quad, pack8)))

    # 8-bit RGBA, 64x48: opaque left half, a fully transparent top right (its colour kept), a half
    # transparent bottom right.
    rgba = [(10, 200, 100, 255), (255, 0, 0, 0), (10, 200, 100, 255), (50, 60, 70, 128)]
    write(out + "/Rgba.png", png(64, 48, 6, 8, quadrants(64, 48, rgba, pack8)))

    # 8-bit grey, 40x30: 60 on the left, 200 on the right.
    write(out + "/Grey.png", png(40, 30, 0, 8, halves(40, 30, (60,), (200,), pack8)))

    # Bit depths under 8 are refused by the decoder (RuntimeImage::Decode); these are its examples.
    # 1-bit grey, 40x30: black on the left, white on the right (5 bytes per row).
    write(out + "/Grey1.png", png(40, 30, 0, 1, [b"\x00\x00\x0f\xff\xff"] * 30))

    # 8-bit grey + alpha (colour type 4), 40x30.
    write(out + "/GreyAlpha.png", png(40, 30, 4, 8, halves(40, 30, (90, 255), (220, 64), pack8)))

    # Indexed (colour type 3), 32x32: the four quadrant colours through a palette.
    palette = [c for colour in quad for c in colour]
    write(out + "/Palette.png", png(32, 32, 3, 8, quadrants(32, 32, [(0,), (1,), (2,), (3,)], pack8), palette))

    # Indexed with per-entry alpha (a tRNS chunk): top right fully transparent, bottom right half.
    write(out + "/PaletteAlpha.png", png(32, 32, 3, 8, quadrants(32, 32, [(0,), (1,), (2,), (3,)], pack8), palette, trns=[255, 0, 255, 128]))
    # Indexed, 4 bits per texel (two texels a byte).
    rows4 = [bytes([0x00] * 8 + [0x11] * 8)] * 16 + [bytes([0x22] * 8 + [0x33] * 8)] * 16
    write(out + "/Palette4.png", png(32, 32, 3, 4, rows4, palette))
    # 4-bit grey, 40x30: 3 on the left (51 in 8 bits), 12 on the right (204).
    write(out + "/Grey4.png", png(40, 30, 0, 4, [bytes([0x33] * 10 + [0xCC] * 10)] * 30))
    # 8-bit RGB with a colour key (tRNS names one colour as transparent): the left half's colour.
    write(out + "/RgbKey.png", png(40, 30, 2, 8, halves(40, 30, (200, 30, 40), (20, 180, 60), pack8), trns=[0, 200, 0, 30, 0, 40]))

    # 16 bits per channel, 32x16. The values are 8-bit ones times 257, so they come back exact.
    left16 = tuple(c * 257 for c in (200, 100, 50))
    right16 = tuple(c * 257 for c in (10, 20, 250))
    write(out + "/Rgb16.png", png(32, 16, 2, 16, halves(32, 16, left16, right16, pack16)))
    write(out + "/Rgba16.png", png(32, 16, 6, 16, halves(32, 16, left16 + (255 * 257,), right16 + (51 * 257,), pack16)))
    write(out + "/Grey16.png", png(32, 16, 0, 16, halves(32, 16, (60 * 257,), (200 * 257,), pack16)))
    write(out + "/GreyAlpha16.png", png(32, 16, 4, 16, halves(32, 16, (90 * 257, 255 * 257), (220 * 257, 64 * 257), pack16)))

    # The source size limit (kMaxSourceSide = 8192): one at it, one over it. Both are valid pngs.
    write(out + "/Wide8192.png", png(8192, 2, 0, 8, halves(8192, 2, (0,), (255,), pack8)))
    write(out + "/Wide8193.png", png(8193, 2, 0, 8, halves(8193, 2, (0,), (255,), pack8)))

    # Broken files.
    # A 64x64 RGB noise-ish png (so its data doesn't squeeze to nothing), cut at 60% of its bytes.
    rows = []
    for y in range(64):
        row = b""
        for x in range(64):
            row += bytes(((x * 37 + y * 11) % 256, (x * 5 + y * 71) % 256, (x * y * 13 + 7) % 256))
        rows.append(row)
    whole = png(64, 64, 2, 8, rows)
    write(work + "/Noise.png", whole)
    write(out + "/Truncated.png", whole[:len(whole) * 6 // 10])
    # The same image in several IDAT chunks, cut exactly after the second one: every chunk left is
    # whole and has a good checksum, but the pixel data stops early and there is no IEND.
    split = png(64, 64, 2, 8, rows, idat_split=1024)
    at = 8
    seen = 0
    while seen < 2:
        length, kind = struct.unpack(">I4s", split[at:at + 8])
        at += 12 + length
        if kind == b"IDAT":
            seen += 1
    write(out + "/CutAtChunk.png", split[:at])
    write(out + "/Empty.png", b"")
    write(out + "/NotAnImage.png", b"This is a text file with a .png name, not an image.\n")

    # Sources for the jpgs (ImageMagick converts them).
    write(work + "/Quad.png", png(240, 160, 2, 8, quadrants(240, 160, quad, pack8)))
    write(work + "/QuadSmall.png", png(120, 80, 2, 8, quadrants(120, 80, quad, pack8)))
    write(work + "/GreyHalves.png", png(120, 80, 0, 8, halves(120, 80, (60,), (200,), pack8)))
    # 1024x768: red ramps left to right, green top to bottom, blue stays 128.
    rows = []
    for y in range(768):
        green = y * 255 // 767
        rows.append(b"".join(bytes((x * 255 // 1023, green, 128)) for x in range(1024)))
    write(work + "/Ramp.png", png(1024, 768, 2, 8, rows))


main()
