#!/usr/bin/env python3
"""Make the setup wizard's bitmaps from the two source pictures.

Inno Setup's modern wizard shows a tall image on the welcome / finish pages
(WizardImageFile) and a small one in the top-right corner of the other pages
(WizardSmallImageFile). It picks the file closest to the screen's DPI from a
list, so each picture is written at the 100%..250% sizes as 24-bit BMP.

Usage: python installer/make_wizard_images.py   (needs Pillow)
"""
from pathlib import Path

from PIL import Image

HERE = Path(__file__).resolve().parent
OUT = HERE / "images"

# (width, height) per DPI step, 100% to 250%.
LARGE = [(164, 314), (192, 386), (246, 459), (273, 556), (328, 604), (355, 700), (410, 797)]
SMALL = [(55, 55), (64, 68), (83, 80), (92, 97), (110, 106), (119, 123), (138, 140)]


def crop_to(img: Image.Image, w: int, h: int, fx: float, fy: float, zoom: float = 1.0) -> Image.Image:
    """Crop img to the w:h aspect around the focus point (fx, fy), then resize."""
    sw, sh = img.size
    sw_z, sh_z = sw / zoom, sh / zoom
    if sw_z / sh_z > w / h:
        ch, cw = sh_z, sh_z * w / h
    else:
        cw, ch = sw_z, sw_z * h / w
    left = min(max(fx * sw - cw / 2, 0), sw - cw)
    top = min(max(fy * sh - ch / 2, 0), sh - ch)
    box = (round(left), round(top), round(left + cw), round(top + ch))
    return img.crop(box).resize((w, h), Image.LANCZOS)


def main() -> None:
    OUT.mkdir(exist_ok=True)
    side = Image.open(HERE / "sidepanel.jpg").convert("RGB")
    corner = Image.open(HERE / "cornerimage.jpg").convert("RGB")
    for i, (w, h) in enumerate(LARGE):
        # keep the man, the lamp and the car in frame (they sit just below centre)
        crop_to(side, w, h, 0.5, 0.56).save(OUT / f"wizard_{100 + 25 * i}.bmp")
    for i, (w, h) in enumerate(SMALL):
        # trim the dark margin so the hat stays readable at 55 px
        crop_to(corner, w, h, 0.48, 0.47, zoom=1.3).save(OUT / f"wizard_small_{100 + 25 * i}.bmp")
    print(f"wrote {len(LARGE) + len(SMALL)} bitmaps to {OUT}")


if __name__ == "__main__":
    main()
