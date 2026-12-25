// Old x86-64 system calls for a glibc program inside an Android app (the apps' x86_64 ABI: ChromeOS on Intel/AMD, the x86_64 emulator).
//
// Android's per-app seccomp filter allows on x86-64 only the calls bionic makes, which leaves out the old x86-64 calls that glibc's libc,
// the engine and its libraries still make: poll, access, rename, mkdir, chmod, unlink, open, stat, pipe, dup2, select, ... (arm64 never
// had them). The filter does not kill outright: it raises SIGSYS (SECCOMP_RET_TRAP) with the call skipped, which a program may catch.
// This file catches it and performs the modern equivalent (ppoll, faccessat, renameat, mkdirat, ...), putting the result in rax as the
// kernel would. Calls glibc only tries (faccessat2, statx, clone3, close_range, openat2, epoll_pwait2, rseq) answer ENOSYS so glibc
// uses its fallback; anything else answers ENOSYS and is named once on stderr ("NABSYSCALL ...").
//
// Preloaded with the app's shim (compiled into libnabexe.so / libue227exe.so for x86_64 only). It keeps SIGSYS for itself: the program's
// sigaction/signal on SIGSYS are recorded but not installed, and sigprocmask/pthread_sigmask never block it (a blocked SIGSYS from the
// filter would kill the process). The loader's one early call (access of /etc/ld.so.preload) runs before this file and is patched by
// tools/patch_glibc_android.py.
#if defined(__x86_64__)
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <time.h>
#include <ucontext.h>
#include <sys/syscall.h>
#include <sys/time.h>

static long raw6(long n, long a, long b, long c, long d, long e, long f)
{
	long r; register long r10 __asm__("r10") = d; register long r8 __asm__("r8") = e; register long r9 __asm__("r9") = f;
	__asm__ volatile("syscall" : "=a"(r) : "0"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
	return r;
}
#define RAW(n, ...) raw_n(n, __VA_ARGS__, 0, 0, 0, 0, 0, 0)
#define raw_n(n, a, b, c, d, e, f, ...) raw6(n, (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), (long)(f))

static void say(const char* s) { RAW(SYS_write, 2, s, strlen(s)); }

static unsigned char g_named[512];
static void unknown(long nr)
{
	if (nr >= 0 && nr < (long)sizeof g_named) { if (g_named[nr]) return; g_named[nr] = 1; }
	char b[96], d[24]; int i = 0; long v = nr < 0 ? -nr : nr;
	do d[i++] = (char)('0' + v % 10); while ((v /= 10) && i < 20);
	strcpy(b, "NABSYSCALL: x86_64 system call "); char* p = b + strlen(b); if (nr < 0) *p++ = '-';
	while (i) *p++ = d[--i];
	strcpy(p, " blocked by Android, answered ENOSYS\n"); say(b);
}

static long tv_to_ts(long tv, struct timespec* ts)          // struct timeval* -> struct timespec*, NULL stays NULL
{
	if (!tv) return 0;
	const struct timeval* t = (const struct timeval*)tv; ts->tv_sec = t->tv_sec; ts->tv_nsec = t->tv_usec * 1000; return (long)ts;
}

static long emulate(long nr, long a, long b, long c, long d, long e, long f)
{
	(void)e; (void)f;
	switch (nr) {
	case SYS_open:      return RAW(SYS_openat, AT_FDCWD, a, b, c);
	case SYS_creat:     return RAW(SYS_openat, AT_FDCWD, a, O_CREAT | O_WRONLY | O_TRUNC, b);
	case SYS_stat:      return RAW(SYS_newfstatat, AT_FDCWD, a, b, 0);
	case SYS_lstat:     return RAW(SYS_newfstatat, AT_FDCWD, a, b, AT_SYMLINK_NOFOLLOW);
	case SYS_access:    return RAW(SYS_faccessat, AT_FDCWD, a, b);
	case SYS_poll: {
		struct timespec ts, *tp = 0; int ms = (int)c;
		if (ms >= 0) { ts.tv_sec = ms / 1000; ts.tv_nsec = (long)(ms % 1000) * 1000000; tp = &ts; }
		return RAW(SYS_ppoll, a, b, tp, 0, 8);
	}
	case SYS_select: {
		struct timespec ts; long r = RAW(SYS_pselect6, a, b, c, d, tv_to_ts(e, &ts), 0);
		if (e && r >= 0) { struct timeval* t = (struct timeval*)e; t->tv_sec = ts.tv_sec; t->tv_usec = ts.tv_nsec / 1000; }   // what is left, as select does
		return r;
	}
	case SYS_rename:    return RAW(SYS_renameat, AT_FDCWD, a, AT_FDCWD, b);
	case SYS_mkdir:     return RAW(SYS_mkdirat, AT_FDCWD, a, b);
	case SYS_rmdir:     return RAW(SYS_unlinkat, AT_FDCWD, a, AT_REMOVEDIR);
	case SYS_unlink:    return RAW(SYS_unlinkat, AT_FDCWD, a, 0);
	case SYS_link:      return RAW(SYS_linkat, AT_FDCWD, a, AT_FDCWD, b, 0);
	case SYS_symlink:   return RAW(SYS_symlinkat, a, AT_FDCWD, b);
	case SYS_readlink:  return RAW(SYS_readlinkat, AT_FDCWD, a, b, c);
	case SYS_chmod:     return RAW(SYS_fchmodat, AT_FDCWD, a, b);
	case SYS_chown:     return RAW(SYS_fchownat, AT_FDCWD, a, b, c, 0);
	case SYS_lchown:    return RAW(SYS_fchownat, AT_FDCWD, a, b, c, AT_SYMLINK_NOFOLLOW);
	case SYS_mknod:     return RAW(SYS_mknodat, AT_FDCWD, a, b, c);
	case SYS_utimes: case SYS_futimesat: {
		long dir = nr == SYS_utimes ? AT_FDCWD : a, path = nr == SYS_utimes ? a : b, tv = nr == SYS_utimes ? b : c;
		struct timespec ts[2];
		if (tv) { const struct timeval* t = (const struct timeval*)tv; for (int i = 0; i < 2; i++) { ts[i].tv_sec = t[i].tv_sec; ts[i].tv_nsec = t[i].tv_usec * 1000; } }
		return RAW(SYS_utimensat, dir, path, tv ? ts : 0, 0);
	}
	case SYS_pipe:      return RAW(SYS_pipe2, a, 0);
	case SYS_dup2:
		if (a == b) { long r = RAW(SYS_fcntl, a, F_GETFD); return r < 0 ? r : a; }
		return RAW(SYS_dup3, a, b, 0);
	case SYS_epoll_create: return a <= 0 ? -EINVAL : RAW(SYS_epoll_create1, 0);
	case SYS_epoll_wait:   return RAW(SYS_epoll_pwait, a, b, c, d, 0, 8);
	case SYS_inotify_init: return RAW(SYS_inotify_init1, 0);
	case SYS_eventfd:      return RAW(SYS_eventfd2, a, 0);
	case SYS_signalfd:     return RAW(SYS_signalfd4, a, b, c, 0);
	case SYS_getpgrp:      return RAW(SYS_getpgid, 0);
	case SYS_fork:         return RAW(SYS_clone, SIGCHLD, 0, 0, 0, 0);
	case SYS_time: {
		struct timespec ts; long r = RAW(SYS_clock_gettime, CLOCK_REALTIME, &ts);
		if (r < 0) return r;
		if (a) *(long*)a = ts.tv_sec;
		return ts.tv_sec;
	}
	case SYS_set_robust_list: return 0;                     // as tools/patch_glibc_android.py answers it
	case SYS_faccessat2: case SYS_statx: case SYS_clone3: case SYS_close_range: case SYS_openat2: case SYS_rseq:
#ifdef SYS_epoll_pwait2
	case SYS_epoll_pwait2:
#endif
		return -ENOSYS;                                     // glibc falls back to the older call
	case SYS_shmget: case SYS_shmat: case SYS_shmctl: case SYS_shmdt: case SYS_semget: case SYS_semop: case SYS_semctl:
	case SYS_msgget: case SYS_msgsnd: case SYS_msgrcv: case SYS_msgctl:
		return -ENOSYS;                                     // System V IPC: not on Android (X11's MIT-SHM falls back)
	}
	unknown(nr); return -ENOSYS;
}

static struct sigaction g_program;                          // what the program asked for SIGSYS (never installed)

static void on_sigsys(int sig, siginfo_t* si, void* ctx)
{
	(void)sig;
	if (si->si_code != 1 /* SYS_SECCOMP */) return;          // a SIGSYS sent by someone else: ignore
	greg_t* g = ((ucontext_t*)ctx)->uc_mcontext.gregs;
	g[REG_RAX] = emulate(si->si_syscall, g[REG_RDI], g[REG_RSI], g[REG_RDX], g[REG_R10], g[REG_R8], g[REG_R9]);
}

static void install(void)
{
	struct sigaction sa; memset(&sa, 0, sizeof sa);
	sa.sa_sigaction = on_sigsys; sa.sa_flags = SA_SIGINFO | SA_NODEFER | SA_RESTART; sigemptyset(&sa.sa_mask);
	int (*real)(int, const struct sigaction*, struct sigaction*) = (int (*)(int, const struct sigaction*, struct sigaction*))dlsym(RTLD_NEXT, "sigaction");
	if (real) real(SIGSYS, &sa, 0);
	unsigned long m = 1UL << (SIGSYS - 1); RAW(SYS_rt_sigprocmask, SIG_UNBLOCK, &m, 0, 8);
}

__attribute__((constructor(101))) static void sigsys_init(void) { install(); }

int sigaction(int sig, const struct sigaction* act, struct sigaction* old)
{
	static int (*real)(int, const struct sigaction*, struct sigaction*);
	if (!real) real = (int (*)(int, const struct sigaction*, struct sigaction*))dlsym(RTLD_NEXT, "sigaction");
	if (sig != SIGSYS) return real(sig, act, old);
	if (old) *old = g_program;
	if (act) g_program = *act;
	return 0;
}

sighandler_t signal(int sig, sighandler_t h)
{
	static sighandler_t (*real)(int, sighandler_t);
	if (!real) real = (sighandler_t (*)(int, sighandler_t))dlsym(RTLD_NEXT, "signal");
	if (sig != SIGSYS) return real(sig, h);
	sighandler_t prev = g_program.sa_handler; g_program.sa_handler = h; g_program.sa_flags = 0; return prev;
}

static const sigset_t* keep_sigsys(int how, const sigset_t* set, sigset_t* copy)
{
	if (!set || how == SIG_UNBLOCK || !sigismember(set, SIGSYS)) return set;
	*copy = *set; sigdelset(copy, SIGSYS); return copy;
}

int sigprocmask(int how, const sigset_t* set, sigset_t* old)
{
	static int (*real)(int, const sigset_t*, sigset_t*);
	if (!real) real = (int (*)(int, const sigset_t*, sigset_t*))dlsym(RTLD_NEXT, "sigprocmask");
	sigset_t c; return real(how, keep_sigsys(how, set, &c), old);
}

int pthread_sigmask(int how, const sigset_t* set, sigset_t* old)
{
	static int (*real)(int, const sigset_t*, sigset_t*);
	if (!real) real = (int (*)(int, const sigset_t*, sigset_t*))dlsym(RTLD_NEXT, "pthread_sigmask");
	sigset_t c; return real(how, keep_sigsys(how, set, &c), old);
}
#endif
