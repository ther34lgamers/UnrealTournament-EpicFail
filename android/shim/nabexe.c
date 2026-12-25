// LD_PRELOAD shim for running the UT469e engine inside an Android app (glibc payload started through the bundled loader).
//
// The engine finds its install directory with readlink("/proc/self/exe") followed by chdir() to that directory, then reads
// ../System/*.ini. Started through the loader (ld.so <engine>), /proc/self/exe is the LOADER, which lives in the app's native-library
// directory, so the engine looks for ../System there and exits. This shim answers readlink("/proc/self/exe") (and /proc/<pid>/exe)
// with the path in $NAB_EXE_PATH, e.g. <files>/game/System64/ucc-bin-arm64, where the app has laid out the real System64/System/Maps.
// Everything else passes through.
//
// Software-rendering spike (NAB_FRAME_DIR set): also hooks SDL_GL_SwapWindow. Before each swap it reads the finished frame back (glReadPixels),
// logs the frame rate once a second ("NABFPS: ..." on stderr) and writes the latest frame to $NAB_FRAME_DIR/frame.ppm (atomically, once a second).
// This is the seed of the display bridge: the same hook is where frames go to shared memory for the app to show.
// Build: scripts/android-spike-libs.sh (arm64), or  gcc -shared -fPIC -O2 nabexe.c -o libnabexe.so
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>

static int is_self_exe(const char* p)
{
	if (!p) return 0;
	if (!strcmp(p, "/proc/self/exe")) return 1;
	char b[48]; snprintf(b, sizeof b, "/proc/%d/exe", (int)getpid());
	return !strcmp(p, b);
}

static ssize_t fake_exe(char* buf, size_t n)
{
	const char* e = getenv("NAB_EXE_PATH");
	if (!e || !*e) return -2;                       // not configured: pass through
	size_t l = strlen(e); if (l > n) l = n;         // readlink semantics: truncate, no terminating NUL
	memcpy(buf, e, l); return (ssize_t)l;
}

ssize_t readlink(const char* path, char* buf, size_t n)
{
	if (is_self_exe(path)) { ssize_t r = fake_exe(buf, n); if (r != -2) return r; }
	static ssize_t (*real)(const char*, char*, size_t);
	if (!real) real = (ssize_t (*)(const char*, char*, size_t))dlsym(RTLD_NEXT, "readlink");
	return real(path, buf, n);
}

ssize_t readlinkat(int dirfd, const char* path, char* buf, size_t n)
{
	if (is_self_exe(path)) { ssize_t r = fake_exe(buf, n); if (r != -2) return r; }
	static ssize_t (*real)(int, const char*, char*, size_t);
	if (!real) real = (ssize_t (*)(int, const char*, char*, size_t))dlsym(RTLD_NEXT, "readlinkat");
	return real(dirfd, path, buf, n);
}

// _FORTIFY_SOURCE variants (callers built with fortification import these instead)
ssize_t __readlink_chk(const char* path, char* buf, size_t n, size_t buflen) { (void)buflen; return readlink(path, buf, n); }
ssize_t __readlinkat_chk(int dirfd, const char* path, char* buf, size_t n, size_t buflen) { (void)buflen; return readlinkat(dirfd, path, buf, n); }


// ---- relaunch (the engine starting itself again) ----------------------------------------------------------------------------------------
// 469e's RELAUNCH console command (the practice menu's Dedicated button: "RELAUNCH <url> -server log=...") forks and runs its own
// executable again with execvpe, then quits. Here that executable cannot be run on its own (it needs the bundled loader and this
// preload), so the call failed with "Failed to launch process". When $NAB_RELAUNCH_FILE is set, the forked child writes the new
// arguments there instead (one per line, after argv[0]) and exits; the app reads the file when the engine has quit and starts it again.
static int is_engine_exe(const char* p)
{
	const char* e = getenv("NAB_EXE_PATH");
	return is_self_exe(p) || (p && e && *e && !strcmp(p, e));
}

static int relaunch_request(const char* path, char* const argv[])
{
	const char* f = getenv("NAB_RELAUNCH_FILE");
	if (!f || !*f || !is_engine_exe(path)) return 0;
	char tmp[4096]; snprintf(tmp, sizeof tmp, "%s.tmp", f);
	FILE* o = fopen(tmp, "w");
	if (!o) return 0;
	for (int i = 1; argv && argv[i]; i++) fprintf(o, "%s\n", argv[i]);
	if (fclose(o) != 0 || rename(tmp, f) != 0) return 0;
	fprintf(stderr, "NabShim: relaunch requested (%s)\n", f);
	_exit(0);
}

int execvpe(const char* file, char* const argv[], char* const envp[])
{
	relaunch_request(file, argv);
	static int (*real)(const char*, char* const[], char* const[]);
	if (!real) real = (int (*)(const char*, char* const[], char* const[]))dlsym(RTLD_NEXT, "execvpe");
	return real(file, argv, envp);
}

int execve(const char* file, char* const argv[], char* const envp[])
{
	relaunch_request(file, argv);
	static int (*real)(const char*, char* const[], char* const[]);
	if (!real) real = (int (*)(const char*, char* const[], char* const[]))dlsym(RTLD_NEXT, "execve");
	return real(file, argv, envp);
}

// ---- frame capture / FPS (software rendering spike) -----------------------------------------------------------------------------------
#include <time.h>
#include <errno.h>
typedef struct SDL_Window SDL_Window;
typedef void (*glReadPixels_t)(int, int, int, int, unsigned, unsigned, void*);

// ---- touch -> mouse bridge ------------------------------------------------------------------------------------------------------------------
// SDLDrv grabs the mouse (SDL relative mode) during play and releases it when a menu or the console needs an absolute cursor. The app writes touches
// as lines "x y s" (window pixels; s: 1 press, 2 move, 0 release) to NAB_TOUCH_FILE; while the mouse is NOT grabbed they are fed to the engine as SDL
// mouse events through SDL_PollEvent. The grab state goes to NAB_MENU_FILE ("1" = menu up) so the app knows which controls to offer.
// The engine applies the cursor position only after it has handled a pass's button events, so a press is held back to a later pass than the motion
// that precedes it, and at most one button event is delivered per pass.
#include <stdint.h>
typedef struct { uint32_t type, timestamp, windowID, which, state; int32_t x, y, xrel, yrel; } NabMotionEv;
typedef struct { uint32_t type, timestamp, windowID, which; uint8_t button, state, clicks, pad; int32_t x, y; } NabButtonEv;
typedef struct { uint32_t type, timestamp, windowID; uint8_t state, repeat, pad2, pad3; int32_t scancode, sym; uint16_t mod, pad4; uint32_t unused; } NabKeyEv;
typedef struct { uint32_t type, timestamp, windowID; char text[32]; } NabTextEv;
typedef struct { uint32_t type, timestamp, windowID, which; int32_t x, y; uint32_t direction; } NabWheelEv;
typedef union { uint32_t type; NabMotionEv motion; NabButtonEv button; NabKeyEv key; NabTextEv text; NabWheelEv wheel; uint8_t raw[56]; } NabEv;

static int g_relative = 1; static SDL_Window* g_window; static int g_menu_written = -1;

static void note_menu(int menu)
{
	const char* path = getenv("NAB_MENU_FILE"); if (!path || !*path || g_menu_written == menu) return;
	FILE* f = fopen(path, "w"); if (f) { fputs(menu ? "1\n" : "0\n", f); fclose(f); g_menu_written = menu; }
}

int SDL_SetRelativeMouseMode(int enabled)
{
	static int (*real)(int); if (!real) real = (int (*)(int))dlsym(RTLD_NEXT, "SDL_SetRelativeMouseMode");
	g_relative = enabled ? 1 : 0; note_menu(!g_relative);
	return real ? real(enabled) : 0;
}

void SDL_SetWindowGrab(SDL_Window* w, int grabbed)
{
	static void (*real)(SDL_Window*, int); if (!real) real = (void (*)(SDL_Window*, int))dlsym(RTLD_NEXT, "SDL_SetWindowGrab");
	g_window = w; if (real) real(w, grabbed);
}

#define NABQ 512
static NabEv g_q[NABQ]; static int g_qh, g_qt, g_sawMotion, g_sawButton, g_lastX, g_lastY; static off_t g_off; static char g_line[128]; static int g_linelen;

static void q_push(const NabEv* e) { int n = (g_qt + 1) % NABQ; if (n == g_qh) return; g_q[g_qt] = *e; g_qt = n; }
static int g_btn, g_touch_active; static void push_motion(int x, int y);

static void read_touch_file(void)
{
	static double next; static int fd = -1; static uint32_t (*winid)(SDL_Window*); static int init;
	struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); double t = ts.tv_sec + ts.tv_nsec * 1e-9; if (t < next) return; next = t + 0.004;
	const char* path = getenv("NAB_TOUCH_FILE"); if (!path || !*path) return;
	if (!init) { init = 1; winid = (uint32_t (*)(SDL_Window*))dlsym(RTLD_NEXT, "SDL_GetWindowID"); }
	if (fd < 0) { fd = open(path, O_RDONLY); if (fd < 0) { next = t + 0.1; return; } }
	char buf[512]; ssize_t n;
	while ((n = pread(fd, buf, sizeof buf, g_off)) > 0) {
		g_off += n;
		for (ssize_t i = 0; i < n; i++) {
			if (buf[i] != '\n') { if (g_linelen < (int)sizeof g_line - 1) g_line[g_linelen++] = buf[i]; continue; }
			g_line[g_linelen] = 0; g_linelen = 0; int x, y, st; if (sscanf(g_line, "%d %d %d", &x, &y, &st) != 3) continue;
			if (g_relative && !g_touch_active) continue;                 // during play the mouse belongs to the game: drop menu touches (but finish a gesture that began in a menu: a slider drag captures the mouse mid-gesture)
			if (st == 1) g_touch_active = 1;
			NabEv e; uint32_t id = (winid && g_window) ? winid(g_window) : 1;
			push_motion(x, y);
			if (st != 2) { g_btn = st ? 1 : 0; memset(&e, 0, sizeof e); e.button.type = st ? 0x401 : 0x402; e.button.windowID = id; e.button.button = 1; e.button.state = st ? 1 : 0; e.button.clicks = 1; e.button.x = x; e.button.y = y; q_push(&e); }
			if (st == 0) g_touch_active = 0;
		}
	}
}

// The offscreen SDL driver cannot create system cursors; SDLDrv then decides "no OS mouse" and moves the menu cursor by accumulated deltas (scaled by
// MouseScale), which cannot place an absolute touch. Placeholder cursors make it track the absolute position instead (Viewport.WindowsMouseX/Y); the
// software renderer then draws the pointer itself (NabSoftDrv). Mouse warps (the pad cursor's SETMOUSE) become motion events, and SDL_GetMouseState
// reports this virtual mouse, so the position survives menu open/close.
static char g_dummy_cursor[16]; static int g_have_mouse;
static int is_dummy_cursor(const void* c) { return (const char*)c >= g_dummy_cursor && (const char*)c < g_dummy_cursor + sizeof g_dummy_cursor; }

void* SDL_CreateSystemCursor(int id)
{
	static void* (*real)(int); if (!real) real = (void* (*)(int))dlsym(RTLD_NEXT, "SDL_CreateSystemCursor");
	void* c = real ? real(id) : NULL;
	if (!c) { static int told; if (!told) { told = 1; fprintf(stderr, "NabShim: no system cursors on this SDL driver; using placeholders (the renderer draws the pointer)\n"); } c = g_dummy_cursor + (id & 15); }
	return c;
}
void SDL_SetCursor(void* c) { static void (*real)(void*); if (!real) real = (void (*)(void*))dlsym(RTLD_NEXT, "SDL_SetCursor"); if (!is_dummy_cursor(c) && real) real(c); }
void SDL_FreeCursor(void* c) { static void (*real)(void*); if (!real) real = (void (*)(void*))dlsym(RTLD_NEXT, "SDL_FreeCursor"); if (!is_dummy_cursor(c) && real) real(c); }

static void push_motion(int x, int y)
{
	static uint32_t (*winid)(SDL_Window*); static int init; if (!init) { init = 1; winid = (uint32_t (*)(SDL_Window*))dlsym(RTLD_NEXT, "SDL_GetWindowID"); }
	NabEv e; memset(&e, 0, sizeof e); e.motion.type = 0x400; e.motion.windowID = (winid && g_window) ? winid(g_window) : 1; e.motion.x = x; e.motion.y = y;
	e.motion.xrel = x - g_lastX; e.motion.yrel = y - g_lastY; q_push(&e); g_lastX = x; g_lastY = y; g_have_mouse = 1;
}

void SDL_WarpMouseInWindow(SDL_Window* w, int x, int y)
{
	static void (*real)(SDL_Window*, int, int); if (!real) real = (void (*)(SDL_Window*, int, int))dlsym(RTLD_NEXT, "SDL_WarpMouseInWindow");
	if (!g_window && w) g_window = w;
	if (!g_relative) push_motion(x, y);
	else if (real) real(w, x, y);
}

uint32_t SDL_GetMouseState(int* x, int* y)
{
	static uint32_t (*real)(int*, int*); static void (*wsize)(SDL_Window*, int*, int*); static int init;
	if (!init) { init = 1; real = (uint32_t (*)(int*, int*))dlsym(RTLD_NEXT, "SDL_GetMouseState"); wsize = (void (*)(SDL_Window*, int*, int*))dlsym(RTLD_NEXT, "SDL_GetWindowSize"); }
	if (!g_have_mouse && g_window && wsize) { int w = 0, h = 0; wsize(g_window, &w, &h); if (w > 0 && h > 0) { g_lastX = w / 2; g_lastY = h / 2; g_have_mouse = 1; } }
	if (!g_have_mouse) return real ? real(x, y) : 0;
	if (x) *x = g_lastX; if (y) *y = g_lastY;
	return g_btn ? 1u : 0u;
}

// ---- keyboard / mouse bridge: NAB_INPUT_FILE, one event per line, written by the app (physical keyboard and mouse) ------------------------------
//   K <1|0> <scancode> <keycode> <mod> <repeat>   key down/up (SDL numbering)      T <hex>   text input (UTF-8, hex encoded)
//   R <dx> <dy>      relative mouse motion (only while the engine has the mouse grabbed, i.e. during play)
//   P <x> <y>        absolute pointer position in window pixels (only while a menu has the mouse)
//   B <button> <1|0> mouse button (1 left, 2 middle, 3 right, 4/5 back/forward) at the current position      W <dy>   wheel (+ = away from the player)
static void read_input_file(void)
{
	static double next; static int fd = -1; static off_t off; static char line[160]; static int len; static uint32_t (*winid)(SDL_Window*); static int init;
	struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); double t = ts.tv_sec + ts.tv_nsec * 1e-9; if (t < next) return; next = t + 0.002;
	const char* path = getenv("NAB_INPUT_FILE"); if (!path || !*path) return;
	if (!init) { init = 1; winid = (uint32_t (*)(SDL_Window*))dlsym(RTLD_NEXT, "SDL_GetWindowID"); }
	if (fd < 0) { fd = open(path, O_RDONLY); if (fd < 0) { next = t + 0.1; return; } }
	char buf[512]; ssize_t n; const uint32_t id = (winid && g_window) ? winid(g_window) : 1;
	while ((n = pread(fd, buf, sizeof buf, off)) > 0) {
		off += n;
		for (ssize_t i = 0; i < n; i++) {
			if (buf[i] != '\n') { if (len < (int)sizeof line - 1) line[len++] = buf[i]; continue; }
			line[len] = 0; len = 0; NabEv e; memset(&e, 0, sizeof e); int a, b, c, d, f; double dx, dy;
			switch (line[0]) {
				case 'K': if (sscanf(line + 1, "%d %d %d %d %d", &a, &b, &c, &d, &f) == 5) { e.key.type = a ? 0x300 : 0x301; e.key.windowID = id; e.key.state = a ? 1 : 0; e.key.repeat = (uint8_t)f; e.key.scancode = b; e.key.sym = c; e.key.mod = (uint16_t)d; q_push(&e); } break;
				case 'T': { const char* h = line + 2; int k = 0; e.text.type = 0x303; e.text.windowID = id;
					while (h[0] && h[1] && k < 31) { unsigned v; if (sscanf(h, "%2x", &v) != 1) break; e.text.text[k++] = (char)v; h += 2; }
					if (k) q_push(&e); break; }
				case 'R': if (g_relative && sscanf(line + 1, "%lf %lf", &dx, &dy) == 2) { e.motion.type = 0x400; e.motion.windowID = id; e.motion.x = g_lastX; e.motion.y = g_lastY; e.motion.xrel = (int)dx; e.motion.yrel = (int)dy; q_push(&e); } break;
				case 'P': if (!g_relative && sscanf(line + 1, "%d %d", &a, &b) == 2) push_motion(a, b); break;
				case 'B': if (sscanf(line + 1, "%d %d", &a, &b) == 2) { e.button.type = b ? 0x401 : 0x402; e.button.windowID = id; e.button.button = (uint8_t)a; e.button.state = b ? 1 : 0; e.button.clicks = 1; e.button.x = g_lastX; e.button.y = g_lastY; q_push(&e); } break;
				case 'W': if (sscanf(line + 1, "%d", &a) == 1) { e.wheel.type = 0x403; e.wheel.windowID = id; e.wheel.y = a; e.wheel.direction = 0; q_push(&e); } break;
				default: break;
			}
		}
	}
}

int SDL_PollEvent(void* ev)
{
	static int (*real)(void*); if (!real) real = (int (*)(void*))dlsym(RTLD_NEXT, "SDL_PollEvent");
	if (!g_sawMotion && !g_sawButton) read_touch_file();
	if (!g_sawMotion && !g_sawButton) read_input_file();
	if (g_qh != g_qt) {
		NabEv* e = &g_q[g_qh];
		int isButton = (e->type == 0x401 || e->type == 0x402);               // keys, text and wheel are not held back
		if (!isButton || (!g_sawMotion && !g_sawButton)) {
			memcpy(ev, e, sizeof(NabEv)); g_qh = (g_qh + 1) % NABQ;
			{ static int dbg = -1, pass; if (dbg < 0) dbg = getenv("NAB_TOUCH_DEBUG") != NULL; if (dbg) fprintf(stderr, "NABMOUSE %s x=%d y=%d relative=%d\n", e->type == 0x400 ? "motion" : (e->type == 0x401 ? "DOWN  " : "UP    "), e->type == 0x400 ? e->motion.x : e->button.x, e->type == 0x400 ? e->motion.y : e->button.y, g_relative); (void)pass; }
			if (isButton) g_sawButton = 1; else g_sawMotion = 1;
			return 1;
		}
	}
	int r = real(ev);
	if (!r) { g_sawMotion = g_sawButton = 0; }                          // end of this pass
	return r;
}

// Clock diagnostics (NAB_TIME_DEBUG=1): logs the monotonic clock (what SDL_GetPerformanceCounter, and so the engine's game time, reads) once a second,
// and any backwards or >0.25 s step between two readings.
int clock_gettime(clockid_t id, struct timespec* ts)
{
	static int (*real)(clockid_t, struct timespec*); static int on = -1; static double last, lastlog; static long calls;
	if (!real) real = (int (*)(clockid_t, struct timespec*))dlsym(RTLD_NEXT, "clock_gettime");
	int r = real(id, ts);
	if (on < 0) on = getenv("NAB_TIME_DEBUG") != NULL;
	if (on && r == 0 && (id == CLOCK_MONOTONIC || id == CLOCK_MONOTONIC_RAW)) {
		double t = ts->tv_sec + ts->tv_nsec * 1e-9; calls++;
		if (last && (t < last || t - last > 0.25)) fprintf(stderr, "NABTIME step %.6f -> %.6f (id %d)\n", last, t, (int)id);
		last = t;
		if (t - lastlog >= 1.0) { fprintf(stderr, "NABTIME t=%.3f calls=%ld\n", t, calls); lastlog = t; }
	}
	return r;
}

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

void SDL_GL_SwapWindow(SDL_Window* win)
{
	static void (*real)(SDL_Window*); static void (*getsize)(SDL_Window*, int*, int*); static void* (*getproc)(const char*);
	static glReadPixels_t readpix; static unsigned char* buf; static size_t cap; static long frames, total; static double t0, last;
	if (!real) {
		real = (void (*)(SDL_Window*))dlsym(RTLD_NEXT, "SDL_GL_SwapWindow");
		getsize = (void (*)(SDL_Window*, int*, int*))dlsym(RTLD_NEXT, "SDL_GL_GetDrawableSize");
		getproc = (void* (*)(const char*))dlsym(RTLD_NEXT, "SDL_GL_GetProcAddress");
		t0 = last = now_s();
	}
	const char* dir = getenv("NAB_FRAME_DIR");
	if (dir && *dir && getsize && getproc) {
		int w = 0, h = 0; getsize(win, &w, &h);
		double t = now_s(); frames++; total++;
		if (t - last >= 1.0) {
			fprintf(stderr, "NABFPS: %.1f fps (%dx%d, %ld frames total)\n", frames / (t - last), w, h, total);
			if (w > 0 && h > 0) {
				if (!readpix) readpix = (glReadPixels_t)getproc("glReadPixels");
				size_t need = (size_t)w * h * 4;
				if (readpix && need > cap) { buf = (unsigned char*)realloc(buf, need); cap = need; }
				if (readpix && buf) {
					readpix(0, 0, w, h, 0x1908 /*GL_RGBA*/, 0x1401 /*GL_UNSIGNED_BYTE*/, buf);        // the back buffer: the frame just rendered
					char tmp[1024], dst[1024]; snprintf(tmp, sizeof tmp, "%s/frame.ppm.tmp", dir); snprintf(dst, sizeof dst, "%s/frame.ppm", dir);
					FILE* f = fopen(tmp, "wb");
					if (f) {
						fprintf(f, "P6\n%d %d\n255\n", w, h);
						for (int y = h - 1; y >= 0; y--) for (int x = 0; x < w; x++) fwrite(buf + ((size_t)y * w + x) * 4, 1, 3, f);   // GL is bottom-up
						fclose(f); rename(tmp, dst);
					}
				}
			}
			frames = 0; last = t;
		}
	}
	real(win);
}
