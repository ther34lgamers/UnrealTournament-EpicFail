#!/usr/bin/env python3
"""Hooks for non-virtual functions of OldUnreal's statically linked macOS executables, patched in on disk.

On Linux a preloaded library replaces engine functions by defining their symbols (interposition), on Windows by writing a
jump over their first instructions at run time. Neither works in a macOS app: its engine is one executable, whose internal
calls are direct, and a process that writes to its own code pages is killed (Apple silicon and Rosetta alike, tested
2026-12-13). So the jumps are written into the file, before the app is signed again:

  arm64:  adrp x16, slot@PAGE; ldr x16, [x16, slot@PAGEOFF]; br x16      (12 bytes: the function's first 3 instructions)
  x86-64: jmp qword ptr [rip + slot]                                       (6 bytes; the instructions it covers, nop-padded)

Each slot is 8 bytes in the unused tail of the writable __DATA segment (mapped, zero, referenced by nothing else). A
library sets the slot to its replacement at start (DS9Boot: src/native/common/MacHooks.h); until then a slot is 0 and the
function must not be called (the hooks' library is inserted before the executable runs). The instructions a jump covers are
written out as a trampoline (they run, then a jump back to the rest of the function): the original, callable. A function
whose covered instructions use the PC otherwise (adrp, adr, b, bl, literal loads, rip-relative operands, x86 jumps) or that
is shorter than the jump is refused. arm64 conditional branches (tbz, tbnz, cbz, cbnz, b.cond: a quick early return) are
relocated: in the trampoline they branch to a jump through a word the library sets to their target (MacHookAux_*).

  mac_hook_patch.py <executable> --symbols <file> [--symbols-list a,b] --table <out.h> --asm <out.S> [--name ID] [--check]

<file>: one mangled C++ name per line (without Mach-O's leading underscore; # comments). A name the executable lacks is
skipped (reported). Every slice (thin or universal: x86_64 and arm64) is patched; <executable>.orig keeps the original.
--table / --asm append this executable's hooks to the generated table and trampolines (one pair for several executables:
run once per executable; --name tells them apart, the slice's LC_UUID tells the library which one it runs in). --check only
reports. A patched executable is recognised (its jump at a site) and left as it is. Needs capstone.
"""
import argparse, os, shutil, struct, sys
import capstone

CPU = {0x01000007: "x86_64", 0x0100000C: "arm64"}


def slices(d):
    if d[:4] == b"\xca\xfe\xba\xbe":
        n = struct.unpack_from(">I", d, 4)[0]
        return [(CPU.get(struct.unpack_from(">i", d, 8 + 20 * i)[0]), *struct.unpack_from(">II", d, 8 + 20 * i + 8)) for i in range(n)]
    if d[:4] == b"\xcf\xfa\xed\xfe":
        return [(CPU.get(struct.unpack_from("<i", d, 4)[0]), 0, len(d))]
    raise SystemExit("not a 64-bit Mach-O file")


class Slice:
    def __init__(self, d, arch, base, size):
        self.d, self.arch, self.base, self.size = d, arch, base, size
        s = d[base:base + size]; ncmds = struct.unpack_from("<I", s, 16)[0]; o = 32
        self.segs = []; self.secs = []; self.uuid = None; self.syms = {}
        symoff = nsyms = stroff = 0
        for _ in range(ncmds):
            cmd, csize = struct.unpack_from("<II", s, o)
            if cmd == 0x19:                                                     # LC_SEGMENT_64
                name = s[o + 8:o + 24].rstrip(b"\0").decode()
                vmaddr, vmsize, fileoff, filesize, maxprot, initprot, nsect = struct.unpack_from("<QQQQiiI", s, o + 24)
                self.segs.append((name, vmaddr, vmsize, fileoff, filesize, initprot))
                for k in range(nsect):
                    so = o + 72 + 80 * k
                    addr, ssize, soff = struct.unpack_from("<QQI", s, so + 32)
                    self.secs.append((s[so + 16:so + 32].rstrip(b"\0").decode(), s[so:so + 16].rstrip(b"\0").decode(), addr, ssize, soff))
            elif cmd == 0x1B:                                                   # LC_UUID
                self.uuid = s[o + 8:o + 24]
            elif cmd == 0x2:                                                    # LC_SYMTAB
                symoff, nsyms, stroff = struct.unpack_from("<III", s, o + 8)
            o += csize
        for i in range(nsyms):
            strx, ntype, sect, desc, value = struct.unpack_from("<IBBHQ", s, symoff + 16 * i)
            if ntype & 0xE0 or (ntype & 0x0E) != 0x0E or not sect: continue     # defined in a section, not a debug entry
            j = stroff + strx; name = s[j:s.index(b"\0", j)].decode("latin-1")
            if name.startswith("_"): self.syms.setdefault(name[1:], value)
        self.funcs = sorted(v for v in self.syms.values() if self.text(v))

    def text(self, va):
        return any(seg == "__TEXT" and sec == "__text" and addr <= va < addr + size for seg, sec, addr, size, _ in self.secs)

    def off(self, va):
        for name, vmaddr, vmsize, fileoff, filesize, _ in self.segs:
            if vmaddr <= va < vmaddr + filesize: return self.base + fileoff + va - vmaddr
        raise SystemExit(f"{va:#x} is not in the file")

    def slot_area(self):
        """(first free address, end) of the tail of the writable __DATA segment, after its last section."""
        for name, vmaddr, vmsize, fileoff, filesize, initprot in self.segs:
            if name == "__DATA" and initprot & 2:
                end = max(addr + size for seg, sec, addr, size, _ in self.secs if seg == "__DATA")
                return (end + 63) & ~63, vmaddr + vmsize
        raise SystemExit("no writable __DATA segment")


def covered(sl, va, need):
    """The instructions at va that a jump of `need` bytes covers: (length, [(bytes, mnemonic, operands, branch target)]) or
    (None, why). arm64 conditional branches (tbz, tbnz, cbz, cbnz, b.cond) are allowed: the trampoline relocates them."""
    mode = (capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM) if sl.arch == "arm64" else (capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md = capstone.Cs(*mode); md.detail = True
    nxt = next((f for f in sl.funcs if f > va), None)
    if nxt is not None and nxt - va < need: return None, f"shorter than the jump ({nxt - va} bytes)"
    o = sl.off(va); code = sl.d[o:o + 32]; n = 0; out = []
    for ins in md.disasm(code, va):
        if n >= need: break
        target = None
        if sl.arch == "arm64":
            m = ins.mnemonic
            if m in ("tbz", "tbnz", "cbz", "cbnz") or m.startswith("b."):
                target = ins.operands[-1].imm
                if va <= target < va + need: return None, f"{m} {ins.op_str} into the covered bytes"
            elif m in ("adrp", "adr", "b", "bl", "br", "blr", "ret") or any(op.type == capstone.arm64.ARM64_OP_IMM for op in ins.operands) and m.startswith(("ldr", "prfm")) and "[" not in ins.op_str:
                return None, f"{m} {ins.op_str} at +{n}"
        else:
            g = set(ins.groups)
            if g & {capstone.CS_GRP_JUMP, capstone.CS_GRP_CALL, capstone.CS_GRP_RET, capstone.CS_GRP_BRANCH_RELATIVE}:
                return None, f"{ins.mnemonic} {ins.op_str} at +{n}"
            for op in ins.operands:
                if op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP:
                    return None, f"{ins.mnemonic} {ins.op_str} (rip-relative) at +{n}"
        out.append((bytes(ins.bytes), ins.mnemonic, ins.op_str, target)); n += ins.size
    if n < need: return None, "undecodable instructions"
    return n, out


def jump(sl, va, slot):
    if sl.arch == "arm64":
        page = (slot >> 12) - (va >> 12)
        adrp = 0x90000000 | ((page & 3) << 29) | (((page >> 2) & 0x7FFFF) << 5) | 16
        ldr = 0xF9400000 | (((slot & 0xFFF) >> 3) << 10) | (16 << 5) | 16
        return struct.pack("<III", adrp, ldr, 0xD61F0200)                      # br x16
    return b"\xff\x25" + struct.pack("<i", slot - (va + 6))


def main():
    ap = argparse.ArgumentParser(description="Hooks patched into a statically linked macOS executable")
    ap.add_argument("exe"); ap.add_argument("--symbols"); ap.add_argument("--symbols-list", default="")
    ap.add_argument("--table"); ap.add_argument("--asm"); ap.add_argument("--name", default=None); ap.add_argument("--check", action="store_true")
    a = ap.parse_args()
    names = [n.strip() for n in a.symbols_list.split(",") if n.strip()]
    if a.symbols:
        names += [l.split("#")[0].strip() for l in open(a.symbols) if l.split("#")[0].strip()]
    ident = a.name or os.path.basename(a.exe)
    d = bytearray(open(a.exe, "rb").read()); changed = False; table = []; asm = {"arm64": [], "x86_64": []}
    for arch, base, size in slices(d):
        sl = Slice(d, arch, base, size)
        need = 12 if arch == "arm64" else 6
        start, end = sl.slot_area(); slot = start
        rows = []
        for i, name in enumerate(names):
            va = sl.syms.get(name)
            if va is None or not sl.text(va):
                print(f"{arch}: {name}: not in {ident}"); continue
            if slot + 8 > end: raise SystemExit(f"{arch}: no room for more slots in __DATA ({end - start} bytes)")
            o = sl.off(va); j = jump(sl, va, slot)
            orig_path = a.exe + ".orig"
            if bytes(d[o:o + len(j)]) == j:                                      # patched before: the covered bytes from .orig
                if not os.path.exists(orig_path): raise SystemExit(f"{name}: patched, and no {orig_path}")
                od = open(orig_path, "rb").read(); n, cov = covered(Slice(od, arch, base, size), va, need)
                state = "patched"
            else:
                n, cov = covered(sl, va, need); state = "to patch"
            if n is None: raise SystemExit(f"{arch}: {name}: cannot hook: {cov}")
            print(f"{arch}: {name} at {va:#x}: {state}, slot {slot:#x}, {n} bytes moved")
            if state == "to patch" and not a.check:
                d[o:o + n] = j + (b"\x90" * (n - len(j)) if arch == "x86_64" else b""); changed = True
            rows.append((name, va, slot, n, cov, j))
            slot += 8
        table.append((arch, sl.uuid, rows))
    if a.check: return
    if changed:
        if not os.path.exists(a.exe + ".orig"): shutil.copy2(a.exe, a.exe + ".orig")
        open(a.exe, "wb").write(d)
    # the library's table and trampolines (appended: one pair for every executable)
    if a.table:
        new = not os.path.exists(a.table) or os.path.getsize(a.table) == 0
        with open(a.table, "a") as t:
            if new:
                t.write("// Generated by tools/macos/mac_hook_patch.py: the hooks patched into OldUnreal's macOS executables.\n"
                        "// { executable, slice UUID, mangled name, function, slot, bytes moved, jump bytes, trampoline, its return word }\n")
            for arch, uuid, rows in table:
                cond = "__arm64__" if arch == "arm64" else "__x86_64__"
                t.write(f"#if defined({cond})\n")
                for name, va, slot, n, cov, j in rows:
                    lab = f"{ident}_{names.index(name)}"
                    for k, (b, m, ops, target) in enumerate(cov):
                        if target is not None: t.write(f'MAC_HOOK_AUX(MacHookAux_{lab}_{k}, {target:#x}ULL)\n')
                    t.write(f'MAC_HOOK("{ident}", "{uuid.hex()}", "{name}", {va:#x}ULL, {slot:#x}ULL, {n}, "{"".join(f"\\x{b:02x}" for b in j)}", {len(j)}, MacHookTramp_{lab}, MacHookBack_{lab})\n')
                t.write("#endif\n")
    if a.asm:
        new = not os.path.exists(a.asm) or os.path.getsize(a.asm) == 0
        with open(a.asm, "a") as s:
            if new:
                s.write("// Generated by tools/macos/mac_hook_patch.py: the trampolines (the instructions a hook's jump covers, then\n"
                        "// a jump back through the return word the library sets: MacHookBack_* = function + bytes moved).\n")
            for arch, uuid, rows in table:
                cond = "__arm64__" if arch == "arm64" else "__x86_64__"
                s.write(f"#if defined({cond})\n\t.text\n")
                for name, va, slot, n, cov, j in rows:
                    lab = f"{ident}_{names.index(name)}"
                    s.write(f"// {name}\n\t.globl _MacHookTramp_{lab}\n\t.p2align 4\n_MacHookTramp_{lab}:\n")
                    for k, (b, m, ops, target) in enumerate(cov):
                        if target is None: s.write("\t.byte " + ", ".join(f"0x{x:02x}" for x in b) + f"\t// {m} {ops}\n")
                        else: s.write(f"\t{m} {ops.rsplit(',', 1)[0] + ', ' if ',' in ops else ''}L{lab}_{k}\t// {m} {ops}\n")
                    if arch == "arm64":
                        s.write(f"\tadrp x16, _MacHookBack_{lab}@PAGE\n\tldr x16, [x16, _MacHookBack_{lab}@PAGEOFF]\n\tbr x16\n")
                        for k, (b, m, ops, target) in enumerate(cov):
                            if target is not None:
                                s.write(f"L{lab}_{k}:\n\tadrp x16, _MacHookAux_{lab}_{k}@PAGE\n\tldr x16, [x16, _MacHookAux_{lab}_{k}@PAGEOFF]\n\tbr x16\n")
                    else:
                        s.write(f"\tjmp *_MacHookBack_{lab}(%rip)\n")
                s.write("\t.data\n\t.p2align 3\n")
                for name, va, slot, n, cov, j in rows:
                    lab = f"{ident}_{names.index(name)}"
                    s.write(f"\t.globl _MacHookBack_{lab}\n_MacHookBack_{lab}:\n\t.quad 0\n")
                    for k, (b, m, ops, target) in enumerate(cov):
                        if target is not None: s.write(f"\t.globl _MacHookAux_{lab}_{k}\n_MacHookAux_{lab}_{k}:\n\t.quad 0\n")
                s.write("#endif\n")


if __name__ == "__main__":
    main()
