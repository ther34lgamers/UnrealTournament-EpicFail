#!/usr/bin/env python3
"""The Android launcher icon from the game's own application icon: the largest image of nerf.exe's icon group (48x48, 32-bit).

The icon is the game's artwork, so it is never committed: like the rest of the APK's game-derived assets it is generated from the
user's install into android/app/src/nab-res (gitignored; a res folder of the app, see android/app/build.gradle.kts).

  android_icon.py [--exe <install>/System/nerf.exe] [--out android/app/src/nab-res] [--preview out.png]

Writes mipmap-<density>/ic_launcher_foreground.png (the adaptive icon's foreground, 108 dp) and mipmap-<density>/ic_launcher.png
(legacy, 48 dp), and drawable-xhdpi/banner.png (Android TV's launcher banner, 320x180: the icon and the app's name). The adaptive icon itself (foreground + background colour) is android/app/src/main/res/mipmap-anydpi-v26/ic_launcher.xml.
"""
import argparse, io, os, struct, sys
from PIL import Image

GAME_FOLDER = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))   # this game's folder (the repository root in the flat release repo)
root = os.path.dirname(os.path.dirname(GAME_FOLDER)) if os.path.isfile(os.path.join(GAME_FOLDER, "..", "..", "tools", "uepkg.py")) else GAME_FOLDER   # shared tools, build, third_party
DENSITIES = {"mdpi": 1.0, "hdpi": 1.5, "xhdpi": 2.0, "xxhdpi": 3.0, "xxxhdpi": 4.0}
RT_ICON, RT_GROUP_ICON = 3, 14


def pe_resources(data):
    """{type: {name: bytes}} of a PE file's resources (first language of each)."""
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0": raise ValueError("not a PE file")
    nsec, optsize = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
    opt = pe + 24; magic = struct.unpack_from("<H", data, opt)[0]
    rsrc_rva = struct.unpack_from("<I", data, opt + (112 if magic == 0x20B else 96) + 2 * 8)[0]     # data directory 2: resources
    secs = [struct.unpack_from("<8sIIII", data, opt + optsize + 40 * i) for i in range(nsec)]
    def off(rva):
        for _, vsize, va, rawsize, raw in secs:
            if va <= rva < va + max(vsize, rawsize): return rva - va + raw
        raise ValueError(f"rva {rva:#x} outside the sections")
    base = off(rsrc_rva)
    def entries(d):
        named, ids = struct.unpack_from("<HH", data, base + d + 12)
        for i in range(named + ids):
            name, target = struct.unpack_from("<II", data, base + d + 16 + 8 * i)
            yield name & 0x7FFFFFFF if not name & 0x80000000 else ("str", name & 0x7FFFFFFF), target
    out = {}
    for t, tdir in entries(0):
        for n, ndir in entries(tdir & 0x7FFFFFFF):
            lang, leaf = next(entries(ndir & 0x7FFFFFFF))
            rva, size = struct.unpack_from("<II", data, base + leaf)
            out.setdefault(t, {})[n] = data[off(rva):off(rva) + size]
    return out


def largest_icon(exe):
    """The largest (then deepest) image of the exe's first icon group, as RGBA."""
    res = pe_resources(open(exe, "rb").read())
    group = res[RT_GROUP_ICON][sorted(res[RT_GROUP_ICON], key=str)[0]]
    _, _, count = struct.unpack_from("<HHH", group, 0)
    best = None
    for i in range(count):
        w, h, colors, _, planes, bits, size, iid = struct.unpack_from("<BBBBHHIH", group, 6 + 14 * i)
        key = ((w or 256) * (h or 256), bits)
        if best is None or key > best[0]: best = (key, w, h, colors, planes, bits, res[RT_ICON][iid])
    (_, bits), w, h, colors, planes, _, img = best
    ico = struct.pack("<HHH", 0, 1, 1) + struct.pack("<BBBBHHII", w, h, colors, 0, planes, bits, len(img), 22) + img   # a one-image .ico for Pillow
    im = Image.open(io.BytesIO(ico)); im.size = (w or 256, h or 256)
    return im.convert("RGBA"), bits


def scale(im, px):
    return im.resize((px, px), Image.LANCZOS)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    game = os.environ.get("NAB_GAME_DIR", os.path.expanduser("~/Games/Nerf Arena Blast"))
    ap.add_argument("--exe", default=os.path.join(game, "System", "nerf.exe"))
    ap.add_argument("--out", default=os.path.join(GAME_FOLDER, "android/app/src/nab-res"))
    ap.add_argument("--preview", help="also write a preview sheet (circle / rounded-square masks) to this PNG")
    a = ap.parse_args()
    if not os.path.exists(a.exe): sys.exit(f"MISSING {a.exe}: the launcher icon comes from the game's nerf.exe (set NAB_GAME_DIR or --exe)")
    icon, bits = largest_icon(a.exe)
    # Adaptive icon: 108 dp canvas, launchers show the middle 72 dp through their mask and keep a 66 dp circle always visible.
    # The icon (a round badge whose bolt reaches into the top-right corner) is scaled so every opaque pixel lies inside the 66 dp circle.
    alpha = icon.getchannel("A"); w, h = icon.size; cx, cy = (w - 1) / 2, (h - 1) / 2
    reach = max(((x - cx) ** 2 + (y - cy) ** 2) ** 0.5 for y in range(h) for x in range(w) if alpha.getpixel((x, y)) > 24) + 0.5
    frac = 33.0 / 108.0 / reach * w                                                        # icon side as a fraction of the 108 dp canvas
    for dens, f in DENSITIES.items():
        d = os.path.join(a.out, f"mipmap-{dens}"); os.makedirs(d, exist_ok=True)
        canvas = round(108 * f); side = round(canvas * frac)
        fg = Image.new("RGBA", (canvas, canvas), (0, 0, 0, 0)); fg.alpha_composite(scale(icon, side), ((canvas - side) // 2, (canvas - side) // 2))
        fg.save(os.path.join(d, "ic_launcher_foreground.png"))
        scale(icon, round(48 * f)).save(os.path.join(d, "ic_launcher.png"))
    sys.path.insert(0, os.path.join(root, "tools")); import android_banner; android_banner.banner(icon, a.out)
    print(f"launcher icon: {w}x{h} {bits}-bit image of {os.path.basename(a.exe)} -> {a.out} (badge {frac * 108:.0f} of 108 dp)")
    if a.preview:
        from PIL import ImageDraw
        bg = (0, 0, 0, 255); n = 432; fg = Image.open(os.path.join(a.out, "mipmap-xxxhdpi", "ic_launcher_foreground.png"))
        sheet = Image.new("RGBA", (3 * (n // 3 * 2) + 40, n // 3 * 2 + 20), (200, 200, 200, 255))
        for i, shape in enumerate(("circle", "squircle", "square")):
            full = Image.new("RGBA", (n, n), bg); full.alpha_composite(fg)
            m = Image.new("L", (n, n), 0); dr = ImageDraw.Draw(m); a0, a1 = n // 6, n - n // 6
            if shape == "circle": dr.ellipse((a0, a0, a1, a1), fill=255)
            elif shape == "squircle": dr.rounded_rectangle((a0, a0, a1, a1), radius=n // 10, fill=255)
            else: dr.rectangle((a0, a0, a1, a1), fill=255)
            full.putalpha(m); crop = full.crop((a0, a0, a1, a1))
            sheet.alpha_composite(crop, (10 + i * (crop.width + 10), 10))
        sheet.save(a.preview)


if __name__ == "__main__":
    main()
