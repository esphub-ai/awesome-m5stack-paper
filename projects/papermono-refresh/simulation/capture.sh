#!/usr/bin/env bash
# Usage: bash capture.sh /path/to/pinned/M5PaperMono-OTP-Demo /path/to/output
set -eu
here=$(cd "$(dirname "$0")" && pwd)
driver=$(realpath "$1/components/EDP_OTP_LUT_demo")
mkdir -p "$2"
out=$(realpath "$2")
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
cd "$temp"
c++ -std=c++17 -I"$here/stubs" -I"$driver/include" -I"$driver/src" "$here/capture.cpp" -o capture
./capture
python3 - "$out" <<'END'
from pathlib import Path
import sys
from PIL import Image, ImageDraw, ImageFont
for frame in Path('.').glob('*.pgm'):
    image = Image.open(frame).convert('RGB')
    descriptions = {
        'partial-start': ('Partial refresh', 'Start: the upper-left quadrant turns black.'),
        'partial-end': ('Partial refresh', 'Touch 3: the tile reaches the lower-right corner.'),
        'full-monochrome': ('Full monochrome refresh', 'Touch 4: both controller planes receive a full frame.'),
        'four-gray': ('Four-level grayscale', 'Touch 5: the two bitplanes produce four shades.'),
    }
    title, detail = descriptions[frame.stem]
    panel = Image.new('RGB', (image.width, image.height + 86), '#f1f2f3')
    panel.paste(image)
    pen = ImageDraw.Draw(panel)
    pen.text((16, image.height + 10), title, fill='#182026', font=ImageFont.truetype('DejaVuSans.ttf', 23))
    pen.text((16, image.height + 47), detail, fill='#34414b', font=ImageFont.truetype('DejaVuSans.ttf', 15))
    panel.save(Path(sys.argv[1]) / (frame.stem + '.png'))
END
