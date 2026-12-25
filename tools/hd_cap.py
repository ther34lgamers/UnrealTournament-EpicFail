#!/usr/bin/env python3
"""Unreal Tournament HD textures: packs with a largest side, from HD packages that load in 469e as they are. docs/HD_TEXTURES.md.

  hd_cap.py scan  <package> ...                       counts: classes, formats, largest sides, mip chains
  hd_cap.py cap   --limit N --out DIR <package> ...   each package with every texture's mips cut to sides of at most N
  hd_cap.py check [--limit N] [--orig DIR] <package> ...   every export reads back to its last byte; sizes against the original's

The HD packages (AHaigh's set, Lightning Hunter's skins) hold their pictures as BC1 in Mips (or bHasComp + CompMips) with USize/VSize
the picture's size and DrawScale = original size / picture size, which is what keeps every surface's mapping. Cutting a level
therefore halves USize, VSize, UClamp, VClamp, takes one from UBits and VBits and doubles DrawScale; the compressed blocks of the
levels kept are copied, nothing is encoded again. The package keeps its name, GUID, names, imports and the order of its exports.
"""
import argparse, os, struct, sys
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, os.path.join(HERE, "../../../tools"))
import uepkg

FORMATS = {0: "P8", 3: "BC1", 7: "BC3", 12: "BC7"}
PROCEDURAL = ("FireTexture", "WetTexture", "WaveTexture", "IceTexture", "FluidTexture", "ScriptedTexture")   # never cut; data after the mips kept
TEXTURES = ("Texture",) + PROCEDURAL


def ci(v):
    a = abs(v); b = a & 0x3F; a >>= 6; first = b | (0x80 if v < 0 else 0) | (0x40 if a else 0); out = [first]
    while a: b = a & 0x7F; a >>= 7; out.append(b | (0x80 if a else 0))
    return bytes(out)


def props(p, ex):
    """Tagged properties of an export: ({name: (type, value, value offset, tag offset, end offset)}, offset after None)."""
    r = uepkg.Reader(p.data, ex["offset"]); out = {}
    while True:
        tag = r.p; name = p.names[r.ci()]
        if name == "None": return out, r.p
        info = r.u8(); typ = info & 15; code = (info >> 4) & 7; arr = bool(info & 0x80)
        if typ == 10: r.ci()
        size = {0: 1, 1: 2, 2: 4, 3: 12, 4: 16}.get(code)
        if size is None: size = r.u8() if code == 5 else r.u16() if code == 6 else r.u32()
        if arr and typ != 3:
            b = r.u8()
            if b & 0x80: r.p += 3 if b & 0x40 else 1
        raw = r.d[r.p:r.p + size]; val = None
        if typ == 3: size = 0; val = arr
        elif typ == 1: val = raw[0]
        elif typ == 2: val = struct.unpack("<i", raw)[0]
        elif typ == 4: val = struct.unpack("<f", raw)[0]
        elif typ == 5: val = uepkg.Reader(r.d, r.p).ci()
        out[name] = (typ, val, r.p, tag, r.p + size); r.p += size


def read_mips(p, r):
    out = []
    for _ in range(r.ci()):
        if p.version >= 63: stop = r.i32()
        n = r.ci(); d = bytes(r.d[r.p:r.p + n]); r.p += n
        if p.version >= 63 and stop != r.p: raise ValueError(f"skip offset {stop}, data ends at {r.p}")
        out.append((r.i32(), r.i32(), r.u8(), r.u8(), d))
    return out


def write_mips(mips, pos, version):
    out = bytearray(ci(len(mips)))
    for w, h, ub, vb, d in mips:
        n = ci(len(d))
        if version >= 63: out += struct.pack("<i", pos + len(out) + 4 + len(n) + len(d))
        out += n + d + struct.pack("<iiBB", w, h, ub, vb)
    return bytes(out)


def texture(p, ex):
    """A texture export: (props, [Mips], [CompMips] or None, tail bytes), or None for another class."""
    cls = p.class_name_of(ex["cls"])
    if cls not in TEXTURES or ex["size"] <= 0: return None
    pr, end = props(p, ex); r = uepkg.Reader(p.data, end); mips = read_mips(p, r); comp = None
    if pr.get("bHasComp", (3, False))[1]: comp = read_mips(p, r)
    return pr, end, mips, comp, bytes(p.data[r.p:ex["offset"] + ex["size"]])


def mip_bytes(fmt, w, h):
    return max(1, (w + 3) // 4) * max(1, (h + 3) // 4) * (8 if fmt == 3 else 16) if fmt in (3, 7, 12) else w * h


def cap(path, limit, out):
    """Write the package with every texture cut to `limit`. -> (textures, cut, could not cut [names])"""
    p = uepkg.Package(path)
    if p.version < 63: raise ValueError(f"{path}: version {p.version}")
    head_end = 36 + 16 + 4 + 8 * struct.unpack_from("<i", p.data, 52)[0]
    # the name and import tables as they are
    r = uepkg.Reader(p.data, p.name_off)
    for _ in range(p.name_count):
        if p.version < 64: r.p = p.data.find(b"\x00", r.p) + 1
        else: r.fstring()
        r.u32()
    names = bytes(p.data[p.name_off:r.p])
    r = uepkg.Reader(p.data, p.import_off)
    for _ in range(p.import_count): r.ci(); r.ci(); r.i32(); r.ci()
    imports = bytes(p.data[p.import_off:r.p])
    data = bytearray(p.data[:head_end]); name_off = len(data); data += names; import_off = len(data); data += imports
    n = ncut = 0; stuck = []; where = []
    for ex in p.exports:
        if ex["size"] <= 0: where.append((0, 0)); continue
        cls = p.class_name_of(ex["cls"]); pos = len(data)
        if cls in ("Palette", "Package"): blob = bytes(p.data[ex["offset"]:ex["offset"] + ex["size"]])
        elif cls in TEXTURES:
            pr, end, mips, comp, tail = texture(p, ex); n += 1
            if tail and cls == "Texture": raise ValueError(f"{ex['name']}: {len(tail)} bytes after the mips")
            k = sum(1 for m in mips if max(m[0], m[1]) > limit)
            if cls != "Texture" or pr.get("Format", (1, 0))[1] != 3:      # procedural textures and what they read (8-bit) stay
                if k: stuck.append(ex["name"] + " (8-bit)")
                k = 0
            if comp is not None:
                if len(comp) != len(mips) or any(a[:2] != b[:2] for a, b in zip(mips, comp)): raise ValueError(f"{ex['name']}: Mips and CompMips differ in sizes")
            if k >= len(mips): stuck.append(ex["name"]); k = 0
            head = bytearray(p.data[ex["offset"]:end]); base = ex["offset"]
            if k:
                ncut += 1
                def put(name, fmt, f):
                    if name not in pr: return False
                    typ, val, at = pr[name][:3]; struct.pack_into(fmt, head, at - base, f(val)); return True
                for nm in ("USize", "VSize"):
                    if not put(nm, "<i", lambda v: v >> k): raise ValueError(f"{ex['name']}: no {nm}")
                for nm in ("UClamp", "VClamp"): put(nm, "<i", lambda v: max(1, v >> k))
                for nm in ("UBits", "VBits"):
                    put(nm, "<B", lambda v: v - k)
                if not put("DrawScale", "<f", lambda v: v * (1 << k)):
                    # no DrawScale (1.0): add the property before None. name index of DrawScale must exist
                    try: di = [x.lower() for x in p.names].index("drawscale")
                    except ValueError: raise ValueError(f"{ex['name']}: needs DrawScale and the package has no such name")
                    none = len(head) - (end - pr_none_start(p, ex, end)); head = head[:none] + ci(di) + b"\x24" + struct.pack("<f", float(1 << k)) + head[none:]
            blob = bytearray(head); blob += write_mips(mips[k:], pos + len(blob), p.version)
            if comp is not None: blob += write_mips(comp[k:], pos + len(blob), p.version)
            blob += tail
        else: raise ValueError(f"{ex['name']}: class {cls} is not handled")
        data += blob; where.append((len(blob), pos))
    r = uepkg.Reader(p.data, p.export_off); table = bytearray()
    for i in range(p.export_count):
        s = r.p; r.ci(); r.ci(); r.i32(); r.ci(); r.u32(); front = p.data[s:r.p]; size = r.ci()
        if size > 0: r.ci()
        size, off = where[i]; table += front + ci(size) + (ci(off) if size > 0 else b"")
    export_off = len(data); data += table
    struct.pack_into("<i", data, 16, name_off); struct.pack_into("<i", data, 24, export_off); struct.pack_into("<i", data, 32, import_off)
    tmp = out + ".tmp"
    with open(tmp, "wb") as f: f.write(data)
    os.replace(tmp, out); return n, ncut, stuck


def pr_none_start(p, ex, end):
    """Offset of the None tag that ends the export's properties."""
    r = uepkg.Reader(p.data, ex["offset"]); last = r.p
    while r.p < end:
        last = r.p; name = p.names[r.ci()]
        if name == "None": return last
        r.p = props_skip(p, r)
    raise ValueError("no None")


def props_skip(p, r):
    info = r.u8(); typ = info & 15; code = (info >> 4) & 7; arr = bool(info & 0x80)
    if typ == 10: r.ci()
    size = {0: 1, 1: 2, 2: 4, 3: 12, 4: 16}.get(code)
    if size is None: size = r.u8() if code == 5 else r.u16() if code == 6 else r.u32()
    if arr and typ != 3:
        b = r.u8()
        if b & 0x80: r.p += 3 if b & 0x40 else 1
    return r.p + (0 if typ == 3 else size)


def shown(pr):
    """The size a texture is mapped at: USize * DrawScale."""
    s = pr["DrawScale"][1] if "DrawScale" in pr else 1.0
    return pr["USize"][1] * s, pr["VSize"][1] * s


def check(path, limit=None, orig=None):
    p = uepkg.Package(path); n = big = 0; bad = []; op = None
    if orig:
        cand = [f for f in os.listdir(orig) if f.lower() == os.path.basename(path).lower()]
        if cand: op = uepkg.Package(os.path.join(orig, cand[0])); osz = {}
        if op:
            for ex in op.exports:
                t = texture(op, ex)
                if t: osz[ex["name"].lower()] = shown(t[0])
    for ex in p.exports:
        cls = p.class_name_of(ex["cls"])
        if ex["size"] <= 0 or cls in ("Palette", "Package"): continue
        t = texture(p, ex)
        if t is None: raise ValueError(f"{ex['name']}: class {cls}")
        pr, end, mips, comp, tail = t; n += 1
        if tail and cls == "Texture": raise ValueError(f"{ex['name']}: {len(tail)} bytes left")
        fmt = pr["Format"][1] if "Format" in pr else 0; us, vs = pr["USize"][1], pr["VSize"][1]
        if mips[0][:2] != (us, vs): raise ValueError(f"{ex['name']}: first mip {mips[0][:2]}, size {us}x{vs}")
        for nm, v in (("UBits", us), ("VBits", vs)):
            if nm in pr and 1 << pr[nm][1] != v: raise ValueError(f"{ex['name']}: {nm} {pr[nm][1]} for {v}")
        w, h = us, vs
        for a, b, ub, vb, d in mips:
            if (a, b) != (w, h) or (1 << ub, 1 << vb) != (a, b) or (len(d) != mip_bytes(fmt, a, b) and not (cls != "Texture" and not d)): raise ValueError(f"{ex['name']}: mip {a}x{b}, {len(d)} bytes, format {fmt}")
            w, h = max(1, w // 2), max(1, h // 2)
        if comp is not None:
            cf = pr["CompFormat"][1] if "CompFormat" in pr else 3; w, h = comp[0][:2]
            for a, b, ub, vb, d in comp:
                if (a, b) != (w, h) or len(d) != mip_bytes(cf, a, b): raise ValueError(f"{ex['name']}: comp mip {a}x{b}, {len(d)} bytes")
                w, h = max(1, w // 2), max(1, h // 2)
        if limit and max(us, vs) > limit: big += 1; bad.append(f"{ex['name']} {us}x{vs} over the limit")
        if op is not None:
            o = osz.get(ex["name"].lower())
            if o is None: bad.append(f"{ex['name']} not in the original")
            elif o != shown(pr): bad.append(f"{ex['name']} maps at {shown(pr)}, the original at {o}")
    return n, bad


def scan(paths):
    from collections import Counter
    cls = Counter(); fmt = Counter(); side = Counter(); chain = Counter(); comp = 0; single = []
    for path in paths:
        p = uepkg.Package(path)
        for ex in p.exports:
            if ex["size"] <= 0: continue
            c = p.class_name_of(ex["cls"]); cls[c] += 1
            if c not in TEXTURES: continue
            pr, end, mips, cm, tail = texture(p, ex); f = pr["Format"][1] if "Format" in pr else 0
            fmt[FORMATS.get(f, f)] += 1; side[max(mips[0][:2])] += 1; chain["full" if mips[-1][:2] == (1, 1) else f"{len(mips)} levels"] += 1; comp += cm is not None
            if len(mips) == 1 and max(mips[0][:2]) > 1024: single.append(f"{os.path.basename(path)}:{ex['name']} {mips[0][0]}x{mips[0][1]}")
    print("classes", dict(cls)); print("formats", dict(fmt)); print("largest side", dict(sorted(side.items()))); print("chains", dict(chain)); print("with CompMips", comp)
    print("one level and over 1024:", len(single)); [print("  ", s) for s in single[:40]]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=("scan", "cap", "check")); ap.add_argument("args", nargs="+"); ap.add_argument("--limit", type=int); ap.add_argument("--out"); ap.add_argument("--orig")
    a = ap.parse_args()
    if a.cmd == "scan": return scan(a.args)
    if a.cmd == "check":
        tot = nb = 0
        for f in a.args:
            n, bad = check(f, a.limit, a.orig); tot += n; nb += len(bad)
            for b in bad: print(f"{os.path.basename(f)}: {b}")
        print(f"{len(a.args)} packages, {tot} textures read to the last byte, {nb} remarks"); return
    os.makedirs(a.out, exist_ok=True); total = 0
    for f in a.args:
        o = os.path.join(a.out, os.path.basename(f)); n, k, stuck = cap(f, a.limit, o); total += os.path.getsize(o)
        print(f"{os.path.basename(f)}: {k} of {n} cut, {os.path.getsize(o) / 1e6:.0f} MB" + (f"; cannot cut {stuck}" if stuck else ""), flush=True)
    print(f"{total / 1e9:.2f} GB -> {a.out}")


if __name__ == "__main__": main()
