#!/usr/bin/env bash
# ou-setup.sh: the setup library of the Linux desktop packages (sourced by packaging/appimage/AppRun, in every game's zip and AppImage).
#
# Our packages carry none of OldUnreal's files. At the first start the setup downloads the OldUnreal patch the game runs on (Unreal 227k
# or Unreal Tournament 469e) from OldUnreal's own release page, checks its SHA-256 against the pinned value in oldunreal.manifest, unpacks
# only what the port needs, lays our files over it, runs the game's patch step and deletes what is left over. Every step is shown: a
# progress window (zenity), or a progress bar in the terminal.
#
#   ou_ui_open <title>                 start the progress display (a zenity window when there is a desktop, else the terminal)
#   ou_ui_steps <n>                    the number of steps that follow (the display says "step 2 of 4")
#   ou_ui_step <text>                  begin the next step
#   ou_ui_progress <percent> [detail]  progress of the current step (0-100)
#   ou_ui_close                        end the display
#   OU_UI_LINES=1 (AppRun --prepare): no window; "progress <0-1> <text>" lines on standard output, over all steps, as RecompLauncher reads them
#   ou_download <key> <cache dir>      download the manifest's <key> into <cache dir>, resumable, SHA-256 checked; sets OU_ARCHIVE
#   ou_extract <key> <archive> <dest> [--exclude=PATTERN ...]    unpack a tar.bz2 (progress by entry); dest is created
#   ou_manifest <key>                  sets OU_FILE OU_SHA OU_SIZE OU_ENTRIES OU_URL; false when the key is unknown
#   ou_have_tools                      checks curl or wget, tar, bzip2, sha256sum; prints what is missing
#
# Callers set OU_MANIFEST (default: oldunreal.manifest beside this file) and APP_NAME (the window title) first. Nothing here writes
# outside the folders it is given.

OU_SETUP_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
: "${OU_MANIFEST:=$OU_SETUP_DIR/oldunreal.manifest}"
: "${APP_NAME:=Setup}"

# ------------------------------------------------------------------ the display
OU_UI=none; OU_STEPS=0; OU_STEP=0; OU_STEP_TEXT=""; OU_LASTPCT=-1; OU_LASTLINE=""
ou_interactive() { [[ -t 2 ]]; }
ou_ui_open() {
  OU_UI=none
  if [[ "${OU_UI_LINES:-0}" == 1 ]]; then OU_UI=lines
  elif [[ "${OU_NO_GUI:-0}" != 1 && -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]] && command -v zenity >/dev/null 2>&1 && ! ou_interactive; then
    # zenity's --progress reads "NN" (percent) and "# text" lines from its standard input
    exec {OU_FD}> >(zenity --progress --title="${1:-$APP_NAME}" --text="Starting ..." --percentage=0 --no-cancel --width=480 2>/dev/null)
    OU_UI=zenity
  elif ou_interactive; then OU_UI=tty
  fi
  OU_STEP=0; OU_LASTPCT=-1
}
ou_ui_steps() { OU_STEPS="$1"; OU_STEP=0; }
_ou_label() { local l="$OU_STEP_TEXT"; [[ $OU_STEPS -gt 0 ]] && l="Step $OU_STEP of $OU_STEPS: $l"; printf '%s' "$l"; }
_ou_line() {   # <percent of the current step> <text>: a progress line for a launcher
  printf 'progress %s %s\n' "$(awk -v s="$OU_STEP" -v n="$OU_STEPS" -v p="$1" 'BEGIN { f = (s - 1 + p / 100) / (n > 0 ? n : 1); if (f < 0.01) f = 0.01; if (f > 0.99) f = 0.99; printf "%.3f", f }')" "$2"
}
ou_ui_step() {
  OU_STEP=$((OU_STEP + 1)); OU_STEP_TEXT="$1"; OU_LASTPCT=-1
  case "$OU_UI" in
    zenity) { echo "0"; echo "# $(_ou_label)"; } >&"$OU_FD" 2>/dev/null ;;
    tty) printf '\n%s\n' "$(_ou_label)" >&2 ;;
    lines) _ou_line 0 "$OU_STEP_TEXT" ;;
    *) echo "$(_ou_label)" >&2 ;;
  esac
}
ou_ui_progress() {   # <percent> [detail]
  local pct="$1" detail="${2:-}"
  [[ $pct -gt 100 ]] && pct=100
  case "$OU_UI" in
    zenity) { echo "$pct"; echo "# $(_ou_label)${detail:+$'\n'$detail}"; } >&"$OU_FD" 2>/dev/null ;;
    tty)
      local n=$((pct * 30 / 100)) bar=""
      bar="$(printf '%*s' "$n" '' | tr ' ' '#')$(printf '%*s' $((30 - n)) '' | tr ' ' '.')"
      printf '\r  [%s] %3d%%  %s\033[K' "$bar" "$pct" "$detail" >&2 ;;
    lines) [[ $pct -eq $OU_LASTPCT ]] || _ou_line "$pct" "$OU_STEP_TEXT${detail:+ ($detail)}" ;;
    *) [[ $pct -ne $OU_LASTPCT && $((pct % 10)) -eq 0 ]] && echo "  $pct% $detail" >&2 ;;
  esac
  OU_LASTPCT=$pct
}
ou_ui_close() {
  case "$OU_UI" in
    zenity) { echo 100; echo "# Done"; } >&"$OU_FD" 2>/dev/null; exec {OU_FD}>&- ;;
    tty) printf '\n' >&2 ;;
  esac
  OU_UI=none
}
# a message that must be seen: the window when there is one, else stderr
ou_ui_error() {
  echo "$1" >&2
  ou_interactive && return 0
  if command -v zenity >/dev/null 2>&1 && [[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]]; then zenity --error --title="$APP_NAME" --no-wrap --text="$1" 2>/dev/null
  elif command -v kdialog >/dev/null 2>&1; then kdialog --title "$APP_NAME" --error "$1" 2>/dev/null
  elif command -v notify-send >/dev/null 2>&1; then notify-send "$APP_NAME" "$1"
  fi
}

# ------------------------------------------------------------------ tools
ou_have_tools() {
  local miss=()
  command -v curl >/dev/null 2>&1 || command -v wget >/dev/null 2>&1 || miss+=("curl (or wget)")
  command -v tar >/dev/null 2>&1 || miss+=(tar)
  command -v bzip2 >/dev/null 2>&1 || command -v lbzip2 >/dev/null 2>&1 || command -v pbzip2 >/dev/null 2>&1 || miss+=(bzip2)
  command -v sha256sum >/dev/null 2>&1 || miss+=("sha256sum (coreutils)")
  [[ ${#miss[@]} -eq 0 ]] && return 0
  printf '%s\n' "${miss[*]}"; return 1
}

# ------------------------------------------------------------------ the manifest
ou_manifest() {
  local key="$1" k f s b n u
  while read -r k f s b n u; do
    [[ "$k" == "$1" ]] || continue
    OU_FILE="$f"; OU_SHA="$s"; OU_SIZE="$b"; OU_ENTRIES="$n"; OU_URL="$u"; return 0
  done < <(grep -v '^#' "$OU_MANIFEST")
  return 1
}
_ou_mb() { awk -v b="$1" 'BEGIN { printf "%.1f", b / 1048576 }'; }

# ------------------------------------------------------------------ download
# ou_download <key> <cache dir>: the file ends in <cache dir>/<file> after its SHA-256 matched; a finished, matching file is reused.
ou_download() {
  local key="$1" dir="$2" part
  ou_manifest "$key" || { echo "unknown download $key" >&2; return 2; }
  mkdir -p "$dir" || return 1
  OU_ARCHIVE="$dir/$OU_FILE"; part="$OU_ARCHIVE.part"
  if [[ -f "$OU_ARCHIVE" ]] && [[ "$(sha256sum "$OU_ARCHIVE" | cut -d' ' -f1)" == "$OU_SHA" ]]; then return 0; fi
  rm -f "$OU_ARCHIVE"
  local pid have=0 try
  for try in 1 2 3; do
    if command -v curl >/dev/null 2>&1; then curl -fsSL --retry 2 -C - -o "$part" "$OU_URL" 2>"$dir/.download.err" &
    else wget -q -c -O "$part" "$OU_URL" 2>"$dir/.download.err" & fi
    pid=$!
    while kill -0 "$pid" 2>/dev/null; do
      have="$(stat -c %s "$part" 2>/dev/null || echo 0)"
      ou_ui_progress $((have * 100 / OU_SIZE)) "$(_ou_mb "$have") of $(_ou_mb "$OU_SIZE") MB"
      sleep 0.3
    done
    wait "$pid" && break
    have="$(stat -c %s "$part" 2>/dev/null || echo 0)"
    [[ $try == 3 ]] && { printf 'download failed: %s\n%s\n' "$OU_URL" "$(head -c 300 "$dir/.download.err")" >&2; return 1; }
    [[ $have -ge $OU_SIZE ]] && rm -f "$part"          # a damaged, complete-looking file: start again
    sleep 2
  done
  ou_ui_progress 100 "$(_ou_mb "$OU_SIZE") MB"
  rm -f "$dir/.download.err"
  # the checksum: nothing of the download is used before it matches OldUnreal's published one
  local got; got="$(sha256sum "$part" | cut -d' ' -f1)"
  if [[ "$got" != "$OU_SHA" ]]; then
    rm -f "$part"; echo "the download of $OU_FILE does not match OldUnreal's published checksum (got $got)" >&2; return 1
  fi
  mv -f "$part" "$OU_ARCHIVE"
}
# ------------------------------------------------------------------ unpack
# ou_extract <key> <archive> <dest> [tar options such as --wildcards --exclude=...]: a tar.bz2 into <dest>, progress by entry
ou_extract() {
  local key="$1" archive="$2" dest="$3"; shift 3
  ou_manifest "$key" || return 2
  mkdir -p "$dest" || return 1
  local total="$OU_ENTRIES" st
  tar -xjvf "$archive" -C "$dest" --no-same-owner "$@" 2>/dev/null | {
    n=0; while IFS= read -r _; do
      n=$((n + 1)); (( n % 25 == 0 )) && ou_ui_progress $((n * 100 / total)) "$n of $total files"
    done; }
  st=${PIPESTATUS[0]}
  [[ $st == 0 ]] || { echo "could not unpack $archive (tar exit $st)" >&2; return 1; }
  ou_ui_progress 100 "$total files"
}
