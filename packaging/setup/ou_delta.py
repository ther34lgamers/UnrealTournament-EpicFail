#!/usr/bin/env python3
"""Byte deltas for the changes our ports make to OldUnreal's binaries, so the release can carry the change and not the file.

OldUnreal's files may not be redistributed. A port that patches one (the Engine library that tolerates the game's extra script
variables, DS9's executable that also loads the game's library) used to ship the patched file; it now ships a delta, made at build time
from the pinned OldUnreal file and our patched copy, and the player's PC applies it to the file the first start downloaded:

  ou_delta.py make <original> <patched> <delta.json>     (build time)
  ou_delta.py apply <delta.json> <file>                  (the player's PC; python3 standard library only)

A delta holds the changed byte runs (offset, the bytes there before, the bytes after), what the patched file appends at its end (or that it ends sooner), plus
the SHA-256 of both files. apply checks every run's old bytes (a different OldUnreal release is refused, nothing is written), writes the
file atomically, and checks the result's SHA-256. A file that already is the patched one is left alone (idempotent).
It carries a few kilobytes of OldUnreal's bytes at most (the old bytes of each run); no file.
"""
import hashlib, json, os, sys


def sha(b): return hashlib.sha256(b).hexdigest()


def make(old, new):
    n = min(len(old), len(new)); hunks = []; i = 0
    while i < n:
        if old[i] == new[i]: i += 1; continue
        j = i
        while j < n and (old[j] != new[j] or (j + 1 < n and old[j + 1] != new[j + 1])): j += 1      # one run through gaps of 1 equal byte
        hunks.append([i, old[i:j].hex(), new[i:j].hex()]); i = j
    d = {"old_sha256": sha(old), "new_sha256": sha(new), "old_size": len(old), "new_size": len(new), "hunks": hunks,
         "append": new[len(old):].hex() if len(new) > len(old) else ""}
    assert apply_bytes(d, old) == new
    return d


def apply_bytes(d, old):
    if sha(old) == d["new_sha256"]: return old
    if sha(old) != d["old_sha256"]: raise ValueError("this is not the file the patch was made for (another OldUnreal release?)")
    b = bytearray(old)
    for off, o, n in d["hunks"]:
        if bytes(b[off:off + len(o) // 2]) != bytes.fromhex(o): raise ValueError("bytes differ at %d" % off)
        b[off:off + len(n) // 2] = bytes.fromhex(n)
    del b[d["new_size"]:]                       # (a patched file that is shorter: the tail goes)
    b += bytes.fromhex(d["append"])
    if sha(bytes(b)) != d["new_sha256"]: raise ValueError("the result is not the expected file")
    return bytes(b)


def apply(deltafile, path):
    d = json.load(open(deltafile)); old = open(path, "rb").read()
    new = apply_bytes(d, old)
    if new is old: return False
    tmp = path + ".ou-new"; open(tmp, "wb").write(new)
    try: os.chmod(tmp, os.stat(path).st_mode)
    except OSError: pass
    os.replace(tmp, path); return True


if __name__ == "__main__":
    a = sys.argv[1:]
    if len(a) == 4 and a[0] == "make":
        json.dump(make(open(a[1], "rb").read(), open(a[2], "rb").read()), open(a[3], "w"), separators=(",", ":"))
    elif len(a) == 3 and a[0] == "apply":
        try: print("patched" if apply(a[1], a[2]) else "already patched")
        except (ValueError, OSError) as e: sys.exit("%s: %s" % (a[2], e))
    else: sys.exit(__doc__)
