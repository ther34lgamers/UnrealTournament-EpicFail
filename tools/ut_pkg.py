#!/usr/bin/env python3
"""Unreal Tournament packages changed in place for the HD packs (docs/HD_TEXTURES.md): a package with names and imports
added and some texture exports written again, everything else as it was. Used by gen_materials.py (bake, skins).

What stays, so that a changed package still joins servers that run the original (UPackageMap counts a package's names and objects
from its generation table, by the GUID): the GUID, the generation table, every name's index, every export's index. New names go
after the last name and new imports after the last import; neither is counted by any generation.

Two ways of writing:
  compact   packages of textures only (Texture, the procedural textures, Palette, Package; version 68 and later): every export is
            written again one after the other, as hd_cap.py does
  append    any other package (script packages with meshes, sounds and code, whose exports hold file offsets this tool does not
            read): the file as it is, the changed exports and the three tables added at its end; the old copies of the changed
            exports stay in the file unused
"""
import mmap, os, struct, sys
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, os.path.join(HERE, "../../../tools")); sys.path.insert(0, HERE)
import uepkg, hd_cap
from hd_cap import ci

PIXEL_PROPS = ("format", "usize", "vsize", "uclamp", "vclamp", "ubits", "vbits", "mipzero", "maxcolor", "bhascomp", "compformat", "drawscale")


class Mapped(uepkg.Package):
    """uepkg.Package over a memory map whatever the size (workers open many packages; nothing is read that is not used)."""
    def __init__(self, path):
        self.path = path
        with open(path, "rb") as f: self.data = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        r = uepkg.Reader(self.data)
        if r.u32() != uepkg.TAG: raise uepkg.PackageError("not an Unreal package")
        self.version = r.u16(); self.licensee = r.u16(); self.flags = r.u32()
        self.name_count, self.name_off = r.i32(), r.i32(); self.export_count, self.export_off = r.i32(), r.i32(); self.import_count, self.import_off = r.i32(), r.i32()
        if self.version < 60: raise uepkg.PackageError(f"version {self.version}")
        if self.version < 68: self.guid = ""; self.generations = []
        else:
            self.guid = self.data[r.p:r.p + 16].hex(); r.p += 16
            self.generations = [(r.i32(), r.i32()) for _ in range(r.i32())]
        self._read_tables()


def tags(p, ex):
    """The tagged properties of an export in order: ([(name, type, value, tag offset, value offset, end offset, array index)], offset after None, offset of None)."""
    r = uepkg.Reader(p.data, ex["offset"]); out = []
    while True:
        tag = r.p; name = p.names[r.ci()]
        if name == "None": return out, r.p, tag
        info = r.u8(); typ = info & 15; code = (info >> 4) & 7; arr = bool(info & 0x80); idx = 0
        if typ == 10: r.ci()
        size = {0: 1, 1: 2, 2: 4, 3: 12, 4: 16}.get(code)
        if size is None: size = r.u8() if code == 5 else r.u16() if code == 6 else r.u32()
        if arr and typ != 3:
            b = r.u8(); idx = b
            if b & 0x80:
                if b & 0x40: idx = ((b & 0x3F) << 24) | (r.u8() << 16) | (r.u8() << 8) | r.u8()
                else: idx = ((b & 0x7F) << 8) | r.u8()
        raw = r.d[r.p:r.p + size]; val = None
        if typ == 3: size = 0; val = arr
        elif typ == 1: val = raw[0]
        elif typ == 2: val = struct.unpack("<i", raw)[0]
        elif typ == 4: val = struct.unpack("<f", raw)[0]
        elif typ == 5: val = uepkg.Reader(r.d, r.p).ci()
        out.append((name, typ, val, tag, r.p, r.p + size, idx)); r.p += size


def full_name(p, ex):
    o = p.outer_path(ex); return (o + "." if o else "") + ex["name"]


def picture(p, ex, limit):
    """A texture's picture at its largest level of at most `limit` a side (the smallest there is, if all are larger):
    (RGBA uint8 array, (USize, VSize) of the first level), or None when it cannot be read (a procedural texture, no palette)."""
    import numpy as np
    from PIL import Image
    t = hd_cap.texture(p, ex)
    if t is None or p.class_name_of(ex["cls"]) != "Texture": return None
    pr, end, mips, comp, tail = t; fmt = pr["Format"][1] if "Format" in pr else 0
    if comp is not None and (pr["CompFormat"][1] if "CompFormat" in pr else 3) == 3: use, fmt = comp, 3
    else: use = mips
    if not use or not use[0][4]: return None
    pick = next((m for m in use if max(m[0], m[1]) <= limit), use[-1]); w, h, _, _, d = pick
    if fmt == 3:
        W, H = max(4, w), max(4, h)
        a = np.asarray(Image.frombytes("RGBA", (W, H), bytes(d[:W * H // 2]), "bcn", (1, "DXT1")))[:h, :w]
    elif fmt == 0:
        ref = pr["Palette"][1] if "Palette" in pr else 0
        if ref <= 0 or len(d) != w * h: return None
        pe = p.exports[ref - 1]; _, pend, _ = tags(p, pe); r = uepkg.Reader(p.data, pend); n = r.ci()
        pal = np.frombuffer(bytes(p.data[r.p:r.p + 4 * n]), np.uint8).reshape(n, 4).copy(); pal[:, 3] = 255
        if n < 256: pal = np.concatenate([pal, np.zeros((256 - n, 4), np.uint8)])
        if pr.get("bMasked", (3, False))[1]: pal[0, 3] = 0
        a = pal[np.frombuffer(bytes(d), np.uint8).reshape(h, w)]
    else: return None
    return a, (mips[0][0], mips[0][1])


class Edit:
    """A package being changed: names and imports added, exports replaced, then write()."""
    def __init__(self, path):
        self.p = p = Mapped(path); self.names = list(p.names); self.lower = {}
        for i, n in enumerate(p.names): self.lower.setdefault(n.lower(), i)
        r = uepkg.Reader(p.data, p.import_off); self.imports = []
        for _ in range(p.import_count): self.imports.append((r.ci(), r.ci(), r.i32(), r.ci()))
        self.import_end = r.p; self.blobs = {}
        r = uepkg.Reader(p.data, p.name_off)
        for _ in range(p.name_count):
            if p.version < 64: r.p = p.data.find(b"\x00", r.p) + 1
            else: r.fstring()
            r.u32()
        self.name_end = r.p

    def name(self, s):
        i = self.lower.get(s.lower())
        if i is None: i = self.lower[s.lower()] = len(self.names); self.names.append(s)
        return i

    def imp(self, class_package, class_name, outer, name):
        e = (self.name(class_package), self.name(class_name), outer, self.name(name))
        for i, x in enumerate(self.imports):
            if x == e: return -i - 1
        self.imports.append(e); return -len(self.imports)

    def obj_prop(self, name, ref):
        v = ci(ref); code = {1: 0, 2: 1, 4: 2}.get(len(v))
        return ci(self.name(name)) + (bytes((0x55, len(v))) if code is None else bytes((0x05 | (code << 4),))) + v

    def byte_prop(self, name, v): return ci(self.name(name)) + bytes((0x01, v))
    def int_prop(self, name, v): return ci(self.name(name)) + b"\x22" + struct.pack("<i", v)
    def float_prop(self, name, v): return ci(self.name(name)) + b"\x24" + struct.pack("<f", v)

    def texture(self, index, add=b"", drop=(), mips=None):
        """Replace export `index` (a Texture) by itself with the properties named in `drop` taken out, `add` put before None, and
        its Mips (and CompMips) replaced by `mips` if given ([(w, h, ubits, vbits, data)] or a function that returns it; CompMips are then
        dropped: drop bHasComp)."""
        p = self.p; ex = p.exports[index]; tg, end, none = tags(p, ex); drop = {d.lower() for d in drop}
        head = bytearray(); at = ex["offset"]
        for name, typ, val, tag, vo, eo, idx in tg:
            if name.lower() in drop: head += p.data[at:tag]; at = eo
        head += p.data[at:none] + add + p.data[none:end]                          # (its own None: a package may have several)
        version = p.version

        def blob(pos, head=bytes(head), mips=mips):
            t = hd_cap.texture(p, ex); own, comp, tail = t[2], t[3], t[4]              # read when written: a package's levels are never all in memory
            if mips is not None: own, comp = (mips() if callable(mips) else mips), None
            b = bytearray(head); b += hd_cap.write_mips(own, pos + len(b), version)
            if comp is not None: b += hd_cap.write_mips(comp, pos + len(b), version)
            return bytes(b + tail)
        self.blobs[index] = blob

    def write(self, out):
        p = self.p; classes = {p.class_name_of(e["cls"]) for e in p.exports if e["size"] > 0}
        compact = p.version >= 68 and classes <= set(hd_cap.TEXTURES) | {"Palette", "Package"}
        names = bytearray(p.data[p.name_off:self.name_end])
        for n in self.names[p.name_count:]:
            e = n.encode("latin-1") + b"\0"; names += (ci(len(e)) if p.version >= 64 else b"") + e + struct.pack("<I", 0x70010)
        imports = bytearray(p.data[p.import_off:self.import_end])
        for a, b, o, n in self.imports[p.import_count:]: imports += ci(a) + ci(b) + struct.pack("<i", o) + ci(n)
        tmp = out + ".tmp"; where = []
        with open(tmp, "wb") as f:
            if compact:
                head_end = 36 + 16 + 4 + 8 * len(p.generations); f.write(p.data[:head_end]); name_off = f.tell(); f.write(names); import_off = f.tell(); f.write(imports)
                for i, ex in enumerate(p.exports):
                    if ex["size"] <= 0: where.append((0, 0)); continue
                    pos = f.tell(); cls = p.class_name_of(ex["cls"])
                    if i not in self.blobs and cls in hd_cap.TEXTURES: self.texture(i)        # its mips hold file offsets
                    b = self.blobs[i](pos) if i in self.blobs else p.data[ex["offset"]:ex["offset"] + ex["size"]]
                    f.write(b); where.append((len(b), pos))
            else:
                f.write(p.data[:]); name_off = f.tell(); f.write(names); import_off = f.tell(); f.write(imports)
                for i, ex in enumerate(p.exports):
                    if i in self.blobs: pos = f.tell(); b = self.blobs[i](pos); f.write(b); where.append((len(b), pos))
                    else: where.append((ex["size"], ex["offset"]))
            r = uepkg.Reader(p.data, p.export_off); table = bytearray()
            for i in range(p.export_count):
                s = r.p; r.ci(); r.ci(); r.i32(); r.ci(); r.u32(); front = p.data[s:r.p]; size = r.ci()
                if size > 0: r.ci()
                size, off = where[i]; table += front + ci(size) + (ci(off) if size > 0 else b"")
            export_off = f.tell(); f.write(table)
            f.seek(12); f.write(struct.pack("<iiiiii", len(self.names), name_off, p.export_count, export_off, len(self.imports), import_off))
        os.replace(tmp, out); return "compact" if compact else "append"


def resolve_import(p, ref):
    """Package.Group.Name of an import reference (negative)."""
    parts = []
    while ref < 0:
        im = p.imports[-ref - 1]; parts.append(im["name"]); ref = im["package"]
    return ".".join(reversed(parts))
