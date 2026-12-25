#!/usr/bin/env bash
# check-no-oldunreal.sh <folder or .dmg>...: stops (exit 1) when a file in the folder has the same bytes as a file inside one of the
# OldUnreal patch archives of packaging/setup/oldunreal.manifest. Our packages must carry none of OldUnreal's files: the player's
# first start downloads them from OldUnreal. Needs the archives in third_party/oldunreal-*/dl (scripts/fetch-deps.sh); without
# them the check says so and passes (set OU_CHECK_STRICT=1 to fail instead). Files of ours that replace one of theirs (a rebuilt
# XOpenGLDrv) differ in bytes and pass. OldUnreal's license texts (LICENSE.md) are not counted: they travel with our builds of
# OldUnreal's SDK source, as the license asks.
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
python3 -I - "$repo" "$@" <<'PY'
import hashlib, os, re, sys, tarfile, zipfile, glob
repo, dirs = sys.argv[1], sys.argv[2:]
sums = {}
for pat in ("third_party/oldunreal-469e/dl/*.tar.bz2", "third_party/oldunreal-469e/dl/*Windows*.zip", "third_party/oldunreal-227k/dl/*Linux.tar.bz2", "third_party/oldunreal-227k/dl/*Windows.zip"):
    for f in glob.glob(os.path.join(repo, pat)):
        if "SDK" in f: continue
        if f.endswith(".zip"):
            z = zipfile.ZipFile(f)
            for i in z.infolist():
                if not i.is_dir() and i.file_size: sums.setdefault(hashlib.sha256(z.read(i)).hexdigest(), f"{os.path.basename(f)}:{i.filename}")
        else:
            with tarfile.open(f) as tf:
                for m in tf:
                    if m.isfile() and m.size:
                        sums.setdefault(hashlib.sha256(tf.extractfile(m).read()).hexdigest(), f"{os.path.basename(f)}:{m.name}")
# the macOS disk images (fetch-deps.sh --macos): unpacked once with 7z into build/ou-check (7z ends with status 2 over one item of
# the HFS+ image it cannot create; the files are all there)
import shutil, subprocess, tempfile
def unpack_dmg(dmg, dest):
    if not os.path.isdir(dest):
        if not shutil.which("7z"): sys.exit("check-no-oldunreal: 7z is needed for the macOS disk images (package p7zip-full)")
        subprocess.run(["7z", "x", "-y", "-o" + dest + ".part", dmg], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        os.rename(dest + ".part", dest)
    return dest
macdmgs = glob.glob(os.path.join(repo, "third_party/oldunreal-*/dl/*macOS.dmg"))
if any(d.endswith(".dmg") for d in dirs) and not macdmgs:
    sys.exit("check-no-oldunreal: a .dmg is checked against OldUnreal's macOS disk images, and none is in third_party (scripts/fetch-deps.sh --macos)")
for f in macdmgs:
    top = unpack_dmg(f, os.path.join(repo, "build/ou-check", os.path.basename(f)))
    for root, _, files in os.walk(top):
        for name in files:
            q = os.path.join(root, name)
            if re.search(r"(?i)licen[cs]e", name): continue   # (OldUnreal's license text travels with our builds of their SDK source)
            if not os.path.islink(q) and os.path.getsize(q):
                sums.setdefault(hashlib.sha256(open(q, "rb").read()).hexdigest(), f"{os.path.basename(f)}:{os.path.relpath(q, top)}")
# a .dmg named on the command line (our macOS packages): its files are checked
tmps = []
for i, d in enumerate(dirs):
    if d.endswith(".dmg") and os.path.isfile(d):
        t = tempfile.mkdtemp(); tmps.append(t); shutil.rmtree(t); dirs[i] = unpack_dmg(d, t)
import atexit; atexit.register(lambda: [shutil.rmtree(t, ignore_errors=True) for t in tmps])
if not sums:
    print("check-no-oldunreal: no OldUnreal archives in third_party (scripts/fetch-deps.sh): not checked", file=sys.stderr)
    sys.exit(1 if os.environ.get("OU_CHECK_STRICT") == "1" else 0)
bad = 0; n = 0
for d in dirs:
    for root, _, files in os.walk(d):
        for name in files:
            p = os.path.join(root, name)
            if os.path.islink(p) or not os.path.getsize(p): continue
            n += 1
            h = hashlib.sha256(open(p, "rb").read()).hexdigest()
            if h in sums:
                print(f"OLDUNREAL FILE IN PACKAGE: {p} = {sums[h]}", file=sys.stderr); bad += 1
if bad: sys.exit(1)
print(f"check-no-oldunreal: {n} files, none is an OldUnreal file")
PY
