#!/usr/bin/env python3
"""Let OldUnreal's 469e macOS executable load native modules (<Package>.dylib), as its Linux and Windows builds do.

    tools/macos/mac_engine_patch.py <executable>            patch in place (both slices): UnrealTournament or UCC of 469e
    tools/macos/mac_engine_patch.py --check <executable>    say per slice: stock, patched or unknown
    tools/macos/mac_engine_patch.py --user-folder "Nerf Arena Blast" <executable>
                                                            also name the settings folder (see below)
    tools/macos/mac_engine_patch.py --folder-only --user-folder "<name>" <executable>
                                                            only the folder: for 469e's UCC, which has no dlopen to load
                                                            modules with but writes decompressed maps and its ini to that
                                                            folder, and for 227k's Unreal and UCC (227k loads modules itself;
                                                            its folder is "/Unreal", so at most 6 characters)

Why: 469e's macOS app is one executable built with __STATIC_LINK. Its appGetDllHandle is a stub that returns (void*)-1
without loading anything, so UObject::BindPackage never loads a package's module and a native mod (UTPad, NabCompat, DS9's
modules, XOpenGLDrvEX) cannot run. This tool puts a routine of ours (getdll_arm64.s, getdll_x86_64.s beside this file,
assembled with Xcode's clang; the bytes are below) into the unused gap between the load commands and __TEXT,__text, which
is mapped executable, and makes appGetDllHandle branch to it. The routine converts the UTF-32 path to UTF-8, appends
".dylib", calls the executable's own _dlopen stub (RTLD_LAZY|RTLD_GLOBAL|RTLD_NODELETE) and returns the handle, or -1 as the
stub did when there is no such file (all of the stock packages), so BindPackage goes on exactly as before for them.
The module itself registers its classes and natives (src/native/common/MacStaticModule.h).

Nothing else changes; the code signature is broken by the edit, so the app is signed again afterwards (codesign -s - or an
identity). --user-folder renames the folder in ~/Library/Application Support that 469e keeps the player's settings, logs,
saves and data in ("/Unreal Tournament", a UTF-32 string used only by FFileManagerLinux::Init), so a game of ours on 469e
(NAB, DS9) does not share Unreal Tournament's; the new name is at most as long as the old one. The tool refuses a slice whose appGetDllHandle is not the stock stub of 469e (pinned SHA-256 below) or whose gap
is not all zero bytes. 227k's macOS executable needs no patch: its appGetDllHandle calls dlopen.
"""
import hashlib, os, struct, sys

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..'))      # tools/macho.py
import macho  # noqa: E402

# assembled getdll_<arch>.s (__TEXT,__text of the object), the offset of its call to _dlopen, the relocation kind
ROUTINE = {
    'arm64': (bytes.fromhex(
        'fd7bbfa9fd030091ff0740d1e1030091e4c33f913f0004eb02050054024440b8a20300345f000271230300545f002071430200542300a052'
        '5f00036b03010054437c1253630c1c322314003843440c53630019322314003804000014437c0c5363081b3223140038432c065363001932'
        '2314003804000014437c065363041a3223140038421400124200193222140038e1ffff17c2858c52228fad72220000b9224d8c52220400b9'
        'e00300912111805200000094400000b500008092bf030091fd7bc1a8c0035fd6'), 0xb0),
    'x86_64': (bytes.fromhex(
        '554889e54881ec001000004889e64c8d8424f00f00004c39c60f83ae0000008b074883c70485c00f84810000003d8000000072703d00080000'
        '72513d00000100722589c1c1e91281c9f0000000880e48ffc689c1c1e90c83e13f81c980000000880e48ffc6eb1089c1c1e90c81c9e000000088'
        '0e48ffc689c1c1e90683e13f81c980000000880e48ffc6eb1089c1c1e90681c9c0000000880e48ffc683e03f0d80000000880648ffc6e968ffff'
        'ffc7062e64796cc74604696200004889e7be89000000e8000000004885c0750748c7c0ffffffffc9c3'), 0xc4),
}
# SHA-256 of 469e's stock appGetDllHandle (from its symbol to appFreeDllHandle), per slice: UnrealTournament, then UCC
STOCK = {
    'arm64': (0x60, {'1315d2a66d9cc115c7baf80d7951a96527cbdcca8434810ff63511024321e232',
                     '1f8b6bdc0860c517e856a45ba8b966614bf843ff3ca3b8dc91d2f1dbce8d10f9'}),
    'x86_64': (0x50, {'7b600493d7318792dfda7ba54a4aa497aaf5dc3037714171eb649d13e4bd7ddd',
                      'd85dd361b94645c615fdb7682a74f8a22c30bb3b098cca96f271badcab6e064a'}),
}
GET, FREE = '__Z15appGetDllHandlePKw', '__Z16appFreeDllHandlePv'


def plan(path, arch):
    """(slice file offset, function vmaddr, routine vmaddr, bytes for the function start, routine bytes, state)."""
    m = macho.MachO(path, arch)
    f, g = m.by_name.get(GET), m.by_name.get(FREE)
    if f is None or g is None:
        return None, 'unknown (no %s)' % GET
    size, digest = STOCK[arch]
    body = m.read(f, g - f)
    code, call = ROUTINE[arch]
    text = m.section('__TEXT', '__text')
    end_cmds = 32 + m.sizeofcmds
    at = (text.addr - 0x200 - len(code)) & ~0xf                           # routine address, in the gap before __text
    head = m.segments[[s.name for s in m.segments].index('__TEXT')]
    if arch == 'arm64':
        jump = struct.pack('<I', 0x14000000 | (((at - f) >> 2) & 0x3ffffff))
    else:
        jump = b'\xe9' + struct.pack('<i', at - (f + 5))
    if body[:len(jump)] == jump and m.read(at, len(code))[:call] == code[:call]:
        return None, 'patched'
    if len(body) != size or hashlib.sha256(body).hexdigest() not in digest:
        return None, 'unknown (appGetDllHandle is not 469e\'s stock stub)'
    if at - head.vmaddr < end_cmds + 0x400 or any(m.read(at - 16, len(code) + 32)):
        return None, 'unknown (the gap before __text is not free)'
    stub = {n: a for a, n in m.stubs().items()}.get('_dlopen')
    if stub is None:
        return None, 'unknown (no _dlopen stub)'
    code = bytearray(code)
    if arch == 'arm64':
        struct.pack_into('<I', code, call, 0x94000000 | (((stub - (at + call)) >> 2) & 0x3ffffff))
    else:
        struct.pack_into('<i', code, call, stub - (at + call + 4))
    return (m.slice_offset, m.off(f), m.off(at), jump, bytes(code)), 'stock'


FOLDERS = ('/Unreal Tournament', '/Unreal')      # 469e's, 227k's (each a UTF-32 string of its own in the executables)


def folder_edits(path, name):
    """[(file offset, bytes)] that make every slice's '/Unreal Tournament' (469e) or '/Unreal' (227k) read '/<name>' (NUL
    padded); raises on doubt. A slice already renamed to <name> needs nothing."""
    data = open(path, 'rb').read()
    out = []
    for arch, base, size in macho.fat_slices(data):
        d = data[base:base + size]
        new = ('/' + name).encode('utf-32-le')
        cur = d.find(new + b'\0' * 4) >= 0
        found = None
        for folder in FOLDERS:
            old = folder.encode('utf-32-le') + b'\0' * 4
            hits = [i for i in range(0, len(d), 4) if d.startswith(old, i) and d[i - 4:i] == b'\0' * 4] if old in d else []
            if len(hits) == 1:
                found = (folder, hits[0], old); break
            if len(hits) > 1:
                raise ValueError('%s: %s: "%s" found %d times' % (path, arch, folder, len(hits)))
        if found is None:
            if cur:
                continue
            raise ValueError('%s: %s: none of %s found' % (path, arch, ', '.join(FOLDERS)))
        folder, at, old = found
        if not name or '/' in name or len(new) > len(old) - 4:
            raise ValueError('the folder name must be 1 to %d characters without "/" (it replaces "%s")' % (len(folder) - 1, folder))
        out.append((base + at, new + b'\0' * (len(old) - len(new))))
    return out


def main():
    args = sys.argv[1:]
    check = '--check' in args
    only = '--folder-only' in args
    args = [a for a in args if a not in ('--check', '--folder-only')]
    folder = None
    if '--user-folder' in args:
        i = args.index('--user-folder'); folder = args[i + 1]; del args[i:i + 2]
    if len(args) != 1:
        print(__doc__.split('\n\n')[1]); return 2
    path = args[0]
    if only:
        if not folder:
            print('--folder-only needs --user-folder'); return 2
        names = folder_edits(path, folder)
        with open(path, 'r+b') as fh:
            for off, b in names:
                fh.seek(off); fh.write(b)
        print('%s: settings folder "%s" (%d slices)' % (path, folder, len(names)))
        return 0
    slices = [s[0] for s in macho.fat_slices(open(path, 'rb').read())]
    edits, bad = [], 0
    for arch in slices:
        if arch not in ROUTINE:
            print('%s: %s: not handled' % (path, arch)); bad += 1; continue
        p, state = plan(path, arch)
        print('%s: %s: %s' % (path, arch, state))
        if state.startswith('unknown'):
            bad += 1
        elif p:
            edits.append(p)
    if check or bad:
        return 1 if bad else 0
    names = folder_edits(path, folder) if folder else []
    with open(path, 'r+b') as fh:
        for base, f_off, at_off, jump, code in edits:
            fh.seek(base + at_off); fh.write(code)
            fh.seek(base + f_off); fh.write(jump)
        for off, b in names:
            fh.seek(off); fh.write(b)
    if folder:
        print('%s: settings folder "%s" (%d slices)' % (path, folder, len(names)))
    for arch in slices:
        p, state = plan(path, arch)
        print('%s: %s: now %s' % (path, arch, state))
        if state != 'patched':
            return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
