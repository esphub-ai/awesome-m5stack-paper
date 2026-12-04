"""Generate compressed RFNT v2 grayscale glyph packs from a TrueType/OpenType font.

Format (RFNT v2):
  Header (16 bytes, little-endian):
    magic[4]    = b"RFNT"
    version     = uint16 (2)
    nominalSize = uint16 (font pixel size, e.g. 30 or 24)
    lineHeight  = uint16 (cell height, e.g. 38 or 30)
    baseline    = uint16 (baseline Y inside cell, e.g. 29 or 23)
    count       = uint32 (sorted BMP glyph count)

  Index (count * 12 bytes, sorted by codepoint):
    codepoint   = uint16
    advance     = uint8
    width       = uint8   (tight bbox width; 0 for blank glyphs)
    height      = uint8   (tight bbox height)
    xOffset     = int8    (signed X offset from pen X)
    yOffset     = int8    (signed Y offset from top of cell)
    flags       = uint8   (reserved, 0)
    dataOffset  = uint32  (byte offset from start of file)

  Bitstream (MSB-first per glyph, width * height pixels, 4-bit grayscale 0=black..15=white):
    0       -> 15 (white / transparent background)
    10      -> 0  (solid black ink)
    11vvvv  -> vvvv (4-bit intermediate gray)

Usage:
  python3 make_font.py <font.ttf> --size 30 --cell-height 38 --baseline 29 --out font_body30.bin
  python3 make_font.py <font.ttf> --size 24 --cell-height 30 --baseline 23 --out font_ui24.bin
"""

import argparse
import struct
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

# E-ink reading contrast curve: merges faint edge halos (12..15) into white and
# deepens near-black core pixels (0..1) into solid ink before bitstream packing.
EINK_GRAY_LUT = (0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 15, 15, 15, 15)

EXTRA_CHARS = (
    "□\ufffd—–―…·•‧※◆◇○●★☆‘’“”‚„‹›«»§¶†‡°±×÷≠≤≥≈∞€£¥¢©®™"
    "ŒœŠšŽžŸ"
    "「」『』〝〞〈〉《》【】〔〕〖〗（）［］｛｝"
    "嗯喔噢哒咧呗啰嗨喵萌怼囧愣呃啥咋咱黏昇旻昊昕晔晗晟晖曜曦"
    "琪琦珺琛瑛瑜瑶瑾璇璐璟喆镕堃祎祺睿宸熙汐沫洛殇眸颤凛冽黯谧"
    "氤氲睨睥瞥瞭瞬瞳瞪瞰黛魅魇朦胧璀璨熠炫烁绯绛绮缈缥蓦倏霎籁"
    "簌潺涓漪涟澈澄澜沧溟穹霄霁霭霏霓岚岑岫嵯峨巍屹矗亘弈瑟琵琶"
    "筝箫笛笙韵韶杳冥寥凄惋惆怅惘惶愕诧骇悚炽灼炙熔靥颊颔颈腕膝"
    "踝踵躯骸魄煞戾嚣桀骜狷倨谦恭肃穆谛聆娓侃喋喃呓絮啧唏嘘啜哽"
    "呜涕泗潸戛毅蔚盎欣怡泰淡漠悄恍惚懵憨黠伶俐拙钝莽犷迈潇洒倜"
    "傥儒敦淳朴素典劲浑磅礴恢弘瑰绚斓缤缭嶙峋峥嵘坎坷颠簸蜿蜒萦"
    "缱绻旖旎婀娜娉婷绰窈窕妩媚嗔赧腼腆矜娴淑闺俊朗奕炯森赫滔皑"
    "皎盈飒哗铮铿锵叮咚嘀嗒噼啪咔嚓咯吱嘎扑砰嘭咣哐铛"
    "〇"
)


def build_charset() -> list[str]:
    chars = set(map(chr, range(32, 127))) | set(EXTRA_CHARS)
    # Latin-1 Supplement (accented Western European letters & typographic symbols)
    for cp in range(0x00A0, 0x0100):
        if cp != 0x00AD:  # soft hyphen is invisible unless broken on
            chars.add(chr(cp))
    # General Punctuation (hyphens, dashes, curly quotes, ellipsis, bullets)
    for cp in range(0x2010, 0x2028):
        chars.add(chr(cp))
    for high in range(0xA1, 0xF8):
        for low in range(0xA1, 0xFF):
            chars.update(bytes([high, low]).decode("gb2312", errors="ignore"))
    for cp in range(0x3000, 0x301F):
        chars.add(chr(cp))
    for cp in range(0xFF01, 0xFF5F):
        chars.add(chr(cp))
    return sorted(c for c in chars if ord(c) <= 0xFFFF)


def load_cmap(font_path: str, face_index: int) -> set[int] | None:
    try:
        from fontTools.ttLib import TTFont
    except ImportError:
        return None
    tt = TTFont(font_path, fontNumber=face_index, lazy=True)
    cmap = set(tt.getBestCmap().keys())
    tt.close()
    return cmap


def pack_rfnt(
    font_path: str,
    size: int,
    cell_height: int,
    baseline: int,
    out_path: Path,
    face_index: int = 0,
    fallback_path: str | None = None,
    fallback_index: int = 0,
    fallback_size: int | None = None,
) -> None:
    primary_font = ImageFont.truetype(font_path, size, index=face_index)
    primary_cmap = load_cmap(font_path, face_index)
    fallback_font = (
        ImageFont.truetype(fallback_path, fallback_size or size, index=fallback_index)
        if fallback_path
        else None
    )
    if fallback_font and primary_cmap is None:
        raise RuntimeError("--fallback requires fonttools to inspect font cmap accurately")

    chars = build_charset()
    records: list[tuple[int, int, int, int, int, int, int, int]] = []
    bitstreams = bytearray()
    header_size = 16
    data_start = header_size + len(chars) * 12
    fallback_used = 0

    for ch in chars:
        cp = ord(ch)
        if fallback_font and primary_cmap is not None and cp not in primary_cmap:
            font = fallback_font
            fallback_used += 1
        else:
            font = primary_font
        advance = max(1, min(255, round(font.getlength(ch))))
        pad_left = 4
        canvas_w = max(size + 16, advance + 16)
        img = Image.new("L", (canvas_w, cell_height), color=255)
        ImageDraw.Draw(img).text((pad_left, baseline), ch, fill=0, font=font, anchor="ls")

        raw = [EINK_GRAY_LUT[b >> 4] for b in img.tobytes()]
        min_x, max_x = canvas_w, -1
        min_y, max_y = cell_height, -1
        for y in range(cell_height):
            row_off = y * canvas_w
            for x in range(canvas_w):
                if raw[row_off + x] < 15:
                    if x < min_x:
                        min_x = x
                    if x > max_x:
                        max_x = x
                    if y < min_y:
                        min_y = y
                    if y > max_y:
                        max_y = y

        if max_x < min_x:
            records.append((cp, advance, 0, 0, 0, 0, 0, data_start + len(bitstreams)))
            continue

        w = max_x - min_x + 1
        h = max_y - min_y + 1
        x_off = max(-128, min(127, min_x - pad_left))
        y_off = max(-128, min(127, min_y))
        off = data_start + len(bitstreams)

        cur = 0
        nbits = 0
        out_bytes = bytearray()

        def push_bits(val: int, count: int) -> None:
            nonlocal cur, nbits
            for shift in range(count - 1, -1, -1):
                cur = (cur << 1) | ((val >> shift) & 1)
                nbits += 1
                if nbits == 8:
                    out_bytes.append(cur)
                    cur = 0
                    nbits = 0

        for y in range(min_y, max_y + 1):
            row_off = y * canvas_w
            for x in range(min_x, max_x + 1):
                lvl = raw[row_off + x]
                if lvl == 15:
                    push_bits(0, 1)
                elif lvl == 0:
                    push_bits(0b10, 2)
                else:
                    push_bits(0b110000 | lvl, 6)
        if nbits > 0:
            out_bytes.append(cur << (8 - nbits))

        bitstreams.extend(out_bytes)
        records.append((cp, advance, w, h, x_off, y_off, 0, off))

    with out_path.open("wb") as out:
        out.write(struct.pack("<4sHHHHI", b"RFNT", 2, size, cell_height, baseline, len(records)))
        for rec in records:
            out.write(struct.pack("<HBBBbbBI", *rec))
        out.write(bitstreams)

    extra = f" ({fallback_used} from fallback)" if fallback_font else ""
    print(f"Wrote {out_path}: {len(records)} glyphs{extra}, {out_path.stat().st_size:,} bytes")


def main() -> None:
    parser = argparse.ArgumentParser(description="Build RFNT v2 compressed glyph pack")
    parser.add_argument("font", help="Path to source TTF/OTF/TTC font file")
    parser.add_argument("--size", type=int, default=30, help="Nominal font size in px")
    parser.add_argument("--cell-height", type=int, default=38, help="Cell height in px")
    parser.add_argument("--baseline", type=int, default=29, help="Baseline Y offset in px")
    parser.add_argument("--index", type=int, default=0, help="TTC face index")
    parser.add_argument("--fallback", default=None, help="Fallback TTF/OTF/TTC for missing glyphs")
    parser.add_argument("--fallback-index", type=int, default=0, help="Fallback TTC face index")
    parser.add_argument("--fallback-size", type=int, default=None, help="Fallback font size in px")
    parser.add_argument("--out", type=Path, required=True, help="Output .bin path")
    args = parser.parse_args()
    pack_rfnt(
        args.font,
        args.size,
        args.cell_height,
        args.baseline,
        args.out,
        args.index,
        args.fallback,
        args.fallback_index,
        args.fallback_size,
    )


if __name__ == "__main__":
    main()
