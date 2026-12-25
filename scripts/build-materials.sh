#!/usr/bin/env bash
# Unreal Tournament HD packs with materials (docs/HD_TEXTURES.md): normal maps for the level textures and mesh skins, the HD
# mesh skins put into the game's script packages, each texture's normal map named in the texture, and the three folders to install.
#   scripts/build-materials.sh [--no-generate] [--jobs N]
#   UT_HD=<the HD set's Textures>  UT_HD_SKINS=<the HD skins' Textures>  OUT (default build/ut/hd)  UT_RUN (default build/ut/run469e)
# Needs scripts/setup-runtime.sh (the 469e runtime: its packages are the ones changed) and scripts/hd-build.sh
# (pack4096, pack2048, pack1024). Steps (tools/gen_materials.py):
#   generate   NabNrm_<P>.u at 1024 (for the 4096 and 2048 packs) and 512 (for the 1024 pack) -> $OUT/nrm1024, nrm512, materials.json
#   skins      Botpack.u, UnrealShare.u, UnrealI.u with the HD skins, never scaled -> $OUT/skins, skins.txt
#   bake       the level packages with each texture's BumpMap -> $OUT/baked4096, baked2048, baked1024, bakedstock
#   pack       $OUT/HDTextures-4096, -2048, -1024 (links); check reads every package of them back
# Install with scripts/hd-install.sh. Nothing made here is committed or published: other people's art and the game's.
set -euo pipefail
GAME_FOLDER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"; repo="$GAME_FOLDER"; [[ "$(basename "$(dirname "$GAME_FOLDER")")" == games && -f "$GAME_FOLDER/../../tools/uepkg.py" ]] && repo="$(cd "$GAME_FOLDER/../.." && pwd)"
out="${OUT:-$repo/build/ut/hd}"; run="${UT_RUN:-$repo/build/ut/run469e}"; gen=1; jobs=0
while [[ $# -gt 0 ]]; do
  case "$1" in
    --no-generate) gen=0; shift ;;
    --jobs) jobs="$2"; shift 2 ;;
    *) sed -n '2,13p' "$0" >&2; exit 2 ;;
  esac
done
[[ -d "$out/pack1024" && -d "$out/pack2048" && -d "$out/pack4096" ]] || { echo "no packs in $out: scripts/hd-build.sh" >&2; exit 2; }
g=(python3 -I "$GAME_FOLDER/tools/gen_materials.py"); common=(--run "$run" --out "$out" --jobs "$jobs")
[[ -f "$GAME_FOLDER/src/materials/ut-features.json" ]] || "${g[@]}" train "${common[@]}"
if [[ $gen == 1 ]]; then "${g[@]}" generate "${common[@]}" > "$out/materials.log"; tail -5 "$out/materials.log"; fi
"${g[@]}" skins "${common[@]}" | tee "$out/skins.log"
"${g[@]}" bake "${common[@]}" > "$out/bake.log"; tail -1 "$out/bake.log"
"${g[@]}" pack "${common[@]}"
"${g[@]}" check "${common[@]}" | tee "$out/check-materials.log"
