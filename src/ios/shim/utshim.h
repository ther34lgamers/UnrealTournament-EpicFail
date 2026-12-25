/* libUTShim.dylib: the iOS compatibility library of the Unreal Tournament 469e iOS port.
 *
 * tools/ios_retarget.py routes 15 imports of the 469e arm64 executable to this library (ordinal 6,
 * @rpath/libUTShim.dylib) and points LC_MAIN at the __stubs entry of _Gestalt, so this library's Gestalt is the program
 * entry. docs/re/I02-shim.md is the ledger; M03, M04, M05 say why each function is here.
 *
 * No Apple header is used: every type and declaration below is written by hand, and the linker resolves against the
 * hand-written .tbd stubs in tbd/. The same core (utshim_core.c) builds for Linux with UTSHIM_TEST for the unit test
 * (test/test_core.c); then the exported names get a utt_ prefix, so they do not clash with the host's libc. */
#ifndef UTSHIM_H
#define UTSHIM_H

#include <stddef.h>   /* clang's own resource headers (no SDK): size_t, NULL */
#include <stdint.h>
#include <stdbool.h>

#ifdef UTSHIM_TEST
#define UTS(name) utt_##name
#define UTSHIM_EXPORT
#else
#define UTS(name) name
#define UTSHIM_EXPORT __attribute__((visibility("default")))
#endif

/* ---- Darwin values (the shim answers with these whatever the build host is) */
#define UTSHIM_EPERM   1
#define UTSHIM_EINVAL  22
#define UTSHIM_ENOSYS  78
#define UTSHIM_GESTALT_UNDEF_SELECTOR (-5551)   /* gestaltUndefSelectorErr */
#define UTSHIM_PARAM_ERR (-50)                  /* paramErr */
#define UTSHIM_LS_APP_NOT_FOUND (-10814)        /* kLSApplicationNotFoundErr */

/* ---- Where the game data lives in the app container (decided here, documented in I02):
 * $HOME/Documents/UnrealTournament is the player's own UT install (System, Maps, Textures, ...). Documents is the folder
 * the Files app shows once the bundle's Info.plist sets UIFileSharingEnabled and LSSupportsOpeningDocumentsInPlace, so
 * the player can copy an install there. _NSGetExecutablePath answers <data>/System/UnrealTournament, and appChdirSystem
 * (0x1003a3bf4) cuts the file name and changes into <data>/System. */
#define UTSHIM_DATA_SUBDIR "Documents/UnrealTournament"
#define UTSHIM_EXE_NAME    "UnrealTournament"
#define UTSHIM_ARGS_FILE   "CommandLine.txt"    /* in <data>/System: extra command-line words (there is no shell) */
#define UTSHIM_LOG_FILE    "UTShim.log"         /* in <data>: what the shim did, readable in the Files app */
#define UTSHIM_MAX_ARGS    64
/* ---- OldUnreal's 469e data (System, SystemLocalized, Textures, Help, Web: the macOS app's, Default.ini naming
 * FruCoRe) travels in the bundle's resources as UT469e/ with UT469e/manifest.txt: "stamp <id>" first, then "<size>
 * <path>" per file, the path relative to the game folder. The bundle is read-only and the engine works in
 * <data>/System, so the entry copies those files into <data> (as OldUnreal's installer patches an install): all of them
 * when <data>/System/UTiOS-Patch.txt holds another stamp (the first start, an update of the app), else those whose size
 * differs from the list's (a player who copies an older install over the folder later puts back 436's System files);
 * tools/ios_bundle.py writes the folder and the list. */
#define UTSHIM_PATCH_DIR   "UT469e"
#define UTSHIM_PATCH_LIST  "manifest.txt"
#define UTSHIM_PATCH_STAMP "UTiOS-Patch.txt"    /* in <data>/System */
#define UTSHIM_PATCH_LIST_MAX (1u << 20)
#define UTSHIM_PATH_MAX    1024                 /* the buffer appChdirSystem hands to _NSGetExecutablePath */

/* ---- Addresses in the 469e arm64 executable (vmaddr, unslid) used by the F4 guard (M04 F4, I02).
 * UFruCoReRenderDevice::Init (0x10043da08) keeps `this` in x19 from 0x10043da20 (`mov x19, x0`) and calls
 * MTLCreateSystemDefaultDevice through its stub at 0x10043da84; x19 is not written in between. */
#define UTSHIM_TEXT_BASE        0x100000000ull
#define UTSHIM_INIT_MOV_X19     0x10043da20ull
#define UTSHIM_INIT_MOV_X19_OP  0xaa0003f3u     /* mov x19, x0 */
#define UTSHIM_INIT_BL_CREATE   0x10043da84ull
#define UTSHIM_STUB_CREATE      0x1004da13cull  /* __stubs entry of _MTLCreateSystemDefaultDevice */
#define UTSHIM_INIT_RET         0x10043da88ull
#define UTSHIM_SUPPORTS_TC_OFF  0x94            /* URenderDevice::SupportsTC, read by FruCoRe's SupportsTextureFormat */

typedef int (*utshim_main_fn)(int argc, char **argv);

/* ---- hand-written libc declarations (compatible with Apple's and glibc's prototypes) */
size_t strlen(const char *s);
void *memcpy(void *d, const void *s, size_t n);
void *malloc(size_t n);
void free(void *p);
int snprintf(char *s, size_t n, const char *fmt, ...);
int vsnprintf(char *s, size_t n, const char *fmt, __builtin_va_list ap);

/* ---- pure helpers in utshim_core.c (unit-tested on Linux) */
/* <home>/Documents/UnrealTournament[/<leaf>]; returns the length, or -1 when it does not fit. home NULL or "" -> "." */
int utshim_data_path(const char *home, const char *leaf, char *out, size_t n);
/* split a command-line file into words (blanks separate, "double quotes" group, # starts a comment line);
 * fills argv[base..] up to max total entries; returns the new count. The words point into text, which is modified. */
int utshim_split_args(char *text, char **argv, int base, int max);
/* the BL instruction word at pc that calls target */
uint32_t utshim_arm64_bl(uint64_t pc, uint64_t target);
/* is (ret, the instruction words at the two Init addresses) the call from UFruCoReRenderDevice::Init? */
bool utshim_is_frucore_init_call(uint64_t slide, uint64_t ret, uint32_t word_mov, uint32_t word_bl);
/* first call wins: true once, then false */
bool utshim_take_first_call(void);
/* the 469e data from the bundle into <data>: the number of files copied (0: all in place), -1 when the list cannot be
 * read or a copy fails (the next start tries again: a new stamp is written only after a whole copy) */
int utshim_install_patch(const char *bundle_resources, const char *data);
/* the program entry (Gestalt's first call) */
int utshim_entry(int argc, char **argv, char **envp, char **apple);
void utshim_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* ---- platform hooks: utshim_ios.c on iOS, the mocks in test/test_core.c on Linux */
const char *utshim_plat_home(void);
void utshim_plat_mkdir(const char *path);
char *utshim_plat_read_file(const char *path, size_t max, size_t *len);   /* malloc'd, NUL-terminated, or NULL */
void utshim_plat_log_line(const char *data_dir, const char *line);
void utshim_plat_set_errno(int e);
void *utshim_plat_real_iconvctl(void);         /* the system's iconvctl, or NULL */
utshim_main_fn utshim_plat_find_main(void);
int utshim_plat_run_app(int argc, char **argv, utshim_main_fn fn);
void utshim_plat_before_main(void);            /* runtime fixes that need the images loaded (F1 again, idempotent) */
const char *utshim_plat_bundle_resources(void); /* the bundle's resources folder (its root on iOS), or NULL */
long utshim_plat_copy_file(const char *src, const char *dst);  /* bytes copied, or -1; dst whole or not at all */
int utshim_plat_write_file(const char *path, const char *text); /* 0, or -1 */
long utshim_plat_file_size(const char *path);   /* the size of a file, or -1 */

/* ---- the routed exports (signatures as the executable calls them; see I02 for each call site) */
typedef struct UTSpeechChannel *SpeechChannel;
UTSHIM_EXPORT int UTS(Gestalt)(uintptr_t selector_or_argc, void *response_or_argv, char **envp, char **apple);
UTSHIM_EXPORT int16_t UTS(NewSpeechChannel)(void *voice, SpeechChannel *chan);
UTSHIM_EXPORT int16_t UTS(SpeakText)(SpeechChannel chan, const void *text, unsigned long bytes);
UTSHIM_EXPORT int16_t UTS(SpeechBusy)(void);
UTSHIM_EXPORT int16_t UTS(StopSpeech)(SpeechChannel chan);
UTSHIM_EXPORT int16_t UTS(DisposeSpeechChannel)(SpeechChannel chan);
UTSHIM_EXPORT int UTS(fork)(void);
UTSHIM_EXPORT int UTS(system)(const char *command);
UTSHIM_EXPORT int UTS(posix_spawn)(int *pid, const char *path, const void *file_actions, const void *attr,
                                   char *const argv[], char *const envp[]);
UTSHIM_EXPORT int UTS(_NSGetExecutablePath)(char *buf, uint32_t *bufsize);
UTSHIM_EXPORT int UTS(iconvctl)(void *cd, int request, void *argument);
/* in utshim_ios.c (Objective-C runtime and Metal; not built for the test):
 *   LSOpenCFURLRef, MTLCopyAllDevicesWithObserver, MTLRemoveDeviceObserver, MTLCreateSystemDefaultDevice */

#endif
