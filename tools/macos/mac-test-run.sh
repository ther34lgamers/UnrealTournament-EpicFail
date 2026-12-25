#!/bin/zsh
# Test runs on the Mac: mac-test-run.sh <engine executable> <home> <seconds> <out prefix> [engine args...]
# Starts the engine with HOME=<home> (its Application Support folder lives there, never the player's own) and nodialog.dylib
# inserted (error dialogs go to stderr), stops it at once when its log shows "Critical:", otherwise takes a screenshot after
# <seconds> and stops it. Writes <prefix>.out.txt (stdout+stderr), <prefix>.log (the engine's log), <prefix>.png.
# MAC_ARCH=x86_64 runs the Intel slice under Rosetta (nodialog.dylib must then be universal). MAC_INSERT: more libraries to
# insert (colon-separated). Refuses to run while the screen is
# locked (exit 3).
exe=$1; home=$2; secs=$3; pre=$4; shift 4
here=${0:A:h}; nod=${NODIALOG:-$HOME/UEM-work/nodialog.dylib}
[[ -f $nod ]] || { echo "no $nod (clang -dynamiclib tools/macos/nodialog.c)"; exit 2; }
ins=$nod${MAC_INSERT:+:$MAC_INSERT}   # (MAC_INSERT: more libraries to insert, colon-separated)
# a locked screen (the display asleep): screenshots are black and the engine can stall at its first frame; never wake it
ioreg -n Root -d1 | grep -q '"CGSSessionScreenIsLocked"=Yes' && { echo "the Mac's screen is locked: no test run (the player's session)"; exit 3; }
log=$(find "$home/Library/Application Support" -maxdepth 3 -name "*.log" ! -iname "ucc.log" -path "*System*" 2>/dev/null | head -1)
[[ -n $log ]] && rm -f "$log"
cd "$(dirname "$exe")"
# the test in a process group of its own (perl's setpgrp, then exec): stopping it reaches every process it started, also
# orphaned ones. perl and arch are system binaries, which drop DYLD_ variables: perl sets it after its own start, arch passes
# it with -e. (exec's block form: a single argument would be split at spaces, and app names have them)
pg='setpgrp(0,0); $ENV{DYLD_INSERT_LIBRARIES}=$ENV{UEM_NOD} if $ENV{UEM_NOD}; delete $ENV{UEM_NOD}; exec { $ARGV[0] } @ARGV or die "exec: $!"'
if [[ -n ${MAC_ARCH:-} ]]; then
  perl -e "$pg" arch -$MAC_ARCH -e HOME=$home -e DYLD_INSERT_LIBRARIES=$ins -e MAC_MODULE_TRACE=1 "$exe" "$@" > "$pre.out.txt" 2>&1 &
else
  HOME=$home UEM_NOD=$ins MAC_MODULE_TRACE=1 perl -e "$pg" "$exe" "$@" > "$pre.out.txt" 2>&1 &
fi
p=$!; t=0; why="timeout"
while (( t < secs * 2 )); do
  sleep 0.5; t=$((t+1))
  kill -0 $p 2>/dev/null || { why="exited"; break; }
  log=$(find "$home/Library/Application Support" -maxdepth 3 -name "*.log" ! -iname "ucc.log" -path "*System*" 2>/dev/null | head -1)
  [[ -n $log ]] && grep -a -q "^Critical:" "$log" && { why="critical"; break; }
done
[[ $why == timeout ]] && screencapture -x "$pre.png"
# the whole tree: a launcher script that does not exec the engine (NAB's restarts it) has it, and any dialog, as children
tree() { local c; for c in $(pgrep -P "$1"); do tree "$c"; done; echo "$1"; }
pids=$(tree $p); kill -- -$p $pids 2>/dev/null; sleep 2; kill -9 -- -$p $pids 2>/dev/null
[[ -n $log ]] && cp "$log" "$pre.log"
echo "stopped: $why after $((t/2)) s"
