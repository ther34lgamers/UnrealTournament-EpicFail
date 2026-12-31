#!/usr/bin/env bash
# Shared by the games' build scripts for PLATFORM=macos; runs on a Mac (Xcode's clang). Source it, then:
#
#   mac_module <469|227> <out.dylib> [compiler flags...] -- <sources...>
#
# builds a universal (arm64 + x86_64) native module for OldUnreal's macOS app of that engine: each architecture on its own
# (the SDK headers choose SSE or not by __APPLE_ARM64__), -DMACOSX=1 -D__STATIC_LINK=1 (both apps are statically linked, so a
# module's classes must have the executable's layout; src/native/common/MacStaticModule.h registers them), symbols of the
# engine resolved at load from the executable (-undefined dynamic_lookup), joined with lipo. .c sources are compiled as C,
# .mm as Objective-C++, .S as assembly (with the preprocessor). Only the natives (_int*, which MacStaticModule.h finds with dlsym) are exported, plus MAC_EXPORTS
# (more -Wl,-exported_symbol,<pattern>): the app exports the same C++ names (XOpenGLDrvEX has XOpenGLDrv's), and dyld would
# otherwise merge every weak one (inline constructors, StaticClass, vtables) with the executable's copy, so the module's
# objects would run the engine's code. MAC_ARCHS overrides the architectures ("arm64" for a quick build); MAC_MIN the minimum macOS (11.0).
# The flags are the SDK's own CMake ones for APPLE (third_party/oldunreal-469e/sdk/CMakeLists.txt, 227k's likewise).
set -euo pipefail
mac_repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"

mac_module() {
  local engine="$1" out="$2"; shift 2
  local flags=() srcs=() seen=0
  for a in "$@"; do
    if [[ $seen == 0 && "$a" == -- ]]; then seen=1; continue; fi
    if [[ $seen == 0 ]]; then flags+=("$a"); else srcs+=("$a"); fi
  done
  [[ $(uname) == Darwin ]] || { echo "mac_module runs on macOS" >&2; return 2; }
  local sdk
  case "$engine" in
    469) sdk="$mac_repo/third_party/oldunreal-469e/sdk" ;;
    227) sdk="$mac_repo/third_party/oldunreal-227k/sdk" ;;
    *) echo "engine 469 or 227" >&2; return 2 ;;
  esac
  local name; name="$(basename "$out" .dylib)"
  local tmp; tmp="$(mktemp -d)"; local slices=()
  for arch in ${MAC_ARCHS:-arm64 x86_64}; do
    local ad=()
    if [[ $arch == arm64 ]]; then ad=(-D__APPLE_ARM64__=1 '-DENGINE_ARCHITECTURE="arm64"')
      [[ $engine == 227 ]] && ad+=(-DUSES_SSE_INTRINSICS=0)   # (227's headers test it; only UnX86.h, for x86, defines it)
    else ad=(-msse -msse2 '-DENGINE_ARCHITECTURE="amd64"'); fi
    local base=(-arch "$arch" -mmacosx-version-min="${MAC_MIN:-11.0}" -fPIC -O2 -fsigned-char -fno-strict-aliasing -w
                -ffile-prefix-map="$mac_repo/="   # (__FILE__ in the SDK's checks: no path of the building Mac in the module)
                -DMACOSX=1 -D__STATIC_LINK=1 "${ad[@]}" -DUNICODE=1 -D_UNICODE=1 -D_REENTRANT=1 -DHAVE_PRAGMA_PACK=1
                -DRELEASE -D_RELEASE -DNDEBUG -DMOD_BUILD=1 -I"$sdk/Core/Inc" -I"$sdk/Engine/Inc" -I"$mac_repo/src/native/common")
    local objs=() pids=() i=0
    for s in "${srcs[@]}"; do
      local o="$tmp/$arch-$i-$(basename "${s%.*}").o"; i=$((i+1)); objs+=("$o")
      case "$s" in
        *.c)  clang   "${base[@]}" "${flags[@]}" -std=gnu11 -x c -c "$s" -o "$o" & ;;
        *.S)  clang   "${base[@]}" "${flags[@]}" -c "$s" -o "$o" & ;;
        *.mm) clang++ "${base[@]}" "${flags[@]}" -std=gnu++17 -x objective-c++ -c "$s" -o "$o" & ;;
        *)    clang++ "${base[@]}" -std=gnu++17 "${flags[@]}" -c "$s" -o "$o" & ;;
      esac
      pids+=($!)
    done
    for p in "${pids[@]}"; do wait "$p"; done
    clang++ -arch "$arch" -mmacosx-version-min="${MAC_MIN:-11.0}" -dynamiclib "${objs[@]}" -o "$tmp/$name.$arch.dylib" \
      -undefined dynamic_lookup -install_name "@rpath/$name.dylib" -Wl,-exported_symbol,'_int*' ${MAC_EXPORTS:-} ${MAC_LDFLAGS:-}
    slices+=("$tmp/$name.$arch.dylib")
  done
  mkdir -p "$(dirname "$out")"
  lipo -create "${slices[@]}" -output "$out"
  rm -rf "$tmp"
  echo "built $out ($(lipo -archs "$out"))"
}

# mac_sdl2_include: prints an include folder holding SDL2/SDL.h: the headers of SDL 2.30.1, the version 469e's app bundles
# (libSDL2-2.0.0.dylib), from the release tarball pinned as in scripts/build-ios-deps.sh, kept in build/macos-deps.
mac_sdl2_include() {
  local d="$mac_repo/build/macos-deps" v=2.30.1
  local sum=01215ffbc8cfc4ad165ba7573750f15ddda1f971d5a66e9dcaffd37c587f473a
  if [[ ! -f "$d/sdl2inc/SDL2/SDL.h" ]]; then
    mkdir -p "$d"
    [[ -f "$d/SDL2-$v.tar.gz" ]] || curl -sSL -o "$d/SDL2-$v.tar.gz" "https://github.com/libsdl-org/SDL/releases/download/release-$v/SDL2-$v.tar.gz"
    echo "$sum  $d/SDL2-$v.tar.gz" | shasum -a 256 -c --status || { echo "SDL2-$v.tar.gz: wrong SHA-256" >&2; return 1; }
    tar xzf "$d/SDL2-$v.tar.gz" -C "$d"; mkdir -p "$d/sdl2inc"; ln -sfn "../SDL2-$v/include" "$d/sdl2inc/SDL2"
  fi
  echo "$d/sdl2inc"
}
