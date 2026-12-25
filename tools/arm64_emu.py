#!/usr/bin/env python3
"""Run single routines of ARM64 images in the Unicorn CPU emulator: the arm64 slice of a Mach-O file (the UT 469e macOS
executable) and Linux AArch64 shared objects (469e's SystemARM64/*.so), each in its own emulator with the same stack and
scratch addresses, so the same call can be made on both and the results compared byte for byte. The DS9 work's
tools/ue_emu.py does the same for the 32-bit Windows modules.

Mach-O: the segments are mapped at their addresses; every bound pointer (GOT, lazy pointers, data) points at a 16-byte slot
named after the import. ELF: the modules are mapped at successive bases, relocated and linked to each other by name; what no
loaded module defines gets a slot too. Calling a slot runs a Python stand-in if there is one (the C routines in LIBC below,
or `hook`), else the run stops with the import's name. No start-up code runs: globals keep their file values. Image data is
mapped read-only unless `writable=True`, so a routine that writes a global stops ("pure" routines only by default).

    mac = Emu(); mac.load_macho(path)
    lin = Emu(); lin.load_elf([core_so, engine_so])
    a = mac.call(mac.sym('__Z9appStrlenPKw'), [buf]); b = lin.call(lin.sym('_Z9appStrlenPKw'), [buf])

Needs `unicorn` (the RE venv). Nothing of the images runs on the host.
"""
import math
import os
import struct
import sys

from unicorn import Uc, UcError, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, UC_PROT_READ, UC_PROT_WRITE, UC_PROT_EXEC
from unicorn.arm64_const import (UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X30, UC_ARM64_REG_SP, UC_ARM64_REG_PC,
                                 UC_ARM64_REG_CPACR_EL1, UC_ARM64_REG_TPIDR_EL0, UC_ARM64_REG_TPIDRRO_EL0,
                                 UC_ARM64_REG_V0, UC_ARM64_REG_X29)

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(1, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'tools'))      # tools/macho.py (the shared folder)
import macho  # noqa: E402

STACK_BASE, STACK_SIZE = 0x7F0000000, 0x100000
SCRATCH_BASE, SCRATCH_SIZE = 0x7E0000000, 0x100000          # the caller's argument buffers
HEAP_BASE, HEAP_SIZE = 0x7C0000000, 0x4000000
SLOT_BASE, SLOT_SIZE = 0x7B0000000, 0x100000
RETURN_ADDR = SLOT_BASE + SLOT_SIZE - 16
TLS_BASE = 0x7A0000000
RET = struct.pack('<I', 0xD65F03C0)
M64 = 0xFFFFFFFFFFFFFFFF


class EmuError(RuntimeError):
    pass


def elf_symbols(path):
    """{name: (value, size, bind, defined)} of the FUNC and OBJECT symbols of .symtab and .dynsym (bind 0 local, 1 global,
    2 weak)."""
    d = open(path, 'rb').read()
    shoff = struct.unpack_from('<Q', d, 0x28)[0]; shentsize, shnum, _ = struct.unpack_from('<HHH', d, 0x3A)
    sh = [struct.unpack_from('<IIQQQQIIQQ', d, shoff + i * shentsize) for i in range(shnum)]
    out = {}
    for s in sh:
        if s[1] in (2, 11):
            st = sh[s[6]]
            for i in range(s[5] // 24):
                n, info, other, shndx, val, size = struct.unpack_from('<IBBHQQ', d, s[4] + 24 * i)
                if info & 15 in (1, 2) and n:
                    e = d.index(b'\0', st[4] + n); name = d[st[4] + n:e].decode('utf-8', 'replace')
                    if shndx or name not in out:
                        out[name] = (val, size, info >> 4, bool(shndx), info & 15)
    return out


def elf_funcs(path):
    """{name: (value, size, bind)} of the defined functions."""
    return {n: v[:3] for n, v in elf_symbols(path).items() if v[3] and v[4] == 2}


class Emu:
    def __init__(self, writable=False):
        self.uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM); u = self.uc
        self.writable = writable
        u.mem_map(STACK_BASE, STACK_SIZE); u.mem_map(SCRATCH_BASE, SCRATCH_SIZE); u.mem_map(HEAP_BASE, HEAP_SIZE)
        u.mem_map(SLOT_BASE, SLOT_SIZE); u.mem_write(SLOT_BASE, RET * (SLOT_SIZE // 4))
        u.mem_map(TLS_BASE, 0x20000)
        u.reg_write(UC_ARM64_REG_CPACR_EL1, 0x300000)                    # FP/NEON on
        self.slots = {}; self.slot_names = {}; self.hooks = {}; self.symbols = {}; self.images = []
        self.heap = HEAP_BASE; self.insns = 0; self.stopped = None
        u.hook_add(UC_HOOK_CODE, self._slot_hook, begin=SLOT_BASE, end=SLOT_BASE + SLOT_SIZE)
        for names, fn in LIBC:
            for n in names.split():
                self.hooks[n] = fn; self.hooks['_' + n] = fn

    # ------------------------------------------------------------ memory helpers
    def slot(self, name):
        if name not in self.slots:
            a = SLOT_BASE + 16 * len(self.slots)
            self.slots[name] = a; self.slot_names[a] = name
        return self.slots[name]

    def hook(self, name, fn):
        self.hooks[name] = fn

    def alloc(self, n):
        a = self.heap; self.heap += (n + 31) & ~15
        if self.heap > HEAP_BASE + HEAP_SIZE:
            raise EmuError('heap exhausted')
        return a

    def read(self, a, n):
        return bytes(self.uc.mem_read(a, n))

    def write(self, a, b):
        self.uc.mem_write(a, bytes(b))

    def reg(self, i):
        return self.uc.reg_read(UC_ARM64_REG_X0 + i) if i < 29 else self.uc.reg_read(UC_ARM64_REG_X29 + i - 29)

    def setreg(self, i, v):
        self.uc.reg_write(UC_ARM64_REG_X0 + i, v & M64)

    def cstr(self, a, limit=1 << 16):
        out = b''
        while len(out) < limit:
            c = self.read(a + len(out), 64); e = c.find(b'\0')
            if e >= 0:
                return out + c[:e]
            out += c
        return out

    def _map(self, addr, size, data, prot):
        lo = addr & ~0xFFF; hi = (addr + size + 0xFFF) & ~0xFFF
        self.uc.mem_map(lo, hi - lo, UC_PROT_READ | UC_PROT_WRITE | UC_PROT_EXEC)
        if data:
            self.uc.mem_write(addr, data)
        return lo, hi - lo, prot

    def _protect(self, regions):
        for lo, size, prot in regions:
            self.uc.mem_protect(lo, size, prot)

    # ------------------------------------------------------------ Mach-O
    def load_macho(self, path, arch='arm64'):
        m = self.macho = macho.MachO(path, arch); regions = []
        for s in m.segments:
            if s.name == '__PAGEZERO' or not s.vmsize:
                continue
            w = s.initprot & 2
            prot = UC_PROT_READ | (UC_PROT_EXEC if s.initprot & 4 else 0) | (UC_PROT_WRITE if w and self.writable else 0)
            regions.append(self._map(s.vmaddr, s.vmsize, m.d[s.fileoff:s.fileoff + s.filesize], prot))
        for a, t in m._rebase_at.items():
            self.uc.mem_write(a, struct.pack('<Q', t & 0x7FFFFFFFFFFFFFFF if t >> 63 else t))
        for b in m.binds:
            own = m.by_name.get(b.name) if b.kind == 'weak' or b.ordinal == 0 else None
            self.uc.mem_write(b.addr, struct.pack('<Q', ((own if own is not None else self.slot(b.name)) + b.addend) & M64))
        self._protect(regions)
        for n, a in m.by_name.items():
            self.symbols.setdefault(n, a)
        self.images.append((path, m.text_base))
        return m

    # ------------------------------------------------------------ ELF
    def load_elf(self, paths, first_base=0x10000000, step=0x10000000):
        loaded = []; regions = []
        for i, path in enumerate(paths):
            d = open(path, 'rb').read(); base = first_base + i * step
            phoff = struct.unpack_from('<Q', d, 0x20)[0]; phentsize, phnum = struct.unpack_from('<HH', d, 0x36)
            for k in range(phnum):
                t, fl, off, va, pa, fs, ms, al = struct.unpack_from('<IIQQQQQQ', d, phoff + k * phentsize)
                if t == 1:
                    prot = UC_PROT_READ | (UC_PROT_EXEC if fl & 1 else 0) | (UC_PROT_WRITE if fl & 2 and self.writable else 0)
                    lo = (base + va) & ~0xFFFF; hi = (base + va + ms + 0xFFFF) & ~0xFFFF
                    try:
                        self.uc.mem_map(lo, hi - lo)
                    except UcError:                                      # the 64K-aligned ranges of two segments overlap
                        lo = (base + va + 0xFFF) & ~0xFFF if False else lo
                        for pg in range(lo, hi, 0x1000):
                            try:
                                self.uc.mem_map(pg, 0x1000)
                            except UcError:
                                pass
                    self.uc.mem_write(base + va, d[off:off + fs])
                    regions.append(((base + va + (0 if fl & 2 else 0)) & ~0xFFF, 0, prot, base + va, ms, fl))
            syms = elf_symbols(path)
            loaded.append((path, base, d, syms))
            self.images.append((path, base))
            for n, (val, size, bind, defined, typ) in syms.items():
                if defined and bind:
                    self.symbols.setdefault(n, base + val)
        self.local = {}
        for path, base, d, syms in loaded:
            self.local[os.path.basename(path)] = {n: base + v[0] for n, v in syms.items() if v[3]}
            shoff = struct.unpack_from('<Q', d, 0x28)[0]; shentsize, shnum, _ = struct.unpack_from('<HHH', d, 0x3A)
            sh = [struct.unpack_from('<IIQQQQIIQQ', d, shoff + i * shentsize) for i in range(shnum)]
            for s in sh:
                if s[1] != 4:                                            # SHT_RELA
                    continue
                symtab = sh[s[6]]; strtab = sh[symtab[6]]
                for i in range(s[5] // 24):
                    r_off, r_info, r_add = struct.unpack_from('<QQq', d, s[4] + 24 * i)
                    typ = r_info & 0xFFFFFFFF; si = r_info >> 32
                    if typ == 1027:                                      # R_AARCH64_RELATIVE
                        v = base + r_add
                    elif typ in (257, 1025, 1026):                       # ABS64, GLOB_DAT, JUMP_SLOT
                        n, info, other, shndx, val, size = struct.unpack_from('<IBBHQQ', d, symtab[4] + 24 * si)
                        e = d.index(b'\0', strtab[4] + n); name = d[strtab[4] + n:e].decode('utf-8', 'replace')
                        if shndx:
                            v = base + val + r_add
                        elif name in self.symbols:
                            v = self.symbols[name] + r_add
                        else:
                            v = self.slot(name) + r_add
                    else:                                                # TLSDESC and others: a slot that stops the run
                        v = self.slot('reloc type %d' % typ)
                    self.uc.mem_write(base + r_off, struct.pack('<Q', v & M64))
        if not self.writable:
            for _, _, prot, a, ms, fl in regions:
                if fl & 2:                                               # data: read-only from the first whole page on
                    lo = (a + 0xFFF) & ~0xFFF; hi = (a + ms) & ~0xFFF
                    if hi > lo:
                        self.uc.mem_protect(lo, hi - lo, UC_PROT_READ)

    def sym(self, name, module=None):
        if module:
            return self.local[module][name]
        return self.symbols[name]

    # ------------------------------------------------------------ running
    def _slot_hook(self, uc, addr, size, user):
        if addr == RETURN_ADDR:
            return
        name = self.slot_names.get(addr)
        fn = self.hooks.get(name)
        if fn is None:
            self.stopped = 'import %s' % name; uc.emu_stop(); return
        try:
            r = fn(self)
        except (UcError, EmuError, struct.error, ValueError, OverflowError) as e:
            self.stopped = '%s stand-in: %s' % (name, e); uc.emu_stop(); return
        if r is not None:
            if isinstance(r, float):
                uc.reg_write(UC_ARM64_REG_V0, struct.unpack('<Q', struct.pack('<d', r))[0])
            else:
                uc.reg_write(UC_ARM64_REG_X0, r & M64)

    def farg(self, i, single=False):
        v = self.uc.reg_read(UC_ARM64_REG_V0 + i)
        return struct.unpack('<f', struct.pack('<I', v & 0xFFFFFFFF))[0] if single else \
            struct.unpack('<d', struct.pack('<Q', v & M64))[0]

    def call(self, addr, args=(), fargs=(), max_insn=2000000, x8=0):
        """Call addr with integer args in x0.., raw 64-bit patterns `fargs` in d0... Returns x0. Raises EmuError if the run
        does not come back (unmapped memory, write to image data, unknown import, instruction limit)."""
        u = self.uc
        for i in range(31):
            u.reg_write(UC_ARM64_REG_X0 + i if i < 29 else UC_ARM64_REG_X29 + i - 29, 0)
        for i in range(8):
            u.reg_write(UC_ARM64_REG_V0 + i, 0)
        for i, v in enumerate(args):
            u.reg_write(UC_ARM64_REG_X0 + i, v & M64)
        for i, v in enumerate(fargs):
            u.reg_write(UC_ARM64_REG_V0 + i, v)
        u.reg_write(UC_ARM64_REG_X0 + 8, x8)
        u.reg_write(UC_ARM64_REG_SP, STACK_BASE + STACK_SIZE - 0x1000)
        u.reg_write(UC_ARM64_REG_X30, RETURN_ADDR)
        u.reg_write(UC_ARM64_REG_TPIDR_EL0, TLS_BASE + 0x10000); u.reg_write(UC_ARM64_REG_TPIDRRO_EL0, TLS_BASE + 0x10000)
        self.stopped = None
        try:
            u.emu_start(addr, RETURN_ADDR, count=max_insn)
        except UcError as e:
            raise EmuError('%s at pc 0x%x' % (e, u.reg_read(UC_ARM64_REG_PC)))
        if self.stopped:
            raise EmuError(self.stopped)
        if u.reg_read(UC_ARM64_REG_PC) != RETURN_ADDR:
            raise EmuError('instruction limit')
        return u.reg_read(UC_ARM64_REG_X0)


# ---------------------------------------------------------------------------------------------------------------- C stand-ins
def _memcpy(e):
    d, s, n = e.reg(0), e.reg(1), e.reg(2)
    if n > 0x100000:
        raise EmuError('memcpy of %d bytes' % n)
    e.write(d, e.read(s, n)); return d


def _memset(e):
    d, c, n = e.reg(0), e.reg(1), e.reg(2)
    if n > 0x100000:
        raise EmuError('memset of %d bytes' % n)
    e.write(d, bytes([c & 255]) * n); return d


def _bzero(e):
    if e.reg(1) > 0x100000:
        raise EmuError('bzero of %d bytes' % e.reg(1))
    e.write(e.reg(0), bytes(e.reg(1)))


def _memcmp(e):
    a, b = e.read(e.reg(0), e.reg(2) & 0xFFFFF), e.read(e.reg(1), e.reg(2) & 0xFFFFF)
    return (a > b) - (a < b)


def _strcmp(e):
    a, b = e.cstr(e.reg(0)), e.cstr(e.reg(1)); return (a > b) - (a < b)


def _strncmp(e):
    n = e.reg(2) & 0xFFFF; a, b = e.cstr(e.reg(0))[:n], e.cstr(e.reg(1))[:n]; return (a > b) - (a < b)


def _wcslen(e):
    a = e.reg(0); n = 0
    while struct.unpack('<I', e.read(a + 4 * n, 4))[0]:
        n += 1
        if n > 1 << 16:
            raise EmuError('wcslen runs away')
    return n


def _malloc(e):
    n = e.reg(0)
    if n > 0x1000000:
        raise EmuError('malloc of %d bytes' % n)
    a = e.alloc(n); e.write(a, bytes(n)); return a


def _calloc(e):
    n = e.reg(0) * e.reg(1)
    if n > 0x1000000:
        raise EmuError('calloc of %d bytes' % n)
    a = e.alloc(n); e.write(a, bytes(n)); return a


def _f1(fn):
    return lambda e: float(fn(e.farg(0)))


def _f1s(fn):
    def h(e):
        r = struct.unpack('<I', struct.pack('<f', fn(e.farg(0, True))))[0]
        e.uc.reg_write(UC_ARM64_REG_V0, r)
    return h


def _safe(fn):
    def g(*a):
        try:
            return fn(*a)
        except (ValueError, OverflowError, ZeroDivisionError):
            return float('nan')
    return g


LIBC = [
    ('memcpy memmove __memcpy_chk __memmove_chk', _memcpy), ('memset __memset_chk', _memset), ('bzero', _bzero),
    ('memcmp', _memcmp), ('strlen', lambda e: len(e.cstr(e.reg(0)))), ('strcmp', _strcmp), ('strncmp', _strncmp),
    ('wcslen', _wcslen), ('malloc', _malloc), ('calloc', _calloc), ('free', lambda e: None),
    ('abs', lambda e: abs(struct.unpack('<i', struct.pack('<I', e.reg(0) & 0xFFFFFFFF))[0])),
    ('sin', _f1(_safe(math.sin))), ('cos', _f1(_safe(math.cos))), ('tan', _f1(_safe(math.tan))),
    ('atan', _f1(_safe(math.atan))), ('sqrt', _f1(_safe(math.sqrt))), ('exp', _f1(_safe(math.exp))),
    ('log', _f1(_safe(math.log))), ('floor', _f1(_safe(math.floor))), ('ceil', _f1(_safe(math.ceil))),
    ('acos', _f1(_safe(math.acos))), ('asin', _f1(_safe(math.asin))),
    ('atan2', lambda e: float(_safe(math.atan2)(e.farg(0), e.farg(1)))),
    ('pow', lambda e: float(_safe(math.pow)(e.farg(0), e.farg(1)))),
    ('fmod', lambda e: float(_safe(math.fmod)(e.farg(0), e.farg(1)))),
    ('sinf', _f1s(_safe(math.sin))), ('cosf', _f1s(_safe(math.cos))), ('sqrtf', _f1s(_safe(math.sqrt))),
    ('floorf', _f1s(_safe(math.floor))), ('ceilf', _f1s(_safe(math.ceil))), ('log2f', _f1s(_safe(math.log2))),
    ('expf', _f1s(_safe(math.exp))), ('logf', _f1s(_safe(math.log))), ('atanf', _f1s(_safe(math.atan))),
    ('tanf', _f1s(_safe(math.tan))),
    ('powf', lambda e: e.uc.reg_write(UC_ARM64_REG_V0, struct.unpack('<I', struct.pack('<f', _safe(math.pow)(
        e.farg(0, True), e.farg(1, True))))[0])),
]

if __name__ == '__main__':
    print(__doc__)
