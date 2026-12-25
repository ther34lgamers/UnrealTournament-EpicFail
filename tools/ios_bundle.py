#!/usr/bin/env python3
"""The iOS app bundle of the Unreal Tournament 469e port (stage 2, step 5; ledger docs/re/I05-bundle.md), unsigned:

    build/ut/ios/UnrealTournament.app/
        UnrealTournament            the re-targeted 469e executable (tools/ios_retarget.py)
        Frameworks/                 libUTShim, libfmod (scripts/build-ios-shim.sh) and the five third-party dylibs
                                    (scripts/build-ios-deps.sh): the executable's one rpath is @executable_path/Frameworks
        FruCoRe.metal               the renderer's shaders as source (I03), compiled by the shim at the first frame
        UT469e/                     OldUnreal's 469e data from the macOS app (System, SystemLocalized, Textures, Help, Web), with
                                    System/Default.ini naming FruCoRe; manifest.txt lists it for the shim, which copies it into
                                    Documents/UnrealTournament at the first start and after an update (utshim_install_patch)
        AppIcon*.png, Info.plist, PkgInfo
    build/ut/ios/UnrealTournament-unsigned.ipa   Payload/UnrealTournament.app, zipped (for tools that sign with the player's
                                    own Apple account; a development identity signs the bundle in place instead: step 6)

No game file goes in: the player copies their own Unreal Tournament (Maps, Sounds, Music, Textures) into the app's Documents
folder with the Files app. The 469e data is OldUnreal's patch (the Android APK carries it as assets/patch.zip).

    python3 -I tools/ios_bundle.py [--version 0.0.1] [--build 1] [--id org.realgamers.ut99]
    python3 -I tools/ios_bundle.py --check-only        the checks on an existing bundle and .ipa
"""
import argparse, hashlib, os, plistlib, shutil, stat, struct, subprocess, sys, zipfile

GAME = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(GAME))
IOS = os.path.join(ROOT, "build/ut/ios")
APP = os.path.join(IOS, "UnrealTournament.app")
IPA = os.path.join(IOS, "UnrealTournament-unsigned.ipa")
MAC = os.path.join(ROOT, "third_party/oldunreal-469e/patch-macos/OldUnreal-UTPatch-469e/UnrealTournament.app/Contents/MacOS")
DYLIBS = ["libUTShim.dylib", "libfmod.dylib", "libSDL2-2.0.0.dylib", "libopenal.1.dylib", "libxmp.4.dylib", "libmpg123.dylib",
          "libsndfile.1.dylib"]
PATCH_DIRS = ["System", "SystemLocalized", "Textures", "Help", "Web"]   # Maps, Music, Sounds: empty in the macOS app (the player's)
MIN_OS = "15.0"
FRUCORE = "FruCoRe.FruCoReRenderDevice"
ICONS = {"AppIcon60x60@2x.png": 120, "AppIcon60x60@3x.png": 180, "AppIcon76x76@2x~ipad.png": 152,
         "AppIcon83.5x83.5@2x~ipad.png": 167}

checks = failed = 0


def check(ok, what):
    global checks, failed
    checks += 1
    if not ok:
        failed += 1
    print(("ok   " if ok else "FAIL ") + what)


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def ios_default_ini(src):
    """The macOS Default.ini with FruCoRe as the render device (M05 P11: the OpenGL devices cannot start on iOS)."""
    out, changed = [], 0
    with open(src, "rb") as f:
        lines = f.read().split(b"\n")
    for l in lines:
        key = l.split(b"=", 1)[0].strip()
        if key in (b"GameRenderDevice", b"WindowedRenderDevice", b"RenderDevice") and not l.startswith(b";"):
            l = key + b"=" + FRUCORE.encode() + (b"\r" if l.endswith(b"\r") else b""); changed += 1
        out.append(l)
    if changed != 3:
        sys.exit(f"{src}: {changed} render device lines changed, 3 expected")
    return b"\n".join(out)


def patch_files():
    """(relative path, source path) of every file of the 469e data, sorted; the codesign side files of the macOS app left out."""
    files = []
    for d in PATCH_DIRS:
        for dp, dns, fns in os.walk(os.path.join(MAC, d)):
            dns.sort()
            for fn in sorted(fns):
                if ":com.apple." in fn or fn == ".DS_Store":
                    continue
                src = os.path.join(dp, fn)
                files.append((os.path.relpath(src, MAC).replace(os.sep, "/"), src))
    return files


def info_plist(version, build, bundle_id):
    return {
        "CFBundleDevelopmentRegion": "en", "CFBundleExecutable": "UnrealTournament", "CFBundleIdentifier": bundle_id,
        "CFBundleInfoDictionaryVersion": "6.0", "CFBundleName": "Unreal Tournament", "CFBundleDisplayName": "UT 469e",
        "CFBundlePackageType": "APPL", "CFBundleShortVersionString": version, "CFBundleVersion": str(build),
        "CFBundleSignature": "????", "CFBundleSupportedPlatforms": ["iPhoneOS"], "MinimumOSVersion": MIN_OS,
        "LSRequiresIPhoneOS": True, "UIDeviceFamily": [1, 2], "UIRequiredDeviceCapabilities": ["arm64", "metal"],
        "UIRequiresFullScreen": True, "UIStatusBarHidden": True, "UIViewControllerBasedStatusBarAppearance": False,
        "UISupportedInterfaceOrientations": ["UIInterfaceOrientationLandscapeLeft", "UIInterfaceOrientationLandscapeRight"],
        "UISupportedInterfaceOrientations~ipad": ["UIInterfaceOrientationLandscapeLeft", "UIInterfaceOrientationLandscapeRight"],
        # without a launch screen iOS runs the app letterboxed at an old phone's size; an empty UILaunchScreen (iOS 14+) is enough
        "UILaunchScreen": {},
        # the Files app shows Documents: the player copies the install to Documents/UnrealTournament (I02)
        "UIFileSharingEnabled": True, "LSSupportsOpeningDocumentsInPlace": True,
        # SDL's HIDAPI links CoreBluetooth (I04 "What waits for a device" 6)
        "NSBluetoothAlwaysUsageDescription": "Bluetooth game controllers.",
        "ITSAppUsesNonExemptEncryption": False,
        "CFBundleIcons": {"CFBundlePrimaryIcon": {"CFBundleIconFiles": ["AppIcon60x60"], "CFBundleIconName": "AppIcon"}},
        "CFBundleIcons~ipad": {"CFBundlePrimaryIcon": {"CFBundleIconFiles": ["AppIcon60x60", "AppIcon76x76", "AppIcon83.5x83.5"],
                                                       "CFBundleIconName": "AppIcon"}},
        "DTPlatformName": "iphoneos", "DTSDKName": "iphoneos16.5",
    }


def build(a):
    for f in ["UnrealTournament"] + DYLIBS:
        if not os.path.isfile(os.path.join(IOS, f)):
            sys.exit(f"no {IOS}/{f} (ios_retarget.py, build-ios-shim.sh, build-ios-deps.sh)")
    shader = os.path.join(GAME, "src/ios/shaders/FruCoRe.metal")
    if not os.path.isdir(MAC):
        sys.exit(f"no 469e macOS app at {MAC} (scripts/fetch-deps.sh)")
    tmp = APP + ".tmp"
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(os.path.join(tmp, "Frameworks"))
    shutil.copy2(os.path.join(IOS, "UnrealTournament"), os.path.join(tmp, "UnrealTournament"))
    os.chmod(os.path.join(tmp, "UnrealTournament"), 0o755)
    for f in DYLIBS:
        shutil.copy2(os.path.join(IOS, f), os.path.join(tmp, "Frameworks", f)); os.chmod(os.path.join(tmp, "Frameworks", f), 0o755)
    shutil.copy2(shader, os.path.join(tmp, "FruCoRe.metal"))
    # the 469e data and its list; the stamp is the content's hash, so the shim copies again only when something changed
    lines, h = [], hashlib.sha256()
    for rel, src in patch_files():
        dst = os.path.join(tmp, "UT469e", rel); os.makedirs(os.path.dirname(dst), exist_ok=True)
        if rel == "System/Default.ini":
            with open(dst, "wb") as f:
                f.write(ios_default_ini(src))
        else:
            shutil.copy2(src, dst)
        size = os.path.getsize(dst); lines.append(f"{size} {rel}"); h.update(f"{size} {rel} {sha(dst)}\n".encode())
    stamp = f"469e-ios-{h.hexdigest()[:16]}"
    with open(os.path.join(tmp, "UT469e", "manifest.txt"), "w", newline="\n") as f:
        f.write(f"stamp {stamp}\n" + "\n".join(lines) + "\n")
    # icons: the packages' own drawn icon (plain letters, no game art)
    for name, px in ICONS.items():
        subprocess.run([sys.executable, "-I", os.path.join(GAME, "tools/make_icon.py"), os.path.join(tmp, name), str(px)],
                       check=True, stdout=subprocess.DEVNULL)
    with open(os.path.join(tmp, "Info.plist"), "wb") as f:
        plistlib.dump(info_plist(a.version, a.build, a.id), f, fmt=plistlib.FMT_XML)
    with open(os.path.join(tmp, "PkgInfo"), "w") as f:
        f.write("APPL????")
    shutil.rmtree(APP, ignore_errors=True); os.rename(tmp, APP)
    # the .ipa: Payload/<app>, unix modes kept (the executable and the dylibs 755)
    if os.path.exists(IPA):
        os.remove(IPA)
    with zipfile.ZipFile(IPA + ".tmp", "w", zipfile.ZIP_DEFLATED) as z:
        for dp, dns, fns in os.walk(APP):
            dns.sort()
            for fn in sorted(fns):
                p = os.path.join(dp, fn); arc = "Payload/UnrealTournament.app/" + os.path.relpath(p, APP).replace(os.sep, "/")
                zi = zipfile.ZipInfo(arc, date_time=(2026, 1, 1, 0, 0, 0)); zi.compress_type = zipfile.ZIP_DEFLATED
                zi.external_attr = (stat.S_IFREG | (os.stat(p).st_mode & 0o777)) << 16
                with open(p, "rb") as f:
                    z.writestr(zi, f.read())
    os.rename(IPA + ".tmp", IPA)
    print(f"bundle: {APP} ({len(lines)} files of 469e data, stamp {stamp})")
    print(f"ipa: {IPA} ({os.path.getsize(IPA) / 1e6:.0f} MB, unsigned)")


def macho_info(path):
    """(cputype, filetype, platform, minos, [(cmd, name)], has_signature) of a thin 64-bit Mach-O, or None."""
    with open(path, "rb") as f:
        d = f.read(65536)
    if len(d) < 32 or struct.unpack_from("<I", d, 0)[0] != 0xfeedfacf:
        return None
    cpu, _, ftype, ncmds = struct.unpack_from("<iiII", d, 4)
    off, names, plat, minos, sig = 32, [], None, None, False
    for _ in range(ncmds):
        cmd, cs = struct.unpack_from("<II", d, off)
        if cmd in (0xc, 0xd, 0x80000018, 0x8000001c, 0x8000001f):
            no = struct.unpack_from("<I", d, off + 8)[0]; names.append((cmd, d[off + no:off + cs].split(b"\0")[0].decode()))
        elif cmd == 0x32:
            plat, mn = struct.unpack_from("<II", d, off + 8); minos = f"{mn >> 16}.{(mn >> 8) & 255}"
        elif cmd == 0x1d:
            sig = True
        off += cs
    return cpu, ftype, plat, minos, names, sig


def run_checks():
    exe = os.path.join(APP, "UnrealTournament")
    check(os.path.isfile(exe) and os.access(exe, os.X_OK), "the executable is in the bundle root and executable")
    with open(os.path.join(APP, "Info.plist"), "rb") as f:
        pl = plistlib.load(f)
    check(pl["CFBundleExecutable"] == "UnrealTournament" and pl["CFBundlePackageType"] == "APPL", "Info.plist names the executable")
    check(pl["MinimumOSVersion"] == MIN_OS and pl["CFBundleSupportedPlatforms"] == ["iPhoneOS"], f"Info.plist: iOS {MIN_OS}")
    check(pl.get("UIFileSharingEnabled") and pl.get("LSSupportsOpeningDocumentsInPlace"), "Info.plist: Documents in the Files app")
    check("UILaunchScreen" in pl, "Info.plist: a launch screen (full screen, not letterboxed)")
    for name in ICONS:
        p = os.path.join(APP, name)
        ok = os.path.isfile(p)
        if ok:
            from PIL import Image
            ok = Image.open(p).size == (ICONS[name],) * 2
        check(ok, f"icon {name} {ICONS[name]}x{ICONS[name]}")
    check(open(os.path.join(APP, "PkgInfo")).read() == "APPL????", "PkgInfo")
    # every Mach-O: thin arm64, iOS, the dylibs' names and the rpath resolve inside the bundle with the exact case
    fw = set(os.listdir(os.path.join(APP, "Frameworks")))
    machos = [exe] + [os.path.join(APP, "Frameworks", f) for f in sorted(fw)]
    for p in machos:
        i = macho_info(p); rel = os.path.relpath(p, APP)
        check(i is not None and i[0] == 0x0100000c and i[2] == 2, f"{rel}: thin arm64 Mach-O for iOS (platform 2), minos {i and i[3]}")
        if i is None:
            continue
        rp = [n for c, n in i[4] if c == 0x8000001c]
        for c, n in i[4]:
            if c == 0xd:
                check(n == "@rpath/" + os.path.basename(p), f"{rel}: install name {n}")
            elif c in (0xc, 0x80000018) and n.startswith("@rpath/"):
                check(n[7:] in fw, f"{rel}: loads {n}, found in Frameworks/")
            elif c in (0xc, 0x80000018) and n.startswith("@"):
                check(False, f"{rel}: loads {n} (only @rpath names are placed)")
        if p == exe:
            check(rp == ["@executable_path/Frameworks"], f"executable: rpath {rp}")
        print(f"     {rel}: {'a signature' if i[5] else 'no signature'} (step 6 signs the bundle)")
    check(set(DYLIBS) == fw, f"Frameworks/ holds the 7 dylibs and nothing else ({len(fw)})")
    check(os.path.isfile(os.path.join(APP, "FruCoRe.metal")), "FruCoRe.metal at the bundle root (the shim reads it there)")
    # the 469e data: the list matches the folder, every file is OldUnreal's macOS file but Default.ini, no game content
    data = os.path.join(APP, "UT469e")
    with open(os.path.join(data, "manifest.txt")) as f:
        lines = f.read().split("\n")
    check(lines[0].startswith("stamp 469e-ios-") and lines[-1] == "", f"manifest: {lines[0]}")
    listed = {}
    for l in lines[1:-1]:
        size, rel = l.split(" ", 1); listed[rel] = int(size)
    on_disk = {}
    for dp, _, fns in os.walk(data):
        for fn in fns:
            rel = os.path.relpath(os.path.join(dp, fn), data).replace(os.sep, "/")
            if rel != "manifest.txt":
                on_disk[rel] = os.path.getsize(os.path.join(dp, fn))
    check(listed == on_disk, f"manifest: {len(listed)} files, the same names and sizes as the folder ({len(on_disk)})")
    bad = [r for r in listed if r.startswith("/") or ".." in r.split("/") or "\\" in r or "\n" in r]
    check(not bad, f"manifest: relative paths only ({len(bad)} others)")
    same = differ = 0
    for rel in listed:
        if rel == "System/Default.ini":
            continue
        if sha(os.path.join(data, rel)) == sha(os.path.join(MAC, rel)):
            same += 1
        else:
            differ += 1
    check(differ == 0, f"469e data: {same} files byte-identical to OldUnreal's macOS app, {differ} differ (Default.ini apart)")
    with open(os.path.join(data, "System/Default.ini"), "rb") as f:
        ini = f.read().decode("latin-1")
    devs = [l.split("=", 1)[1].strip() for l in ini.splitlines() if not l.startswith(";") and l.split("=", 1)[0] in
            ("GameRenderDevice", "WindowedRenderDevice", "RenderDevice")]
    check(devs == [FRUCORE] * 3, f"Default.ini: render devices {devs}")
    game = [r for r in listed if r.split("/")[0] in ("Maps", "Sounds", "Music") or r.lower().endswith((".unr", ".uax", ".umx"))]
    check(not game, f"no maps, sounds or music in the bundle ({len(game)})")
    # the .ipa
    with zipfile.ZipFile(IPA) as z:
        names = z.namelist()
        modes = {n: (z.getinfo(n).external_attr >> 16) & 0o777 for n in names}
    check(all(n.startswith("Payload/UnrealTournament.app/") for n in names), f"ipa: {len(names)} entries under Payload/UnrealTournament.app/")
    want = len(machos) + len(on_disk) + 1 + 1 + len(ICONS) + 2   # Mach-Os, data, manifest, shader, icons, Info.plist, PkgInfo
    check(len(names) == want, f"ipa: the bundle's {want} files")
    check(all(modes["Payload/UnrealTournament.app/" + os.path.relpath(p, APP)] == 0o755 for p in machos), "ipa: the Mach-Os keep mode 755")
    print(f"ios_bundle: {checks} checks, {failed} failed")
    return failed == 0


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--version", default="0.0.1"); ap.add_argument("--build", type=int, default=1)
    ap.add_argument("--id", default="org.realgamers.ut99"); ap.add_argument("--check-only", action="store_true")
    a = ap.parse_args()
    if not a.check_only:
        build(a)
    sys.exit(0 if run_checks() else 1)
