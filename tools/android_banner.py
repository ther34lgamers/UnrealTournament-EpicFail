#!/usr/bin/env python3
"""Android TV's launcher banner for the apps (drawable-xhdpi/banner.png, 320x180): the app's icon on black with its name beside it.

Called by each game's icon maker (tools/android_icon.py, tools/android_payload.py, tools/android_payload.py)
with the icon it took from the player's install, so the banner is game artwork too: written into the same git-ignored res folder, never committed.
The manifests name it (android:banner) beside the LEANBACK_LAUNCHER category: without both, Android TV's launcher does not list the app.
"""
import os
from PIL import Image


def app_name(res):
    """The app's name from its strings.xml (<game>/android/app/src/main/res, beside the generated res folder)."""
    import re
    p = os.path.join(res, "..", "main", "res", "values", "strings.xml")
    m = re.search(r'<string name="app_name">([^<]*)<', open(p, encoding="utf-8").read()) if os.path.exists(p) else None
    return m.group(1) if m else ""


def banner(icon, res, title=None):
    """Android TV's launcher banner (drawable-xhdpi/banner.png, 320x180): the icon on black with the app's name beside it."""
    from PIL import ImageDraw, ImageFont
    title = title if title is not None else app_name(res)
    W, H, side, pad = 320, 180, 96, 14
    im = Image.new("RGBA", (W, H), (0, 0, 0, 255)); im.alpha_composite(icon.resize((side, side), Image.LANCZOS), (pad, (H - side) // 2))
    dr = ImageDraw.Draw(im); x0 = pad * 2 + side; room = W - x0 - pad; words = title.split()
    def font(px):
        for f in ("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf", "DejaVuSans-Bold.ttf"):
            try: return ImageFont.truetype(f, px)
            except OSError: pass
        return ImageFont.load_default(px)
    for px in range(34, 11, -1):                      # the largest size at which the name fits in at most three lines
        f = font(px); lines = []
        for w in words:
            if lines and dr.textlength(lines[-1] + " " + w, font=f) <= room: lines[-1] += " " + w
            else: lines.append(w)
        if len(lines) <= 3 and all(dr.textlength(l, font=f) <= room for l in lines): break
    lh = round(px * 1.2); y = (H - lh * len(lines)) // 2
    for l in lines: dr.text((x0, y), l, font=f, fill=(255, 255, 255, 255)); y += lh
    d = os.path.join(res, "drawable-xhdpi"); os.makedirs(d, exist_ok=True); im.convert("RGB").save(os.path.join(d, "banner.png"))
