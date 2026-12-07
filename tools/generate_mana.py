"""Bake the five monochrome symbols into flash. Requires Python GI and librsvg."""
from pathlib import Path

import gi

gi.require_version("Rsvg", "2.0")
from gi.repository import Rsvg

root = Path(__file__).resolve().parents[1]
strip = Rsvg.Handle.new_from_file(str(root / "assets/mana.svg")).get_pixbuf()
size = strip.get_height()
assert strip.get_width() == 5 * size
pixels = strip.get_pixels()
rows = ["// Generated from assets/mana.svg by tools/generate_mana.py.",
        f"enum {{ MANA_SIZE = {size}, MANA_COUNT = 5 }};",
        "static const uint8_t mana_alpha[MANA_COUNT][MANA_SIZE * MANA_SIZE] = {"]
for i in range(5):
    rows.append("    {")
    for y in range(size):
        start = y * strip.get_rowstride() + i * size * strip.get_n_channels()
        values = pixels[start:start + size * strip.get_n_channels():strip.get_n_channels()]
        for x in range(0, size, 24):
            rows.append("        " + ",".join(map(str, values[x:x + 24])) + ",")
    rows.append("    },")
(root / "main/mana.inc").write_text("\n".join(rows + ["};", ""]))
