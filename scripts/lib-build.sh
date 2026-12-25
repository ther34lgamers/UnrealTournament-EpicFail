# Shared by every game's scripts/build-release.sh (source it): argument parsing, the host check and the step headers.
#   . "$repo/scripts/lib-build.sh"; build_args "$@"; host_check <commands...>; step "what"
# Options (all games): <tag> [--code N] [--desktop] [--android] [--macos] [--game-dir DIR] [--accept-microsoft-license]
#                      [--accept-android-sdk-license] [--no-fetch] [--debug] [--any-tag]
# --macos: also the macOS disk image, built on a Mac over SSH (MAC_HOST, MAC_DIR: scripts/macos/remote.sh; docs/MACOS.md) after the
# desktop packages, whose script packages it reuses (--macos alone: the image only, from the desktop build already made).
# --any-tag: the tag is only a name in the file names (test builds, e.g. ci-1): the vX.Y.Z format is not required.
# With none of --desktop, --android and --macos, desktop and Android are built. --code is the Android version code (required for the app; it must grow with every
# published APK). --debug: the Android app as a debug build (debuggable, signed with Gradle's debug key, written as ...-debug.apk; no release
# key and no --code needed); the desktop packages have no debug variant. The license options accept Microsoft's (the Windows zips' C runtime and SDK) and Google's (the Android SDK) terms.
tag=""; code=""; want_desktop=0; want_android=0; want_macos=0; game_dir=""; ms=""; gsdk=0; do_fetch=1; debug=0; any_tag=0
build_args() {
  while [[ $# -gt 0 ]]; do
    case "$1" in
      --code) code="${2:?--code needs a number}"; shift 2 ;;
      --desktop) want_desktop=1; shift ;;
      --android) want_android=1; shift ;;
      --macos) want_macos=1; shift ;;
      --game-dir) game_dir="${2:?--game-dir needs a folder}"; shift 2 ;;
      --accept-microsoft-license) ms="--accept-microsoft-license"; shift ;;
      --accept-android-sdk-license) gsdk=1; shift ;;
      --no-fetch) do_fetch=0; shift ;;
      --any-tag) any_tag=1; shift ;;
      --debug) debug=1; export APK_DEBUG=1; shift ;;
      -h|--help) sed -n '2,/^set -/p' "$0" | sed '$d; s/^# \{0,1\}//' >&2; exit 0 ;;
      -*) echo "unknown option $1 (--help)" >&2; exit 2 ;;
      *) [[ -z "$tag" ]] && tag="$1" || { echo "unexpected $1" >&2; exit 2; }; shift ;;
    esac
  done
  [[ -n "$tag" ]] || { echo "usage: $0 <tag> [options] (--help)" >&2; exit 2; }
  [[ $any_tag == 1 || "$tag" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "the tag looks like v0.1.0 (--any-tag takes another name)" >&2; exit 2; }
  [[ "$tag" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "the tag may hold letters, digits, . _ - only" >&2; exit 2; }
  if [[ $want_desktop == 0 && $want_android == 0 && $want_macos == 0 ]]; then want_desktop=1; want_android=1; fi
  if [[ $debug == 1 && -z "$code" ]]; then code=1; fi
  if [[ $want_android == 1 && ! "$code" =~ ^[1-9][0-9]*$ ]]; then echo "the Android app needs --code <version code> (above the published app's); or build only --desktop" >&2; exit 2; fi
}
export PATH="$repo/build/tools/clang-cl-bin:$PATH"     # clang-cl, made by fetch-deps.sh when the system has none
step() { echo; echo "=== $(date +%H:%M:%S) $*"; }
macos_image() {   # macos_image: the game's scripts/package-macos.sh <tag> on the Mac (MAC_HOST must answer over ssh without a password)
  local host="${MAC_HOST:-MacBookPro}"
  ssh -o BatchMode=yes -o ConnectTimeout=15 "$host" true 2> /dev/null ||
    { echo "--macos: no answer from the Mac $host over ssh (set MAC_HOST; passwordless ssh: docs/MACOS.md)" >&2; exit 2; }
  step "macOS disk image (on $host)"
  "$GAME_FOLDER/scripts/package-macos.sh" "$tag"
}
host_check() {   # host_check <apt packages> -- <commands>: stops with the apt line when a command is missing
  local pk="$1"; shift; local miss=() c
  for c in "$@"; do command -v "$c" > /dev/null 2>&1 || miss+=("$c"); done
  if [[ ${#miss[@]} -gt 0 ]]; then echo "missing on this machine: ${miss[*]}" >&2; echo "Debian/Ubuntu: sudo apt install $pk" >&2; exit 2; fi
}
py_check() {     # py_check <apt packages> <module...>
  local pk="$1"; shift; local m
  for m in "$@"; do python3 -c "import $m" 2> /dev/null || { echo "python3 lacks the module $m" >&2; echo "Debian/Ubuntu: sudo apt install $pk" >&2; exit 2; }; done
}
android_sdk() {  # installs the Android SDK/NDK when missing; the license must be accepted with --accept-android-sdk-license
  . "$repo/scripts/android-env.sh" 2> /dev/null || true
  if [[ -d "${ANDROID_NDK:-/nonexistent}" && -d "$ANDROID_HOME/build-tools" && -x "${JAVA_HOME:-/nonexistent}/bin/javac" ]]; then return 0; fi
  [[ $gsdk == 1 ]] || { echo "no Android SDK/NDK or no JDK 17 to 21: run again with --accept-android-sdk-license (it installs them into third_party/android-sdk and third_party/jdk), or set ANDROID_HOME, ANDROID_NDK and JAVA_HOME" >&2; exit 2; }
  "$repo/scripts/fetch-android-sdk.sh" --accept-android-sdk-license; . "$repo/scripts/android-env.sh"
}
