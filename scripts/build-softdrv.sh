#!/usr/bin/env bash
# Build NabSoftDrv (the interim software RenderDevice) against the OldUnreal 469e SDK headers.
#   scripts/build-softdrv.sh                       -> build/native/linux-amd64/NabSoftDrv.so   (PKG=NabGpuDrv builds the GPU command-stream device, PKG=SoftDrv the port of the original software renderer)
#   PLATFORM=linux-arm64 scripts/build-softdrv.sh  -> build/native/linux-arm64/NabSoftDrv.so (clang + lld + arm64 sysroot)
#   PKG=SoftDrv PLATFORM=windows-x86 scripts/build-softdrv.sh -> build/native/windows-x86/SoftDrv.dll (clang-cl + lld-link + the xwin
#                                                    MSVC CRT/SDK, as scripts/build-xopengl.sh; the port only: the others are Android's)
#   PKG=SoftDrv227 [PLATFORM=linux-amd64|linux-arm64|linux-x86] scripts/build-softdrv.sh -> build/softdrv227/<platform>/SoftDrv.so: the software
#                                                    renderer for Unreal 227 (src/native/SoftDrv227 + the drawing code of src/native/SoftDrv),
#                                                    against the OldUnreal 227k SDK and engine (third_party/oldunreal-227k); ARM64 (also
#                                                    the Android app's engine) uses the old-glibc sysroot build/sysroot-release-linux-arm64
#                                                    and links libstdc++ in, as NabGpuDrv's 227 build does
#   SYSROOT=<dir> NAB_STATIC_CXX=1: release builds (old glibc, libstdc++/libgcc linked in), as in scripts/build-native.sh
# Use:  GameRenderDevice=NabSoftDrv.NabSoftRenderDevice in the ini (drive-client.sh: NAB_RENDERDEV=NabSoftDrv.NabSoftRenderDevice);
#       the ported renderer is SoftDrv.SoftwareRenderDevice.
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
sdk="$repo/third_party/oldunreal-469e/sdk"; platform="${PLATFORM:-linux-amd64}"
pkg="${PKG:-NabSoftDrv}"; src="$repo/src/native/$pkg"; out="$repo/build/native/$platform"
if [[ "$pkg" == SoftDrv227 ]]; then
  # Unreal 227: the 227 glue and the engine-independent drawing code (everything of src/native/SoftDrv but its 469 glue SoftDrv.cpp).
  tp="$repo/third_party/oldunreal-227k"; sdk="$tp/sdk"; out="$repo/build/softdrv227/$platform"; mkdir -p "$out"
  grep -q 'define ENGINE_VERSION 227\b' "$sdk/Core/Inc/UnObjVer.h" || { echo "$sdk is not the 227 SDK (scripts/fetch-deps.sh)" >&2; exit 2; }
  srcs=("$src"/*.cpp); for f in "$repo"/src/native/SoftDrv/Soft*.cpp; do [[ "$(basename "$f")" == SoftDrv.cpp ]] || srcs+=("$f"); done
  common=(-std=gnu++17 -D__UNIX__=1 -fPIC -O2 -ffile-prefix-map="$repo/=" -fsigned-char -fno-strict-aliasing -ffp-contract=off -w -DUNICODE=1 -D_UNICODE=1 -D_REENTRANT=1
          -DHAVE_PRAGMA_PACK=1 -DRELEASE -D_RELEASE -DNDEBUG -DGPackage=LocalPackageNameSoftDrv -I"$sdk/Core/Inc" -I"$sdk/Engine/Inc" -I"$sdk/Render/Inc")
  lld="$repo/build/tools/lld"; link=(-static-libstdc++ -static-libgcc)
  case "$platform" in
    linux-amd64)
      sysdir="$tp/patch-linux/System64"; CXX="${CXX:-g++}"; arch=(-msse -msse2 -D__LINUX_X86__=1 -DENGINE_ARCHITECTURE='"amd64"' -DUSES_SSE_INTRINSICS=1)
      if [[ -n "${SYSROOT:-}" ]]; then
        CXX=clang++; gcc="$(ls -d "$SYSROOT"/usr/lib/gcc/x86_64-linux-gnu/* | sort -V | tail -1)"
        arch=(--target=x86_64-linux-gnu --sysroot="$SYSROOT" --gcc-install-dir="$gcc" "${arch[@]}" -include "$repo/src/native/common/NabGlibcCompat.h")
        link+=(-fuse-ld=lld --ld-path="$lld/ld.lld")
      fi ;;
    linux-arm64)
      sysdir="$tp/patch-linux/SystemARM64"; sr="${SYSROOT:-$repo/build/sysroot-release-linux-arm64}"; CXX="${CXX:-clang++}"
      gcc="$(ls -d "$sr"/usr/lib/gcc/aarch64-linux-gnu/* | sort -V | tail -1)"
      arch=(--target=aarch64-linux-gnu --sysroot="$sr" --gcc-install-dir="$gcc" -D__LINUX_ARM__=1 -DENGINE_ARCHITECTURE='"arm64"' -DUSES_SSE_INTRINSICS=0
            -include "$repo/src/native/common/NabGlibcCompat.h")
      link+=(-fuse-ld=lld --ld-path="$lld/ld.lld") ;;
    linux-x86)
      # 32-bit x86 (227k's System folder engine): the i386 release sysroot (scripts/fetch-deps.sh --linux-x86), SSE2 as 227's own build
      sysdir="$tp/patch-linux/System"; sr="${SYSROOT:-$repo/build/sysroot-release-linux-x86}"; CXX="${CXX:-clang++}"
      gcc="$(ls -d "$sr"/usr/lib/gcc/i686-linux-gnu/* | sort -V | tail -1)"
      arch=(--target=i686-linux-gnu --sysroot="$sr" --gcc-install-dir="$gcc" -msse -msse2 -mfpmath=sse -D__LINUX_X86__=1 -DENGINE_ARCHITECTURE='"x86"'
            -DUSES_SSE_INTRINSICS=1 -include "$repo/src/native/common/NabGlibcCompat.h")
      link+=(-fuse-ld=lld --ld-path="$lld/ld.lld") ;;
    windows-x86|windows-x64)
      # clang-cl against 227's SDK and import libraries made from its DLLs (as scripts/build-video.sh), the MSVC CRT linked in;
      # 32 bits with FPlane by value as MSVC passes it (tools/win32_sdk_headers.py). No AppMalloc: as the 469 build below.
      if [[ $platform == windows-x86 ]]; then xw="$repo/build/tools/xwin-splat"; a=x86; tgt=i686-pc-windows-msvc; m=i386; sysdir="$tp/patch-windows/System"; warch=/arch:SSE2; eng='"x86"'; mach=x86
        python3 -I "$repo/tools/win32_sdk_headers.py" "$sdk" "$repo/build/sdk227-win32" >/dev/null; sdk="$repo/build/sdk227-win32"
      else xw="$repo/build/tools/xwin-splat-x64"; a=x86_64; tgt=x86_64-pc-windows-msvc; m=i386:x86-64; sysdir="$tp/patch-windows/System64"; warch=; eng='"amd64"'; mach=x64; fi
      [[ -d "$xw/crt/lib/$a" ]] || { echo "no $xw (scripts/fetch-deps.sh --accept-microsoft-license)" >&2; exit 2; }
      dlltool="$(command -v llvm-dlltool || ls /usr/lib/llvm-*/bin/llvm-dlltool 2>/dev/null | sort -V | tail -1)"
      [[ -n "$dlltool" && -x "$lld/lld-link" ]] || { echo "needs llvm-dlltool and build/tools/lld/lld-link" >&2; exit 2; }
      obj="$out/obj"; rm -rf "${obj:?}"; mkdir -p "$obj"
      for lib in Core Engine Render; do
        python3 -I "$repo/tools/pe_exports_def.py" "$sysdir/$lib.dll" "$obj/$lib.def" > /dev/null; "$dlltool" -m $m -d "$obj/$lib.def" -l "$obj/$lib.lib"
      done
      pids=(); for f in "${srcs[@]}"; do
        clang-cl --target=$tgt /c /TP /std:c++17 /O2 "/clang:-ffile-prefix-map=$repo/=" $warch /GR- /EHsc /MT -w -ffp-contract=off -fms-compatibility-version=19.30 \
          /DWIN32 /D_WINDOWS /D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH /DUNICODE /D_UNICODE /DNDEBUG /DRELEASE /D_RELEASE /DUSES_SSE_INTRINSICS=1 /DENGINE_ARCHITECTURE=$eng /DNO_APP_MALLOC \
          /DUTGLR_UNREAL_227_BUILD /D__XNAMATHVECTOR_INL__=1 /DWINDOWS_IGNORE_PACKING_MISMATCH=1 /D_ALLOW_KEYWORD_MACROS \
          /imsvc "$xw/crt/include" /imsvc "$xw/sdk/include/ucrt" /imsvc "$xw/sdk/include/um" /imsvc "$xw/sdk/include/shared" \
          /I"$sdk/Core/Inc" /I"$sdk/Engine/Inc" /I"$sdk/Render/Inc" "/Fo$obj/$(basename "$f" .cpp).obj" "$f" & pids+=($!)
      done; for p in "${pids[@]}"; do wait "$p"; done
      "$lld/lld-link" /dll /nologo /machine:$mach "/out:$out/SoftDrv.dll" /libpath:"$xw/crt/lib/$a" /libpath:"$xw/sdk/lib/ucrt/$a" /libpath:"$xw/sdk/lib/um/$a" \
        "$obj"/*.obj "$obj/Core.lib" "$obj/Engine.lib" "$obj/Render.lib" kernel32.lib user32.lib
      rm -f "$out/SoftDrv.lib" "$out/SoftDrv.exp"; echo "built $out/SoftDrv.dll"; exit 0 ;;
    *) echo "PKG=SoftDrv227: PLATFORM linux-amd64, linux-arm64, linux-x86, windows-x86 or windows-x64" >&2; exit 2 ;;
  esac
  $CXX "${arch[@]}" "${common[@]}" -shared -pipe "${link[@]}" "${srcs[@]}" -o "$out/SoftDrv.so" \
    -Wl,--no-undefined "$sysdir/Core.so" "$sysdir/Engine.so" -ldl -Wl,-rpath,'$ORIGIN'
  echo "built $out/SoftDrv.so"; exit 0
fi
mkdir -p "$out"
# Windows: NO_APP_MALLOC, as OldUnreal's own STL-using devices (VulkanDrv, D3D11Drv): Core.h otherwise gives the files that
# include it inline operator new/delete on the engine's allocator, while the port's engine-independent files use the C runtime's,
# and STL code the linker merges between them frees memory on the wrong heap. All of the device's memory is its own, so the
# runtime's heap serves it. (Linux engines replace the operators in the executable: one allocator for everything.)
if [[ "$platform" == windows-x86 ]]; then
  [[ "$pkg" == SoftDrv ]] || { echo "windows-x86: only PKG=SoftDrv" >&2; exit 2; }
  xw="${XWIN_DIR:-$repo/build/tools/xwin-splat}"; lld="$repo/build/tools/lld"; obj="$repo/build/softdrv-obj-$platform"; rm -rf "$obj"; mkdir -p "$obj"
  inc="$repo/build/sdk-win32"; python3 -I "$repo/tools/win32_sdk_headers.py" "$sdk" "$inc" >/dev/null   # FPlane by value, as MSVC
  cl=(clang-cl --target=i686-pc-windows-msvc /c /TP /std:c++14 -fms-compatibility-version=19.30 /O2 "/clang:-ffile-prefix-map=$repo/=" /Zc:wchar_t- /Zp4 /arch:SSE2 /GR- /EHsc /MT -w
      -ffp-contract=off /DWIN32 /D_WINDOWS /D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH /DUNICODE /D_UNICODE /DHAVE_PRAGMA_PACK=1 /DRELEASE /D_RELEASE /DNDEBUG /DMOD_BUILD=1
      /DWINDOWS_IGNORE_PACKING_MISMATCH=1 /D__XNAMATHVECTOR_INL__=1 /DThisPackage=SoftDrv '/DSOFTDRV_API=__declspec(dllexport)'
      /DNO_APP_MALLOC
      /imsvc "$xw/crt/include" /imsvc "$xw/sdk/include/ucrt" /imsvc "$xw/sdk/include/um" /imsvc "$xw/sdk/include/shared"
      /I"$inc/Core/Inc" /I"$inc/Engine/Inc" /I"$inc/Render/Inc")
  pids=(); for f in "$src"/*.cpp; do
    "${cl[@]}" "/Fo$obj/$(basename "$f" .cpp).obj" "$f" & pids+=($!)
    [[ ${#pids[@]} -ge $(nproc) ]] && { wait "${pids[0]}"; pids=("${pids[@]:1}"); }
  done; for p in "${pids[@]}"; do wait "$p"; done
  "${cl[@]}" "/Fo$obj/zz_core_inline_statics.obj" "$repo/tools/winstubs/core_inline_statics.cpp"   # see the file: clang-cl/MSVC import mismatch
  "$lld/lld-link" /dll /nologo /machine:x86 /LARGEADDRESSAWARE "/map:$obj/SoftDrv.map" "/out:$out/SoftDrv.dll" /libpath:"$xw/crt/lib/x86" /libpath:"$xw/sdk/lib/ucrt/x86" \
    /libpath:"$xw/sdk/lib/um/x86" "$obj"/*.obj "$sdk/Core/Lib/Core.lib" "$sdk/Engine/Lib/Engine.lib" "$sdk/Render/Lib/Render.lib" user32.lib kernel32.lib
  rm -f "$out/SoftDrv.lib" "$out/SoftDrv.exp"; echo "built $out/SoftDrv.dll"; exit 0
fi
common=(-std=gnu++14 -fPIC -O2 -ffile-prefix-map="$repo/=" -fsigned-char -fno-strict-aliasing -ffp-contract=off -w -DMOD_BUILD=1 -DUNICODE=1 -D_UNICODE=1 -D_REENTRANT=1
        -DHAVE_PRAGMA_PACK=1 -DRELEASE -D_RELEASE -DNDEBUG -DGPackage=LocalPackageName$pkg -I"$sdk/Core/Inc" -I"$sdk/Engine/Inc" -I"$sdk/Render/Inc")
case "$platform" in
  linux-amd64)
    CXX="${CXX:-g++}"; sysdir="$repo/third_party/oldunreal-469e/patch-linux-amd64/System64"
    arch=(-msse -msse2 -D__LINUX_X86__=1 -DENGINE_ARCHITECTURE='"amd64"'); link=()
    if [[ -n "${SYSROOT:-}" ]]; then        # against a sysroot (release builds: old glibc), clang + lld
      sr="$SYSROOT"; lld="$repo/build/tools/lld"; CXX=clang++; gcc="$(ls -d "$sr"/usr/lib/gcc/x86_64-linux-gnu/* | sort -V | tail -1)"
      arch=(--target=x86_64-linux-gnu --sysroot="$sr" --gcc-install-dir="$gcc" "${arch[@]}" -include "$repo/src/native/common/NabGlibcCompat.h")
      link=(-fuse-ld=lld --ld-path="$lld/ld.lld")
    fi ;;
  linux-arm64)
    sr="${SYSROOT:-$repo/build/sysroot-arm64}"; lld="$repo/build/tools/lld"; [[ -x "$lld/ld.lld" ]] || lld=""
    CXX="${CXX:-clang++}"; sysdir="$repo/third_party/oldunreal-469e/patch-linux-arm64/SystemARM64"
    gcc="$(ls -d "$sr"/usr/lib/gcc/aarch64-linux-gnu/* | sort -V | tail -1)"
    arch=(--target=aarch64-linux-gnu --sysroot="$sr" --gcc-install-dir="$gcc" -D__LINUX_ARM__=1 -DENGINE_ARCHITECTURE='"arm64"')
    [[ -n "${SYSROOT:-}" ]] && arch+=(-include "$repo/src/native/common/NabGlibcCompat.h")      # release build: old glibc
    link=(-fuse-ld=lld ${lld:+--ld-path="$lld/ld.lld"}) ;;
  windows-x86) ;;
  *) echo "unknown PLATFORM $platform" >&2; exit 2 ;;
esac
[[ "${NAB_STATIC_CXX:-0}" == 1 ]] && link+=(-static-libstdc++ -static-libgcc)
$CXX "${arch[@]}" "${common[@]}" -shared -pipe "${link[@]}" "$src"/*.cpp -o "$out/$pkg.so" \
  -Wl,--no-undefined "$sysdir/Core.so" "$sysdir/Engine.so" -ldl -Wl,-rpath,'$ORIGIN'
echo "built $out/$pkg.so"
