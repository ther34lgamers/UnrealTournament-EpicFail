#!/usr/bin/env python3
"""Turn the arm64 slice of the UT 469e macOS executable into an iOS Mach-O (stage 2 of PORTING_PLAN.md section 4).

Applies the edits of docs/re/README.md ("The edits to the thin arm64 file") and ledger I01, nothing else:

  1. thin: the arm64 slice alone (fat file -> slice at 0x918000)
  2. LC_BUILD_VERSION: platform 2 (iOS), minos/sdk as given (default 15.0 / 17.0)
  3. bundled dylibs: @executable_path/../Frameworks/<lib> -> @rpath/<lib>, plus one LC_RPATH @executable_path/Frameworks
  5. system frameworks: drop the Versions/<letter> part (iOS frameworks are flat)
  6. Cocoa (ordinal 6, no imports) -> @rpath/libUTShim.dylib, the shim
  7. ApplicationServices (15) -> UIKit, CoreServices (17) -> QuartzCore (both bind nothing once edit 8 is done)
  8. the library-ordinal opcode of each routed import (lazy bind stream) -> 6, and the same ordinal in the symbol table's n_desc
  9. LC_MAIN entry -> the __stubs entry of _Gestalt (routed to the shim: its first call is the entry, see I02)
 10. LC_CODE_SIGNATURE removed (command zeroed, signature bytes cut off, __LINKEDIT shortened); signing is a packaging step

__TEXT,__text and every other byte stay as they are; `--check` proves that by comparing the output with the source slice
byte for byte (every differing byte must lie in a recorded edit). Standard library only (plus macho.py next to it).

  ios_retarget.py [--src FAT_OR_THIN] [--out build/ut/ios/UnrealTournament] [--minos 15.0] [--sdk 17.0] [--ledger]
"""
import argparse
import hashlib
import json
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(1, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'tools'))      # tools/macho.py (the shared folder)
import macho  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..', '..'))
SRC = os.path.join(ROOT, 'third_party/oldunreal-469e/patch-macos/OldUnreal-UTPatch-469e/UnrealTournament.app/Contents/MacOS/'
                         'UnrealTournament')
OUT = os.path.join(ROOT, 'build/ut/ios/UnrealTournament')
SLICE_SHA256 = '61f2c79ca483807122c8be7cf4795d49268929fb32cb3c3cd3aadade45dda257'

SHIM = '@rpath/libUTShim.dylib'
SHIM_ORDINAL = 6                     # the Cocoa command: 0 imports, so its ordinal is free for the shim
RPATH = '@executable_path/Frameworks'
ENTRY_IMPORT = '_Gestalt'
# imports whose binds go to the shim (README edit 8, I02): the 12 of M03 without an iOS counterpart, the executable path
# (appChdirSystem, M05 P3), iconvctl (M05 P7) and the default Metal device (shader library interception, I03)
ROUTED = ['_DisposeSpeechChannel', '_NewSpeechChannel', '_SpeakText', '_SpeechBusy', '_StopSpeech', '_Gestalt',
          '_LSOpenCFURLRef', '_fork', '_system', '_posix_spawn', '_MTLCopyAllDevicesWithObserver', '_MTLRemoveDeviceObserver',
          '__NSGetExecutablePath', '_iconvctl', '_MTLCreateSystemDefaultDevice']
RENAME = {   # install names, old -> new (all new names are shorter: every command keeps its size and place)
    '@executable_path/../Frameworks/libxmp.4.dylib': '@rpath/libxmp.4.dylib',
    '@executable_path/../Frameworks/libopenal.1.dylib': '@rpath/libopenal.1.dylib',
    '@executable_path/../Frameworks/libSDL2-2.0.0.dylib': '@rpath/libSDL2-2.0.0.dylib',
    '@executable_path/../Frameworks/libmpg123.dylib': '@rpath/libmpg123.dylib',
    '@executable_path/../Frameworks/libsndfile.1.dylib': '@rpath/libsndfile.1.dylib',
    '@executable_path/../Frameworks/libfmod.dylib': '@rpath/libfmod.dylib',
    '/System/Library/Frameworks/Metal.framework/Versions/A/Metal': '/System/Library/Frameworks/Metal.framework/Metal',
    '/System/Library/Frameworks/Foundation.framework/Versions/C/Foundation':
        '/System/Library/Frameworks/Foundation.framework/Foundation',
    '/System/Library/Frameworks/Cocoa.framework/Versions/A/Cocoa': SHIM,
    '/System/Library/Frameworks/CoreGraphics.framework/Versions/A/CoreGraphics':
        '/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics',
    '/System/Library/Frameworks/MetalKit.framework/Versions/A/MetalKit':
        '/System/Library/Frameworks/MetalKit.framework/MetalKit',
    '/System/Library/Frameworks/ApplicationServices.framework/Versions/A/ApplicationServices':
        '/System/Library/Frameworks/UIKit.framework/UIKit',
    '/System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation':
        '/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation',
    '/System/Library/Frameworks/CoreServices.framework/Versions/A/CoreServices':
        '/System/Library/Frameworks/QuartzCore.framework/QuartzCore',
}
LC_RPATH, LC_CODE_SIGNATURE = 0x8000001C, 0x1D


def vers(s):
    p = [int(x) for x in s.split('.')] + [0, 0]
    return p[0] << 16 | p[1] << 8 | p[2]


class Editor:
    def __init__(self, data):
        self.d = bytearray(data); self.edits = []

    def put(self, off, new, what, edit):
        old = bytes(self.d[off:off + len(new)])
        if old == new:
            raise SystemExit('edit %s at 0x%x changes nothing' % (edit, off))
        self.d[off:off + len(new)] = new
        self.edits.append({'edit': edit, 'offset': off, 'size': len(new), 'old': old.hex(), 'new': new.hex(), 'what': what})


def retarget(src_bytes, minos, sdk):
    tmp = os.path.join(os.path.dirname(OUT), '.slice.tmp')
    os.makedirs(os.path.dirname(tmp), exist_ok=True)
    slices = macho.fat_slices(src_bytes)
    arm = [s for s in slices if s[0] == 'arm64']
    if not arm:
        raise SystemExit('no arm64 slice')
    _, so, ss = arm[0]
    thin = src_bytes[so:so + ss]
    if hashlib.sha256(thin).hexdigest() != SLICE_SHA256:
        raise SystemExit('the arm64 slice is not the 469e one (SHA-256 differs); the offsets in I01 would not hold')
    open(tmp, 'wb').write(thin)
    m = macho.MachO(tmp); os.unlink(tmp)
    ed = Editor(thin)
    ed.edits.append({'edit': 1, 'offset': 0, 'size': 0, 'old': '', 'new': '',
                     'what': 'thin: arm64 slice of the fat file (offset 0x%x, 0x%x bytes) written alone' % (so, ss)})
    cmds = {o: (n, sz) for n, o, sz in m.commands}
    # 2. build version
    bv = [o for n, o, sz in m.commands if n == 'BUILD_VERSION'][0]
    ed.put(bv + 8, struct.pack('<I', 2), 'LC_BUILD_VERSION platform 1 (macOS) -> 2 (iOS)', 2)
    ed.put(bv + 12, struct.pack('<I', vers(minos)), 'LC_BUILD_VERSION minos 11.0.0 -> %s' % minos, 2)
    ed.put(bv + 16, struct.pack('<I', vers(sdk)), 'LC_BUILD_VERSION sdk 26.0.0 -> %s' % sdk, 2)
    # 3, 5, 6, 7. install names
    ordinal = 0
    for n, o, sz in m.commands:
        if n not in macho.DYLIB_CMDS:
            continue
        ordinal += 1
        noff = struct.unpack_from('<I', thin, o + 8)[0]
        old = macho.cstr(thin, o + noff)
        new = RENAME.get(old)
        if new is None:
            continue
        room = sz - noff
        if len(new) + 1 > room:
            raise SystemExit('%s does not fit in %d bytes' % (new, room))
        edit = 6 if new == SHIM else 7 if old.split('/')[-1] in ('ApplicationServices', 'CoreServices') else \
            3 if old.startswith('@') else 5
        ed.put(o + noff, new.encode() + bytes(room - len(new)), 'ordinal %d %s: %s -> %s' % (ordinal, n, old, new), edit)
    # 8. ordinal opcodes and symbol table ordinals
    lazy_lo, lazy_size = m.linkedit['DYLD_INFO'][6:8]
    for name in ROUTED:
        bs = [b for b in m.binds if b.name == name]
        if not bs or any(b.kind != 'lazy' for b in bs):
            raise SystemExit('%s: expected lazy binds only, found %s' % (name, [b.kind for b in bs]))
        ops = [o for o, users in m.ordinal_opcode_users.items() if name in users]
        if len(ops) != 1 or m.ordinal_opcode_users[ops[0]] != {name}:
            raise SystemExit('%s: its ordinal opcode is shared or missing' % name)
        o = ops[0]
        if not lazy_lo <= o < lazy_lo + lazy_size:
            raise SystemExit('%s: opcode outside the lazy bind stream' % name)
        op = thin[o]
        if op & 0xF0 == 0x10:
            new = bytes([0x10 | SHIM_ORDINAL]); old_ord = op & 15
        elif op == 0x20 and thin[o + 1] < 0x80:
            new = bytes([0x20, SHIM_ORDINAL]); old_ord = thin[o + 1]
        else:
            raise SystemExit('%s: opcode 0x%02x not handled' % (name, op))
        ed.put(o, new, '%s: SET_DYLIB_ORDINAL %d -> %d (lazy pointer 0x%x)' % (name, old_ord, SHIM_ORDINAL, bs[0].addr), 8)
    symoff, nsyms, stroff, strsize = m.symtab
    iu, nu = m.dysymtab[4], m.dysymtab[5]
    want = set(ROUTED)
    for i in range(iu, iu + nu):
        so_ = symoff + 16 * i
        strx = struct.unpack_from('<I', thin, so_)[0]
        nm = macho.cstr(thin, stroff + strx)
        if nm in want:
            want.discard(nm)
            ed.put(so_ + 7, bytes([SHIM_ORDINAL]), '%s: n_desc library ordinal %d -> %d (symbol %d)' % (
                nm, thin[so_ + 7], SHIM_ORDINAL, i), 8)
    if want:
        raise SystemExit('not in the symbol table: %s' % sorted(want))
    # 9. entry
    stub = [a for a, n in m.stubs().items() if n == ENTRY_IMPORT][0]
    mo = [o for n, o, sz in m.commands if n == 'MAIN'][0]
    ed.put(mo + 8, struct.pack('<Q', stub - m.text_base), 'LC_MAIN entryoff 0x%x (_main) -> 0x%x (__stubs entry of %s, 0x%x)' % (
        m.entry, stub - m.text_base, ENTRY_IMPORT, stub), 9)
    # 10. code signature out, LC_RPATH in (same place: the signature command is the last one)
    cs = [(o, sz) for n, o, sz in m.commands if n == 'CODE_SIGNATURE']
    if not cs or cs[0][0] + cs[0][1] != m.header_end:
        raise SystemExit('LC_CODE_SIGNATURE is not the last load command')
    cso, cssz = cs[0]
    dataoff, datasize = struct.unpack_from('<II', thin, cso + 8)
    if dataoff + datasize != len(thin):
        raise SystemExit('the signature is not at the end of the file')
    ends = [stroff + strsize] + [v[0] + v[1] for k, v in m.linkedit.items() if k not in ('DYLD_INFO', 'CODE_SIGNATURE')]
    ends += [a + b for a, b in zip(m.linkedit['DYLD_INFO'][0::2], m.linkedit['DYLD_INFO'][1::2])]
    if max(ends) > dataoff:
        raise SystemExit('linkedit data after the signature')
    rp = RPATH.encode() + b'\0'
    rsz = (12 + len(rp) + 7) & ~7
    rcmd = struct.pack('<III', LC_RPATH, rsz, 12) + rp + bytes(rsz - 12 - len(rp))
    first = min(s.offset for s in m.sections if s.offset)
    if bytes(thin[m.header_end:cso + rsz]) != bytes(cso + rsz - m.header_end) or cso + rsz > first:
        raise SystemExit('no free room for LC_RPATH')
    ed.put(cso, rcmd, 'LC_CODE_SIGNATURE (dataoff 0x%x, 0x%x bytes) replaced by LC_RPATH %s (%d bytes)' % (
        dataoff, datasize, RPATH, rsz), 10)
    ncmds, sizeofcmds = struct.unpack_from('<II', thin, 16)
    ed.put(20, struct.pack('<I', sizeofcmds - cssz + rsz), 'sizeofcmds %d -> %d (ncmds stays %d: one out, one in)' % (
        sizeofcmds, sizeofcmds - cssz + rsz, ncmds), 10)
    le = [(n, o) for n, o, sz in m.commands if n == 'SEGMENT_64' and thin[o + 8:o + 24].rstrip(b'\0') == b'__LINKEDIT'][0][1]
    va, vs, fo, fs = struct.unpack_from('<QQQQ', thin, le + 24)
    nfs = dataoff - fo; nvs = (nfs + 0x3FFF) & ~0x3FFF
    ed.put(le + 32, struct.pack('<Q', nvs), '__LINKEDIT vmsize 0x%x -> 0x%x' % (vs, nvs), 10)
    ed.put(le + 48, struct.pack('<Q', nfs), '__LINKEDIT filesize 0x%x -> 0x%x' % (fs, nfs), 10)
    out = bytes(ed.d[:dataoff])
    ed.edits.append({'edit': 10, 'offset': dataoff, 'size': -datasize, 'old': '', 'new': '',
                     'what': 'file cut at 0x%x: the %d bytes of the old signature dropped' % (dataoff, datasize)})
    return out, ed.edits, m


def check(src_thin, out, edits):
    """Re-read the output and count the checks; returns (results, failures)."""
    res = []
    def chk(name, ok, detail):
        res.append((name, bool(ok), detail))
    tmp = OUT + '.check.tmp'
    open(tmp, 'wb').write(out)
    try:
        m = macho.MachO(tmp)
    finally:
        os.unlink(tmp)
    chk('thin file', len(m.slices) == 1 and m.slice_offset == 0 and m.arch == 'arm64', '%d slice(s), %s' % (
        len(m.slices), m.arch))
    chk('platform iOS', m.build and m.build[0] == 2, 'platform %s minos %s sdk %s' % m.build[:3])
    covered = bytearray(len(out))
    for e in edits:
        if e['size'] > 0:
            covered[e['offset']:e['offset'] + e['size']] = b'\1' * e['size']
    diff = [i for i in range(len(out)) if out[i] != src_thin[i]]
    outside = [i for i in diff if not covered[i]]
    chk('every changed byte is a recorded edit', not outside, '%d bytes differ, %d outside the %d edits' % (
        len(diff), len(outside), sum(1 for e in edits if e['size'] > 0)))
    chk('file is the slice cut at the signature', len(out) == m.linkedit.get('CODE_SIGNATURE', (len(out), 0))[0] and
        len(src_thin) - len(out) == 0x1E820, '%d bytes (source %d)' % (len(out), len(src_thin)))
    t = m.section('__TEXT', '__text')
    chk('__TEXT,__text byte-identical', out[t.offset:t.offset + t.size] == src_thin[t.offset:t.offset + t.size],
        '0x%x bytes at 0x%x, SHA-256 %s' % (t.size, t.offset, hashlib.sha256(out[t.offset:t.offset + t.size]).hexdigest()[:16]))
    segs_same = all(out[s.fileoff:s.fileoff + s.filesize] == src_thin[s.fileoff:s.fileoff + s.filesize]
                    for s in m.segments if s.name in ('__DATA_CONST', '__DATA'))
    chk('__DATA_CONST and __DATA byte-identical', segs_same, 'data segments unchanged')
    text_seg = [s for s in m.segments if s.name == '__TEXT'][0]
    hdr_end = 32 + m.sizeofcmds
    chk('__TEXT after the load commands byte-identical', out[hdr_end:text_seg.filesize] == src_thin[hdr_end:text_seg.filesize],
        '0x%x-0x%x' % (hdr_end, text_seg.filesize))
    chk('no code signature', 'CODE_SIGNATURE' not in m.linkedit, 'LC_CODE_SIGNATURE absent')
    chk('LC_RPATH', m.rpaths == [RPATH], ', '.join(m.rpaths))
    bad = [n for c, n, cur, compat in m.dylibs if '/Versions/' in n or '/../' in n or 'Cocoa' in n or
           'ApplicationServices' in n or 'CoreServices' in n]
    chk('no macOS install names left', not bad, '%d dylibs, %d with a macOS path' % (len(m.dylibs), len(bad)))
    chk('shim at ordinal 6', m.dylibs[SHIM_ORDINAL - 1][1] == SHIM, m.dylibs[SHIM_ORDINAL - 1][1])
    to_shim = sorted(i.name for i in m.imports if i.ordinal == SHIM_ORDINAL)
    chk('routed imports bind to the shim', to_shim == sorted(ROUTED), '%d of %d' % (len(set(to_shim) & set(ROUTED)),
                                                                                  len(ROUTED)))
    left = {o: [i.name for i in m.imports if i.ordinal == o] for o in (15, 17)}
    chk('UIKit and QuartzCore ordinals bind nothing', not left[15] and not left[17], 'ordinal 15: %d, 17: %d' % (
        len(left[15]), len(left[17])))
    und = [s for s in m.symbols[m.dysymtab[4]:m.dysymtab[4] + m.dysymtab[5]]]
    a_ = {(s.name, (s.desc >> 8) & 0xFF) for s in und}; b_ = {(i.name, i.ordinal & 0xFF) for i in m.imports}
    chk('symbol table ordinals = bind ordinals', a_ == b_, '%d undefined symbols, %d differ' % (len(a_), len(a_ ^ b_)))
    stub = [a for a, n in m.stubs().items() if n == ENTRY_IMPORT][0]
    chk('entry is the %s stub' % ENTRY_IMPORT, m.entry_addr == stub, 'LC_MAIN -> 0x%x' % m.entry_addr)
    chk('_main still exported', m.exports.get('_main') == 0x100005ab8, '_main 0x%x' % (m.exports.get('_main') or 0))
    st = macho.selftest(m)
    nbad = [r for r in st if not r[1]]
    chk('macho.py selftest on the output', not nbad, '%d checks, %d failed%s' % (len(st), len(nbad), (
        ': ' + ', '.join(r[0] for r in nbad)) if nbad else ''))
    rows = [r for r in macho.retarget(m) if r[4]]
    chk('retarget-check: nothing left in the file', not rows, '%d edits left' % len(rows))
    return res


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--src', default=SRC); ap.add_argument('--out', default=OUT)
    ap.add_argument('--minos', default='15.0'); ap.add_argument('--sdk', default='17.0')
    ap.add_argument('--ledger', action='store_true', help='print the edits as markdown table rows')
    a = ap.parse_args()
    src = open(a.src, 'rb').read()
    out, edits, m = retarget(src, a.minos, a.sdk)
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    open(a.out, 'wb').write(out)
    json.dump({'source_slice_sha256': SLICE_SHA256, 'output_sha256': hashlib.sha256(out).hexdigest(), 'shim': SHIM,
               'shim_ordinal': SHIM_ORDINAL, 'routed': ROUTED, 'entry_import': ENTRY_IMPORT, 'edits': edits},
              open(a.out + '.edits.json', 'w'), indent=1)
    sl = [s for s in macho.fat_slices(src) if s[0] == 'arm64'][0]
    res = check(src[sl[1]:sl[1] + sl[2]], out, edits)
    if a.ledger:
        print('| # | Offset | Bytes before | Bytes after | What |\n|---|---|---|---|---|')
        for e in edits:
            print('| %d | %s | %s | %s | %s |' % (e['edit'], '0x%x' % e['offset'] if e['size'] else '-',
                                                  '`%s`' % e['old'] if e['old'] else '-',
                                                  '`%s`' % e['new'] if e['new'] else '-', e['what']))
        print()
    print('%s: %d bytes, SHA-256 %s, %d edits' % (a.out, len(out), hashlib.sha256(out).hexdigest(),
                                                  sum(1 for e in edits if e['size'] > 0)))
    for name, ok, detail in res:
        print('%-4s %-46s %s' % ('ok' if ok else 'FAIL', name, detail))
    bad = sum(1 for r in res if not r[1])
    print('%d checks, %d failed' % (len(res), bad))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
