#!/usr/bin/env python3
"""Material maps for NAB RePumped's materials layer: material class, normal map and reflectivity, derived from a diffuse texture.

  material_maps.py classify <tex.pcx|png>...                 print the class and the features it is based on
  material_maps.py preview  <tex.pcx|png> <out.png> [--zoom N] shaded preview (diffuse | relief + reflections, light from 4 sides)

Library use (tools/gen_materials.py):  m = classify(img, group);  nx, ny = normal_field(img, m);  bcn.normal_mips(nx, ny)

Classes (decided from the diffuse colours and texture statistics, see classify()):
  fabric   bright, saturated colours with a subtle pattern (PM-Amateur's blue/yellow/red/purple walls and floors, Luna's padded
           purple panels): tightly woven upholstery. Gentle relief that follows the printed pattern, a faint soft sheen tinted by
           the fabric colour.
  metal    grey/silver/black without a stone grain: crisp seams and panel lines, flat areas kept clean, strong tinted highlights.
  stone    grey or brownish with a rough grain (rock, brick, concrete, moon surface): strong relief, highlights that follow how
           smooth the stone is (polished = sharper and brighter, rough = faint).
  plastic  white-ish and smooth (fiberglass/plastic panels): soft relief on the design lines only, clean white highlights.
  graphic  flat-fill art with hard edges (logos, emblems, painted signs): relief along the design's contours, contour-smoothed at
           the upsampled resolution so the source's texel staircase becomes clean curves; a printed-decal gloss.
  painted  everything else (coloured, textured): moderate relief, mild highlights.
Unreal adds marble, rock, ground, wood, glass and organic (see PRESETS); its textures are identified from a hand-made list with a
feature-based fallback (tools/gen_materials.py), not by classify().
Reflectivity travels as three numbers per texture (strength, gloss exponent, metal tint); NabMaterials.txt carries them and the
NabCompat native writes them into the normal map's Specular / Diffuse / Alpha properties, which the patched XOpenGLDrv reads.
"""
import argparse, os, re, sys
from dataclasses import dataclass, field
import numpy as np
from PIL import Image
from scipy import ndimage as nd

LUMA = np.array([0.299, 0.587, 0.114], np.float32)


@dataclass
class Material:
    kind: str
    strength: float          # slope scale of the height field (per source texel)
    blur: float              # height-field smoothing, source texels
    deadzone: float          # slopes below this are dropped (texture mottle), Sobel units at source scale
    tilt_cap: float          # soft cap on the tilt (tanh)
    spec: float              # reflection strength
    gloss: float             # highlight exponent (sharpness)
    metal: float             # 0 = white highlights (dielectric), 1 = highlights tinted by the surface colour
    dejag: bool = False      # graphic: contour-smooth the height field
    macro: float = 0.0       # stone: weight of a coarse (blurred) height component (chunky stones, not just grain)
    mortar: bool = False     # light mortar: the thin bright joints between stones or bricks are grooves, not ridges (mortar_height)
    feats: dict = field(default_factory=dict)


def rgb(img):
    return np.asarray(img.convert("RGB"), np.float32) / 255.0


def features(img):
    a = rgb(img); L = a @ LUMA
    small = img.convert("RGB").resize((min(64, img.width), min(64, img.height)))
    hsv = np.asarray(small.convert("HSV"), np.float32) / 255.0
    full = np.asarray(img.convert("RGB").convert("HSV"), np.float32) / 255.0
    g = np.maximum(np.abs(np.roll(L, -1, 1) - L), np.abs(np.roll(L, -1, 0) - L))
    cg = np.maximum(np.abs(np.roll(a, -1, 1) - a).max(2), np.abs(np.roll(a, -1, 0) - a).max(2))
    hp = L - nd.gaussian_filter(L, 1.2, mode="wrap")
    return {"sat": float(np.median(hsv[..., 1])), "val": float(np.median(hsv[..., 2])),
            "flat": float(np.mean(g < 0.012)),             # share of texels with (almost) no change to the neighbours: flat-fill art
            "edge": float(np.percentile(cg, 95)),           # strength of the strongest colour edges
            "edges": float(np.mean(cg > 0.25)),             # share of texels on a strong colour edge (mortar grids, tile seams)
            "white": float(np.mean((full[..., 2] > 0.70) & (full[..., 1] < 0.20))),   # share of near-white texels
            "rough": float(np.median(np.abs(hp)))}         # fine grain (median, so a few strong edges do not count)


PRESETS = {      #          strength blur deadzone tilt_cap spec gloss metal  extras
    "graphic": lambda: Material("graphic", 2.0, 0.0, 0.0, 0.45, 0.25, 32, 0.1, dejag=True),
    "fabric":  lambda: Material("fabric", 1.1, 0.6, 0.0, 0.22, 0.05, 6, 0.6),
    "plastic": lambda: Material("plastic", 1.4, 1.2, 0.035, 0.40, 0.60, 48, 0.0),
    "stone":   lambda: Material("stone", 3.0, 0.7, 0.0, 0.70, 0.20, 24, 0.0, macro=0.5),
    "metal":   lambda: Material("metal", 2.4, 1.0, 0.03, 0.50, 0.90, 40, 0.85),
    "painted": lambda: Material("painted", 2.0, 1.0, 0.02, 0.50, 0.15, 24, 0.2),
    # Unreal (tools/gen_materials.py): classes its textures needed beyond NAB's
    "marble":  lambda: Material("marble", 1.2, 1.0, 0.03, 0.30, 0.55, 48, 0.0),             # polished stone: low relief, sharp highlights
    "rock":    lambda: Material("rock", 2.4, 0.7, 0.0, 0.55, 0.10, 12, 0.0, macro=0.4),       # natural rock faces: chunky relief, dull
    "ground":  lambda: Material("ground", 2.2, 0.8, 0.0, 0.55, 0.04, 8, 0.0, macro=0.4),      # dirt, grass, mud: relief, almost no sheen
    "wood":    lambda: Material("wood", 2.0, 0.8, 0.015, 0.45, 0.14, 16, 0.15),              # planks and carvings: grain relief, soft sheen
    "glass":   lambda: Material("glass", 0.6, 1.5, 0.04, 0.20, 0.85, 80, 0.0),               # glass, crystal, ice: nearly flat, very glossy
    "organic": lambda: Material("organic", 2.0, 1.2, 0.0, 0.50, 0.40, 20, 0.35),             # slime, alien flesh: soft relief, wet sheen
    "hide":    lambda: Material("hide", 1.6, 1.0, 0.0, 0.40, 0.18, 14, 0.2),                 # mesh skins: creature hide, scales, leather, worn armour
    "plant":   lambda: Material("plant", 1.4, 0.8, 0.0, 0.40, 0.10, 12, 0.3),                # mesh skins: leaves, bark, stems
}
# The fabric weave (fine over-under bumps) was dropped: at grazing angles, with anisotropic filtering keeping the fine mips, it
# turned into moire streaks across PM-Amateur's floors.


def preset(kind):
    return PRESETS[kind]()


NAME_HINTS = [      # texture/group names that say what the surface is (checked after the logo test, before the colour statistics)
    (re.compile(r"(?i)gold|brass|bronze|copper|chrome|steel|(?<!env)iron|metal|silver|(?<![ct])rust"), "metal"),
    (re.compile(r"(?i)stone|rock(?!et)|brick|marble|granite|concrete|cobble|cliff|boulder"), "stone"),
    (re.compile(r"(?i)carpet|fabric|cloth|velvet|cushion|uphol"), "fabric"),
]


def classify(img, group="", name=""):
    f = features(img); sat, val, flat, edge, rough = f["sat"], f["val"], f["flat"], f["edge"], f["rough"]
    grain = rough > 0.017 and flat < 0.25                   # stone-like grain all over
    hint = next((k for rx, k in NAME_HINTS if rx.search(name) or rx.search(group)), None)
    if flat > 0.50 and edge > 0.08: m = preset("graphic")
    elif hint == "stone" and sat > 0.45 and not grain: m = preset("painted")      # painted toy bricks: relief, mild highlights
    elif hint: m = preset(hint)
    elif sat > 0.38 and val > 0.35 and rough < 0.032 and f["edges"] < 0.08: m = preset("fabric")
    elif sat < 0.25 and (val > 0.62 or f["white"] > 0.12) and not grain: m = preset("plastic")    # white-ish panels (Luna's hi_lite)
    elif grain and sat < 0.45: m = preset("stone")
    elif sat < 0.25: m = preset("metal")
    else: m = preset("painted")
    if m.kind == "stone":
        smooth = float(np.clip(1.0 - (rough - 0.017) / 0.04, 0.0, 1.0))      # polished stone: brighter, sharper highlights
        m.spec, m.gloss = 0.08 + 0.40 * smooth, 12 + 32 * smooth
    m.feats = f
    return m


def _wrap_resize(h, up):
    """Upsample a tiling height field (bicubic, wrap-aware)."""
    pad = 8; a = np.pad(h, pad, mode="wrap"); H, W = h.shape
    big = np.asarray(Image.fromarray(a.astype(np.float32), "F").resize((a.shape[1] * up, a.shape[0] * up), Image.BICUBIC))
    return big[pad * up:(pad + H) * up, pad * up:(pad + W) * up]


def dejag(h, up, lo_contrast=0.02, hi_contrast=0.08, base=None):
    """Contour smoothing at the upsampled resolution: blur away the texel staircase, then re-sharpen each edge around its local
    mid level (a steep sigmoid between the local min and max), so the edge is crisp again but follows a smooth curve. Only where
    the local contrast exceeds lo_contrast (fully from hi_contrast); elsewhere `base` (default: the blurred field) is kept, so a
    textured surface keeps its grain and only its strong design edges (logos, emblems, outlines) are cleaned up."""
    hb = nd.gaussian_filter(h, 0.85 * up, mode="wrap")
    r = int(round(1.5 * up)) * 2 + 1
    lo = nd.minimum_filter(hb, r, mode="wrap"); hi = nd.maximum_filter(hb, r, mode="wrap")
    rng = hi - lo; mid = (hi + lo) * 0.5
    k = 3.0
    s = mid + rng * 0.5 * np.tanh((hb - mid) / (rng + 1e-6) * 2 * k) / np.tanh(k)
    w = np.clip((rng - lo_contrast) / (hi_contrast - lo_contrast), 0.0, 1.0)
    return (hb if base is None else base) * (1 - w) + s * w


def mortar_height(L):
    """Height for stonework with light mortar. Brightness as height (normal_field) makes light joints ridges; here the thin bright
    structure (white top-hat: brighter than an opening a joint is narrower than) is taken off twice, so the joints become grooves while
    the stone faces (the opening) keep their own relief. Opening size: 5 texels, 7 above 128 (joints are 1-3 texels wide)."""
    k = 5 if max(L.shape) <= 128 else 7
    return L - 2.0 * (L - nd.grey_opening(L, size=(k, k), mode="wrap"))


def normal_field(img, m, up=2):
    """Float tilt arrays (nx, ny) at `up` x the texture's resolution for material m (flat = 0, 0)."""
    a = rgb(img); L = a @ LUMA
    if m.mortar: L = mortar_height(L)
    if m.dejag:
        h = dejag(_wrap_resize(L, up), up)
    else:
        h = _wrap_resize(L, up)
        if m.blur > 0: h = nd.gaussian_filter(h, m.blur * up, mode="wrap")
        if m.macro > 0: h = h + m.macro * nd.gaussian_filter(h, 3.0 * up, mode="wrap")
        if m.kind not in ("stone", "rock", "ground"): h = dejag(_wrap_resize(L, up), up, 0.15, 0.30, base=h)     # strong design edges (a logo on fabric, an emblem on metal): smooth contours
    k = 1.0 / up                                              # Sobel on the upsampled field, in source-texel units
    dx = (nd.correlate1d(h, [1, 0, -1], 1, mode="wrap")); dx = nd.correlate1d(dx, [1, 2, 1], 0, mode="wrap") * up
    dy = (nd.correlate1d(h, [1, 0, -1], 0, mode="wrap")); dy = nd.correlate1d(dy, [1, 2, 1], 1, mode="wrap") * up
    if m.deadzone > 0:
        mag = np.sqrt(dx * dx + dy * dy) + 1e-9
        f = np.maximum(mag - m.deadzone, 0) / mag; dx, dy = dx * f, dy * f
    nx, ny = dx * m.strength * 0.25 * k, dy * m.strength * 0.25 * k
    if m.tilt_cap > 0:
        t = np.sqrt(nx * nx + ny * ny) + 1e-9
        f = np.tanh(t / m.tilt_cap) * m.tilt_cap / t; nx, ny = nx * f, ny * f
    nx[np.abs(nx) < 0.004] = 0; ny[np.abs(ny) < 0.004] = 0     # sub-degree noise -> exactly flat
    return nx.astype(np.float32), ny.astype(np.float32)


def wants_hd(m, img):
    """Textures whose design edges get a contour-smoothed 2x copy of the diffuse: flat-fill logos and emblems (class graphic). Shaded or
    painted art is left alone: hd_diffuse() would posterise its soft shading."""
    return img.width * img.height <= 256 * 256 and m.kind == "graphic" and img.mode == "P"


def hd_diffuse(img, up=2):
    """2x copy of a palettised texture with clean design edges, in the SAME palette (so it can serve as the texture's high-resolution
    mip set). Along strong edges each 2x texel decides, from a smoothed field, which side of the edge it lies on, and takes the most
    extreme colour on that side among its 3x3 source neighbours (so the two region colours, never the source's anti-alias texels):
    the 2x texels draw a smooth contour and texture filtering anti-aliases it. Thin lines keep their own colour. Everywhere else it
    is a plain nearest-neighbour copy, so flat colours, printed patterns, grain and the mask colour (index 0) stay as authored."""
    idx = np.asarray(img.convert("P") if img.mode != "P" else img)
    pal = np.array(img.getpalette()[:768] + [0] * max(0, 768 - len(img.getpalette()))).reshape(-1, 3).astype(np.float32) / 255.0
    H, W = idx.shape
    src = pal[idx]
    near = np.kron(idx, np.ones((up, up), np.uint8))
    yy, xx = np.mgrid[0:H * up, 0:W * up]; sy, sx = yy // up, xx // up
    r = int(round(1.5 * up)) * 2 + 1
    rng = np.zeros((3, H * up, W * up), np.float32); side = np.zeros((3, H * up, W * up), np.float32)
    for c in range(3):
        sharp = src[..., c][sy, sx]
        hb = nd.gaussian_filter(_wrap_resize(src[..., c], up), 0.75 * up, mode="wrap")
        rng[c] = nd.maximum_filter(sharp, r, mode="wrap") - nd.minimum_filter(sharp, r, mode="wrap")
        side[c] = np.sign(hb - (nd.maximum_filter(hb, r, mode="wrap") + nd.minimum_filter(hb, r, mode="wrap")) * 0.5)
    dom = rng.argmax(0)                                         # the channel that carries the edge
    sgn = np.take_along_axis(side, dom[None], 0)[0]; edge = np.take_along_axis(rng, dom[None], 0)[0] > 0.40
    best = near.copy(); bestv = np.full(near.shape, -np.inf, np.float32)
    for dy, dx in [(0, 0)] + [(dy, dx) for dy in (-1, 0, 1) for dx in (-1, 0, 1) if dy or dx]:     # own texel first: wins ties
        ci = idx[(sy + dy) % H, (sx + dx) % W]
        v = np.take_along_axis(pal[ci], dom[..., None], 2)[..., 0] * sgn
        m = v > bestv + 1e-6; best = np.where(m, ci, best); bestv = np.where(m, v, bestv)
    out = np.where(edge, best, near).astype(np.uint8)
    im = Image.fromarray(out, "P"); im.putpalette(img.getpalette())
    return im


def shade(base, nx, ny, m, light, view=(0.0, 0.0, 1.0), bump=1.5, spec_scale=1.0):
    """The shader's model (patched XOpenGLDrv, one light): base * clamp(1 + bump*(N.L - Nflat.L), 0.4, 1.6) + reflection."""
    n = np.stack([nx, ny, np.sqrt(np.maximum(1 - nx * nx - ny * ny, 0))], -1)
    l = np.array(light, np.float32); l /= np.linalg.norm(l); v = np.array(view, np.float32); v /= np.linalg.norm(v)
    diff = np.maximum((n * l).sum(-1), 0)
    out = base * np.clip(1 + bump * (diff - max(l[2], 0)), 0.4, 1.6)[..., None]
    hv = (l + v); hv /= np.linalg.norm(hv)
    sp = m.spec * spec_scale * np.power(np.maximum((n * hv).sum(-1), 0), m.gloss) * diff
    lum = (base @ LUMA)[..., None]
    tint = (1 - m.metal) + m.metal * base / np.maximum(base.max(-1, keepdims=True), 0.05)
    mask = (1 - m.metal) * np.clip(0.35 + 1.3 * lum, 0, 1.2) + m.metal
    return np.clip(out + sp[..., None] * tint * mask, 0, 1)


def preview(img, out, zoom=3, m=None):
    m = m or classify(img); nx, ny = normal_field(img, m)
    H, W = nx.shape
    base = np.asarray(img.convert("RGB").resize((W, H), Image.BILINEAR), np.float32) / 255.0
    tiles = [base]
    for lx, ly in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
        tiles.append(shade(base, nx, ny, m, (lx, ly, 0.9), view=(lx * 0.3, ly * 0.3, 1.0)))
    nrm = np.stack([nx * 0.5 + 0.5, ny * 0.5 + 0.5, np.ones_like(nx)], -1); tiles.append(nrm)
    row = np.concatenate([np.pad(t, ((0, 0), (0, 4), (0, 0))) for t in tiles], 1)
    im = Image.fromarray((row * 255 + 0.5).astype(np.uint8))
    if zoom != 1: im = im.resize((im.width * zoom // 2, im.height * zoom // 2), Image.BILINEAR)
    im.save(out)
    return m


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("classify"); c.add_argument("files", nargs="+")
    p = sub.add_parser("preview"); p.add_argument("src"); p.add_argument("out"); p.add_argument("--zoom", type=int, default=2)
    a = ap.parse_args()
    if a.cmd == "classify":
        for f in a.files:
            m = classify(Image.open(f)); print(f"{m.kind:8} " + " ".join(f"{k} {v:.3f}" for k, v in m.feats.items()) + f"  {os.path.basename(f)}")
    else:
        m = preview(Image.open(a.src), a.out, a.zoom); print(m.kind, m.feats)


if __name__ == "__main__":
    main()
