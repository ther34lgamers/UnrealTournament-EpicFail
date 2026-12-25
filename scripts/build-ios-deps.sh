#!/usr/bin/env bash
# Build the five third-party libraries the re-targeted iOS executable loads, on Linux, and check them against it:
#   build/ut/ios/libSDL2-2.0.0.dylib   SDL 2.30.1: UIKit video with Metal, touch, CoreAudio, GameController joysticks
#   build/ut/ios/libopenal.1.dylib     OpenAL Soft 1.22.2: the CoreAudio backend (plus OpenAL Soft's null backend)
#   build/ut/ios/libxmp.4.dylib        libxmp 4.7.4
#   build/ut/ios/libmpg123.dylib       mpg123 1.32.12 (libmpg123 only)
#   build/ut/ios/libsndfile.1.dylib    libsndfile 1.2.2, without external codec libraries
# each with the install name the executable's load command names (@rpath/<file>), next to libUTShim.dylib.
# Sources: the upstream release tarballs, fetched once into build/ut/ios/deps-src (not tracked) and checked on every run
# against the SHA-256 pinned below; where upstream signs (SDL, mpg123, libsndfile) also with gpgv against the signer's key,
# whose fingerprint is pinned below; libxmp's pin is the digest GitHub publishes for the asset, OpenAL Soft's (no published
# sum or signature) the file both openal-soft.org and the GitHub release serve. Configured by each project's own CMake
# with scripts/ios/ios-arm64.cmake: clang 18 for arm64-apple-ios15.0 against the iPhoneOS SDK's headers and .tbd
# stubs (build/tools/ios-sdk), linked by Mach-O lld. Ledger: docs/re/I04-deps.md.
#   scripts/build-ios-deps.sh            fetch (first run), verify, build, then the Mach-O checks
#   NO_CHECK=1 scripts/build-ios-deps.sh fetch, verify, build only
#   FRESH=1 scripts/build-ios-deps.sh    configure the build folders anew
# Needs curl, gpg/gpgv, cmake (3.28 here), ninja, clang 18, llvm-ar-18/llvm-ranlib-18, build/tools/lld (ld64.lld), python3.
# The checks (tools/ios_deps_check.py) need build/ut/ios/UnrealTournament (ios_retarget.py) and
# build/ut/ios/libUTShim.dylib (build-ios-shim.sh); without them they are skipped with a note.
set -euo pipefail
GAME_FOLDER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
repo="$GAME_FOLDER"; [[ "$(basename "$(dirname "$GAME_FOLDER")")" == games && -f "$GAME_FOLDER/../../tools/uepkg.py" ]] && repo="$(cd "$GAME_FOLDER/../.." && pwd)"
out="$repo/build/ut/ios"; src="$out/deps-src"; dl="$src/dl"; bld="$out/deps-build"
SDK="${IOS_SDK:-$repo/build/tools/ios-sdk/iPhoneOS16.5.sdk}"
LD="${LD64:-$repo/build/tools/lld/pkg/usr/lib/llvm-18/bin/ld64.lld}"
MINOS="${MINOS:-15.0}"
TOOLCHAIN="$GAME_FOLDER/scripts/ios/ios-arm64.cmake"
[[ -x "$LD" ]] || { echo "no Mach-O linker at $LD (ld64.lld)" >&2; exit 1; }
[[ -f "$SDK/SDKSettings.json" ]] || { echo "no iPhoneOS SDK at $SDK" >&2; exit 1; }
for t in curl gpg gpgv cmake ninja clang clang++ python3 /usr/bin/llvm-ar-18 /usr/bin/llvm-ranlib-18; do
  command -v "$t" >/dev/null || { echo "missing tool: $t" >&2; exit 1; }
done
mkdir -p "$out" "$dl" "$bld"
# no host packages through pkg-config, no flags from the environment
export PKG_CONFIG_LIBDIR=/nonexistent PKG_CONFIG_PATH=
unset CFLAGS CXXFLAGS OBJCFLAGS LDFLAGS CPPFLAGS

# ---- sources: file, URL, SHA-256 (pinned 2026-12-03 after the verification named in the ledger)
SDL_TGZ=SDL2-2.30.1.tar.gz
SDL_URL=https://github.com/libsdl-org/SDL/releases/download/release-2.30.1/$SDL_TGZ
SDL_SHA=01215ffbc8cfc4ad165ba7573750f15ddda1f971d5a66e9dcaffd37c587f473a
SDL_KEY_FPR=1528635D8053A57F77D1E08630A59377A7763BE6          # Sam Lantinga <slouken@libsdl.org>
SDL_KEY_URL="https://keyserver.ubuntu.com/pks/lookup?op=get&options=mr&search=0x$SDL_KEY_FPR"
AL_TBZ=openal-soft-1.22.2.tar.bz2
AL_URL=https://openal-soft.org/openal-releases/$AL_TBZ
AL_URL2=https://github.com/kcat/openal-soft/releases/download/1.22.2/$AL_TBZ
AL_SHA=ae94cc95cda76b7cc6e92e38c2531af82148e76d3d88ce996e2928a1ea7c3d20
XMP_TGZ=libxmp-4.7.4.tar.gz
XMP_URL=https://github.com/libxmp/libxmp/releases/download/libxmp-4.7.4/$XMP_TGZ
XMP_API=https://api.github.com/repos/libxmp/libxmp/releases/tags/libxmp-4.7.4
XMP_SHA=a25583aa3b031c78ba0b4e83387fa596fb05742622e60f60d1540ee2af79b8d9
MPG_TBZ=mpg123-1.32.12.tar.bz2
MPG_URL=https://www.mpg123.de/download/$MPG_TBZ
MPG_SHA=9ed33460121f069a403eda78fe8be89384755894c15c94978957b3ecbf1b2e55
MPG_KEY_FPR=D021FF8ECF4BE09719D61A27231C4CBC60D5CAFE          # Thomas Orgis, as https://www.mpg123.de/download.shtml prints it
MPG_KEY_URL=https://thomas.orgis.org/public_key
SND_TXZ=libsndfile-1.2.2.tar.xz
SND_URL=https://github.com/libsndfile/libsndfile/releases/download/1.2.2/$SND_TXZ
SND_SHA=3799ca9924d3125038880367bf1468e53a1b7e3686a934f098b7e1d286cdb80e
SND_KEY_FPR=31D95CAB6D80D262244A1750A47620E801E47E95          # David Seifert (signing subkey B8D5315DA00072C0A860889FCE36E117202E3842)
SND_KEY_URL=https://keys.openpgp.org/vks/v1/by-fingerprint/$SND_KEY_FPR

fetch() {  # fetch URL FILE: download once over https into deps-src/dl
  local url="$1" f="$dl/$2"
  [[ -s "$f" ]] && return 0
  echo "fetch $url"
  curl --proto '=https' --tlsv1.2 -fsSL --retry 3 -o "$f.part" "$url"
  mv "$f.part" "$f"
}
sha_ok() {  # sha_ok FILE SHA
  local got; got="$(sha256sum "$dl/$1" | cut -d' ' -f1)"
  [[ "$got" == "$2" ]] || { echo "SHA-256 of $1 is $got, pinned $2" >&2; exit 1; }
  echo "verified $1: SHA-256 $2"
}
GNUPG="$src/gnupg"; mkdir -p "$GNUPG"; chmod 700 "$GNUPG"   # own keyring folder: ~/.gnupg is never touched
sig_ok() {  # sig_ok FILE SIGFILE KEYFILE PRIMARY_FPR: gpgv, and the key that made the signature is the pinned one
  local kr="$GNUPG/${4}.gpg" status
  gpg --homedir "$GNUPG" --batch --yes --dearmor -o "$kr" "$dl/$3"
  status="$(gpgv --homedir "$GNUPG" --status-fd 1 --keyring "$kr" "$dl/$2" "$dl/$1" 2>/dev/null || true)"
  grep -Eq "^\[GNUPG:\] VALIDSIG [0-9A-F]{40} .* $4\$" <<<"$status" ||
    { echo "OpenPGP signature of $1 not valid for key $4:" >&2; echo "$status" >&2; exit 1; }
  echo "verified $1: OpenPGP signature, key $(grep -Eo 'VALIDSIG [0-9A-F]{40}' <<<"$status" | cut -c10-) of $4"
}

fetch "$SDL_URL" "$SDL_TGZ"; fetch "$SDL_URL.sig" "$SDL_TGZ.sig"; fetch "$SDL_KEY_URL" "sdl-$SDL_KEY_FPR.asc"
fetch "$MPG_URL" "$MPG_TBZ"; fetch "$MPG_URL.sig" "$MPG_TBZ.sig"; fetch "$MPG_KEY_URL" "mpg123-$MPG_KEY_FPR.asc"
fetch "$SND_URL" "$SND_TXZ"; fetch "$SND_URL.asc" "$SND_TXZ.asc"; fetch "$SND_KEY_URL" "libsndfile-$SND_KEY_FPR.asc"
if [[ ! -s "$dl/$XMP_TGZ" ]]; then
  fetch "$XMP_URL" "$XMP_TGZ"
  digest="$(curl --proto '=https' -fsSL "$XMP_API" | python3 -I -c 'import json,sys
print([a.get("digest") for a in json.load(sys.stdin)["assets"] if a["name"] == sys.argv[1]][0])' "$XMP_TGZ")"
  [[ "$digest" == "sha256:$XMP_SHA" ]] || { echo "GitHub publishes $digest for $XMP_TGZ, pinned $XMP_SHA" >&2; exit 1; }
  echo "verified $XMP_TGZ: GitHub's published asset digest $digest"
fi
if [[ ! -s "$dl/$AL_TBZ" ]]; then
  fetch "$AL_URL" "$AL_TBZ"; fetch "$AL_URL2" "$AL_TBZ.github"
  cmp "$dl/$AL_TBZ" "$dl/$AL_TBZ.github" || { echo "$AL_TBZ differs between openal-soft.org and GitHub" >&2; exit 1; }
  echo "verified $AL_TBZ: openal-soft.org and the GitHub release serve the same bytes (no published sum or signature)"
fi
sha_ok "$SDL_TGZ" "$SDL_SHA"; sig_ok "$SDL_TGZ" "$SDL_TGZ.sig" "sdl-$SDL_KEY_FPR.asc" "$SDL_KEY_FPR"
sha_ok "$AL_TBZ" "$AL_SHA"
sha_ok "$XMP_TGZ" "$XMP_SHA"
sha_ok "$MPG_TBZ" "$MPG_SHA"; sig_ok "$MPG_TBZ" "$MPG_TBZ.sig" "mpg123-$MPG_KEY_FPR.asc" "$MPG_KEY_FPR"
sha_ok "$SND_TXZ" "$SND_SHA"; sig_ok "$SND_TXZ" "$SND_TXZ.asc" "libsndfile-$SND_KEY_FPR.asc" "$SND_KEY_FPR"

unpack() {  # unpack ARCHIVE DIR: extract once (GNU tar refuses absolute names and ..); a marker says it finished
  [[ -f "$src/$2/.ut-unpacked" ]] && return 0
  rm -rf -- "${src:?}/$2"
  tar -xf "$dl/$1" -C "$src" --no-same-owner
  [[ -d "$src/$2" ]] || { echo "$1 did not unpack into $2" >&2; exit 1; }
  touch "$src/$2/.ut-unpacked"
}
unpack "$SDL_TGZ" SDL2-2.30.1
unpack "$AL_TBZ" openal-soft-1.22.2
unpack "$XMP_TGZ" libxmp-4.7.4
unpack "$MPG_TBZ" mpg123-1.32.12
unpack "$SND_TXZ" libsndfile-1.2.2

# ---- build: build NAME SOURCE TARGET BUILT_FILE INSTALLED_NAME [cmake options]
common=(-G Ninja -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" -DUT_IOS_SDK="$SDK" -DUT_IOS_MINOS="$MINOS" -DUT_IOS_LD64="$LD"
        "-DUT_IOS_PREFIX_MAP=-ffile-prefix-map=$src=deps-src -ffile-prefix-map=$bld=deps-build"
        -DCMAKE_BUILD_TYPE=Release)
build() {
  local name="$1" s="$src/$2" target="$3" built="$4" final="$5"; shift 5
  local b="$bld/$name" log="$bld/$name.log" fresh=()
  [[ -n "${FRESH:-}" || ! -f "$b/build.ninja" ]] && fresh=(--fresh)
  echo "build $name"
  if ! { cmake "${fresh[@]}" -S "$s" -B "$b" "${common[@]}" "$@" && ninja -C "$b" "$target"; } >"$log" 2>&1; then
    tail -n 40 "$log" >&2; echo "$name failed; log: $log" >&2; exit 1
  fi
  cp -fL "$b/$built" "$out/$final"
}
build sdl2 SDL2-2.30.1 SDL2 libSDL2-2.0.0.dylib libSDL2-2.0.0.dylib \
  -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST=OFF -DSDL2_DISABLE_SDL2MAIN=ON -DSDL2_DISABLE_INSTALL=ON \
  -DSDL_OPENGL=OFF -DSDL_OPENGLES=OFF -DSDL_VULKAN=OFF
build openal openal-soft-1.22.2 OpenAL libopenal.1.dylib libopenal.1.dylib \
  -DLIBTYPE=SHARED -DALSOFT_REQUIRE_COREAUDIO=ON -DALSOFT_BACKEND_WAVE=OFF -DALSOFT_UTILS=OFF -DALSOFT_EXAMPLES=OFF \
  -DALSOFT_INSTALL=OFF -DALSOFT_INSTALL_CONFIG=OFF -DALSOFT_INSTALL_HRTF_DATA=OFF -DALSOFT_INSTALL_AMBDEC_PRESETS=OFF \
  -DALSOFT_UPDATE_BUILD_VERSION=OFF
build libxmp libxmp-4.7.4 xmp_shared libxmp.4.dylib libxmp.4.dylib \
  -DBUILD_SHARED=ON -DBUILD_STATIC=OFF -DBUILD_LITE=OFF
build mpg123 mpg123-1.32.12/ports/cmake libmpg123 src/libmpg123/libmpg123.dylib libmpg123.dylib \
  -DBUILD_SHARED_LIBS=ON -DBUILD_PROGRAMS=OFF -DBUILD_LIBOUT123=OFF
build libsndfile libsndfile-1.2.2 sndfile libsndfile.1.dylib libsndfile.1.dylib -DUT_IOS_CMAKE_SYSTEM=Darwin \
  -DBUILD_SHARED_LIBS=ON -DENABLE_EXTERNAL_LIBS=OFF -DENABLE_MPEG=OFF -DBUILD_PROGRAMS=OFF -DBUILD_EXAMPLES=OFF \
  -DBUILD_TESTING=OFF -DENABLE_CPACK=OFF -DENABLE_PACKAGE_CONFIG=OFF -DINSTALL_PKGCONFIG_MODULE=OFF

libs=(libSDL2-2.0.0.dylib libopenal.1.dylib libxmp.4.dylib libmpg123.dylib libsndfile.1.dylib)
for f in "${libs[@]}"; do
  printf 'built %-22s %9d bytes  %s\n' "$f" "$(stat -c %s "$out/$f")" "$(sha256sum "$out/$f" | cut -d' ' -f1)"
done

[[ -n "${NO_CHECK:-}" ]] && exit 0
exe="$out/UnrealTournament"
if [[ -f "$exe" && -f "$out/libUTShim.dylib" ]]; then
  python3 -I "$GAME_FOLDER/tools/ios_deps_check.py" --exe "$exe" --dir "$out" --sdk "$SDK"
else
  echo "note: $exe or $out/libUTShim.dylib not found: run python3 -I tools/ios_retarget.py and" \
       "scripts/build-ios-shim.sh for the checks against the executable"
fi
