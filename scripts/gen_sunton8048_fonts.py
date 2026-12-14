#!/usr/bin/env python3
"""Regenerate the Sunton 8048 LVGL fonts from the Barlow TTFs.

Barlow ships proportional figures by default. The ``num`` fonts freeze its
``tnum`` substitutions into the character map, so readouts keep a fixed width
while they change. The ``text`` fonts keep the proportional figures.

Needs fontTools (``pip install fonttools``) and npx (runs lv_font_conv).
Run from the repository root: ``python3 scripts/gen_sunton8048_fonts.py``.
"""

import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from fontTools.ttLib import TTFont

ROOT = Path(__file__).resolve().parent.parent
FONT_DIR = ROOT / "src/display/ui/sunton8048/fonts"
SRC = FONT_DIR / "barlow"
LV_FONT_CONV = ["npx", "-y", "lv_font_conv@1.5.2"]

TEXT_RANGE = "0x20-0x7E,0xB0,0xB7,0x2014,0x2026,0x203A,0x2212"
# Large readouts only ever show digits, units and separators.
BIG_NUM_RANGE = "0x20,0x25,0x2B,0x2D-0x3A,0x43,0x61,0x62,0x67,0x6C,0x6D,0x72,0x73,0xB0,0xB7,0x2212"
CLOCK_RANGE = "0x20,0x2D,0x2E,0x30-0x3A,0x41,0x4D,0x50,0x61,0x6D,0x70"

REGULAR = "Barlow-Regular.ttf"
SEMIBOLD = "Barlow-SemiBold.ttf"

# name, source, size, tabular figures, glyph range
FONTS = [
    ("font_text_12", REGULAR, 12, False, TEXT_RANGE),
    ("font_text_14", REGULAR, 14, False, TEXT_RANGE),
    ("font_text_16", REGULAR, 16, False, TEXT_RANGE),
    ("font_text_16b", SEMIBOLD, 16, False, TEXT_RANGE),
    ("font_text_20b", SEMIBOLD, 20, False, TEXT_RANGE),
    ("font_text_22b", SEMIBOLD, 22, False, TEXT_RANGE),
    ("font_text_28b", SEMIBOLD, 28, False, TEXT_RANGE),
    ("font_text_30b", SEMIBOLD, 30, False, TEXT_RANGE),
    ("font_num_12", REGULAR, 12, True, TEXT_RANGE),
    ("font_num_14", REGULAR, 14, True, TEXT_RANGE),
    ("font_num_16", REGULAR, 16, True, TEXT_RANGE),
    ("font_num_20b", SEMIBOLD, 20, True, TEXT_RANGE),
    ("font_num_22b", SEMIBOLD, 22, True, TEXT_RANGE),
    ("font_num_28b", SEMIBOLD, 28, True, TEXT_RANGE),
    ("font_num_36", REGULAR, 36, True, BIG_NUM_RANGE),
    ("font_num_40b", SEMIBOLD, 40, True, BIG_NUM_RANGE),
    ("font_num_48", REGULAR, 48, True, BIG_NUM_RANGE),
    ("font_num_72", REGULAR, 72, True, BIG_NUM_RANGE),
    ("font_num_112", REGULAR, 112, True, CLOCK_RANGE),
]


def freeze_tnum(src: Path, dst: Path) -> None:
    font = TTFont(src)
    subst = {}
    gsub = font["GSUB"].table
    for rec in gsub.FeatureList.FeatureRecord:
        if rec.FeatureTag != "tnum":
            continue
        for idx in rec.Feature.LookupListIndex:
            for sub in gsub.LookupList.Lookup[idx].SubTable:
                mapping = getattr(sub, "mapping", None)
                if mapping:
                    subst.update(mapping)
    if not subst:
        sys.exit(f"{src.name}: no tnum substitutions found")
    for table in font["cmap"].tables:
        for code, glyph in list(table.cmap.items()):
            if glyph in subst:
                table.cmap[code] = subst[glyph]
    font.save(dst)


def main() -> None:
    tmp = Path(tempfile.mkdtemp())
    try:
        tabular = {}
        for name in (REGULAR, SEMIBOLD):
            tabular[name] = tmp / name.replace(".ttf", "-tnum.ttf")
            freeze_tnum(SRC / name, tabular[name])
        for name, source, size, tnum, glyphs in FONTS:
            font_path = tabular[source] if tnum else SRC / source
            out = FONT_DIR / f"{name}.c"
            subprocess.run(
                LV_FONT_CONV
                + ["--no-compress", "--format", "lvgl", "--bpp", "4", "--lv-include", "lvgl.h",
                   "--font", str(font_path), "--size", str(size),
                   "-r", glyphs, "-o", str(out)],
                check=True,
            )
            # Keep machine-specific temp paths out of the generated header.
            text = out.read_text().replace(str(font_path), f"{source}{' (tnum)' if tnum else ''}")
            text = text.replace(str(out), out.name)
            out.write_text(text)
            print(f"{name}: {out.stat().st_size} bytes")
    finally:
        shutil.rmtree(tmp)


if __name__ == "__main__":
    main()
