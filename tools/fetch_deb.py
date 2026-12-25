#!/usr/bin/env python3
"""Fetch one Ubuntu package and unpack it, the way scripts/fetch-deps.sh builds its sysroots: the newest version in the given suites,
its SHA-256 taken from the archive's own index (so a package that was superseded does not break the build).

  fetch_deb.py <mirror> <suites, comma separated> <deb arch> <package> <out dir>
  e.g. fetch_deb.py http://ports.ubuntu.com/ubuntu-ports resolute,resolute-updates,resolute-security arm64 libatomic1 build/x

The package's files are unpacked into <out dir> (usr/lib/... as in the .deb)."""
import hashlib, io, lzma, os, re, subprocess, sys, tempfile, urllib.request

mirror, suites, arch, package, out = sys.argv[1:6]
best = None
def vkey(v):   # a rough Debian version order is enough between the pockets of one suite: compare by `dpkg --compare-versions` when there is one
    return v
for suite in suites.split(","):
    for comp in ("main", "universe"):
        url = f"{mirror}/dists/{suite}/{comp}/binary-{arch}/Packages.xz"
        try: data = lzma.decompress(urllib.request.urlopen(url, timeout=60).read()).decode("utf-8", "replace")
        except Exception: continue
        for block in data.split("\n\n"):
            f = dict(re.findall(r"(?m)^([A-Za-z0-9+.-]+): (.*)$", block))
            if f.get("Package") != package: continue
            v = f["Version"]
            if best is None or subprocess.run(["dpkg", "--compare-versions", v, "gt", best["Version"]]).returncode == 0: best = f
if best is None: sys.exit(f"fetch_deb: {package} ({arch}) not found in {suites} at {mirror}")
blob = urllib.request.urlopen(f"{mirror}/{best['Filename']}", timeout=300).read()
if hashlib.sha256(blob).hexdigest() != best["SHA256"]: sys.exit(f"fetch_deb: SHA-256 of {best['Filename']} does not match the archive index")
os.makedirs(out, exist_ok=True)
with tempfile.TemporaryDirectory() as t:
    deb = os.path.join(t, "p.deb"); open(deb, "wb").write(blob)
    subprocess.run(["ar", "x", deb], cwd=t, check=True)
    data = next(n for n in os.listdir(t) if n.startswith("data.tar"))
    subprocess.run(["tar", "-xf", os.path.join(t, data), "-C", out], check=True)
print(f"fetched {best['Package']} {best['Version']} ({arch})")
