#!/usr/bin/env bash
# Build SoftDrv, the ported Unreal software renderer, for an OldUnreal UT 469 engine or (ENGINE=227) an OldUnreal Unreal 227 engine.
#
#   OLDUNREAL_SDK=<sdk> ENGINE_DIR=<engine binaries> ./build.sh [platform]              -> out/<platform>/SoftDrv.so | SoftDrv.dll
#   ENGINE=227 OLDUNREAL_SDK=<227 sdk> ENGINE_DIR=<engine binaries> ./build.sh [platform] -> out/227/<platform>/SoftDrv.so
#
# platform: linux-amd64 (default) | linux-arm64 | linux-x86 (32-bit; built and tested for 227's x86 engine) |
#           windows-x86 (469 only: 227 for Windows ships the original SoftDrv.dll)
# OLDUNREAL_SDK  the OldUnreal SDK of the engine: 469 (github.com/OldUnreal/UnrealTournamentPatches, the SDK release: Core/Inc,
#                Engine/Inc, Render/Inc, and for Windows the import libraries Core/Lib/Core.lib, Engine/Lib/Engine.lib,
#                Render/Lib/Render.lib), or 227 (github.com/OldUnreal/Unreal-testing, OldUnreal-UnrealPatch227k-SDK-Linux)
# ENGINE         469 (default: src/SoftDrv) or 227 (src/SoftDrv227 with the drawing code of src/SoftDrv)
# ENGINE_DIR     Linux: the engine's binary folder holding Core.so and Engine.so (System64, SystemARM64; System for x86), linked against
#
# Linux options:
#   CXX=<compiler>          default g++ for a native build; clang++ when SYSROOT is set
#   SYSROOT=<dir>           build against a sysroot (cross-compiling for ARM64 from x86-64, or an old-glibc sysroot for a module
#                           that loads wherever the engine does); uses clang++ --target and lld (LLD_DIR: folder of ld.lld)
#   STATIC_CXX=1            link libstdc++ and libgcc in, as OldUnreal's own modules do
#   With a sysroot, src/common/NabGlibcCompat.h is force-included so that pow binds to its old glibc version.
# Windows (cross from Linux): clang-cl and lld-link (LLD_DIR) with the MSVC CRT and Windows SDK unpacked by xwin
#   (github.com/Jake-Shadle/xwin: `xwin splat --output <dir>`), XWIN_DIR=<dir>. 32-bit, static CRT (/MT), as the engine's DLLs.
#   The SDK headers are copied with tools/win32_sdk_headers.py first (see that file: clang-cl would otherwise pass FPlane by
#   pointer where the MSVC-built engine passes it by value).
#
# Install: copy the module next to the engine's binaries and select SoftDrv.SoftwareRenderDevice (GameRenderDevice and
# WindowedRenderDevice in [Engine.Engine]). On Linux start the engine with -NoForceSDLDrv, or its launcher replaces
# SoftDrv with OpenGLDrv; the ini must then name SDLDrv.SDLClient as ViewportManager itself.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
platform="${1:-linux-amd64}"
sdk="${OLDUNREAL_SDK:?set OLDUNREAL_SDK to the OldUnreal SDK (469, or 227 with ENGINE=227)}"
ver="${ENGINE:-469}"   # (engine is ENGINE_DIR below)
src="$here/src/SoftDrv"; out="$here/out/$platform"; srcs=("$src"/*.cpp)
lld="${LLD_DIR:-}"
grep -q "define ENGINE_VERSION $ver\b" "$sdk/Core/Inc/UnObjVer.h" || { echo "$sdk is not the $ver SDK (ENGINE=469|227)" >&2; exit 2; }
if [[ "$ver" == 227 ]]; then
  [[ "$platform" == windows-x86 ]] && { echo "ENGINE=227: Linux only (227 for Windows ships the original SoftDrv.dll)" >&2; exit 2; }
  # the 227 glue and the engine-independent drawing code (everything of src/SoftDrv but its 469 glue SoftDrv.cpp)
  out="$here/out/227/$platform"; srcs=("$here"/src/SoftDrv227/*.cpp)
  for f in "$src"/Soft*.cpp; do [[ "$(basename "$f")" == SoftDrv.cpp ]] || srcs+=("$f"); done
fi
mkdir -p "$out"

if [[ "$platform" == windows-x86 ]]; then
  xw="${XWIN_DIR:?set XWIN_DIR to the xwin splat output (MSVC CRT + Windows SDK)}"
  obj="$here/out/obj-$platform"; inc="$here/out/sdk-win32"; rm -rf "$obj"; mkdir -p "$obj"
  python3 -I "$here/tools/win32_sdk_headers.py" "$sdk" "$inc" >/dev/null
  # NO_APP_MALLOC, as OldUnreal's own STL-using devices: otherwise the files that include Core.h get inline operator new/delete
  # on the engine's allocator and the engine-independent files the C runtime's, and merged STL code frees on the wrong heap.
  cl=(clang-cl --target=i686-pc-windows-msvc /c /TP /std:c++14 -fms-compatibility-version=19.30 /O2 "/clang:-ffile-prefix-map=$here/=" "/clang:-ffile-prefix-map=$sdk/=" /Zc:wchar_t- /Zp4 /arch:SSE2 /GR- /EHsc
      /MT -w -ffp-contract=off /DWIN32 /D_WINDOWS /DUNICODE /D_UNICODE /DHAVE_PRAGMA_PACK=1 /DRELEASE /D_RELEASE /DNDEBUG /DMOD_BUILD=1
      /DWINDOWS_IGNORE_PACKING_MISMATCH=1 /D__XNAMATHVECTOR_INL__=1 /DThisPackage=SoftDrv '/DSOFTDRV_API=__declspec(dllexport)' /DNO_APP_MALLOC
      /imsvc "$xw/crt/include" /imsvc "$xw/sdk/include/ucrt" /imsvc "$xw/sdk/include/um" /imsvc "$xw/sdk/include/shared"
      /I"$inc/Core/Inc" /I"$inc/Engine/Inc" /I"$inc/Render/Inc")
  pids=(); for f in "$src"/*.cpp "$here/tools/winstubs/core_inline_statics.cpp"; do
    "${cl[@]}" "/Fo$obj/$(basename "$f" .cpp).obj" "$f" & pids+=($!)
    [[ ${#pids[@]} -ge $(nproc) ]] && { wait "${pids[0]}"; pids=("${pids[@]:1}"); }
  done; for p in "${pids[@]}"; do wait "$p"; done
  "${lld:+$lld/}lld-link" /dll /nologo /machine:x86 /LARGEADDRESSAWARE "/map:$obj/SoftDrv.map" "/out:$out/SoftDrv.dll" \
    /libpath:"$xw/crt/lib/x86" /libpath:"$xw/sdk/lib/ucrt/x86" /libpath:"$xw/sdk/lib/um/x86" "$obj"/*.obj \
    "$sdk/Core/Lib/Core.lib" "$sdk/Engine/Lib/Engine.lib" "$sdk/Render/Lib/Render.lib" user32.lib kernel32.lib
  rm -f "$out/SoftDrv.lib" "$out/SoftDrv.exp"; echo "built $out/SoftDrv.dll"; exit 0
fi

engine="${ENGINE_DIR:?set ENGINE_DIR to the engine binary folder (Core.so, Engine.so)}"
common=(-fPIC -O2 -ffile-prefix-map="$here/=" -ffile-prefix-map="$sdk/=" -fsigned-char -fno-strict-aliasing -ffp-contract=off -w -DUNICODE=1 -D_UNICODE=1 -D_REENTRANT=1
        -DHAVE_PRAGMA_PACK=1 -DRELEASE -D_RELEASE -DNDEBUG -DGPackage=LocalPackageNameSoftDrv -I"$sdk/Core/Inc" -I"$sdk/Engine/Inc" -I"$sdk/Render/Inc")
if [[ "$ver" == 227 ]]; then common=(-std=gnu++17 -D__UNIX__=1 "${common[@]}"); else common=(-std=gnu++14 -DMOD_BUILD=1 "${common[@]}"); fi
case "$platform" in
  linux-amd64) arch=(-msse -msse2 -D__LINUX_X86__=1 -DENGINE_ARCHITECTURE='"amd64"'); triple=x86_64-linux-gnu ;;
  linux-arm64) arch=(-D__LINUX_ARM__=1 -DENGINE_ARCHITECTURE='"arm64"'); triple=aarch64-linux-gnu ;;
  linux-x86)   arch=(-msse -msse2 -mfpmath=sse -D__LINUX_X86__=1 -DENGINE_ARCHITECTURE='"x86"'); triple=i686-linux-gnu
               [[ -n "${SYSROOT:-}" ]] || arch=(-m32 "${arch[@]}") ;;
  *) echo "unknown platform $platform (linux-amd64, linux-arm64, linux-x86, windows-x86)" >&2; exit 2 ;;
esac
# 227's headers want USES_SSE_INTRINSICS (its CMake: 1 on x86, 0 on ARM)
[[ "$ver" == 227 ]] && { [[ "$platform" == linux-arm64 ]] && arch+=(-DUSES_SSE_INTRINSICS=0) || arch+=(-DUSES_SSE_INTRINSICS=1); }
link=()
if [[ -n "${SYSROOT:-}" ]]; then
  CXX="${CXX:-clang++}"; gcc="$(ls -d "$SYSROOT"/usr/lib/gcc/$triple/* | sort -V | tail -1)"
  arch=(--target=$triple --sysroot="$SYSROOT" --gcc-install-dir="$gcc" "${arch[@]}" -include "$here/src/common/NabGlibcCompat.h")
  link=(-fuse-ld=lld ${lld:+--ld-path="$lld/ld.lld"})
else
  CXX="${CXX:-g++}"
fi
[[ "${STATIC_CXX:-0}" == 1 ]] && link+=(-static-libstdc++ -static-libgcc)
"$CXX" "${arch[@]}" "${common[@]}" -shared -pipe "${link[@]}" "${srcs[@]}" -o "$out/SoftDrv.so" \
  -Wl,--no-undefined "$engine/Core.so" "$engine/Engine.so" -ldl -Wl,-rpath,'$ORIGIN'
echo "built $out/SoftDrv.so"
