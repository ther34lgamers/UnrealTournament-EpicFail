#!/usr/bin/env python3
"""The byte deltas of the Mac apps (tools/macos/oupatch.c applies them on the player's Mac; docs/MACOS.md, "First start").

  mac_ou_delta.py make <OldUnreal's file> <our changed file> <delta>     prints the run count and our bytes in it
  mac_ou_delta.py apply <delta> <file>                                   the same as oupatch (for tests)

Unlike packaging/setup/ou_delta.py (Linux and Windows), a run holds only the new bytes: the SHA-256 of the whole file before and
after decides, so the delta carries none of OldUnreal's bytes. Made from the files as changed before signing: signing moves the
second slice of a universal file, and a delta across that would hold OldUnreal's code. The player's Mac signs the changed file
itself (scripts/macos/ou-setup.sh).
"""
import hashlib, struct, sys


def make(old, new):
    n = min(len(old), len(new)); runs = []; i = 0
    while i < n:
        if old[i] == new[i]: i += 1; continue
        j = i
        while j < n and (old[j] != new[j] or (j + 1 < n and old[j + 1] != new[j + 1])): j += 1
        runs.append((i, new[i:j])); i = j
    if len(new) > len(old): runs.append((len(old), new[len(old):]))
    out = [b"OUD1", hashlib.sha256(old).digest(), hashlib.sha256(new).digest(), struct.pack("<QI", len(new), len(runs))]
    for off, b in runs: out += [struct.pack("<QI", off, len(b)), b]
    d = b"".join(out)
    assert apply_bytes(d, old) == new
    return d, len(runs), sum(len(b) for _, b in runs)


def apply_bytes(d, old):
    assert d[:4] == b"OUD1"
    if hashlib.sha256(old).digest() == d[36:68]: return old
    if hashlib.sha256(old).digest() != d[4:36]: raise ValueError("not the file the delta was made for")
    nn, runs = struct.unpack("<QI", d[68:80]); b = bytearray(old[:nn]); b += bytes(nn - len(b)); p = 80
    for _ in range(runs):
        off, ln = struct.unpack("<QI", d[p:p + 12]); p += 12; b[off:off + ln] = d[p:p + ln]; p += ln
    if hashlib.sha256(bytes(b)).digest() != d[36:68]: raise ValueError("the result is not the expected file")
    return bytes(b)


if __name__ == "__main__":
    a = sys.argv[1:]
    if len(a) == 4 and a[0] == "make":
        d, runs, ours = make(open(a[1], "rb").read(), open(a[2], "rb").read())
        open(a[3], "wb").write(d); print(f"{runs} {ours}")
    elif len(a) == 3 and a[0] == "apply":
        open(a[2], "wb").write(apply_bytes(open(a[1], "rb").read(), open(a[2], "rb").read()))
    else: sys.exit(__doc__)
