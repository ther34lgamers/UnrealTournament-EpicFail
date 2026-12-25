#!/usr/bin/env bash
# Run a build of this repository on a Mac over SSH and bring its output back.
#
#   scripts/macos/remote.sh <command> [args...]     e.g. scripts/macos/remote.sh scripts/build-native.sh
#
# MAC_HOST (default MacBookPro) is the Mac; MAC_DIR (default UEM, in its home) the copy of the repository there. The files git
# tracks or would track (new, not ignored), the OldUnreal SDKs (third_party/oldunreal-*/sdk) and the extra paths in MAC_SYNC (space separated, relative to the
# repository) are copied there first; the command runs in that copy with PLATFORM=macos; then the Mac's build/macos is
# copied back into this repository's build/macos. Nothing else on the Mac is touched. On a Mac it just runs the command.
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
[[ $# -ge 1 ]] || { sed -n '2,10p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
if [[ $(uname) == Darwin ]]; then cd "$repo"; PLATFORM=macos exec "$@"; fi
host="${MAC_HOST:-MacBookPro}"; dir="${MAC_DIR:-UEM}"
list="$(mktemp)"; trap 'rm -f "$list"' EXIT
{ git -C "$repo" ls-files; git -C "$repo" ls-files --others --exclude-standard; for s in third_party/oldunreal-469e/sdk third_party/oldunreal-227k/sdk ${MAC_SYNC:-}; do
    [[ -e "$repo/$s" ]] && (cd "$repo" && find "$s" -type f); done; } | sort -u > "$list"
rsync -a --files-from="$list" "$repo/" "$host:$dir/"
q=""; for a in "$@"; do q+=" $(printf '%q' "$a")"; done
ssh "$host" "cd ~/$dir && PLATFORM=macos${MAC_ENV:+ $MAC_ENV}$q"
mkdir -p "$repo/build/macos"
rsync -a "$host:$dir/build/macos/" "$repo/build/macos/"
