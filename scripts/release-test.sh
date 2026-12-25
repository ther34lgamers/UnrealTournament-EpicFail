#!/usr/bin/env bash
# A release zip or AppImage as a player starts it for the first time: unpacked into a fresh folder, with its own HOME, in a
# private display (Xvfb, Mesa's software OpenGL, no sound device); the launcher prepares the game and starts a map. The player's
# own settings (~/.local/share, ~/.config, ~/.wine) and the install are never written to: the test compares the install's files
# before and after.
#
#   scripts/release-test.sh <zip or AppImage> [seconds] [name] [map]
#       seconds: how long the map runs, counted from the engine's start (default 40; 150 for ARM64, 60 for Windows); map: default DM-Deck16][
#       UT_DIR: the install (default ~/Games/UnrealTournament); SHOTS: seconds at which the screen is saved (default "20 35")
#       KEYS: "<second>:<key> ..." pressed with xdotool (Windows default: through 469e's first-start dialog); <second>:click@<x>,<y>
#       clicks the left mouse button there (screen pixels); <second>:move@<x>,<y> only moves the mouse (an open menu bar opens
#       the menu under it); <second>:type@<text> types
#       the text, _ for a space (e.g. "25:grave 26:type@menucmd_2_0 28:Return": Options > Preferences)
#       RT_ARGS: more launcher arguments (--renderer=opengl); RT_KEEP=1: keep the folder of the last run of that name (a second
#       start: the settings stay, no map is decompressed again)
#   -> build/ut/release-test/<name>/ (the unpacked release, home/), build/shots/ut-<name>-<s>.png, build/shots/ut-<name>.log
#   exit 0 when every check holds: "Bound to UTPad.so" (.dll), the map loaded, no "Critical" in the engine's log, the gamepad's
#   console and UseJoystick=False in the settings, the install unchanged
#
# Linux x86-64 (zip, AppImage): the launcher finds the install (--game-dir), decompresses its maps and starts the map.
#
# linux-arm64 runs under qemu-user (binfmt_misc) with QEMU_SYSROOT (default build/sysroot-arm64, an ARM64 glibc root with SDL 2
# and OpenAL: scripts/fetch-deps.sh) as its library root. That root has no OpenGL: the ARM64 engine loads the map, binds
# UTPad.so and opens its window, then stops at "Failed loading libGL.so.1". So for ARM64 the test covers the launcher, the ARM64
# ucc decompressing the maps and the ARM64 engine up to the render device; the one Critical allowed is that libGL one, and
# there are no pictures. The ARM64 AppImage's runtime does not start under qemu-user (binfmt does not take an AppImage's ELF
# header), so its image is unpacked (unsquashfs) and its AppRun started: everything but the runtime's mount.
#
# windows-x86 runs under Wine in its own prefix (home/.wine). The player's folder is made as a player makes it, without writing
# to the install: the zip extracted into an empty folder, then the install's files the zip does not have added as symbolic links
# (names compared without case, "maps" merged into "Maps"); the install's ini files are left out, so the settings start from
# 469e's Default.ini (RT_WIN_INI=1 copies them instead: the launcher then changes the player's existing settings file). Then
# "Unreal Tournament.exe" <map>.
set -uo pipefail
GAME_FOLDER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
repo="$GAME_FOLDER"; [[ "$(basename "$(dirname "$GAME_FOLDER")")" == games && -f "$GAME_FOLDER/../../tools/uepkg.py" ]] && repo="$(cd "$GAME_FOLDER/../.." && pwd)"
in="$(readlink -f "${1:?usage: $0 <zip or AppImage> [seconds] [name] [map]}")"
name="${3:-$(basename "$in" | sed -E 's/^UnrealTournament-469e-//; s/\.(zip|AppImage)$/-\1/')}"; map="${4:-DM-Deck16][}"
game="${UT_DIR:-$HOME/Games/UnrealTournament}"
[[ -d "$game" ]] || { echo "no Unreal Tournament install at $game (UT_DIR)" >&2; exit 2; }
arm=0; [[ "$(basename "$in")" == *arm64* ]] && arm=1
win=0; [[ "$(basename "$in")" == *windows-*.zip ]] && win=1
secs="${2:-$([[ $arm == 1 ]] && echo 150 || { [[ $win == 1 ]] && echo 60 || echo 40; })}"
if [[ $arm == 1 ]]; then
  sr="${QEMU_SYSROOT:-$repo/build/sysroot-arm64}"
  [[ -f "$sr/lib/aarch64-linux-gnu/libc.so.6" || -f "$sr/usr/lib/aarch64-linux-gnu/libc.so.6" ]] || { echo "no ARM64 glibc root at $sr (QEMU_SYSROOT)" >&2; exit 2; }
  [[ -e /proc/sys/fs/binfmt_misc/qemu-aarch64 ]] || { echo "qemu-aarch64 is not registered with binfmt_misc" >&2; exit 2; }
  export UT_ARCH=aarch64 QEMU_LD_PREFIX="$sr"
fi
dir="$repo/build/ut/release-test/${name:?}"
keep=0; [[ "${RT_KEEP:-0}" == 1 && -d "$dir/home" ]] && keep=1
[[ $keep == 0 && -d "$dir" ]] && find "$dir" -depth -delete
mkdir -p "$dir/home" "$repo/build/shots"
shot="$repo/build/shots/ut-$name"; for f in "$shot"-*.png "$shot"-*.xwd "$shot.log"; do [[ -f "$f" ]] && find "$f" -delete; done
state="$dir/home/.local/share/UnrealTournament-469e"
listing() { ( cd "$game" && find -L . -printf '%p %s %T@ %y\n' | LC_ALL=C sort ); }
listing > "$dir/install-before.txt"
real_state="${XDG_DATA_HOME:-$HOME/.local/share}/UnrealTournament-469e"; real_before="$(ls -la --time-style=full-iso "$real_state" 2>&1 | md5sum)"

if [[ $win == 1 ]]; then
  pf="$dir/UnrealTournament"
  if [[ $keep == 0 ]]; then
    mkdir -p "$pf"; ( cd "$pf" && unzip -q "$in" )
    python3 -I - "$game" "$pf" "${RT_WIN_INI:-0}" <<'PY'
import os, shutil, sys
game, pf, ini = sys.argv[1], sys.argv[2], sys.argv[3] == "1"
n = c = 0
for d in sorted(os.listdir(game)):
    src = os.path.join(game, d)
    if not os.path.isdir(src): continue
    have = {x.lower(): x for x in os.listdir(pf)}
    dst = os.path.join(pf, have.get(d.lower(), d)); os.makedirs(dst, exist_ok=True)
    names = {x.lower() for x in os.listdir(dst)}
    for f in sorted(os.listdir(src)):
        a = os.path.join(src, f)
        if not os.path.isfile(a) or f.lower() in names: continue
        low = f.lower()
        if low.endswith((".ini", ".log")):
            if ini and low.endswith(".ini"): shutil.copyfile(a, os.path.join(dst, f)); c += 1; names.add(low)
            continue
        os.symlink(a, os.path.join(dst, f)); names.add(low); n += 1
print("player's folder: the zip, %d files of the install linked, %d ini files copied" % (n, c))
PY
  fi
  # (the test stops the engine with a kill, which leaves Running.ini: the next start would open in 469e's recovery dialog)
  [[ -f "$pf/System/Running.ini" ]] && find "$pf/System/Running.ini" -delete
  start=(wine "$pf/Unreal Tournament.exe" ${RT_ARGS:-})
elif [[ "$in" == *.zip ]]; then ( cd "$dir" && unzip -q -o "$in" ); start=("$dir/UnrealTournament-469e/UnrealTournament.sh" "--game-dir=$game" ${RT_ARGS:-})
elif [[ $arm == 1 ]]; then
  [[ -d "$dir/AppDir" ]] || unsquashfs -q -o "$(stat -c %s "$repo/build/tools/appimage-runtime/runtime-aarch64")" -d "$dir/AppDir" "$in" > /dev/null
  start=("$dir/AppDir/AppRun" "--game-dir=$game" ${RT_ARGS:-})
else cp "$in" "$dir/"; chmod +x "$dir/$(basename "$in")"; start=("$dir/$(basename "$in")" "--game-dir=$game" ${RT_ARGS:-}); fi
SHOTS="${SHOTS:-$([[ $win == 1 ]] && echo "12 35 55" || echo "20 35")}"
# Windows: 469e's own first-start dialog comes first (video device, sound, mouse input, "Run!"): OpenGL is picked (three down
# from Direct3D 11, which Wine does not run here) and every page confirmed. Times count from the engine's start.
[[ $win == 1 ]] && KEYS="${KEYS:-6:Down 7:Down 8:Down 10:Return 13:Return 16:Return 19:Return 22:Return}"
inner="$dir/inner.sh"
cat > "$inner" <<'INNER'
unset WAYLAND_DISPLAY DBUS_SESSION_BUS_ADDRESS XDG_SESSION_TYPE XDG_CURRENT_DESKTOP XDG_DATA_HOME XDG_CONFIG_HOME XDG_CACHE_HOME UT_DIR
export HOME="$DIR/home" XDG_RUNTIME_DIR="$(mktemp -d)" SDL_VIDEODRIVER=x11 SDL_AUDIODRIVER=dummy ALSOFT_DRIVERS=null
export LIBGL_ALWAYS_SOFTWARE=1 __GLX_VENDOR_LIBRARY_NAME=mesa __EGL_VENDOR_LIBRARY_FILENAMES=/usr/share/glvnd/egl_vendor.d/50_mesa.json
# Wine: its own prefix under the test's HOME, no sound drivers (else the engine can stall), no Mono/Gecko install dialogs.
# Vulkan from Mesa's software driver only: Wine's desktop process loads every Vulkan driver, and one for a graphics card that
# does not answer hangs it (seen 2026-12-03 with a faulted NVIDIA card: no prefix was ever made). LIBGL_ALWAYS_SOFTWARE is
# taken out for Wine: with it Mesa's EGL never returns from Wine's device query (same day); Mesa's GLX in Xvfb is llvmpipe anyway.
export WINEPREFIX="$HOME/.wine" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=;winealsa.drv,winepulse.drv,wineoss.drv=d"
export VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json
[[ "$1" == wine ]] && unset LIBGL_ALWAYS_SOFTWARE
: > "$SHOT.log"
"$@" >> "$SHOT.log" 2>&1 < /dev/null &
PID=$!; T0=$(date +%s)
# this test's engine only (its HOME in the environment): never a game the player has open
mine() { local p; for p in $(pgrep -f "$ENGINE_PATTERN"); do tr '\0' '\n' < /proc/$p/environ 2>/dev/null | grep -qxF "HOME=$DIR/home" && echo $p; done; }
alive() { kill -0 $PID 2>/dev/null || [[ -n "$(mine)" ]]; }
# timed from the engine's start (the first start decompresses the maps before that)
for i in $(seq 1800); do sleep 1; alive || break; [[ -n "$(mine)" ]] && break; done
echo "engine started after $(( $(date +%s) - T0 )) s" >> "$SHOT.log"
for k in $KEYS; do
  IFS=: read -r at key <<< "$k"
  case "$key" in
    click@*) xy="${key#click@}"; ( sleep "$at"; xdotool mousemove "${xy%,*}" "${xy#*,}" sleep 0.4 click 1 ) 2>/dev/null & ;;
    move@*) xy="${key#move@}"; ( sleep "$at"; xdotool mousemove "${xy%,*}" "${xy#*,}" ) 2>/dev/null & ;;
    type@*) txt="${key#type@}"; ( sleep "$at"; xdotool type --delay 60 "${txt//_/ }" ) 2>/dev/null & ;;
    *) ( sleep "$at"; xdotool key "$key" ) 2>/dev/null & ;;
  esac
done
for t in $(seq "$SECS"); do sleep 1; [[ -n "$(mine)" ]] || break; [[ " $SHOTS " == *" $t "* ]] && xwd -root -silent > "$SHOT-$t.xwd" 2>/dev/null; done
if [[ -n "$(mine)" ]]; then echo "still running after $SECS s: stopped by the test" >> "$SHOT.log"; for p in $(mine); do kill -9 $p; done
else echo "the engine exited by itself after $t s" >> "$SHOT.log"; fi
# (the launcher may now show its error dialog: it is not waited for)
sleep 2; kill -9 $PID 2>/dev/null; wait $PID 2>/dev/null
[[ -d "$WINEPREFIX" ]] && wineserver -k 2>/dev/null
true
INNER
export DIR="$dir" SHOT="$shot" SHOTS SECS="$secs" KEYS="${KEYS:-}" ENGINE_PATTERN='ut-bin-(amd64|arm64) '
[[ $win == 1 ]] && ENGINE_PATTERN='System.UnrealTournament\.exe'
# (Windows: the engine keeps its log in memory for a while and the test stops it with a kill: -forcelogflush)
after=(); [[ $win == 1 ]] && after=(-forcelogflush)
xvfb-run -a -s '-screen 0 1024x768x24' bash "$inner" "${start[@]}" "$map" "${after[@]}"
elog="$state/run/System64/UnrealTournament.log"; [[ $arm == 1 ]] && elog="$state/run/SystemARM64/UnrealTournament.log"
ini="$state/run/System/UnrealTournament.ini"; mod=UTPad.so; client=SDLDrv.SDLClient
if [[ $win == 1 ]]; then elog="$pf/System/UnrealTournament.log"; ini="$pf/System/UnrealTournament.ini"; mod=UTPad.dll; client=WinDrv.WindowsClient; fi
# (469e for Windows writes its files as UTF-16: read as text)
text() { python3 -I -c 'import sys; d = open(sys.argv[1], "rb").read(); sys.stdout.write(d.decode("utf-16") if d[:2] in (b"\xff\xfe", b"\xfe\xff") else d.decode("latin-1"))' "$1" 2>/dev/null | tr -d '\r'; }
text "$elog" > "$dir/engine.log"; text "$ini" > "$dir/settings.ini"; elog="$dir/engine.log"
for f in "$shot"-*.xwd; do [[ -s "$f" ]] && python3 -I "$repo/tools/xwd_to_png.py" "$f" "${f%.xwd}.png" > /dev/null && find "$f" -delete; done

# ---------------------------------------------------------------- the checks
fail=0
check() { if [[ "$2" == 1 ]]; then echo "PASS  $1"; else echo "FAIL  $1"; fail=1; fi; }
has() { grep -a -q -- "$1" "$elog" 2>/dev/null && echo 1 || echo 0; }
{
  echo "== $(basename "$in") ($name), install $game"
  grep -a -E 'Decompressing|Maps decompressed|engine started|still running|exited|could not' "$shot.log"
  grep -a "player's folder" "$shot.log"
  if [[ $win == 0 ]]; then
    echo "run folder: $(find "$state/run" -type l 2>/dev/null | wc -l) links, $(find "$state/run" -type f 2>/dev/null | wc -l) files; decompressed maps: $(ls "$state/maps" 2>/dev/null | wc -l)"
    # (an AppImage's links point into its mount, which is gone once the game has quit: counted for a zip only)
    if [[ "$in" == *.zip ]]; then dangling="$(find "$state/run" -xtype l 2>/dev/null | wc -l)"; check "no dangling link in the run folder ($dangling)" "$([[ $dangling == 0 ]] && echo 1 || echo 0)"; fi
  else echo "maps decompressed into the player's folder: $(find "$pf/Maps" -maxdepth 1 -type f -iname '*.unr' | wc -l) (links to the install's: $(find "$pf/Maps" -maxdepth 1 -type l -iname '*.unr' | wc -l))"; fi
  grep -a -m1 -E 'Bound to UTPad' "$elog"; grep -a -m3 -E 'LoadMap|Browse:' "$elog"; grep -a -m2 -i -E 'XOpenGL.*(Init|version)|OpenGLDrv|Rendering device|GL_RENDERER|Using .*RenderDevice' "$elog"
  check "Bound to $mod" "$(has "Bound to $mod")"
  check "map loaded (${map})" "$(grep -a -F -q "LoadMap: ${map}" "$elog" 2>/dev/null && echo 1 || echo 0)"
  crit="$(grep -a -c 'Critical' "$elog" 2>/dev/null)"
  if [[ $arm == 0 ]]; then check "no Critical in the engine's log (${crit:-no log})" "$([[ "${crit:-1}" == 0 ]] && echo 1 || echo 0)"
  else first="$(grep -a 'Critical' "$elog" 2>/dev/null | grep -v 'appError called' | head -1)"; echo "$first"
    check "the ARM64 engine stops only at the render device (no libGL.so.1 in the qemu root)" "$([[ "$first" == *"Failed loading libGL.so.1"* ]] && echo 1 || echo 0)"; fi
  sini="$dir/settings.ini"; joy="$(awk -v sec="[$client]" '/^\[/ { insec = ($0 == sec) } insec && /^UseJoystick=/ { print; exit }' "$sini")"
  grep -a -m1 '^Console=' "$sini"; grep -a -m1 '^GameRenderDevice=' "$sini"; grep -a -m1 '^ViewportManager=' "$sini"; echo "[$client] $joy"
  check "settings: the UTPad console" "$(grep -a -q '^Console=UTPad.UTPadConsole' "$sini" 2>/dev/null && echo 1 || echo 0)"
  check "settings: the engine's own joystick reading is off" "$([[ "$joy" == UseJoystick=False ]] && echo 1 || echo 0)"
  listing > "$dir/install-after.txt"
  check "install unchanged ($(wc -l < "$dir/install-after.txt") entries compared: path, size, time)" "$(cmp -s "$dir/install-before.txt" "$dir/install-after.txt" && echo 1 || echo 0)"
  check "the player's own $real_state untouched" "$([[ "$(ls -la --time-style=full-iso "$real_state" 2>&1 | md5sum)" == "$real_before" ]] && echo 1 || echo 0)"
  ls "$shot"-*.png 2>/dev/null
  echo "engine log: $elog (settings: $ini)"
} | tee -a "$shot.log"
grep -q '^FAIL' "$shot.log" && exit 1
exit 0
