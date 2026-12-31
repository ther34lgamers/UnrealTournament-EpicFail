#!/bin/bash
# Unreal Tournament (OldUnreal 469e) on macOS: the app's start script (Contents/Resources/launch.sh, run by the app's
# launcher stub tools/macos/launcher.c), packaged by scripts/package-macos.sh.
#
# The engine keeps the player's settings, saves and data in ~/Library/Application Support/UT469e (the app's executables are
# patched to that name by package-macos.sh: OldUnreal's own app keeps "Unreal Tournament", and its settings would name our
# gamepad console, which that app does not have). The game's files come from the player's own Unreal Tournament folder
# (System with Botpack.u, Maps, Textures, Sounds, Music; CD, GOG and Steam installs, copied from a PC): remembered from an
# earlier start, found beside the app (a folder named UnrealTournament), taken from OldUnreal's app's folder
# (~/Library/Application Support/Unreal Tournament, when the data was copied there as OldUnreal's README says), or asked for.
# Its Textures, Sounds, Music and .unr maps are linked into the folder above, never copied or changed; its compressed maps
# (.unr.uz) are decompressed there once with the app's UCC. A player who copied the data into UT469e by hand is not asked.
#
#   open "Unreal Tournament.app" --args --choose-game-dir     forget the remembered folder and ask again
#   ... --game-dir=DIR                                        use the game files in DIR (and remember that folder)
# Every other argument goes to the engine.
#
# Each start also makes sure the settings use the gamepad (Console=UTPad.UTPadConsole, Engine.Engine) and leave the joystick
# to it (UseJoystick=False), as the Linux and Windows packages do.
#
# Under RecompLauncher (RECOMPLAUNCHER_DATA is set) all of this is in the folder it gives: <folder>/game, as on Windows and Linux.
# The engine finds its folder from HOME, so it gets HOME=<folder>/home, where Library/Application Support/UT469e is a link to
# <folder>/game. Nothing is asked: without a game folder it ends with 21. OU_PREPARE=1 (the setup app's --prepare) does everything
# but start the engine, with progress lines on standard output.
contents="$(cd "$(dirname "$0")/.." && pwd)"
appdir="$(dirname "$(dirname "$contents")")"   # the folder the app is in (the setup app, scripts/macos/ou-setup.sh, names its own: --app-dir)
. "$contents/Resources/progress.sh"             # the first start's window (tools/macos/progress.sh)
. "$contents/Resources/gamefolder.sh"           # valid, ci, lower (desktop/macos/gamefolder.sh)
engine="$contents/MacOS/UnrealTournament"; ucc="$contents/MacOS/UCC"
data="$HOME/Library/Application Support/UT469e"; oldunreal="$HOME/Library/Application Support/Unreal Tournament"
quiet=0; [[ "${OU_PREPARE:-0}" == 1 ]] && quiet=1  # no dialogs: a launcher shows what is printed
rl="${RECOMPLAUNCHER_DATA:-}"
if [[ -n "$rl" ]]; then
  quiet=1; data="$rl/game"; as="$rl/home/Library/Application Support"
  mkdir -p "$data" "$as" && ln -sfn ../../../game "$as/UT469e" || { echo "Cannot create $data." >&2; exit 1; }
fi
stamp="$data/System/MacGameFolder.txt"
TITLE="Unreal Tournament"

say() {
  [[ $quiet == 1 ]] && { echo "$1" >&2; return 0; }
  [[ -n "${UEM_TEST_INSERT:-}" ]] && { echo "dialog: ${1:-choose folder}" >&2; return 1; }   # (tests: no dialogs on the screen)
  osascript - "$1" >/dev/null 2>&1 <<'EOF' || echo "$1" >&2
on run argv
  display dialog (item 1 of argv) buttons {"OK"} default button 1 with title "Unreal Tournament" with icon caution
end run
EOF
}
# ask_choose <text>: true when the player wants to choose a folder
ask_choose() {
  [[ -n "${UEM_TEST_INSERT:-}" ]] && { echo "dialog: ${1:-choose folder}" >&2; return 1; }   # (tests: no dialogs on the screen)
  osascript - "$1" >/dev/null 2>&1 <<'EOF'
on run argv
  display dialog (item 1 of argv) buttons {"Quit", "Choose Folder…"} default button 2 cancel button 1 with title "Unreal Tournament"
end run
EOF
}
choose_folder() {
  [[ -n "${UEM_TEST_INSERT:-}" ]] && { echo "dialog: ${1:-choose folder}" >&2; return 1; }   # (tests: no dialogs on the screen)
  osascript -e 'POSIX path of (choose folder with prompt "Choose your Unreal Tournament folder (the one with System, Maps, Textures and Sounds)")' 2>/dev/null
}
choose=0; explicit=""; args=()
for a in "$@"; do
  case "$a" in
    --choose-game-dir) choose=1 ;;
    --game-dir=*) explicit="${a#--game-dir=}"; explicit="${explicit%/}" ;;
    --app-dir=*) appdir="${a#--app-dir=}" ;;
    -psn_*) ;;                                     # (old Finder's process serial number)
    *) args+=("$a") ;;
  esac
done
mkdir -p "$data/System" "$data/Maps" "$data/Textures" "$data/Sounds" "$data/Music" "$data/Save" || { say "Cannot create $data."; exit 1; }

# ---- the player's game folder
gamedir=""
if [[ -n "$explicit" ]]; then
  valid "$explicit" || { say "Your Unreal Tournament was not found in $explicit: choose its folder again (the one with $GAME_HINT)."; exit 21; }
  gamedir="$explicit"
elif [[ $choose == 0 && -f "$stamp" ]]; then gamedir="$(head -1 "$stamp")"; fi
if [[ -n "$gamedir" ]] && ! valid "$gamedir"; then gamedir=""; fi
manual=0
if [[ -z "$gamedir" && $quiet == 1 ]]; then say "No Unreal Tournament folder: choose the one with $GAME_HINT."; exit 21; fi
if [[ -z "$gamedir" && $choose == 0 ]]; then
  # data copied in by hand (OldUnreal's README): textures there that are not our links
  [[ -n "$(find "$data/Textures" -maxdepth 1 -type f -iname '*.utx' 2>/dev/null | head -1)" ]] && manual=1
  if [[ $manual == 0 ]]; then
    beside="$appdir/UnrealTournament"
    if valid "$beside"; then gamedir="$beside"; elif valid "$oldunreal"; then gamedir="$oldunreal"; fi
  fi
fi
if [[ -z "$gamedir" && $manual == 0 ]]; then
  ask_choose "This app needs your own Unreal Tournament (it has no game files).

Choose the folder it is in: the one with System, Maps, Textures and Sounds (from the CDs, GOG or Steam, copied from a PC).

Or put that folder beside this app, named UnrealTournament." || exit 1
  while :; do
    pick="$(choose_folder)" || exit 1
    pick="${pick%/}"
    valid "$pick" && { gamedir="$pick"; break; }
    ask_choose "That folder has no Unreal Tournament (System with Botpack.u, Maps, Textures, Sounds). Choose another?" || exit 1
  done
fi

# ---- link its data (again when the folder or this app changed)
version="$(cat "$contents/Resources/UTRelease.txt" 2>/dev/null | head -1)"
if [[ -n "$gamedir" && "$(cat "$stamp" 2>/dev/null)" != "$gamedir
$version" ]]; then
  prog 2 "Linking your game's files"
  for k in Textures Sounds Music Maps; do find "$data/$k" -maxdepth 1 -type l -delete 2>/dev/null; done
  link_kind() {   # link_kind <Kind> <extension>: every file of the game's <kind> folders, the first one of a name wins
    local kind="$1" ext="$2" src f b
    while IFS= read -r src; do
      for f in "$src"/*; do
        [[ -f "$f" ]] || continue
        b="$(basename "$f")"
        [[ "$(lower "$b")" == *."$ext" ]] || continue
        case "$(lower "$b")" in ladderfonts.utx|uwindowfonts.utx) continue ;; esac   # 469e has its own (OldUnreal's README)
        [[ -e "$data/$kind/$b" || -L "$data/$kind/$b" ]] || ln -s "$f" "$data/$kind/$b"
      done
    done < <(ci "$gamedir" "$kind")
  }
  link_kind Textures utx; link_kind Sounds uax; link_kind Music umx; link_kind Maps unr
  # the compressed maps that have no .unr yet: decompressed once (UCC writes them to the System folder above)
  todo=()
  while IFS= read -r -d '' f; do
    b="$(basename "$f" .uz)"; b="${b%.UZ}"
    [[ -e "$data/Maps/$b" ]] || todo+=("$f")
  done < <(ci "$gamedir" maps | while IFS= read -r m; do find "$m" -maxdepth 1 -type f -iname '*.unr.uz' -print0; done)
  if [[ ${#todo[@]} -gt 0 ]]; then
    failed=0; i=0
    for f in "${todo[@]}"; do
      b="$(basename "$f")"; b="${b%.*}"
      prog $(( 5 + i * 95 / ${#todo[@]} )) "Decompressing the maps (${i} of ${#todo[@]}, once)"; i=$((i + 1))
      ( [[ -z "$rl" ]] || export HOME="$rl/home"; cd "$contents/MacOS" && "$ucc" decompress "$f" ) >/dev/null 2>&1 < /dev/null 3>&-
      if [[ -s "$data/System/$b" ]]; then mv -f "$data/System/$b" "$data/Maps/$b"
      else rm -f "$data/System/$b"; failed=$((failed + 1)); echo "could not decompress $f" >&2; fi
    done
    if [[ "${OU_PREPARE:-0}" == 1 && $failed == ${#todo[@]} ]]; then   # (not one: the engine's tool does not run here)
      say "The setup did not finish: none of the $failed compressed maps could be decompressed."; exit 1
    fi
    [[ $failed == 0 ]] || say "$failed of ${#todo[@]} compressed maps could not be decompressed; the others are ready."
  fi
  printf '%s\n%s\n' "$gamedir" "$version" > "$stamp"
fi

# ---- settings. A renderer the Mac's engine does not have (Vulkan, offered by RecompLauncher's settings for Windows and Linux)
# becomes the default one: the engine would not start with it.
# The engine makes UnrealTournament.ini from the app's Default.ini at the first start; this makes it the same way first,
# so the lines below count from the first start.
#   the gamepad on: UTPad's console, the engine's own joystick reading off
#   the larger textures: a folder HDTextures beside the game files (docs/HD_TEXTURES.md; the full packages of
#   scripts/make-full-packages.sh have one) is linked in and named first in Paths (its Skins folder first of all: the HD mesh skins,
#   which UTPad's native module puts on the meshes in memory), as scripts/hd-install.sh writes them; taken out again when
#   the folder is gone
ini="$data/System/UnrealTournament.ini"
[[ -f "$ini" ]] || cp "$contents/MacOS/System/Default.ini" "$ini" 2>/dev/null
hd=0; skins=0; hddir="$(ci "${gamedir:-/nonexistent}" hdtextures | head -1)"
if [[ -n "$hddir" ]] && ls "$hddir"/*.utx >/dev/null 2>&1; then
  hd=1; [[ -d "$data/HDTextures" && ! -L "$data/HDTextures" ]] || ln -sfn "$hddir" "$data/HDTextures"
  ls "$hddir"/Skins/*.utx >/dev/null 2>&1 && skins=1
elif [[ -L "$data/HDTextures" ]]; then rm -f "$data/HDTextures"; fi
if [[ -f "$ini" ]]; then
  awk -v hd=$hd -v skins=$skins '
       { cr = ""; if (sub(/\r$/, "")) cr = "\r" }
       /^\[/ { s = $0 }
       { t = $0; gsub(/\\/, "/", t); if (index(t, "../HDTextures/")) next }
       s == "[Engine.Engine]" && /^Console=/ { $0 = "Console=UTPad.UTPadConsole" }
       s == "[Engine.Engine]" && /^(GameRenderDevice|WindowedRenderDevice|RenderDevice)=VulkanDrv\./ { sub(/=.*/, "=XOpenGLDrvEX.XOpenGLRenderDevice") }
       /^UseJoystick=/ { $0 = "UseJoystick=False" }
       { L[++n] = $0; C[n] = cr; if (!first && tolower($0) ~ /^paths=/) first = n }
       END {
         for (i = 1; i <= n; i++) {
           if (hd && i == first) {
             if (skins) print "Paths=../HDTextures/Skins/*.utx" C[i]
             print "Paths=../HDTextures/*.u" C[i]; print "Paths=../HDTextures/*.utx" C[i]
           }
           print L[i] C[i]
         } }' "$ini" > "$ini.mac" && { cmp -s "$ini.mac" "$ini" && rm -f "$ini.mac" || mv -f "$ini.mac" "$ini"; }
fi

[[ "${OU_PREPARE:-0}" == 1 ]] && exit 0         # (the setup app says that it is ready)
[[ -n "$rl" ]] && export HOME="$rl/home"        # (the engine's folder: above)
[[ -n "${UEM_TEST_INSERT:-}" ]] && export DYLD_INSERT_LIBRARIES="$UEM_TEST_INSERT"   # (tests: /bin/bash drops DYLD_ variables)
prog_done
exec "$engine" "${args[@]}"
