#!/usr/bin/env bash
# check-no-build-paths.sh <file, folder, zip or apk>...: stops (exit 1) when a file names this computer's home folder or the folder
# of this repository. The SDK's checks compile __FILE__ into the modules, so a build without -ffile-prefix-map (the build scripts
# and scripts/macos/module.sh pass it) carries the builder's user name into the package. Zips inside are looked into too;
# text is found as UTF-8, UTF-16 and UTF-32. Runs on Linux and on a Mac.
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
[[ $# -ge 1 ]] || { sed -n '2,5p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
python3 -I - "$repo" "${HOME:-}" "$@" <<'PY'
import io, os, sys, zipfile
folders = {f.rstrip("/") + "/" for f in sys.argv[1:3] if f.strip("/")}
needles = [f.encode(e) for f in folders for e in ("utf-8", "utf-16-le", "utf-32-le")]
bad = []; n = 0
def look(name, data):
    global n
    n += 1
    if any(x in data for x in needles): bad.append(name)
    if data[:4] == b"PK\x03\x04":
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            for i in z.infolist():
                if not i.is_dir(): look(name + ":" + i.filename, z.read(i))
def read(p):
    with open(p, "rb") as f: look(p, f.read())
for a in sys.argv[3:]:
    if not os.path.exists(a): sys.exit("check-no-build-paths: no " + a)
    if os.path.isfile(a): read(a); continue
    for root, _, files in os.walk(a):
        for f in files:
            p = os.path.join(root, f)
            if os.path.isfile(p) and not os.path.islink(p): read(p)
for b in bad: print("names a folder of this computer: " + b, file=sys.stderr)
if bad: sys.exit("check-no-build-paths: build these again (the compiler needs -ffile-prefix-map)")
print(f"check-no-build-paths: {n} files, none names a folder of this computer")
PY
