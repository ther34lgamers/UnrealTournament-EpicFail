#!/usr/bin/env bash
# Every library in the built APK must be byte-identical to android/app/src/main/jniLibs/arm64-v8a (Gradle's incremental
# native-library merge can keep stale files under reused names after tools/android_payload.py renumbers the payload; `./gradlew clean`
# fixes a mismatch), and the libraries the app cannot start without must be there; nothing in it may name a folder of this computer.
#   scripts/android-verify-apk.sh [apk]          default: the debug APK
set -euo pipefail
GAME_FOLDER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
apk="${1:-$GAME_FOLDER/android/app/build/outputs/apk/debug/app-debug.apk}"; jnir="$GAME_FOLDER/android/app/src/main/jniLibs"; jni="$jnir/arm64-v8a"; bad=0; n=0
for f in "$GAME_FOLDER"/android/app/src/main/jniLibs/*/lib*.so; do      # arm64-v8a, and x86_64 when staged
  b="$(basename "$f")"; abi="$(basename "$(dirname "$f")")"; n=$((n + 1))
  [[ "$(unzip -p "$apk" "lib/$abi/$b" 2>/dev/null | md5sum | cut -c1-32)" == "$(md5sum "$f" | cut -c1-32)" ]] || { echo "MISMATCH $abi/$b"; bad=$((bad + 1)); }
done
for need in libld_so.so libnabexe.so libc_so_6.so libm_so_6.so libnabgpu.so libaxopengl.so; do [[ -f "$jni/$need" ]] || { echo "MISSING $need (run scripts/android-libs.sh)"; bad=$((bad + 1)); }; done
unzip -l "$apk" assets/ut-payload.txt assets/patch.zip assets/build.txt > /dev/null || { echo "MISSING payload assets (run tools/android_payload.py)"; bad=$((bad + 1)); }
"$GAME_FOLDER/scripts/check-no-build-paths.sh" "$apk" || bad=$((bad + 1))
echo "$n libraries checked, $bad problems"; [[ $bad == 0 ]]
