#!/usr/bin/env python3
"""Check libUTShim.dylib and libfmod.dylib against the re-targeted 469e executable and the hand-written .tbd stubs (I02).

  ios_shim_check.py [--exe build/ut/ios/UnrealTournament] [--shim build/ut/ios/libUTShim.dylib]
                    [--fmod build/ut/ios/libfmod.dylib] [--tbd src/ios/shim/tbd]

Every check reads the files with macho.py (standard library only); nothing runs. Prints one line per check and a count;
exit status 1 when one fails.
"""
import argparse
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(1, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'tools'))      # tools/macho.py (the shared folder)
import macho  # noqa: E402
import ios_retarget  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..', '..'))
SHIM_NAME = '@rpath/libUTShim.dylib'
FMOD_NAME = '@rpath/libfmod.dylib'
MAIN_OFFSET = 0x5ab8                 # the macOS LC_MAIN entry (README, I01): _main
# the F4 guard's addresses (utshim.h)
INIT_MOV_X19, INIT_BL_CREATE, STUB_CREATE, INIT_RET = 0x10043da20, 0x10043da84, 0x1004da13c, 0x10043da88
SUPPORTS_TEXTURE_FORMAT = '__ZN20UFruCoReRenderDevice21SupportsTextureFormatE14ETextureFormat'
LDR_W0_X8_0x94 = 0xb9400000 | (0x94 // 4) << 10 | 8 << 5 | 0
FMOD_ERR_TABLE, FMOD_ERR_UNSUPPORTED = 0x1006815c8, 68


def read_tbd(path):
    """install name and exported symbols of a hand-written tbd (version 4, flow lists)"""
    text = open(path).read()
    if not text.startswith('--- !tapi-tbd'):
        raise SystemExit('%s: does not start with the tbd magic' % path)
    name = re.search(r"^install-name:\s*'([^']+)'", text, re.M).group(1)
    syms = set()
    for block in re.findall(r'(?:symbols|objc-classes):\s*\[([^\]]*)\]', text):
        syms.update(s.strip() for s in block.split(',') if s.strip())
    return name, syms


def bl_target(pc, word):
    if (word & 0xfc000000) != 0x94000000:
        return None
    imm = word & 0x03ffffff
    if imm & 0x02000000:
        imm -= 1 << 26
    return pc + 4 * imm


def may_write_x19(w):
    """conservative: True for any word that could write x19 (as Rd/Rt/Rt2, or as a base register with writeback)"""
    is_ldst = ((w >> 25) & 0b0101) == 0b0100
    if is_ldst:
        load = (w >> 22) & 1
        pair = ((w >> 27) & 0b111) == 0b101
        if load and ((w & 31) == 19 or (pair and ((w >> 10) & 31) == 19)):
            return True
        unsigned_offset = ((w >> 24) & 0x3b) == 0x39
        if ((w >> 5) & 31) == 19 and not unsigned_offset and not (pair and ((w >> 23) & 3) == 2):
            return True                  # base x19 with a form that may write it back
        return False
    return (w & 31) == 19


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--exe', default=os.path.join(ROOT, 'build/ut/ios/UnrealTournament'))
    ap.add_argument('--shim', default=os.path.join(ROOT, 'build/ut/ios/libUTShim.dylib'))
    ap.add_argument('--fmod', default=os.path.join(ROOT, 'build/ut/ios/libfmod.dylib'))
    ap.add_argument('--tbd', default=os.path.join(ROOT, 'src/ios/shim/tbd'))
    a = ap.parse_args()
    res = []

    def chk(name, ok, detail):
        res.append((name, bool(ok), detail))
        print('%-4s %-58s %s' % ('ok' if ok else 'FAIL', name, detail))

    exe = macho.MachO(a.exe)
    shim = macho.MachO(a.shim)
    fmod = macho.MachO(a.fmod)
    tbds = {}
    for f in sorted(os.listdir(a.tbd)):
        if f.endswith('.tbd'):
            n, s = read_tbd(os.path.join(a.tbd, f))
            tbds[n] = (f, s)

    # ---- the two dylibs themselves
    for lib, name, want_exports in ((shim, SHIM_NAME, set(ios_retarget.ROUTED)), (fmod, FMOD_NAME, None)):
        base = os.path.basename(lib.path)
        chk('%s: thin arm64' % base, len(lib.slices) == 1 and lib.arch == 'arm64' and lib.cputype == 0x0100000c,
            '%d slice(s), %s, cputype 0x%x' % (len(lib.slices), lib.arch, lib.cputype))
        chk('%s: a dylib, two-level namespace' % base, lib.filetype == 6 and lib.flags & 0x80 and lib.flags & 0x1,
            'filetype %d, flags 0x%x' % (lib.filetype, lib.flags))
        chk('%s: platform iOS' % base, lib.build and lib.build[0] == 2 and lib.version_min is None,
            'platform %s, minos %s, sdk %s' % lib.build[:3] if lib.build else 'no LC_BUILD_VERSION')
        chk('%s: install name' % base, lib.id_dylib and lib.id_dylib[1] == name, lib.id_dylib)
        chk('%s: has an LC_UUID' % base, lib.uuid, lib.uuid)
        st = macho.selftest(lib)
        chk('%s: macho.py selftest' % base, all(r[1] for r in st), '%d checks, %d failed' % (
            len(st), sum(1 for r in st if not r[1])))
        # imports only from the tbds, each symbol listed there
        deps = [d[1] for d in lib.dylibs]
        chk('%s: every dependent dylib has a tbd' % base, all(d in tbds for d in deps), ', '.join(deps))
        bad = [i.name for i in lib.imports if lib.dylib_name(i.ordinal) not in tbds or
               i.name not in tbds[lib.dylib_name(i.ordinal)][1]]
        chk('%s: every import is in its dylib\'s tbd' % base, not bad, '%d imports, %d not in a tbd%s' % (
            len(lib.imports), len(bad), (': ' + ', '.join(bad)) if bad else ''))
        chk('%s: no weak imports, no flat lookups' % base, not lib.weak_imports and all(
            i.ordinal > 0 for i in lib.imports), '%d weak' % len(lib.weak_imports))
        if want_exports is not None:
            ex = set(lib.exports)
            chk('%s: exports exactly the routed names' % base, ex == want_exports, '%d exported, %d routed, extra %s, '
                'missing %s' % (len(ex), len(want_exports), sorted(ex - want_exports), sorted(want_exports - ex)))
    used = set()
    for lib in (shim, fmod):
        used |= {(lib.dylib_name(i.ordinal), i.name) for i in lib.imports}
    spare = sorted('%s %s' % (tbds[n][0], s) for n, (f, syms) in tbds.items() for s in syms if (n, s) not in used)
    chk('tbds list only symbols in use', not spare, '%d tbds, %d symbols, %d unused%s' % (
        len(tbds), sum(len(s) for _, s in tbds.values()), len(spare), (': ' + ', '.join(spare)) if spare else ''))
    sh_init = shim.section('__TEXT', '__init_offsets') or shim.section('__DATA_CONST', '__mod_init_func')
    chk('libUTShim.dylib: one initializer (the CAMetalLayer constructor)', sh_init and sh_init.size in (4, 8),
        '%s %d bytes' % (sh_init.name, sh_init.size) if sh_init else 'none')

    # ---- against the executable's imports
    ords = {d[1]: i for i, d in enumerate(exe.dylibs, 1)}
    for lib, name, expect in ((shim, SHIM_NAME, len(ios_retarget.ROUTED)), (fmod, FMOD_NAME, 31)):
        base = os.path.basename(lib.path)
        imps = sorted(i.name for i in exe.imports if i.ordinal == ords.get(name))
        have = [n for n in imps if n in lib.exports]
        chk('executable -> %s: imports bound there are exported' % base, len(have) == len(imps) == expect,
            '%d of %d (expected %d)%s' % (len(have), len(imps), expect, (', missing ' + ', '.join(
                sorted(set(imps) - set(have)))) if len(have) != len(imps) else ''))
        if lib is fmod:
            chk('libfmod.dylib: exports exactly the executable\'s FMOD imports', set(lib.exports) == set(imps),
                '%d exported, %d imported' % (len(lib.exports), len(imps)))
        cmd = exe.dylibs[ords[name] - 1]
        need = tuple(int(x) for x in cmd[3].split('.'))
        cur = tuple(int(x) for x in lib.id_dylib[2].split('.'))
        chk('%s: current version >= the compatibility the executable records' % base, cur >= need,
            'current %s, needed %s' % (lib.id_dylib[2], cmd[3]))
    routed = sorted(i.name for i in exe.imports if i.ordinal == ords.get(SHIM_NAME))
    chk('executable: the shim\'s ordinal binds exactly ROUTED', routed == sorted(ios_retarget.ROUTED),
        '%d imports at ordinal %d' % (len(routed), ords.get(SHIM_NAME, 0)))

    # ---- the entry
    stubs = exe.stubs()
    gest = [ad for ad, n in stubs.items() if n == '_Gestalt']
    chk('executable: LC_MAIN is the __stubs entry of _Gestalt', gest and exe.entry_addr == gest[0],
        'entry 0x%x, _Gestalt stub %s' % (exe.entry_addr, hex(gest[0]) if gest else None))
    chk('executable: _main exported at the old entry (dlsym RTLD_MAIN_ONLY "main")',
        exe.exports.get('_main') == exe.text_base + MAIN_OFFSET, '_main 0x%x' % (exe.exports.get('_main') or 0))
    calls = [r for r in exe.import_refs().get('_Gestalt', []) if r[1] != 'got']
    chk('executable: one call of _Gestalt besides the entry (appPlatformPreInit)', len(calls) == 1 and
        'appPlatformPreInit' in (exe.func_at(calls[0][0]) or (0, 0, ''))[2], ', '.join('0x%x' % c[0] for c in calls))

    # ---- the F4 guard's constants
    w_mov, w_bl = exe.u32(INIT_MOV_X19), exe.u32(INIT_BL_CREATE)
    f = exe.func_at(INIT_MOV_X19)
    chk('Init: mov x19, x0 at 0x%x' % INIT_MOV_X19, w_mov == 0xaa0003f3 and f and 'UFruCoReRenderDevice4Init' in f[2],
        '%08x in %s' % (w_mov, f[2] if f else None))
    chk('Init: bl at 0x%x calls the _MTLCreateSystemDefaultDevice stub' % INIT_BL_CREATE,
        bl_target(INIT_BL_CREATE, w_bl) == STUB_CREATE and stubs.get(STUB_CREATE) == '_MTLCreateSystemDefaultDevice'
        and INIT_RET == INIT_BL_CREATE + 4, 'target %s = %s' % (
            hex(bl_target(INIT_BL_CREATE, w_bl) or 0), stubs.get(STUB_CREATE)))
    between = [(ad, exe.u32(ad)) for ad in range(INIT_MOV_X19 + 4, INIT_BL_CREATE, 4)]
    writes = [hex(ad) for ad, w in between if may_write_x19(w)]
    chk('Init: x19 not written between the two', not writes, '%d instructions, %d may write x19%s' % (
        len(between), len(writes), (': ' + ', '.join(writes)) if writes else ''))
    stf = exe.by_name.get(SUPPORTS_TEXTURE_FORMAT)
    words = [exe.u32(stf + 4 * i) for i in range(14)] if stf else []
    chk('SupportsTextureFormat reads this+0x94 (SupportsTC)', LDR_W0_X8_0x94 in words,
        'ldr w0, [x8, #0x94] (%08x) at %s' % (LDR_W0_X8_0x94, hex(stf + 4 * words.index(LDR_W0_X8_0x94))
                                               if LDR_W0_X8_0x94 in words else None))

    # ---- FMOD_ERR_UNSUPPORTED from the executable's own error table
    k, t = exe.pointer(FMOD_ERR_TABLE + 8 * FMOD_ERR_UNSUPPORTED)
    s = exe.cstring(t) if k == 'rebase' else None
    chk('FMOD error 68 is "not supported" in the executable\'s table', s and s.startswith('A command issued was not '
        'supported'), repr(s))

    bad = sum(1 for r in res if not r[1])
    print('ios_shim_check: %d checks, %d failed' % (len(res), bad))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
