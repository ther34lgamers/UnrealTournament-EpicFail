# The progress window of the first start, for the apps' start scripts (Contents/Resources/progress.sh, sourced by
# Contents/Resources/launch.sh; docs/MACOS.md, "First start"). Needs $contents (the app's Contents) and $TITLE.
#
# The first start is one window with one bar: the setup app (scripts/macos/ou-setup.sh) opens it for the download and the
# engine's setup and passes it on as file descriptor 3 when it starts this app, with OU_PROG_FROM, the part of the bar already
# used; this script's steps fill the rest. Started without that window (a later start that has work to do, such as another
# game folder), the first prog opens one of its own. Without work no window opens.
#
#   prog <percent> <status>      percent of this script's work (0 to 100), or -1: only the status line
#   prog_follow <log> <pid> <status> <weight>...
#                                until <pid> ends: the bar after the "== " lines the process writes to <log> (each line one step
#                                of the given weights, in percent of this script's work), the status "<status>: <the line>"
#   prog_done                    closes the window (before the engine starts, so it is not left over the game)
# With OU_PREPARE=1 (--prepare: RecompLauncher's setup step) no window opens: the lines go to standard output as
# "progress <0-1> <status>", never backwards. Under RecompLauncher without it (Play) nothing is shown.
# Under a test (UEM_TEST_INSERT, OU_NO_GUI) the lines go to stderr; UEM_TEST_NO_START=1 ends the script in prog_done.
OU_PROG_FROM="${OU_PROG_FROM:-0}"; prog_on=0; prog_last=1
prog() {
  local p="$1" t="$2"
  if [[ "${OU_PREPARE:-0}" == 1 ]]; then
    [[ $p == -1 ]] && p=0 || p=$(( OU_PROG_FROM + p * (100 - OU_PROG_FROM) / 100 ))
    (( p > 99 )) && p=99; (( p > prog_last )) && prog_last=$p
    printf 'progress 0.%02d %s\n' "$prog_last" "$t"; return 0
  fi
  [[ -n "${RECOMPLAUNCHER_DATA:-}" ]] && return 0
  if [[ -n "${UEM_TEST_INSERT:-}${OU_NO_GUI:-}" ]]; then echo "progress: $p $t" >&2; return 0; fi
  if [[ $prog_on == 0 ]]; then
    if { : >&3; } 2>/dev/null; then prog_on=1
    elif [[ -x "$contents/MacOS/ouprogress" ]]; then exec 3> >("$contents/MacOS/ouprogress" "$TITLE" 3>&-); prog_on=1
    else prog_on=2; fi
  fi
  [[ $prog_on == 1 ]] || return 0
  [[ $p == -1 ]] || p=$(( OU_PROG_FROM + p * (100 - OU_PROG_FROM) / 100 ))
  printf '%s\t%s\n' "$p" "$t" >&3 2>/dev/null || true
}
prog_follow() {
  local log="$1" pid="$2" what="$3"; shift 3
  local w=("$@") seen=0 n i sum line
  while kill -0 "$pid" 2>/dev/null; do
    n="$(grep -c '^== ' "$log" 2>/dev/null)"; n="${n:-0}"
    if [[ "$n" != "$seen" ]]; then
      seen="$n"; sum=0; for (( i = 0; i < n - 1 && i < ${#w[@]}; i++ )); do sum=$(( sum + w[i] )); done
      (( sum > 99 )) && sum=99
      line="$(grep '^== ' "$log" | tail -1)"; line="${line#== }"; line="${line%% (*}"
      prog "$sum" "$what: $line"
    fi
    sleep 1
  done
}
prog_done() {
  [[ "${OU_PREPARE:-0}" == 1 || -n "${RECOMPLAUNCHER_DATA:-}" ]] && return 0
  # (also the setup app's window when this start had nothing to do: the engine must not inherit it)
  if [[ $prog_on == 1 ]] || { [[ $prog_on == 0 && -z "${UEM_TEST_INSERT:-}${OU_NO_GUI:-}" ]] && { : >&3; } 2>/dev/null; }; then
    printf '100\tStarting the game\n' >&3 2>/dev/null || true
  fi
  exec 3>&-; prog_on=2
  [[ -n "${UEM_TEST_NO_START:-}" ]] && exit 0   # (tests: the first start's work only, the engine not started)
}
