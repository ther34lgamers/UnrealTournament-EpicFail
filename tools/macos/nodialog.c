/* Test runs only (tools/macos/mac-test-run.sh): an engine started with DYLD_INSERT_LIBRARIES=nodialog.dylib prints SDL's
   message boxes (469e's and 227k's "General Protection Fault" and other error dialogs) to stderr and goes on as if the
   player had pressed the first button, so a crashed test never leaves a dialog on the Mac's screen; with a backtrace, and
   then the process ends at once (_exit), so a second fault while the engine shuts down cannot bring up macOS's own crash
   dialog either. Needs an app signed
   without the hardened runtime (our ad-hoc signed test copies). Never shipped. */
#include <stdio.h>
#include <stdint.h>
#include <execinfo.h>
#include <dlfcn.h>
#include <unistd.h>

typedef struct { uint32_t flags; int buttonid; const char *text; } Button;
typedef struct { uint32_t flags; void *window; const char *title; const char *message; int numbuttons; const Button *buttons; const void *colors; } Box;

__attribute__((weak_import)) int SDL_ShowSimpleMessageBox(uint32_t flags, const char *title, const char *message, void *window);   /* weak: a process without SDL (a launcher) still starts */
__attribute__((weak_import)) int SDL_ShowMessageBox(const Box *data, int *buttonid);

/* The stack at the dialog: for a crash, the engine's signal handler, the signal frame and the faulting function. */
static void trace(void)
{
	void *pc[64];
	int n = backtrace(pc, 64);
	for (int i = 0; i < n; i++) {
		Dl_info info;
		if (dladdr(pc[i], &info) && info.dli_fname) {
			const char *f = info.dli_fname, *b = f;
			for (; *f; f++) if (*f == '/') b = f + 1;
			fprintf(stderr, "[nodialog]   #%-2d %s+0x%lx %s+0x%lx\n", i, b, (unsigned long)((char *)pc[i] - (char *)info.dli_fbase),
				info.dli_sname ? info.dli_sname : "?", info.dli_saddr ? (unsigned long)((char *)pc[i] - (char *)info.dli_saddr) : 0UL);
		} else
			fprintf(stderr, "[nodialog]   #%-2d %p\n", i, pc[i]);
	}
	fflush(stderr);
}

static int my_simple(uint32_t flags, const char *title, const char *message, void *window)
{
	fprintf(stderr, "[nodialog] %s: %s\n", title ? title : "", message ? message : "");
	trace();
	fflush(NULL);
	_exit(70);
}
static int my_box(const Box *data, int *buttonid)
{
	fprintf(stderr, "[nodialog] %s: %s\n", data && data->title ? data->title : "", data && data->message ? data->message : "");
	trace();
	fflush(NULL);
	_exit(70);
	if (buttonid)
		*buttonid = data && data->numbuttons > 0 ? data->buttons[0].buttonid : -1;
	return 0;
}

__attribute__((used, section("__DATA,__interpose"))) static struct { const void *a, *b; } interposers[] = {
	{ (const void *)my_simple, (const void *)SDL_ShowSimpleMessageBox },
	{ (const void *)my_box, (const void *)SDL_ShowMessageBox },
};
