# Tracker typefaces

The tracker uses four bitmap sets under the SIL Open Font License 1.1. The source names in the chooser credit the original designs. The modified sets have their own names because Metamorphous and Monaspace reserve their font names. Keep each copyright notice and license with the corresponding fonts.

| Bitmap set | Source design | License |
| --- | --- | --- |
| Tracker Classic | [Metamorphous Regular](https://github.com/google/fonts/tree/main/ofl/metamorphous) | [Sorkin Type Co](OFL-Metamorphous.txt) |
| Tracker Book | [Crimson Pro](https://github.com/google/fonts/tree/main/ofl/crimsonpro), upright variable font at its default weight of 400 | [Crimson Pro Project Authors](OFL-CrimsonPro.txt) |
| Tracker Code | [Monaspace Krypton Regular](https://github.com/githubnext/monaspace/releases/tag/v1.400), static OpenType release 1.400 | [GitHub](OFL-MonaspaceKrypton.txt) |
| Tracker Typewriter | [Monospace Regular](https://www.1001fonts.com/monospace-font.html), version 001.000 | [George Williams](OFL-Monospace.txt) |

George Williams publishes the [original Monospace design and license grant](https://fontforge.org/archive/sfds/). The checked-in TrueType file is the input to the generator. The firmware uses this specific design wherever the source label reads “Monospace”.

## Regeneration

The size numbers refer to the original Metamorphous layout. The generator matches the other faces to its line boxes, digit heights and slash height so switching fonts keeps the same space for stats. It adjusts letter proportions separately for each design, reinforces fine Monospace strokes for the display, and keeps both monospaced families at a fixed pitch. A label can still shrink when a wider string needs more room.

Normal firmware and host builds compile the checked-in files under [main/fonts](../../main/fonts/). To regenerate them, run the following commands from the project root with Python, Pillow 11.1.0 and FreeType 2.13.3. Other rasterizer versions may change individual pixels.

```sh
python3 tools/generate_fonts.py
python3 tools/generate_fonts.py --check
```

Use `--check` alone to verify a clean checkout without writing files. The generator reads [the family list](../../tools/font_sources.py), produces the lookup table and shared CMake source list, and preserves the original default symbols. It rasterizes each glyph at four bits per pixel and normalizes digit heights and advances within each face. Text sizes contain printable ASCII and ×. The 88, 136 and 192 px faces contain digits, +, -, / and ×. The host test `mtg_font_test` checks every supported glyph and the fallback rules.

The counter stack uses the private character U+E000. The generator draws it at each text size in Tracker Classic. The other three families use that same bitmap through LVGL font fallback, so the symbol stays consistent with the counter button.

## Distribution

The [publisher](../../tools/distribution.py) includes all four original notices and license texts with the public installer and release. Keep the same notices with separately distributed firmware. See the [installer guide](../../docs/browser-installer.md#github-pages) for the public distribution layout.
