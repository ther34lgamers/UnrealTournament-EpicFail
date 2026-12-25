#!/usr/bin/env bash
# Build a runnable Unreal Tournament on the OldUnreal 469e Linux patch, for renderer tests (NabGpuDrv's XOpenGL parity:
# docs/RENDERERS.md). The install is only read; everything is written to build/ut/run469e.
#   scripts/setup-runtime.sh            UT_DIR=<install> (default ~/Games/UnrealTournament)
# Layout of the result:
#   System64, SystemLocalized, System/*.u, Textures/   the 469e patch (copied), plus the install's packages the patch lacks (linked)
#   Maps/        every map of the install, decompressed (*.unr.uz with ucc decompress; the install's .unr linked)
#   Sounds, Music                 links into the install
#   System/UT469.ini, UT469User.ini   from the patch's Default.ini / DefUser.ini: SDL viewport, 1280x720 window, no bots
#   System/NabViewTour.u          the view-tour mutator (src/scripts/NabViewTour), compiled with the patch's ucc
# Rerunning keeps the decompressed maps and rebuilds the rest.
set -euo pipefail
GAME_FOLDER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
repo="$GAME_FOLDER"; [[ "$(basename "$(dirname "$GAME_FOLDER")")" == games && -f "$GAME_FOLDER/../../tools/uepkg.py" ]] && repo="$(cd "$GAME_FOLDER/../.." && pwd)"
ut="${UT_DIR:-$HOME/Games/UnrealTournament}"; patch="$repo/third_party/oldunreal-469e/patch-linux-amd64"; run="$repo/build/ut/run469e"
[[ -f "$ut/System/Botpack.u" || -f "$ut/System/BotPack.u" ]] || { echo "no Unreal Tournament install at $ut (set UT_DIR)" >&2; exit 2; }
[[ -x "$patch/System64/ut-bin-amd64" ]] || { echo "no 469e Linux patch at $patch (scripts/fetch-deps.sh)" >&2; exit 2; }
mkdir -p "$run/Maps"
rm -rf "$run/System" "$run/System64" "$run/SystemLocalized" "$run/Textures" "$run/Sounds" "$run/Music" "$run/NabViewTour"
mkdir -p "$run/System" "$run/Textures"
cp -a "$patch/System64" "$patch/SystemLocalized" "$run/"; cp -a "$patch/System/." "$run/System/"; cp -a "$patch/Textures/." "$run/Textures/"
ln -s "$ut/Sounds" "$run/Sounds"; ln -s "$ut/Music" "$run/Music"
# the install's files the patch does not replace (names compared without case: the retail install mixes BotPack.u / Botpack.u)
addmissing() {   # <from> <to> <name regex>
  for f in "$1"/*; do
    b="$(basename "$f")"; [[ "$b" =~ $3 ]] || continue
    [[ -n "$(find "$2" -maxdepth 1 -iname "$b" -print -quit)" ]] || ln -s "$f" "$2/$b"
  done
}
shopt -s nocasematch
addmissing "$ut/Textures" "$run/Textures" '\.utx$'
addmissing "$ut/System" "$run/System" '\.(u|int)$'
shopt -u nocasematch
# maps: the install keeps most compressed (.unr.uz), in Maps and (bonus packs) maps
cd "$run/System64"
for d in "$ut/Maps" "$ut/maps"; do
  [[ -d "$d" ]] || continue
  for f in "$d"/*.unr; do [[ -e "$f" && ! -e "$run/Maps/$(basename "$f")" ]] && ln -s "$f" "$run/Maps/"; done
  for f in "$d"/*.unr.uz; do
    [[ -e "$f" ]] || continue; b="$(basename "$f" .uz)"; [[ -e "$run/Maps/$b" ]] && continue
    ./ucc-bin-amd64 decompress "$f" -nohomedir >/dev/null 2>&1 || true
    if [[ -f "$b" ]]; then mv "$b" "$run/Maps/"; else echo "could not decompress $f" >&2; fi
  done
done
# inis
ini="$run/System/UT469.ini"; uini="$run/System/UT469User.ini"
sed -E 's/^ViewportManager=.*/ViewportManager=SDLDrv.SDLClient/; s/^StartupFullscreen=.*/StartupFullscreen=False/;
        s/^(Windowed|Fullscreen)ViewportX=.*/\1ViewportX=1280/; s/^(Windowed|Fullscreen)ViewportY=.*/\1ViewportY=720/' "$run/System64/Default.ini" > "$ini"
cp "$run/System64/DefUser.ini" "$uini"
python3 -I "$repo/tools/ini_set.py" "$ini" "Botpack.DeathMatchPlus" InitialBots=0 MinPlayers=0 bTournament=False >/dev/null
python3 -I "$repo/tools/ini_set.py" "$ini" "Engine.Engine" GameRenderDevice=XOpenGLDrv.XOpenGLRenderDevice >/dev/null
# the view-tour mutator
cp -r "$GAME_FOLDER/src/scripts/NabViewTour" "$run/NabViewTour"
mini="$run/System/UT469-make.ini"; cp "$ini" "$mini"
python3 - "$mini" <<'EOF'
import sys
p = sys.argv[1]; lines = open(p, encoding="latin-1").read().split("\n")
last = max(i for i, l in enumerate(lines) if l.startswith("EditPackages="))
lines.insert(last + 1, "EditPackages=NabViewTour")
open(p, "w", encoding="latin-1").write("\n".join(lines))
EOF
rm -f "$run/System/NabViewTour.u" "$run/System64/NabViewTour.u"
./ucc-bin-amd64 make ini=../System/UT469-make.ini -nohomedir -silent > "$run/make.log" 2>&1 || true
rm -f "$mini"; [[ -f "$run/System64/NabViewTour.u" ]] && mv "$run/System64/NabViewTour.u" "$run/System/"     # the Linux ucc writes next to itself
[[ -f "$run/System/NabViewTour.u" ]] || { echo "NabViewTour did not compile: $run/make.log" >&2; tail -20 "$run/make.log" >&2; exit 1; }
echo "UT 469e runtime: $run ($(ls "$run/Maps" | wc -l) maps)"
