# Source this: it sets ANDROID_HOME, ANDROID_NDK and JAVA_HOME where they are not set, from what fetch-android-sdk.sh installed
# (third_party/android-sdk) or the system's JDK, and says what is missing.
#   . scripts/android-env.sh
_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [[ -z "${ANDROID_HOME:-}" ]]; then
  if [[ -d "$_root/third_party/android-sdk" ]]; then ANDROID_HOME="$_root/third_party/android-sdk"
  else ANDROID_HOME="$_root/third_party/android-sdk"; fi
fi
if [[ -z "${ANDROID_NDK:-}" ]]; then ANDROID_NDK="$(ls -d "$ANDROID_HOME"/ndk/* 2> /dev/null | sort -V | tail -1)"; fi
# Gradle 8.10 runs on a JDK 17 to 21: the one fetch-android-sdk.sh installed, else the system's when it is one of those
_jdkok() { [[ -x "$1/bin/javac" ]] && [[ "$("$1/bin/javac" -version 2>&1 | sed -n 's/^javac \([0-9]*\).*/\1/p')" =~ ^(17|18|19|20|21)$ ]]; }
if [[ -z "${JAVA_HOME:-}" ]] || ! _jdkok "$JAVA_HOME"; then
  if _jdkok "$_root/third_party/jdk"; then JAVA_HOME="$_root/third_party/jdk"
  elif command -v javac > /dev/null && _jdkok "$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")"; then JAVA_HOME="$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")"
  else JAVA_HOME=""; fi
fi
export ANDROID_HOME ANDROID_NDK JAVA_HOME
if [[ ! -d "$ANDROID_HOME/build-tools" || ! -d "${ANDROID_NDK:-/nonexistent}" ]]; then
  echo "android-env: no Android SDK/NDK at $ANDROID_HOME: run scripts/fetch-android-sdk.sh --accept-android-sdk-license (or set ANDROID_HOME and ANDROID_NDK)" >&2
fi
[[ -x "${JAVA_HOME:-/nonexistent}/bin/javac" ]] || echo "android-env: no JDK 17 to 21: scripts/fetch-android-sdk.sh --accept-android-sdk-license installs one into third_party/jdk (or set JAVA_HOME)" >&2
