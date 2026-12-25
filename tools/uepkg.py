#!/usr/bin/env python3
"""Minimal read-only Unreal Engine 1 package (.u/.unr/.nrf/.utx/.uax) reader.

Purpose: extract embedded UnrealScript source (TextBuffer exports) without running
any game code -- the same result `ucc batchexport <pkg> class uc` produces.

Format notes (UT-lineage, file version 68, licensee 0):
  header: tag u32 0x9E2A83C1, ver u16, licensee u16, flags u32,
          name_count/offset, export_count/offset, import_count/offset (i32 each),
          guid[16], generation_count i32, generations[count] of (export_count i32, name_count i32)
  name:   FString (compact-index length incl. NUL; negative => UTF-16) + flags u32
  export: class(ci) super(ci) package(i32) name(ci) flags(u32) size(ci) [offset(ci) if size>0]
  import: class_package(ci) class_name(ci) package(i32) object_name(ci)
  ci = Unreal "compact index" (sign bit 7, more bit 6 on first byte; more bit 7 afterwards)

Usage:
  python3 -I tools/uepkg.py info   <pkg>
  python3 -I tools/uepkg.py export-scripts <pkg.u> <out_dir>   # writes <out_dir>/<Package>/Classes/<Class>.uc
"""
import mmap
import os
import re
import struct
import sys

TAG = 0x9E2A83C1


class PackageError(Exception):
    pass


class Reader:
    def __init__(self, data, pos=0):
        self.d = data
        self.p = pos

    def u8(self):
        v = self.d[self.p]
        self.p += 1
        return v

    def u16(self):
        v = struct.unpack_from("<H", self.d, self.p)[0]
        self.p += 2
        return v

    def u32(self):
        v = struct.unpack_from("<I", self.d, self.p)[0]
        self.p += 4
        return v

    def i32(self):
        v = struct.unpack_from("<i", self.d, self.p)[0]
        self.p += 4
        return v

    def ci(self):
        b = self.u8()
        neg = bool(b & 0x80)
        val = b & 0x3F
        if b & 0x40:
            shift = 6
            while True:
                b = self.u8()
                val |= (b & 0x7F) << shift
                shift += 7
                if not (b & 0x80):
                    break
        return -val if neg else val

    def fstring(self):
        n = self.ci()
        if n == 0:
            return ""
        if n > 0:
            raw = self.d[self.p:self.p + n]
            self.p += n
            return raw.rstrip(b"\x00").decode("latin-1")
        n = -n
        raw = self.d[self.p:self.p + n * 2]
        self.p += n * 2
        return raw.decode("utf-16-le").rstrip("\x00")


class Package:
    def __init__(self, path):
        self.path = path
        with open(path, "rb") as f:
            big = os.fstat(f.fileno()).st_size > 1 << 28          # (a texture package of hundreds of MB: mapped, shared by processes)
            self.data = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) if big else f.read()
        r = Reader(self.data)
        if r.u32() != TAG:
            raise PackageError("not an Unreal package (bad tag)")
        self.version = r.u16()
        self.licensee = r.u16()
        self.flags = r.u32()
        self.name_count, self.name_off = r.i32(), r.i32()
        self.export_count, self.export_off = r.i32(), r.i32()
        self.import_count, self.import_off = r.i32(), r.i32()
        if self.version < 60:
            raise PackageError(f"unsupported file version {self.version} (reader targets >= 60)")
        if self.version < 68:          # Unreal 1 (60-67): a heritage table instead of the GUID and generations
            self.guid = ""; self.generations = []
        else:
            self.guid = self.data[r.p:r.p + 16].hex()
            r.p += 16
            gens = r.i32()
            self.generations = [(r.i32(), r.i32()) for _ in range(gens)]
        self._read_tables()

    def _read_tables(self):
        r = Reader(self.data, self.name_off)
        self.names = []
        for _ in range(self.name_count):
            if self.version < 64:      # NUL-terminated, no length
                e = self.data.find(b"\x00", r.p); self.names.append(self.data[r.p:e].decode("latin-1")); r.p = e + 1
            else:
                self.names.append(r.fstring())
            r.u32()  # name flags
        r = Reader(self.data, self.import_off)
        self.imports = []
        for _ in range(self.import_count):
            cp, cn, pkg, on = r.ci(), r.ci(), r.i32(), r.ci()
            self.imports.append(dict(class_package=self.names[cp], class_name=self.names[cn],
                                     package=pkg, name=self.names[on]))
        r = Reader(self.data, self.export_off)
        self.exports = []
        for _ in range(self.export_count):
            cls, sup, pkg, name, flags = r.ci(), r.ci(), r.i32(), r.ci(), r.u32()
            # OldUnreal 227 (licensee 227): an object saved as a difference from a template has flag 0x100 and the template's
            # reference before the size (a reader without it loses its place there: UnrealShare.u, 247 exports from the end)
            arch = r.i32() if self.licensee == 227 and flags & 0x100 else 0
            size = r.ci()
            off = r.ci() if size > 0 else 0
            self.exports.append(dict(cls=cls, super=sup, package=pkg, name=self.names[name],
                                     flags=flags, size=size, offset=off, arch=arch))

    def class_name_of(self, ref):
        if ref < 0:
            return self.imports[-ref - 1]["name"]
        if ref > 0:
            return self.exports[ref - 1]["name"]
        return "Class"

    def outer_path(self, ex):
        parts = []
        pkg = ex["package"]
        while pkg > 0:
            e = self.exports[pkg - 1]
            parts.append(e["name"])
            pkg = e["package"]
        return ".".join(reversed(parts))

    def text_buffers(self):
        """Yield (name, outer_path, text) for every TextBuffer export."""
        for ex in self.exports:
            if self.class_name_of(ex["cls"]) != "TextBuffer" or ex["size"] <= 0:
                continue
            r = Reader(self.data, ex["offset"])
            # tagged-property block of the UObject base: a lone 'None' terminator
            while True:
                n = r.ci()
                if self.names[n] == "None":
                    break
                raise PackageError(f"unexpected property '{self.names[n]}' in TextBuffer {ex['name']}")
            r.i32()  # Pos
            r.i32()  # Top
            yield ex["name"], self.outer_path(ex), r.fstring()


def cmd_info(path):
    p = Package(path)
    kinds = {}
    for ex in p.exports:
        k = p.class_name_of(ex["cls"])
        kinds[k] = kinds.get(k, 0) + 1
    print(f"{os.path.basename(path)}: version={p.version} licensee={p.licensee} flags=0x{p.flags:08x} "
          f"names={p.name_count} exports={p.export_count} imports={p.import_count} guid={p.guid}")
    for k, v in sorted(kinds.items(), key=lambda kv: -kv[1])[:12]:
        print(f"  {v:6d}  {k}")


def cmd_export_scripts(path, out_dir):
    p = Package(path)
    pkg_name = os.path.splitext(os.path.basename(path))[0]
    dest = os.path.join(out_dir, pkg_name, "Classes")
    count = 0
    for _name, outer, text in p.text_buffers():
        # the TextBuffer is named "ScriptText"; its outer object is the class. Packages saved by early
        # Unreal 1 builds (Klingon Honor Guard's Klingons.u, its v1.0 Engine.u) keep the buffers at top
        # level as TextBuffer<N>: the class is then named only by the text's own `class X` line.
        cls = outer.split(".")[-1] if outer else _name
        if not outer and re.fullmatch(r"TextBuffer\d*", _name, re.I):   # (other top-level buffers keep their own name)
            m = re.search(r"^\s*class\s+(\w+)", re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S), re.M | re.I)
            if m:
                cls = m.group(1)
        if not text.strip() or not cls:
            continue
        os.makedirs(dest, exist_ok=True)
        with open(os.path.join(dest, cls + ".uc"), "w", encoding="latin-1", newline="") as f:
            f.write(text)
        count += 1
    print(f"{pkg_name}: {count} classes -> {dest}" if count else f"{pkg_name}: no script text")
    return count


def main(argv):
    if len(argv) >= 3 and argv[1] == "info":
        cmd_info(argv[2])
    elif len(argv) == 4 and argv[1] == "export-scripts":
        cmd_export_scripts(argv[2], argv[3])
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
