#!/usr/bin/env bash
# Unreal Tournament on OldUnreal's 469e patch: launcher of the Linux release package (scripts/package-release.sh) and of
# its AppImage (packaging/appimage/ut.conf). The package holds no game files: it plays the player's own Unreal Tournament.
#
#   ./UnrealTournament.sh [map or URL] [engine options]     no map = the game's own start (the intro, then the menu)
#   ./UnrealTournament.sh --game-dir=DIR [...]              use the Unreal Tournament folder DIR and remember it
#   ./UnrealTournament.sh --choose-game-dir [...]           forget the remembered folder and ask again
#   ./UnrealTournament.sh --renderer=xopengl|opengl|vulkan  set the render device (also: Options > Preferences > Video)
#   ./UnrealTournament.sh --no-gamepad                      the game's own console instead of the gamepad's (UTPad) from now on
#   ./UnrealTournament.sh --reset-settings                  new settings files from 469e's defaults (the old ones are kept as .bak)
#   ./UnrealTournament.sh --where                           print the folders in use and stop
#
# The player's Unreal Tournament folder (System with Botpack.u, Maps, Textures, Sounds, Music; CD, GOG and Steam installs; folder
# names in any case) is, in this order: --game-dir; UT_DIR; a folder "UnrealTournament" beside this package or inside it, or the
# folder this package was extracted into; the folder remembered from an earlier start (~/.config/UnrealTournament-469e/game-dir);
# else the launcher asks (a folder dialog, or a prompt in a terminal). The install is only read, never written to.
#
# Everything written lives in ~/.local/share/UnrealTournament-469e (XDG_DATA_HOME):
#   run/                  the folder the engine runs in, laid out as 469e expects and rebuilt at every start: real folders whose
#                         files are symbolic links into this package and into the install; the engine executables and its ini
#                         templates are copies (the engine finds its folder from its own path)
#     System64|SystemARM64  the engine (links), ut-bin-*, ucc-bin-* (copies); the engine's log UnrealTournament.log
#     System              469e's packages and UTPad, then the install's packages and texts that 469e does not replace;
#                         UnrealTournament.ini and User.ini: the settings (real files, from 469e's Default.ini / DefUser.ini once)
#     Textures            <install>/HDTextures (an HD texture pack, if there is one: docs/HD_TEXTURES.md) and its Skins
#                         folder first, then 469e's, then the install's; the pack's NabNrm_*.u normal maps go to System
#     Maps                the install's .unr maps and maps/ below
#     Sounds, Music       the install's; SystemLocalized, Help, Web: 469e's; Cache, Save, Screenshots etc.: the engine's own
#   maps/                 the install's compressed maps (.unr.uz, as the CDs and the bonus packs ship them) decompressed with the
#                         engine's own "ucc decompress", once (the first start takes a minute or two for it)
#   launcher.log          what the engine printed at its last start
#
# Under RecompLauncher (RECOMPLAUNCHER_DATA is set) all of this is in the folder it gives, and run/ is named game/, as the Windows
# package names it; nothing is asked and no window is shown. OU_SETTINGS_ONLY=1 (AppRun --prepare, its setup step) builds the run
# folder, decompresses the maps ("progress <0-1> <text>" lines on descriptor 3) and makes the settings, and stops before the game.
# A file the player puts into run/ (a mod's package in run/System, a map in run/Maps) is a real file and stays.
set -uo pipefail
APP_NAME="Unreal Tournament"; APP_ID=UnrealTournament-469e
root="$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")" && pwd)"
case "${UT_ARCH:-$(uname -m)}" in      # (UT_ARCH: the ARM64 package under qemu-user, scripts/release-test.sh)
  x86_64|amd64)  bindir=System64;    arch=amd64 ;;
  aarch64|arm64) bindir=SystemARM64; arch=arm64 ;;
  *) bindir=""; arch="" ;;
esac
exe="ut-bin-$arch"; ucc="ucc-bin-$arch"
state="${XDG_DATA_HOME:-$HOME/.local/share}/$APP_ID"; run="$state/run"; mapstore="$state/maps"
cfgdir="${XDG_CONFIG_HOME:-$HOME/.config}/$APP_ID"; saved="$cfgdir/game-dir"
rl=0
if [[ -n "${RECOMPLAUNCHER_DATA:-}" ]]; then rl=1; state="$RECOMPLAUNCHER_DATA"; run="$state/game"; mapstore="$state/maps"; cfgdir="$state"; saved="$cfgdir/game-dir"; fi
only="${OU_SETTINGS_ONLY:-0}"
NL=$'\n'

# ------------------------------------------------------------------ messages (as packaging/appimage/AppRun)
interactive() { [[ -t 0 && -t 2 ]]; }                       # started from a terminal, not by a double-click
say() {
  echo "$1" >&2
  [[ $rl == 1 || $only == 1 ]] && return 0                  # (a launcher shows what is printed)
  interactive && return 0
  if command -v zenity >/dev/null 2>&1; then zenity --error --title="$APP_NAME" --no-wrap --text="$1" 2>/dev/null
  elif command -v kdialog >/dev/null 2>&1; then kdialog --title "$APP_NAME" --error "$1" 2>/dev/null
  elif command -v xmessage >/dev/null 2>&1; then xmessage -center "$1" 2>/dev/null
  elif command -v notify-send >/dev/null 2>&1; then notify-send "$APP_NAME" "$1"
  fi
}
ask_yes() {
  if interactive; then local a; read -r -p "$1 [Y/n] " a; [[ -z "$a" || "$a" == [yY]* ]]; return; fi
  if command -v zenity >/dev/null 2>&1; then zenity --question --title="$APP_NAME" --no-wrap --text="$1" 2>/dev/null
  elif command -v kdialog >/dev/null 2>&1; then kdialog --title "$APP_NAME" --yesno "$1" 2>/dev/null
  else return 1; fi
}
pick_folder() {
  if interactive; then
    local d; read -r -e -p "Your Unreal Tournament folder (the one with System, Maps, Textures, Sounds): " d || return 1
    [[ -n "$d" ]] || return 1; d="${d/#\~/$HOME}"; printf '%s\n' "$d"
  elif command -v zenity >/dev/null 2>&1; then
    zenity --file-selection --directory --title="Choose your Unreal Tournament folder (System, Maps, Textures, Sounds)" 2>/dev/null
  elif command -v kdialog >/dev/null 2>&1; then
    kdialog --title "Choose your Unreal Tournament folder (System, Maps, Textures, Sounds)" --getexistingdirectory "$HOME" 2>/dev/null
  else return 1; fi
}

# ------------------------------------------------------------------ the install
# subdirs <dir> <name>: every folder of <dir> named <name> in any case (a GOTY install has both "Maps" and "maps")
subdirs() { find -L "$1" -mindepth 1 -maxdepth 1 -type d -iname "$2" 2>/dev/null | LC_ALL=C sort; }
is_install() {   # <dir>: an Unreal Tournament install (retail packages and the data folders)
  local d="$1" s ok=1
  [[ -d "$d" ]] || return 1
  while IFS= read -r s; do [[ -n "$s" && -n "$(find -L "$s" -maxdepth 1 -iname botpack.u -print -quit 2>/dev/null)" ]] && ok=0; done < <(subdirs "$d" System)
  [[ $ok == 0 && -n "$(subdirs "$d" Maps)" && -n "$(subdirs "$d" Textures)" && -n "$(subdirs "$d" Sounds)" ]]
}
resolve() {      # <dir>: prints the install it is or holds (its folder "UnrealTournament")
  local d
  for d in "$1" "$1/UnrealTournament"; do
    d="$(cd "$d" 2>/dev/null && pwd)" || continue
    is_install "$d" && { printf '%s\n' "$d"; return 0; }
  done
  return 1
}

explicit=""; choose=0; where=0; renderer=""; reset=0; pad=1; args=()
while [[ $# -gt 0 ]]; do
  case "$1" in
    --game-dir=*) explicit="${1#*=}" ;;
    --game-dir) explicit="${2:-}"; shift ;;
    --choose-game-dir) choose=1 ;;
    --renderer=*) renderer="${1#*=}" ;;
    --reset-settings) reset=1 ;;
    --no-gamepad) pad=0 ;;
    --where) where=1 ;;
    -h|--help) sed -n '2,/^# Everything written/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0 ;;
    *) args+=("$1") ;;
  esac
  shift
done
case "${renderer,,}" in
  "") device="" ;;
  xopengl|xgl) device=XOpenGLDrv.XOpenGLRenderDevice ;;
  opengl|gl)   device=OpenGLDrv.OpenGLRenderDevice ;;
  vulkan|vk)   device=VulkanDrv.VulkanRenderDevice ;;
  *) say "Unknown renderer \"$renderer\": xopengl, opengl or vulkan."; exit 1 ;;
esac

if [[ -z "$bindir" || ! -x "$root/$bindir/$exe" ]]; then
  say "This package has no engine for this computer ($(uname -m)).
The Linux packages are for x86-64 (linux-amd64) and ARM64 (linux-arm64): use the matching one, extracted with its folders."
  exit 1
fi

gamedir=""
remember() { mkdir -p "$cfgdir" && printf '%s\n' "$1" > "$saved"; }
NOTFOUND="It must be the folder with System (Botpack.u in it), Maps, Textures and Sounds."
if [[ -n "$explicit" ]]; then
  gamedir="$(resolve "$explicit")" || { say "No Unreal Tournament was found in the folder given with --game-dir:$NL$explicit$NL$NL$NOTFOUND"; exit 1; }
  remember "$gamedir"
elif [[ -n "${UT_DIR:-}" ]]; then
  gamedir="$(resolve "$UT_DIR")" || { say "No Unreal Tournament was found in UT_DIR:$NL$UT_DIR$NL$NL$NOTFOUND"; exit 1; }
fi
[[ $choose == 1 ]] && rm -f "$saved"
if [[ -z "$gamedir" ]]; then
  # (the package's own folder is no install: it has 469e's System and Textures but no Maps and Sounds)
  gamedir="$(resolve "$root/..")" || gamedir="$(resolve "$root")" || gamedir=""
  if [[ -z "$gamedir" && -f "$saved" ]]; then gamedir="$(resolve "$(head -1 "$saved")")" || gamedir=""; fi
fi
if [[ -z "$gamedir" && ( $rl == 1 || $only == 1 ) ]]; then say "Your Unreal Tournament was not found: choose its folder again."; exit 21; fi
while [[ -z "$gamedir" ]]; do
  interactive || command -v zenity >/dev/null 2>&1 || command -v kdialog >/dev/null 2>&1 || {
    say "Your Unreal Tournament was not found.$NL${NL}Put its folder beside this one, named UnrealTournament:$NL$(dirname "$root")/UnrealTournament$NL${NL}or start with --game-dir=<your Unreal Tournament folder>."; exit 1; }
  if ! interactive; then
    ask_yes "This package needs your own Unreal Tournament (it has no game files).$NL${NL}Choose the folder it is in (the one with System, Maps, Textures, Sounds)?$NL${NL}(Or put that folder beside this one, named UnrealTournament.)" || exit 1
  else echo "This package needs your own Unreal Tournament; none was found beside it ($(dirname "$root")/UnrealTournament)."; fi
  d="$(pick_folder)" || exit 1
  if gamedir="$(resolve "$d")"; then remember "$gamedir"
  else gamedir=""; ask_yes "That folder has no Unreal Tournament (System with Botpack.u, Maps, Textures, Sounds).${NL}Choose another?" || exit 1; fi
done

if [[ $where == 1 ]]; then
  printf 'Unreal Tournament: %s\nSettings etc:      %s\nSettings files:    %s\nRemembered:        %s\n' "$gamedir" "$state" "$run/System/UnrealTournament.ini, User.ini" \
    "$( [[ -f "$saved" ]] && head -1 "$saved" || echo '-')"
  exit 0
fi

missing=""
ldc="$(command -v ldconfig || ls /sbin/ldconfig /usr/sbin/ldconfig 2>/dev/null | head -1)"   # not on a user's PATH on Debian
if [[ -n "$ldc" && -z "${QEMU_LD_PREFIX:-}" ]]; then      # (under qemu-user the host's list says nothing about the engine's libraries)
  libs="$("$ldc" -p 2>/dev/null)"
  for lib in libSDL2-2.0.so.0 libopenal.so.1; do [[ "$libs" == *"$lib"* ]] || missing+=" $lib"; done
fi
if [[ -n "$missing" ]]; then
  say "Missing system libraries:$missing

Install SDL2 and OpenAL with your package manager, for example:
  Debian/Ubuntu: sudo apt install libsdl2-2.0-0 libopenal1
  Fedora:        sudo dnf install SDL2 openal-soft
  Arch:          sudo pacman -S sdl2 openal"
  exit 1
fi

# ------------------------------------------------------------------ the run folder
engine="${run:?}/${bindir:?}"
mkdir -p "$engine" "$run/System" "$run/Textures" "$run/Maps" "$run/Sounds" "$run/Music" "$run/Cache" "$mapstore" ||
  { say "Could not create $run"; exit 1; }
# One start builds it; a second game started while one runs (a server and a client) uses the folder as it is.
build=1
if command -v flock >/dev/null 2>&1; then exec 8>"$state/.run.lock"; flock -n 8 || build=0; fi

declare -A taken=() batch=()
# farm <folder in run> <extensions, space separated, lower case; "" = every file> <source folder>...: links the sources' files
# into the folder. A name taken once (compared without case, as the engine's package names are; the retail install has BotPack.u
# where 469e has Botpack.u) is not taken again, so earlier sources win; a real file in the run folder wins over all.
farm() {
  local dst="$1" exts="$2" src f b low e ok; shift 2
  for src in "$@"; do
    [[ -n "$src" && -d "$src" ]] || continue
    while IFS= read -r -d '' f; do
      b="${f##*/}"; low="${b,,}"
      if [[ -n "$exts" ]]; then ok=0; for e in $exts; do [[ "$low" == *".$e" ]] && ok=1; done; [[ $ok == 1 ]] || continue; fi
      [[ -n "${taken[$dst/$low]:-}" ]] && continue
      taken[$dst/$low]=1
      [[ -e "$run/$dst/$b" ]] && continue
      batch[$dst]+="$f"$'\n'
    done < <(find -L "$src" -mindepth 1 -maxdepth 1 -type f -print0 2>/dev/null | LC_ALL=C sort -z)
  done
}
flush() {        # makes the links collected by farm: one ln per folder
  local dst files
  for dst in "${!batch[@]}"; do
    mapfile -t files <<< "${batch[$dst]%$'\n'}"
    ln -s -t "$run/$dst" -- "${files[@]}" || { say "Could not set up the game's files in $run/$dst"; exit 1; }
  done
  batch=()
}
ini_set() {      # <file> <section> <key> <value>: sets the key (its first line in the section, else a new line at the section's end)
  local tmp; tmp="$(mktemp)" || return 1
  awk -v sec="[$2]" -v key="$3" -v val="$4" '
    function emit() { if (insec && !done) { print key "=" val eol; done = 1 } }
    { line = $0; eol = ""; if (sub(/\r$/, "", line)) eol = "\r" }
    line ~ /^\[/ { emit(); insec = (tolower(line) == tolower(sec)); if (insec) seen = 1; print; next }
    insec && !done && tolower(substr(line, 1, length(key) + 1)) == tolower(key "=") { print key "=" val eol; done = 1; next }
    { print }
    END { if (insec && !done) print key "=" val eol; else if (!seen) { print "[" substr(sec, 2, length(sec) - 2) "]" eol; print key "=" val eol } }
  ' "$1" > "$tmp" && cat "$tmp" > "$1"; rm -f "$tmp"
}

uz_pending=()
if [[ $build == 1 ]]; then
  # a) drop what the last start linked and copied; real files (settings, logs, the cache, the player's additions) stay
  find "$run" -type l -delete
  for f in "$engine"/*-bin-* "$engine/Default.ini" "$engine/DefUser.ini"; do [[ -f "$f" ]] && rm -f "$f"; done
  # b) the engine: links, except the executables and ini templates
  for f in "$root/$bindir"/*; do
    b="${f##*/}"
    case "$b" in
      ut-bin|ucc-bin) ;;                                  # (links to the two below: made again here)
      *-bin-*|*.ini) cp -pL "$f" "$engine/$b" || { say "Could not write to $engine"; exit 1; } ;;
      *) [[ -e "$engine/$b" ]] || ln -s "$f" "$engine/$b" ;;
    esac
  done
  ln -sf "$exe" "$engine/ut-bin"; ln -sf "$ucc" "$engine/ucc-bin"
  for d in SystemLocalized Help Web; do [[ -d "$root/$d" && ! -e "$run/$d" ]] && ln -s "$root/$d" "$run/$d"; done
  # c) the packages: 469e's, then the install's; an HD texture pack before both
  mapfile -t sysdirs < <(subdirs "$gamedir" System); mapfile -t texdirs < <(subdirs "$gamedir" Textures)
  mapfile -t mapdirs < <(subdirs "$gamedir" Maps);   mapfile -t hddirs < <(subdirs "$gamedir" HDTextures)
  mapfile -t snddirs < <(subdirs "$gamedir" Sounds); mapfile -t musdirs < <(subdirs "$gamedir" Music)
  farm System "" "$root/System"
  farm System "u int det est frt itt rut txt uxx" "${sysdirs[@]}"
  farm System "u int" "${hddirs[@]}"                    # an HD pack's own packages (the NabNrm normal maps)
  hdskins=(); for d in "${hddirs[@]}"; do while IFS= read -r x; do [[ -n "$x" ]] && hdskins+=("$x"); done < <(subdirs "$d" Skins); done
  farm Textures "utx" "${hdskins[@]}" "${hddirs[@]}" "$root/Textures" "${texdirs[@]}"
  farm Sounds "uax" "${snddirs[@]}"; farm Music "umx" "${musdirs[@]}"
  farm Maps "unr" "${mapdirs[@]}" "$mapstore"
  flush
  # d) the compressed maps that have no .unr yet
  for d in "${mapdirs[@]}"; do
    while IFS= read -r -d '' f; do
      b="${f##*/}"; b="${b%.*}"; low="${b,,}"                # AS-Frigate.unr
      [[ -n "${taken[Maps/$low]:-}" ]] && continue
      taken[Maps/$low]=1; uz_pending+=("$f")
    done < <(find -L "$d" -mindepth 1 -maxdepth 1 -type f -iname '*.unr.uz' -print0 2>/dev/null | LC_ALL=C sort -z)
  done
fi

if [[ ${#uz_pending[@]} -gt 0 ]]; then
  total=${#uz_pending[@]}; n=0; failed=0
  echo "Decompressing $total maps of $gamedir into $mapstore (once) ..." >&2
  bar=0
  if [[ $rl == 0 && $only == 0 ]] && ! interactive && [[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]] && command -v zenity >/dev/null 2>&1; then
    exec 7> >(zenity --progress --title="$APP_NAME" --text="Decompressing the maps (once) ..." --percentage=0 --auto-close --no-cancel 2>/dev/null); bar=1
  fi
  for f in "${uz_pending[@]}"; do
    b="${f##*/}"; b="${b%.*}"; n=$((n + 1))
    # (the last of AppRun's six steps)
    [[ $only == 1 ]] && { awk -v n="$n" -v t="$total" 'BEGIN { printf "progress %.3f Decompressing the maps (%d of %d)\n", 0.835 + 0.155 * n / t, n, t }' >&3; } 2>/dev/null
    [[ -e "$engine/$b" ]] && rm -f "$engine/$b"
    # ucc writes the map into its own folder; -nohomedir: nothing goes to ~/.utpg
    ( cd "$engine" && "./$ucc" decompress "$f" -nohomedir ) >/dev/null 2>&1 < /dev/null
    if [[ -s "$engine/$b" ]] && mv "$engine/$b" "$mapstore/$b"; then ln -s "$mapstore/$b" "$run/Maps/$b" 2>/dev/null
    else [[ -e "$engine/$b" ]] && rm -f "$engine/$b"; failed=$((failed + 1)); echo "could not decompress $f" >&2; fi
    [[ $bar == 1 ]] && { echo $((n * 100 / total)) >&7; echo "# Decompressing the maps (once): $n of $total" >&7; } 2>/dev/null
    interactive && printf '\r  %d of %d' "$n" "$total" >&2
  done
  [[ $bar == 1 ]] && exec 7>&-
  interactive && echo >&2
  echo "Maps decompressed: $((total - failed)) of $total" >&2
  for f in ucc.log UnrealTournament.ini User.ini; do [[ -f "$engine/$f" ]] && rm -f "$engine/$f"; done      # ucc's own start left them there
fi

# ------------------------------------------------------------------ the settings
ini="$run/System/UnrealTournament.ini"; userini="$run/System/User.ini"
if [[ $reset == 1 ]]; then for f in "$ini" "$userini"; do [[ -f "$f" ]] && mv -f "$f" "$f.bak"; done; fi
if [[ ! -f "$ini" ]]; then
  cp "$root/$bindir/Default.ini" "$ini" && chmod 644 "$ini" || { say "Could not create $ini"; exit 1; }
  # 469e's defaults, except: the window system (469e's template names the Windows one and the engine corrects it at each start);
  # the render device (the template's OpenGLDrv is the old fixed-function renderer: XOpenGL on PCs, OpenGL stays on ARM64, where
  # many boards lack the OpenGL 3.3 / ES 3.1 that XOpenGL needs)
  ini_set "$ini" Engine.Engine ViewportManager SDLDrv.SDLClient
  [[ -z "$device" && "$arch" == amd64 ]] && device=XOpenGLDrv.XOpenGLRenderDevice
fi
# The gamepad (UTPad: Mod > Gamepad) is the game's console class, and the engine's own joystick reading is off so that the pad
# is not read twice. Checked at every start (the files are written only when a value differs); --no-gamepad puts the game's
# own console back, and it stays until a start without that option.
ini_get() { awk -v sec="[$2]" -v key="$3" '{ sub(/\r$/, "") } /^\[/ { insec = (tolower($0) == tolower(sec)); next }
  insec && tolower(substr($0, 1, length(key) + 1)) == tolower(key "=") { print substr($0, length(key) + 2); exit }' "$1"; }
ini_want() { [[ "$(ini_get "$1" "$2" "$3")" == "$4" ]] || ini_set "$1" "$2" "$3" "$4"; }
if [[ $pad == 1 ]]; then
  ini_want "$ini" Engine.Engine Console UTPad.UTPadConsole
  ini_want "$ini" SDLDrv.SDLClient UseJoystick False
elif [[ "$(ini_get "$ini" Engine.Engine Console)" == UTPad.UTPadConsole ]]; then ini_set "$ini" Engine.Engine Console UTMenu.UTConsole
fi
[[ -f "$userini" ]] || { cp "$root/$bindir/DefUser.ini" "$userini" && chmod 644 "$userini"; } || { say "Could not create $userini"; exit 1; }
if [[ -n "$device" ]]; then for k in GameRenderDevice WindowedRenderDevice RenderDevice; do ini_set "$ini" Engine.Engine "$k" "$device"; done; fi

if [[ $rl == 1 || $only == 1 ]]; then mkdir -p "$run/Save"; fi        # (where the engine saves: backups know the folder from the start)
[[ $only == 1 ]] && exit 0                                  # (AppRun --prepare: everything is made, the game is not started)

# ------------------------------------------------------------------ run
cd "$engine" || exit 1
# (-nohomedir first: with no map the first word is taken for the map, and "ini=..." is no map)
"./$exe" -nohomedir "${args[@]}" "ini=$ini" "userini=$userini" > "$state/launcher.log" 2>&1
code=$?
if [[ $code -ne 0 ]]; then
  say "Unreal Tournament stopped with an error (exit code $code).
The logs are $engine/UnrealTournament.log and $state/launcher.log"
fi
exit $code
