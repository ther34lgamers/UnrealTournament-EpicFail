#!/usr/bin/env python3
"""Mach-O reader for the UT 469e macOS executable (and any other 64-bit Mach-O), standard library only.

Reads fat headers, load commands, segments and sections, the symbol table and the indirect symbol table, the exports trie,
the binds (chained fixups or the dyld info opcodes), LC_BUILD_VERSION, LC_FUNCTION_STARTS and the Objective-C class and
selector lists. Nothing of the file is executed.

  macho.py info <file> [--arch arm64]            header, build version, dylibs, segments, counts
  macho.py sections <file>                       segment/section table
  macho.py symbols <file> [--defined|--undefined] [--grep RE]
  macho.py imports <file> [--calls]              imports grouped by dylib (--calls: with the count of call sites in __text)
  macho.py funcs <file> [--grep RE]              address, size, name of every function (LC_FUNCTION_STARTS + symbols)
  macho.py objc <file>                           Objective-C classes with their methods, class references, selectors
  macho.py xrefs <file> <symbol or 0xaddr>       code that calls or takes the address
  macho.py retarget-check <file>                 what must change for platform iOS
  macho.py selftest <file>                       cross-checks of the reader against itself, counted

As a module: `m = MachO(path, arch='arm64')`; see the class.
"""
import argparse
import bisect
import collections
import re
import struct
import sys

FAT_MAGIC, FAT_MAGIC_64, MH_MAGIC_64 = 0xCAFEBABE, 0xCAFEBABF, 0xFEEDFACF
CPU = {0x01000007: 'x86_64', 0x0100000C: 'arm64', 7: 'i386', 12: 'arm'}
FILETYPE = {1: 'OBJECT', 2: 'EXECUTE', 6: 'DYLIB', 7: 'DYLINKER', 8: 'BUNDLE', 10: 'DSYM'}
MH_FLAGS = {0x1: 'NOUNDEFS', 0x4: 'DYLDLINK', 0x80: 'TWOLEVEL', 0x8000: 'WEAK_DEFINES', 0x10000: 'BINDS_TO_WEAK',
            0x200000: 'PIE', 0x800000: 'HAS_TLV_DESCRIPTORS', 0x100000: 'NO_REEXPORTED_DYLIBS',
            0x2000000: 'APP_EXTENSION_SAFE', 0x2000: 'SUBSECTIONS_VIA_SYMBOLS'}
LC_REQ = 0x80000000
LC = {0x2: 'SYMTAB', 0xB: 'DYSYMTAB', 0xC: 'LOAD_DYLIB', 0xD: 'ID_DYLIB', 0xE: 'LOAD_DYLINKER', 0x19: 'SEGMENT_64',
      0x1B: 'UUID', 0x1D: 'CODE_SIGNATURE', 0x1E: 'SEGMENT_SPLIT_INFO', 0x18 | LC_REQ: 'LOAD_WEAK_DYLIB',
      0x1C | LC_REQ: 'RPATH', 0x1F | LC_REQ: 'REEXPORT_DYLIB', 0x20: 'LAZY_LOAD_DYLIB', 0x21: 'ENCRYPTION_INFO',
      0x22: 'DYLD_INFO', 0x22 | LC_REQ: 'DYLD_INFO_ONLY', 0x23 | LC_REQ: 'LOAD_UPWARD_DYLIB', 0x24: 'VERSION_MIN_MACOSX',
      0x25: 'VERSION_MIN_IPHONEOS', 0x26: 'FUNCTION_STARTS', 0x27: 'DYLD_ENVIRONMENT', 0x28 | LC_REQ: 'MAIN',
      0x29: 'DATA_IN_CODE', 0x2A: 'SOURCE_VERSION', 0x2B: 'DYLIB_CODE_SIGN_DRS', 0x2C: 'ENCRYPTION_INFO_64',
      0x2D: 'LINKER_OPTION', 0x2E: 'LINKER_OPTIMIZATION_HINT', 0x32: 'BUILD_VERSION',
      0x33 | LC_REQ: 'DYLD_EXPORTS_TRIE', 0x34 | LC_REQ: 'DYLD_CHAINED_FIXUPS', 0x35 | LC_REQ: 'FILESET_ENTRY'}
DYLIB_CMDS = ('LOAD_DYLIB', 'LOAD_WEAK_DYLIB', 'REEXPORT_DYLIB', 'LAZY_LOAD_DYLIB', 'LOAD_UPWARD_DYLIB')
PLATFORM = {1: 'macOS', 2: 'iOS', 3: 'tvOS', 4: 'watchOS', 5: 'bridgeOS', 6: 'Mac Catalyst', 7: 'iOS Simulator',
            8: 'tvOS Simulator', 9: 'watchOS Simulator', 10: 'DriverKit', 11: 'visionOS', 12: 'visionOS Simulator'}
TOOL = {1: 'clang', 2: 'swift', 3: 'ld', 4: 'lld'}
SPECIAL_ORDINAL = {0: '(this image)', -1: '(main executable)', -2: '(flat lookup)', -3: '(weak lookup)'}


def ver(x):
    return '%d.%d.%d' % (x >> 16, (x >> 8) & 255, x & 255)


def uleb(d, o):
    r = s = 0
    while True:
        b = d[o]; o += 1
        r |= (b & 0x7F) << s; s += 7
        if not b & 0x80:
            return r, o


def sleb(d, o):
    r = s = 0
    while True:
        b = d[o]; o += 1
        r |= (b & 0x7F) << s; s += 7
        if not b & 0x80:
            if b & 0x40:
                r -= 1 << s
            return r, o


def cstr(d, o):
    e = d.index(b'\0', o)
    return d[o:e].decode('utf-8', 'replace')


def fat_slices(data):
    """[(arch name, offset, size)]; a thin file gives one slice."""
    magic = struct.unpack_from('>I', data, 0)[0]
    if magic in (FAT_MAGIC, FAT_MAGIC_64):
        n = struct.unpack_from('>I', data, 4)[0]; out = []
        for i in range(n):
            if magic == FAT_MAGIC:
                ct, cs, off, size, align = struct.unpack_from('>5I', data, 8 + 20 * i)
            else:
                ct, cs, off, size, align, _ = struct.unpack_from('>IIQQII', data, 8 + 32 * i)
            out.append((CPU.get(ct, hex(ct)), off, size))
        return out
    ct = struct.unpack_from('<I', data, 4)[0]
    return [(CPU.get(ct, hex(ct)), 0, len(data))]


Section = collections.namedtuple('Section', 'seg name addr size offset align flags reserved1 reserved2')
Segment = collections.namedtuple('Segment', 'name vmaddr vmsize fileoff filesize maxprot initprot flags sections')
Symbol = collections.namedtuple('Symbol', 'name type sect desc value')
Import = collections.namedtuple('Import', 'name ordinal weak')
Bind = collections.namedtuple('Bind', 'addr name ordinal addend kind')      # kind: bind, weak, lazy, chained


class MachO:
    """One architecture slice of a Mach-O file.

    segments, sections (list), dylibs ([(command, install name, current version, compat version)]), symbols ([Symbol]),
    build (platform, minos, sdk, tools) or None, entry (file offset of main or None), binds ([Bind]), imports ([Import], the
    distinct bound symbols), rebases (count), exports ({name: address}), fixup_format.
    read(addr, n), u32(addr), u64(addr), pointer(addr) -> ('rebase', target) / ('bind', Import) / ('raw', value),
    cstring(addr), section('__TEXT', '__text'), funcs() -> [(addr, size, name)], func_at(addr), stubs() -> {addr: name},
    got() -> {addr: name}, objc_classes(), objc_selrefs() -> {addr: selector}, objc_classrefs() -> {addr: class name}.
    """

    def __init__(self, path, arch='arm64'):
        self.path = path
        whole = open(path, 'rb').read()
        self.slices = fat_slices(whole)
        pick = [s for s in self.slices if s[0] == arch] or (self.slices if len(self.slices) == 1 else [])
        if not pick:
            raise ValueError('%s: no %s slice (has %s)' % (path, arch, ', '.join(s[0] for s in self.slices)))
        self.arch, self.slice_offset, self.slice_size = pick[0]
        d = self.d = whole[self.slice_offset:self.slice_offset + self.slice_size]
        magic, self.cputype, self.cpusubtype, self.filetype, ncmds, self.sizeofcmds, self.flags, _ = \
            struct.unpack_from('<8I', d, 0)
        if magic != MH_MAGIC_64:
            raise ValueError('%s: not a 64-bit Mach-O slice' % path)
        self.commands = []; self.segments = []; self.sections = []; self.dylibs = []; self.rpaths = []
        self.build = None; self.entry = None; self.uuid = None; self.dylinker = None; self.id_dylib = None
        self.linkedit = {}; self.symtab = self.dysymtab = None; self.version_min = None; self.source_version = None
        self.encryption = None
        o = 32
        for _ in range(ncmds):
            cmd, size = struct.unpack_from('<II', d, o); name = LC.get(cmd, hex(cmd))
            self.commands.append((name, o, size))
            if name == 'SEGMENT_64':
                sn, va, vs, fo, fs, mp, ip, ns, fl = struct.unpack_from('<16sQQQQiiII', d, o + 8)
                secs = []
                for i in range(ns):
                    a, b, addr, sz, off, al, ro, nr, sfl, r1, r2, r3 = struct.unpack_from('<16s16sQQIIIIIIII', d, o + 72 + 80 * i)
                    secs.append(Section(b.rstrip(b'\0').decode(), a.rstrip(b'\0').decode(), addr, sz, off, al, sfl, r1, r2))
                self.segments.append(Segment(sn.rstrip(b'\0').decode(), va, vs, fo, fs, mp, ip, fl, secs))
                self.sections += secs
            elif name in DYLIB_CMDS or name == 'ID_DYLIB':
                so, ts, cur, compat = struct.unpack_from('<IIII', d, o + 8)
                ent = (name, cstr(d, o + so), ver(cur), ver(compat))
                if name == 'ID_DYLIB':
                    self.id_dylib = ent
                else:
                    self.dylibs.append(ent)
            elif name == 'RPATH':
                self.rpaths.append(cstr(d, o + struct.unpack_from('<I', d, o + 8)[0]))
            elif name == 'LOAD_DYLINKER':
                self.dylinker = cstr(d, o + struct.unpack_from('<I', d, o + 8)[0])
            elif name == 'BUILD_VERSION':
                plat, minos, sdk, nt = struct.unpack_from('<IIII', d, o + 8)
                tools = [struct.unpack_from('<II', d, o + 24 + 8 * i) for i in range(nt)]
                self.build = (plat, ver(minos), ver(sdk), [(TOOL.get(t, str(t)), ver(v)) for t, v in tools])
            elif name.startswith('VERSION_MIN'):
                v, sdk = struct.unpack_from('<II', d, o + 8); self.version_min = (name, ver(v), ver(sdk))
            elif name == 'MAIN':
                self.entry, self.stacksize = struct.unpack_from('<QQ', d, o + 8)
            elif name == 'UUID':
                self.uuid = d[o + 8:o + 24].hex()
            elif name == 'SOURCE_VERSION':
                self.source_version = struct.unpack_from('<Q', d, o + 8)[0]
            elif name == 'SYMTAB':
                self.symtab = struct.unpack_from('<IIII', d, o + 8)
            elif name == 'DYSYMTAB':
                self.dysymtab = struct.unpack_from('<18I', d, o + 8)
            elif name in ('DYLD_INFO', 'DYLD_INFO_ONLY'):
                self.linkedit['DYLD_INFO'] = struct.unpack_from('<10I', d, o + 8)
            elif name in ('ENCRYPTION_INFO', 'ENCRYPTION_INFO_64'):
                self.encryption = struct.unpack_from('<III', d, o + 8)
            elif name in ('FUNCTION_STARTS', 'DATA_IN_CODE', 'CODE_SIGNATURE', 'DYLD_EXPORTS_TRIE', 'DYLD_CHAINED_FIXUPS',
                          'SEGMENT_SPLIT_INFO', 'DYLIB_CODE_SIGN_DRS'):
                self.linkedit[name] = struct.unpack_from('<II', d, o + 8)
            o += size
        self.header_end = o
        self._segs = sorted((s.vmaddr, s.vmaddr + s.vmsize, s.fileoff, s.filesize, s.name) for s in self.segments)
        text = [s for s in self.segments if s.name == '__TEXT']
        self.text_base = text[0].vmaddr if text else 0
        self.entry_addr = self.text_base + self.entry if self.entry is not None else None
        self._read_symbols(); self._read_binds(); self._read_exports()
        self._funcs = self._stubs = self._got = None

    # ---------------------------------------------------------------- addresses
    def off(self, addr):
        for a, e, fo, fs, _ in self._segs:
            if a <= addr < e:
                return fo + addr - a if addr - a < fs else None
        return None

    def read(self, addr, n):
        o = self.off(addr)
        return b'' if o is None else self.d[o:o + n]

    def u32(self, addr):
        return struct.unpack('<I', self.read(addr, 4))[0]

    def u64(self, addr):
        return struct.unpack('<Q', self.read(addr, 8))[0]

    def cstring(self, addr, limit=4096):
        o = self.off(addr)
        if o is None:
            return None
        e = self.d.find(b'\0', o, o + limit)
        return self.d[o:e if e >= 0 else o + limit].decode('utf-8', 'replace')

    def section(self, seg, name):
        for s in self.sections:
            if s.seg == seg and s.name == name:
                return s
        return None

    def section_of(self, addr):
        for s in self.sections:
            if s.addr <= addr < s.addr + s.size:
                return s
        return None

    def segment_of(self, addr):
        for a, e, _, _, n in self._segs:
            if a <= addr < e:
                return n
        return None

    # ---------------------------------------------------------------- symbols
    def _read_symbols(self):
        self.symbols = []; self.by_name = {}; self.by_addr = collections.defaultdict(list); self.indirect = []
        if not self.symtab:
            return
        symoff, nsyms, stroff, strsize = self.symtab; d = self.d
        strs = d[stroff:stroff + strsize]
        for i in range(nsyms):
            strx, t, sect, desc, value = struct.unpack_from('<IBBHQ', d, symoff + 16 * i)
            e = strs.find(b'\0', strx)
            s = Symbol(strs[strx:e].decode('utf-8', 'replace'), t, sect, desc, value)
            self.symbols.append(s)
            if not t & 0xE0 and (t & 0x0E) == 0x0E:                      # N_SECT, not a debug (stab) entry
                self.by_name.setdefault(s.name, value); self.by_addr[value].append(s.name)
        if self.dysymtab:
            io, n = self.dysymtab[12], self.dysymtab[13]
            self.indirect = list(struct.unpack_from('<%dI' % n, d, io))

    def sym_kind(self, s):
        if s.type & 0xE0:
            return 'debug'
        t = s.type & 0x0E
        return {0x0: 'undefined', 0x2: 'absolute', 0xE: 'defined', 0xA: 'indirect'}.get(t, 'other')

    def dylib_name(self, ordinal):
        if ordinal in SPECIAL_ORDINAL:
            return SPECIAL_ORDINAL[ordinal]
        return self.dylibs[ordinal - 1][1] if 0 < ordinal <= len(self.dylibs) else 'ordinal %d' % ordinal

    # ---------------------------------------------------------------- binds
    def _read_binds(self):
        self.binds = []; self.rebases = 0; self.fixup_format = None; self.chain_imports = []; self.pointer_formats = set()
        self._bind_at = {}; self._rebase_at = {}
        self.weak_imports = set()            # imports the image starts without (weak import flag of the bind or chain)
        self.ordinal_opcode_users = {}       # file offset of a SET_DYLIB_ORDINAL opcode -> names of the symbols bound under it
        if 'DYLD_CHAINED_FIXUPS' in self.linkedit:
            self.fixup_format = 'chained fixups'; self._chained()
        elif 'DYLD_INFO' in self.linkedit:
            self.fixup_format = 'dyld info opcodes'; self._dyld_info()
        seen = collections.OrderedDict()
        for b in self.binds:
            seen.setdefault((b.name, b.ordinal), Import(b.name, b.ordinal, b.kind == 'weak'))
        if self.chain_imports:
            self.imports = list(self.chain_imports)
        else:
            self.imports = list(seen.values())
        # weak binds of the opcode format name symbols this image defines itself (coalesced weak definitions such as
        # operator new): they are not imports unless nothing here defines them
        self.weak_binds = sorted({b.name for b in self.binds if b.kind == 'weak'})
        if not self.chain_imports:
            strong = {b.name for b in self.binds if b.kind != 'weak'}
            self.imports = [i for i in self.imports if i.name in strong or i.name not in self.by_name]
            self.imports = [i for n, i in collections.OrderedDict((i.name, i) for i in sorted(
                self.imports, key=lambda i: i.ordinal > 0)).items()]
        for b in self.binds:
            self._bind_at[b.addr] = b

    def _chained(self):
        d = self.d; base, _ = self.linkedit['DYLD_CHAINED_FIXUPS']
        fv, starts_off, imports_off, symbols_off, nimp, ifmt, sfmt = struct.unpack_from('<7I', d, base)
        imps = []
        for i in range(nimp):
            if ifmt == 1:
                v = struct.unpack_from('<I', d, base + imports_off + 4 * i)[0]
                o8, weak, no, add = v & 0xFF, (v >> 8) & 1, v >> 9, 0
                ordn = o8 - 256 if o8 > 0xF0 else o8
            elif ifmt == 2:
                v, add = struct.unpack_from('<Ii', d, base + imports_off + 8 * i)
                o8, weak, no = v & 0xFF, (v >> 8) & 1, v >> 9
                ordn = o8 - 256 if o8 > 0xF0 else o8
            else:
                v, add = struct.unpack_from('<QQ', d, base + imports_off + 16 * i)
                o16, weak, no = v & 0xFFFF, (v >> 16) & 1, v >> 32
                ordn = o16 - 65536 if o16 > 0xFFF0 else o16
            imps.append((cstr(d, base + symbols_off + no), ordn, weak, add))
        self.chain_imports = [Import(n, o, bool(w)) for n, o, w, a in imps]
        self.weak_imports = {n for n, o, w, a in imps if w}
        so = base + starts_off
        nseg = struct.unpack_from('<I', d, so)[0]
        for si in range(nseg):
            seg_off = struct.unpack_from('<I', d, so + 4 + 4 * si)[0]
            if not seg_off:
                continue
            p = so + seg_off
            size, page_size, pfmt, segoff, maxp, npages = struct.unpack_from('<IHHQIH', d, p)
            self.pointer_formats.add(pfmt)
            stride = 8 if pfmt in (1, 9, 12) else 4
            for pi in range(npages):
                ps = struct.unpack_from('<H', d, p + 22 + 2 * pi)[0]
                if ps == 0xFFFF:
                    continue
                va = self.text_base + segoff + pi * page_size + ps
                while True:
                    fo = self.off(va)
                    raw = struct.unpack_from('<Q', d, fo)[0]
                    if pfmt in (2, 6):                                   # DYLD_CHAINED_PTR_64 / _64_OFFSET
                        nxt = (raw >> 51) & 0xFFF
                        if raw >> 63:
                            n, o_, w, a = imps[raw & 0xFFFFFF]
                            self.binds.append(Bind(va, n, o_, a + ((raw >> 24) & 0xFF), 'weak' if w else 'chained'))
                        else:
                            t = (raw & 0xFFFFFFFFF) | (((raw >> 36) & 0xFF) << 56)
                            self._rebase_at[va] = t + (self.text_base if pfmt == 6 else 0); self.rebases += 1
                    elif pfmt in (1, 9, 12):                             # arm64e
                        nxt = (raw >> 51) & 0x7FF; auth = raw >> 63; bind = (raw >> 62) & 1
                        if bind:
                            n, o_, w, a = imps[raw & (0xFFFFFF if pfmt == 12 else 0xFFFF)]
                            self.binds.append(Bind(va, n, o_, a, 'weak' if w else 'chained'))
                        else:
                            t = raw & 0xFFFFFFFF if auth else raw & 0x7FFFFFFFFFF
                            self._rebase_at[va] = t + (self.text_base if auth or pfmt != 1 else 0); self.rebases += 1
                    else:
                        raise ValueError('chained pointer format %d not handled' % pfmt)
                    if not nxt:
                        break
                    va += nxt * stride

    def _dyld_info(self):
        d = self.d
        ro, rs, bo, bs, wo, ws, lo, ls, eo, es = self.linkedit['DYLD_INFO']
        segs = self.segments
        # rebases
        o, end = ro, ro + rs; seg = 0; addr = 0
        def reb(a):
            fo = self.off(a)
            if fo is not None:
                self._rebase_at[a] = struct.unpack_from('<Q', d, fo)[0]
            self.rebases += 1
        while o < end:
            b = d[o]; o += 1; op, imm = b & 0xF0, b & 0x0F
            if op == 0x00:
                break
            elif op == 0x10:
                pass
            elif op == 0x20:
                seg = imm; v, o = uleb(d, o); addr = segs[seg].vmaddr + v
            elif op == 0x30:
                v, o = uleb(d, o); addr += v
            elif op == 0x40:
                addr += imm * 8
            elif op == 0x50:
                for _ in range(imm):
                    reb(addr); addr += 8
            elif op == 0x60:
                n, o = uleb(d, o)
                for _ in range(n):
                    reb(addr); addr += 8
            elif op == 0x70:
                reb(addr); v, o = uleb(d, o); addr += 8 + v
            elif op == 0x80:
                n, o = uleb(d, o); skip, o = uleb(d, o)
                for _ in range(n):
                    reb(addr); addr += 8 + skip
        def wkn(name, wk, kind):                                         # BIND_SYMBOL_FLAGS_WEAK_IMPORT
            if wk and kind != 'weak':
                self.weak_imports.add(name)
        for kind, o, size in (('bind', bo, bs), ('weak', wo, ws), ('lazy', lo, ls)):
            end = o + size; name = ''; ordn = 0; addend = 0; addr = 0; wk = 0; ordoff = None; nb = len(self.binds)
            while o < end:
                for bb in self.binds[nb:]:                               # which ordinal opcode governs each bind
                    self.ordinal_opcode_users.setdefault(ordoff, set()).add(bb.name)
                nb = len(self.binds)
                b = d[o]; o += 1; op, imm = b & 0xF0, b & 0x0F
                if op in (0x10, 0x20, 0x30):
                    ordoff = o - 1
                if op == 0x00:                                           # DONE (lazy binds are separated by it)
                    if kind != 'lazy':
                        break
                elif op == 0x10:
                    ordn = imm
                elif op == 0x20:
                    ordn, o = uleb(d, o)
                elif op == 0x30:
                    ordn = 0 if imm == 0 else (imm | 0xF0) - 256
                elif op == 0x40:
                    name = cstr(d, o); o += len(name.encode('utf-8', 'replace')) + 1; wk = imm & 1
                elif op == 0x50:
                    pass
                elif op == 0x60:
                    addend, o = sleb(d, o)
                elif op == 0x70:
                    v, o = uleb(d, o); addr = segs[imm].vmaddr + v
                elif op == 0x80:
                    v, o = uleb(d, o); addr = (addr + v) & 0xFFFFFFFFFFFFFFFF
                elif op == 0x90:
                    self.binds.append(Bind(addr, name, ordn, addend, kind)); addr += 8; wkn(name, wk, kind)
                elif op == 0xA0:
                    self.binds.append(Bind(addr, name, ordn, addend, kind)); v, o = uleb(d, o); wkn(name, wk, kind)
                    addr = (addr + 8 + v) & 0xFFFFFFFFFFFFFFFF
                elif op == 0xB0:
                    self.binds.append(Bind(addr, name, ordn, addend, kind)); addr += 8 + imm * 8; wkn(name, wk, kind)
                elif op == 0xC0:
                    n, o = uleb(d, o); skip, o = uleb(d, o)
                    for _ in range(n):
                        self.binds.append(Bind(addr, name, ordn, addend, kind)); addr += 8 + skip
                    wkn(name, wk, kind)

    def pointer(self, addr):
        """What the 8 bytes at addr are once dyld is done: ('bind', Bind), ('rebase', target) or ('raw', value)."""
        if addr in self._bind_at:
            return 'bind', self._bind_at[addr]
        if addr in self._rebase_at:
            return 'rebase', self._rebase_at[addr]
        r = self.read(addr, 8)
        return 'raw', struct.unpack('<Q', r)[0] if len(r) == 8 else 0

    def target(self, addr):
        k, v = self.pointer(addr)
        return v if k != 'bind' else None

    # ---------------------------------------------------------------- exports
    def _read_exports(self):
        self.exports = {}
        if 'DYLD_EXPORTS_TRIE' in self.linkedit:
            o, size = self.linkedit['DYLD_EXPORTS_TRIE']
        elif 'DYLD_INFO' in self.linkedit:
            o, size = self.linkedit['DYLD_INFO'][8:10]
        else:
            return
        if not size:
            return
        d = self.d[o:o + size]; stack = [(0, '')]; seen = set()
        while stack:
            p, pre = stack.pop()
            if p in seen or p >= len(d):
                continue
            seen.add(p)
            ts, q = uleb(d, p)
            if ts:
                fl, q2 = uleb(d, q)
                if fl & 0x8:                                             # re-export
                    _, q2 = uleb(d, q2); self.exports[pre] = None
                else:
                    a, q2 = uleb(d, q2); self.exports[pre] = self.text_base + a
            q += ts
            n = d[q]; q += 1
            for _ in range(n):
                e = d.index(b'\0', q); lab = d[q:e].decode('utf-8', 'replace'); q = e + 1
                child, q = uleb(d, q); stack.append((child, pre + lab))

    # ---------------------------------------------------------------- functions
    def function_starts(self):
        if 'FUNCTION_STARTS' not in self.linkedit:
            return []
        o, size = self.linkedit['FUNCTION_STARTS']; end = o + size; a = self.text_base; out = []
        while o < end:
            v, o = uleb(self.d, o)
            if not v:
                break
            a += v; out.append(a)
        return out

    def funcs(self):
        """[(address, size, name)] sorted by address; size is the distance to the next start within the section; the name is
        the first non-local-label symbol at the address ('' if none)."""
        if self._funcs is None:
            starts = sorted(set(self.function_starts())); out = []
            for i, a in enumerate(starts):
                s = self.section_of(a); end = s.addr + s.size if s else a
                nxt = starts[i + 1] if i + 1 < len(starts) else end
                names = [n for n in self.by_addr.get(a, ()) if not n.startswith(('ltmp', 'l_', 'L'))] or \
                    list(self.by_addr.get(a, ()))
                out.append((a, min(nxt, end) - a, names[0] if names else ''))
            self._funcs = out; self._fstarts = [f[0] for f in out]
        return self._funcs

    def func_at(self, addr):
        f = self.funcs(); i = bisect.bisect_right(self._fstarts, addr) - 1
        if i >= 0 and f[i][0] <= addr < f[i][0] + max(f[i][1], 1):
            return f[i]
        return None

    # ---------------------------------------------------------------- stubs and the GOT
    def _indirect_sections(self):
        out = {}
        nsym = len(self.symbols)
        for s in self.sections:
            t = s.flags & 0xFF
            if t in (6, 7, 8):                                           # non-lazy pointers, lazy pointers, stubs
                esz = s.reserved2 if t == 8 else 8
                for i in range(s.size // esz if esz else 0):
                    x = self.indirect[s.reserved1 + i] if s.reserved1 + i < len(self.indirect) else 0x80000000
                    name = self.symbols[x].name if x < nsym else None
                    out[s.addr + i * esz] = (t, name)
        return out

    def stubs(self):
        if self._stubs is None:
            ind = self._indirect_sections()
            self._stubs = {a: n for a, (t, n) in ind.items() if t == 8}
            self._got = {a: n for a, (t, n) in ind.items() if t != 8 and n}
            for b in self.binds:
                self._got.setdefault(b.addr, b.name)
        return self._stubs

    def got(self):
        self.stubs()
        return self._got

    # ---------------------------------------------------------------- ARM64 scan
    def scan_arm64(self, section=None):
        """Linear sweep of __text. Yields (pc, kind, target): 'bl' / 'b' with the branch target, 'adr' for an address formed by
        adr or adrp+add, 'ldr' for a load through adrp+ldr (target is the address of the loaded slot) and 'lit' for a
        pc-relative literal load. adrp pairs are followed per register until the register is written again or a function ends."""
        s = section or self.section('__TEXT', '__text')
        code = self.read(s.addr, s.size); words = struct.unpack('<%dI' % (len(code) // 4), code)
        self.funcs(); starts = set(self._fstarts)
        page = {}
        pc = s.addr
        for w in words:
            if pc in starts:
                page = {}
            top = w >> 26
            if top == 0x25:                                              # bl
                off = w & 0x3FFFFFF
                if off & 0x2000000:
                    off -= 0x4000000
                yield pc, 'bl', pc + off * 4
                for r in range(0, 19):
                    page.pop(r, None)
            elif top == 0x05:                                            # b
                off = w & 0x3FFFFFF
                if off & 0x2000000:
                    off -= 0x4000000
                yield pc, 'b', pc + off * 4
            elif (w & 0x1F000000) == 0x10000000:                         # adr / adrp
                imm = ((w >> 5) & 0x7FFFF) << 2 | ((w >> 29) & 3)
                if imm & 0x100000:
                    imm -= 0x200000
                rd = w & 31
                if w >> 31:
                    page[rd] = (pc & ~0xFFF) + (imm << 12)
                else:
                    page.pop(rd, None); yield pc, 'adr', pc + imm
            elif (w & 0xFFC00000) == 0x91000000:                         # add xd, xn, #imm (no shift)
                rn = (w >> 5) & 31; rd = w & 31
                if rn in page:
                    t = page[rn] + ((w >> 10) & 0xFFF)
                    yield pc, 'adr', t
                    if rd != rn:
                        page.pop(rd, None)
                    else:
                        page.pop(rd, None)
                else:
                    page.pop(rd, None)
            elif (w & 0x3B000000) == 0x39000000:                         # load/store, unsigned offset
                rn = (w >> 5) & 31; rt = w & 31; size = w >> 30; opc = (w >> 22) & 3; vec = (w >> 26) & 1
                if rn in page:
                    scale = size if not vec else (4 if opc & 2 else size)
                    t = page[rn] + (((w >> 10) & 0xFFF) << scale)
                    yield pc, 'ldr' if opc & 1 else 'str', t
                if opc & 1 and not vec:
                    page.pop(rt, None)
            elif (w & 0x3B000000) == 0x18000000:                         # ldr literal
                imm = (w >> 5) & 0x7FFFF
                if imm & 0x40000:
                    imm -= 0x80000
                yield pc, 'lit', pc + imm * 4
                if not (w >> 26) & 1:
                    page.pop(w & 31, None)
            elif (w & 0xFFFFFC1F) == 0xD63F0000 or (w & 0xFFFFFC1F) == 0xD65F0000:   # blr / ret
                if (w & 0xFFFFFC1F) == 0xD63F0000:
                    for r in range(0, 19):
                        page.pop(r, None)
            else:
                # any other instruction that writes a general register in Rd invalidates the pair (data processing, moves)
                if (w & 0x1F000000) in (0x0A000000, 0x0B000000, 0x11000000, 0x12000000, 0x13000000, 0x1A000000, 0x1B000000) \
                        or (w & 0x7F800000) in (0x52800000, 0x12800000, 0x72800000):
                    page.pop(w & 31, None)
                elif (w & 0x3A000000) == 0x28000000 and (w >> 22) & 1:   # ldp
                    page.pop(w & 31, None); page.pop((w >> 10) & 31, None)
                elif (w & 0x3B200000) == 0x38000000 and (w >> 22) & 1 and not (w >> 26) & 1:   # ldr/ldur other forms
                    page.pop(w & 31, None)
            pc += 4

    def import_refs(self):
        """{import name: [(pc, kind)]}: 'call' = bl to its stub (or b: a tail call), 'got' = its pointer is loaded or its
        address taken through the GOT / a bound data slot."""
        stubs = self.stubs(); got = self.got(); out = collections.defaultdict(list)
        for pc, kind, t in self.scan_arm64():
            if kind in ('bl', 'b') and t in stubs:
                out[stubs[t]].append((pc, 'call' if kind == 'bl' else 'tailcall'))
            elif kind in ('ldr', 'adr') and t in got:
                out[got[t]].append((pc, 'got'))
        return out

    # ---------------------------------------------------------------- Objective-C
    def _ptrs(self, sec):
        return [(sec.addr + i, self.pointer(sec.addr + i)) for i in range(0, sec.size, 8)] if sec else []

    def objc_selrefs(self):
        out = {}
        for a, (k, v) in self._ptrs(self.section('__DATA', '__objc_selrefs') or self.section('__DATA_CONST', '__objc_selrefs')):
            if k != 'bind':
                out[a] = self.cstring(v)
        return out

    def objc_classrefs(self):
        out = {}
        for nm in ('__objc_classrefs', '__objc_superrefs'):
            for seg in ('__DATA', '__DATA_CONST'):
                for a, (k, v) in self._ptrs(self.section(seg, nm)):
                    out[a] = v.name if k == 'bind' else (self._class_name(v) or hex(v))
        return out

    def _class_ro(self, cls):
        data = self.target(cls + 32)
        return None if data is None else data & ~7

    def _class_name(self, cls):
        ro = self._class_ro(cls)
        if not ro:
            return None
        n = self.target(ro + 24)
        return self.cstring(n) if n else None

    def _methods(self, ml):
        if not ml:
            return []
        es, n = struct.unpack('<II', self.read(ml, 8)); out = []
        rel = es & 0x80000000; es &= 0xFFFC
        for i in range(n):
            e = ml + 8 + i * es
            if rel:
                no, to, io = struct.unpack('<iii', self.read(e, 12))
                sel = self.target(e + no) if not es & 0 else None
                name = self.cstring(sel) if sel else None
                if name is None or not name:
                    name = self.cstring(e + no)
                types = self.cstring(e + 4 + to); imp = e + 8 + io if io else 0
            else:
                name = self.cstring(self.target(e)); types = self.cstring(self.target(e + 8)); imp = self.target(e + 16) or 0
            out.append((name, types, imp))
        return out

    def objc_classes(self):
        """[(name, superclass name, class address, [(selector, types, imp)] instance methods, [...] class methods, [protocols])]"""
        out = []
        for seg in ('__DATA', '__DATA_CONST'):
            for a, (k, cls) in self._ptrs(self.section(seg, '__objc_classlist')):
                if k == 'bind':
                    continue
                ro = self._class_ro(cls)
                k2, sup = self.pointer(cls + 8)
                supn = sup.name if k2 == 'bind' else (self._class_name(sup) if sup else None)
                meta = self.target(cls); mro = self._class_ro(meta) if meta else None
                protos = []
                pl = self.target(ro + 40)
                if pl:
                    for i in range(self.u64(pl)):
                        p = self.target(pl + 8 + 8 * i)
                        if p:
                            protos.append(self.cstring(self.target(p + 8)))
                out.append((self._class_name(cls), supn, cls, self._methods(self.target(ro + 32)),
                            self._methods(self.target(mro + 32)) if mro else [], protos))
        return out

    def strings(self, minlen=4):
        """(address, text) of every C string in the string sections of __TEXT."""
        for s in self.sections:
            if (s.flags & 0xFF) == 2 or s.name in ('__cstring', '__objc_methname', '__objc_classname', '__objc_methtype'):
                blob = self.read(s.addr, s.size); o = 0
                while o < len(blob):
                    e = blob.find(b'\0', o)
                    if e < 0:
                        e = len(blob)
                    if e - o >= minlen:
                        yield s.addr + o, blob[o:e].decode('utf-8', 'replace')
                    o = e + 1

    def wstrings(self, minlen=3):
        """(address, text) of every UTF-32 string (wchar_t literals) in __TEXT,__const: runs of printable code points at a
        4-byte boundary that end in a zero word."""
        s = self.section('__TEXT', '__const')
        if not s:
            return
        blob = self.read(s.addr, s.size); n = len(blob) // 4
        words = struct.unpack('<%dI' % n, blob[:n * 4]); i = (-s.addr % 4) // 4; start = None
        for i, w in enumerate(words):
            ok = 0x20 <= w < 0x7F or w in (9, 10, 13) or 0xA0 <= w < 0x3000
            if ok:
                if start is None:
                    start = i
            else:
                if start is not None and w == 0 and i - start >= minlen:
                    yield s.addr + 4 * start, ''.join(map(chr, words[start:i]))
                start = None


# ---------------------------------------------------------------------------------------------------------------- iOS table
# What an iOS build of the same program can link. This table is knowledge of Apple's SDKs written down by hand: there is no
# iPhoneOS SDK on the build machine to check it against (README.md, "Open"). Each dylib: (verdict, note).
IOS_DYLIBS = [
    (r'^/usr/lib/libSystem\.B\.dylib$', 'available', 'same install name on iOS'),
    (r'^/usr/lib/libc\+\+\.1\.dylib$', 'available', 'same install name on iOS'),
    (r'^/usr/lib/libobjc\.A\.dylib$', 'available', 'same install name on iOS'),
    (r'^/usr/lib/libiconv\.2\.dylib$', 'available', 'same install name on iOS'),
    (r'^/usr/lib/libz\.1\.dylib$', 'available', 'same install name on iOS'),
    (r'/(Metal|MetalKit|QuartzCore|CoreFoundation|Foundation|CoreGraphics|AudioToolbox|CoreAudio|AVFoundation|CoreVideo|'
     r'GameController|CoreHaptics|CoreText|Security|IOSurface|CoreMedia|ImageIO)\.framework/', 'available',
     'the framework exists on iOS; the install name loses the Versions/<letter> part'),
    (r'^/System/Library/Frameworks/(UIKit|QuartzCore)\.framework/(UIKit|QuartzCore)$', 'available',
     'iOS framework (the re-targeted file loads it in place of a Mac-only one)'),
    (r'^@rpath/libUTShim\.dylib$', 'ours', 'the shim dylib (src/ios/shim)'),
    (r'^@rpath/libfmod\.dylib$', 'ours', 'the FMOD stub library (src/ios/shim)'),
    (r'/(Cocoa|AppKit|Carbon|ApplicationServices|OpenGL|ForceFeedback|CoreServices|IOKit|AudioUnit)\.framework/', 'shim',
     'no such public framework on iOS: its imports go to the shim dylib'),
    (r'libfmod', 'shim', 'FMOD ships no dylib for iOS: stubs in the shim that fail (the module using it stays off)'),
    (r'^@(rpath|executable_path|loader_path)/', 'replace', 'bundled library: build it for iOS and embed it (Frameworks/)'),
]
# Symbols of libSystem that exist on macOS and are missing, prohibited or useless inside the iOS app sandbox.
IOS_LIBSYSTEM = {
    '_system': 'shim: marked unavailable for iOS in the SDK; return -1',
    '_fork': 'shim: fails in the app sandbox; return -1 (ENOSYS)',
    '_vfork': 'shim: fails in the app sandbox; return -1',
    '_posix_spawn': 'shim: denied in the app sandbox; return EPERM',
    '_posix_spawnp': 'shim: denied in the app sandbox; return EPERM',
    '_execv': 'shim: no other executable may run', '_execve': 'shim: no other executable may run',
    '_execvp': 'shim: no other executable may run', '_execl': 'shim: no other executable may run',
    '_execlp': 'shim: no other executable may run', '_popen': 'shim: needs fork; return NULL',
    '_waitpid': 'available (nothing to wait for once spawning is shimmed)',
    '_daemon': 'shim: needs fork',
    '_MTLCopyAllDevicesWithObserver': 'shim: macOS only (device list with observer); return an empty list',
    '_MTLRemoveDeviceObserver': 'shim: macOS only; do nothing',
    '_iconvctl': 'unknown: whether iOS\'s libiconv exports it has to be seen in an SDK or on a device',
}


def ios_dylib_verdict(name):
    for rx, v, note in IOS_DYLIBS:
        if re.search(rx, name):
            return v, note
    return 'unknown', 'not in the table'


# ---------------------------------------------------------------------------------------------------------------- commands
def cmd_info(m, a):
    print('file      %s' % m.path)
    print('slices    %s' % ', '.join('%s @0x%x +0x%x' % s for s in m.slices))
    fl = [n for b, n in sorted(MH_FLAGS.items()) if m.flags & b]
    print('slice     %s, type %s, flags %s' % (m.arch, FILETYPE.get(m.filetype, m.filetype), '|'.join(fl)))
    if m.build:
        print('build     platform %s (%d), minos %s, sdk %s, tools %s' % (
            PLATFORM.get(m.build[0], '?'), m.build[0], m.build[1], m.build[2], ', '.join('%s %s' % t for t in m.build[3])))
    if m.version_min:
        print('build     %s %s sdk %s' % m.version_min)
    print('uuid      %s' % m.uuid)
    if m.entry is not None:
        print('entry     LC_MAIN offset 0x%x = 0x%x %s' % (m.entry, m.entry_addr, ' '.join(m.by_addr.get(m.entry_addr, []))))
    print('dylinker  %s' % m.dylinker)
    print('commands  %d (%d bytes; header ends at 0x%x, first section data at 0x%x)' % (
        len(m.commands), m.sizeofcmds, m.header_end, min((s.offset for s in m.sections if s.offset), default=0)))
    for k, n in sorted(collections.Counter(c[0] for c in m.commands).items()):
        print('          %-22s %d' % (k, n))
    print('dylibs    %d' % len(m.dylibs))
    for i, (c, n, cur, compat) in enumerate(m.dylibs, 1):
        print('   %2d %-16s %s (current %s, compatibility %s)' % (i, c, n, cur, compat))
    for r in m.rpaths:
        print('rpath     %s' % r)
    print('segments  %d' % len(m.segments))
    for s in m.segments:
        print('   %-12s vm 0x%09x +0x%-8x file 0x%-8x +0x%-8x prot %d/%d sections %d' % (
            s.name, s.vmaddr, s.vmsize, s.fileoff, s.filesize, s.initprot, s.maxprot, len(s.sections)))
    kinds = collections.Counter(m.sym_kind(s) for s in m.symbols)
    print('symbols   %d (%s); indirect %d' % (len(m.symbols), ', '.join('%s %d' % k for k in sorted(kinds.items())),
                                              len(m.indirect)))
    f = m.funcs()
    print('functions %d starts, %d with a name' % (len(f), sum(1 for x in f if x[2])))
    kb = collections.Counter(b.kind for b in m.binds)
    print('fixups    %s%s: %d binds (%s) of %d distinct imports, %d weak-coalesced names, %d rebases' % (
        m.fixup_format, ' (pointer format %s)' % ','.join(map(str, sorted(m.pointer_formats))) if m.pointer_formats else '',
        len(m.binds), ', '.join('%s %d' % x for x in sorted(kb.items())), len(m.imports), len(m.weak_binds), m.rebases))
    print('exports   %d' % len(m.exports))
    cls = m.objc_classes()
    print('objc      %d classes, %d selector references, %d class references' % (
        len(cls), len(m.objc_selrefs()), len(m.objc_classrefs())))
    for k, (o, size) in sorted((k, v[:2]) for k, v in m.linkedit.items() if k != 'DYLD_INFO'):
        print('linkedit  %-20s 0x%x +0x%x' % (k, o, size))
    if m.encryption:
        print('encryption cryptoff 0x%x size 0x%x id %d' % m.encryption)


def cmd_sections(m, a):
    print('%-12s %-18s %-12s %-10s %-10s %s' % ('segment', 'section', 'address', 'size', 'offset', 'type'))
    for s in m.sections:
        print('%-12s %-18s 0x%09x 0x%-8x 0x%-8x %d' % (s.seg, s.name, s.addr, s.size, s.offset, s.flags & 0xFF))
    print('%d sections in %d segments' % (len(m.sections), len(m.segments)))


def cmd_symbols(m, a):
    rx = re.compile(a.grep) if a.grep else None; n = 0
    for s in m.symbols:
        k = m.sym_kind(s)
        if (a.defined and k != 'defined') or (a.undefined and k != 'undefined') or k == 'debug':
            continue
        if rx and not rx.search(s.name):
            continue
        ext = 'ext' if s.type & 1 else 'loc'
        lib = m.dylib_name((s.desc >> 8) & 0xFF) if k == 'undefined' else ''
        print('0x%09x %-9s %s %s %s' % (s.value, k, ext, s.name, lib)); n += 1
    print('%d symbols' % n, file=sys.stderr)


def imports_by_dylib(m):
    by = collections.OrderedDict()
    for i in range(1, len(m.dylibs) + 1):
        by[i] = []
    for imp in m.imports:
        by.setdefault(imp.ordinal, []).append(imp)
    return by


def cmd_imports(m, a):
    refs = m.import_refs() if a.calls else {}
    total = 0
    for ordn, imps in imports_by_dylib(m).items():
        print('%s  (%d)' % (m.dylib_name(ordn), len(imps)))
        for imp in sorted(imps, key=lambda i: i.name):
            total += 1
            extra = ''
            if a.calls:
                r = refs.get(imp.name, [])
                extra = '  calls %d, got refs %d' % (sum(1 for x in r if x[1] != 'got'), sum(1 for x in r if x[1] == 'got'))
            print('   %s%s%s' % (imp.name, ' (weak)' if imp.weak else '', extra))
    print('%d imports from %d dylibs' % (total, len(m.dylibs)))


def cmd_funcs(m, a):
    rx = re.compile(a.grep) if a.grep else None; n = 0
    for addr, size, name in m.funcs():
        if rx and not rx.search(name):
            continue
        print('0x%09x %7d %s' % (addr, size, name)); n += 1
    print('%d functions' % n, file=sys.stderr)


def cmd_objc(m, a):
    cls = m.objc_classes()
    for name, sup, addr, inst, clsm, protos in cls:
        print('@interface %s : %s%s  (0x%x)' % (name, sup, ' <%s>' % ', '.join(protos) if protos else '', addr))
        for sel, types, imp in clsm:
            print('   + %-60s 0x%x' % (sel, imp))
        for sel, types, imp in inst:
            print('   - %-60s 0x%x' % (sel, imp))
    cr = m.objc_classrefs()
    print('class references (%d): %s' % (len(cr), ', '.join(sorted(set(cr.values())))))
    sr = m.objc_selrefs()
    print('selector references (%d):' % len(sr))
    for s in sorted(set(sr.values())):
        print('   %s' % s)
    print('%d classes, %d class references, %d selector references' % (len(cls), len(cr), len(sr)))


def cmd_xrefs(m, a):
    t = int(a.target, 16) if a.target.startswith('0x') else m.by_name.get(a.target)
    stubs = m.stubs(); got = m.got()
    targets = {t} if t is not None else set()
    targets |= {x for x, n in stubs.items() if n == a.target} | {x for x, n in got.items() if n == a.target}
    n = 0
    for pc, kind, tg in m.scan_arm64():
        if tg in targets:
            f = m.func_at(pc)
            print('0x%09x %-4s %s+0x%x' % (pc, kind, f[2] or 'sub_%x' % f[0], pc - f[0]) if f else '0x%09x %s' % (pc, kind))
            n += 1
    print('%d references' % n)


def retarget(m):
    """The list of changes for platform iOS: [(kind, subject, verdict, note, left)]. `left` is True for what still has to be
    edited in this file; False for what is fine as it is, already done, or a step of the app bundle (libraries built for
    iOS, the signature). On the 469e slice every README edit shows up as left; on build/ut/ios/UnrealTournament none."""
    out = []
    ios = bool(m.build and m.build[0] == 2) or bool(m.version_min and m.version_min[0] == 'VERSION_MIN_IPHONEOS')
    if m.build:
        out.append(('build version', 'LC_BUILD_VERSION platform %s (%d) minos %s sdk %s' % (
            PLATFORM.get(m.build[0], '?'), m.build[0], m.build[1], m.build[2]), 'done' if ios else 'patch',
            'platform iOS' if ios else 'platform 2 (iOS), minos and sdk an iOS version (4 bytes each, in place)', not ios))
    elif m.version_min:
        out.append(('build version', '%s %s' % m.version_min[:2], 'done' if ios else 'patch', 'replace by LC_BUILD_VERSION '
                    'platform 2 or LC_VERSION_MIN_IPHONEOS (same size)', not ios))
    first = min((x.offset for x in m.sections if x.offset), default=0)
    out.append(('load commands', '%d bytes used, %d bytes free before the first section (0x%x)' % (
        m.sizeofcmds, first - m.header_end, first), 'available', 'room for longer install names and added commands', False))
    shim_ords = {i for i, (c, n, cur, compat) in enumerate(m.dylibs, 1) if ios_dylib_verdict(n)[0] == 'ours' and
                 'UTShim' in n}
    if m.entry is not None:
        stub = m.stubs().get(m.entry_addr)
        via = [i for i in m.imports if i.name == stub and i.ordinal in shim_ords] if stub else []
        if via:
            out.append(('entry', 'LC_MAIN 0x%x (__stubs entry of %s, bound to the shim)' % (m.entry_addr, stub), 'done',
                        'the shim enters UIKit (SDL_UIKitRunApp) and calls the exported _main', False))
        else:
            out.append(('entry', 'LC_MAIN 0x%x (%s)' % (m.entry_addr, ' '.join(m.by_addr.get(m.entry_addr, []))), 'patch',
                        'UIKit must run first: enter through SDL\'s UIKit run loop (the shim), which then calls this main', True))
    if m.dylinker:
        out.append(('dylinker', m.dylinker, 'available', 'same path on iOS', False))
    if 'CODE_SIGNATURE' in m.linkedit:
        out.append(('code signature', 'LC_CODE_SIGNATURE 0x%x +0x%x' % m.linkedit['CODE_SIGNATURE'][:2],
                    'sign' if ios else 'patch', 'a signature of the iOS file (made when the app is packaged)' if ios else
                    'invalid after any edit: remove; sign again with the developer identity and entitlements', not ios))
    else:
        out.append(('code signature', 'none', 'sign', 'sign with the developer identity when the app is packaged', False))
    if len(m.slices) > 1:
        out.append(('fat file', ', '.join(s[0] for s in m.slices), 'patch', 'ship the arm64 slice alone (thin file)', True))
    if m.fixup_format == 'chained fixups' and m.pointer_formats:
        out.append(('fixups', 'chained, pointer format %s' % ','.join(map(str, sorted(m.pointer_formats))), 'available',
                    'iOS 14+ dyld reads chained fixups of arm64 (formats 2 and 6)', False))
    elif m.fixup_format:
        out.append(('fixups', m.fixup_format, 'available', 'every iOS dyld reads the opcodes', False))
    if m.flags & 0x800000:
        out.append(('thread locals', 'MH_HAS_TLV_DESCRIPTORS', 'available', 'iOS 9+ on arm64', False))
    by = imports_by_dylib(m)
    for i, (c, n, cur, compat) in enumerate(m.dylibs, 1):
        v, note = ios_dylib_verdict(n)
        imps = by.get(i, [])
        if v == 'replace':
            mac_path = n.startswith('@executable_path/../')
            out.append(('dylib', '%s (%d imports)' % (n, len(imps)), 'patch' if mac_path else 'bundle',
                        'the macOS bundle layout: @rpath/<name> with LC_RPATH @executable_path/Frameworks' if mac_path else
                        note, mac_path))
            continue
        if v == 'ours':
            out.append(('dylib', '%s (%d imports)' % (n, len(imps)), 'bundle', note, False))
            continue
        versioned = '/Versions/' in n
        if v == 'available':
            out.append(('dylib', '%s (%d imports)' % (n, len(imps)), 'patch' if versioned else 'available',
                        note if versioned else 'iOS install name', versioned))
        else:
            out.append(('dylib', '%s (%d imports)' % (n, len(imps)), v, note, True))
        if v in ('shim', 'unknown') and 'libfmod' not in n:
            for imp in sorted(imps, key=lambda x: x.name):
                out.append(('import', '%s <- %s' % (imp.name, n.rsplit('/', 1)[-1]), 'shim',
                            'no iOS counterpart in that library', True))
        elif v == 'available':
            for imp in sorted(imps, key=lambda x: x.name):
                if imp.name in IOS_LIBSYSTEM:
                    vv = IOS_LIBSYSTEM[imp.name].split(':')[0].split(' ')[0]
                    out.append(('import', '%s <- %s' % (imp.name, n.rsplit('/', 1)[-1].replace('.B.dylib', '')), vv,
                                IOS_LIBSYSTEM[imp.name], vv != 'available'))
    for o_, imps in by.items():
        if o_ <= 0 and imps:
            out.append(('imports', '%d with %s' % (len(imps), SPECIAL_ORDINAL.get(o_, o_)), 'available',
                        'resolved by name at load time, any image', False))
    cr = sorted(set(v for v in m.objc_classrefs().values() if v.startswith('_OBJC_CLASS_$_NS') and
                    v[14:] in ('NSView', 'NSWindow', 'NSApplication', 'NSScreen', 'NSOpenGLContext', 'NSEvent', 'NSCursor',
                               'NSAlert', 'NSWorkspace', 'NSMenu', 'NSMenuItem', 'NSPasteboard', 'NSImage', 'NSColor',
                               'NSSpeechSynthesizer', 'NSOpenPanel', 'NSSavePanel', 'NSRunningApplication', 'NSTask')))
    for c in cr:
        out.append(('objc class', c, 'shim', 'AppKit class: no iOS counterpart of that name', True))
    return out


def cmd_retarget(m, a):
    rows = retarget(m)
    for kind, subj, v, note, left in rows:
        print('%-4s %-15s %-9s %s\n%31s%s' % ('LEFT' if left else '', kind, v, subj, '', note))
    c = collections.Counter((k, v) for k, _, v, _, _ in rows)
    print('\n' + ', '.join('%s %s: %d' % (k, v, n) for (k, v), n in sorted(c.items())))
    print('edits left in this file: %d' % sum(1 for r in rows if r[4]))


def selftest(m):
    """Checks of the reader against the file's own redundant tables. Returns [(check, ok, detail)]."""
    res = []
    def chk(name, ok, detail):
        res.append((name, bool(ok), detail))
    # 1. load commands fill sizeofcmds exactly
    chk('load commands', m.header_end == 32 + m.sizeofcmds, '%d commands end at 0x%x, header says 0x%x' % (
        len(m.commands), m.header_end, 32 + m.sizeofcmds))
    # 2. every section lies inside its segment
    bad = 0
    for sg in m.segments:
        for s in sg.sections:
            if not (sg.vmaddr <= s.addr and s.addr + s.size <= sg.vmaddr + sg.vmsize):
                bad += 1
    chk('sections in segments', bad == 0, '%d sections, %d outside' % (len(m.sections), bad))
    # 3. dysymtab ranges cover the symbol table
    if m.dysymtab:
        il, nl, ie, ne, iu, nu = m.dysymtab[:6]
        chk('dysymtab ranges', il == 0 and ie == nl and iu == ie + ne and iu + nu == len(m.symbols),
            'local %d + external %d + undefined %d = %d of %d' % (nl, ne, nu, nl + ne + nu, len(m.symbols)))
        und = [s for s in m.symbols[iu:iu + nu]]
        chk('undefined range is undefined', all(m.sym_kind(s) == 'undefined' for s in und), '%d symbols' % len(und))
        # 4. imports of the fixups == undefined symbols of the symbol table, with the same library ordinals
        a_ = {(s.name, (s.desc >> 8) & 0xFF) for s in und}
        b_ = {(i.name, i.ordinal & 0xFF) for i in m.imports}
        chk('imports = undefined symbols', a_ == b_, 'fixups %d, symbol table %d, only in fixups %d, only in symbols %d' % (
            len(b_), len(a_), len(b_ - a_), len(a_ - b_)))
        wr = {s.name for s in und if s.desc & 0x40}                       # N_WEAK_REF
        chk('weak imports = weak references', wr == m.weak_imports, 'fixups %d, symbol table %d, in both %d' % (
            len(m.weak_imports), len(wr), len(wr & m.weak_imports)))
    # 5. function starts: sorted, inside executable sections, and every defined text symbol that is external is a start
    fs = m.function_starts(); text = m.section('__TEXT', '__text')
    chk('function starts ascending', fs == sorted(fs) and len(set(fs)) == len(fs), '%d starts' % len(fs))
    inside = sum(1 for a in fs if text.addr <= a < text.addr + text.size)
    chk('function starts in __TEXT,__text', inside == len(fs), '%d of %d' % (inside, len(fs)))
    tsec = m.sections.index(text) + 1; sset = set(fs)
    tsyms = [s for s in m.symbols if m.sym_kind(s) == 'defined' and s.sect == tsec and
             not s.name.startswith(('ltmp', 'l_', 'L', 'GCC_except_table', '__mh_execute_header'))]
    hit = sum(1 for s in tsyms if s.value in sset)
    chk('text symbols are function starts', hit == len(tsyms), '%d of %d named text symbols' % (hit, len(tsyms)))
    # 6. function sizes sum to the section
    f = m.funcs(); tot = sum(x[1] for x in f)
    chk('function sizes fill __text', tot == text.addr + text.size - f[0][0], '%d bytes of %d (first start 0x%x)' % (
        tot, text.size, f[0][0]))
    # 7. the entry point is a function start
    if m.entry_addr is not None and m.entry_addr in m.stubs():              # the re-targeted iOS file enters through a stub
        chk('entry is a stub', True, '0x%x, __stubs entry of %s' % (m.entry_addr, m.stubs()[m.entry_addr]))
    elif m.entry_addr is not None:
        chk('entry is a function start', m.entry_addr in sset, '0x%x %s' % (m.entry_addr, m.by_addr.get(m.entry_addr, [''])[0]))
    # 8. every stub's first branch lands in its own GOT slot: decode adrp/ldr/br of each stub
    stubs = m.stubs(); got = m.got(); ok = n = 0
    for sa, name in stubs.items():
        w = struct.unpack('<3I', m.read(sa, 12)); n += 1
        if (w[0] & 0x9F000000) == 0x90000000 and (w[1] & 0xFFC00000) == 0xF9400000:
            imm = ((w[0] >> 5) & 0x7FFFF) << 2 | ((w[0] >> 29) & 3)
            if imm & 0x100000:
                imm -= 0x200000
            slot = (sa & ~0xFFF) + (imm << 12) + (((w[1] >> 10) & 0xFFF) << 3)
            ok += got.get(slot) == name
    chk('stubs load their own GOT slot', ok == n, '%d of %d stubs (indirect symbol table against the binds)' % (ok, n))
    # 9. every bind lies in a writable/data segment and names a known import
    names = {i.name for i in m.imports}
    okb = sum(1 for b in m.binds if (b.name in names or b.kind == "weak") and m.segment_of(b.addr) not in (None, '__TEXT', '__LINKEDIT'))
    chk('binds in data segments', okb == len(m.binds), '%d of %d' % (okb, len(m.binds)))
    # 10. rebase targets point into the image
    lo = min(s.vmaddr for s in m.segments if s.name != '__PAGEZERO'); hi = max(s.vmaddr + s.vmsize for s in m.segments)
    top = sum(1 for t in m._rebase_at.values() if t >> 63)
    okr = sum(1 for t in m._rebase_at.values() if lo <= t & 0x7FFFFFFFFFFFFFFF < hi)
    chk('rebase targets inside the image', okr == len(m._rebase_at), '%d of %d (%d with bit 63 set: type info names '
        'compared by string)' % (okr, len(m._rebase_at), top))
    # 11. Objective-C: every method implementation is a function start; every selector reference is a string of __objc_methname
    cls = m.objc_classes(); imps = [imp for c in cls for ml in (c[3], c[4]) for _, _, imp in ml]
    chk('objc method imps are function starts', all(i in sset for i in imps), '%d methods of %d classes' % (len(imps), len(cls)))
    mn = m.section('__TEXT', '__objc_methname'); sr = m.objc_selrefs()
    if mn:
        okk = sum(1 for a in sr if mn.addr <= (m.target(a) or 0) < mn.addr + mn.size)
        chk('selector references point into __objc_methname', okk == len(sr), '%d of %d' % (okk, len(sr)))
    # 12. bl targets: every direct call lands on a function start or a stub
    nbl = okbl = 0
    for pc, kind, t in m.scan_arm64():
        if kind == 'bl':
            nbl += 1; okbl += t in sset or t in stubs
    chk('bl targets are function starts or stubs', okbl == nbl, '%d of %d calls' % (okbl, nbl))
    return res


def cmd_selftest(m, a):
    res = selftest(m)
    for name, ok, detail in res:
        print('%-4s %-46s %s' % ('ok' if ok else 'FAIL', name, detail))
    bad = sum(1 for r in res if not r[1])
    print('%d checks, %d failed' % (len(res), bad))
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    def add(name, fn, **extra):
        p = sub.add_parser(name); p.add_argument('file'); p.add_argument('--arch', default='arm64'); p.set_defaults(fn=fn)
        return p
    add('info', cmd_info); add('sections', cmd_sections)
    p = add('symbols', cmd_symbols); p.add_argument('--defined', action='store_true')
    p.add_argument('--undefined', action='store_true'); p.add_argument('--grep')
    p = add('imports', cmd_imports); p.add_argument('--calls', action='store_true')
    p = add('funcs', cmd_funcs); p.add_argument('--grep')
    add('objc', cmd_objc)
    p = add('xrefs', cmd_xrefs); p.add_argument('target')
    add('retarget-check', cmd_retarget); add('selftest', cmd_selftest)
    a = ap.parse_args()
    m = MachO(a.file, a.arch)
    try:
        sys.exit(a.fn(m, a) or 0)
    except BrokenPipeError:
        pass


if __name__ == '__main__':
    main()
