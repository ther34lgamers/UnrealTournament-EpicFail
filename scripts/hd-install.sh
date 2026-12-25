#!/usr/bin/env bash
# The HD pack with materials (docs/HD_TEXTURES.md) into an Unreal Tournament 469 folder, or out of it:
#   scripts/hd-install.sh <UT folder> <game ini> 4096|2048|1024|stock|none [--link] [--no-skins]
#   scripts/hd-install.sh --print          the ini lines alone (for a folder copied by hand, e.g. HDTextures in Android's data folder)
# stock: the pack made without an HD set (make-materials.sh with no --hd: the game's own textures with normal maps).
# Copies (--link: links) build/ut/hd/HDTextures-<size> to <UT folder>/HDTextures and names that folder first in the ini's Paths, so
# its packages are found before the game's own of the same name (the level textures; in HDTextures/Skins the HD skin packages as
# they are, which the gamepad package's native module puts on the meshes in memory; the game's script packages are not changed, so
# servers with 469's MD5 protection accept the client). --no-skins leaves Skins out. Nothing else of the install is changed; none takes the
# lines and the folder out again. The game ini is the one the game uses
# (UnrealTournament.ini; a first start writes it). OUT=<folder with the packs> (default build/ut/hd).
# For playing on servers and alone, and for hosting: the NabNrm packages are marked server-side only (gen_materials.py), so a
# server with the pack does not send them to its clients, which need only the game's own packages.
set -euo pipefail
GAME_FOLDER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"; repo="$GAME_FOLDER"; [[ "$(basename "$(dirname "$GAME_FOLDER")")" == games && -f "$GAME_FOLDER/../../tools/uepkg.py" ]] && repo="$(cd "$GAME_FOLDER/../.." && pwd)"; out="${OUT:-$repo/build/ut/hd}"
if [[ "${1:-}" == --print ]]; then printf '[Core.System]   (before the other Paths lines; the first only with the HD mesh skins)\nPaths=../HDTextures/Skins/*.utx\nPaths=../HDTextures/*.u\nPaths=../HDTextures/*.utx\n'; exit 0; fi
[[ $# -ge 3 && -d "$1" && -f "$2" ]] || { sed -n '2,13p' "$0" >&2; exit 2; }
dst="$1/HDTextures"; ini="$2"; size="$3"; link=0; skins=1
for o in "${@:4}"; do case "$o" in --link) link=1 ;; --no-skins) skins=0 ;; *) echo "unknown option $o" >&2; exit 2 ;; esac; done
[[ "$size" =~ ^(4096|2048|1024|stock|none)$ ]] || { echo "size: 4096, 2048, 1024, stock or none" >&2; exit 2; }
pack="$out/HDTextures-$size"
[[ "$size" == none || -f "$pack/.ut-hd" ]] || { echo "not made yet: $pack (scripts/build-materials.sh)" >&2; exit 2; }
if [[ -e "$dst" ]]; then [[ -f "$dst/.ut-hd" ]] || { echo "$dst is not this script's" >&2; exit 2; }; rm -rf "$dst"; fi
python3 -I - "$ini" "$size" "$skins" <<'PY'
import sys
p, size, skins = sys.argv[1:]; raw = open(p, encoding="latin-1", newline="").read(); nl = "\r\n" if "\r\n" in raw else "\n"
lines = [l for l in raw.split(nl) if "../HDTextures/" not in l.replace("\\", "/")]
if size != "none":
    i = next(i for i, l in enumerate(lines) if l.lower().startswith("paths=")); lines[i:i] = (["Paths=../HDTextures/Skins/*.utx"] if skins == "1" else []) + ["Paths=../HDTextures/*.u", "Paths=../HDTextures/*.utx"]
open(p, "w", encoding="latin-1", newline="").write(nl.join(lines))
PY
[[ "$size" == none ]] && { echo "removed"; exit 0; }
shopt -s nullglob
mkdir -p "$dst"; cp "$pack/.ut-hd" "$dst/"; files=("$pack"/*.u "$pack"/*.utx)
if [[ $skins == 1 ]]; then mkdir -p "$dst/Skins"; files+=("$pack"/Skins/*.utx); fi
for f in "${files[@]}"; do
  to="$dst${f#"$pack"}"
  if [[ $link == 1 ]]; then ln -s "$(readlink -f "$f")" "$to"; else cp -L "$f" "$to"; fi
done
echo "$(find "$dst" -name '*.u' -o -name '*.utx' | wc -l) packages ($(du -shL "$dst" | cut -f1)) in $dst"
