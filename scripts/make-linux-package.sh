#!/usr/bin/env bash
# Wraps one game's Linux payload into the release zip: the same layout for all five games, and the AppImage's content
# (scripts/make-appimage.sh takes the zip's app/ folder as its AppDir).
#
#   scripts/make-linux-package.sh --game ut|unreal|ds9|khg|nab --arch amd64|arm64|x86 --payload DIR --top NAME --start NAME.sh \
#       --desktop "Name.desktop" --id <tag and commit> --out FILE.zip [--readme FILE] [--extra FILE ...]
#
# The payload holds our files only, laid out as the engine's folders expect them (System/UTPad.u, System64/UTPad.so ...): nothing
# that OldUnreal publishes may be in it (the check below stops at a file whose bytes are in an OldUnreal patch we know of). The
# first start downloads OldUnreal's patch, unpacks it and lays the payload over it (packaging/appimage/AppRun).
#
# The zip:
#   <top>/<start>.sh, <desktop>      what the player starts (the script runs app/AppRun; the .desktop file starts the script)
#   <top>/README.txt, <extra files>  the player's instructions, licenses; recomplauncher.json (--extra; the AppImage carries it too)
#   <top>/app/AppRun, game.conf, game.id, setup/{ou-setup.sh,oldunreal.manifest}, game/ (the payload, .ou-arch, .payload-id)
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; repo="$(cd "$here/.." && pwd)"
game=""; arch=""; payload=""; top=""; start=""; desktop=""; id=""; out=""; readme=""; extra=()
while [[ $# -gt 0 ]]; do
  case "$1" in
    --game) game="$2"; shift ;; --arch) arch="$2"; shift ;; --payload) payload="$2"; shift ;; --top) top="$2"; shift ;;
    --start) start="$2"; shift ;; --desktop) desktop="$2"; shift ;; --id) id="$2"; shift ;; --out) out="$2"; shift ;;
    --readme) readme="$2"; shift ;; --extra) extra+=("$2"); shift ;;
    -h|--help) sed -n '2,/^set -euo/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac; shift
done
for v in game arch payload top start desktop id out; do [[ -n "${!v}" ]] || { echo "--${v} is needed" >&2; exit 2; }; done
conf="$repo/packaging/appimage/$game.conf"; [[ -f "$conf" ]] || { echo "no $conf" >&2; exit 2; }
[[ -d "$payload" ]] || { echo "no payload folder $payload" >&2; exit 2; }

"$here/check-no-oldunreal.sh" "$payload"

stage="$(mktemp -d "${TMPDIR:-/tmp}/ou-package.XXXXXX")"; trap 'rm -rf "$stage"' EXIT
t="$stage/$top"; mkdir -p "$t/app/setup"
cp -a "$payload" "$t/app/game"
printf '%s\n' "$arch" > "$t/app/game/.ou-arch"; printf '%s\n' "$id" > "$t/app/game/.payload-id"
install -m 755 "$repo/packaging/appimage/AppRun" "$t/app/AppRun"
install -m 644 "$conf" "$t/app/game.conf"; printf '%s\n' "$game" > "$t/app/game.id"
install -m 644 "$repo/packaging/setup/ou-setup.sh" "$repo/packaging/setup/oldunreal.manifest" "$t/app/setup/"
cat > "$t/$start" <<START
#!/usr/bin/env bash
# Starts $top: the first start downloads OldUnreal's engine (app/AppRun explains).
here="\$(cd "\$(dirname "\$(readlink -f "\${BASH_SOURCE[0]}")")" && pwd)"
export OU_SELF="\$here/$start"
exec "\$here/app/AppRun" "\$@"
START
chmod 755 "$t/$start"
sel="${APP_LABEL:-$top}"
cat > "$t/$desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=$(sed -n 's/^APP_NAME="\(.*\)"/\1/p' "$conf" | head -1)
Comment=Needs your own copy of the game; the first start downloads OldUnreal's engine
Exec=sh -c "exec \\"\\\$(dirname \\"\\\$1\\")/$start\\"" sh %k
Icon=applications-games
StartupWMClass=$(sed -n 's/^APP_ID=\([^ #]*\).*/\1/p' "$conf" | head -1)
Terminal=false
Categories=Game;ActionGame;
DESKTOP
chmod 755 "$t/$desktop"
[[ -z "$readme" ]] || cp "$readme" "$t/README.txt"
for f in ${extra[@]+"${extra[@]}"}; do cp -a "$f" "$t/"; done
mkdir -p "$(dirname "$out")"; rm -f "$out"
( cd "$stage" && zip -X -y -q -r -9 "$out" "$top" )
echo "$(basename "$out"): $(find "$t" -type f | wc -l) files, $(du -h "$out" | cut -f1)"
