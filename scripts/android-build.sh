#!/usr/bin/env bash
# The debug APK of the Unreal Tournament Android app, from the built pieces: stages the payload (tools/android_payload.py), builds
# clean (Gradle keeps stale libraries under reused names when the payload's numbering shifts) and checks every library in the APK.
#   scripts/android-build.sh [--install <adb serial>]...
# Before it, when their sources changed: scripts/build-gpudrv.sh 469 linux-arm64, scripts/build-gpudrv.sh android,
# PLATFORM=linux-arm64 scripts/build-native.sh, scripts/build-scripts.sh, scripts/android-libs.sh.
# JAVA_HOME / ANDROID_HOME: scripts/android-env.sh (third_party/android-sdk from scripts/fetch-android-sdk.sh, else the environment).
set -euo pipefail
GAME_FOLDER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
repo="$GAME_FOLDER"; [[ "$(basename "$(dirname "$GAME_FOLDER")")" == games && -f "$GAME_FOLDER/../../tools/uepkg.py" ]] && repo="$(cd "$GAME_FOLDER/../.." && pwd)"
. "$repo/scripts/android-env.sh"
export GRADLE_USER_HOME="${GRADLE_USER_HOME:-$repo/build/gradle-home}"
python3 -I "$GAME_FOLDER/tools/android_payload.py" | tail -2
(cd "$GAME_FOLDER/android" && ./gradlew --no-daemon --offline -q clean :app:assembleDebug 2>&1 | grep -v -E "^(warning|Note|Warning|[0-9]+ warnings)" || true)
apk="$GAME_FOLDER/android/app/build/outputs/apk/debug/app-debug.apk"
"$GAME_FOLDER/scripts/android-verify-apk.sh" "$apk"
while [[ "${1:-}" == --install ]]; do
  adb -s "$2" install -r "$apk" | tail -1; adb -s "$2" shell appops set --uid org.realgamers.ut99 MANAGE_EXTERNAL_STORAGE allow; shift 2
done
echo "$apk"
