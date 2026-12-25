#!/usr/bin/env bash
# Unreal Tournament HD texture packs at 4096, 2048 and 1024 from the HD set (docs/HD_TEXTURES.md). Nothing made here is
# committed or published: other people's art.
#   scripts/hd-build.sh        UT_HD=<folder with the set's Textures> (default ~/uthd/src/UT99-HD-Remastered-v4.1/Textures)
#                                       UT_DIR=<install> (default ~/Games/UnrealTournament), OUT (default build/ut/hd)
# pack4096 is the set as it is (links); pack2048 and pack1024 have the level textures' mips cut (tools/hd_cap.py). Packages of
# mesh skins (SKINS below) are never cut: every pack has them as the set has them.
set -euo pipefail
GAME_FOLDER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"; repo="$GAME_FOLDER"; [[ "$(basename "$(dirname "$GAME_FOLDER")")" == games && -f "$GAME_FOLDER/../../tools/uepkg.py" ]] && repo="$(cd "$GAME_FOLDER/../.." && pwd)"
src="${UT_HD:-$HOME/uthd/src/UT99-HD-Remastered-v4.1/Textures}"; ut="${UT_DIR:-$HOME/Games/UnrealTournament}"; out="${OUT:-$repo/build/ut/hd}"
SKINS='^(.*skins|gothfem|dacomafem)\.utx$'
cap="$GAME_FOLDER/tools/hd_cap.py"
mkdir -p "$out/pack4096"
for f in "$src"/*.utx; do ln -sf "$f" "$out/pack4096/"; done
shopt -s nocasematch
for n in 2048 1024; do
  mkdir -p "$out/pack$n"; level=()
  for f in "$src"/*.utx; do
    if [[ "$(basename "$f")" =~ $SKINS ]]; then ln -sf "$f" "$out/pack$n/"; else level+=("$f"); fi
  done
  python3 -I "$cap" cap --limit "$n" --out "$out/pack$n" "${level[@]}" > "$out/pack$n.log"; tail -1 "$out/pack$n.log"
  grep "cannot cut" "$out/pack$n.log" || true
done
for n in 4096 2048 1024; do
  python3 -I "$cap" check --orig "$ut/Textures" "$out/pack$n"/*.utx > "$out/check$n.log" || { tail -3 "$out/check$n.log"; exit 1; }
  echo "pack$n: $(tail -1 "$out/check$n.log"); $(du -shL "$out/pack$n" | cut -f1)"
done
