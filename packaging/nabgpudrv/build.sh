#!/usr/bin/env bash
# Build NabGpuDrv: the engine-side render device (for OldUnreal UT 469 or Unreal 227) and the executor that replays its command stream.
#
#   OLDUNREAL_SDK=<sdk> ENGINE_DIR=<engine binaries> [ENGINE=469|227] ./build.sh driver [linux-amd64|linux-arm64]
#                                                                          -> out/<469|227>/<platform>/NabGpuDrv.so
#   ./build.sh harness                                                     -> out/linux-amd64/nabgpu_harness
#   ANDROID_NDK=<ndk> ./build.sh android                                   -> out/android-arm64-v8a/libnabgpu.so
#   ANDROID_NDK=<ndk> ANDROID_ABI=x86_64 ./build.sh android                -> out/android-x86_64/libnabgpu.so (ChromeOS on Intel/AMD)
#   VARIANT=ax ... the same three for AXOpenGLDrv (meshes lit per pixel): out/.../AXOpenGLDrv.so, axopengl_harness, libaxopengl.so
#   OLDUNREAL_SDK=<469 sdk> ENGINE_DIR=<engine binaries> ./build.sh xopenglex [linux-amd64|linux-arm64]
#                                                                          -> out/xopenglex/469/<platform>/XOpenGLDrvEX.so
#
# driver   the render device (src/NabGpuDrv). One source for both engines: ENGINE picks the SDK's interface (default 469). The
#          Android app ships the linux-arm64 build: the engine there is OldUnreal's glibc ARM64 build running inside the app;
#          linux-amd64 is for desktop tests with the harness.
#   OLDUNREAL_SDK  the SDK of that engine: Core/Inc, Engine/Inc, Render/Inc. 469: github.com/OldUnreal/UnrealTournamentPatches (the SDK
#                  release); 227: github.com/OldUnreal/Unreal-testing (OldUnreal-UnrealPatch227k-SDK-Linux)
#   ENGINE_DIR     the engine's binary folder holding Core.so and Engine.so (System64 or SystemARM64), linked against
#   CXX=<compiler>  default g++ for a native build; clang++ when SYSROOT is set
#   SYSROOT=<dir>   build against a sysroot (required for linux-arm64 from x86-64; or an old-glibc sysroot so the module loads
#                   wherever the engine does); uses clang++ --target and lld (LLD_DIR: folder of ld.lld). With a sysroot,
#                   src/common/NabGlibcCompat.h is force-included so that pow binds to its old glibc version.
#   STATIC_CXX=1    link libstdc++ and libgcc in, as OldUnreal's own modules do
# harness  the desktop executor: an EGL context without a window (Mesa: surfaceless), replays the stream on the desktop GPU and
#          writes the latest frame as a PPM (usage in src/NabGpuExec/nabgpu_harness.cpp). Needs EGL and GLES 3 development files.
# android  the Android executor (bionic, NDK r27 tested): JNI entry points for android/org/nabrepumped/NabGpu.java; put it in the
#          app's jniLibs/arm64-v8a. EXEC_DEFINES adds compiler flags, e.g. EXEC_DEFINES=-DNABGPU_RING_DEFAULT=0 (per-draw vertex
#          uploads instead of the ring: the executor's default for a game that builds it this way).
# VARIANT=ax  AXOpenGLDrv (docs/RENDERERS.md), NabGpuDrv's fork with per-pixel mesh lighting (469 and 227; on 227 64-bit Linux/Android): the
#          device src/AXOpenGLDrv, class AXOpenGLDrv.NabGpuRenderDevice (the class's short name kept: games look for it), its own
#          stream (AXOpenGLStream.h), and the executor src/AXOpenGLExec. The Android executor has the same JNI entry points as
#          libnabgpu.so (org.nabrepumped.NabGpu): an app loads libaxopengl.so in its place. The driver's .int files go beside it.
# xopenglex  XOpenGLDrvEX (docs/RENDERERS.md), OldUnreal XOpenGLDrv's fork: the SDK's XOpenGLDrv sources copied to
#          out/xopenglex/469/src-<platform>, patched by tools/patch_xopengl.py --light-sets and tools/patch_xopenglex.py 469, built
#          with src/XOpenGLDrvEX. Here: 469 on Linux. ENGINE_DIR also needs Render.so; SDL 2 from pkg-config, or SYSROOT's.
#          ENGINE_INT=<the engine's SystemLocalized/int>: also writes XOpenGLDrvEX.int and XOpenGLDrvEX_Settings.int (the engine's
#          XOpenGLDrv ones under the fork's name, the fork's settings first). The 227 build and Windows builds are made in the
#          scripts/build-xopenglex.sh. The patched sources are OldUnreal's: their terms apply to the result.
# NABGPU_SRC / NABGPU_OUT override the source folder (holding NabGpuDrv, NabGpuExec, common) and the output folder.
#
# Install (driver): copy NabGpuDrv.so next to the engine's binaries and select NabGpuDrv.NabGpuRenderDevice (GameRenderDevice in
# [Engine.Engine]); the engine's environment needs NAB_GPU_SHM=<stream file>, the same path the executor is given.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
src="${NABGPU_SRC:-$here/src}"; outroot="${NABGPU_OUT:-$here/out}"
what="${1:-}"; lld="${LLD_DIR:-}"
map=(-ffile-prefix-map="$here/=" -ffile-prefix-map="$src/=" -ffile-prefix-map="$outroot/=")   # (no path of the building computer in __FILE__)
pkg=NabGpuDrv; exe=NabGpuExec; lib=nabgpu
case "${VARIANT:-}" in "") ;; ax) pkg=AXOpenGLDrv; exe=AXOpenGLExec; lib=axopengl ;; *) echo "unknown VARIANT ${VARIANT} (ax)" >&2; exit 2 ;; esac
case "$what" in
  driver)
    platform="${2:-linux-amd64}"; engine="${ENGINE:-469}"
    sdk="${OLDUNREAL_SDK:?set OLDUNREAL_SDK to the OldUnreal SDK}"; sysdir="${ENGINE_DIR:?set ENGINE_DIR to the folder holding Core.so and Engine.so}"
    [[ -f "$sdk/Engine/Inc/Engine.h" ]] || { echo "not an OldUnreal SDK: $sdk" >&2; exit 2; }
    [[ -f "$sysdir/Core.so" && -f "$sysdir/Engine.so" ]] || { echo "no Core.so / Engine.so in $sysdir" >&2; exit 2; }
    grep -q "define ENGINE_VERSION $engine\b" "$sdk/Core/Inc/UnObjVer.h" || { echo "$sdk is not the $engine SDK (ENGINE=469|227)" >&2; exit 2; }
    out="$outroot/$engine/$platform"; mkdir -p "$out"
    common=(-fPIC -O2 "${map[@]}" -ffile-prefix-map="$sdk/=" -fsigned-char -fno-strict-aliasing -ffp-contract=off -w -DUNICODE=1 -D_UNICODE=1 -D_REENTRANT=1
            -DHAVE_PRAGMA_PACK=1 -DRELEASE -D_RELEASE -DNDEBUG -DGPackage=LocalPackageName$pkg -I"$sdk/Core/Inc" -I"$sdk/Engine/Inc" -I"$sdk/Render/Inc" -I"$src/common")
    case "$engine" in
      469) common=(-std=gnu++14 -DMOD_BUILD=1 "${common[@]}") ;;
      227) common=(-std=gnu++17 -D__UNIX__=1 "${common[@]}") ;;
      *) echo "unknown ENGINE $engine (469, 227)" >&2; exit 2 ;;
    esac
    case "$platform" in
      linux-amd64)
        CXX="${CXX:-g++}"; arch=(-msse -msse2 -D__LINUX_X86__=1 -DENGINE_ARCHITECTURE='"amd64"'); link=()
        if [[ -n "${SYSROOT:-}" ]]; then
          CXX=clang++; gcc="$(ls -d "$SYSROOT"/usr/lib/gcc/x86_64-linux-gnu/* | sort -V | tail -1)"
          arch=(--target=x86_64-linux-gnu --sysroot="$SYSROOT" --gcc-install-dir="$gcc" "${arch[@]}" -include "$src/common/NabGlibcCompat.h")
          link=(-fuse-ld=lld ${lld:+--ld-path="$lld/ld.lld"})
        fi ;;
      linux-arm64)
        sr="${SYSROOT:?set SYSROOT to an aarch64 Linux sysroot}"; CXX="${CXX:-clang++}"
        gcc="$(ls -d "$sr"/usr/lib/gcc/aarch64-linux-gnu/* | sort -V | tail -1)"
        arch=(--target=aarch64-linux-gnu --sysroot="$sr" --gcc-install-dir="$gcc" -D__LINUX_ARM__=1 -DENGINE_ARCHITECTURE='"arm64"' -include "$src/common/NabGlibcCompat.h")
        link=(-fuse-ld=lld ${lld:+--ld-path="$lld/ld.lld"}) ;;
      *) echo "unknown platform $platform (linux-amd64, linux-arm64)" >&2; exit 2 ;;
    esac
    # 227's headers want USES_SSE_INTRINSICS (its CMake: 1 on x86, 0 on ARM)
    [[ "$engine" == 227 ]] && { [[ "$platform" == linux-arm64 ]] && arch+=(-DUSES_SSE_INTRINSICS=0) || arch+=(-DUSES_SSE_INTRINSICS=1); }
    [[ "${STATIC_CXX:-0}" == 1 ]] && link+=(-static-libstdc++ -static-libgcc)
    $CXX "${arch[@]}" "${common[@]}" -shared -pipe "${link[@]}" "$src"/$pkg/*.cpp -o "$out/$pkg.so" \
      -Wl,--no-undefined "$sysdir/Core.so" "$sysdir/Engine.so" -ldl -Wl,-rpath,'$ORIGIN'
    for f in "$src"/$pkg/*.int; do [[ -f "$f" ]] && cp -f "$f" "$out/"; done
    echo "built $out/$pkg.so" ;;
  harness)
    out="$outroot/linux-amd64"; mkdir -p "$out"
    ${CXX:-g++} -std=c++17 -O2 "$src/$exe/$exe.cpp" "$src/$exe/${lib}_harness.cpp" -o "$out/${lib}_harness" -lEGL -lGLESv2
    echo "built $out/${lib}_harness" ;;
  android)
    ndk="${ANDROID_NDK:?set ANDROID_NDK to the Android NDK}"; tc="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
    abi="${ANDROID_ABI:-arm64-v8a}"
    case "$abi" in arm64-v8a) cxx=aarch64-linux-android29-clang++ ;; x86_64) cxx=x86_64-linux-android29-clang++ ;; *) echo "unknown ANDROID_ABI $abi (arm64-v8a, x86_64)" >&2; exit 2 ;; esac
    [[ -x "$tc/$cxx" ]] || { echo "no NDK toolchain in $ndk" >&2; exit 2; }
    out="$outroot/android-$abi"; mkdir -p "$out"
    "$tc/$cxx" -std=c++17 -O2 "${map[@]}" ${EXEC_DEFINES:-} -fPIC -shared -static-libstdc++ "$src/$exe/$exe.cpp" "$src/$exe/${lib}_jni.cpp" \
      -o "$out/lib$lib.so" -lEGL -lGLESv3 -landroid -llog -Wl,-z,max-page-size=16384
    echo "built $out/lib$lib.so" ;;
  xopenglex)
    platform="${2:-linux-amd64}"; tools="${NABGPU_TOOLS:-$here/tools}"
    sdk="${OLDUNREAL_SDK:?set OLDUNREAL_SDK to the OldUnreal 469 SDK}"; sysdir="${ENGINE_DIR:?set ENGINE_DIR to the folder holding Core.so, Engine.so and Render.so}"
    grep -q 'define ENGINE_VERSION 469\b' "$sdk/Core/Inc/UnObjVer.h" || { echo "$sdk is not the 469 SDK" >&2; exit 2; }
    [[ -d "$sdk/XOpenGLDrv/Src" ]] || { echo "no XOpenGLDrv sources in $sdk" >&2; exit 2; }
    for f in Core.so Engine.so Render.so; do [[ -f "$sysdir/$f" ]] || { echo "no $f in $sysdir" >&2; exit 2; }; done
    name=XOpenGLDrvEX; xs="$outroot/xopenglex/469/src-$platform"; out="$outroot/xopenglex/469/$platform"; obj="$out/obj"
    rm -rf "$xs" "$obj"; mkdir -p "$out" "$obj"; cp -r "$sdk/XOpenGLDrv" "$xs"
    python3 -I "$tools/patch_xopengl.py" --light-sets "$xs"; python3 -I "$tools/patch_xopenglex.py" 469 "$xs"
    flags=(-std=gnu++14 -fPIC -O2 "${map[@]}" -ffile-prefix-map="$sdk/=" -fsigned-char -fno-strict-aliasing -w -DUNICODE=1 -D_UNICODE=1 -D_REENTRANT=1 -DHAVE_PRAGMA_PACK=1 -DRELEASE -D_RELEASE -DNDEBUG
           -DSDLBUILD=1 -DSDL2BUILD=1 -DSDL3BUILD=0 -DUTGLR_UT_BUILD -DUTGLR_USES_ALPHABLEND=1 -DOLDUNREAL_TEXTURE_COMPRESSION=1 -DGPackage=LocalPackageName$name
           -I"$xs/Inc" -I"$xs/Src" -I"$src/common" -I"$src/XOpenGLDrvEX" -I"$sdk/Core/Inc" -I"$sdk/Engine/Inc" -I"$sdk/Render/Inc" -I"$sdk/External/glm" -I"$sdk/External")
    case "$platform" in
      linux-amd64) arch=(-msse -msse2 -D__LINUX_X86__=1 '-DENGINE_ARCHITECTURE="amd64"'); t=x86_64-linux-gnu ;;
      linux-arm64) arch=(-D__LINUX_ARM__=1 '-DENGINE_ARCHITECTURE="arm64"'); t=aarch64-linux-gnu; : "${SYSROOT:?set SYSROOT to an aarch64 Linux sysroot}" ;;
      *) echo "unknown platform $platform (linux-amd64, linux-arm64)" >&2; exit 2 ;;
    esac
    if [[ -n "${SYSROOT:-}" ]]; then
      CXX="${CXX:-clang++}"; gcc="$(ls -d "$SYSROOT"/usr/lib/gcc/$t/* | sort -V | tail -1)"
      arch=(--target=$t --sysroot="$SYSROOT" --gcc-install-dir="$gcc" "${arch[@]}" -include "$src/common/NabGlibcCompat.h")
      sdlc=(-I"$SYSROOT/usr/include/SDL2"); sdll=("$SYSROOT/usr/lib/$t/libSDL2-2.0.so"); link=(-fuse-ld=lld ${lld:+--ld-path="$lld/ld.lld"})
    else CXX="${CXX:-g++}"; sdlc=($(pkg-config --cflags sdl2)); sdll=($(pkg-config --libs sdl2)); link=(); fi
    [[ "${STATIC_CXX:-0}" == 1 ]] && link+=(-static-libstdc++ -static-libgcc)
    pids=(); for f in "$xs"/Src/*.cpp; do
      "$CXX" "${arch[@]}" "${flags[@]}" "${sdlc[@]}" -c "$f" -o "$obj/$(basename "$f" .cpp).o" & pids+=($!)
      [[ ${#pids[@]} -ge $(nproc) ]] && { wait "${pids[0]}"; pids=("${pids[@]:1}"); }
    done; for p in "${pids[@]}"; do wait "$p"; done
    # -Bsymbolic: the fork has XOpenGLDrv's symbol names; with both libraries in one process each must call its own
    "$CXX" "${arch[@]}" -shared "${link[@]}" -Wl,-Bsymbolic "$obj"/*.o -o "$out/$name.so" -Wl,--no-undefined "$sysdir/Core.so" "$sysdir/Engine.so" "$sysdir/Render.so" "${sdll[@]}" -ldl -lpthread -Wl,-rpath,'$ORIGIN'
    if [[ -n "${ENGINE_INT:-}" ]]; then
      ren=(-e 's/XOpenGLDrv\.XOpenGLRenderDevice/XOpenGLDrvEX.XOpenGLRenderDevice/g' -e 's/Caption="XOpenGL"/Caption="XOpenGL EX"/' -e 's/Parent="XOpenGL"/Parent="XOpenGL EX"/')
      sed "${ren[@]}" "$ENGINE_INT/XOpenGLDrv.int" > "$out/XOpenGLDrvEX.int"
      if [[ -f "$ENGINE_INT/XOpenGLDrv_Settings.int" ]]; then
        { sed "${ren[@]}" "$ENGINE_INT/XOpenGLDrv_Settings.int" | sed '/^Property=/,$d'; grep -v '^;' "$src/XOpenGLDrvEX/XOpenGLDrvEX_Settings.int"
          sed "${ren[@]}" "$ENGINE_INT/XOpenGLDrv_Settings.int" | sed -n '/^Property=/,$p'; } > "$out/XOpenGLDrvEX_Settings.int"
      fi
    fi
    echo "built $out/$name.so" ;;
  *) sed -n '2,12p' "$0" >&2; exit 2 ;;
esac
