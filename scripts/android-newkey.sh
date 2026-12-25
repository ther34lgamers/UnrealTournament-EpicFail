#!/usr/bin/env bash
# Make a release keystore for an app's APK when there is none (a clean machine): a 2048-bit RSA key valid for 100 years, its random
# password in release.pass beside it (mode 600). APKs signed with a new key cannot update an app installed from the published
# APK (Android refuses a different signature); keep the folder, or the next build cannot update this one either.
#   scripts/android-newkey.sh <keystore path> <key alias> [distinguished name]
set -euo pipefail
ks="${1:?usage: android-newkey.sh <keystore path> <key alias> [dn]}"; alias="${2:?key alias}"; dn="${3:-CN=$alias, O=local build}"
. "$(dirname "${BASH_SOURCE[0]}")/android-env.sh" 2> /dev/null || true
[[ -x "${JAVA_HOME:-/nonexistent}/bin/keytool" ]] || { echo "no keytool: scripts/fetch-android-sdk.sh --accept-android-sdk-license installs a JDK" >&2; exit 2; }
mkdir -p "$(dirname "$ks")"; pf="$(dirname "$ks")/release.pass"
[[ -f "$pf" ]] || { umask 077; head -c 24 /dev/urandom | base64 | tr -d '/+=' > "$pf"; }
"$JAVA_HOME/bin/keytool" -genkeypair -keystore "$ks" -storepass "$(cat "$pf")" -keypass "$(cat "$pf")" -alias "$alias" -keyalg RSA -keysize 2048 -validity 36500 -dname "$dn" > /dev/null
echo "made a new release key: $ks (password in $pf). APKs signed with it cannot update an app installed from the published APK." >&2
