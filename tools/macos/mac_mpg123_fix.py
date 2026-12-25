#!/usr/bin/env python3
"""OldUnreal 469e's macOS executable, Intel slice: MP3 sounds no longer crash it (TryMpg123's `done`).

    tools/macos/mac_mpg123_fix.py <UnrealTournament|UCC>            patch in place
    tools/macos/mac_mpg123_fix.py --check <UnrealTournament|UCC>    say: stock, patched or unknown

ALAudio's TryMpg123 (decoding a sound whose data is MP3) keeps the count `mpg123_read` returns in a 4-byte int at
-0x4c(%rbp) and passes its address as the `size_t*` mpg123_read writes: 8 bytes. In the x86_64 slice the upper 4 (zero)
bytes land on the low half of the data pointer of the output array at -0x48(%rbp), and the next FArray::Realloc aborts
("pointer being realloc'd was not allocated", 0xc00000000 seen). Every MP3 sound therefore stops 469e on an Intel Mac and
under Rosetta; Unreal Tournament itself has none, DS9 The Fallen's music is MP3 (DS9Music.h).

The fix moves the variable to -0x50(%rbp), which the function never uses (its frame reaches -0x70): the store of 0, the lea
passed to mpg123_read and the load after it (displacement 0xb4 -> 0xb0). The 8-byte write then covers -0x50..-0x49, the
old slot included, and nothing else. The arm64 slice needs nothing: there the upper half falls on the error code at
sp+0x2c, which is stored from w0 right after the call.
"""
import os, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mac_hook_patch as mh

FUNC = '_Z9TryMpg123R11MemDataInfoj'
# (offset from the function's start, stock bytes, patched bytes): 469e's x86_64 slice
SITES = [(0x33e, bytes.fromhex('c745b400000000'), bytes.fromhex('c745b000000000')),   # movl $0, -0x4c(%rbp)
         (0x358, bytes.fromhex('488d4db4'), bytes.fromhex('488d4db0')),               # leaq -0x4c(%rbp), %rcx
         (0x364, bytes.fromhex('448b6db4'), bytes.fromhex('448b6db0'))]               # movl -0x4c(%rbp), %r13d


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]; check = '--check' in sys.argv
    if len(args) != 1: sys.exit(__doc__)
    path = args[0]; d = bytearray(open(path, 'rb').read())
    for arch, base, size in mh.slices(d):
        if arch != 'x86_64': continue
        sl = mh.Slice(d, arch, base, size); va = sl.syms.get(FUNC)
        if va is None: print(f'{path}: x86_64: no TryMpg123 (no ALAudio, as in UCC): nothing to do'); return
        o = sl.off(va)
        now = ['stock' if d[o + k:o + k + len(a)] == a else 'patched' if d[o + k:o + k + len(a)] == b else 'unknown' for k, a, b in SITES]
        state = now[0] if len(set(now)) == 1 else 'unknown'
        if check or state != 'stock':
            print(f'{path}: x86_64: TryMpg123 {state}')
            if state == 'unknown': sys.exit(1)
            return
        for k, a, b in SITES: d[o + k:o + k + len(b)] = b
        open(path, 'wb').write(d)
        print(f'{path}: x86_64: TryMpg123 now patched (mpg123_read\'s count at -0x50(%rbp))')
        return
    sys.exit(f'{path}: no x86_64 slice')


if __name__ == '__main__':
    main()
