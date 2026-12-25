#!/usr/bin/env bash
# Build everything an Unreal Tournament 469e release holds, from a clean clone, in one command (BUILD.md has the details):
#   scripts/build-release.sh <tag> [--code N] [--desktop] [--android] [--macos] [--game-dir DIR]
#                            [--accept-microsoft-license] [--accept-android-sdk-license] [--no-fetch] [--any-tag]
# -> build/ut/release/<tag>/UnrealTournament-469e-<tag>-{linux-amd64,linux-arm64,windows-x86}.zip, the two Linux AppImages and
#    build/release/UnrealTournament-<tag>-android-arm64-x86_64.apk. The materials generator is scripts/make-materials.sh
#    (MATERIALS.md).
# --game-dir: your Unreal Tournament install (default UT_DIR, else ~/Games/UnrealTournament): the folder with System, Maps, Textures,
#   Sounds, Music. The build reads it for the launcher icon and to make the runtime the release tests use; no game file goes into a release.
# --code: the Android version code (required with --android). Without --accept-microsoft-license there is no Windows zip.
# The first run downloads about 2 GB (469e, sysroots, the Microsoft C runtime and SDK, the Android SDK and NDK).
set -euo pipefail
GAME_FOLDER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
repo="$GAME_FOLDER"; [[ "$(basename "$(dirname "$GAME_FOLDER")")" == games && -f "$GAME_FOLDER/../../tools/uepkg.py" ]] && repo="$(cd "$GAME_FOLDER/../.." && pwd)"
cd "$repo"; . scripts/lib-build.sh; build_args "$@"
export UT_DIR="${game_dir:-${UT_DIR:-$HOME/Games/UnrealTournament}}"
[[ -d "$UT_DIR/System" ]] || { echo "no Unreal Tournament install at $UT_DIR (--game-dir): the folder with System, Maps, Textures, Sounds, Music" >&2; exit 2; }
APT="clang llvm lld g++ binutils file python3 python3-numpy python3-scipy python3-pil python3-capstone squashfs-tools zip unzip rsync curl xz-utils bzip2 git"
host_check "$APT" clang g++ python3 zip unzip rsync curl xz ar file mksquashfs git; py_check "$APT" numpy scipy PIL
[[ $want_android == 0 ]] || { py_check "$APT" capstone; }

if [[ $do_fetch == 1 ]]; then
  step "fetching 469e, sysroots and tools"
  scripts/fetch-deps.sh --skip-227k $ms $( [[ $want_macos == 1 ]] && echo --macos )
  [[ $want_android == 0 ]] || scripts/fetch-deps.sh --skip-windows --skip-227k --android-sysroot --android-x86_64
fi
step "a 469e runtime from your install (the release tests and the script build use it)"
scripts/setup-runtime.sh
if [[ $want_desktop == 1 ]]; then
  step "desktop zips and AppImages"
  plats=(linux-amd64 linux-arm64 windows-x86)
  [[ -n "$ms" ]] || { echo "no --accept-microsoft-license: no Windows zip" >&2; plats=(linux-amd64 linux-arm64); }
  scripts/package-release.sh "$tag" "${plats[@]}"
fi
[[ $want_macos == 0 ]] || macos_image    # (scripts/lib-build.sh: scripts/package-macos.sh on MAC_HOST)
if [[ $want_android == 1 ]]; then
  android_sdk; export ANDROID_NDK
  R64="$repo/build/sysroot-release-linux-arm64"; RAM="$repo/build/sysroot-release-linux-amd64"
  step "Android: render devices, gamepad natives and scripts (arm64)"
  scripts/build-gpudrv.sh 469 linux-arm64; scripts/build-gpudrv.sh android; scripts/build-axopengl.sh 469 linux-arm64
  PKG=SoftDrv PLATFORM=linux-arm64 SYSROOT="$R64" NAB_STATIC_CXX=1 scripts/build-softdrv.sh
  PLATFORM=linux-arm64 scripts/build-native.sh; scripts/build-native.sh; scripts/build-scripts.sh
  step "Android: the app's libraries and the payload (arm64)"
  scripts/android-libs.sh
  step "Android: the x86-64 side (Intel and AMD Chromebooks)"
  scripts/build-gpudrv.sh 469 linux-amd64; scripts/build-axopengl.sh 469 linux-amd64
  PKG=SoftDrv PLATFORM=linux-amd64 SYSROOT="$RAM" NAB_STATIC_CXX=1 scripts/build-softdrv.sh
  ANDROID_ABI=x86_64 scripts/android-libs.sh
  step "Android: the signed APK"
  python3 -I tools/android_payload.py | tail -2; python3 -I tools/android_payload.py --abi x86_64 | tail -2
  scripts/android-release.sh "$tag" "$code"
fi
step "checksums"
( { ls build/ut/release/"$tag"/UnrealTournament-469e-"$tag"-* build/release/UnrealTournament-"$tag"-* 2> /dev/null || true; } | xargs -r sha256sum )
echo; echo "done: build/ut/release/$tag and build/release/"
