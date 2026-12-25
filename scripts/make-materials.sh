#!/usr/bin/env bash
# Unreal Tournament materials (normal maps and reflections), made from your own game's textures or from an HD texture set; MATERIALS.md says
# how to install the result.
#   scripts/make-materials.sh [--game-dir DIR] [--hd DIR [--skins DIR]] [--no-generate] [--jobs N]
#     DIR (--game-dir)  your Unreal Tournament folder (default UT_DIR, else ~/Games/UnrealTournament)
#     --hd DIR          the HD texture set's Textures folder (the community "UT99 HD Remastered" set): makes the three packs
#                       HDTextures-4096, -2048 and -1024 (the set's larger pictures with normal maps, and the HD mesh skins when
#                       --skins DIR, the HD skins' Textures folder, is given)
#     without --hd      your game's own textures: normal maps for the level textures its maps use -> HDTextures-stock
# OUT: where it is written (default build/ut/hd).
# Needs python3 with NumPy, SciPy and Pillow, and what scripts/fetch-deps.sh fetches (the 469e Linux patch). Writes build/ut/hd; the
# result is derived from the game's (and the set's) textures: for your own use, never to be published.
set -euo pipefail
GAME_FOLDER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"; repo="$GAME_FOLDER"; [[ "$(basename "$(dirname "$GAME_FOLDER")")" == games && -f "$GAME_FOLDER/../../tools/uepkg.py" ]] && repo="$(cd "$GAME_FOLDER/../.." && pwd)"
hd=""; skins=""; pass=(); gen=1; jobs=0
while [[ $# -gt 0 ]]; do
  case "$1" in
    --game-dir) UT_DIR="${2:?--game-dir needs a folder}"; shift 2 ;;
    --hd) hd="${2:?--hd needs the set's Textures folder}"; shift 2 ;;
    --skins) skins="${2:?--skins needs the HD skins' Textures folder}"; shift 2 ;;
    --no-generate) pass+=(--no-generate); gen=0; shift ;;
    --jobs) jobs="${2:?--jobs needs a number}"; pass+=(--jobs "$jobs"); shift 2 ;;
    *) sed -n '2,/^set -/p' "$0" | sed '$d; s/^# \{0,1\}//' >&2; exit 2 ;;
  esac
done
export UT_DIR="${UT_DIR:-$HOME/Games/UnrealTournament}"
[[ -d "$UT_DIR/Textures" ]] || { echo "no Unreal Tournament install at $UT_DIR (--game-dir): the folder with System, Maps, Textures" >&2; exit 2; }
python3 -c 'import numpy, scipy, PIL' 2> /dev/null || { echo "python3 needs NumPy, SciPy and Pillow (Debian/Ubuntu: sudo apt install python3-numpy python3-scipy python3-pil)" >&2; exit 2; }
[[ -z "$skins" || -n "$hd" ]] || { echo "--skins goes with --hd" >&2; exit 2; }
[[ -z "$hd" || -d "$hd" ]] || { echo "no such folder: $hd" >&2; exit 2; }
[[ -z "$skins" || -d "$skins" ]] || { echo "no such folder: $skins" >&2; exit 2; }
[[ -d "$repo/build/ut/run469e/Maps" && -d "$repo/build/ut/run469e/Textures" ]] || "$GAME_FOLDER/scripts/setup-runtime.sh"
if [[ -n "$hd" ]]; then
  export UT_HD="$hd" UT_HD_SKINS="${skins:-$repo/build/ut/no-skins}"
  "$GAME_FOLDER/scripts/hd-build.sh"
  "$GAME_FOLDER/scripts/build-materials.sh" ${pass[@]+"${pass[@]}"}
  echo "Made: ${OUT:-$repo/build/ut/hd}/HDTextures-4096, -2048 and -1024 (MATERIALS.md: hd-install.sh puts one in your game)"
else
  out="${OUT:-$repo/build/ut/hd}"; mkdir -p "$out"
  g=(python3 -I "$GAME_FOLDER/tools/gen_materials.py"); common=(--stock --out "$out" --run "$repo/build/ut/run469e" --jobs "$jobs")
  if [[ $gen == 1 ]]; then "${g[@]}" generate "${common[@]}" > "$out/materials.log"; tail -4 "$out/materials.log"; fi
  "${g[@]}" bake "${common[@]}" > "$out/bake.log"; tail -1 "$out/bake.log"
  "${g[@]}" pack "${common[@]}"
  "${g[@]}" check "${common[@]}" | tee "$out/check-materials.log"
  echo "Made: $out/HDTextures-stock (MATERIALS.md: hd-install.sh puts it in your game)"
fi
