#!/usr/bin/env python3
"""Make installer/icon.ico (setup + shortcut icon) from installer/icon.jpg.

Crops to the hat and chips so the picture still reads at 16 px, then writes
one .ico holding 16, 24, 32, 48, 64, 128 and 256 px images.

Usage: python installer/make_icon.py   (needs Pillow)
"""
from pathlib import Path

from PIL import Image

HERE = Path(__file__).resolve().parent
SIZES = [16, 24, 32, 48, 64, 128, 256]


def main() -> None:
    src = Image.open(HERE / "icon.jpg").convert("RGB")
    w, h = src.size
    side = int(min(w, h) * 0.70)          # the hat, money and chips; less felt
    cx, cy = int(w * 0.50), int(h * 0.47)
    left = max(0, min(w - side, cx - side // 2))
    top = max(0, min(h - side, cy - side // 2))
    square = src.crop((left, top, left + side, top + side)).resize((256, 256), Image.LANCZOS)
    square.save(HERE / "icon.ico", sizes=[(s, s) for s in SIZES])
    print(f"wrote {HERE / 'icon.ico'} ({', '.join(map(str, SIZES))} px)")


if __name__ == "__main__":
    main()
