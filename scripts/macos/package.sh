# The steps every game's macOS package takes (games/<game>/scripts/package-macos.sh sources this file on the Mac; docs/MACOS.md).
# An app is OldUnreal's app out of its disk image with our files added, signed again ad hoc and put into a disk image of ours:
#
#   mac_app_from_dmg <dmg> <dmg sha256> <app in the image> <executable, relative to the app> <its sha256> <new app path>
#   mac_snapshot <app> <state file>         what the app holds (path list and SHA-256 of each file), before our changes
#   mac_check_changes <app> <state file> "<added paths>" "<changed paths>" ["<removed paths>"]
#                                           exactly these files were added or changed (paths as ./Contents/..., byte order)
#   mac_launcher <app>                      tools/macos/launcher.c as Contents/MacOS/Launcher (the app's executable), universal
#   mac_plist <app> <id> <name> <tag>       CFBundleExecutable Launcher, identifier, name, version from the tag, macOS 11
#   mac_icon <app> <png>                    the game's icon (Finder, the Dock, Launchpad): Contents/Resources/AppIcon.icns made
#                                           from the picture (all sizes, 16 to 1024 pixels) and named in Info.plist (OldUnreal's
#                                           Unreal2.icns stays in the app, unused)
#   mac_sign <app> <file>...                signs the files (added or changed in Contents/MacOS, where macOS treats every file as
#                                           code: data files get their signature in extended attributes), then the app; verifies
#   mac_ou_wrap <app> <engine folder> <what> ["<paths>"]
#                                           (<paths>: changed files that are wholly ours, such as packages rebuilt from our sources, which
#                                           the Linux and Windows packages carry too: carried whole instead of as a delta)
#                                           the finished app becomes the setup app the disk image carries (docs/MACOS.md, "First
#                                           start"): none of OldUnreal's files, but our files (payload/), byte deltas of the files we
#                                           change (taken before signing), the list of OldUnreal's app and scripts/macos/ou-setup.sh,
#                                           which downloads OldUnreal's disk image at the first start and makes this same app in
#                                           ~/Library/Application Support/<engine folder>; <what> names the download in its texts.
#                                           Checked here: the setup run from the local disk image (fresh and as an update) makes the
#                                           app file for file, and no file of the setup app is one of OldUnreal's
#   mac_zip <setup app> <recomplauncher.json> <README> <zip>
#                                           the setup app at the top of a zip, for RecompLauncher (it picks a zip before a disk image and
#                                           reads recomplauncher.json beside the app). A zip carries no extended attributes: checked here
#                                           from a plain unzip, as the launcher does it, that the app verifies and that its --prepare makes a
#                                           game's app that verifies; writes <zip>.sha256
#   mac_dmg <folder> <volume name> <dmg>    the folder as a compressed APFS disk image with a link to Applications; checks that every app
#                                           in it verifies when copied out, as a player gets it; writes <dmg>.sha256
set -euo pipefail
export LC_ALL=C   # (byte order for sort and comm)
mac_pkg_repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
[[ $(uname) == Darwin ]] || { echo "scripts/macos/package.sh runs on macOS" >&2; exit 2; }

mac_app_from_dmg() {
  local dmg="$1" dsum="$2" inner="$3" exe="$4" esum="$5" app="$6" mnt
  [[ "$(shasum -a 256 "$dmg" | cut -d' ' -f1)" == "$dsum" ]] || { echo "$dmg: not the disk image OldUnreal published" >&2; return 2; }
  mnt="$(mktemp -d)"
  hdiutil attach -quiet -nobrowse -readonly -noautoopen -mountpoint "$mnt" "$dmg"
  rm -rf "$app"; mkdir -p "$(dirname "$app")"
  ditto "$mnt/$inner" "$app" || { hdiutil detach -quiet "$mnt"; return 2; }
  hdiutil detach -quiet "$mnt"; rmdir "$mnt"
  [[ "$(shasum -a 256 "$app/$exe" | cut -d' ' -f1)" == "$esum" ]] || { echo "$app/$exe: not OldUnreal's executable" >&2; return 2; }
  MAC_OU_DMG="$(mac_abs "$dmg")"; MAC_OU_DSUM="$dsum"; MAC_OU_INNER="$inner"; MAC_OU_EXE="$exe"; MAC_OU_ESUM="$esum"   # (mac_ou_wrap)
}

mac_abs() { echo "$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"; }

mac_snapshot() {
  local app="$1" st; st="$(mac_abs "$2")"
  (cd "$app" && find . -type f -o -type l | grep -v '/_CodeSignature/' | sort) > "$st.list"
  (cd "$app" && find . -type f | grep -v '/_CodeSignature/' | sort | while IFS= read -r f; do shasum -a 256 "$f"; done) > "$st.sha"
  MAC_OU_STATE="$st"
}

mac_check_changes() {
  local app="$1" st want_add="$3" want_chg="$4" want_rm="${5:-}" added changed removed f; st="$(mac_abs "$2")"
  for f in ./Contents/MacOS/ouprogress ./Contents/Resources/progress.sh; do [[ -e "$app/$f" ]] && want_add+=" $f"; done   # (mac_launcher)
  (cd "$app" && find . -type f -o -type l | grep -v '/_CodeSignature/' | sort) > "$st.now"
  added="$(comm -13 "$st.list" "$st.now" | tr '\n' ' ')"
  [[ "$added" == "$(printf '%s\n' $want_add | sort | tr '\n' ' ')" ]] || { echo "added files differ from the list: $added" >&2; return 2; }
  removed="$(comm -23 "$st.list" "$st.now" | tr '\n' ' ')"
  [[ "$removed" == "$( [[ -z "$want_rm" ]] || printf '%s\n' $want_rm | sort | tr '\n' ' ')" ]] || { echo "files of OldUnreal's app went missing: $removed" >&2; return 2; }
  changed="$(cd "$app" && { shasum -a 256 -c "$st.sha" 2>/dev/null || true; } | grep -v ': OK$' | grep -v ': FAILED open or read$' | sed 's/: FAILED$//' | sort | tr '\n' ' ')"
  [[ "$changed" == "$(printf '%s\n' $want_chg | sort | tr '\n' ' ')" ]] || { echo "changed files differ from the list: $changed" >&2; return 2; }
  # for mac_ou_wrap: the lists, and the changed files as they are before signing (the deltas are made from these)
  printf '%s\n' $added > "$st.added"; printf '%s\n' $changed > "$st.changed"; printf '%s\n' $removed > "$st.removed"
  rm -rf "$st.unsigned"; for f in $changed; do mkdir -p "$st.unsigned/$(dirname "$f")"; cp -p "$app/$f" "$st.unsigned/$f"; done
  rm -f "$st.now"
}

mac_launcher() {   # (also the first start's progress window, tools/macos/ouprogress.m, and progress.sh for the start script)
  clang -arch arm64 -arch x86_64 -mmacosx-version-min=11.0 -O2 -Wall -Werror "$mac_pkg_repo/tools/macos/launcher.c" -o "$1/Contents/MacOS/Launcher"
  clang -arch arm64 -arch x86_64 -mmacosx-version-min=11.0 -O2 -Wall -Werror -fobjc-arc -framework Cocoa \
    "$mac_pkg_repo/tools/macos/ouprogress.m" -o "$1/Contents/MacOS/ouprogress"
  codesign --force -s - "$1/Contents/MacOS/ouprogress"
  install -m 644 "$mac_pkg_repo/tools/macos/progress.sh" "$1/Contents/Resources/progress.sh"
}

mac_plist() {
  local p="$1/Contents/Info.plist" v="${4#v}"
  local pb=/usr/libexec/PlistBuddy
  # (this is the game's app, made at the first start in Application Support: <id>.engine; the setup app players open is <id>, mac_ou_wrap)
  $pb -c "Set :CFBundleExecutable Launcher" "$p"; $pb -c "Set :CFBundleIdentifier $2.engine" "$p"; $pb -c "Set :CFBundleName $3" "$p"
  $pb -c "Delete :CFBundleDisplayName" "$p" 2>/dev/null || true
  for k in CFBundleShortVersionString CFBundleVersion; do $pb -c "Delete :$k" "$p" 2>/dev/null || true; $pb -c "Add :$k string $v" "$p"; done
  $pb -c "Delete :CFBundleGetInfoString" "$p" 2>/dev/null || true; $pb -c "Add :CFBundleGetInfoString string $3 $4" "$p"
  $pb -c "Delete :LSMinimumSystemVersion" "$p" 2>/dev/null || true; $pb -c "Add :LSMinimumSystemVersion string 11.0" "$p"
  plutil -lint "$p" >/dev/null
}

mac_icon() {
  local app="$1" png="$2" tmp set s
  [[ -f "$png" ]] || { echo "no icon $png" >&2; return 2; }
  tmp="$(mktemp -d)"; set="$tmp/AppIcon.iconset"; mkdir "$set"
  for s in 16 32 128 256 512; do
    sips -s format png -z $s $s "$png" --out "$set/icon_${s}x${s}.png" >/dev/null
    sips -s format png -z $((s * 2)) $((s * 2)) "$png" --out "$set/icon_${s}x${s}@2x.png" >/dev/null
  done
  iconutil -c icns "$set" -o "$app/Contents/Resources/AppIcon.icns"; rm -rf "$tmp"
  /usr/libexec/PlistBuddy -c "Set :CFBundleIconFile AppIcon.icns" "$app/Contents/Info.plist"
  plutil -lint "$app/Contents/Info.plist" >/dev/null
}

mac_sign() {
  local app="$1"; shift
  [[ $# -gt 0 ]] && codesign --force -s - "$@"
  codesign --force -s - "$app"
  codesign --verify --deep --strict "$app"
}

# mac_python <aarch64 tarball> <x86_64 tarball> <out dir>: one universal Python from python-build-standalone's two
# install_only_stripped builds, for scripts only: no headers, build files, pip, tests, Tk, IDLE or bytecode caches. Each Mach-O
# pair joined with lipo; every other file must be the same in both, but for the build's own description (_sysconfigdata,
# _sysconfig_vars, build-details.json: the arm64 one is kept). Signed ad hoc file by file (the app's signature then covers them).
# The standard library is compiled to bytecode here (the same for both architectures).
# mac_python ... <out dir> <wheels dir> [trim function]: also the wheels of <wheels dir>/arm64 and <wheels dir>/x86_64 (the same
# packages for each architecture) in site-packages. Their build leftovers go (static libraries, C headers, Cython sources, type
# stubs, tests); the trim function, given each site-packages folder, may remove more. Files only one architecture's wheel has
# (x86_64's OpenBLAS: arm64's NumPy uses Accelerate) stay thin; the wheels' records and NumPy's and SciPy's __config__.py
# (build information for show_config) are arm64's.
mac_python() {
  local a="$1" x="$2" out="$3" wh="${4:-}" trim="${5:-}" w f bad=0 n=0 sp
  w="$(mktemp -d)"; mkdir -p "$w/a" "$w/x"
  tar -xzf "$a" -C "$w/a"; tar -xzf "$x" -C "$w/x"
  if [[ -n "$wh" ]]; then
    for d in a:arm64 x:x86_64; do
      sp="$(echo "$w/${d%%:*}"/python/lib/python3.*/site-packages)"
      for f in "$wh/${d#*:}"/*.whl; do unzip -q -o "$f" -d "$sp" || { rm -rf "$w"; return 1; }; done
      ( cd "$sp" && find . -type d \( -name tests -o -name include \) -prune -exec rm -rf {} + &&
        find . \( -name '*.a' -o -name '*.h' -o -name '*.pxd' -o -name '*.pyx' -o -name '*.pyi' -o -name conftest.py \) -delete &&
        find . -type d -empty -delete )
      [[ -z "$trim" ]] || "$trim" "$sp"
    done
    # files only x86_64 has: copied into the arm64 tree as they are (thin), so the trees compare equal below
    while IFS= read -r -d '' f; do
      [[ -e "$w/a/python/$f" ]] || { mkdir -p "$(dirname "$w/a/python/$f")"; cp -p "$w/x/python/$f" "$w/a/python/$f"; echo "mac_python: ${f#./} x86_64 only"; }
    done < <(cd "$w/x/python" && find ./lib/python3.*/site-packages -type f -print0)
    while IFS= read -r -d '' f; do
      [[ -e "$w/x/python/$f" ]] || { echo "mac_python: ${f#./} is arm64 only" >&2; rm -rf "$w"; return 1; }
    done < <(cd "$w/a/python" && find ./lib/python3.*/site-packages -type f -print0)
  fi
  for d in "$w/a/python" "$w/x/python"; do
    ( cd "$d" && rm -rf include share lib/pkgconfig lib/itcl* lib/tcl* lib/tk* lib/thread* lib/libtcl* lib/libtk* \
        lib/python3.*/config-3.*-darwin lib/python3.*/test lib/python3.*/idlelib lib/python3.*/tkinter lib/python3.*/turtledemo \
        lib/python3.*/ensurepip lib/python3.*/site-packages/pip* lib/python3.*/lib-dynload/_tkinter* &&
      find . -name __pycache__ -prune -exec rm -rf {} + &&
      find bin -mindepth 1 ! -name python3 ! -name 'python3.[0-9]' ! -name 'python3.[0-9][0-9]' -exec rm -rf {} + )
  done
  [[ -z "$wh" ]] || (cd "$w/a/python" && find ./lib/python3.*/site-packages -type f) | while IFS= read -r f; do
    [[ -e "$w/x/python/$f" ]] || { mkdir -p "$(dirname "$w/x/python/$f")"; cp -p "$w/a/python/$f" "$w/x/python/$f"; }   # (the thin ones)
  done
  [[ "$(cd "$w/a/python" && find . | sort)" == "$(cd "$w/x/python" && find . | sort)" ]] || { echo "mac_python: the two trees hold other files" >&2; rm -rf "$w"; return 1; }
  while IFS= read -r -d '' f; do
    if file -b "$w/a/python/$f" | grep -q '^Mach-O' && cmp -s "$w/a/python/$f" "$w/x/python/$f"; then
      codesign --force -s - "$w/a/python/$f" 2>/dev/null; n=$((n+1))                 # (one architecture only: kept thin)
    elif file -b "$w/a/python/$f" | grep -q '^Mach-O'; then
      lipo -create -output "$w/a/python/$f.u" "$w/a/python/$f" "$w/x/python/$f" && mv "$w/a/python/$f.u" "$w/a/python/$f"
      codesign --force -s - "$w/a/python/$f" 2>/dev/null; n=$((n+1))
    elif ! cmp -s "$w/a/python/$f" "$w/x/python/$f"; then
      case "$f" in */_sysconfigdata_*|*/_sysconfig_vars_*|*/build-details.json|*.dist-info/RECORD|*.dist-info/WHEEL|*/site-packages/numpy/__config__.py|*/site-packages/scipy/__config__.py) ;;
        *) echo "mac_python: $f differs" >&2; bad=1 ;; esac
    fi
  done < <(cd "$w/a/python" && find . -type f ! -type l -print0)
  [[ $bad == 0 ]] || { rm -rf "$w"; return 1; }
  # the standard library's bytecode, made here: the app's files must not change after signing (run its scripts with -B). Made
  # before the move: nothing may run from inside an app whose signature is not valid (yet), or macOS kills it and shows the
  # player's screen an "is damaged" dialog
  "$w/a/python/bin/python3" -I -m compileall -q -j0 "$w/a/python"/lib/python3.* > /dev/null || { echo "mac_python: compileall failed" >&2; rm -rf "$w"; return 1; }
  rm -rf "$out"; mkdir -p "$(dirname "$out")"; mv "$w/a/python" "$out"; rm -rf "$w"
  echo "mac_python: $n Mach-O files universal, $(du -sh "$out" | cut -f1)"
}

mac_ou_wrap() {
  local app="$1" efolder="$2" what="$3" whole=" ${4:-} " st="$MAC_OU_STATE" w f d n=0 id runs ours ourtotal=0 key url bytes name bid ver icon
  [[ -n "$st" && -f "$st.added" && -n "${MAC_OU_DMG:-}" ]] || { echo "mac_ou_wrap: run mac_app_from_dmg, mac_snapshot and mac_check_changes first" >&2; return 2; }
  read -r key url bytes < <(awk -v f="$(basename "$MAC_OU_DMG")" -v s="$MAC_OU_DSUM" '!/^#/ && $2 == f && $3 == s { print $1, $6, $4 }' "$mac_pkg_repo/packaging/setup/oldunreal.manifest")
  [[ -n "$url" ]] || { echo "mac_ou_wrap: $(basename "$MAC_OU_DMG") with that SHA-256 is not in packaging/setup/oldunreal.manifest" >&2; return 2; }
  name="$(basename "$app" .app)"; local pb=/usr/libexec/PlistBuddy
  bid="$($pb -c 'Print :CFBundleIdentifier' "$app/Contents/Info.plist")"; bid="${bid%.engine}"
  ver="$($pb -c 'Print :CFBundleShortVersionString' "$app/Contents/Info.plist")"
  w="$(mktemp -d)"; local W="$w/$name.app"; local O="$W/Contents/Resources/ou"
  mkdir -p "$W/Contents/MacOS" "$O/payload" "$O/deltas" "$w/stock"
  # OldUnreal's app again, for the deltas
  local mnt; mnt="$(mktemp -d)"; hdiutil attach -quiet -nobrowse -readonly -noautoopen -mountpoint "$mnt" "$MAC_OU_DMG"
  ditto "$mnt/$MAC_OU_INNER" "$w/stock/app.app"; hdiutil detach -quiet "$mnt"; rmdir "$mnt"
  # our files, as signed (data files in Contents/MacOS carry their signature in extended attributes: ditto keeps them)
  while IFS= read -r f; do
    [[ -n "$f" ]] || continue
    if [[ -L "$app/$f" ]]; then mkdir -p "$(dirname "$O/payload/$f")"; ln -s "$(readlink "$app/$f")" "$O/payload/$f"   # (ditto would copy the target)
    else ditto "$app/$f" "$O/payload/$f"; fi
  done < "$st.added"
  [[ ! -f "$app/Contents/Resources/gamefolder.sh" ]] || cp "$app/Contents/Resources/gamefolder.sh" "$O/"   # (--prepare's check of the game folder)
  cp "$st.added" "$O/added.txt"; cp "$st.removed" "$O/removed.txt"; cp "$st.list" "$O/stock.list"; cp "$st.sha" "$O/stock.sha"
  # the changed files: deltas from OldUnreal's to ours before signing; the identifier each was signed with (-: not signed)
  : > "$O/deltas.txt"; : > "$O/replaced.txt"
  while IFS= read -r f; do
    [[ -n "$f" ]] || continue
    if [[ "$whole" == *" $f "* ]]; then ditto "$app/$f" "$O/payload/$f"; echo "$f" >> "$O/replaced.txt"; continue; fi
    n=$((n + 1)); d="$n.oud"
    read -r runs ours < <(python3 -I "$mac_pkg_repo/tools/macos/mac_ou_delta.py" make "$w/stock/app.app/$f" "$st.unsigned/$f" "$O/deltas/$d")
    [[ -n "$ours" ]] || { echo "mac_ou_wrap: no delta for $f" >&2; rm -rf "$w"; return 2; }
    (( ours <= 1048576 )) || { echo "mac_ou_wrap: the delta of $f holds $ours bytes (moved code?)" >&2; rm -rf "$w"; return 2; }
    ourtotal=$((ourtotal + ours))
    id="$( { codesign -d -v "$app/$f" 2>&1 || true; } | sed -n 's/^Identifier=//p')"; [[ "$f" == ./Contents/MacOS/* && -n "$id" ]] || id=-
    printf '%s\t%s\t%s\n' "$f" "$d" "$id" >> "$O/deltas.txt"
  done < "$st.changed"
  # every file of the finished app but those the player's Mac signs itself (the changed ones, the main executable, the seal)
  (cd "$app" && find . -type f | grep -v '/_CodeSignature/' | sort | while IFS= read -r f; do
     [[ "$f" == ./Contents/MacOS/Launcher ]] && continue
     awk -F'\t' -v f="$f" '$1 == f && $3 != "-" { found = 1 } END { exit !found }' "$O/deltas.txt" && continue
     shasum -a 256 "$f"; done) > "$O/final.sha"
  # none of OldUnreal's files: no payload file is one of the stock app's
  local dup; dup="$( (cd "$O/payload" && find . -type f -exec shasum -a 256 {} + | cut -d' ' -f1 | sort -u) | comm -12 - <(cut -d' ' -f1 "$st.sha" | sort -u))"
  [[ -z "$dup" ]] || { echo "mac_ou_wrap: payload files equal to OldUnreal's: $dup" >&2; rm -rf "$w"; return 2; }
  local ouid; ouid="$(cat "$O/final.sha" "$O/deltas.txt" "$O/removed.txt" "$O"/deltas/* | shasum -a 256 | cut -c1-16)"
  { printf "OU_NAME='%s'\nOU_TITLE='%s'\nOU_WHAT='%s'\nOU_ENGINE_DIR='%s'\nOU_KEY='%s'\nOU_FILE='%s'\n" "$name" "$name" "$what" "$efolder" "$key" "$(basename "$MAC_OU_DMG")"
    printf "OU_SHA='%s'\nOU_BYTES='%s'\nOU_URL='%s'\nOU_INNER='%s'\nOU_EXE='./%s'\nOU_EXE_SHA='%s'\nOU_ID='%s'\n" "$MAC_OU_DSUM" "$bytes" "$url" "$MAC_OU_INNER" "$MAC_OU_EXE" "$MAC_OU_ESUM" "$ouid"
  } > "$O/setup.conf"
  # the setup app: the launcher, the delta tool, the progress window, the setup script, the icon (ours only), Info.plist
  mkdir -p "$W/Contents/Resources"; mac_launcher "$W"; rm -f "$W/Contents/Resources/progress.sh"
  clang -arch arm64 -arch x86_64 -mmacosx-version-min=11.0 -O2 -Wall -Werror "$mac_pkg_repo/tools/macos/oupatch.c" -o "$W/Contents/MacOS/oupatch"
  install -m 755 "$mac_pkg_repo/scripts/macos/ou-setup.sh" "$W/Contents/Resources/launch.sh"
  icon=""; grep -qx ./Contents/Resources/AppIcon.icns "$st.added" && { cp "$app/Contents/Resources/AppIcon.icns" "$W/Contents/Resources/"; icon=AppIcon.icns; }
  local P="$W/Contents/Info.plist"
  printf '<?xml version="1.0" encoding="UTF-8"?>\n<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">\n<plist version="1.0"><dict></dict></plist>\n' > "$P"
  $pb -c "Add :CFBundleExecutable string Launcher" -c "Add :CFBundleIdentifier string $bid" -c "Add :CFBundleName string $name" \
      -c "Add :CFBundlePackageType string APPL" -c "Add :CFBundleShortVersionString string $ver" -c "Add :CFBundleVersion string $ver" \
      -c "Add :CFBundleInfoDictionaryVersion string 6.0" -c "Add :LSMinimumSystemVersion string 11.0" -c "Add :NSHighResolutionCapable bool true" "$P"
  [[ -z "$icon" ]] || $pb -c "Add :CFBundleIconFile string $icon" "$P"
  plutil -lint "$P" >/dev/null
  codesign --force -s - "$W/Contents/MacOS/oupatch" "$W/Contents/MacOS/ouprogress"
  codesign --force -s - "$W"; codesign --verify --deep --strict "$W"
  # the check: the setup from the local disk image in a test home makes the finished app file for file, fresh and as an update
  local th="$w/home" made pass
  mac_tree() { (cd "$1" && find . -type f -o -type l | sort | while IFS= read -r f; do if [[ -L "$f" ]]; then echo "$f -> $(readlink "$f")"; else shasum -a 256 "$f"; fi; done); }
  for pass in fresh update; do
    [[ $pass == update ]] && echo old > "$th/Library/Application Support/$efolder/installed/id"
    made="$(env -i HOME="$th" PATH=/usr/bin:/bin:/usr/sbin:/sbin OU_NO_GUI=1 OU_ASSUME_YES=1 OU_SETUP_ONLY=1 OU_LOCAL_DIR="$(dirname "$MAC_OU_DMG")" \
      /bin/bash "$W/Contents/Resources/launch.sh" 2> "$w/setup-$pass.log" | tail -1)"
    [[ -n "$made" && -d "$made" ]] || { echo "mac_ou_wrap: the setup ($pass) failed:" >&2; tail -5 "$w/setup-$pass.log" >&2; rm -rf "$w"; return 2; }
    if [[ "$(mac_tree "$made")" != "$(mac_tree "$app")" ]]; then
      echo "mac_ou_wrap: the app the setup made ($pass) differs from the built one:" >&2; diff <(mac_tree "$made") <(mac_tree "$app") | head >&2; rm -rf "$w"; return 2
    fi
    codesign --verify --deep --strict "$made" || { rm -rf "$w"; return 2; }
  done
  [[ -z "$(ls "$th/Library/Application Support/$efolder" | grep -vx -e "$name.app" -e stock -e installed)" ]] || { echo "mac_ou_wrap: the setup left other files" >&2; rm -rf "$w"; return 2; }
  echo "mac_ou_wrap: $(grep -c . "$O/added.txt") files of ours, $(grep -c . "$O/replaced.txt") of ours in place of OldUnreal's, $n deltas ($ourtotal bytes of ours), $(grep -c . "$O/removed.txt") removed; the setup (from $(basename "$MAC_OU_DMG"), fresh and as an update) makes the app file for file"
  rm -rf "$app"; mv "$W" "$app"; rm -rf "$w"
}

mac_zip() {
  local app="$1" json="$2" readme="$3" zip t made; mkdir -p "$(dirname "$4")"; zip="$(mac_abs "$4")"; t="$(mktemp -d)"
  mkdir "$t/in" "$t/out" "$t/data" "$t/home"
  ditto --norsrc --noextattr --noqtn "$app" "$t/in/$(basename "$app")"
  install -m 644 "$json" "$t/in/recomplauncher.json"; install -m 644 "$readme" "$t/in/README.txt"
  rm -f "$zip"; (cd "$t/in" && zip -qryX "$zip" .)
  ! unzip -Z1 "$zip" | grep -E '(^|/)(__MACOSX|\._|\.DS_Store)' || { echo "$zip holds Finder files" >&2; rm -rf "$t"; return 2; }
  unzip -q "$zip" -d "$t/out"
  codesign --verify --deep --strict "$t/out/$(basename "$app")" || { echo "the app in the zip does not verify" >&2; rm -rf "$t"; return 2; }
  made="$(env -i HOME="$t/home" PATH=/usr/bin:/bin:/usr/sbin:/sbin RECOMPLAUNCHER=1 RECOMPLAUNCHER_DATA="$t/data" OU_SETUP_ONLY=1 OU_LOCAL_DIR="$(dirname "$MAC_OU_DMG")" \
    "$t/out/$(basename "$app")/Contents/MacOS/Launcher" --prepare --download-patch --accept-oldunreal-license 2> "$t/log" | tail -1)"
  [[ -d "$made" ]] && codesign --verify --deep --strict "$made" || { echo "the setup from the zip failed:" >&2; tail -5 "$t/log" >&2; rm -rf "$t"; return 2; }
  [[ -z "$(ls -A "$t/home")" ]] || { echo "the setup from the zip wrote into the home folder" >&2; rm -rf "$t"; return 2; }
  rm -rf "$t"; (cd "$(dirname "$zip")" && shasum -a 256 "$(basename "$zip")" > "$(basename "$zip").sha256")
}

mac_dmg() {
  local src="$1" vol="$2" dmg="$3" mnt a
  [[ -e "$src/Applications" ]] || ln -s /Applications "$src/Applications"
  rm -f "$dmg"; mkdir -p "$(dirname "$dmg")"
  # APFS (macOS 10.13 or newer; the apps need 11): it keeps the extended attributes the data files' signatures are in, and 7z
  # (scripts/check-no-oldunreal.sh) reads it. "hdiutil create -srcfolder -fs HFS+" wrote an image hdiutil itself called corrupt
  # (macOS 27, NAB's setup app, every time)
  hdiutil create -quiet -volname "$vol" -srcfolder "$src" -format UDZO -fs APFS "$dmg"
  hdiutil verify -quiet "$dmg" || { echo "$dmg does not verify" >&2; return 2; }
  mnt="$(mktemp -d)"; hdiutil attach -quiet -nobrowse -readonly -noautoopen -mountpoint "$mnt" "$dmg"
  local chk; chk="$(mktemp -d)"
  for a in "$mnt"/*.app; do
    ditto "$a" "$chk/$(basename "$a")"
    codesign --verify --deep --strict "$chk/$(basename "$a")" || { hdiutil detach -quiet "$mnt"; echo "$(basename "$a") in the image does not verify" >&2; return 2; }
  done
  hdiutil detach -quiet "$mnt"; rmdir "$mnt"; rm -rf "$chk"
  (cd "$(dirname "$dmg")" && shasum -a 256 "$(basename "$dmg")" > "$(basename "$dmg").sha256")
}
