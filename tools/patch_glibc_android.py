#!/usr/bin/env python3
"""Make a stock glibc loader/libc survive Android's per-app seccomp filter (x86_64 and aarch64 ELF files).

Android kills (SIGSYS) a process that issues a syscall outside its allowlist. glibc issues a few unconditionally:
  set_robust_list (x86_64 273 / arm64 99)   every thread, result ignored by glibc -> make it "succeed" (no robust-futex lists registered)
  rseq            (x86_64 334 / arm64 293)  registration at thread start (also disable with GLIBC_TUNABLES=glibc.pthread.rseq=0)
  clone3          (x86_64 435 / arm64 435)  pthread_create/posix_spawn must see ENOSYS to fall back to clone (Android < 12 kills instead)
  statx, close_range, openat2, faccessat2, epoll_pwait2   blocked on Android 10 (the last three also on 12): glibc falls back on ENOSYS
  access          (x86_64 21, the loader only)  rtld's check for /etc/ld.so.preload, made before any preloaded library runs: answer ENOENT.
                  Android's x86_64 filter also blocks the other old x86_64 calls libc makes (poll, access, rename, mkdir, ...); those are
                  answered at run time by tools/shims/android_sigsys.c, preloaded with the shim in the x86_64 apps.
This tool finds every `syscall`/`svc #0` that follows a load of one of those numbers and replaces it with an instruction that returns
the right value without entering the kernel. Exact-byte checks, idempotent.

  patch_glibc_android.py <in.so> <out.so>
"""
import os, struct, sys
import capstone

# "enosys": glibc falls back to the older call when it sees ENOSYS. statx/close_range are blocked on Android 10 only; faccessat2,
# openat2 and epoll_pwait2 on 10 and 12 (computed from the AOSP filter lists with tools/android_seccomp.py).
X86 = {273: "zero", 334: "zero", 435: "enosys", 332: "enosys", 436: "enosys", 437: "enosys", 439: "enosys", 441: "enosys"}
X86_LOADER = {21: "enoent"}                                  # only in ld-linux-x86-64.so.2 (libc's access() must keep working)
ERRNO = {"enosys": 38, "enoent": 2}
A64 = {99: "zero", 293: "zero", 435: "enosys", 291: "enosys", 436: "enosys", 437: "enosys", 439: "enosys", 441: "enosys"}


def text_of(d):
    shoff, = struct.unpack_from("<Q", d, 0x28); ent, num, strx = struct.unpack_from("<HHH", d, 0x3A)
    secs = [struct.unpack_from("<IIQQQQ", d, shoff + i * ent) for i in range(num)]
    so = secs[strx][4]
    for nm, ty, fl, addr, off, size in secs:
        j = so + nm
        if d[j:d.index(b"\0", j)] == b".text": return addr, off, size


def patch(d, loader=False):
    machine = struct.unpack_from("<H", d, 0x12)[0]; x86 = {**X86, **(X86_LOADER if loader else {})}
    addr, off, size = text_of(d); code = d[off:off + size]; out = bytearray(d); log = []
    if machine == 62:                                       # x86-64
        md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64); ins = list(md.disasm(code, addr))
        for k, i in enumerate(ins):
            if i.mnemonic != "syscall": continue
            for p in range(k - 1, max(-1, k - 8), -1):
                b = ins[p]
                if b.mnemonic == "syscall": break
                if b.mnemonic == "mov" and b.op_str.startswith("eax, 0x") and int(b.op_str.split(", ")[1], 16) in x86:
                    n = int(b.op_str.split(", ")[1], 16); kind = x86[n]; o = off + (i.address - addr)
                    if kind == "zero": out[o:o + 2] = b"\x31\xc0"                              # xor eax,eax
                    elif p == k - 1 and b.size == 5:                                             # mov eax,435 ; syscall  ->  mov rax,-38 (7 bytes)
                        o2 = off + (b.address - addr); out[o2:o2 + 7] = b"\x48\xc7\xc0" + struct.pack("<i", -ERRNO[kind])
                    else: log.append(f"UNPATCHED {n} site at {i.address:#x} (not adjacent)"); continue
                    log.append(f"{n} {kind} at {i.address:#x}"); break
    elif machine == 183:                                    # aarch64: mov w8,#N ; ... ; svc #0
        md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM); ins = list(md.disasm(code, addr))
        for k, i in enumerate(ins):
            if not (i.mnemonic == "svc" and i.op_str in ("#0", "#0x0")): continue
            for p in range(k - 1, max(-1, k - 10), -1):
                b = ins[p]
                if b.mnemonic == "svc": break
                if b.mnemonic == "mov" and b.op_str.startswith("x8, #") or b.mnemonic == "mov" and b.op_str.startswith("w8, #"):
                    n = int(b.op_str.split("#")[1], 0)
                    if n in A64:
                        kind = A64[n]; o = off + (i.address - addr)
                        out[o:o + 4] = bytes.fromhex("e0031faa") if kind == "zero" else bytes.fromhex("a0 04 80 92".replace(" ", ""))   # mov x0,xzr | movn x0,#0x25 (= -38; #0x26 would be -39)
                        log.append(f"{n} {kind} at {i.address:#x}")
                    break
    else: sys.exit(f"unsupported machine {machine}")
    return bytes(out), log


if __name__ == "__main__":
    if len(sys.argv) != 3: print(__doc__); sys.exit(2)
    data, log = patch(open(sys.argv[1], "rb").read(), loader=os.path.basename(sys.argv[1]).startswith("ld-")); open(sys.argv[2], "wb").write(data)
    print(sys.argv[1], "->", sys.argv[2], ";", len(log), "sites:", "; ".join(log))
