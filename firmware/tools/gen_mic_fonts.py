#!/usr/bin/env python3
"""Regenerate the wireless-mic UI font subsets in assets/fonts/.

The character inventory is taken from the display string literals in main/
(using the same scanner as tools/check_glyphs.py, so logging text is excluded)
and written to assets/fonts/mic_font_symbols.txt for review. Printable ASCII is
always included. Requires lv_font_conv 1.5.2 and Alibaba PuHuiTi 3.0 fonts:

    LV_FONT_CONV=/path/to/lv_font_conv \\
    PUHUITI_REGULAR=/path/AlibabaPuHuiTi-3-55-Regular.ttf \\
    PUHUITI_MEDIUM=/path/AlibabaPuHuiTi-3-65-Medium.ttf \\
    python3 tools/gen_mic_fonts.py
"""

from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import check_glyphs  # noqa: E402

OUT = ROOT / "assets" / "fonts"
# Always-available punctuation that UI code may build at runtime.
EXTRA = "，。：·（）—…"


def inventory() -> str:
    chars: set[int] = set()
    for path in sorted((ROOT / "main").glob("*.[ch]")):
        for lit in check_glyphs.scan_source(path.read_text(encoding="utf-8")):
            chars.update(cp for cp in lit.codepoints if cp >= 0x80 and not 0xF000 <= cp <= 0xF8FF)
    chars.update(ord(c) for c in EXTRA)
    return "".join(chr(c) for c in sorted(chars))


def convert(tool: str, font: str, size: int, name: str, symbols: str | None, rng: str | None) -> None:
    cmd = [tool, "--font", font, "--size", str(size), "--bpp", "4", "--format", "lvgl",
           "--no-compress", "--lv-include", "lvgl.h",
           "--output", str(OUT / f"{name}.c")]  # symbol name = file stem
    if rng:
        cmd += ["--range", rng]
    if symbols:
        cmd += ["--symbols", symbols]
    subprocess.run(cmd, check=True)


def main() -> int:
    tool = os.environ.get("LV_FONT_CONV", "lv_font_conv")
    regular = os.environ["PUHUITI_REGULAR"]
    medium = os.environ["PUHUITI_MEDIUM"]
    symbols = inventory()
    (OUT / "mic_font_symbols.txt").write_text(symbols + "\n", encoding="utf-8")
    print(f"{len(symbols)} non-ASCII glyphs: {symbols}")
    convert(tool, regular, 16, "mic_font_16", symbols, "0x20-0x7E")
    convert(tool, medium, 24, "mic_font_24", symbols, "0x20-0x7E")
    # Large timer digits only.
    convert(tool, medium, 44, "mic_font_num", "0123456789:", None)
    return 0


if __name__ == "__main__":
    sys.exit(main())
