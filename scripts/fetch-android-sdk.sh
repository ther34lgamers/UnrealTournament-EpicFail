#!/usr/bin/env bash
# Install the Android SDK pieces the apps' builds need into third_party/android-sdk: the platform android-35, build-tools 35.0.0 and the
# NDK 27.2.12479018 (and platform-tools, for adb), with Google's command-line tools (SHA-256 pinned), and a JDK 21 into third_party/jdk
# unless the system has a JDK 17 to 21. The Gradle wrapper of each app fetches Gradle and the Android Gradle Plugin itself.
#   scripts/fetch-android-sdk.sh --accept-android-sdk-license
# The license is Google's Android SDK terms (https://developer.android.com/studio/terms) and the licenses of the packages sdkmanager
# lists: running this with the option means you accept them.
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
[[ "${1:-}" == --accept-android-sdk-license ]] || { sed -n '2,8p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 2; }
sdk="$repo/third_party/android-sdk"; zip=commandlinetools-linux-11076708_latest.zip
sha=2d2d50857e4eb553af5a6dc3ad507a17adf43d115264b1afc116f95c92e5e258
# the JDK: the Gradle of the apps (8.10) cannot run on a JDK newer than 21, so unless the system has a JDK 17 to 21 one is installed into
# third_party/jdk (Eclipse Temurin 21, SHA-256 pinned; GPLv2 with the Classpath Exception: no license to accept)
jdkok() { [[ -x "$1/bin/javac" ]] && [[ "$("$1/bin/javac" -version 2>&1 | sed -n 's/^javac \([0-9]*\).*/\1/p')" =~ ^(17|18|19|20|21)$ ]]; }
. "$repo/scripts/android-env.sh" 2> /dev/null || true
if ! jdkok "${JAVA_HOME:-/nonexistent}"; then
  jt=OpenJDK21U-jdk_x64_linux_hotspot_21.0.5_11.tar.gz; jsha=3c654d98404c073b8a7e66bffb27f4ae3e7ede47d13284c132d40a83144bfd8c
  mkdir -p "$repo/third_party/dl"
  [[ -f "$repo/third_party/dl/$jt" ]] || curl -fL --retry 3 -o "$repo/third_party/dl/$jt" "https://github.com/adoptium/temurin21-binaries/releases/download/jdk-21.0.5%2B11/$jt"
  echo "$jsha  $repo/third_party/dl/$jt" | sha256sum -c --quiet
  rm -rf "$repo/third_party/jdk" "$repo/third_party/jdk.part"; mkdir "$repo/third_party/jdk.part"; tar -xzf "$repo/third_party/dl/$jt" -C "$repo/third_party/jdk.part" --strip-components=1
  mv "$repo/third_party/jdk.part" "$repo/third_party/jdk"; JAVA_HOME="$repo/third_party/jdk"; export JAVA_HOME
  echo "JDK: $("$JAVA_HOME/bin/javac" -version 2>&1) ($JAVA_HOME)"
fi
if [[ -d "$sdk/ndk/27.2.12479018" && -d "$sdk/build-tools/35.0.0" && -d "$sdk/platforms/android-35" ]]; then echo "Android SDK: present ($sdk)"; exit 0; fi
mkdir -p "$sdk" "$repo/third_party/dl"
if [[ ! -x "$sdk/cmdline-tools/latest/bin/sdkmanager" ]]; then
  [[ -f "$repo/third_party/dl/$zip" ]] || curl -fL --retry 3 -o "$repo/third_party/dl/$zip" "https://dl.google.com/android/repository/$zip"
  echo "$sha  $repo/third_party/dl/$zip" | sha256sum -c --quiet
  tmp="$(mktemp -d)"; unzip -q "$repo/third_party/dl/$zip" -d "$tmp"; mkdir -p "$sdk/cmdline-tools"; rm -rf "$sdk/cmdline-tools/latest"; mv "$tmp/cmdline-tools" "$sdk/cmdline-tools/latest"; rm -rf "$tmp"
fi
export JAVA_HOME; sm="$sdk/cmdline-tools/latest/bin/sdkmanager"
yes | "$sm" --sdk_root="$sdk" --licenses > /dev/null || true
"$sm" --sdk_root="$sdk" "platform-tools" "platforms;android-35" "build-tools;35.0.0" "ndk;27.2.12479018"
echo "Android SDK: $sdk"
