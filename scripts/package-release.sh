#!/usr/bin/env bash
# The Unreal Tournament packages for Linux and Windows: OldUnreal's 469e patch for one platform with our gamepad package (UTPad,
# on from the first start) and a launcher, without any game files (the player supplies their own Unreal Tournament).
#
#   scripts/package-release.sh <tag> [--no-build] [--no-appimage] [--stock-xopengl] [linux-amd64] [linux-arm64] [windows-x86]   (default: all three)
#   -> build/ut/release/<tag>/UnrealTournament-469e-<tag>-<platform>.zip, for Linux also .AppImage (scripts/make-appimage.sh); SHA256SUMS
#
# What a Linux zip holds (its top folder UnrealTournament-469e/):
#   the 469e patch as OldUnreal publishes it (third_party/oldunreal-469e/patch-<platform>, scripts/fetch-deps.sh): System (469e's
#     packages), System64 or SystemARM64 (the engine), SystemLocalized, Textures, Help, Web, LICENSE.md, ReleaseNotes.md
#   System/UTPad.u, UTPad.int               the gamepad (scripts/build-scripts.sh; Mod > Gamepad)
#   System64|SystemARM64/UTPad.so           its native module (scripts/build-native.sh, against the release sysroots)
#   UnrealTournament.sh                     the launcher (desktop/linux): finds the player's install, builds the run
#                                           folder in ~/.local/share/UnrealTournament-469e, decompresses the maps, turns the
#                                           gamepad on in the settings, starts the engine
#   Unreal Tournament.desktop, UnrealTournament.png   the menu entry and its icon (drawn by tools/make_icon.py: plain
#                                           letters, not the game's icon)
#   README.txt, UTRelease.txt               the player's instructions; tag and commit
# What the Windows zip holds (no top folder: it is extracted into the player's Unreal Tournament folder or a copy of it, as
# OldUnreal's own patch zip is; 469e's Windows build is 32-bit and runs on 64-bit Windows):
#   the 469e patch for Windows as published (third_party/oldunreal-469e/patch-windows): System (engine and packages),
#     SystemLocalized, Textures, Help, Web, LICENSE.md, ReleaseNotes.md
#   System/UTPad.u, UTPad.int, UTPad.dll    the gamepad (PLATFORM=windows-x86 scripts/build-native.sh)
#   Unreal Tournament.exe                   the launcher (desktop/windows/launcher.c, built here with clang-cl + lld-link
#                                           and the xwin CRT/SDK): turns the gamepad on in System\UnrealTournament.ini,
#                                           decompresses maps that are only there as .unr.uz, starts System\UnrealTournament.exe
#   README-469e-Gamepad.txt, UTRelease.txt
# recomplauncher.json (RecompLauncher's profile) is at the top of all three zips and of the AppImages.
# XOpenGLDrv.so / .dll in all three is the build with the material shading (scripts/build-xopengl.sh: 469e's SDK source with
# tools/patch_xopengl.py, as in NAB RePumped's packages; it shades the normal maps of an HD pack, docs/HD_TEXTURES.md)
# in place of 469e's file, when build/native/<platform>/XOpenGLDrv.so|dll is there; --stock-xopengl keeps 469e's own.
# UTRelease.txt says which one a package has.
#
# --no-build takes build/ut/System/UTPad.u, build/ut/native/<platform>/UTPad.so|dll and build/native/<platform>/XOpenGLDrv.so|dll
# as they are; otherwise they are built first (the Linux modules against the release sysroots; the script package needs
# scripts/setup-runtime.sh's runtime, made from the install at UT_DIR). The Windows launcher is always built.
# The packager checks: nothing but the files named above is added to the patch (8 for Linux, 6 for Windows); UTPad.so is for the
# platform's CPU and needs no newer glibc than the engine's Core.so; UTPad.dll is a 32-bit x86 module.
set -euo pipefail
GAME_FOLDER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
repo="$GAME_FOLDER"; [[ "$(basename "$(dirname "$GAME_FOLDER")")" == games && -f "$GAME_FOLDER/../../tools/uepkg.py" ]] && repo="$(cd "$GAME_FOLDER/../.." && pwd)"
tag=""; build=1; appimage=1; stockgl=0; platforms=()
for a in "$@"; do
  case "$a" in
    --no-build) build=0 ;; --no-appimage) appimage=0 ;; --stock-xopengl) stockgl=1 ;;
    linux-amd64|linux-arm64|windows-x86) platforms+=("$a") ;;
    -h|--help) sed -n '2,/^set -euo/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0 ;;
    -*) echo "unknown option $a" >&2; exit 2 ;;
    *) [[ -z "$tag" ]] || { echo "unknown platform $a (linux-amd64, linux-arm64, windows-x86)" >&2; exit 2; }; tag="$a" ;;
  esac
done
[[ -n "$tag" ]] || { echo "usage: $0 <tag> [--no-build] [--no-appimage] [linux-amd64] [linux-arm64] [windows-x86]" >&2; exit 2; }
[[ ${#platforms[@]} -gt 0 ]] || platforms=(linux-amd64 linux-arm64 windows-x86)
for c in zip readelf python3; do command -v $c >/dev/null || { echo "$c is needed" >&2; exit 2; }; done
command -v clang-cl >/dev/null || export PATH="$repo/build/tools/clang-cl-bin:$PATH"     # (the Windows modules and the launcher)
out="$repo/build/ut/release/$tag"; mkdir -p "$out"
commit="$(git -C "$repo" rev-parse --short HEAD 2>/dev/null || echo unknown)"
[[ -z "$(git -C "$repo" status --porcelain 2>/dev/null)" ]] || commit+="+changes"

if [[ $build == 1 ]]; then
  for p in "${platforms[@]}"; do PLATFORM="$p" "$GAME_FOLDER/scripts/build-native.sh"; done
  [[ " ${platforms[*]} " == *" linux-amd64 "* ]] || PLATFORM=linux-amd64 "$GAME_FOLDER/scripts/build-native.sh"     # ucc binds the natives
  "$GAME_FOLDER/scripts/build-scripts.sh"
  if [[ $stockgl == 0 ]]; then
    for p in "${platforms[@]}"; do
      if [[ $p == windows-x86 ]]; then PLATFORM=$p "$repo/scripts/build-xopengl.sh" | tail -1
      else SYSROOT="$repo/build/sysroot-release-$p" NAB_STATIC_CXX=1 PLATFORM=$p "$repo/scripts/build-xopengl.sh" | tail -1; fi
    done
  fi
  # XOpenGLDrvEX: XOpenGL with per-pixel lighting (scripts/build-xopenglex.sh; docs/RENDERERS.md), beside XOpenGLDrv
  for p in "${platforms[@]}"; do
    if [[ $p == windows-x86 ]]; then "$repo/scripts/build-xopenglex.sh" 469 $p | grep -E '^built|rror'
    else SYSROOT="$repo/build/sysroot-release-$p" NAB_STATIC_CXX=1 "$repo/scripts/build-xopenglex.sh" 469 $p | grep -E '^built|rror'; fi
  done
fi
# xopengl <platform> <XOpenGLDrv file in the stage>: puts the patched build in 469e's place; sets $xgl to what the package has
xopengl() {
  local built="$repo/build/native/$1/$(basename "$2")"
  xgl="469e's own"
  [[ $stockgl == 1 ]] && return 0
  if [[ ! -f "$built" ]]; then echo "$1: no $built (scripts/build-xopengl.sh): the package keeps 469e's XOpenGLDrv" >&2; return 0; fi
  install -m 755 "$built" "$2"; xgl="built from 469e's SDK source with the material shading (tools/patch_xopengl.py)"
}
# xopenglex <platform> <folder of the modules> <System folder>: XOpenGLDrvEX, its name in the driver list and its options (3 files)
xopenglex() {
  local d="$repo/build/xopenglex/469/$1" m=XOpenGLDrvEX.so; [[ $1 == windows-* ]] && m=XOpenGLDrvEX.dll
  [[ -f "$d/$m" && -f "$d/XOpenGLDrvEX_Settings.int" ]] || { echo "$1: no $d/$m (scripts/build-xopenglex.sh 469 $1)" >&2; exit 2; }
  install -m 755 "$d/$m" "$2/"; install -m 644 "$d/XOpenGLDrvEX.int" "$d/XOpenGLDrvEX_Settings.int" "$3/"
}
for f in UTPad.u UTPad.int; do [[ -f "$repo/build/ut/System/$f" ]] || { echo "missing build/ut/System/$f (scripts/build-scripts.sh)" >&2; exit 2; }; done

here_scripts="$repo/scripts"
glibc_need() { readelf -W --version-info "$1" 2>/dev/null | grep -o 'GLIBC_[0-9.]*' | sed 's/GLIBC_//' | sort -V | tail -1; }
made=(); zips=()
finish() {       # <name> <stage> <folder or . to zip> <files in all> <files of the patch> <added>
  local zipfile="${out:?}/${1:?}.zip"
  [[ -f "$zipfile" ]] && mv -f "$zipfile" "$zipfile.old"            # (zip would add to an existing archive)
  ( cd "$2" && zip -X -q -r -y "$zipfile" "$3" )
  [[ -f "$zipfile.old" ]] && find "$zipfile.old" -delete
  find "$2" -depth -delete
  echo "$1.zip: $4 files ($5 of the patch + $6), $(du -h "$zipfile" | cut -f1)"
  zips+=("$zipfile")
}
windows_package() {
  local patch="$repo/third_party/oldunreal-469e/patch-windows" dll="$repo/build/ut/native/windows-x86/UTPad.dll"
  local name="UnrealTournament-469e-$tag-windows-x86" stage="$out/stage-windows-x86" exe="$repo/build/ut/native/windows-x86/Unreal Tournament.exe"
  [[ -f "$patch/System/UnrealTournament.exe" ]] || { echo "no 469e Windows patch at $patch (scripts/fetch-deps.sh): needed to check that none of its files is in the package" >&2; exit 2; }
  [[ -f "$dll" ]] || { echo "missing $dll (PLATFORM=windows-x86 scripts/build-native.sh)" >&2; exit 2; }
  # the launcher: clang-cl + lld-link + the xwin CRT/SDK, as the Windows modules, with the setup library (packaging/setup)
  local xw="${XWIN_DIR:-$repo/build/tools/xwin-splat}" gen="$out/launcher-gen"
  mkdir -p "$gen"; python3 -I "$repo/packaging/setup/gen-manifest-h.py" "$repo/packaging/setup/oldunreal.manifest" "$gen/ou-manifest.h"
  local inc=(/imsvc "$xw/crt/include" /imsvc "$xw/sdk/include/ucrt" /imsvc "$xw/sdk/include/um" /imsvc "$xw/sdk/include/shared")
  local o
  for o in launcher ousetup; do
    local srcf="$GAME_FOLDER/desktop/windows/launcher.c"; [[ $o == ousetup ]] && srcf="$repo/packaging/setup/ousetup.c"
    clang-cl --target=i686-pc-windows-msvc /c /TC /O1 /MT /W3 /DWIN32 /D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH "/DPORT_ID=L\"$tag $commit\"" \
      /I"$repo/packaging/setup" /I"$gen" "${inc[@]}" "/Fo$gen/$o.obj" "$srcf"
  done
  "$repo/build/tools/lld/lld-link" /nologo /machine:x86 /subsystem:windows "/out:$exe" /libpath:"$xw/crt/lib/x86" /libpath:"$xw/sdk/lib/ucrt/x86" \
    /libpath:"$xw/sdk/lib/um/x86" "$gen/launcher.obj" "$gen/ousetup.obj" user32.lib kernel32.lib gdi32.lib shell32.lib ole32.lib comctl32.lib winhttp.lib bcrypt.lib
  find "$gen" -depth -delete
  for f in "$dll" "$exe"; do
    python3 -I -c 'import sys, struct; d = open(sys.argv[1], "rb").read(); o = struct.unpack_from("<I", d, 0x3c)[0]; sys.exit(0 if d[o:o+4] == b"PE\0\0" and struct.unpack_from("<H", d, o + 4)[0] == 0x14c else 1)' "$f" ||
      { echo "$f is not a 32-bit x86 Windows module" >&2; exit 1; }
  done
  [[ -d "$stage" ]] && find "$stage" -depth -delete
  local top="$stage/UnrealTournament-469e" pl="$stage/UnrealTournament-469e/payload"
  mkdir -p "$pl/System"
  install -m 644 "$repo/build/ut/System/UTPad.u" "$repo/build/ut/System/UTPad.int" "$dll" "$pl/System/"
  install -m 755 "$exe" "$top/Unreal Tournament.exe"
  sed 's/\r*$/\r/' "$GAME_FOLDER/desktop/README-Windows.txt" > "$top/README.txt"
  install -m 644 "$GAME_FOLDER/recomplauncher.json" "$top/recomplauncher.json"
  local xgl; xopengl windows-x86 "$pl/System/XOpenGLDrv.dll"; xopenglex windows-x86 "$pl/System" "$pl/System"
  printf 'Unreal Tournament 469e for Windows (32-bit x86)\r\ntag: %s\r\ncommit: %s\r\nXOpenGLDrv.dll: %s\r\nEngine: OldUnreal 469e, downloaded at the first start (no OldUnreal file is in this package)\r\n' "$tag" "$commit" "$xgl" > "$top/UTRelease.txt"
  local n_pl; n_pl="$(find "$pl" -type f | wc -l)"
  [[ $n_pl == 7 ]] || { echo "windows-x86: $n_pl files in the payload, 7 expected" >&2; exit 1; }
  "$here_scripts/check-no-oldunreal.sh" "$stage"
  "$here_scripts/check-no-build-paths.sh" "$stage"
  [[ -f "$out/$name.zip" ]] && find "$out/$name.zip" -delete
  ( cd "$stage" && zip -X -q -r -y "$out/$name.zip" UnrealTournament-469e )
  find "$stage" -depth -delete
  echo "$name.zip: $(du -h "$out/$name.zip" | cut -f1)"
  zips+=("$out/$name.zip")
}
for p in "${platforms[@]}"; do
  case "$p" in
    windows-x86) windows_package; continue ;;
    linux-amd64) bindir=System64;    machine="X86-64";  cpu="x86-64" ;;
    linux-arm64) bindir=SystemARM64; machine="AArch64"; cpu="ARM64" ;;
  esac
  patch="$repo/third_party/oldunreal-469e/patch-$p"; so="$repo/build/ut/native/$p/UTPad.so"
  [[ -x "$patch/$bindir/ut-bin-${p#linux-}" ]] || { echo "no 469e patch at $patch (scripts/fetch-deps.sh)" >&2; exit 2; }
  [[ -f "$so" ]] || { echo "missing $so (PLATFORM=$p scripts/build-native.sh)" >&2; exit 2; }
  readelf -h "$so" | grep -q "Machine:.*$machine" || { echo "$so is not an $machine module" >&2; exit 1; }
  need="$(glibc_need "$so")"; have="$(glibc_need "$patch/$bindir/Core.so")"
  [[ "$(printf '%s\n%s\n' "$need" "$have" | sort -V | tail -1)" == "$have" ]] ||
    { echo "$so needs glibc $need, the engine's Core.so only $have: build it against the release sysroot" >&2; exit 1; }

  name="UnrealTournament-469e-$tag-$p"; stage="$out/stage-$p"; top="$stage/payload"
  [[ -d "$stage" ]] && find "$stage" -depth -delete
  mkdir -p "$top/System" "$top/$bindir"
  install -m 644 "$repo/build/ut/System/UTPad.u" "$repo/build/ut/System/UTPad.int" "$top/System/"
  install -m 755 "$so" "$top/$bindir/UTPad.so"
  install -m 755 "$GAME_FOLDER/desktop/linux/UnrealTournament.sh" "$top/UnrealTournament.sh"
  python3 -I "$GAME_FOLDER/tools/make_icon.py" "$top/UnrealTournament.png" 256
  if [[ $p == linux-amd64 ]]; then
    requires="A 64-bit x86 PC with glibc $have or newer and a graphics driver with OpenGL 3.3 (or Vulkan)."
    renderer="Renderer: XOpenGL. If the game does not start on an old graphics card, try --renderer=opengl."
  else
    requires="A 64-bit ARM computer with glibc $have or newer."
    renderer="Renderer: OpenGL (469e's default: many ARM boards lack what XOpenGL needs). With OpenGL 3.3 or OpenGL ES 3.1, --renderer=xopengl looks better."
  fi
  python3 -I - "$GAME_FOLDER/desktop/README-Linux.txt" "$stage/README.txt" "$cpu" "$requires" "$renderer" <<'PY'
import sys
src, dst, cpu, req, ren = sys.argv[1:]
open(dst, "w").write(open(src).read().replace("@ARCH@", cpu).replace("@REQUIRES@", req).replace("@RENDERER@", ren))
PY
  # our builds of XOpenGLDrv and XOpenGLDrvEX (469e's SDK source) go over 469e's file at the first start: the engine is not here
  xopengl "$p" "$top/$bindir/XOpenGLDrv.so"; xopenglex "$p" "$top/$bindir" "$top/System"
  gneed="$(glibc_need "$top/$bindir/XOpenGLDrv.so")"
  [[ "$(printf '%s\n%s\n' "$gneed" "$have" | sort -V | tail -1)" == "$have" ]] ||
    { echo "$p: XOpenGLDrv.so needs glibc $gneed, the engine's Core.so only $have: build it with SYSROOT=build/sysroot-release-$p" >&2; exit 1; }
  printf 'Unreal Tournament 469e for Linux (%s)\ntag: %s\ncommit: %s\nUTPad.so glibc: %s (engine: %s)\nXOpenGLDrv.so: %s\nEngine: OldUnreal 469e, downloaded at the first start (no OldUnreal file is in this package)\n' "$cpu" "$tag" "$commit" "$need" "$have" "$xgl" > "$top/UTRelease.txt"
  # nothing but our ten files: no engine, no game data folder
  n_all="$(find "$top" \( -type f -o -type l \) | wc -l)"
  [[ $n_all == 10 ]] || { echo "$p: $n_all files in the payload, 10 expected" >&2; exit 1; }
  "$here_scripts/check-no-build-paths.sh" "$stage"
  "$repo/scripts/make-linux-package.sh" --game ut --arch "${p#linux-}" --payload "$top" --top UnrealTournament-469e --start UnrealTournament.sh \
    --desktop "Unreal Tournament.desktop" --id "$tag $commit" --out "$out/$name.zip" --readme "$stage/README.txt" --extra "$GAME_FOLDER/recomplauncher.json"
  find "$stage" -depth -delete
  made+=("$out/$name.zip")
done
if [[ $appimage == 1 && ${#made[@]} -gt 0 ]]; then "$repo/scripts/make-appimage.sh" "${made[@]}"; fi
( cd "$out" && sha256sum UnrealTournament-469e-"$tag"-*.zip $(ls UnrealTournament-469e-"$tag"-*.AppImage 2>/dev/null) > SHA256SUMS; cat SHA256SUMS )
