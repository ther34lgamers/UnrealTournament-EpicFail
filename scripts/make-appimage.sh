#!/usr/bin/env bash
# Make the Linux AppImages from the Linux release zips: one .AppImage per zip, next to it.
#
#   scripts/make-appimage.sh [--package <folder>] <release zip or extracted folder>...      (--package: the private full AppImage, below)
#   scripts/make-appimage.sh build/release/NerfArenaBlast-RePumped-20261129-v0.1.4-linux-amd64.zip
#     -> build/release/NerfArenaBlast-RePumped-20261129-v0.1.4-linux-amd64.AppImage
#   scripts/make-appimage.sh build/release/UnrealGold-v0.1.1-linux-{x86,x64,arm64}.zip
#   scripts/make-appimage.sh build/release/DS9TheFallen-v0.1.5-linux-amd64.zip
#
# scripts/package-release.sh, scripts/package-desktop.sh and scripts/linux-release.sh run
# this for each Linux zip they make; run it by hand to wrap zips built earlier. Needs: mksquashfs (squashfs-tools), unzip, and
# the AppImage runtimes from scripts/fetch-deps.sh (build/tools/appimage-runtime/runtime-<arch>). No FUSE, appimagetool or root
# is needed to build.
#
# How an AppImage is put together (https://github.com/AppImage/type2-runtime): it is one file, a small static ELF program (the
# "runtime", one per CPU architecture) with a squashfs image appended directly after it. Started, the runtime mounts the image
# read-only (FUSE) at /tmp/.mount_*, sets APPDIR (the mount), APPIMAGE (the file) and OWD (the caller's folder), and runs the
# image's top-level AppRun; when AppRun exits, it unmounts. The image's top also holds a .desktop file and its icon (and
# .DirIcon), which desktop integration tools (AppImageLauncher, Gear Lever) read. So the steps per zip are:
#
#   1. find out which game and CPU the zip is for: the zip's app/ folder (scripts/make-linux-package.sh made it) has game.id (the
#      game: packaging/appimage/<game>.conf holds the rest) and game/.ou-arch (the CPU, so the runtime);
#   2. make the AppDir in build/appimage/<name>/ (a copy of the zip's app/ plus the menu entry):
#        AppRun          packaging/appimage/AppRun, the same for every game: finds the player's game files (the AppImage's own
#                        folder, else the folder chosen at the first start), downloads OldUnreal's engine at the first start and lays
#                        the port's files over it (packaging/setup, game.conf's ou_plan and ou_patch: the AppImage holds none of
#                        OldUnreal's files, which may not be redistributed), builds a writable copy-by-symlink of the install and
#                        runs the launcher from there (AppRun's header explains it)
#        game.conf       packaging/appimage/<game>.conf: the game's name, its launcher, the game files to look for
#        game/           the port's own files (the payload), unchanged
#        setup/          the download library and the pinned downloads (oldunreal.manifest)
#        recomplauncher.json    RecompLauncher's profile, when the zip has one beside its start script
#        <id>.desktop, <id>.png, .DirIcon    the menu entry and icon (the icon is the Android app's launcher icon)
#   3. pack the AppDir into a squashfs image (zstd; root-owned files; the files' times as they are in the zip) and append it to
#      the runtime: the result is the .AppImage, made executable.
#
# The zips stay as they are (they are still published); the AppImage only wraps one. A player who has a zip install can put the
# AppImage into that folder: it uses the game files there and carries the zip install's settings and saves over (AppRun).
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo="$(cd "$here/.." && pwd)"                       # the repository's top folder
runtimes="$repo/build/tools/appimage-runtime"
[[ $# -gt 0 && "$1" != -h && "$1" != --help ]] || { sed -n '2,/^set -euo/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0; }
embed=""; if [[ "${1:-}" == --package ]]; then embed="$(readlink -f "${2:?--package needs the folder}")"; shift 2; fi
[[ -z "$embed" || -f "$embed/.ou-stamp" ]] || { echo "$embed: not a package the first start made (no .ou-stamp)" >&2; exit 2; }
for c in mksquashfs unzip; do command -v $c >/dev/null || { echo "$c is needed (squashfs-tools, unzip)" >&2; exit 2; }; done

for input in "$@"; do
  # ---------------------------------------------------------------- the zip's content
  input="$(readlink -f "$input")"
  name="$(basename "$input")"; name="${name%.zip}"
  outdir="$(dirname "$input")"
  work="$repo/build/appimage/$name"; rm -rf "$work"; mkdir -p "$work"
  if [[ -d "$input" ]]; then src="$input"
  else src="$work/zip"; unzip -q "$input" -d "$src"; fi
  # the package's app/ folder is the AppDir's content (scripts/make-linux-package.sh): AppRun, game.conf, game.id (nab, unreal, ds9,
  # khg or ut), setup/ (the download library and its manifest) and game/ (our files; none of OldUnreal's), game/.ou-arch (amd64, arm64, x86)
  appsrc="$(find "$src" -maxdepth 3 -type f -name AppRun -print -quit 2>/dev/null)"; appsrc="${appsrc%/AppRun}"
  [[ -n "$appsrc" && -f "$appsrc/game.id" && -f "$appsrc/game/.ou-arch" ]] ||
    { echo "$input: not a Linux package of one of the five games (no app/AppRun, app/game.id, app/game/.ou-arch; scripts/make-linux-package.sh makes them)" >&2; exit 1; }
  game="$(cat "$appsrc/game.id")"; conf="$repo/packaging/appimage/$game.conf"
  # shellcheck source=/dev/null
  unset APPIMAGE_ICON APPIMAGE_PACKAGE_ICON         # (a profile sets one of them: none carries over from the previous zip's)
  source "$conf"                                   # APPIMAGE_ICON, APP_ID, APP_NAME, LAUNCHER, ...
  arch=""
  case "$(cat "$appsrc/game/.ou-arch")" in amd64) arch=x86_64 ;; arm64) arch=aarch64 ;; x86) arch=i686 ;; esac
  [[ -n "$arch" ]] || { echo "$input: unknown CPU in game/.ou-arch" >&2; exit 1; }
  runtime="$runtimes/runtime-$arch"
  [[ -f "$runtime" ]] || { echo "missing $runtime: run scripts/fetch-deps.sh" >&2; exit 2; }
  echo "== $name ($game, $arch)"

  # ---------------------------------------------------------------- the AppDir
  app="$work/AppDir"; mkdir -p "$app"
  cp -a "$appsrc/." "$app/"
  [[ -f "$app/AppRun" && -f "$app/game.conf" && -d "$app/game" ]] || { echo "$input: the package's app folder is incomplete" >&2; exit 1; }
  [[ ! -f "$appsrc/../recomplauncher.json" ]] || install -m 644 "$appsrc/../recomplauncher.json" "$app/recomplauncher.json"
  # the icon: one the package carries (APPIMAGE_PACKAGE_ICON: DS9's, made from the game's DS9.exe when the package is built),
  # else one of this repository (APPIMAGE_ICON)
  icon=""; [[ -n "${APPIMAGE_PACKAGE_ICON:-}" ]] && icon="$app/game/$APPIMAGE_PACKAGE_ICON"
  [[ -n "$icon" && -f "$icon" ]] || icon="$repo/${APPIMAGE_ICON:-}"
  [[ -f "$icon" ]] || { echo "missing icon ${APPIMAGE_PACKAGE_ICON:-$APPIMAGE_ICON}" >&2; exit 1; }
  install -m 644 "$icon" "$app/$APP_ID.png"; ln -s "$APP_ID.png" "$app/.DirIcon"
  # Exec names the AppRun (desktop tools that install the AppImage replace it with the AppImage's path); Icon is the file's stem
  cat > "$app/$APP_ID.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=$APP_NAME
Comment=$APPIMAGE_COMMENT
Exec=AppRun %F
Icon=$APP_ID
StartupWMClass=$APP_ID
Terminal=false
Categories=$APPIMAGE_CATEGORIES
X-AppImage-Version=$name
EOF
  # --package <folder>: a private full AppImage (scripts/make-full-packages.sh): the engine with our files over it, as the first start makes it,
  # goes inside (AppRun then uses it and downloads nothing). Never published: it holds OldUnreal's files.
  [[ -z "$embed" ]] || { rm -rf "$app/package"; cp -a "$embed" "$app/package"; install -m 755 "$here/../packaging/appimage/AppRun" "$app/AppRun"; }   # (AppRun: this tree's, which knows the embedded package)
  # the zip's own .desktop file starts a launcher next to itself: meaningless inside the image (the AppImage itself is started)
  find "$app/game" -maxdepth 1 -name '*.desktop' -delete

  # ---------------------------------------------------------------- squashfs + runtime = AppImage
  # zstd is what the type 2 runtime reads best (fast to start; appimagetool's default too). -all-root: the player's files
  # would otherwise show the builder's uid. The image's own timestamp follows SOURCE_DATE_EPOCH when set (reproducible builds).
  img="$work/image.squashfs"
  mksquashfs "$app" "$img" -noappend -all-root -no-xattrs -comp zstd -Xcompression-level 19 -b 1M -quiet >/dev/null
  out="$outdir/$name.AppImage"
  cat "$runtime" "$img" > "$out.part" && chmod 755 "$out.part" && mv "$out.part" "$out"
  # check: the image starts right where the runtime ends (that is where the runtime looks for it) and reads back. Done with
  # unsquashfs, not by running the AppImage: the runtime of another architecture (aarch64 on an x86-64 builder) does not run here
  unsquashfs -o "$(stat -c %s "$runtime")" -l "$out" >/dev/null 2>&1 || { echo "$out: no readable image after the runtime" >&2; exit 1; }
  rm -rf "$work"
  echo "   $(du -h "$out" | cut -f1)  $out"
done
