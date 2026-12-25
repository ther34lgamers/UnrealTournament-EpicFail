#!/usr/bin/env bash
# Build the iOS port's two small libraries on Linux, without an Apple SDK, and check them against the re-targeted executable:
#   build/ut/ios/libUTShim.dylib  (@rpath/libUTShim.dylib: the 15 imports ios_retarget.py routes to it; Gestalt is the entry)
#   build/ut/ios/libfmod.dylib    (@rpath/libfmod.dylib: the 31 FMOD imports, each failing with FMOD_ERR_UNSUPPORTED)
# Sources src/ios/shim (hand-written declarations, no Apple headers); linked by Mach-O lld against the hand-written
# .tbd stubs in src/ios/shim/tbd. Ledger: docs/re/I02-shim.md.
#   scripts/build-ios-shim.sh            build, then the unit test (Linux) and the Mach-O checks
#   NO_CHECK=1 scripts/build-ios-shim.sh build only
# Needs clang (18 here), build/tools/lld (ld64.lld) and python3. The checks need build/ut/ios/UnrealTournament
# (python3 -I tools/ios_retarget.py); without it they are skipped with a note.
set -euo pipefail
GAME_FOLDER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
repo="$GAME_FOLDER"; [[ "$(basename "$(dirname "$GAME_FOLDER")")" == games && -f "$GAME_FOLDER/../../tools/uepkg.py" ]] && repo="$(cd "$GAME_FOLDER/../.." && pwd)"
src="$GAME_FOLDER/src/ios/shim"; tbd="$src/tbd"
out="$repo/build/ut/ios"; obj="$out/shim-obj"; mkdir -p "$out"; rm -rf "$obj"; mkdir -p "$obj"
CC="${CC:-clang}"
LD="${LD64:-$repo/build/tools/lld/pkg/usr/lib/llvm-18/bin/ld64.lld}"
[[ -x "$LD" ]] || { echo "no Mach-O linker at $LD (ld64.lld)" >&2; exit 1; }
MINOS="${MINOS:-15.0}"; SDK="${SDK_VERSION:-17.0}"

# -nostdlibinc: only clang's own resource headers (stddef.h, stdint.h, stdbool.h, stdarg.h), never a system or SDK header
cflags=(-target "arm64-apple-ios$MINOS" -nostdlibinc -O2 -g0 -std=c11 -Wall -Wextra -Werror -fvisibility=hidden
        -fno-common -fno-stack-protector -ffunction-sections -I"$src")
"$CC" "${cflags[@]}" -c "$src/utshim_core.c" -o "$obj/utshim_core.o"
"$CC" "${cflags[@]}" -c "$src/utshim_ios.c" -o "$obj/utshim_ios.o"
"$CC" "${cflags[@]}" -c "$src/fmod_stub.c" -o "$obj/fmod_stub.o"

ldflags=(-arch arm64 -platform_version ios "$MINOS" "$SDK" -dylib -dead_strip -fixup_chains)
"$LD" "${ldflags[@]}" -install_name @rpath/libUTShim.dylib -current_version 1.0 -compatibility_version 1.0 \
  "$obj/utshim_core.o" "$obj/utshim_ios.o" \
  "$tbd/libSystem.tbd" "$tbd/libobjc.tbd" "$tbd/CoreFoundation.tbd" "$tbd/libSDL2.tbd" \
  -o "$out/libUTShim.dylib"
"$LD" "${ldflags[@]}" -install_name @rpath/libfmod.dylib -current_version 1.0 -compatibility_version 1.0 \
  "$obj/fmod_stub.o" "$tbd/libSystem.tbd" -o "$out/libfmod.dylib"
echo "built $out/libUTShim.dylib ($(stat -c %s "$out/libUTShim.dylib") bytes), $out/libfmod.dylib ($(stat -c %s "$out/libfmod.dylib") bytes)"

[[ -n "${NO_CHECK:-}" ]] && exit 0

# the shim's pure-C part on Linux, with mocks of the platform hooks
host="$obj/host"; mkdir -p "$host"
"$CC" -O1 -g -std=gnu11 -Wall -Wextra -Werror -DUTSHIM_TEST -I"$src" \
  "$src/test/test_core.c" "$src/utshim_core.c" "$src/fmod_stub.c" -o "$host/test_core"
"$host/test_core" "$out/UnrealTournament"

exe="$out/UnrealTournament"
if [[ -f "$exe" ]]; then
  python3 -I "$GAME_FOLDER/tools/ios_shim_check.py" --exe "$exe" --shim "$out/libUTShim.dylib" --fmod "$out/libfmod.dylib" --tbd "$tbd"
else
  echo "note: $exe not found: run python3 -I tools/ios_retarget.py for the Mach-O checks against the executable"
fi
