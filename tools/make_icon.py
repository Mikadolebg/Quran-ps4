"""Draws pkg/sce_sys/icon0.png, the 512 x 512 tile of the home screen: an
open book on its stand (a rehal) over the app's background colours, and
its name.

    python tools/make_icon.py [FONT.ttf]

FONT defaults to Noto Sans Bold from the Windows fonts; the text is drawn
into the image, the font itself is not shipped.
"""
import os
import sys

from PIL import Image, ImageDraw, ImageFont

SIZE = 512
SCALE = 4  # drawn 4 times larger, then reduced: smooth edges
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "pkg", "sce_sys", "icon0.png")


def main():
    font_path = sys.argv[1] if len(sys.argv) > 1 else r"C:\Windows\Fonts\NotoSans-Bold.ttf"
    s = SIZE * SCALE
    img = Image.new("RGB", (s, s))
    top, bottom = (0x10, 0x1C, 0x38), (0x06, 0x0B, 0x18)
    px = img.load()
    for y in range(s):
        t = y / (s - 1)
        row = tuple(round(a + (b - a) * t) for a, b in zip(top, bottom))
        for x in range(s):
            px[x, y] = row
    d = ImageDraw.Draw(img)
    cx = s / 2

    def at(x, y):
        return (cx + x * s, y * s)

    # A soft disc of the accent colour behind the book.
    glow = (0x17, 0x33, 0x66)
    r = s * 0.30
    d.ellipse([cx - r, s * 0.40 - r, cx + r, s * 0.40 + r], fill=glow)
    # The stand: two bars crossing under the book.
    gold = (0xD4, 0xA6, 0x3A)
    d.line([at(-0.25, 0.47), at(0.19, 0.69)], fill=gold, width=int(s * 0.036))
    d.line([at(0.25, 0.47), at(-0.19, 0.69)], fill=gold, width=int(s * 0.036))
    # The cover, then the pages over it, each page higher at its outer edge.
    green = (0x1F, 0x7A, 0x5A)
    for side in (-1, 1):
        d.polygon([at(0, 0.315), at(side * 0.315, 0.255), at(side * 0.315, 0.525), at(0, 0.585)], fill=green)
        d.polygon([at(0, 0.30), at(side * 0.29, 0.245), at(side * 0.29, 0.505), at(0, 0.56)],
                  fill=(0xF6, 0xF1, 0xE4))
        # Lines of text, following the page's slant.
        for k in range(6):
            y0 = 0.325 + k * 0.034
            d.line([at(side * 0.045, y0), at(side * 0.245, y0 - 0.038)], fill=(0xB8, 0xA8, 0x86),
                   width=int(s * 0.007))
    d.line([at(0, 0.30), at(0, 0.56)], fill=(0xC9, 0xBC, 0x9E), width=int(s * 0.006))
    font = ImageFont.truetype(font_path, int(s * 0.115))
    text = "Quran"
    w = d.textlength(text, font=font)
    d.text(((s - w) / 2, int(s * 0.76)), text, font=font, fill=(0xF2, 0xF5, 0xFB))
    img.resize((SIZE, SIZE), Image.Resampling.LANCZOS).save(OUT, optimize=True)
    print(OUT)


if __name__ == "__main__":
    main()
