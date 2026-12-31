#!/usr/bin/env bash
# Build the port's native modules against the OldUnreal 469e SDK headers: UTPad (the gamepad natives).
#   scripts/build-native.sh                        -> build/ut/native/linux-amd64/UTPad.so
#   PLATFORM=linux-arm64 scripts/build-native.sh   -> build/ut/native/linux-arm64/UTPad.so
#   PLATFORM=macos scripts/build-native.sh         -> build/macos/ut/UTPad.dylib (universal; on a Mac, or from Linux through
#     scripts/macos/remote.sh on MAC_HOST; for OldUnreal's statically linked 469e app, docs/MACOS.md)
#   PLATFORM=windows-x86 scripts/build-native.sh   -> build/ut/native/windows-x86/UTPad.dll (469e's Windows build is 32-bit;
#     clang-cl + lld-link + the xwin CRT/SDK as scripts/build-layout.sh; the pad through NabCompat's GamepadWin.cpp)
# Built with clang + lld against the release sysroots (build/sysroot-release-linux-*: Ubuntu 20.04 glibc, scripts/fetch-deps.sh),
# so the modules load wherever the engine does; SYSROOT overrides. libstdc++ and libgcc are linked in, as in 469e's own modules.
set -euo pipefail
GAME_FOLDER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
repo="$GAME_FOLDER"; [[ "$(basename "$(dirname "$GAME_FOLDER")")" == games && -f "$GAME_FOLDER/../../tools/uepkg.py" ]] && repo="$(cd "$GAME_FOLDER/../.." && pwd)"
sdk="$repo/third_party/oldunreal-469e/sdk"; platform="${PLATFORM:-linux-amd64}"
src="$GAME_FOLDER/src/native/UTPad"; pad="$repo/src/native/NabCompat"; [[ -d "$pad" ]] || pad="$GAME_FOLDER/src/native/NabCompat"
out="$repo/build/ut/native/$platform"; mkdir -p "$out"
common=(-std=gnu++17 -D__UNIX__=1 -fPIC -O2 -ffile-prefix-map="$repo/=" -fsigned-char -fno-strict-aliasing -Wno-inline-new-delete -DMOD_BUILD=1 -DUNICODE=1 -D_UNICODE=1 -D_REENTRANT=1
        -DHAVE_PRAGMA_PACK=1 -DRELEASE -D_RELEASE -DNDEBUG -I"$sdk/Core/Inc" -I"$sdk/Engine/Inc" -I"$src" -I"$pad" -I"$repo/src/native/common")
lld="$repo/build/tools/lld"; [[ -x "$lld/ld.lld" ]] || lld=""
if [[ "$platform" == macos ]]; then
  [[ $(uname) == Darwin ]] || exec "$repo/scripts/macos/remote.sh" scripts/build-native.sh
  source "$repo/scripts/macos/module.sh"
  mac_module 469 "$repo/build/macos/ut/UTPad.dylib" -I"$src" -I"$pad" -I"$(mac_sdl2_include)" -- "$src/UTPadNatives.cpp" "$pad/GamepadSDL.cpp"
  exit 0
fi
if [[ "$platform" == windows-x86 ]]; then
  command -v clang-cl >/dev/null || export PATH="$repo/build/tools/clang-cl-bin:$PATH"
  xw="${XWIN_DIR:-$repo/build/tools/xwin-splat}"; lldw="$repo/build/tools/lld"; obj="$out/obj"; rm -rf "$obj"; mkdir -p "$obj"
  inc="$repo/build/sdk-win32"; python3 -I "$repo/tools/win32_sdk_headers.py" "$sdk" "$inc" >/dev/null
  cl=(clang-cl --target=i686-pc-windows-msvc /c /TP /std:c++17 -fms-compatibility-version=19.30 /O2 "/clang:-ffile-prefix-map=$repo/=" /Zc:wchar_t- /Zp4 /arch:SSE2 /GR- /EHsc /MT -w
      -ffp-contract=off -fsigned-char /DWIN32 /D_WINDOWS /D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH /DUNICODE /D_UNICODE /DHAVE_PRAGMA_PACK=1 /DRELEASE /D_RELEASE /DNDEBUG /DMOD_BUILD=1
      /DWINDOWS_IGNORE_PACKING_MISMATCH=1 /D__XNAMATHVECTOR_INL__=1 /DThisPackage=UTPad /DNO_APP_MALLOC /D_ALLOW_KEYWORD_MACROS
      /imsvc "$xw/crt/include" /imsvc "$xw/sdk/include/ucrt" /imsvc "$xw/sdk/include/um" /imsvc "$xw/sdk/include/shared"
      /I"$inc/Core/Inc" /I"$inc/Engine/Inc" /I"$src" /I"$pad" /I"$repo/src/native/common")
  "${cl[@]}" "/Fo$obj/UTPadNatives.obj" "$src/UTPadNatives.cpp"
  "${cl[@]}" "/Fo$obj/GamepadWin.obj" "$pad/GamepadWin.cpp"
  "${cl[@]}" "/Fo$obj/zz_core_inline_statics.obj" "$repo/tools/winstubs/core_inline_statics.cpp"
  "$lldw/lld-link" /dll /nologo /machine:x86 /LARGEADDRESSAWARE "/out:$out/UTPad.dll" /libpath:"$xw/crt/lib/x86" /libpath:"$xw/sdk/lib/ucrt/x86" \
    /libpath:"$xw/sdk/lib/um/x86" "$obj"/*.obj "$sdk/Core/Lib/Core.lib" "$sdk/Engine/Lib/Engine.lib" user32.lib kernel32.lib winmm.lib dinput8.lib dxguid.lib ole32.lib
  rm -rf "$obj" "$out/UTPad.lib" "$out/UTPad.exp"; echo "built $out/UTPad.dll"; exit 0
fi
case "$platform" in
  linux-amd64) triple=x86_64-linux-gnu; sr="${SYSROOT:-$repo/build/sysroot-release-linux-amd64}"; core="$repo/third_party/oldunreal-469e/patch-linux-amd64/System64/Core.so"
               arch=(-msse -msse2 -D__LINUX_X86__=1 -DENGINE_ARCHITECTURE='"amd64"' -DUSES_SSE_INTRINSICS=1) ;;
  linux-arm64) triple=aarch64-linux-gnu; sr="${SYSROOT:-$repo/build/sysroot-release-linux-arm64}"; core="$repo/third_party/oldunreal-469e/patch-linux-arm64/SystemARM64/Core.so"
               arch=(-D__LINUX_ARM__=1 -DENGINE_ARCHITECTURE='"arm64"' -DUSES_SSE_INTRINSICS=0) ;;
  *) echo "unknown PLATFORM $platform" >&2; exit 2 ;;
esac
[[ -d "$sr" ]] || { echo "no sysroot at $sr (scripts/fetch-deps.sh, or set SYSROOT)" >&2; exit 2; }
gcc="$(ls -d "$sr"/usr/lib/gcc/$triple/* | sort -V | tail -1)"
tc=(--target=$triple --sysroot="$sr" --gcc-install-dir="$gcc")
clang++ "${tc[@]}" -std=gnu++11 -fPIC -O2 -ffile-prefix-map="$repo/=" -c -I"$sr/usr/include/SDL2" -I"$pad" "$pad/GamepadSDL.cpp" -o "$out/GamepadSDL.o"
clang++ "${tc[@]}" "${arch[@]}" "${common[@]}" -shared -pipe -fuse-ld=lld ${lld:+--ld-path="$lld/ld.lld"} -static-libstdc++ -static-libgcc \
  "$src/UTPadNatives.cpp" "$out/GamepadSDL.o" -o "$out/UTPad.so" -Wl,--no-undefined "$core" "$(dirname "$core")/Engine.so" "$sr/usr/lib/$triple/libSDL2-2.0.so" -ldl -Wl,-rpath,'$ORIGIN'
rm -f "$out/GamepadSDL.o"
echo "built $out/UTPad.so"
