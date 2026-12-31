#!/usr/bin/env bash
# Build NAB RePumped's patched XOpenGLDrv (tools/patch_xopengl.py) from a copy of the OldUnreal 469e SDK sources.
#   scripts/build-xopengl.sh                       -> build/native/linux-amd64/XOpenGLDrv.so   (scripts/setup-runtime.sh installs it)
#   PLATFORM=linux-arm64 scripts/build-xopengl.sh  -> build/native/linux-arm64/XOpenGLDrv.so   (cross: clang + lld + sysroot)
#   SYSROOT=<dir> / NAB_STATIC_CXX=1: as in scripts/build-native.sh (release builds)
#   PLATFORM=windows-x86 scripts/build-xopengl.sh  -> build/native/windows-x86/XOpenGLDrv.dll   (clang-cl + lld-link + the xwin MSVC CRT/SDK, see NabCompat's CMake notes)
#   LIGHT_SETS=1 ...  -> build/native/<platform>-lightsets/XOpenGLDrv.*: DS9 The Fallen's variant (patch_xopengl.py --light-sets: each
#                     surface and mesh with its own few lights, mesh materials on 469)
#   EX=1 ...          -> build/xopenglex/469/<platform>/XOpenGLDrvEX.*: the fork (scripts/build-xopenglex.sh; the light-sets variant
#                     and tools/patch_xopenglex.py, with src/native/XOpenGLDrvEX)
#   EX=1 PLATFORM=macos ...  -> build/macos/xopenglex/469/XOpenGLDrvEX.dylib (universal) for OldUnreal's static macOS app, on a Mac
#                     or from Linux through scripts/macos/remote.sh (docs/MACOS.md); only the fork: the app has XOpenGLDrv built in
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
sdk="$repo/third_party/oldunreal-469e/sdk"; platform="${PLATFORM:-linux-amd64}"
v=""; sets=(); [[ "${LIGHT_SETS:-0}" == 1 ]] && { v=-lightsets; sets=(--light-sets); }
src="$repo/build/xopengl-src-$platform$v"; out="$repo/build/native/$platform$v"; obj="$repo/build/xopengl-obj-$platform$v"; name=XOpenGLDrv; exinc=(); exlink=()
if [[ "${EX:-0}" == 1 ]]; then
  name=XOpenGLDrvEX; sets=(--light-sets); src="$repo/build/xopenglex/469/src-$platform"; out="$repo/build/xopenglex/469/$platform"; obj="$out/obj"
  # -Bsymbolic: the fork has XOpenGLDrv's symbol names; with both libraries in one process each must call its own
  exinc=("$repo/src/native/XOpenGLDrvEX"); exlink=(-Wl,-Bsymbolic)
fi
if [[ "$platform" == macos ]]; then
  [[ "${EX:-0}" == 1 ]] || { echo "on macOS only the fork (EX=1): 469e's app has XOpenGLDrv built in" >&2; exit 2; }
  [[ $(uname) == Darwin ]] || exec env MAC_ENV="EX=1" "$repo/scripts/macos/remote.sh" scripts/build-xopengl.sh
  src="$repo/build/macos/xopenglex/469/src"; out="$repo/build/macos/xopenglex/469"; sets+=(--apple)
fi
rm -rf "$src" "$obj"; mkdir -p "$out" "$obj"; cp -r "$sdk/XOpenGLDrv" "$src"
python3 -I "$repo/tools/patch_xopengl.py" "${sets[@]}" "$src"
[[ "$name" == XOpenGLDrv ]] || python3 -I "$repo/tools/patch_xopenglex.py" 469 "$src"
if [[ "$platform" == macos ]]; then
  source "$repo/scripts/macos/module.sh"
  # (the Linux flags but -DOLDUNREAL_TEXTURE_COMPRESSION as OldUnreal's own macOS build: its compressor is linked into the app)
  mac_module 469 "$out/$name.dylib" -std=gnu++14 -DSDLBUILD=1 -DSDL2BUILD=1 -DSDL3BUILD=0 -DUTGLR_UT_BUILD -DUTGLR_USES_ALPHABLEND=1 \
    -DOLDUNREAL_TEXTURE_COMPRESSION=1 -DGPackage=LocalPackageName$name -I"$src/Inc" -I"$src/Src" "${exinc[@]/#/-I}" -I"$sdk/Render/Inc" \
    -I"$sdk/External/glm" -I"$sdk/External" -I"$(mac_sdl2_include)" -- "$src"/Src/*.cpp "$repo/src/native/XOpenGLDrvEX/EXMacModule.cpp"
  rm -rf "$obj"; exit 0
fi
if [[ "$platform" == windows-x86 ]]; then
  xw="${XWIN_DIR:-$repo/build/tools/xwin-splat}"; lld="$repo/build/tools/lld"
  # Headers without alignas on FVector/FPlane/FCoords, so they are passed by value as the MSVC-built engine does (see the tool);
  # /GR: XOpenGL's shader classes use dynamic_cast (OldUnreal's own build has RTTI too)
  inc="$repo/build/sdk-win32"; python3 -I "$repo/tools/win32_sdk_headers.py" "$sdk" "$inc" >/dev/null
  # -msse2 beside /arch:SSE2: clang 18's /arch:SSE2 (cpu pentium4) leaves SSE2 out of the functions' features, and 469e's appRound(DOUBLE)
  # (_mm_cvtsd_si32) then fails to compile; LLVM 21 has SSE2 there already
  cl=(clang-cl --target=i686-pc-windows-msvc /c /TP /std:c++14 -fms-compatibility-version=19.30 /O2 "/clang:-ffile-prefix-map=$repo/=" /Zc:wchar_t- /Zp4 /arch:SSE2 -msse2 /GR /EHsc /MT -w
      /DWIN32 /D_WINDOWS /D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH /DUNICODE /D_UNICODE /DHAVE_PRAGMA_PACK=1 /DRELEASE /D_RELEASE /DNDEBUG /DUTGLR_UT_BUILD /DUTGLR_USES_ALPHABLEND=1
      /DOLDUNREAL_TEXTURE_COMPRESSION=0 /DWINDOWS_IGNORE_PACKING_MISMATCH=1 /D__XNAMATHVECTOR_INL__=1 /DThisPackage=$name
      '/DXOPENGLDRV_API=__declspec(dllexport)' /imsvc "$xw/crt/include" /imsvc "$xw/sdk/include/ucrt" /imsvc "$xw/sdk/include/um" /imsvc "$xw/sdk/include/shared"
      /I"$src/Inc" /I"$src/Src" /I"$repo/src/native/common" "${exinc[@]/#//I}" /I"$inc/Core/Inc" /I"$inc/Engine/Inc" /I"$inc/Render/Inc" /I"$sdk/External/glm" /I"$sdk/External")
  pids=(); for f in "$src"/Src/*.cpp; do
    "${cl[@]}" "/Fo$obj/$(basename "$f" .cpp).obj" "$f" & pids+=($!)
    [[ ${#pids[@]} -ge $(nproc) ]] && { wait "${pids[0]}"; pids=("${pids[@]:1}"); }
  done; for p in "${pids[@]}"; do wait "$p"; done
  "${cl[@]}" "/Fo$obj/zz_core_inline_statics.obj" "$repo/tools/winstubs/core_inline_statics.cpp"   # see the file: clang-cl/MSVC import mismatch
  "$lld/lld-link" /dll /nologo /machine:x86 /LARGEADDRESSAWARE "/map:$obj/$name.map" "/out:$out/$name.dll" /libpath:"$xw/crt/lib/x86" /libpath:"$xw/sdk/lib/ucrt/x86" /libpath:"$xw/sdk/lib/um/x86" \
    "$obj"/*.obj "$sdk/Core/Lib/Core.lib" "$sdk/Engine/Lib/Engine.lib" "$sdk/Render/Lib/Render.lib" winmm.lib opengl32.lib user32.lib gdi32.lib kernel32.lib
  rm -f "$out/$name.lib" "$out/$name.exp"; echo "built $out/$name.dll"; exit 0
fi
common=(-std=gnu++14 -fPIC -O2 -ffile-prefix-map="$repo/=" -fsigned-char -fno-strict-aliasing -w -DUNICODE=1 -D_UNICODE=1 -D_REENTRANT=1 -DHAVE_PRAGMA_PACK=1 -DRELEASE -D_RELEASE -DNDEBUG
        -DSDLBUILD=1 -DSDL2BUILD=1 -DSDL3BUILD=0 -DUTGLR_UT_BUILD -DUTGLR_USES_ALPHABLEND=1 -DOLDUNREAL_TEXTURE_COMPRESSION=1 -DGPackage=LocalPackageName$name -I"$src/Inc" -I"$src/Src" -I"$repo/src/native/common" "${exinc[@]/#/-I}" -I"$sdk/Core/Inc" -I"$sdk/Engine/Inc" -I"$sdk/Render/Inc" -I"$sdk/External/glm" -I"$sdk/External")
case "$platform" in
  linux-amd64) sysdir="$repo/third_party/oldunreal-469e/patch-linux-amd64/System64"
    arch=(-msse -msse2 -D__LINUX_X86__=1 '-DENGINE_ARCHITECTURE="amd64"')
    if [[ -n "${SYSROOT:-}" ]]; then        # against a sysroot (release builds: old glibc), clang + lld
      sr="$SYSROOT"; lld="$repo/build/tools/lld"; CXX="${CXX:-clang++}"; gcc="$(ls -d "$sr"/usr/lib/gcc/x86_64-linux-gnu/* | sort -V | tail -1)"
      arch=(--target=x86_64-linux-gnu --sysroot="$sr" --gcc-install-dir="$gcc" "${arch[@]}")
      sdlc=(-I"$sr/usr/include/SDL2"); sdll=("$sr/usr/lib/x86_64-linux-gnu/libSDL2-2.0.so"); link=(-fuse-ld=lld --ld-path="$lld/ld.lld")
    else CXX="${CXX:-g++}"; sdlc=($(pkg-config --cflags sdl2)); link=(); sdll=($(pkg-config --libs sdl2)); fi ;;
  linux-arm64) sr="${SYSROOT:-$repo/build/sysroot-arm64}"; lld="$repo/build/tools/lld"; CXX="${CXX:-clang++}"
    sysdir="$repo/third_party/oldunreal-469e/patch-linux-arm64/SystemARM64"; gcc="$(ls -d "$sr"/usr/lib/gcc/aarch64-linux-gnu/* | sort -V | tail -1)"
    arch=(--target=aarch64-linux-gnu --sysroot="$sr" --gcc-install-dir="$gcc" -D__LINUX_ARM__=1 '-DENGINE_ARCHITECTURE="arm64"')
    sdlc=(-I"$sr/usr/include/SDL2"); sdll=("$sr/usr/lib/aarch64-linux-gnu/libSDL2-2.0.so"); link=(-fuse-ld=lld --ld-path="$lld/ld.lld") ;;
  *) echo "unknown PLATFORM $platform" >&2; exit 2 ;;
esac
# NAB_STATIC_CXX=1: libstdc++ and libgcc linked in, as in 469e's own XOpenGLDrv.so
[[ "${NAB_STATIC_CXX:-0}" == 1 ]] && link+=(-static-libstdc++ -static-libgcc)
pids=(); for f in "$src"/Src/*.cpp; do
  "$CXX" "${arch[@]}" "${common[@]}" "${sdlc[@]}" -c "$f" -o "$obj/$(basename "$f" .cpp).o" & pids+=($!)
  [[ ${#pids[@]} -ge $(nproc) ]] && { wait "${pids[0]}"; pids=("${pids[@]:1}"); }
done; for p in "${pids[@]}"; do wait "$p"; done
"$CXX" "${arch[@]}" -shared "${link[@]}" "${exlink[@]}" "$obj"/*.o -o "$out/$name.so" -Wl,--no-undefined "$sysdir/Core.so" "$sysdir/Engine.so" "$sysdir/Render.so" "${sdll[@]}" -ldl -lpthread -Wl,-rpath,'$ORIGIN'
echo "built $out/$name.so"
