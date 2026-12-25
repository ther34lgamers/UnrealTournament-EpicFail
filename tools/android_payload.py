#!/usr/bin/env python3
"""Stage the engine payload of the Unreal Tournament Android app (arm64): everything executable becomes an extracted native library.

Android only lets an app execute files from its native-library folder, and only extracts files named lib*.so there. So every ELF is
copied to jniLibs/arm64-v8a/ under an opaque name and listed in assets/ut-payload.txt (GameLayout.java links the real names):

    lib <packaged> <real name>    -> files/glibc/<real name>        glibc and dependency libraries (the loader's --library-path)
    mod <packaged> <real name>    -> files/game/System64/<real name> engine modules and the executables (symlinks)
    gconv <packaged> <real name>  -> files/gconv/<real name>         glibc charset converters (GCONV_PATH)

The engine is OldUnreal 469e's Linux arm64 build as it is (third_party/oldunreal-469e/patch-linux-arm64), staged in
build/ut/android-engine. Added: NabGpuDrv.so (scripts/build-gpudrv.sh 469 linux-arm64), SoftDrv.so (PKG=SoftDrv PLATFORM=linux-arm64
SYSROOT=build/sysroot-release-linux-arm64 scripts/build-softdrv.sh), and the port's own modules and packages when they are built
(build/ut/native/linux-arm64/*.so, build/ut/System/*).
Assets: 469e's Default.ini/DefUser.ini and Fonts, patch.zip (469e's own System, Textures, SystemLocalized, Help and Web: the patch as
OldUnreal publishes it, plus the port's packages), gconv-modules, build.txt, SoftDrv-source.zip (SoftDrv's license requires its
source with every copy). No game content: the player copies their own Unreal Tournament folder to the device. The launcher icon is
made from the player's UnrealTournament.exe (src/ut-res, ignored).
The fixed libraries (patched glibc, the shim, the GPU executor) come from scripts/android-libs.sh, which runs first.

  android_payload.py [--sysroot DIR]      (default build/sysroot-arm64)
  android_payload.py --abi x86_64         (ChromeOS on Intel/AMD, the x86_64 emulator: 469e's linux-amd64 build with the amd64 NabGpuDrv
                                           and SoftDrv, build/sysroot-x86_64, jniLibs/x86_64 and assets/ut-payload-x86_64.txt; run
                                           ANDROID_ABI=x86_64 scripts/android-libs.sh first. Only the libraries and their
                                           manifest: the shared assets come from the arm64 run.)
"""
import argparse, os, re, shutil, subprocess, sys

GAME_FOLDER = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(GAME_FOLDER)) if os.path.isfile(os.path.join(GAME_FOLDER, "..", "..", "tools", "uepkg.py")) else GAME_FOLDER
SKIP = {"OpenGLDrv.so", "XOpenGLDrv.so", "VulkanDrv.so"}
# glibc's charset converters the app carries: those the app has always shipped (the ones in the sysroot it was first built from),
# Western single-byte sets and the Unicode encodings; the rest of a full glibc is left out
GCONV = ["ANSI_X3.110.so", "CP1252.so", "ISO8859-1.so", "ISO8859-15.so", "UNICODE.so", "UTF-16.so", "UTF-32.so", "UTF-7.so"]      # the app draws through NabGpuDrv or SoftDrv
OWN = {"libc.so.6", "libm.so.6", "ld-linux-aarch64.so.1", "ld-linux-x86-64.so.2"}          # supplied patched, by android-libs.sh
ABIS = {  # abi: (469e patch folder, its System folder, build platform, multiarch triple, executable suffix, file(1) word, manifest)
    "arm64-v8a": ("patch-linux-arm64", "SystemARM64", "linux-arm64", "aarch64-linux-gnu", "arm64", "aarch64", "ut-payload.txt"),
    "x86_64": ("patch-linux-amd64", "System64", "linux-amd64", "x86_64-linux-gnu", "amd64", "x86-64", "ut-payload-x86_64.txt")}
GAME_DIR = os.environ.get("UT_DIR", os.path.expanduser("~/Games/UnrealTournament"))
PATCH = os.path.join(root, "third_party/oldunreal-469e/patch-linux-arm64")


def needed(p):
    return re.findall(r"NEEDED.*\[(.+)\]", subprocess.run(["readelf", "-d", p], capture_output=True, text=True).stdout)


def stage_engine(stage, abi="arm64-v8a"):
    """469e's engine for the ABI plus the app's modules -> stage."""
    patch, sysdir, plat, _, _, word, _ = ABIS[abi]
    shutil.rmtree(stage, ignore_errors=True); shutil.copytree(os.path.join(root, "third_party/oldunreal-469e", patch, sysdir), stage, symlinks=True)
    added = {"NabGpuDrv.so": f"build/nabgpudrv/469/{plat}/NabGpuDrv.so", "SoftDrv.so": f"build/native/{plat}/SoftDrv.so",
             "AXOpenGLDrv.so": f"build/axopengl/469/{plat}/AXOpenGLDrv.so"}      # the GPU renderer with per-pixel lighting (docs/RENDERERS.md; scripts/build-axopengl.sh 469 <platform>)
    own = os.path.join(root, f"build/ut/native/{plat}")
    if os.path.isdir(own): added.update({f: os.path.join(f"build/ut/native/{plat}", f) for f in os.listdir(own) if f.endswith(".so")})
    for name, rel in added.items():
        p = os.path.join(root, rel)
        if not os.path.exists(p): sys.exit(f"missing {rel} (see this script's help for how it is built)")
        out = subprocess.run(["file", "-b", p], capture_output=True, text=True).stdout
        if word not in out: sys.exit(f"{rel} is not an {abi} library: {out.strip()}")
        shutil.copy2(p, os.path.join(stage, name))


def patch_zip(out):
    """469e's own packages and texts, and the port's packages over them, as one stored zip (the APK compresses it)."""
    import zipfile
    n = 0
    with zipfile.ZipFile(out, "w", zipfile.ZIP_STORED) as z:
        names = set()
        own = os.path.join(root, "build/ut/System")
        if os.path.isdir(own):
            for f in sorted(os.listdir(own)): z.write(os.path.join(own, f), "System/" + f); names.add(("System/" + f).lower()); n += 1
        # the GPU renderer's texts (its name in Options > Preferences > Video; without them "<?int?NabGpuDrv.NabGpuRenderDevice.ClassCaption?>")
        # and its options (the Property entries the Video page's Advanced window lists)
        for d, f in (("NabGpuDrv", "NabGpuDrv.int"), ("NabGpuDrv", "NabGpuDrv_Settings.int"), ("AXOpenGLDrv", "AXOpenGLDrv.int"), ("AXOpenGLDrv", "AXOpenGLDrv_Settings.int")):
            z.write(os.path.join(root, "src/native", d, f), "System/" + f); names.add("system/" + f.lower()); n += 1
        for d in ("System", "Textures", "SystemLocalized", "Help", "Web"):
            for dp, _, files in sorted(os.walk(os.path.join(PATCH, d))):
                for f in sorted(files):
                    rel = os.path.relpath(os.path.join(dp, f), PATCH)
                    if rel.lower() not in names: z.write(os.path.join(dp, f), rel); n += 1
    print(f"assets: patch.zip ({n} files, {os.path.getsize(out) / 1048576:.0f} MB)")


def softdrv_source(out):
    """SoftDrv's complete source and license as a zip (its license requires them with every copy of SoftDrv.so)."""
    import tempfile, zipfile
    with tempfile.TemporaryDirectory() as tmp:
        tree = os.path.join(tmp, "Unreal-SoftDrv")
        subprocess.run([os.path.join(root, "scripts/softdrv-source.sh"), tree], check=True, capture_output=True)
        with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
            for d, _, files in sorted(os.walk(tree)):
                for f in sorted(files): z.write(os.path.join(d, f), os.path.relpath(os.path.join(d, f), tmp))
    print(f"assets: SoftDrv-source.zip ({os.path.getsize(out) // 1024} KB)")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sr_default = os.path.join(root, "build/sysroot-arm64")
    if not os.path.isdir(sr_default): sr_default = os.path.join(root, "build/sysroot-arm64")
    ap.add_argument("--sysroot"); ap.add_argument("--abi", default="arm64-v8a", choices=sorted(ABIS))
    a = ap.parse_args(); _, _, _, tri, sfx, _, manifest_name = ABIS[a.abi]
    a.sysroot = a.sysroot or (sr_default if a.abi == "arm64-v8a" else os.path.join(root, "build/sysroot-x86_64"))
    app = os.path.join(GAME_FOLDER, "android/app/src/main"); jni = os.path.join(app, "jniLibs", a.abi); assets = os.path.join(app, "assets")
    if not os.path.exists(os.path.join(jni, "libld_so.so")): sys.exit(f"run ANDROID_ABI={a.abi} scripts/android-libs.sh first")
    os.makedirs(assets, exist_ok=True)
    for f in os.listdir(jni):                                              # keep the fixed libraries, replace an earlier engine payload
        if re.match(r"lib(ut|dep|gconv)\d+\.so$", f): os.remove(os.path.join(jni, f))
    engine = os.path.join(root, "build/ut/android-engine" + ("" if a.abi == "arm64-v8a" else "-" + a.abi)); stage_engine(engine, a.abi)
    sr = a.sysroot; dirs = [engine, f"{sr}/lib/{tri}", f"{sr}/usr/lib/{tri}", f"{sr}/usr/lib/{tri}/pulseaudio"]
    find = lambda n: next((os.path.realpath(os.path.join(d, n)) for d in dirs if os.path.exists(os.path.join(d, n))), None)
    mods = sorted(f for f in os.listdir(engine) if f.endswith(".so") and f not in SKIP)
    exes = [f"ut-bin-{sfx}", f"ucc-bin-{sfx}"]
    manifest = []; n = 0
    def put(kind, src, real, prefix):
        nonlocal n; n += 1; name = f"lib{prefix}{n}.so"
        shutil.copy2(src, os.path.join(jni, name)); os.chmod(os.path.join(jni, name), 0o755); manifest.append(f"{kind} {name} {real}")
    for f in exes + mods: put("mod", os.path.join(engine, f), f, "ut")
    seen = {}; todo = [os.path.join(engine, f) for f in exes + mods]
    while todo:
        p = todo.pop()
        for d in needed(p):
            if d in seen or d in OWN or d in mods: continue
            src = find(d)
            if not src: print("MISSING dependency", d, "of", os.path.basename(p), file=sys.stderr); continue
            seen[d] = src; todo.append(src)
    for d, src in sorted(seen.items()): put("lib", src, d, "dep")
    gdir = f"{sr}/usr/lib/{tri}/gconv"
    for f in GCONV:                                                    # a fixed set: a full glibc has about 270 (18 MB more)
        if os.path.exists(os.path.join(gdir, f)): put("gconv", os.path.join(gdir, f), f, "gconv")
        else: print("MISSING gconv module", f, file=sys.stderr)
    for packaged, real in (("libc_so_6.so", "libc.so.6"), ("libm_so_6.so", "libm.so.6")): manifest.append(f"lib {packaged} {real}")
    open(os.path.join(assets, manifest_name), "w").write("\n".join(manifest) + "\n")
    if a.abi != "arm64-v8a":                                              # the shared assets are the arm64 run's
        tot = sum(os.path.getsize(os.path.join(jni, f)) for f in os.listdir(jni))
        print(f"{len(manifest)} files in {manifest_name}, {len(mods)} modules + {len(exes)} executables + {len(seen)} libraries; jniLibs/{a.abi} {tot / 1048576:.1f} MB")
        return
    # assets
    shutil.copy2(os.path.join(gdir, "gconv-modules"), os.path.join(assets, "gconv-modules"))
    for d in ("engine", "fonts"): shutil.rmtree(os.path.join(assets, d), ignore_errors=True); os.makedirs(os.path.join(assets, d))
    for f in ("Default.ini", "DefUser.ini"): shutil.copy2(os.path.join(engine, f), os.path.join(assets, "engine", f))
    for f in os.listdir(os.path.join(engine, "Fonts")): shutil.copy2(os.path.join(engine, "Fonts", f), os.path.join(assets, "fonts", f))
    commit = subprocess.run(["git", "-C", root, "rev-parse", "--short", "HEAD"], capture_output=True, text=True).stdout.strip() or "unknown"
    dirty = subprocess.run(["git", "-C", root, "status", "--porcelain", "--", ".", "src/native"], capture_output=True, text=True).stdout.strip()
    open(os.path.join(assets, "build.txt"), "w").write(f"commit {commit}\n" + ("note: built with uncommitted changes\n" if dirty else ""))
    softdrv_source(os.path.join(assets, "SoftDrv-source.zip"))
    patch_zip(os.path.join(assets, "patch.zip"))
    exe = next((os.path.join(GAME_DIR, d, f) for d in ("System", "system") if os.path.isdir(os.path.join(GAME_DIR, d)) for f in os.listdir(os.path.join(GAME_DIR, d)) if f.lower() == "unrealtournament.exe"), None)
    if exe:                                                               # the launcher icon from the player's UnrealTournament.exe (never committed)
        subprocess.run([sys.executable, "-I", next(p for p in (os.path.join(root, "tools/android_icon.py"), os.path.join(root, "tools/android_icon.py")) if os.path.exists(p)), "--exe", exe, "--out", os.path.join(GAME_FOLDER, "android/app/src/ut-res")], check=True)
    else: print("no UnrealTournament.exe in", GAME_DIR, "(UT_DIR): the APK gets no launcher icon", file=sys.stderr)
    tot = sum(os.path.getsize(os.path.join(jni, f)) for f in os.listdir(jni))
    print(f"{len(manifest)} files in the manifest, {len(mods)} modules + {len(exes)} executable + {len(seen)} libraries; jniLibs {tot / 1048576:.1f} MB; commit {commit}")


if __name__ == "__main__":
    main()
