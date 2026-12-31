#!/usr/bin/env bash
# The Unreal Tournament package for macOS: OldUnreal's 469e app (universal: Apple silicon and Intel) with our gamepad (UTPad),
# XOpenGLDrvEX (XOpenGL with per-pixel lighting, the default renderer) and a launcher, without any game files (the player
# supplies their own Unreal Tournament). Runs on a Mac; from Linux it runs there over SSH (scripts/macos/remote.sh, MAC_HOST)
# and the package comes back.
#
#   scripts/package-macos.sh <tag> [--no-build]
#   -> build/macos/ut/release/<tag>/UnrealTournament-469e-<tag>-macos.dmg and -macos.zip, each with its .sha256
# The zip is for RecompLauncher: the same app with recomplauncher.json beside it.
#
# The disk image holds README.txt, a link to Applications and "Unreal Tournament.app": 469e's app from OldUnreal's dmg
# (third_party/oldunreal-469e/dl, scripts/fetch-deps.sh --macos; SHA-256 of the dmg and of its executable checked) with:
#   Contents/MacOS/UnrealTournament   patched by tools/macos/mac_engine_patch.py: loads native modules (<Package>.dylib), and
#                                     keeps the player's files in ~/Library/Application Support/UT469e
#   Contents/MacOS/UCC                the same folder name (it decompresses the maps into it)
#   Contents/MacOS/Launcher           the app's executable (tools/macos/launcher.c): runs Contents/Resources/launch.sh
#   Contents/MacOS/System/UTPad.u, UTPad.int, UTPad.dylib                 the gamepad (build-scripts.sh, build-native.sh)
#   Contents/MacOS/System/XOpenGLDrvEX.dylib, .int, _Settings.int         the renderer (EX=1 scripts/build-xopengl.sh)
#   Contents/MacOS/System/Default.ini Console=UTPad.UTPadConsole, the render devices XOpenGLDrvEX
#   Contents/Resources/launch.sh      desktop/macos/launch.sh: finds the player's install, links its data, decompresses
#                                     the maps, starts the engine
#   Contents/Resources/gamefolder.sh  desktop/macos/gamefolder.sh: is a folder the player's install (also for --prepare)
#   Contents/Resources/UTRelease.txt  tag and commit
#   Contents/Info.plist               CFBundleExecutable Launcher, identifier org.realgamers.ut99, version <tag>
# signed ad hoc (codesign -s -): players open it once with System Settings > Privacy & Security > Open Anyway (README.txt).
#
# --no-build takes build/macos/ut/UTPad.dylib and build/macos/xopenglex/469/XOpenGLDrvEX.dylib as they are. UTPad.u/.int
# (build/ut/System) and XOpenGLDrvEX's .int files (build/xopenglex/469/linux-amd64) are the ones built on Linux: packages
# and .int files are the same on every platform. The packager checks: nothing but the files named above is added to or
# changed in OldUnreal's app; the modules are universal; the app verifies, also when copied out of the finished image.
set -euo pipefail
GAME_FOLDER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
repo="$GAME_FOLDER"; [[ "$(basename "$(dirname "$GAME_FOLDER")")" == games && -f "$GAME_FOLDER/../../tools/uepkg.py" ]] && repo="$(cd "$GAME_FOLDER/../.." && pwd)"
tag=""; build=1
for a in "$@"; do
  case "$a" in
    --no-build) build=0 ;;
    -h|--help) sed -n '2,/^set -euo/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0 ;;
    -*) echo "unknown option $a" >&2; exit 2 ;;
    *) [[ -z "$tag" ]] || { echo "one tag only" >&2; exit 2; }; tag="$a" ;;
  esac
done
[[ -n "$tag" ]] || { echo "usage: $0 <tag> [--no-build]" >&2; exit 2; }
dmg=third_party/oldunreal-469e/dl/OldUnreal-UTPatch469e-macOS.dmg
DMG_SHA=b6b3a1f462e4b702df0eecf90d663ef1f847cc36aadca1ec6dd35278d091fa0d
EXE_SHA=49cdda6f3f25955906ff6b9a542d3b65afd8fd8d26a6273c0c47702b4f98b9ae
FOLDER=UT469e
inputs=(build/ut/System/UTPad.u build/ut/System/UTPad.int build/xopenglex/469/linux-amd64/XOpenGLDrvEX.int
        build/xopenglex/469/linux-amd64/XOpenGLDrvEX_Settings.int "$dmg")

if [[ $(uname) != Darwin ]]; then
  for f in "${inputs[@]}"; do
    [[ -f "$repo/$f" ]] || { echo "no $f (scripts/build-scripts.sh, scripts/build-xopenglex.sh 469 linux-amd64, scripts/fetch-deps.sh --macos)" >&2; exit 2; }
  done
  commit="$(git -C "$repo" rev-parse --short HEAD)"; [[ -z "$(git -C "$repo" status --porcelain)" ]] || commit+="+changes"
  exec env MAC_SYNC="${inputs[*]}" MAC_ENV="UEM_COMMIT=$commit" "$repo/scripts/macos/remote.sh" scripts/package-macos.sh "$@"
fi

cd "$repo"; source scripts/macos/package.sh
for f in "${inputs[@]}"; do [[ -f "$f" ]] || { echo "no $f" >&2; exit 2; }; done
if [[ $build == 1 ]]; then
  PLATFORM=macos scripts/build-native.sh | grep -E '^built|rror'
  EX=1 PLATFORM=macos scripts/build-xopengl.sh | grep -E '^built|rror'
fi
utpad=build/macos/ut/UTPad.dylib; xgl=build/macos/xopenglex/469/XOpenGLDrvEX.dylib
for f in "$utpad" "$xgl"; do
  [[ -f "$f" ]] || { echo "no $f" >&2; exit 2; }
  [[ "$(lipo -archs "$f")" == "x86_64 arm64" ]] || { echo "$f: $(lipo -archs "$f"), not x86_64 + arm64" >&2; exit 2; }
  ! grep -aqF "$HOME/" "$f" || { echo "$f names this Mac's home folder: build it again (scripts/macos/module.sh maps the paths)" >&2; exit 2; }
done
commit="${UEM_COMMIT:-$(git rev-parse --short HEAD 2>/dev/null || echo unknown)}"   # (from Linux: the Mac's copy has no .git)

out="build/macos/ut/release/$tag"; stage="build/macos/ut/stage-$tag"
rm -rf "$stage"; mkdir -p "$out" "$stage/UnrealTournament-469e"
app="$stage/UnrealTournament-469e/Unreal Tournament.app"; C="$app/Contents"; S="$C/MacOS/System"
mac_app_from_dmg "$dmg" "$DMG_SHA" UnrealTournament.app Contents/MacOS/UnrealTournament "$EXE_SHA" "$app"
mac_snapshot "$app" "$stage/stock"

# the engine: modules and the settings folder; UCC: the folder
python3 tools/macos/mac_engine_patch.py --user-folder "$FOLDER" "$C/MacOS/UnrealTournament"
python3 tools/macos/mac_engine_patch.py --folder-only --user-folder "$FOLDER" "$C/MacOS/UCC"
python3 tools/macos/mac_engine_patch.py --check "$C/MacOS/UnrealTournament" >/dev/null

install -m 755 "$utpad" "$xgl" "$S/"
install -m 644 build/ut/System/UTPad.u build/ut/System/UTPad.int build/xopenglex/469/linux-amd64/XOpenGLDrvEX.int \
  build/xopenglex/469/linux-amd64/XOpenGLDrvEX_Settings.int "$S/"
awk 'BEGIN { s = "" }
     /^\[/ { s = $0 }
     s == "[Engine.Engine]" && /^Console=/ { print "Console=UTPad.UTPadConsole"; next }
     s == "[Engine.Engine]" && /^(GameRenderDevice|WindowedRenderDevice|RenderDevice)=/ { sub(/=.*/, "=XOpenGLDrvEX.XOpenGLRenderDevice"); print; next }
     { print }' "$S/Default.ini" > "$S/Default.ini.new" && mv "$S/Default.ini.new" "$S/Default.ini"
[[ $(grep -c -E '^(Console=UTPad.UTPadConsole|(Game|Windowed)?RenderDevice=XOpenGLDrvEX.XOpenGLRenderDevice)$' "$S/Default.ini") == 4 ]] ||
  { echo "Default.ini: the engine section did not take the four settings" >&2; exit 2; }

mac_launcher "$app"
install -m 755 desktop/macos/launch.sh "$C/Resources/launch.sh"
install -m 644 desktop/macos/gamefolder.sh "$C/Resources/gamefolder.sh"
printf 'Unreal Tournament 469e for macOS %s (commit %s): UTPad, XOpenGLDrvEX\n' "$tag" "$commit" > "$C/Resources/UTRelease.txt"
mac_plist "$app" org.realgamers.ut99 "Unreal Tournament" "$tag"

M=./Contents/MacOS; MS=$M/System
mac_check_changes "$app" "$stage/stock" \
  "$M/Launcher $MS/UTPad.dylib $MS/UTPad.int $MS/UTPad.u $MS/XOpenGLDrvEX.dylib $MS/XOpenGLDrvEX.int $MS/XOpenGLDrvEX_Settings.int ./Contents/Resources/UTRelease.txt ./Contents/Resources/gamefolder.sh ./Contents/Resources/launch.sh" \
  "./Contents/Info.plist $MS/Default.ini $M/UCC $M/UnrealTournament"
codesign --force -s - --identifier org.realgamers.ut99.ucc "$C/MacOS/UCC"
codesign --force -s - --identifier org.realgamers.ut99.engine "$C/MacOS/UnrealTournament"
mac_sign "$app" "$S/UTPad.dylib" "$S/XOpenGLDrvEX.dylib" "$S/UTPad.u" "$S/UTPad.int" "$S/XOpenGLDrvEX.int" "$S/XOpenGLDrvEX_Settings.int" "$S/Default.ini"

cat > "$stage/UnrealTournament-469e/README.txt" <<EOF
Unreal Tournament 469e for macOS ($tag), with gamepad support and per-pixel lighting
=====================================================================================

OldUnreal's Unreal Tournament 469e app (Apple silicon and Intel Macs, macOS 11 or newer) with:
  * gamepad support (UTPad; settings under Mod > Gamepad), on from the first start
  * XOpenGL EX, XOpenGL with per-pixel lighting, as the renderer (Options > Preferences > Rendering to change it)
It has no game files: you need your own Unreal Tournament (CD, GOG or Steam), copied from a PC.

Installation
  1. Drag "Unreal Tournament.app" to Applications (or anywhere).
  2. The first time, macOS says it cannot check the app for malicious software (it is not signed by a registered Apple
     developer). Open System Settings > Privacy & Security, scroll down to the message about "Unreal Tournament" and click
     "Open Anyway". Later starts open normally.
  3. At the first start the app sets up the game's engine, once, in a window that shows each step and the progress: it
     downloads OldUnreal's Unreal Tournament patch 469e for macOS from github.com/OldUnreal (about 94 MB) and checks it against its
     checksum (this disk image carries none of OldUnreal's files: they may not be redistributed), installs it with this
     app's files into ~/Library/Application Support/UT469e Engine and deletes the download. It needs an internet connection,
     once; a newer version of this app adds its own files again without a new download.
  4. Then the app asks for your Unreal Tournament folder: the one with System, Maps, Textures and Sounds.
     It is not asked when that folder is beside the app, named UnrealTournament, or when the game's Maps, Textures, Sounds
     and Music were copied into ~/Library/Application Support/Unreal Tournament as OldUnreal's README describes.
     The folder is only read. The first start decompresses the compressed maps (.unr.uz) once, which takes a minute.

Where things are
  Settings, saves, logs and screenshots: ~/Library/Application Support/UT469e (not OldUnreal's "Unreal Tournament" folder,
  so OldUnreal's own app keeps its settings). The game's files are linked from your folder into it.
  To choose another game folder: open -a "Unreal Tournament" --args --choose-game-dir

Built from commit $commit of the port source. OldUnreal's 469e: https://www.oldunreal.com
EOF

# OldUnreal's files out: the image carries the setup app, which makes this app at the first start (scripts/macos/package.sh)
mac_ou_wrap "$app" "UT469e Engine" "Unreal Tournament patch 469e"
dmg_out="$out/UnrealTournament-469e-$tag-macos.dmg"
mac_dmg "$stage/UnrealTournament-469e" "Unreal Tournament 469e" "$dmg_out"
zip_out="${dmg_out%.dmg}.zip"
mac_zip "$app" recomplauncher.json "$stage/UnrealTournament-469e/README.txt" "$zip_out"
rm -rf "$stage"   # (the image and the zip have it all)
echo "built $repo/$dmg_out ($(du -h "$dmg_out" | cut -f1)) and $(basename "$zip_out") ($(du -h "$zip_out" | cut -f1))"
