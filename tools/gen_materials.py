#!/usr/bin/env python3
"""Unreal Tournament HD packs: materials (normal maps and reflection values) for the level textures and the mesh skins, the HD mesh
skins put into the game's script packages, and each texture's normal map named in the texture itself. docs/HD_TEXTURES.md.

  gen_materials.py seed     [--nab FILE]       ut-materials.txt from Unreal Gold's list, NAB-HD's classes and the player-skin rule
                                               (the lines after its "by eye" marker are kept)
  gen_materials.py classes  [--only PART]      every texture that is looked at: class, how it was found, where its picture comes from
  gen_materials.py sheets   OUTDIR [--only PART] [--mesh] [--unlisted]    contact sheets for identifying by eye
  gen_materials.py train                       features of the listed level textures -> ut-features.json (the fallback's table)
  gen_materials.py generate [--only PART] [--jobs N]     NabNrm_<P>.u in <out>/nrm1024 and <out>/nrm512, <out>/materials.json
  gen_materials.py skins                       Botpack.u, UnrealShare.u, UnrealI.u with the HD skins and their normal maps -> <out>/skins
  gen_materials.py bake                        the level packages of pack4096/2048/1024 and the game's own uncovered packages with
                                               each texture's BumpMap -> <out>/baked<N>, <out>/bakedstock
  gen_materials.py pack                        <out>/HDTextures-4096, -2048, -1024: links to all of the above (the HD skin packages in Skins/)
  gen_materials.py check                       every package of the three folders read back; counts
  --stock (generate, bake, pack, check; no --hd or --skins): the game's own textures instead of an HD set: normal maps for the level textures its maps use,
          BumpMaps in copies of their packages -> <out>/HDTextures-stock (no HD mesh skins: they come with the HD set)
  common: --run DIR (the 469e runtime, default build/ut/run469e), --hd DIR (the HD set's Textures), --skins DIR (the HD skins'
          Textures), --out DIR (default build/ut/hd)

Why the normal map is named in the texture (its BumpMap property, an import of NabNrm_<P>.<Group>.<Name>): stock UT has no native
module of ours and 469's UnrealScript cannot walk the loaded textures, so nothing at run time could give a texture its map. The
renderers read Texture.BumpMap: NabGpuDrv and the patched XOpenGLDrv shade maps from a NabNrm package as materials
(src/native/common/NabMaterials.h: the map's Specular = reflection strength, Diffuse * 16 = gloss, 1 - Alpha = metal), stock
XOpenGLDrv reads the same map's red/green/blue as a bump map.

Sources of a normal map: the HD picture where there is one (the HD set's level textures, the HD skins), in two bands as Unreal
Gold's hd_materials.py: the relief the preset gives the picture at the original's size, and the larger picture's own detail on top,
both held to the tilt the preset gives the original. Side: 4 x the original's, at most 1024 (set nrm1024, for the 4096 and 2048
packs); nrm512 is the same chain without its first level. Textures without an HD picture: the original, as DS9's generator.
Mesh skins are never scaled: the HD skins go in as they are; only their normal maps are held to 1024 / 512.

Identification: src/materials/ut-materials.txt (`seed`: Unreal Gold's by-eye list for the packages UT shares with it,
NAB-HD's by-eye classes for the UT packages NAB's maps use, player skins by their part number; mesh skins by eye). A level texture
it does not list: no map for masked textures and for packages and groups that are not lit surfaces (skies, effects, lights), a
class from the name where it says one, else the 9 nearest listed textures vote (17 statistics, ut-features.json from `train`).
Mesh skins only ever from the list.

Everything made here holds other people's art or the game's: under build/ only, never committed or published.
"""
import argparse, collections, concurrent.futures, hashlib, json, os, re, struct, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__)); GAME_FOLDER = os.path.dirname(HERE); root = os.path.dirname(os.path.dirname(GAME_FOLDER))
sys.path.insert(0, os.path.join(root, "tools")); sys.path.insert(0, HERE)
import uepkg, hd_cap, ut_pkg
from hd_cap import ci

LIST = os.path.join(GAME_FOLDER, "src/materials/ut-materials.txt")
FEATURES = os.path.join(GAME_FOLDER, "src/materials/ut-features.json")
UGOLD_LIST = os.path.join(root, "src/materials/ugold-materials.txt")
EYE_MARK = "# --- by eye"
CLASSES = ["stone", "marble", "rock", "ground", "wood", "metal", "glass", "fabric", "organic", "hide", "plant", "graphic", "painted", "plastic", "skin", "none"]
# packages and groups that are not lit surfaces: skies, effects, liquids, fire, fonts, menus, palettes, detail textures
EXCLUDE_PKG = re.compile(r"(?i)fx\d*$|sky|effects|fluid|liquid|fonts?$|credits|palettes|^render$|^detail$|fire|warp|shaneday|^logo$|menugr|^ladr|^faces$|scripted|rotatingu|^of1$|^chaostex")
EXCLUDE_GROUP = re.compile(r"(?i)^(.*lights?|lites?|lamps?|fx|effects?|sky.*|flares?|glows?|hud|icons?|.*fonts?|smoke|coronas?|lensflares?)$")
LIGHT_NAME = re.compile(r"(?i)(^|[_\d])(lite|light|lamp|glow|neon)|(lite|light|lamp|glow|neon)([_\d]|$)")
NAME_HINTS = [(re.compile(r"(?i)wood|plank|crate|timber"), "wood"), (re.compile(r"(?i)gold|brass|bronze|copper|chrome|steel|(?<!env)iron|metal|silver|(?<![ct])rust|girder|pipe"), "metal"),
              (re.compile(r"(?i)stone|rock(?!et)|brick|granite|concrete|cobble|cliff|boulder"), "stone"), (re.compile(r"(?i)marble"), "marble"),
              (re.compile(r"(?i)carpet|fabric|cloth|velvet|cushion|uphol"), "fabric")]
SKIN_PKG = re.compile(r"(?i)^(.*skins|gothfem|dacomafem)$")              # the HD set's packages of player and creature skins (hd-build.sh never cuts them)
SCRIPT_PKGS = ("Botpack", "UnrealShare", "UnrealI")                       # where the weapon, pickup, decoration and creature skins are
HD_SKINS = {"botpack": ("HDSkinsUT99", "HDSkins2"), "unrealshare": ("HDSkins2", "HDSkinsUT99"), "unreali": ("HDSkins2", "HDSkinsUT99")}
TUNING = {"metal": {"spec": 0.45, "gloss": 32}}                           # as Unreal Gold's: grimy, worn panelling, not NAB's bright arenas
SIZES = {4096: "nrm1024", 2048: "nrm1024", 1024: "nrm512"}
STOCK_SIZES = {"stock": "nrm1024"}                                         # --stock: one folder, HDTextures-stock


def sizes(a): return STOCK_SIZES if a.stock else SIZES


def find_ci(folder, name):
    for f in os.listdir(folder):
        if f.lower() == name.lower(): return os.path.join(folder, f)
    return None


def stem(path): return os.path.splitext(os.path.basename(path))[0]


def read_list(path=LIST):
    out = {}
    if not os.path.exists(path): return out
    for l in open(path, encoding="utf-8"):
        l = l.split("#")[0].strip()
        if not l: continue
        t = l.split(); opts = {}
        for x in t[2:]:
            k, _, v = x.partition("="); opts[k.lower()] = v
        if t[1] not in CLASSES: sys.exit(f"{path}: unknown class {t[1]} for {t[0]}")
        out[t[0].lower()] = (t[1], opts)
    return out


# --- what there is ----------------------------------------------------------------------------------------------------------

def textures_of(path):
    """[(export index, Group.Name, {property: value}, class)] for a package's textures."""
    p = ut_pkg.Mapped(path); out = []
    for i, ex in enumerate(p.exports):
        cls = p.class_name_of(ex["cls"])
        if ex["size"] <= 0 or cls not in hd_cap.TEXTURES: continue
        pr, _ = hd_cap.props(p, ex); out.append((i, ut_pkg.full_name(p, ex), {k: v[1] for k, v in pr.items()}, cls))
    return out


def map_textures(run):
    """Lower Package.Group.Name of every Texture a map of the runtime imports."""
    out = set(); folder = os.path.join(run, "Maps")
    for f in sorted(os.listdir(folder)):
        if not f.lower().endswith(".unr"): continue
        try: p = ut_pkg.Mapped(os.path.join(folder, f))
        except Exception as e: print(f"note: {f}: {e}", file=sys.stderr); continue
        for i, im in enumerate(p.imports):
            if im["class_name"] == "Texture": out.add(ut_pkg.resolve_import(p, -i - 1).lower())
    return out


def rows(a):
    """Every texture that may get a normal map: dicts with name (Package.Group.Name, the package spelled as its file), kind
    (level, mesh), pic (file, export index: where its picture is read), orig (file, export index) or None, shown (the size it
    is mapped at), masked, has (it names a bump map already), target (hd: an HD set package, stock: one of the game's that the set
    lacks, script: a script package), hdskin (the HD skin's name, for script packages)."""
    out = []; stock = os.path.join(a.run, "Textures")
    hdfiles = [] if a.stock else sorted(f for f in os.listdir(a.hd) if f.lower().endswith(".utx"))
    for f in hdfiles:
        P = stem(f); sp = find_ci(stock, f); so = {}
        if sp:
            for i, n, pr, cls in textures_of(sp):
                if cls == "Texture": so.setdefault(n.lower(), (i, pr))
        for i, n, pr, cls in textures_of(os.path.join(a.hd, f)):
            if cls != "Texture": continue
            ds = pr.get("DrawScale", 1.0); shown = (max(1, round(pr["USize"] * ds)), max(1, round(pr["VSize"] * ds))); o = so.get(n.lower()); orig = None
            if o and o[1]["USize"] * shown[1] == o[1]["VSize"] * shown[0]: orig = (sp, o[0]); shown = (o[1]["USize"], o[1]["VSize"])
            out.append(dict(name=f"{P}.{n}", kind="mesh" if SKIN_PKG.match(P) else "level", pic=(os.path.join(a.hd, f), i), orig=orig, shown=shown,
                            masked=bool(pr.get("bMasked")), has="BumpMap" in pr, target="hd", instock=bool(o)))
    used = None; hdl = {f.lower() for f in hdfiles}
    for f in sorted(os.listdir(stock), key=str.lower):
        if not f.lower().endswith(".utx") or f.lower() in hdl: continue
        path = os.path.join(stock, f); p = ut_pkg.Mapped(path)
        if used is None: used = map_textures(a.run)
        for i, n, pr, cls in textures_of(path):
            if cls != "Texture" or f"{stem(f)}.{n}".lower() not in used: continue
            out.append(dict(name=f"{stem(f)}.{n}", kind="level", pic=(path, i), orig=(path, i), shown=(pr["USize"], pr["VSize"]), masked=bool(pr.get("bMasked")),
                            has="BumpMap" in pr, target="stock", version=p.version, instock=True))
    if a.stock: return out                                         # no HD set: the game's own level textures only (no mesh skins)
    hds = {}
    for f in (os.listdir(a.skins) if os.path.isdir(a.skins) else []):
        if f.lower().endswith(".utx"): hds[stem(f).lower()] = (os.path.join(a.skins, f), {n.lower(): (i, pr) for i, n, pr, cls in textures_of(os.path.join(a.skins, f)) if cls == "Texture"})
    for P in SCRIPT_PKGS:
        path = find_ci(os.path.join(a.run, "System"), P + ".u")
        if not path: continue
        for i, n, pr, cls in textures_of(path):
            if cls != "Texture": continue
            r = dict(name=f"{P}.{n}", kind="mesh", pic=(path, i), orig=(path, i), shown=(pr["USize"], pr["VSize"]), masked=bool(pr.get("bMasked")), has="BumpMap" in pr,
                     target="script", hdskin=None, instock=True)
            for h in HD_SKINS[P.lower()]:
                if h.lower() not in hds: continue
                hp, ht = hds[h.lower()]; x = ht.get("hd" + n.rsplit(".", 1)[-1].lower())
                if x and x[1].get("Format") == 3 and x[1]["USize"] * pr["VSize"] == x[1]["VSize"] * pr["USize"] and pr.get("Format", 0) == 0:
                    r["pic"] = (hp, x[0]); r["hdskin"] = f"{stem(hp)}.HD{n.rsplit('.', 1)[-1]}"; break
            out.append(r)
    return out


def how_class(r, listed):
    """(class, opts, how) without looking at the picture, or None: the statistics decide."""
    n = r["name"].lower(); t = r["name"].split(".")
    if n in listed: return listed[n][0], listed[n][1], "listed"
    if r["kind"] == "mesh" or r["target"] == "script": return "none", {}, "unlisted skin"
    if EXCLUDE_PKG.search(t[0]) or (len(t) > 2 and EXCLUDE_GROUP.match(t[1])): return "none", {}, "not a lit surface"
    if r["masked"]: return "none", {}, "masked"
    if LIGHT_NAME.search(t[-1]): return "none", {}, "a light by its name"
    for rx, k in NAME_HINTS:
        if rx.search(t[-1]) or (len(t) > 2 and rx.search(t[1])): return k, {}, "name"
    return None


# --- pictures and fields (in the workers) -----------------------------------------------------------------------------------

_pk = {}


def pkg(path):
    if path not in _pk:
        if len(_pk) > 8: _pk.clear()
        _pk[path] = ut_pkg.Mapped(path)
    return _pk[path]


def rgb_of(a):
    """RGB of an RGBA picture, its transparent texels filled from the nearest opaque one."""
    import numpy as np
    from scipy import ndimage as nd
    rgb, al = a[..., :3], a[..., 3]
    if (al < 128).any() and (al >= 128).any():
        ix = nd.distance_transform_edt(al < 128, return_distances=False, return_indices=True); rgb = rgb[ix[0], ix[1]]
    return np.ascontiguousarray(rgb)


def box(a, k):
    import numpy as np
    if k <= 1: return a
    h, w = a.shape[:2]; return a.astype(np.float32).reshape(h // k, k, w // k, k, -1).mean((1, 3))


def images(r, limit):
    """(the original as a PIL image at the size the texture is mapped at, the larger picture as an RGB array or None)."""
    import numpy as np
    from PIL import Image
    P = pkg(r["pic"][0]); got = ut_pkg.picture(P, P.exports[r["pic"][1]], limit)
    if got is None: return None, None
    big = rgb_of(got[0]); o = None
    if r["orig"] and r["orig"] != r["pic"]:
        O = pkg(r["orig"][0]); og = ut_pkg.picture(O, O.exports[r["orig"][1]], 1 << 20)
        if og is not None: o = rgb_of(og[0])
    if o is None:
        if r["orig"] == r["pic"]:
            full = ut_pkg.picture(P, P.exports[r["pic"][1]], 1 << 20); o = rgb_of(full[0]); big = None
        else:
            w0, h0 = r["shown"]; k = big.shape[1] // max(w0, 1)
            if k >= 1 and big.shape[1] == w0 * k and big.shape[0] == h0 * k: o = np.round(box(big, k)).astype(np.uint8) if k > 1 else big
            else: o = big                                                  # a size that does not divide: the picture is its own original
    if big is not None and (big.shape[1] <= o.shape[1] or big.shape[1] % o.shape[1] or big.shape[0] * o.shape[1] != o.shape[0] * big.shape[1]): big = None
    return Image.fromarray(o), big


def features(img):
    import numpy as np
    from scipy import ndimage as nd
    import material_maps as mm
    small = img.convert("RGB").resize((min(128, img.width), min(128, img.height)))
    a = np.asarray(small, np.float32) / 255; hsv = np.asarray(small.convert("HSV"), np.float32) / 255
    L = a @ mm.LUMA; h, s, v = hsv[..., 0], hsv[..., 1], hsv[..., 2]
    gx = nd.sobel(L, 1, mode="wrap"); gy = nd.sobel(L, 0, mode="wrap")
    jxx, jyy, jxy = (nd.gaussian_filter(x, 2, mode="wrap") for x in (gx * gx, gy * gy, gx * gy))
    coh = np.sqrt((jxx - jyy) ** 2 + 4 * jxy ** 2) / (jxx + jyy + 1e-6)
    hp = L - nd.gaussian_filter(L, 1.2, mode="wrap"); mid = L - nd.gaussian_filter(L, 6, mode="wrap")
    cs = s > 0.2; hc = np.cos(2 * np.pi * h); hs = np.sin(2 * np.pi * h)
    return [float(x) for x in (
        np.median(L), np.percentile(L, 95), np.percentile(L, 5), np.median(s), (hc * s).mean(), (hs * s).mean(),
        (cs & (h > 0.03) & (h < 0.14) & (v > 0.15)).mean(), (cs & (h > 0.18) & (h < 0.45)).mean(), (cs & (h > 0.5) & (h < 0.72)).mean(),
        np.median(np.abs(hp)), np.median(np.abs(mid)), np.median(coh), (L > 0.85).mean(), (L < 0.06).mean(), ((s > 0.6) & (v > 0.6)).mean(),
        np.std(L), np.mean(np.abs(gx) > np.abs(gy) * 2) - np.mean(np.abs(gy) > np.abs(gx) * 2))]


class Identifier:
    K = 9

    def __init__(self):
        import numpy as np
        d = json.load(open(FEATURES)); self.np = np
        self.mu = np.array(d["mean"]); self.sd = np.array(d["sd"]); self.cls = np.array([r[0] for r in d["rows"]])
        self.Z = (np.array([r[1:] for r in d["rows"]]) - self.mu) / self.sd
        c = np.array([(self.cls == k).sum() for k in CLASSES]) + 1.0; self.prior = np.log(c / c.sum())

    def __call__(self, img):
        np = self.np; z = (np.array(features(img)) - self.mu) / self.sd
        nn = np.argsort(((self.Z - z) ** 2).sum(1))[:self.K]
        votes = np.array([(self.cls[nn] == k).sum() for k in CLASSES]) + 0.5
        return CLASSES[int(np.argmax(np.log(votes / self.K) + self.prior))]


_ident = None


def material(kind, opts, img):
    import numpy as np, material_maps as mm
    m = mm.preset(kind) if kind in mm.PRESETS else mm.preset("painted")
    for k, v in TUNING.get(kind, {}).items(): setattr(m, k, v)
    if kind == "stone":                                     # polished stone: brighter, sharper highlights
        rough = mm.features(img)["rough"]; smooth = float(np.clip(1.0 - (rough - 0.017) / 0.04, 0.0, 1.0))
        m.spec, m.gloss = 0.08 + 0.40 * smooth, 12 + 32 * smooth
    for k in ("strength", "spec", "gloss", "metal"):
        if k in opts: setattr(m, k, float(opts[k]))
    if opts.get("mortar") == "light": m.mortar = True
    return m


def resize_wrap(a, w, h):
    """A float field enlarged (bicubic) or reduced (box) with wrapped borders."""
    import numpy as np
    from PIL import Image
    H, W = a.shape
    if (H, W) == (h, w): return a.astype(np.float32)
    if h <= H and w <= W: return a.reshape(h, H // h, w, W // w).mean((1, 3)).astype(np.float32)
    k = h // H; p = 4; q = np.pad(a, p, mode="wrap")
    big = np.asarray(Image.fromarray(q.astype(np.float32)).resize((q.shape[1] * (w // W), q.shape[0] * k), Image.BICUBIC))
    return big[p * k:p * k + h, p * (w // W):p * (w // W) + w]


def tilt(x, y):
    import numpy as np
    return float(np.hypot(x, y).mean())


def field(o, big, m, opts, limit):
    """(nx, ny, source) for a texture: o the original (PIL), big the larger picture (RGB array) or None."""
    import numpy as np, material_maps as mm
    from PIL import Image
    from scipy import ndimage as nd
    w0, h0 = o.size; up0 = 2 if w0 * h0 <= 128 * 128 and max(w0, h0) * 2 <= limit else 1
    ox, oy = mm.normal_field(o, m, up0)
    if big is None: return ox, oy, "original"
    target = max(tilt(ox, oy), 0.01); N = min(4 * max(w0, h0), limit, max(big.shape[:2])); k = max(big.shape[:2]) // N
    s = np.round(box(big, k)).astype(np.uint8) if k > 1 else big; h, w = s.shape[:2]; up = w // w0
    if up <= 1: return ox, oy, "original"
    small = np.round(box(s, up)).astype(np.uint8)
    bx, by = mm.normal_field(Image.fromarray(small), m, min(2, up)); base = resize_wrap(bx, w, h), resize_wrap(by, w, h)
    fit = lambda v, t, most: tuple(x * np.clip(t / max(tilt(*v), 1e-4), 0.05, most) for x in v)
    nx, ny = fit(base, target, 2.0)
    L = s.astype(np.float32) @ mm.LUMA / 255; hgt = nd.gaussian_filter(L, 0.7, mode="wrap")
    if opts.get("mortar") == "light": hgt = hgt * 0.5
    dx, dy = nd.sobel(hgt, 1, mode="wrap") * 0.25, nd.sobel(hgt, 0, mode="wrap") * 0.25
    dx, dy = (v - nd.gaussian_filter(v, 0.6 * up, mode="wrap") for v in (dx, dy))
    g = np.hypot(dx, dy); thr = np.median(g) * (0.6 if m.deadzone > 0 else 0.0)        # clean classes: the fine noise stays flat
    f = np.maximum(g - thr, 0) / (g + 1e-9); dx, dy = dx * f, dy * f
    t = tilt(dx, dy); want = min(0.5 * target, t * m.strength * 2.0); q = want / max(t, 1e-5)
    nx, ny = nx + dx * q, ny + dy * q
    if m.tilt_cap > 0:
        mg = np.hypot(nx, ny) + 1e-9; f = np.tanh(mg / m.tilt_cap) * m.tilt_cap / mg; nx, ny = nx * f, ny * f
    nx[np.abs(nx) < 0.004] = 0; ny[np.abs(ny) < 0.004] = 0
    return nx.astype(np.float32), ny.astype(np.float32), "picture"


def make_one(job):
    """-> dict(name, kind, how, and with a map: w, h, mips, vals, src, tilt)"""
    global _ident
    import bcn
    r, cls, limit = job; out = dict(name=r["name"])
    try:
        o, big = images(r, limit)
        if o is None: return dict(out, kind="none", how="no picture")
        if cls is None:
            if _ident is None: _ident = Identifier()
            cls = (_ident(o), {}, "statistics")
        kind, opts, how = cls; out.update(kind=kind, how=how)
        if kind in ("none", "skin"): return out
        if min(o.size) < 4 or max(o.size) > 1024 or o.width & (o.width - 1) or o.height & (o.height - 1): return dict(out, how=how + f"; size {o.size}", kind="none")
        m = material(kind, opts, o); nx, ny, src = field(o, big, m, opts, limit)
        return dict(out, w=nx.shape[1], h=nx.shape[0], mips=bcn.normal_mips(nx, ny, rgb=True), vals=(m.spec, m.gloss, m.metal), src=src, tilt=round(tilt(nx, ny), 4))
    except Exception as e:
        return dict(out, kind="none", how=f"error: {type(e).__name__}: {e}")


# --- the normal-map packages ------------------------------------------------------------------------------------------------

NRM_PACKAGE_FLAGS = 4


def write_package(path, textures):
    """A texture-only package in the layout 469e's UCC gives imported DXT5 textures (DS9's writer, tools/
    gen_materials.py, with the material values added): version 69, Mips = a flat P8 fallback at an eighth of the size with its
    Palette, bHasComp, CompFormat 7 (BC3), the BC3 levels in CompMips, Specular / Diffuse / Alpha = reflection strength, gloss / 16,
    1 - metal. textures: [(group, name, w, h, mips, (spec, gloss, metal))]"""
    names, idx = [], {}

    def nm(s):
        if s.lower() not in idx: idx[s.lower()] = len(names); names.append(s)
        return idx[s.lower()]
    nm("None"); nm(stem(path)); imports = []

    def imp(cp, cn, outer, n): imports.append((nm(cp), nm(cn), outer, nm(n))); return -len(imports)
    eng = imp("Core", "Package", 0, "Engine"); core = imp("Core", "Package", 0, "Core")
    i_tex = imp("Core", "Class", eng, "Texture"); i_pkg = imp("Core", "Class", core, "Package"); i_pal = imp("Core", "Class", eng, "Palette")
    exports, groups = [], {}

    def group_ref(g):
        if not g: return 0
        if g.lower() not in groups:
            parent, _, leaf = g.rpartition("."); outer = group_ref(parent)
            exports.append(dict(cls=i_pkg, outer=outer, name=nm(leaf), flags=0x70004, data=ci(nm("None")))); groups[g.lower()] = len(exports)
        return groups[g.lower()]

    def mip_array(mips, start):
        out = bytearray(ci(len(mips)))
        for data, w, h in mips:
            size = ci(len(data)); end = start + len(out) + 4 + len(size) + len(data)
            out += struct.pack("<i", end) + size + data + struct.pack("<iiBB", w, h, w.bit_length() - 1, h.bit_length() - 1)
        return bytes(out)
    for g, *_ in textures: group_ref(g)
    for g, n, w, h, mips, (spec, gloss, metal) in textures:
        outer = group_ref(g)
        exports.append(dict(cls=i_pal, outer=outer, name=nm(n + "Pal"), flags=0x70000, data=ci(nm("None")) + ci(256) + bytes((128, 128, 255, 0)) * 256))
        fw, fh = max(w // 8, 1), max(h // 8, 1); props = b""
        for pn, kind, v in (("bHasComp", "bool", 1), ("CompFormat", "byte", 7), ("Palette", "obj", len(exports)), ("USize", "int", fw), ("VSize", "int", fh),
                            ("UClamp", "int", fw), ("VClamp", "int", fh), ("UBits", "byte", fw.bit_length() - 1), ("VBits", "byte", fh.bit_length() - 1),
                            ("Specular", "float", spec), ("Diffuse", "float", gloss / 16.0), ("Alpha", "float", 1.0 - metal)):
            props += ci(nm(pn))
            if kind == "bool": props += b"\x83"
            elif kind == "byte": props += bytes((1, v))
            elif kind == "int": props += b"\x22" + struct.pack("<i", v)
            elif kind == "float": props += b"\x24" + struct.pack("<f", v)
            else:
                ref = ci(v); code = {1: 0, 2: 1, 4: 2}.get(len(ref))
                props += (bytes((0x55, len(ref))) if code is None else bytes((0x05 | (code << 4),))) + ref
        props += ci(nm("None"))

        def body(off, props=props, w=w, h=h, mips=mips):
            p8, bc, (a, b) = [], [], (max(w // 8, 1), max(h // 8, 1))
            while True:
                p8.append((bytes(a * b), a, b))
                if a == b == 1: break
                a, b = max(a // 2, 1), max(b // 2, 1)
            a, b = w, h
            for d in mips: bc.append((d, a, b)); a, b = max(a // 2, 1), max(b // 2, 1)
            first = mip_array(p8, off + len(props))
            return props + first + mip_array(bc, off + len(props) + len(first))
        exports.append(dict(cls=i_tex, outer=outer, name=nm(n), flags=0xF0004, data=body))
    blob = b""
    for n in names: e = n.encode("latin-1") + b"\0"; blob += ci(len(e)) + e + struct.pack("<I", 0x70010)
    pos = 64 + len(blob); tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.seek(64); f.write(blob)
        for e in exports:
            d = e["data"](pos) if callable(e["data"]) else e["data"]
            e["off"], e["size"] = pos, len(d); f.write(d); pos += len(d)
        ib = b"".join(ci(a) + ci(b) + struct.pack("<i", o) + ci(n) for a, b, o, n in imports)
        xb = b"".join(ci(e["cls"]) + ci(0) + struct.pack("<i", e["outer"]) + ci(e["name"]) + struct.pack("<I", e["flags"]) + ci(e["size"]) + ci(e["off"]) for e in exports)
        f.write(ib); f.write(xb); f.seek(0)
        guid = hashlib.md5(os.path.basename(path).encode() + blob).digest()        # the same names give the same GUID (both sizes: one is installed)
        # package flags PKG_ServerSideOnly (4): a server leaves the package out of the list it sends clients, so a player hosting a game
        # with the pack does not make every guest download its normal maps (the BumpMap that names them is never replicated); with
        # PKG_AllowDownload (1) a client without the pack received some 220 MB of them for DM-Deck16][ (Android, 2026-12-03)
        f.write(struct.pack("<IHHIiiiiii", 0x9E2A83C1, 69, 0, NRM_PACKAGE_FLAGS, len(names), 64, len(exports), pos + len(ib), len(imports), pos) + guid
                + struct.pack("<iii", 1, len(exports), len(names)))
    os.replace(tmp, path)


def todo(a, only=None):
    listed = read_list(); out = []
    for r in rows(a):
        if only and not any(x.lower() in r["name"].lower() for x in only.split(",")): continue
        if r["has"]: out.append((r, ("none", {}, "has a bump map of its own"))); continue
        if r["target"] == "stock" and r["version"] < 68: out.append((r, ("none", {}, f"package version {r['version']}: no generation table"))); continue
        out.append((r, how_class(r, listed)))
    return out


def generate(a):
    jobs = todo(a, a.only); per = collections.defaultdict(list); log = {}
    if not os.path.exists(FEATURES): sys.exit("no ut-features.json: gen_materials.py train")
    for r, cls in jobs: per[r["name"].split(".")[0]].append((r, cls, 1024))
    for d in ("nrm1024", "nrm512"):
        os.makedirs(os.path.join(a.out, d), exist_ok=True)
        if not a.only:
            for f in os.listdir(os.path.join(a.out, d)): os.remove(os.path.join(a.out, d, f))
    os.environ["OMP_NUM_THREADS"] = "1"; size = [0, 0]; n = 0
    with concurrent.futures.ProcessPoolExecutor(a.jobs or os.cpu_count()) as ex:
        for P, items in sorted(per.items(), key=lambda kv: kv[0].lower()):
            big, small = [], []
            for v in ex.map(make_one, items, chunksize=2):
                e = log[v["name"].lower()] = {k: x for k, x in v.items() if k != "mips"}
                if "mips" not in v: continue
                rest = v["name"].split(".", 1)[1]; g, leaf = rest.rsplit(".", 1) if "." in rest else ("", rest); w, h, mips = v["w"], v["h"], v["mips"]
                big.append((g, leaf, w, h, mips, v["vals"]))
                if max(w, h) > 512 and len(mips) > 1: w, h, mips = w // 2, h // 2, mips[1:]
                small.append((g, leaf, w, h, mips, v["vals"])); e["small"] = [w, h]; n += 1
            for k, (d, items2) in enumerate((("nrm1024", big), ("nrm512", small))):
                if items2: f = os.path.join(a.out, d, f"NabNrm_{P}.u"); write_package(f, items2); size[k] += os.path.getsize(f)
            print(f"{P}: {len(big)} of {len(items)}", flush=True)
    mf = os.path.join(a.out, "materials.json"); old = json.load(open(mf)) if a.only and os.path.exists(mf) else {}
    old.update(log); json.dump(old, open(mf, "w"), indent=0)
    c = collections.Counter(v["kind"] for v in log.values()); hw = collections.Counter(v["how"].split(";")[0].split(":")[0] for v in log.values())
    print(f"{n} normal maps of {len(log)} textures; nrm1024 {size[0] / 1e9:.2f} GB, nrm512 {size[1] / 1e9:.2f} GB")
    print("classes:", dict(c.most_common())); print("found by:", dict(hw.most_common()))
    print("sides:", dict(sorted(collections.Counter(max(v["w"], v["h"]) for v in log.values() if "w" in v).items())), "from:", dict(collections.Counter(v["src"] for v in log.values() if "w" in v)))


def manifest(a):
    mf = os.path.join(a.out, "materials.json")
    if not os.path.exists(mf): sys.exit("no materials.json: gen_materials.py generate")
    return {k: v for k, v in json.load(open(mf)).items() if "w" in v}


# --- BumpMap in the textures, HD skins in the script packages -----------------------------------------------------------------

def add_bumps(e, P, have, skip=()):
    """Give every texture of the package being edited whose normal map exists (have: lower names) its BumpMap. -> count"""
    p = e.p; n = 0; pk = None; groups = {}
    for i, ex in enumerate(p.exports):
        if ex["size"] <= 0 or p.class_name_of(ex["cls"]) != "Texture" or i in skip: continue
        full = ut_pkg.full_name(p, ex)
        if f"{P}.{full}".lower() not in have: continue
        tg, _, _ = ut_pkg.tags(p, ex)
        if any(t[0] == "BumpMap" for t in tg): continue
        e.texture(i, add=e.obj_prop("BumpMap", bump_import(e, P, full, groups))); n += 1
    return n


def bump_import(e, P, full, groups):
    if None not in groups: groups[None] = e.imp("Core", "Package", 0, "NabNrm_" + P)
    g, _, leaf = full.rpartition("."); outer = groups[None]; path = ""
    for part in (g.split(".") if g else []):
        path += "." + part.lower()
        if path not in groups: groups[path] = e.imp("Core", "Package", outer, part)
        outer = groups[path]
    return e.imp("Engine", "Texture", outer, leaf)


def bake_file(job):
    src, out, P, have = job; e = ut_pkg.Edit(src); n = add_bumps(e, P, have); mode = e.write(out); return os.path.basename(out), n, mode, os.path.getsize(out)


def bake(a):
    have = set(manifest(a)); jobs = []; done = {}; total = collections.Counter(); links = 0
    for N in (() if a.stock else (4096, 2048, 1024)):
        src = os.path.join(a.out, f"pack{N}"); dst = os.path.join(a.out, f"baked{N}"); os.makedirs(dst, exist_ok=True)
        for f in os.listdir(dst): os.remove(os.path.join(dst, f))
        for f in sorted(os.listdir(src)):
            if not f.lower().endswith(".utx"): continue
            real = os.path.realpath(os.path.join(src, f)); o = os.path.join(dst, f)
            if real in done: os.symlink(done[real], o); links += 1                     # the same file in several packs (uncut skins; pack4096's)
            else: done[real] = o; jobs.append((real, o, stem(f), have, N))
    dst = os.path.join(a.out, "bakedstock"); os.makedirs(dst, exist_ok=True)
    for f in os.listdir(dst): os.remove(os.path.join(dst, f))
    stockpk = {}
    for r in rows(a):
        if r["target"] == "stock" and r["name"].lower() in have: stockpk[r["pic"][0]] = r["name"].split(".")[0]
    for path, P in sorted(stockpk.items()): jobs.append((path, os.path.join(dst, os.path.basename(path)), P, have, "stock"))
    with concurrent.futures.ProcessPoolExecutor(min(a.jobs or 8, 8)) as ex:
        for (src, o, P, _, N), (name, n, mode, size) in zip(jobs, ex.map(bake_file, [j[:4] for j in jobs])):
            total[N] += n; total[f"{N} bytes"] += size; total[f"{N} files"] += 1
            print(f"baked{N}/{name}: {n} BumpMaps, {mode}, {size / 1e6:.0f} MB", flush=True)
    print(f"{links} links to a package already made;", {k: v for k, v in sorted(total.items(), key=str)})


def skins(a):
    if a.stock: print("stock textures: no HD mesh skins"); return
    have = set(manifest(a)); dst = os.path.join(a.out, "skins"); os.makedirs(dst, exist_ok=True); rs = [r for r in rows(a) if r["target"] == "script"]; report = []
    for P in SCRIPT_PKGS:
        path = find_ci(os.path.join(a.run, "System"), P + ".u")
        if not path: continue
        e = ut_pkg.Edit(path); p = e.p; n = nb = 0; groups = {}; srcs = {}; texels = 0
        for r in rs:
            if r["name"].split(".")[0] != P: continue
            i = r["orig"][1]; ex = p.exports[i]; full = ut_pkg.full_name(p, ex); add = b""; bump = r["name"].lower() in have
            if bump: add += e.obj_prop("BumpMap", bump_import(e, P, full, groups)); nb += 1
            if not r["hdskin"]:
                if bump: e.texture(i, add=add)
                continue
            if r["pic"][0] not in srcs: srcs[r["pic"][0]] = ut_pkg.Mapped(r["pic"][0])
            hp = srcs[r["pic"][0]]; hx = hp.exports[r["pic"][1]]; pr, _ = hd_cap.props(hp, hx)
            w, h = pr["USize"][1], pr["VSize"][1]; new = e.byte_prop("Format", 3) + e.int_prop("USize", w) + e.int_prop("VSize", h) + e.int_prop("UClamp", w) + e.int_prop("VClamp", h)
            new += e.byte_prop("UBits", w.bit_length() - 1) + e.byte_prop("VBits", h.bit_length() - 1)
            for c in ("MipZero", "MaxColor"):
                if c in pr: new += ci(e.name(c)) + b"\x2a" + ci(e.name("Color")) + bytes(hp.data[pr[c][2]:pr[c][2] + 4])
            e.texture(i, add=new + add, drop=("Format", "USize", "VSize", "UClamp", "VClamp", "UBits", "VBits", "MipZero", "MaxColor", "bHasComp", "CompFormat"),
                      mips=lambda hp=hp, hx=hx: hd_cap.texture(hp, hx)[2])
            n += 1; texels += w * h; report.append(f"{r['name']}\t{r['hdskin']}\t{w}x{h}\t{'normal map' if bump else '-'}")
        o = os.path.join(dst, os.path.basename(path)); mode = e.write(o)
        print(f"{os.path.basename(o)}: {n} HD skins ({texels / 1e6:.0f} M texels), {nb} BumpMaps, {len(e.names) - p.name_count} names and {len(e.imports) - p.import_count} imports added, "
              f"{mode}, {os.path.getsize(path) / 1e6:.0f} -> {os.path.getsize(o) / 1e6:.0f} MB", flush=True)
    open(os.path.join(a.out, "skins.txt"), "w").write("\n".join(sorted(report, key=str.lower)) + "\n"); print(f"{len(report)} skins applied -> {os.path.join(a.out, 'skins.txt')}")


HD_SKIN_PKGS = ("HDSkinsUT99.utx", "HDSkins2.utx")


def pack(a):
    """HDTextures-<N>: the level packages and every normal-map package; HDTextures-<N>/Skins: the HD skin packages as they are
    (HDSkinsUT99, HDSkins2), which the port's native module puts on the meshes in memory (UTPadNatives.ApplyHDSkins), so the game's
    script packages stay the game's (469's MD5 protection and anti-cheat tools check them). The skins step's copies of the script
    packages (build/ut/hd/skins) are kept for comparison only."""
    for N, nrm in sizes(a).items():
        dst = os.path.join(a.out, f"HDTextures-{N}"); sk = os.path.join(dst, "Skins"); os.makedirs(sk, exist_ok=True)
        for d in (sk, dst):
            for f in os.listdir(d):
                if not os.path.isdir(os.path.join(d, f)): os.remove(os.path.join(d, f))
        n = 0
        for d, to in (((f"baked{N}", dst),) if not a.stock else ()) + (("bakedstock", dst), (nrm, dst)):
            for f in sorted(os.listdir(os.path.join(a.out, d))):
                if f.lower().endswith((".u", ".utx")): os.symlink(os.path.realpath(os.path.join(a.out, d, f)), os.path.join(to, f)); n += 1
        for f in (() if a.stock else HD_SKIN_PKGS):
            src = find_ci(a.skins, f) if os.path.isdir(a.skins) else None
            if src: os.symlink(os.path.realpath(src), os.path.join(sk, os.path.basename(src))); n += 1
            else: print(f"  {f} not found in {a.skins}: no HD skins in HDTextures-{N}")
        open(os.path.join(dst, ".ut-hd"), "w").write(f"{N}\n")
        size = sum(os.path.getsize(os.path.join(dp, f)) for dp, _, fs in os.walk(dst) for f in fs)
        print(f"HDTextures-{N}: {n} packages, {size / 1e9:.2f} GB")


# --- checks ---------------------------------------------------------------------------------------------------------------------

def check_file(job):
    """Read a package of a pack folder back. -> dict(textures, bumps, missing [..], problems [..], kind)"""
    path, folder, orig = job; p = ut_pkg.Mapped(path); out = dict(file=os.path.basename(path), textures=0, bumps=0, missing=[], problems=[], hd=0, nrm=0); P = stem(path); cache = {}
    size = len(p.data); ends = [p.name_off, p.import_off, p.export_off]
    for i, ex in enumerate(p.exports):
        if ex["size"] <= 0: continue
        if ex["offset"] + ex["size"] > size: out["problems"].append(f"{ex['name']}: export past the end of the file")
        cls = p.class_name_of(ex["cls"])
        if cls not in hd_cap.TEXTURES: continue
        try:
            pr, end, mips, comp, tail = hd_cap.texture(p, ex); out["textures"] += 1; cf = None
            if tail and cls == "Texture": out["problems"].append(f"{ex['name']}: {len(tail)} bytes left"); continue
            fmt = pr["Format"][1] if "Format" in pr else 0; us, vs = pr["USize"][1], pr["VSize"][1]
            if mips and mips[0][:2] != (us, vs): out["problems"].append(f"{ex['name']}: first level {mips[0][:2]}, size {us}x{vs}")
            for w, h, ub, vb, d in mips:
                if (1 << ub, 1 << vb) != (w, h) or (len(d) != hd_cap.mip_bytes(fmt, w, h) and not (cls != "Texture" and not d)): out["problems"].append(f"{ex['name']}: level {w}x{h}, {len(d)} bytes, format {fmt}"); break
            if comp is not None:
                cf = pr["CompFormat"][1] if "CompFormat" in pr else 3
                for w, h, ub, vb, d in comp:
                    if len(d) != hd_cap.mip_bytes(cf, w, h): out["problems"].append(f"{ex['name']}: compressed level {w}x{h}, {len(d)} bytes"); break
            if P.lower().startswith("nabnrm_"):
                out["nrm"] += 1
                if not all(k in pr for k in ("Specular", "Diffuse", "Alpha")) or cf != 7: out["problems"].append(f"{ex['name']}: no material values")
            if fmt == 3 and cls == "Texture" and orig: out["hd"] += 1
            if "BumpMap" in pr and pr["BumpMap"][1] < 0:
                n = ut_pkg.resolve_import(p, pr["BumpMap"][1]); bp = n.split(".")[0]
                if not bp.lower().startswith("nabnrm"): continue
                out["bumps"] += 1
                if bp.lower() not in cache:
                    f = find_ci(folder, bp + ".u"); cache[bp.lower()] = {(bp + "." + ut_pkg.full_name(q, x)).lower() for q in [ut_pkg.Mapped(f)] for x in q.exports if q.class_name_of(x["cls"]) == "Texture"} if f else set()
                if n.lower() not in cache[bp.lower()]: out["missing"].append(n)
                if n.lower() != f"nabnrm_{P}.{ut_pkg.full_name(p, ex)}".lower(): out["problems"].append(f"{ex['name']}: BumpMap {n}")
        except Exception as e:
            out["problems"].append(f"{ex['name']}: {type(e).__name__}: {e}")
    if orig:                               # against the package it was made from: the GUID, the generations, every name and export in its place
        q = ut_pkg.Mapped(orig); out["append"] = path.lower().endswith(".u") and len(p.data) > len(q.data) and bytes(p.data[36:len(q.data)]) == bytes(q.data[36:])
        if p.guid != q.guid or p.generations != q.generations: out["problems"].append("GUID or generations differ from the source's")
        if p.names[:q.name_count] != q.names or [(x["name"], x["cls"], x["package"]) for x in p.exports] != [(x["name"], x["cls"], x["package"]) for x in q.exports] or p.imports[:q.import_count] != q.imports:
            out["problems"].append("names, imports or exports moved")
        out["added"] = (p.name_count - q.name_count, p.import_count - q.import_count); same = 0
        for x, y in zip(p.exports, q.exports):
            if x["size"] <= 0: continue
            if p.class_name_of(x["cls"]) in hd_cap.TEXTURES and (x["offset"], x["size"]) != (y["offset"], y["size"]): continue      # written again (read above)
            if x["size"] == y["size"] and bytes(p.data[x["offset"]:x["offset"] + x["size"]]) == bytes(q.data[y["offset"]:y["offset"] + y["size"]]): same += 1
            else: out["problems"].append(f"{x['name']}: changed")
        out["same"] = same
    return out


def check(a):
    ok = True
    for N in sizes(a):
        folder = os.path.join(a.out, f"HDTextures-{N}"); jobs = []
        for f in sorted(os.listdir(folder)) + sorted(os.path.join("Skins", x) for x in os.listdir(os.path.join(folder, "Skins"))):
            if not f.lower().endswith((".u", ".utx")): continue
            path = os.path.join(folder, f); real = os.path.realpath(path); orig = None; d = os.path.basename(os.path.dirname(real))
            if d.startswith("baked") and d != "bakedstock": orig = os.path.realpath(os.path.join(a.out, "pack" + d[5:], f))
            elif d == "bakedstock": orig = find_ci(os.path.join(a.run, "Textures"), f)
            elif d == "skins": orig = find_ci(os.path.join(a.run, "System"), os.path.basename(f))
            jobs.append((path, folder, orig))
        t = collections.Counter(); probs = []
        with concurrent.futures.ProcessPoolExecutor(a.jobs or os.cpu_count()) as ex:
            for (path, _, orig), v in zip(jobs, ex.map(check_file, jobs)):
                kind = "normal-map packages" if v["file"].lower().startswith("nabnrm_") else "script packages" if v["file"].lower().endswith(".u") else "texture packages"
                t[kind] += 1; t["textures"] += v["textures"]; t["BumpMaps"] += v["bumps"]; t["BumpMaps without their map"] += len(v["missing"]); t["normal maps"] += v["nrm"]
                if kind == "script packages": t["exports of the script packages unchanged"] += v.get("same", 0); print(f"  {v['file']}: {v['textures']} textures, {v['bumps']} BumpMaps, {v.get('same')} exports byte for byte as the source's, added names/imports {v.get('added')}, file kept whole in front: {v.get('append')}")
                probs += [f"{v['file']}: {x}" for x in v["problems"] + [f"BumpMap {m} is not in the folder" for m in v["missing"]]]
        print(f"HDTextures-{N}: {len(jobs)} packages read to the last byte of every texture: {dict(t)}; {len(probs)} problems")
        for x in probs[:30]: print("   ", x)
        ok = ok and not probs
    sys.exit(0 if ok else 1)


# --- the list -------------------------------------------------------------------------------------------------------------------

def seed(a):
    rs = rows(a); names = {r["name"].lower(): r["name"] for r in rs}; out = collections.OrderedDict(); src = collections.Counter(); eye = []
    if os.path.exists(LIST):
        t = open(LIST, encoding="utf-8").read()
        if EYE_MARK in t: eye = t.split(EYE_MARK, 1)[1].split("\n")[1:]
    eyed = {l.split()[0].lower() for l in eye if l.strip() and not l.startswith("#")}

    def take(n, k, opts, which):
        if n.lower() in names and n.lower() not in out and n.lower() not in eyed: out[n.lower()] = (names[n.lower()], k, opts, which); src[which] += 1
    for l in open(UGOLD_LIST, encoding="utf-8"):
        l = l.split("#")[0].split()
        if len(l) >= 2: take(l[0], l[1], l[2:], "Unreal Gold's list")
    nab = open(a.nab, encoding="utf-8").read() if a.nab else subprocess.run(["git", "-C", root, "show", "nab-hd:src/materials/nab-hd-classes.txt"], capture_output=True, text=True).stdout
    for l in nab.split("\n"):
        l = l.split("#")[0].split()
        if len(l) >= 2: take(l[0], {"carpet": "fabric"}.get(l[1], l[1]), [], "NAB-HD's classes")
    # player skins: <model><part>[T_<team>] and <model><part><face name>; the part that carries face names is the head, 5 the talk picture
    part = lambda r: re.match(r"(?i)^(.*?)(\d)(.*)$", r["name"].split(".")[-1])
    sk = [r for r in rs if r["kind"] == "mesh" and r["target"] == "hd"]; heads = set()
    for r in sk:
        m = part(r)
        if m and m.group(3) and not re.match(r"(?i)^t_\d$", m.group(3)): heads.add((r["name"].split(".")[0].lower(), m.group(1).lower(), m.group(2)))
    for r in sk:
        m = part(r); head = not m or m.group(2) == "5" or (r["name"].split(".")[0].lower(), m.group(1).lower(), m.group(2)) in heads
        take(r["name"], "none" if head else "hide", [], "player skins by part")
    with open(LIST, "w", encoding="utf-8") as f:
        f.write("# Unreal Tournament: what each texture shows (its material class). tools/gen_materials.py `seed` writes the part\n"
                "# above the \"by eye\" marker; the lines after it are kept. One texture per line:\n"
                "#   Package.Group.Name  class  [strength=..] [spec=..] [gloss=..] [metal=..] [mortar=light]\n"
                "# Classes (tools/material_maps.py presets): stone, marble, rock, ground, wood, metal, glass, fabric, organic, hide, plant,\n"
                "# graphic, painted, plastic; skin and none: no normal map (faces and hands; lights, screens, effects).\n"
                "# Level textures not listed: no map for masked ones and for packages and groups that are not lit surfaces, else a class\n"
                "# from the name or from the statistics (ut-features.json). Mesh skins only from this list. Names only: no game data.\n")
        for which in ("Unreal Gold's list", "NAB-HD's classes", "player skins by part"):
            part = [v for v in out.values() if v[3] == which]
            f.write(f"\n# from {which} ({len(part)})\n" if which != "player skins by part" else f"\n# player skins by their part: body, limbs and armour (hide); the part that has the faces, 5 the talk picture, others (none) ({len(part)})\n")
            for n, k, opts, _ in sorted(part, key=lambda v: v[0].lower()): f.write(f"{n:48} {k}{''.join(' ' + o for o in opts)}\n")
        f.write(f"\n{EYE_MARK}: mesh skins (weapons, pickups, decorations) and corrections, from contact sheets\n" + "\n".join(eye).rstrip("\n") + "\n")
    print(f"{len(out)} lines from", dict(src), f"and {len(eyed)} by eye -> {LIST}")


def train(a):
    import numpy as np
    listed = read_list(); jobs = [r for r in rows(a) if r["name"].lower() in listed and r["kind"] == "level" and listed[r["name"].lower()][0] != "skin"]
    with concurrent.futures.ProcessPoolExecutor(a.jobs or os.cpu_count()) as ex: feats = list(ex.map(feature_job, jobs, chunksize=8))
    data = [[listed[r["name"].lower()][0]] + [round(x, 5) for x in f] for r, f in zip(jobs, feats) if f]
    X = np.array([r[1:] for r in data])
    json.dump({"note": "colour/structure statistics of the listed Unreal Tournament level textures (gen_materials.py train): the identification fallback",
               "mean": X.mean(0).round(5).tolist(), "sd": (X.std(0) + 1e-9).round(5).tolist(), "rows": data}, open(FEATURES, "w"), separators=(",", ":"))
    print(f"{len(data)} textures -> {FEATURES}", dict(collections.Counter(r[0] for r in data).most_common()))


def feature_job(r):
    try:
        o, _ = images(r, 256); return features(o) if o is not None else None
    except Exception: return None


def class_job(job):
    global _ident
    r, cls = job
    if cls is None:
        try:
            o, _ = images(r, 256)
            if _ident is None: _ident = Identifier()
            cls = (_ident(o), {}, "statistics") if o is not None else ("none", {}, "no picture")
        except Exception as e: cls = ("none", {}, f"error {e}")
    return r["name"], cls[0], cls[2], r["target"] + (" " + r["hdskin"] if r.get("hdskin") else "")


def classes(a):
    with concurrent.futures.ProcessPoolExecutor(a.jobs or os.cpu_count()) as ex:
        for n, k, how, src in ex.map(class_job, todo(a, a.only), chunksize=16): print(f"{k:8} {how:28} {src:28} {n}")


def sheet_job(job):
    r, label = job
    try:
        P = pkg(r["pic"][0]); got = ut_pkg.picture(P, P.exports[r["pic"][1]], 256)
        if got is None: return None
        from PIL import Image
        im = Image.fromarray(got[0]).convert("RGB"); im.thumbnail((148, 148)); return r["name"], im.tobytes(), im.size, label
    except Exception: return None


def sheets(a):
    from PIL import Image, ImageDraw
    listed = read_list(); os.makedirs(a.outdir, exist_ok=True); jobs = []
    for r, cls in todo(a, a.only):
        if a.mesh != (r["kind"] == "mesh") or (a.unlisted and r["name"].lower() in listed): continue
        if r["target"] == "script" and not (r["hdskin"] or r["name"].lower() in listed): continue
        jobs.append((r, (cls[0] + ("" if cls[2] == "listed" else "?")) if cls else "?"))
    with concurrent.futures.ProcessPoolExecutor(a.jobs or os.cpu_count()) as ex: got = [g for g in ex.map(sheet_job, jobs, chunksize=8) if g]
    cols, T, per = 10, 150, 80; by = collections.defaultdict(list)
    for g in got: by[g[0].split(".")[0]].append(g)
    for P, items in by.items():
        for s in range(0, len(items), per):
            part = items[s:s + per]; im = Image.new("RGB", (cols * T, ((len(part) + cols - 1) // cols) * (T + 24)), (40, 40, 40)); dr = ImageDraw.Draw(im)
            for i, (n, data, size, label) in enumerate(part):
                x, y = (i % cols) * T, (i // cols) * (T + 24); im.paste(Image.frombytes("RGB", size, data), (x, y))
                dr.text((x + 1, y + T - 1), f"{s + i} {n.split('.')[-1][-22:]}", fill=(255, 255, 0)); dr.text((x + 1, y + T + 10), label, fill=(120, 255, 120))
            im.save(os.path.join(a.outdir, f"{P}_{s // per}.png"))
        open(os.path.join(a.outdir, f"{P}.txt"), "w").write("".join(f"{i}\t{n}\t{label}\n" for i, (n, _, _, label) in enumerate(items)))
    print(f"{len(got)} textures in {len(by)} packages -> {a.outdir}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=("seed", "classes", "sheets", "train", "generate", "skins", "bake", "pack", "check")); ap.add_argument("outdir", nargs="?")
    ap.add_argument("--run", default=os.path.join(root, "build/ut/run469e")); ap.add_argument("--hd", default=os.environ.get("UT_HD") or os.path.expanduser("~/uthd/src/UT99-HD-Remastered-v4.1/Textures"))
    ap.add_argument("--skins", default=os.environ.get("UT_HD_SKINS") or os.path.expanduser("~/uthd/src/skins/Textures")); ap.add_argument("--out", default=os.path.join(root, "build/ut/hd"))
    ap.add_argument("--stock", action="store_true", help="no HD set: normal maps for the game's own level textures (HDTextures-stock)")
    ap.add_argument("--only"); ap.add_argument("--jobs", type=int, default=0); ap.add_argument("--nab"); ap.add_argument("--mesh", action="store_true"); ap.add_argument("--unlisted", action="store_true")
    a = ap.parse_args()
    if not os.path.isdir(os.path.join(a.run, "Textures")): sys.exit(f"no runtime at {a.run}: scripts/setup-runtime.sh")
    {"seed": seed, "classes": classes, "sheets": sheets, "train": train, "generate": generate, "skins": skins, "bake": bake, "pack": pack, "check": check}[a.cmd](a)


if __name__ == "__main__":
    main()
