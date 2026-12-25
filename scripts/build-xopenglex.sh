#!/usr/bin/env bash
# Build XOpenGLDrvEX, this repository's fork of OldUnreal's XOpenGLDrv (docs/RENDERERS.md): the SDK's sources, patched
# (tools/patch_xopengl.py --light-sets or tools/patch_xopengl227.py, then tools/patch_xopenglex.py) with src/native/XOpenGLDrvEX.
#   scripts/build-xopenglex.sh [469|227|all] [platform|all]     default: 469 linux-amd64
#   -> build/xopenglex/<engine>/<platform>/XOpenGLDrvEX.so|.dll, and XOpenGLDrvEX.int (469: and XOpenGLDrvEX_Settings.int) beside it
# Platforms: 469: linux-amd64, linux-arm64, windows-x86; 227: linux-amd64, linux-arm64, linux-x86, windows-x86, windows-x64.
# The rest (SYSROOT, NAB_STATIC_CXX, GLM_INC, SDL3_INC, ...) as scripts/build-xopengl.sh and scripts/build-xopengl227.sh, which do the work.
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"; engine="${1:-469}"; platform="${2:-linux-amd64}"
if [[ "$engine" == all ]]; then for e in 469 227; do "${BASH_SOURCE[0]}" "$e" "$platform"; done; exit 0; fi
case "$engine" in 469) script=build-xopengl.sh; all=(linux-amd64 linux-arm64 windows-x86) ;; 227) script=build-xopengl227.sh; all=(linux-amd64 linux-arm64 linux-x86 windows-x86 windows-x64) ;;
  *) echo "engine 469, 227 or all" >&2; exit 2 ;; esac
if [[ "$platform" == all ]]; then for p in "${all[@]}"; do "${BASH_SOURCE[0]}" "$engine" "$p"; done; exit 0; fi
EX=1 PLATFORM="$platform" "$repo/scripts/$script"
# The .int files: the engine's own XOpenGLDrv ones under the fork's name (third-party text, made here and not kept in git), and for 469
# the fork's settings before the engine's (XOpenGLDrvEX_Settings.int: what 469's advanced renderer settings menu lists)
out="$repo/build/xopenglex/$engine/$platform"
case "$engine" in 469) int="$repo/third_party/oldunreal-469e/patch-linux-amd64/SystemLocalized/int" ;; 227) int="$repo/third_party/oldunreal-227k/patch-linux/SystemLocalized/int" ;; esac
ren=(-e 's/XOpenGLDrv\.XOpenGLRenderDevice/XOpenGLDrvEX.XOpenGLRenderDevice/g' -e 's/Caption="XOpenGL"/Caption="XOpenGL EX"/' -e 's/Parent="XOpenGL"/Parent="XOpenGL EX"/')
sed "${ren[@]}" "$int/XOpenGLDrv.int" > "$out/XOpenGLDrvEX.int"
if [[ -f "$int/XOpenGLDrv_Settings.int" ]]; then
  # (the fork's entries first: the window lists them in the file's order, and the engine's 44 fill more than a screen)
  { sed "${ren[@]}" "$int/XOpenGLDrv_Settings.int" | sed '/^Property=/,$d'; grep -v '^;' "$repo/src/native/XOpenGLDrvEX/XOpenGLDrvEX_Settings.int"
    sed "${ren[@]}" "$int/XOpenGLDrv_Settings.int" | sed -n '/^Property=/,$p'; } > "$out/XOpenGLDrvEX_Settings.int"
fi
