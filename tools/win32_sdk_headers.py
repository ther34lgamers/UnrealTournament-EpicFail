#!/usr/bin/env python3
"""Make the OldUnreal SDK copy that 32-bit Windows modules are compiled against with clang-cl.

  win32_sdk_headers.py <sdk dir> <out dir>      -> <out dir>/{Core,Engine,Render}/Inc (patched copies), .../Lib (links)

(The 469 SDK; 227's has the same declarations.)

Why: on 32-bit Windows the 469 SDK declares FVector, FPlane and FCoords as `class alignas(VECTOR_ALIGNMENT)`, with
VECTOR_ALIGNMENT 4 there (UnBuild.h, the _MSC_VER branch: 4-byte packing for binary compatibility). FPlane always has a
user-written copy constructor, FVector one in non-mod builds. MSVC, which built the engine, passes such a class by value on
the stack; clang-cl (through at least clang 21) passes any class with an alignment specifier AND a non-trivial copy
constructor through a hidden pointer instead. A render device built with clang-cl then reads Lock's FPlane arguments (and
DrawTile's, Draw2DLine's...) as pointers and crashes in its first frame (seen under Wine: UViewport::Lock).

The alignment the specifier asks for (4) is the natural alignment of these float classes, so dropping it changes no layout,
only the calling convention, which then matches MSVC. The script checks that VECTOR_ALIGNMENT is 4 in that branch and stops
otherwise. Everything else is copied unchanged; the Lib folders are linked.
"""
import os, re, shutil, sys

CLASSES = ("FVector", "FPlane", "FCoords")


def main(a):
    if len(a) != 2: print(__doc__); return 2
    sdk, out = (os.path.abspath(p) for p in a)
    build = open(os.path.join(sdk, "Core/Inc/UnBuild.h"), encoding="latin-1").read()
    m = re.search(r"#elif defined\(_MSC_VER\)(.*?)#else", build, re.S)                       # 469
    if not m: m = re.search(r"#elif __LINUX_X86__ \|\| __LINUX_ARM__\r?\n.*?#else(.*?)#endif", build, re.S)      # 227: the last branch
    if not m or not re.search(r"#\s*define\s+VECTOR_ALIGNMENT\s+4\b", m.group(1)):
        print("UnBuild.h: the 32-bit MSVC branch no longer sets VECTOR_ALIGNMENT 4; check the clang-cl ABI note in this script")
        return 1
    for pkg in ("Core", "Engine", "Render"):
        src = os.path.join(sdk, pkg)
        dst = os.path.join(out, pkg)
        if os.path.isdir(os.path.join(dst, "Inc")): shutil.rmtree(os.path.join(dst, "Inc"))
        os.makedirs(dst, exist_ok=True)
        shutil.copytree(os.path.join(src, "Inc"), os.path.join(dst, "Inc"))
        lib = os.path.join(dst, "Lib")
        if os.path.lexists(lib): os.remove(lib) if os.path.islink(lib) else shutil.rmtree(lib)
        if os.path.isdir(os.path.join(src, "Lib")): os.symlink(os.path.join(src, "Lib"), lib)
    p = os.path.join(out, "Core/Inc/UnMath.h")
    s = open(p, encoding="latin-1", newline="").read()
    for c in CLASSES:
        s, n = re.subn(r"class alignas\(VECTOR_ALIGNMENT\)(\s+(?:\w+\s+)?%s\b)" % c, r"class\1", s)
        if n != 1: print(f"UnMath.h: class {c} with alignas(VECTOR_ALIGNMENT) not found once ({n})"); return 1
    open(p, "w", encoding="latin-1", newline="").write(s)
    print(f"win32 SDK headers: {out} (alignas dropped from {', '.join(CLASSES)})")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
