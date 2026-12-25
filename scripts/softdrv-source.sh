#!/usr/bin/env bash
# Write the complete SoftDrv source tree (the port as a render device for OldUnreal's 469 games, and SoftDrv227 for Unreal 227) into
# a folder: the SoftDrv license requires the source with every copy of the binary, so the packages carry it as an archive.
#   scripts/softdrv-source.sh <folder>
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
dest="${1:?usage: softdrv-source.sh <folder>}"; mkdir -p "$dest"
copy() { mkdir -p "$(dirname "$dest/$2")"; cp -p "$repo/$1" "$dest/$2"; }
for d in SoftDrv SoftDrv227; do   # what git tracks in the module's folder (the license goes to the top)
  mkdir -p "$dest/src/$d"
  ( cd "$repo/src/native/$d" && git ls-files -z | grep -zv '^LICENSE$' ) | rsync -a --from0 --files-from=- "$repo/src/native/$d/" "$dest/src/$d/"
done
copy src/native/SoftDrv/LICENSE LICENSE
for h in NabFrameSink.h NabVideoModes.h NabMaterials.h NabTexDecode.h NabGlibcCompat.h; do copy "src/native/common/$h" "src/common/$h"; done
copy packaging/softdrv/README.md README.md
copy packaging/softdrv/build.sh build.sh
copy tools/win32_sdk_headers.py tools/win32_sdk_headers.py
copy tools/winstubs/core_inline_statics.cpp tools/winstubs/core_inline_statics.cpp
