#!/usr/bin/env python3
"""The Linux packages' icon: plain letters on a dark tile, drawn here. Not the game's icon: the packages hold no game art.
   python3 -I tools/make_icon.py <out.png> [size=256]"""
import sys
from PIL import Image, ImageDraw, ImageFont


def font(size):
    for f in ("DejaVuSans-Bold.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "LiberationSans-Bold.ttf"):
        try:
            return ImageFont.truetype(f, size)
        except OSError:
            pass
    return ImageFont.load_default(size)


def main():
    out = sys.argv[1]; n = int(sys.argv[2]) if len(sys.argv) > 2 else 256
    s = 4; w = n * s                                       # drawn 4x and reduced: smooth edges
    im = Image.new("RGBA", (w, w), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    d.rounded_rectangle((w * 0.04, w * 0.04, w * 0.96, w * 0.96), radius=w * 0.16, fill=(24, 26, 32, 255), outline=(214, 150, 40, 255), width=int(w * 0.03))
    d.text((w / 2, w * 0.43), "UT", font=font(int(w * 0.44)), fill=(236, 176, 56, 255), anchor="mm")
    d.text((w / 2, w * 0.76), "469e", font=font(int(w * 0.15)), fill=(200, 204, 212, 255), anchor="mm")
    im.resize((n, n), Image.LANCZOS).save(out)


if __name__ == "__main__":
    main()
