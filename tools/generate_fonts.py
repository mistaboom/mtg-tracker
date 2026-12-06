#!/usr/bin/env python3
"""Generate checked-in, 4-bit antialiased LVGL bitmap fonts using Pillow.
Normal firmware builds use the generated C files."""
import argparse
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

from font_sources import FAMILIES

ROOT = Path(__file__).resolve().parents[1]
SOURCES = ROOT / "assets/fonts"
OUT = ROOT / "main/fonts"
# The largest faces only need the symbols used by quantities and signed P/T.
TEXT_CHARS = list(range(32, 127)) + [ord("×")]
VALUE_CHARS = [ord(c) for c in "+-/0123456789×"]
FONTS = [(size, TEXT_CHARS) for size in (16, 24, 32, 40, 48, 64, 80)]
FONTS += [(size, VALUE_CHARS) for size in (88, 136, 192)]


def render_glyph(font, char, stroke=0):
    left, top, right, bottom = font.getbbox(char, anchor="ls", stroke_width=stroke)
    image = Image.new("L", (max(1, right-left), max(1, bottom-top)))
    ImageDraw.Draw(image).text((-left, -top), char, font=font, fill=255, anchor="ls", stroke_width=stroke)
    bounds = image.getbbox()
    if bounds:
        return image.crop(bounds), left + bounds[0], top + bounds[1]
    return None, 0, 0


def counter_digits(source, size):
    # Some faces have old-style numerals. Give counters a common cap
    # height, baseline and advance while retaining each outline's proportions.
    # Rasterize larger than the output so enlargement of short digits stays sharp.
    supersample = 4
    source_font = ImageFont.truetype(str(source), size * supersample)
    cap, _, _ = render_glyph(source_font, "H")
    height = max(1, round(cap.height / supersample))
    images = {}
    advance = 0
    for char in "0123456789":
        image, _, _ = render_glyph(source_font, char)
        scale = height / image.height
        width = max(1, round(image.width * scale))
        images[char] = image.resize((width, height), Image.Resampling.LANCZOS)
        advance = max(advance, round(source_font.getlength(char) * scale), width)
    return images, advance


def original_face(source, size, chars):
    # Keep the original Metamorphous pixels and layout as the reference.
    font = ImageFont.truetype(str(source), size)
    digits, digit_advance = counter_digits(source, size)
    glyphs = {}
    for cp in chars:
        ch = chr(cp)
        if ch in digits:
            image = digits[ch]
            x, y = (digit_advance - image.width) // 2, -image.height
            advance = digit_advance * 16
        else:
            image, x, y = render_glyph(font, ch)
            advance = round(font.getlength(ch)*16)
        glyphs[ch] = image, x, y, advance
    return glyphs


def line_bounds(glyphs):
    return (min(y for image, _, y, _ in glyphs.values() if image),
            max(y + image.height for image, _, y, _ in glyphs.values() if image))


# Optical sizes relative to the nominal Metamorphous em. Match cap and
# lowercase heights, but keep fixed-pitch cells narrow enough for the tracker.
# Each entry gives the vertical scale, horizontal scale and optional cell width.
OPTICS = {
    "Crimson Pro": (1.32, 1.32, None),
    "Monaspace Krypton": (1.08, 1.02, 0.625),
    "Monospace": (1.34, 1.06, 0.625),
}


def matched_face(source, family, size, reference):
    vertical, horizontal, pitch = OPTICS[family]
    # Work above display resolution for fractional sizes and thin strokes.
    sample = 8
    font = ImageFont.truetype(str(source), size * sample)
    # The original typewriter hairlines can disappear at 4-bit coverage.
    stroke = round(sample * (0.18 + size * 0.006)) if family == "Monospace" else 0
    cell = round(size * pitch) if pitch else None
    top, bottom = line_bounds(reference)
    result = {}
    for ch, (model, _, model_y, model_advance) in reference.items():
        image, x, y = render_glyph(font, ch, stroke)
        advance = cell * 16 if cell else round(font.getlength(ch) * horizontal * 16 / sample)
        if image is None:
            result[ch] = None, 0, 0, advance
            continue

        if ch in "0123456789/+×":
            # A tall slash alone can push the entire P/T display down a size.
            # Match the reference number line and keep each digit's proportions.
            height, y = model.height, model_y
            width = round(image.width * height / image.height)
            if not cell:
                advance = model_advance
            x = (round(advance / 16) - width) // 2
        else:
            width = round(image.width * horizontal / sample)
            height = round(image.height * vertical / sample)
            x = round(x * horizontal / sample)
            y = round(y * vertical / sample)
            if ch == "-":
                y = model_y + (model.height - height) // 2
            # Fit exceptional ascenders and descenders inside the shared line.
            end = min(bottom, y + height)
            y = max(top, y)
            height = end - y
        if cell:
            width = min(width, cell - 1)
            x = (cell - width) // 2
        elif "W" in reference and advance > reference["W"][3]:
            # One wide letter can force every key on a keyboard down a size.
            advance = reference["W"][3]
            width = min(width, round(advance / 16) - 1)
            x = (round(advance / 16) - width) // 2
        image = image.resize((max(1, width), max(1, height)), Image.Resampling.LANCZOS)
        result[ch] = image, x, y, advance
    return result


def counter_stack(size, bounds):
    # Three overlapping discs with a plus on the top one. Center the symbol
    # in the shared text line so the same glyph also fits the round button.
    scale = 8
    image = Image.new("L", (24 * scale, 23 * scale))
    draw = ImageDraw.Draw(image)
    for y in (10, 5, 0):
        draw.rounded_rectangle((0, y * scale, image.width - 1, (y + 13) * scale - 1),
                               radius=6 * scale, fill=0, outline=255, width=2 * scale)
    cx, cy = image.width // 2, 13 * scale // 2
    for dx, dy in ((4 * scale, scale), (scale, 3 * scale)):
        draw.rectangle((cx - dx, cy - dy, cx + dx - 1, cy + dy - 1), fill=255)
    height = round(size * image.height / image.width)
    image = image.resize((size, height), Image.Resampling.LANCZOS)
    return image, 0, (sum(bounds) - height) // 2, size * 16


def generate_face(credit, name, size, face, bounds, fallback=None):
    top, descent = bounds
    ascent = -top
    chars = [ord(ch) for ch in face]
    bitmap = bytearray()
    glyphs = ["    {0},"]
    for image, x, y, advance in face.values():
        w, h = image.size if image is not None else (0, 0)
        glyphs.append(f"    {{.bitmap_index={len(bitmap)}, .adv_w={advance}, .box_w={w}, .box_h={h}, .ofs_x={x}, .ofs_y={-y-h}}},")
        if image is not None:
            pixels = [(p*15+127)//255 for p in image.getdata()]
            if len(pixels) % 2:
                pixels.append(0)
            bitmap.extend((a << 4) | b for a, b in zip(pixels[::2], pixels[1::2]))
    rows = ["    " + ", ".join(f"0x{b:02x}" for b in bitmap[i:i+16]) + "," for i in range(0, len(bitmap), 16)]
    code = [
        "// Generated by tools/generate_fonts.py; source/license in assets/fonts.",
        f"// {credit}, {size}px, 4bpp, {len(chars)} glyphs.",
        '#include "lvgl.h"',
        "static const uint8_t glyph_bitmap[] = {", *rows, "};",
        "static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {", *glyphs, "};",
        "static const uint16_t unicode_list[] = {" + ", ".join(str(cp-chars[0]) for cp in chars) + "};",
        "static const lv_font_fmt_txt_cmap_t cmaps[] = {{",
        f"    .range_start={chars[0]}, .range_length={chars[-1]-chars[0]+1}, .glyph_id_start=1,",
        f"    .unicode_list=unicode_list, .list_length={len(chars)}, .type=LV_FONT_FMT_TXT_CMAP_SPARSE_TINY",
        "}};",
        "static const lv_font_fmt_txt_dsc_t font_dsc = {",
        "    .glyph_bitmap=glyph_bitmap, .glyph_dsc=glyph_dsc, .cmaps=cmaps,",
        "    .cmap_num=1, .bpp=4, .bitmap_format=LV_FONT_FMT_TXT_PLAIN",
        "};",
        *([f"LV_FONT_DECLARE({fallback});"] if fallback else []),
        f"const lv_font_t {name} = {{",
        "    .get_glyph_dsc=lv_font_get_glyph_dsc_fmt_txt, .get_glyph_bitmap=lv_font_get_bitmap_fmt_txt,",
        f"    .line_height={ascent+descent}, .base_line={descent},",
        *([f"    .fallback=&{fallback},"] if fallback else []),
        "    .static_bitmap=1, .dsc=&font_dsc",
        "};", "",
    ]
    return "\n".join(code)


def generated_files():
    sizes = [size for size, _ in FONTS]
    reference = {size: original_face(SOURCES / "Metamorphous-Regular.ttf", size, chars)
                 for size, chars in FONTS}
    declarations = []
    rows = []
    cmake = ["# Generated by tools/generate_fonts.py.", "set(MTG_FONT_SOURCES",
             '    "${CMAKE_CURRENT_LIST_DIR}/font_faces.c"']
    for family, filename, subset, prefix in FAMILIES:
        # Use the checked-in upright defaults, including weight 400 for Crimson Pro.
        source = SOURCES / filename
        credit = "Metamorphous Regular" if prefix == "mtg_font" else f"{subset}, based on {family}"
        names = []
        for size, chars in FONTS:
            name = f"{prefix}_{size}"
            model = reference[size]
            face = model if prefix == "mtg_font" else matched_face(source, family, size, model)
            bounds = line_bounds(model)
            fallback = None
            if chars == TEXT_CHARS:
                # Store each icon bitmap once. All families have matching line
                # metrics, so LVGL can use the default face for this symbol.
                if prefix == "mtg_font":
                    face = {**face, "\ue000": counter_stack(size, bounds)}
                else:
                    fallback = f"mtg_font_{size}"
            yield f"{name}.c", generate_face(credit, name, size, face, bounds, fallback)
            declarations.append(f"LV_FONT_DECLARE({name});")
            cmake.append(f'    "${{CMAKE_CURRENT_LIST_DIR}}/{name}.c"')
            names.append("&" + name)
        key = "MTG_FONT_" + family.upper().replace(" ", "_")
        rows.extend([f'    [{key}] = {{"{family}", {{', "        " + ", ".join(names), "    }},"])
    yield "font_sources.cmake", "\n".join(cmake + [")", ""])
    yield "font_faces.inc", "\n".join([
        "// Generated by tools/generate_fonts.py.", *declarations, "",
        "static const unsigned sizes[] = {" + ", ".join(map(str, sizes)) + "};",
        "static const struct {",
        "    const char *source_name;",
        "    const lv_font_t *faces[sizeof(sizes) / sizeof(sizes[0])];",
        "} families[MTG_FONT_COUNT] = {", *rows, "};", "",
    ])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="verify generated files without writing")
    args = parser.parse_args()
    stale = []
    for name, text in generated_files():
        path = OUT / name
        data = text.encode()
        if path.exists() and path.read_bytes() == data:
            continue
        if args.check:
            stale.append(name)
        else:
            path.write_bytes(data)
    if stale:
        raise SystemExit("Regenerate tracker fonts: " + ", ".join(stale))


if __name__ == "__main__":
    main()
