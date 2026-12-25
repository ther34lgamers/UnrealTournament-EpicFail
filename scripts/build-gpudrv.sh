#!/usr/bin/env bash
# Build NabGpuDrv from this repository with the local SDKs and toolchains (packaging/nabgpudrv/build.sh does the work).
#   scripts/build-gpudrv.sh [469|227|all] [linux-amd64|linux-arm64|all]   -> build/nabgpudrv/<engine>/<platform>/NabGpuDrv.so
#   scripts/build-gpudrv.sh harness                                       -> build/nabgpudrv/linux-amd64/nabgpu_harness
#   scripts/build-gpudrv.sh android                                       -> build/nabgpudrv/android-arm64-v8a/libnabgpu.so
#   ANDROID_ABI=x86_64 scripts/build-gpudrv.sh android                    -> build/nabgpudrv/android-x86_64/libnabgpu.so
# SDKs and engines from scripts/fetch-deps.sh (third_party/oldunreal-469e, oldunreal-227k); ARM64 sysroot: SYSROOT, default
# build/sysroot-release-linux-arm64 (old glibc: the module loads wherever the engine does); ANDROID_NDK for android.
# NAB's own scripts still use PKG=NabGpuDrv scripts/build-softdrv.sh (469, build/native/<platform>).
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
b="$repo/packaging/nabgpudrv/build.sh"
export NABGPU_SRC="$repo/src/native" NABGPU_OUT="$repo/build/nabgpudrv" LLD_DIR="${LLD_DIR:-$repo/build/tools/lld}"
case "${1:-all}" in
  harness) exec "$b" harness ;;
  android) exec "$b" android ;;
esac
engines=("${1:-all}"); [[ "${engines[0]}" == all ]] && engines=(469 227)
platforms=("${2:-all}"); [[ "${platforms[0]}" == all ]] && platforms=(linux-amd64 linux-arm64)
for e in "${engines[@]}"; do
  case "$e" in
    469) tp="$repo/third_party/oldunreal-469e"; amd="$tp/patch-linux-amd64/System64"; arm="$tp/patch-linux-arm64/SystemARM64" ;;
    227) tp="$repo/third_party/oldunreal-227k"; amd="$tp/patch-linux/System64"; arm="$tp/patch-linux/SystemARM64" ;;
    *) echo "unknown engine $e (469, 227, all)" >&2; exit 2 ;;
  esac
  for p in "${platforms[@]}"; do
    if [[ "$p" == linux-arm64 ]]; then
      ENGINE=$e OLDUNREAL_SDK="$tp/sdk" ENGINE_DIR="$arm" SYSROOT="${SYSROOT:-$repo/build/sysroot-release-linux-arm64}" STATIC_CXX=1 "$b" driver linux-arm64
    else
      ENGINE=$e OLDUNREAL_SDK="$tp/sdk" ENGINE_DIR="$amd" "$b" driver linux-amd64
    fi
  done
done
