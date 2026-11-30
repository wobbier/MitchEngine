#!/usr/bin/env bash
# Regenerates the test images of Tests/Source/RuntimeImageTests.cpp (runtime images, ME-423).
# Usage: Generate.sh [out dir]   (default: this script's own folder)
# Needs python3 (no modules) and ImageMagick 7 (magick). A rerun gives the same bytes with the same
# ImageMagick (the committed jpgs were made with 7.1.2-34); the pngs never depend on it, except
# Interlaced.png.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${1:-$HERE}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$OUT"

# 1. The pngs (exact texels, every colour type), the broken pngs, and the jpgs' sources.
python3 "$HERE/Generate.py" "$OUT" "$WORK"

# 2. An interlaced (Adam7) png of the quadrant image.
magick "$WORK/QuadSmall.png" -strip -interlace PNG -define png:color-type=2 -define png:bit-depth=8 "$OUT/Interlaced.png"

# 3. The jpgs. -strip keeps them free of profiles and dates (so reruns give the same bytes).
magick "$WORK/Quad.png" -strip -sampling-factor 4:2:0 -quality 85 -interlace none "$OUT/Baseline.jpg"
magick "$WORK/Quad.png" -strip -sampling-factor 4:2:0 -quality 85 -interlace JPEG "$OUT/Progressive.jpg"
magick "$WORK/GreyHalves.png" -strip -colorspace Gray -quality 85 "$OUT/Grey.jpg"
magick "$WORK/Quad.png" -strip -colorspace CMYK -quality 90 "$OUT/Cmyk.jpg"
magick "$WORK/Ramp.png" -strip -sampling-factor 4:2:0 -quality 60 "$OUT/Big.jpg"

# 4. Rotated.jpg: the small quadrant image with an EXIF block that says orientation 6 (the stored
#    image needs a quarter turn clockwise). ImageMagick doesn't write the tag into a stripped jpg,
#    so the APP1 block goes in by hand, right after the SOI marker.
magick "$WORK/QuadSmall.png" -strip -sampling-factor 4:2:0 -quality 85 "$WORK/QuadSmall.jpg"
python3 - "$WORK/QuadSmall.jpg" "$OUT/Rotated.jpg" <<'EOF'
import struct, sys
data = open(sys.argv[1], "rb").read()
assert data[:2] == b"\xff\xd8"
exif = b"Exif\x00\x00" + b"II*\x00" + struct.pack("<I", 8) + struct.pack("<H", 1) \
    + struct.pack("<HHII", 0x0112, 3, 1, 6) + struct.pack("<I", 0)
app1 = b"\xff\xe1" + struct.pack(">H", len(exif) + 2) + exif
open(sys.argv[2], "wb").write(data[:2] + app1 + data[2:])
EOF

# 5. Broken jpgs: Baseline.jpg cut at 60% of its bytes, and cut right after its frame header
#    (the size is readable, there is no image data).
python3 - "$OUT/Baseline.jpg" "$OUT/Truncated.jpg" "$OUT/HeaderOnly.jpg" <<'EOF'
import struct, sys
data = open(sys.argv[1], "rb").read()
open(sys.argv[2], "wb").write(data[:len(data) * 6 // 10])
at = 2
while True:
    assert data[at] == 0xFF
    marker = data[at + 1]
    length = struct.unpack(">H", data[at + 2:at + 4])[0]
    at += 2 + length
    if marker in (0xC0, 0xC1, 0xC2):
        break
open(sys.argv[3], "wb").write(data[:at])
EOF
