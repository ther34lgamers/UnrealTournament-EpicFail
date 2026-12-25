#!/usr/bin/env bash
# Fetch everything the install-zip build needs that is not in this repository (all of it goes into git-ignored folders).
#
#   scripts/fetch-deps.sh [--accept-microsoft-license] [--skip-windows] [--skip-arm64] [--skip-227k]
#   scripts/fetch-deps.sh --skip-windows --skip-227k   what DS9 The Fallen needs (.: 469e for Linux, lld, sysroots)
#   scripts/fetch-deps.sh --unreal-desktop      what the Unreal Gold desktop zips need (scripts/package-desktop.sh): 227k
#                                               (Linux, Windows, SDK), lld and the release sysroots, with the x86 (i386) one; no 469e,
#                                               and with --accept-microsoft-license the Microsoft CRT and SDK (x86, x64) for the
#                                               Windows zips' mesh lighting module (UGoldLightNative.dll)
#   scripts/fetch-deps.sh --khg                 what Klingon Honor Guard's releases need (.): as --unreal-desktop, plus the Android
#                                               sysroot and pl_mpeg; the Windows zips also need --accept-microsoft-license
#   scripts/fetch-deps.sh --unreal-android      only what the Unreal 227 Android app needs (docs/ANDROID.md): 227k for Linux
#                                               and its SDK, lld, the arm64 release sysroot and the Android sysroot below; no 469e, no
#                                               Windows pieces, no amd64 sysroot
#   scripts/fetch-deps.sh --macos               also OldUnreal's macOS disk images of 469e and 227k (only downloaded; the macOS packages,
#                                               games/<game>/scripts/package-macos.sh, take the apps from them on the Mac: docs/MACOS.md)
#   scripts/fetch-deps.sh --ut-ios              also the 469e macOS dmg, unpacked with 7z into third_party/oldunreal-469e/patch-macos:
#                                               the source material of the UT iOS port (docs/re); nothing else uses it
#
#   third_party/oldunreal-469e/   the OldUnreal UT 469e patch for Linux x86-64 and ARM64 and Windows x86, and its SDK
#                                 (GitHub release v469e; SHA-256 checked against the values below)
#   third_party/oldunreal-227k/   the OldUnreal Unreal 227k_15 patch for Linux (x86-64 and ARM64 in one archive) and its Linux
#                                 SDK (GitHub OldUnreal/Unreal-testing, release v227k_15; SHA-256 as GitHub publishes them), and
#                                 from the Windows patch its System, System64 and int localization (patch-windows: the original
#                                 SoftDrv.dll the 227 software renderer is checked against, tests/native/softdrv227_*_test.py)
#   third_party/pl_mpeg/          (--khg) pl_mpeg.h, the MPEG-1 decoder of Klingon Honor Guard's video player (Dominic Szablewski, MIT;
#                                 GitHub phoboslab/pl_mpeg at a pinned commit, SHA-256 checked)
#   build/tools/lld/              ld.lld / lld-link: the system's lld if installed, else lld-<clang major> extracted from
#                                 `apt-get download` (no root needed; Debian/Ubuntu)
#   build/tools/xwin-splat/       the Microsoft C runtime and Windows SDK (x86) for the Windows modules, downloaded with xwin.
#   build/tools/xwin-splat-x64/   the same for x64 (Unreal Gold's 64-bit Windows mesh lighting module).
#                                 This accepts Microsoft's license terms, so it only runs with --accept-microsoft-license
#                                 (https://go.microsoft.com/fwlink/?LinkId=2086102). Without it the Windows zip cannot be built.
#   build/tools/appimage-runtime/ the AppImage type 2 runtimes (x86_64, aarch64, i686; GitHub AppImage/type2-runtime, release
#                                 20251108, SHA-256 as GitHub publishes them) that scripts/make-appimage.sh puts in front of each
#                                 Linux AppImage; not with --unreal-android
#   build/sysroot-release-linux-amd64/, build/sysroot-release-linux-arm64/
#                                 minimal sysroots (glibc, libstdc++, SDL2) from Ubuntu 20.04 "focal" (archive.ubuntu.com,
#                                 ports.ubuntu.com; SHA-256 from the archive index). The Linux modules are built against them so
#                                 they need no newer glibc than the 469e engine itself (2.14 on x86-64, 2.17 on ARM64); see
#                                 scripts/package-release.sh. SYSROOT_SUITE overrides the suite.
#   build/sysroot-release-linux-x86/
#                                 (--unreal-desktop, or --linux-x86) the same for 32-bit x86 (i386, archive.ubuntu.com): the Unreal
#                                 Gold desktop zip for Linux x86 builds SoftDrv227 against it
#   build/sysroot-arm64/          (--unreal-android, or --android-sysroot) the same packages from Ubuntu 26.04 "resolute": the glibc,
#                                 libstdc++ and libgcc the Unreal Android app carries (227k's ARM64 engine needs glibc 2.34+), patched
#                                 for Android by scripts/android-libs.sh; ANDROID_SYSROOT_SUITE overrides the suite.
#                                 --ds9-android: the same, plus the libraries DS9 The Fallen's Android app packages with 469e's ARM64
#                                 engine (tools/android_payload.py follows the engine's NEEDED entries into it):
#                                 OpenAL (469e's ALAudio links it) and the runtime libraries SDL2 links, with their dependencies
#                                 (library packages only). A sysroot fetched with another package set is fetched again.
#   build/sysroot-x86_64/         (--android-x86_64) the x86-64 twin of build/sysroot-arm64 for the apps' x86_64 ABI (ChromeOS on
#                                 Intel/AMD, the x86_64 emulator): resolute, with the --ds9-android packages, so every game's payload
#                                 finds its libraries in it (and libatomic1, which 227k's own libopenal.so.1 needs).
#
# Re-running skips what is already there (delete a folder to fetch it again). Needs curl, tar, unzip, xz, dpkg-deb or ar.
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
accept=0; skip_win=0; skip_arm=0; skip_469=0; skip_227=0; skip_amd64=0; linux_x86=0; skip_ms=0; android_sysroot=0; pl_mpeg=0; android_extra=""; ut_ios=0; android_x64=0; macos=0
for a in "$@"; do
  case "$a" in
    --accept-microsoft-license) accept=1 ;;
    --skip-windows) skip_win=1 ;;
    --skip-arm64) skip_arm=1 ;;
    --skip-227k) skip_227=1 ;;
    --unreal-desktop) skip_469=1; linux_x86=1 ;;     # (the Windows zips' mesh lighting module needs the Microsoft CRT: --accept-microsoft-license)
    --khg) skip_469=1; linux_x86=1; android_sysroot=1; pl_mpeg=1 ;;
    --linux-x86) linux_x86=1 ;;
    --unreal-android) skip_469=1; skip_win=1; skip_amd64=1; android_sysroot=1 ;;
    --android-sysroot) android_sysroot=1 ;;
    --ut-ios) ut_ios=1 ;;
    --macos) macos=1 ;;
    --ds9-android) android_sysroot=1; android_extra="libopenal1 libsdl2-2.0-0 libsdl2-classic" ;;
    --android-x86_64) android_x64=1 ;;
    -h|--help) sed -n '2,/^set -euo/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown argument: $a (see --help)" >&2; exit 2 ;;
  esac
done
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT

fetch() {  # url file sha256
  local url="$1" out="$2" sum="$3"
  if [[ -f "$out" ]] && echo "$sum  $out" | sha256sum -c --status; then return 0; fi
  echo "   downloading $(basename "$out")"
  curl -fsSL --retry 3 -o "$out.part" "$url"
  echo "$sum  $out.part" | sha256sum -c --status || { echo "checksum mismatch: $url" >&2; rm -f "$out.part"; exit 1; }
  mv "$out.part" "$out"
}

# ------------------------------------------------------------------ OldUnreal 469e
ou="$repo/third_party/oldunreal-469e"; dl="$ou/dl"; mkdir -p "$dl"
rel=https://github.com/OldUnreal/UnrealTournamentPatches/releases/download/v469e
echo "== OldUnreal UT patch 469e"
[[ $skip_469 == 1 ]] && echo "   skipped (--unreal-android)"
while read -r file sum dir; do
  [[ -z "$file" || $skip_469 == 1 ]] && continue
  [[ $skip_win == 1 && $dir == patch-windows ]] && continue
  [[ $skip_arm == 1 && $dir == patch-linux-arm64 ]] && continue
  [[ -d "$ou/$dir" ]] && { echo "   $dir: present"; continue; }
  fetch "$rel/$file" "$dl/$file" "$sum"
  mkdir -p "$ou/$dir.part"
  case "$file" in
    *.tar.bz2) tar xjf "$dl/$file" -C "$ou/$dir.part" ;;
    *.zip) unzip -q "$dl/$file" -d "$ou/$dir.part" ;;
  esac
  mv "$ou/$dir.part" "$ou/$dir"; echo "   $dir: extracted"
done <<'EOF'
OldUnreal-UTPatch469e-Linux-amd64.tar.bz2  08c806aa3721b1970045aa158ad90051329d982e8a9a3661153900e9ccbf6b0c  patch-linux-amd64
OldUnreal-UTPatch469e-Linux-arm64.tar.bz2  4c3978073b12b049c3ffdeb4d275cfc7a2313650f3eb5b94db06fbfee77c3e3b  patch-linux-arm64
OldUnreal-UTPatch469e-SDK.tar.bz2          fcdd11f4a7503f2861c5d8cfc2feb91aec60bacbf5b8dae697b27c9d51356cbc  sdk
OldUnreal-UTPatch469e-Windows-x86.zip      8c94eb7e990f5480b1fb7bcb1bd15c2512da134dbf01bfa16e7f99f0a8a0ee86  patch-windows
EOF
if [[ $ut_ios == 1 && $skip_469 == 0 ]]; then
  # The macOS dmg (--ut-ios). 7z ends with status 2 over one item of the HFS+ image it cannot create, so the unpacked
  # executable's own SHA-256 decides. The dmg's sum is the digest GitHub publishes for the release asset.
  if [[ -d "$ou/patch-macos" ]]; then echo "   patch-macos: present"; else
    command -v 7z >/dev/null || { echo "7z is needed to unpack the macOS dmg (package p7zip-full)" >&2; exit 1; }
    file=OldUnreal-UTPatch469e-macOS.dmg
    fetch "$rel/$file" "$dl/$file" b6b3a1f462e4b702df0eecf90d663ef1f847cc36aadca1ec6dd35278d091fa0d
    rm -rf "$ou/patch-macos.part"; mkdir -p "$ou/patch-macos.part"
    7z x -y -o"$ou/patch-macos.part" "$dl/$file" >/dev/null 2>&1 || true
    echo "49cdda6f3f25955906ff6b9a542d3b65afd8fd8d26a6273c0c47702b4f98b9ae  $ou/patch-macos.part/OldUnreal-UTPatch-469e/UnrealTournament.app/Contents/MacOS/UnrealTournament" \
      | sha256sum -c --status || { echo "the macOS dmg did not unpack to the expected executable" >&2; exit 1; }
    mv "$ou/patch-macos.part" "$ou/patch-macos"; echo "   patch-macos: extracted"
  fi
fi
if [[ $macos == 1 && $skip_469 == 0 ]]; then
  fetch "$rel/OldUnreal-UTPatch469e-macOS.dmg" "$dl/OldUnreal-UTPatch469e-macOS.dmg" b6b3a1f462e4b702df0eecf90d663ef1f847cc36aadca1ec6dd35278d091fa0d
  echo "   macOS dmg: present"
fi

# ------------------------------------------------------------------ OldUnreal 227k (Unreal; NabGpuDrv's 227 device)
ou="$repo/third_party/oldunreal-227k"; dl="$ou/dl"; mkdir -p "$dl"
rel=https://github.com/OldUnreal/Unreal-testing/releases/download/v227k_15
echo "== OldUnreal Unreal patch 227k_15"
[[ $skip_227 == 1 ]] && echo "   skipped (--skip-227k)"
while read -r file sum dir; do
  [[ -z "$file" || $skip_227 == 1 ]] && continue
  [[ -d "$ou/$dir" ]] && { echo "   $dir: present"; continue; }
  [[ $skip_win == 1 && $dir == patch-windows ]] && continue
  fetch "$rel/$file" "$dl/$file" "$sum"
  mkdir -p "$ou/$dir.part"
  case "$file" in
    *.tar.bz2) tar xjf "$dl/$file" -C "$ou/$dir.part" ;;
    *.zip) unzip -q "$dl/$file" 'System/*' 'System64/*' 'SystemLocalized/int/*' -d "$ou/$dir.part" ;;
  esac
  mv "$ou/$dir.part" "$ou/$dir"; echo "   $dir: extracted"
done <<'EOF'
OldUnreal-UnrealPatch227k-Linux.tar.bz2      b04eba6d5c885c98bd9da8279840b15cd8fa06ed2b750235e7ad7aa26ef3f7a1  patch-linux
OldUnreal-UnrealPatch227k-SDK-Linux.tar.bz2  8ec77372a666d999ae688b9d1a852632433a66b0dabc6805b098bf019e82be4f  sdk
OldUnreal-UnrealPatch227k-Windows.zip        88c49adef88e5a88c74f9fc80d89f0a2fe473d040578979aeb4425de32da12fc  patch-windows
EOF

if [[ $macos == 1 ]]; then   # (the digest GitHub publishes for the release asset)
  fetch "$rel/OldUnreal-UnrealPatch227k-macOS.dmg" "$dl/OldUnreal-UnrealPatch227k-macOS.dmg" 58b98cf1b71901e706592d475ad3c92ac087ade2767f12da598c44aa219b9ab4
  echo "   macOS dmg: present"
fi

# ------------------------------------------------------------------ pl_mpeg (Klingon Honor Guard's video player)
if [[ $pl_mpeg == 1 ]]; then
  echo "== pl_mpeg"; mkdir -p "$repo/third_party/pl_mpeg"
  fetch https://raw.githubusercontent.com/phoboslab/pl_mpeg/c871f2be022ece7ef4f64230b4fb8e1fb9eb6023/pl_mpeg.h \
    "$repo/third_party/pl_mpeg/pl_mpeg.h" 3a8cb30c83c2a1147719c30fe0c8b93da2987aa43140077c575b39aaa75fc2c9
  echo "   pl_mpeg.h: present"
fi

# ------------------------------------------------------------------ AppImage runtimes (scripts/make-appimage.sh)
ar_dir="$repo/build/tools/appimage-runtime"
echo "== AppImage runtimes"
if [[ $skip_amd64 == 1 ]]; then echo "   skipped (--unreal-android)"
else
  mkdir -p "$ar_dir"
  while read -r file sum; do
    [[ -n "$file" ]] || continue
    fetch "https://github.com/AppImage/type2-runtime/releases/download/20251108/$file" "$ar_dir/$file" "$sum"
  done <<'EOF'
runtime-x86_64   2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
runtime-aarch64  00cbdfcf917cc6c0ff6d3347d59e0ca1f7f45a6df1a428a0d6d8a78664d87444
runtime-i686     e72ea0b140a0a16e680713238a6f30aad278b62c4ca17919c554864124515498
EOF
  echo "   runtime-x86_64, runtime-aarch64, runtime-i686: present"
fi

# ------------------------------------------------------------------ lld
lld="$repo/build/tools/lld"
echo "== lld"
if [[ -x "$lld/ld.lld" && -x "$lld/lld-link" ]]; then echo "   present"
else
  mkdir -p "$lld"
  sys="$(command -v ld.lld || true)"; [[ -n "$sys" ]] && sys="$(readlink -f "$sys")"
  if [[ -n "$sys" ]] && "$sys" --version >/dev/null 2>&1; then
    echo "   using the system's $sys"
  else
    command -v clang >/dev/null || { echo "clang is needed (install clang)" >&2; exit 1; }
    major="$(clang --version | grep -oE 'version [0-9]+' | head -1 | grep -oE '[0-9]+')"
    command -v apt-get >/dev/null || { echo "no lld found: install lld (version $major) with your package manager" >&2; exit 1; }
    echo "   no system lld: extracting lld-$major from its Ubuntu/Debian package"
    (cd "$tmp" && apt-get download "lld-$major" >/dev/null) || { echo "apt-get download lld-$major failed: install lld" >&2; exit 1; }
    mkdir -p "$lld/pkg"; dpkg-deb -x "$tmp"/lld-"$major"_*.deb "$lld/pkg"
    sys="$lld/pkg/usr/lib/llvm-$major/bin/lld"
  fi
  for n in ld.lld lld-link; do ln -sfn "$sys" "$lld/$n"; done
  "$lld/ld.lld" --version | head -1 | sed 's/^/   /'
fi

# ------------------------------------------------------------------ xwin (Microsoft CRT + Windows SDK, x86)
retry3() { local i; for i in 1 2 3; do "$@" && return 0; echo "   failed (try $i of 3), again" >&2; sleep 5; done; return 1; }   # Microsoft's download server times out now and then
xw="$repo/build/tools/xwin-splat"
echo "== Microsoft C runtime and Windows SDK (xwin)"
if [[ $skip_win == 1 || $skip_ms == 1 ]]; then echo "   skipped ($([[ $skip_ms == 1 ]] && echo --unreal-desktop || echo --skip-windows))"
elif [[ -d "$xw/crt/lib/x86" ]]; then echo "   present"
elif [[ $accept != 1 ]]; then
  echo "   NOT fetched: the Windows zip needs Microsoft's C runtime and SDK, which come with Microsoft's license terms."
  echo "   Re-run with --accept-microsoft-license to download them (or --skip-windows to silence this)."
else
  xwv=0.10.0; xwf="xwin-$xwv-x86_64-unknown-linux-musl.tar.gz"
  mkdir -p "$repo/build/tools/xwin-dl"
  fetch "https://github.com/Jake-Shadle/xwin/releases/download/$xwv/$xwf" "$repo/build/tools/xwin-dl/$xwf" \
    d870eb4b2f390878af6da1ccd3cf321d22fcb72720984853b4be732ae597fc88
  tar xzf "$repo/build/tools/xwin-dl/$xwf" -C "$tmp"
  # the versions the release was built and tested with
  retry3 "$tmp/xwin-$xwv-x86_64-unknown-linux-musl/xwin" --accept-license --arch x86 --crt-version 14.44.17.14 --sdk-version 10.0.26100 \
    --cache-dir "$repo/build/tools/xwin-cache" splat --output "$xw.part"
  mv "$xw.part" "$xw"; rm -rf "$repo/build/tools/xwin-cache"
fi
# the same for x64 (Unreal Gold's 64-bit Windows mesh lighting module, scripts/build-lighting.sh), its own folder
xw64="$repo/build/tools/xwin-splat-x64"
echo "== Microsoft C runtime and Windows SDK, x64 (xwin)"
if [[ $skip_win == 1 || $skip_ms == 1 ]]; then echo "   skipped"
elif [[ -d "$xw64/crt/lib/x86_64" ]]; then echo "   present"
elif [[ $accept != 1 ]]; then
  echo "   NOT fetched: Microsoft's license terms apply; re-run with --accept-microsoft-license (or --skip-windows)."
else
  xwv=0.10.0; xwf="xwin-$xwv-x86_64-unknown-linux-musl.tar.gz"
  mkdir -p "$repo/build/tools/xwin-dl"
  fetch "https://github.com/Jake-Shadle/xwin/releases/download/$xwv/$xwf" "$repo/build/tools/xwin-dl/$xwf" \
    d870eb4b2f390878af6da1ccd3cf321d22fcb72720984853b4be732ae597fc88
  tar xzf "$repo/build/tools/xwin-dl/$xwf" -C "$tmp"
  retry3 "$tmp/xwin-$xwv-x86_64-unknown-linux-musl/xwin" --accept-license --arch x86_64 --crt-version 14.44.17.14 --sdk-version 10.0.26100 \
    --cache-dir "$repo/build/tools/xwin-cache" splat --output "$xw64.part"
  mv "$xw64.part" "$xw64"; rm -rf "$repo/build/tools/xwin-cache"
fi

# ------------------------------------------------------------------ clang-cl (the Windows modules are built with it)
echo "== clang-cl"
if command -v clang-cl > /dev/null 2>&1; then echo "   system clang-cl"
elif command -v clang > /dev/null 2>&1; then
  mkdir -p "$repo/build/tools/clang-cl-bin"; ln -sf "$(readlink -f "$(command -v clang)")" "$repo/build/tools/clang-cl-bin/clang-cl"
  echo "   build/tools/clang-cl-bin/clang-cl (clang run in its cl driver mode; the build scripts put it on PATH)"
else echo "   no clang: sudo apt install clang" >&2; fi

# ------------------------------------------------------------------ GLM headers (the XOpenGL sources include them; 469e's SDK has a copy, 227k's has none)
echo "== GLM headers"
if [[ -f "$repo/build/tools/glm/glm/glm.hpp" ]]; then echo "   present"
else
  mkdir -p "$repo/build/dl"
  fetch "https://github.com/g-truc/glm/releases/download/0.9.9.8/glm-0.9.9.8.zip" "$repo/build/dl/glm-0.9.9.8.zip" \
    37e2a3d62ea3322e43593c34bae29f57e3e251ea89f4067506c94043769ade4c
  rm -rf "$repo/build/tools/glm"; unzip -q "$repo/build/dl/glm-0.9.9.8.zip" -d "$repo/build/tools"
fi

# ------------------------------------------------------------------ SDL 3 headers (227's XOpenGL and the gamepad modules include them)
echo "== SDL 3 headers"
if [[ -f "$repo/build/tools/sdl3/include/SDL3/SDL.h" ]]; then echo "   present"
else
  mkdir -p "$repo/build/tools/sdl3" "$repo/build/dl"
  fetch "https://github.com/libsdl-org/SDL/releases/download/release-3.4.14/SDL3-3.4.14.tar.gz" "$repo/build/dl/SDL3-3.4.14.tar.gz" \
    30d4aa2b3037718142b32dffd4e72f917ebb6cc5227150e7bb9c45efb2153aeb
  tar -xzf "$repo/build/dl/SDL3-3.4.14.tar.gz" -C "$tmp" SDL3-3.4.14/include
  rm -rf "$repo/build/tools/sdl3/include"; mv "$tmp/SDL3-3.4.14/include" "$repo/build/tools/sdl3/include"
fi

# ------------------------------------------------------------------ release sysroots (old glibc)
sysroot() {  # <deb arch> <mirror> <dir> [suite] [extra packages: added with their library dependencies]
  local arch="$1" mirror="$2" sr="$3" suite="${4:-${SYSROOT_SUITE:-focal}}" extra="${5:-}" c path sum
  echo "== $arch sysroot ($suite${extra:+, + $extra})"
  if [[ -d "$sr/usr/include/SDL2" ]]; then
    if [[ "$(cat "$sr/.extra-packages" 2>/dev/null)" == "$extra" ]]; then echo "   present"; return 0; fi
    if [[ -n "$extra" ]]; then echo "   present without these packages: fetching it again"; rm -rf "$sr"
    else echo "   present (with extra packages)"; return 0; fi
  fi
  # the release pocket and, where the suite is an Ubuntu release that gets them (not the old focal sysroots, which pin their versions),
  # its -updates and -security pockets: a security fix of glibc replaces the release's. The first block of a package wins below.
  : > "$tmp/Packages"; pockets="$suite"; [[ "$suite" == focal ]] || pockets="$suite-security $suite-updates $suite"
  for p in $pockets; do for c in main universe; do
    curl -fsSL "$mirror/dists/$p/$c/binary-$arch/Packages.xz" 2> /dev/null | xz -d >> "$tmp/Packages" || true; echo >> "$tmp/Packages"
  done; done
  SYSROOT_EXTRA="$extra" python3 -I - "$tmp/Packages" "$tmp/list" <<'PY'
import os, re, sys
idx, out = sys.argv[1:3]
pk = {}
for block in open(idx, encoding="utf-8", errors="replace").read().split("\n\n"):
    f = dict(re.findall(r"(?m)^([A-Za-z0-9+.-]+): (.*)$", block))
    if "Package" in f and f["Package"] not in pk: pk[f["Package"]] = f
gcc = re.match(r"gcc-(\d+)", pk["libstdc++6"]["Source"]).group(1)      # the compiler release libstdc++6 comes from
want = ["libc6", "libc6-dev", "linux-libc-dev", "libgcc-s1" if "libgcc-s1" in pk else "libgcc1", f"libgcc-{gcc}-dev",
        "libstdc++6", f"libstdc++-{gcc}-dev", "libsdl2-2.0-0", "libsdl2-dev"]
if "libsdl2-classic" in pk: want.append("libsdl2-classic")   # newer suites: the real library, libsdl2-2.0-0 only links to it
extra = os.environ.get("SYSROOT_EXTRA", "").split(); todo = [n for n in extra if n in pk]; done = set()
while todo:                      # the extra packages and their dependencies (first alternative; library packages only)
    n = todo.pop()
    if n in done: continue
    done.add(n)
    if n not in want: want.append(n)
    for dep in (pk[n].get("Pre-Depends", "") + "," + pk[n].get("Depends", "")).split(","):
        d = re.sub(r"[ (:].*", "", dep.split("|")[0].strip())
        if d.startswith("lib") and d in pk and d not in done: todo.append(d)
with open(out, "w") as o:
    for n in want:
        o.write(f"{pk[n]['Filename']} {pk[n]['SHA256']}\n")
print(f"   {len(want)} packages (glibc {pk['libc6']['Version']}, gcc {gcc}, SDL2 {pk['libsdl2-dev']['Version']})")
PY
  rm -rf "$sr.part"; mkdir -p "$sr.part"
  while read -r path sum; do
    fetch "$mirror/$path" "$tmp/$(basename "$path")" "$sum"
    if command -v dpkg-deb >/dev/null; then dpkg-deb -x "$tmp/$(basename "$path")" "$sr.part"
    else (cd "$tmp" && ar x "$(basename "$path")" && tar xf data.tar.* -C "$sr.part" && rm -f data.tar.* control.tar.* debian-binary); fi
  done < "$tmp/list"
  # the linker scripts (libc.so, ...) name /lib/<triple>/...; absolute links must stay inside the sysroot
  [[ -e "$sr.part/lib" ]] || ln -s usr/lib "$sr.part/lib"
  [[ -e "$sr.part/lib64" || ! -d "$sr.part/usr/lib64" ]] || ln -s usr/lib64 "$sr.part/lib64"     # amd64: libc.so names /lib64/ld-linux-x86-64.so.2
  find "$sr.part" -type l -lname '/*' | while read -r l; do
    t="$(readlink "$l")"; rel="$(realpath -m --relative-to="$(dirname "$l")" "$sr.part$t")"; ln -sfn "$rel" "$l"
  done
  printf '%s' "$extra" > "$sr.part/.extra-packages"
  mv "$sr.part" "$sr"
}
if [[ $skip_amd64 == 1 ]]; then echo "== amd64 sysroot: skipped (--unreal-android)"
else sysroot amd64 "${SYSROOT_MIRROR_AMD64:-http://archive.ubuntu.com/ubuntu}" "$repo/build/sysroot-release-linux-amd64"; fi
if [[ $skip_arm == 1 ]]; then echo "== arm64 sysroot: skipped (--skip-arm64)"
else sysroot arm64 "${SYSROOT_MIRROR_ARM64:-http://ports.ubuntu.com/ubuntu-ports}" "$repo/build/sysroot-release-linux-arm64"; fi
if [[ $linux_x86 == 1 ]]; then
  sysroot i386 "${SYSROOT_MIRROR_AMD64:-http://archive.ubuntu.com/ubuntu}" "$repo/build/sysroot-release-linux-x86"; fi
# the Unreal Android app's glibc userland (a new glibc: 227k's engine needs 2.34+)
if [[ $android_sysroot == 1 ]]; then
  sysroot arm64 "${SYSROOT_MIRROR_ARM64:-http://ports.ubuntu.com/ubuntu-ports}" "$repo/build/sysroot-arm64" "${ANDROID_SYSROOT_SUITE:-resolute}" "$android_extra"
fi
if [[ $android_x64 == 1 ]]; then
  sysroot amd64 "${SYSROOT_MIRROR_AMD64:-http://archive.ubuntu.com/ubuntu}" "$repo/build/sysroot-x86_64" "${ANDROID_SYSROOT_SUITE:-resolute}" \
    "libopenal1 libsdl2-2.0-0 libsdl2-classic libatomic1"      # libatomic: 227k's amd64 libopenal.so.1 links it
fi
echo "done"
