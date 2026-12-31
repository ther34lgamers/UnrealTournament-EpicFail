#!/usr/bin/env bash
# Build AXOpenGLDrv, the fork of NabGpuDrv (docs/RENDERERS.md): the render device (src/native/AXOpenGLDrv) and its executor
# (src/native/AXOpenGLExec). As scripts/build-gpudrv.sh and packaging/nabgpudrv/build.sh build NabGpuDrv.
#   scripts/build-axopengl.sh [469|227|all] [linux-amd64|linux-arm64|all]   -> build/axopengl/<engine>/<platform>/AXOpenGLDrv.so (and its .int files)
#   scripts/build-axopengl.sh harness                                       -> build/axopengl/linux-amd64/axopengl_harness   (the desktop executor)
#   scripts/build-axopengl.sh android                                       -> build/axopengl/android-arm64-v8a/libaxopengl.so (ANDROID_NDK; EXEC_DEFINES;
#                                                                              ANDROID_ABI=x86_64 -> build/axopengl/android-x86_64/)
# The driver is built against the release sysroots (SYSROOT_AMD64, SYSROOT_ARM64; default build/sysroot-release-linux-<arch>: old glibc)
# with clang and lld, libstdc++ linked in. The Android executor has NabGpuExec's JNI entry points (org.nabrepumped.NabGpu): an app
# takes it in place of libnabgpu.so.
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"; src="$repo/src/native"; outroot="$repo/build/axopengl"; lld="${LLD_DIR:-$repo/build/tools/lld}"
case "${1:-all}" in
  harness)
    out="$outroot/linux-amd64"; mkdir -p "$out"
    ${CXX:-g++} -std=c++17 -O2 "$src/AXOpenGLExec/AXOpenGLExec.cpp" "$src/AXOpenGLExec/axopengl_harness.cpp" -o "$out/axopengl_harness" -lEGL -lGLESv2
    echo "built $out/axopengl_harness"; exit 0 ;;
  android)
    ndk="${ANDROID_NDK:?set ANDROID_NDK to the Android NDK}"; tc="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
    abi="${ANDROID_ABI:-arm64-v8a}"
    case "$abi" in arm64-v8a) cxx=aarch64-linux-android29-clang++ ;; x86_64) cxx=x86_64-linux-android29-clang++ ;; *) echo "unknown ANDROID_ABI $abi (arm64-v8a, x86_64)" >&2; exit 2 ;; esac
    [[ -x "$tc/$cxx" ]] || { echo "no NDK toolchain in $ndk" >&2; exit 2; }
    out="$outroot/android-$abi"; mkdir -p "$out"
    "$tc/$cxx" -std=c++17 -O2 -ffile-prefix-map="$repo/=" ${EXEC_DEFINES:-} -fPIC -shared -static-libstdc++ "$src/AXOpenGLExec/AXOpenGLExec.cpp" "$src/AXOpenGLExec/axopengl_jni.cpp" \
      -o "$out/libaxopengl.so" -lEGL -lGLESv3 -landroid -llog -Wl,-z,max-page-size=16384
    echo "built $out/libaxopengl.so"; exit 0 ;;
esac
engines=("${1:-all}"); [[ "${engines[0]}" == all ]] && engines=(469 227)
platforms=("${2:-all}"); [[ "${platforms[0]}" == all ]] && platforms=(linux-amd64 linux-arm64)
for e in "${engines[@]}"; do
  case "$e" in
    469) tp="$repo/third_party/oldunreal-469e"; amd="$tp/patch-linux-amd64/System64"; arm="$tp/patch-linux-arm64/SystemARM64"; std=(-std=gnu++14 -DMOD_BUILD=1) ;;
    227) tp="$repo/third_party/oldunreal-227k"; amd="$tp/patch-linux/System64"; arm="$tp/patch-linux/SystemARM64"; std=(-std=gnu++17 -D__UNIX__=1) ;;
    *) echo "unknown engine $e (469, 227, all)" >&2; exit 2 ;;
  esac
  sdk="$tp/sdk"; grep -q "define ENGINE_VERSION $e\b" "$sdk/Core/Inc/UnObjVer.h" || { echo "$sdk is not the $e SDK (scripts/fetch-deps.sh)" >&2; exit 2; }
  for p in "${platforms[@]}"; do
    case "$p" in
      linux-amd64) sysdir="$amd"; sr="${SYSROOT_AMD64:-$repo/build/sysroot-release-linux-amd64}"; t=x86_64-linux-gnu
        arch=(-msse -msse2 -D__LINUX_X86__=1 -DENGINE_ARCHITECTURE='"amd64"'); [[ "$e" == 227 ]] && arch+=(-DUSES_SSE_INTRINSICS=1) ;;
      linux-arm64) sysdir="$arm"; sr="${SYSROOT_ARM64:-$repo/build/sysroot-release-linux-arm64}"; t=aarch64-linux-gnu
        arch=(-D__LINUX_ARM__=1 -DENGINE_ARCHITECTURE='"arm64"'); [[ "$e" == 227 ]] && arch+=(-DUSES_SSE_INTRINSICS=0) ;;
      *) echo "unknown platform $p (linux-amd64, linux-arm64, all)" >&2; exit 2 ;;
    esac
    gcc="$(ls -d "$sr"/usr/lib/gcc/$t/* | sort -V | tail -1)"; out="$outroot/$e/$p"; mkdir -p "$out"
    clang++ --target=$t --sysroot="$sr" --gcc-install-dir="$gcc" "${arch[@]}" -include "$src/common/NabGlibcCompat.h" "${std[@]}" \
      -fPIC -O2 -ffile-prefix-map="$repo/=" -fsigned-char -fno-strict-aliasing -ffp-contract=off -w -DUNICODE=1 -D_UNICODE=1 -D_REENTRANT=1 -DHAVE_PRAGMA_PACK=1 -DRELEASE -D_RELEASE -DNDEBUG \
      -DGPackage=LocalPackageNameAXOpenGLDrv -I"$sdk/Core/Inc" -I"$sdk/Engine/Inc" -I"$sdk/Render/Inc" -I"$src/common" \
      -shared -pipe -fuse-ld=lld --ld-path="$lld/ld.lld" -static-libstdc++ -static-libgcc "$src"/AXOpenGLDrv/*.cpp -o "$out/AXOpenGLDrv.so" \
      -Wl,--no-undefined "$sysdir/Core.so" "$sysdir/Engine.so" -ldl -Wl,-rpath,'$ORIGIN'
    cp -f "$src"/AXOpenGLDrv/*.int "$out/"; echo "built $out/AXOpenGLDrv.so"
  done
done
