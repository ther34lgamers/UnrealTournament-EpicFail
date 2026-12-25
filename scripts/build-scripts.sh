#!/usr/bin/env bash
# Compile the port's script packages with 469e's own ucc (Linux x86-64): UTPad (the gamepad; needs build-native.sh first, since
# ucc binds the package's native class).
#   scripts/build-scripts.sh    -> build/ut/System/UTPad.u, UTPad.int
# Needs the runtime (scripts/setup-runtime.sh); it is only read, the compile runs in a copy of its System64 folder.
set -euo pipefail
GAME_FOLDER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
repo="$GAME_FOLDER"; [[ "$(basename "$(dirname "$GAME_FOLDER")")" == games && -f "$GAME_FOLDER/../../tools/uepkg.py" ]] && repo="$(cd "$GAME_FOLDER/../.." && pwd)"
run="$repo/build/ut/run469e"; out="$repo/build/ut/System"; work="$repo/build/ut/make"; pkgs=(UTPad)
[[ -x "$run/System64/ucc-bin-amd64" ]] || { echo "no runtime: scripts/setup-runtime.sh" >&2; exit 2; }
rm -rf "$work"; mkdir -p "$work" "$out"
for d in System Maps Textures Sounds Music SystemLocalized; do ln -s "$run/$d" "$work/$d"; done
cp -a "$run/System64" "$work/System64"
for p in "${pkgs[@]}"; do
  cp -r "$GAME_FOLDER/src/scripts/$p" "$work/$p"; rm -f "$work/System64/$p.u"
  so="$repo/build/ut/native/linux-amd64/$p.so"; [[ -f "$so" ]] && cp -f "$so" "$work/System64/"
done
ini="$work/System64/make.ini"; cp "$run/System/UT469.ini" "$ini"
python3 -I - "$ini" "${pkgs[@]}" <<'PY'
import sys
p = sys.argv[1]; lines = open(p, encoding="latin-1").read().split("\n")
lines = [l for l in lines if l != "EditPackages=NabViewTour"]
last = max(i for i, l in enumerate(lines) if l.startswith("EditPackages="))
lines[last + 1:last + 1] = ["EditPackages=" + n for n in sys.argv[2:]]
open(p, "w", encoding="latin-1").write("\n".join(lines))
PY
(cd "$work/System64" && ./ucc-bin-amd64 make ini=make.ini -nohomedir -silent < /dev/null > "$work/make.log" 2>&1) || true
for p in "${pkgs[@]}"; do
  [[ -f "$work/System64/$p.u" ]] || { echo "$p did not compile: $work/make.log" >&2; grep -n -i "error\|warning" "$work/make.log" | head -20 >&2; tail -5 "$work/make.log" >&2; exit 1; }
  cp -f "$work/System64/$p.u" "$out/"; [[ -f "$GAME_FOLDER/src/scripts/$p/$p.int" ]] && cp -f "$GAME_FOLDER/src/scripts/$p/$p.int" "$out/"
done
grep -i "warning" "$work/make.log" | head -10 || true
echo "built ${pkgs[*]} -> $out"
