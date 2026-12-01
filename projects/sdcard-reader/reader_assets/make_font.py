"""Generate sorted 24px glyph records from the SC face of Noto Serif CJK."""
import struct
import sys
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

font = ImageFont.truetype(sys.argv[1], 24, index=2)
chars = set(map(chr, range(32, 127))) | {"□", "�", "—", "…"}
for high in range(0xa1, 0xf8):
    for low in range(0xa1, 0xff):
        chars.update(bytes([high, low]).decode("gb2312", errors="ignore"))

with Path(__file__).with_name("glyphs.bin").open("wb") as out:
    out.write(struct.pack("<I", len(chars)))
    for char in sorted(chars):
        advance = min(24, max(1, round(font.getlength(char))))
        img = Image.new("L", (24, 30), color=255)
        ImageDraw.Draw(img).text((0, 23), char, fill=0, font=font, anchor="ls")
        pixels = img.tobytes()
        packed = bytes((a & 240) | (b >> 4) for a, b in zip(pixels[::2], pixels[1::2]))
        out.write(struct.pack("<HB", ord(char), advance) + packed)
