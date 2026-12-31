#!/bin/bash
# The start script of our macOS setup apps (Contents/Resources/launch.sh of the app in the disk image, run by
# tools/macos/launcher.c; made by mac_ou_wrap in scripts/macos/package.sh; docs/MACOS.md, "First start").
#
# The disk image carries none of OldUnreal's files (they may not be redistributed). The first start
#   1. asks once whether to go on, then shows one window (tools/macos/ouprogress.m) with the status and a bar for the whole
#      first start;
#   2. downloads OldUnreal's disk image from github.com/OldUnreal (curl) and checks its SHA-256 (Contents/Resources/ou/setup.conf);
#   3. copies OldUnreal's app out of it and checks every file against the list of the app as OldUnreal published it (stock.sha);
#   4. keeps a copy of the few files the port changes, replaces or removes (to put back for an update), changes them with the byte
#      deltas (tools/macos/oupatch.c; deltas.txt), removes what the port removes, adds this app's files (payload/; replaced.txt: those
#      that take the place of OldUnreal's, such as NAB's rebuilt packages), signs ad hoc what
#      changed and then the app, checks the signature and every file (final.sha);
#   5. puts the result, the game's own app, into ~/Library/Application Support/<engine folder>/ and deletes the download.
# Then and at every later start it runs that app's start script, which finds the player's game files and prepares them (in
# the same window, fd 3, its part of the bar after OU_PROG_FROM) and starts the engine. A newer setup app of ours puts the
# kept files back and adds its own files again: no new download unless OldUnreal's disk image changes.
#
# Without a window or a question, for launchers (RecompLauncher's setup step, recomplauncher.json):
#   --prepare --game-dir=DIR --download-patch --accept-oldunreal-license
# sets everything up and stops, with "progress <0-1> <status>" lines on standard output. OldUnreal's disk image is downloaded only with
# both flags: the player's tick in the launcher gives them. A folder without the game's files is "wrong-input game <why>", exit 21.
# Under RecompLauncher (RECOMPLAUNCHER_DATA is set) the engine is in <that folder>/engine and the game's data in <that folder>/game
# (desktop/macos/launch.sh), and a start never sets up or downloads: it ends with 20 when --prepare has to run (again).
#
# For tests: OU_NO_GUI=1 (no dialogs, the steps on stderr; also under UEM_TEST_INSERT), OU_ASSUME_YES=1, OU_LOCAL_DIR=<folder with
# the disk image> (copied, not downloaded), OU_SETUP_ONLY=1 (stop when the game's app is in place; prints its path).
here="$(cd "$(dirname "$0")/.." && pwd)"                       # this app's Contents
appdir="$(dirname "$(dirname "$here")")"                       # the folder this app is in (the game's files may be beside it)
ou="$here/Resources/ou"
# shellcheck source=/dev/null
. "$ou/setup.conf"                                            # OU_NAME OU_TITLE OU_WHAT OU_ENGINE_DIR OU_FILE OU_SHA OU_BYTES OU_URL OU_INNER OU_EXE OU_EXE_SHA OU_ID
prepare=0; fetch=0; accept=0; gamedir=""; args=()
for a in "$@"; do
  case "$a" in
    --prepare) prepare=1 ;;
    --download-patch) fetch=1 ;;
    --accept-oldunreal-license) accept=1 ;;
    --game-dir=*) gamedir="${a#--game-dir=}"; args+=("$a") ;;
    *) args+=("$a") ;;
  esac
done
rl="${RECOMPLAUNCHER_DATA:-}"; quiet=0; [[ $prepare == 1 || -n "$rl" ]] && quiet=1
ED="$HOME/Library/Application Support/$OU_ENGINE_DIR"; [[ -n "$rl" ]] && ED="$rl/engine"
done_file="${rl:-$ED}/setup-done.txt"                         # written last by --prepare (recomplauncher.json, prepare.done)
app="$ED/$OU_NAME.app"; work="$ED/setup-work"
nogui=0; [[ $quiet == 1 || -n "${OU_NO_GUI:-}${UEM_TEST_INSERT:-}" ]] && nogui=1

say() {
  [[ $quiet == 1 ]] && { echo "$1" >&2; return 0; }           # (a launcher shows what is printed)
  [[ $nogui == 1 ]] && { echo "dialog: $1" >&2; return 0; }
  osascript - "$1" "$OU_TITLE" >/dev/null 2>&1 <<'EOF' || echo "$1" >&2
on run argv
  display dialog (item 1 of argv) buttons {"OK"} default button 1 with title (item 2 of argv) with icon caution
end run
EOF
}
ask() {
  [[ $nogui == 1 || "${OU_ASSUME_YES:-0}" == 1 ]] && return 0
  osascript - "$1" "$OU_TITLE" >/dev/null 2>&1 <<'EOF'
on run argv
  display dialog (item 1 of argv) buttons {"Quit", "Continue"} default button 2 cancel button 1 with title (item 2 of argv)
end run
EOF
}
win=0; last=1
prog() {   # prog <percent of the whole first start> <status>
  if [[ $prepare == 1 ]]; then
    (( $1 > last )) && last=$1; printf 'progress 0.%02d %s\n' "$last" "$2"; return 0
  fi
  if [[ $nogui == 1 ]]; then echo "progress: $1 $2" >&2; return 0; fi
  if [[ $win == 0 ]]; then exec 3> >("$here/MacOS/ouprogress" "$OU_TITLE" 3>&-); win=1; fi
  printf '%s\t%s\n' "$1" "$2" >&3 2>/dev/null || true
}
cleanup() {   # (also what a setup that was killed left: its disk image is still attached then)
  [[ -d "$work/mnt" ]] && hdiutil detach -quiet -force "$work/mnt" 2>/dev/null
  rm -rf "${work:?}"
}
fail() {
  [[ $win == 1 ]] && exec 3>&-
  cleanup
  [[ $quiet == 1 ]] && { echo "The setup of $OU_TITLE did not finish: $1" >&2; exit 1; }
  say "The setup of $OU_TITLE did not finish: $1

Nothing was changed outside $ED. Start the app again to retry."
  exit 1
}
trap 'cleanup; exit 1' TERM INT HUP                            # (Cancel in the window ends this script's process group)
mb() { echo $(( ($1 + 524288) / 1048576 )); }

ready() { [[ -x "$app/Contents/MacOS/Launcher" && "$(cat "$ED/installed/id" 2>/dev/null)" == "$OU_ID" ]]; }

built=0
if [[ $prepare == 1 ]]; then
  prog 1 "Checking what is set up"
  # the game's folder first: nothing is downloaded for a wrong one (gamefolder.sh: the game's own check, when its package has one)
  if [[ -f "$ou/gamefolder.sh" && "${OU_SETUP_ONLY:-0}" != 1 ]]; then
    # shellcheck source=/dev/null
    . "$ou/gamefolder.sh"
    [[ -n "$gamedir" ]] || { echo "No game folder: choose the one with $GAME_HINT (--game-dir=DIR)." >&2; exit 21; }
    valid "$gamedir" || { why="That folder does not have $OU_TITLE's files. Choose the one with $GAME_HINT."; echo "wrong-input game $why"; echo "$why" >&2; exit 21; }
  fi
elif [[ -n "$rl" ]] && ! { ready && [[ "$(cat "$done_file" 2>/dev/null)" == "$OU_ID" ]]; }; then
  echo "$OU_TITLE is not set up yet, or was updated. Set it up in RecompLauncher (Easy Setup)." >&2; exit 20
fi

if ! ready; then
  built=1; rm -f "$done_file"
  mkdir -p "$ED" || fail "cannot create $ED."
  update=0; [[ -d "$app" && -d "$ED/stock" && "$(cat "$ED/installed/sha" 2>/dev/null)" == "$OU_SHA" ]] && update=1
  if [[ $update == 0 && $prepare == 0 ]]; then
    ask "The first start sets up the game's engine, once:

  - downloads OldUnreal's $OU_WHAT for macOS from github.com/OldUnreal (about $(mb "$OU_BYTES") MB) and checks it against its checksum (this app carries none of OldUnreal's files: they may not be redistributed),
  - installs it into ~/Library/Application Support/$OU_ENGINE_DIR, adds this app's files and deletes the download.

It needs an internet connection. Continue?" || exit 1
  fi
  cleanup; mkdir -p "$work" || fail "cannot create $work."
  restored=0
  if [[ $update == 1 ]]; then
    # ---- an update: the installed app back to OldUnreal's, from the kept copies; checked as a download would be
    prog 5 "Preparing the update"
    mv "$app" "$work/app.app" || fail "cannot move $app."
    while IFS= read -r f; do rm -f "$work/app.app/$f"; done < "$ED/installed/added.txt"
    ditto "$ED/stock" "$work/app.app" 2>/dev/null
    find "$work/app.app" -depth -type d -empty -delete 2>/dev/null
    if [[ "$(cd "$work/app.app" && find . -type f -o -type l | grep -v '/_CodeSignature/' | LC_ALL=C sort)" == "$(LC_ALL=C sort "$ou/stock.list")" ]] &&
       (cd "$work/app.app" && shasum -a 256 -c --quiet "$ou/stock.sha" >/dev/null 2>&1); then
      restored=1
    else rm -rf "$work/app.app"; fi
  fi
  if [[ $restored == 0 ]]; then
    if [[ $prepare == 1 && ( $fetch == 0 || $accept == 0 ) ]]; then
      cleanup; echo "OldUnreal's $OU_WHAT is needed, and only OldUnreal distributes it: tick its download in the setup (--download-patch --accept-oldunreal-license)." >&2; exit 1
    fi
    # ---- the download
    dmg="$work/$OU_FILE"
    if [[ -n "${OU_LOCAL_DIR:-}" && -f "$OU_LOCAL_DIR/$OU_FILE" ]]; then
      prog 2 "Copying OldUnreal's $OU_WHAT from $OU_LOCAL_DIR"; cp "$OU_LOCAL_DIR/$OU_FILE" "$dmg" || fail "cannot copy $OU_LOCAL_DIR/$OU_FILE."
    else
      prog 0 "Downloading OldUnreal's $OU_WHAT from github.com/OldUnreal"
      curl -fL --retry 3 --connect-timeout 30 -s -o "$dmg" "$OU_URL" 3>&- &
      pid=$!
      while kill -0 $pid 2>/dev/null; do
        n="$(stat -f %z "$dmg" 2>/dev/null || echo 0)"
        prog $(( n * 55 / OU_BYTES )) "Downloading OldUnreal's $OU_WHAT ($(mb "$n") of $(mb "$OU_BYTES") MB)"
        sleep 1
      done
      wait $pid || fail "the download from $OU_URL failed (no internet connection?)."
    fi
    prog 56 "Checking the download"
    [[ "$(shasum -a 256 "$dmg" | cut -d' ' -f1)" == "$OU_SHA" ]] || fail "the download is not the file OldUnreal published (checksum)."
    prog 58 "Unpacking OldUnreal's app"
    mnt="$work/mnt"; mkdir -p "$mnt"
    hdiutil attach -quiet -nobrowse -readonly -noautoopen -mountpoint "$mnt" "$dmg" 3>&- || fail "cannot open the disk image."
    ditto "$mnt/$OU_INNER" "$work/app.app" || fail "cannot copy the app out of the disk image."
    hdiutil detach -quiet "$mnt" || hdiutil detach -quiet -force "$mnt"; rm -f "$dmg"
    prog 64 "Checking OldUnreal's app"
    [[ "$(shasum -a 256 "$work/app.app/$OU_EXE" | cut -d' ' -f1)" == "$OU_EXE_SHA" ]] || fail "the disk image holds another app than expected."
    (cd "$work/app.app" && shasum -a 256 -c --quiet "$ou/stock.sha" >/dev/null 2>&1) || fail "OldUnreal's app has other files than expected."
  fi
  # the files the port changes or removes, and the app's signature seal: kept for a later update (made again from OldUnreal's
  # app as it is now: a newer release may change other files)
  rm -rf "$work/stock"; mkdir -p "$work/stock"
  { cut -f1 "$ou/deltas.txt"; cat "$ou/removed.txt" "$ou/replaced.txt"; echo ./Contents/_CodeSignature/CodeResources; } | while IFS= read -r f; do
    [[ -n "$f" && -e "$work/app.app/$f" ]] && ditto "$work/app.app/$f" "$work/stock/$f"
  done

  # ---- the port's changes
  prog 68 "Adding this app's files"
  A="$work/app.app"
  while IFS=$'\t' read -r f d id; do
    "$here/MacOS/oupatch" "$ou/deltas/$d" "$A/$f" >/dev/null || fail "cannot change ${f#./}."
  done < "$ou/deltas.txt"
  while IFS= read -r f; do [[ -n "$f" ]] && rm -f "$A/$f"; done < "$ou/removed.txt"
  ditto "$ou/payload" "$A" || fail "cannot copy this app's files."
  xattr -dr com.apple.quarantine "$A" 2>/dev/null
  # macOS wants every file in Contents/MacOS signed; a data file (UTPad.u) has its signature in extended attributes, which the disk
  # image keeps and a zip does not: signed again here (an app out of the zip; the contents stay the same)
  while IFS= read -r f; do
    case "$f" in ./Contents/MacOS/Launcher) continue ;; ./Contents/MacOS/*) ;; *) continue ;; esac
    [[ -L "$A/$f" ]] || codesign --verify "$A/$f" 2>/dev/null || codesign --force -s - "$A/$f" 2>/dev/null || fail "cannot sign ${f#./}."
  done < <(cat "$ou/added.txt" "$ou/replaced.txt")
  prog 74 "Signing the app (ad hoc, on this Mac)"
  while IFS=$'\t' read -r f d id; do
    [[ "$id" == - ]] && continue
    codesign --force -s - --identifier "$id" "$A/$f" 2>/dev/null || fail "cannot sign ${f#./}."
  done < "$ou/deltas.txt"
  codesign --force -s - "$A" 2>/dev/null || fail "cannot sign the app."
  prog 77 "Checking the app"
  codesign --verify --deep --strict "$A" 2>/dev/null || fail "the app's signature does not verify."
  (cd "$A" && shasum -a 256 -c --quiet "$ou/final.sha" >/dev/null 2>&1) || fail "the app's files are not the expected ones."

  # ---- into place
  rm -rf "$app" "$ED/stock" "$ED/installed"
  mv "$A" "$app" && mv "$work/stock" "$ED/stock" || fail "cannot move the app into $ED."
  mkdir -p "$ED/installed"; cp "$ou/added.txt" "$ED/installed/added.txt"; echo "$OU_SHA" > "$ED/installed/sha"; echo "$OU_ID" > "$ED/installed/id"
  rm -rf "$work"
  prog 80 "The engine is ready"
  export OU_PROG_FROM=80
fi
[[ "${OU_SETUP_ONLY:-0}" == 1 ]] && { echo "$app"; exit 0; }
if [[ $prepare == 1 ]]; then      # the game's data and settings (desktop/macos/launch.sh), then the line that says it is all there
  OU_PREPARE=1 "$app/Contents/MacOS/Launcher" --app-dir="$appdir" "${args[@]}" || exit $?
  printf '%s\n' "$OU_ID" > "$done_file" || { echo "Cannot write $done_file." >&2; exit 1; }
  if [[ $built == 1 ]]; then echo "progress 1 Ready to play"; else echo "progress 1 Already built"; fi
  exit 0
fi
exec "$app/Contents/MacOS/Launcher" --app-dir="$appdir" "${args[@]}"
