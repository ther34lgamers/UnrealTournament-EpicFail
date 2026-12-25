/* libUTShim.dylib, the part without Objective-C: the entry, paths, processes, speech, iconvctl.
 * Built for iOS (arm64) and, with UTSHIM_TEST, for Linux, where test/test_core.c supplies the utshim_plat_* hooks. */
#include <stdarg.h>
#include "utshim.h"

/* ------------------------------------------------------------------------------------------------ helpers */

int utshim_data_path(const char *home, const char *leaf, char *out, size_t n)
{
    if (!home || !*home)
        home = ".";
    size_t hl = strlen(home);
    const char *sep = (hl && home[hl - 1] == '/') ? "" : "/";
    if (leaf && *leaf)
        return snprintf(out, n, "%s%s%s/%s", home, sep, UTSHIM_DATA_SUBDIR, leaf);
    return snprintf(out, n, "%s%s%s", home, sep, UTSHIM_DATA_SUBDIR);
}

static bool blank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

int utshim_split_args(char *p, char **argv, int base, int max)
{
    int n = base;
    while (p && *p && n < max) {
        while (blank(*p))
            p++;
        if (!*p)
            break;
        if (*p == '#') {                       /* a comment runs to the end of the line */
            while (*p && *p != '\n')
                p++;
            continue;
        }
        char *w = p, *o = p;
        bool quoted = false;
        for (;;) {
            char c = *p;
            if (!c)
                break;
            p++;
            if (!quoted && blank(c))
                break;
            if (c == '"') {
                quoted = !quoted;
                continue;
            }
            *o++ = c;
        }
        *o = 0;
        argv[n++] = w;
    }
    return n;
}

uint32_t utshim_arm64_bl(uint64_t pc, uint64_t target)
{
    int64_t delta = (int64_t)(target - pc);
    return 0x94000000u | ((uint32_t)(delta >> 2) & 0x03ffffffu);
}

bool utshim_is_frucore_init_call(uint64_t slide, uint64_t ret, uint32_t word_mov, uint32_t word_bl)
{
    return ret == UTSHIM_INIT_RET + slide && word_mov == UTSHIM_INIT_MOV_X19_OP &&
           word_bl == utshim_arm64_bl(UTSHIM_INIT_BL_CREATE, UTSHIM_STUB_CREATE);
}

bool utshim_take_first_call(void)
{
    static int called;
    return __atomic_exchange_n(&called, 1, __ATOMIC_SEQ_CST) == 0;
}

static char g_data[UTSHIM_PATH_MAX];

static const char *data_dir(void)
{
    if (!g_data[0] && utshim_data_path(utshim_plat_home(), NULL, g_data, sizeof g_data) >= (int)sizeof g_data)
        g_data[0] = 0;
    return g_data;
}

void utshim_log(const char *fmt, ...)
{
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (k < 0)
        return;
    size_t l = strlen(line);
    line[l] = '\n';
    line[l + 1] = 0;
    utshim_plat_log_line(data_dir(), line);
}

/* ------------------------------------------------------------------------------------------------ the 469e data */

static int strcmp_(const char *a, const char *b)          /* (libSystem's strcmp is not in the stub) */
{
    while (*a && *a == *b)
        a++, b++;
    return (unsigned char)*a - (unsigned char)*b;
}

static bool same_prefix(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (a[i] != b[i] || !a[i])
            return false;
    return true;
}

/* a path from the list: relative, no "." or ".." part, no empty part, no backslash */
static bool safe_rel_path(const char *p)
{
    if (!p || !*p || *p == '/')
        return false;
    const char *part = p;
    for (const char *c = p;; c++) {
        if (*c == '\\')
            return false;
        if (*c == '/' || !*c) {
            size_t n = (size_t)(c - part);
            if (n == 0 || (n == 1 && part[0] == '.') || (n == 2 && part[0] == '.' && part[1] == '.'))
                return false;
            if (!*c)
                return true;
            part = c + 1;
        }
    }
}

/* makes every folder of `path` below `root` (path = root "/" rel); mkdir of an existing folder only fails */
static void make_parents(char *path, size_t root_len)
{
    for (char *c = path + root_len + 1; *c; c++)
        if (*c == '/') {
            *c = 0;
            utshim_plat_mkdir(path);
            *c = '/';
        }
}

int utshim_install_patch(const char *res, const char *data)
{
    char list[UTSHIM_PATH_MAX], stamp_file[UTSHIM_PATH_MAX], src[UTSHIM_PATH_MAX], dst[UTSHIM_PATH_MAX];
    if (!res || !*res || !data || !*data) {
        utshim_log("UTShim: 469e data: no bundle or no game folder");
        return -1;
    }
    if (snprintf(list, sizeof list, "%s/%s/%s", res, UTSHIM_PATCH_DIR, UTSHIM_PATCH_LIST) >= (int)sizeof list ||
        snprintf(stamp_file, sizeof stamp_file, "%s/System/%s", data, UTSHIM_PATCH_STAMP) >= (int)sizeof stamp_file)
        return -1;
    size_t len = 0;
    char *text = utshim_plat_read_file(list, UTSHIM_PATCH_LIST_MAX, &len);
    if (!text) {
        utshim_log("UTShim: 469e data: no list at %s", list);
        return -1;
    }
    /* the first line: "stamp <id>" */
    char *line = text, *next;
    for (next = line; *next && *next != '\n'; next++)
        ;
    if (*next)
        *next++ = 0;
    if (!same_prefix(line, "stamp ", 6) || !line[6]) {
        utshim_log("UTShim: 469e data: %s does not start with a stamp", list);
        free(text);
        return -1;
    }
    const char *stamp = line + 6;
    bool current = false;
    char *have = utshim_plat_read_file(stamp_file, 256, NULL);
    if (have) {
        size_t n = strlen(have);
        while (n && (have[n - 1] == '\n' || have[n - 1] == '\r'))
            have[--n] = 0;
        current = !strcmp_(have, stamp);
        free(have);
    }
    int copied = 0, failed = 0, kept = 0;
    size_t data_len = strlen(data);
    for (line = next; *line; line = next) {
        for (next = line; *next && *next != '\n'; next++)
            ;
        if (*next)
            *next++ = 0;
        size_t n = strlen(line);
        if (n && line[n - 1] == '\r')
            line[--n] = 0;
        if (!n)
            continue;
        long size = 0;
        const char *p = line;
        while (*p >= '0' && *p <= '9')
            size = size * 10 + (*p++ - '0');
        if (p == line || *p != ' ' || !safe_rel_path(p + 1)) {
            utshim_log("UTShim: 469e data: line not used: %s", line);
            failed++;
            continue;
        }
        p++;
        if (snprintf(src, sizeof src, "%s/%s/%s", res, UTSHIM_PATCH_DIR, p) >= (int)sizeof src ||
            snprintf(dst, sizeof dst, "%s/%s", data, p) >= (int)sizeof dst) {
            utshim_log("UTShim: 469e data: path too long: %s", p);
            failed++;
            continue;
        }
        if (current && utshim_plat_file_size(dst) == size) {
            kept++;
            continue;
        }
        make_parents(dst, data_len);
        long got = utshim_plat_copy_file(src, dst);
        if (got != size) {
            utshim_log("UTShim: 469e data: %s: %ld of %ld bytes copied", p, got, size);
            failed++;
            continue;
        }
        copied++;
    }
    if (failed) {
        utshim_log("UTShim: 469e data %s: %d files copied, %d failed; tried again at the next start", stamp, copied,
                   failed);
        free(text);
        return -1;
    }
    if (!current)
        utshim_plat_write_file(stamp_file, stamp);
    if (copied)
        utshim_log("UTShim: 469e data %s: %d files copied into %s%s (%d in place)", stamp, copied, data,
                   current ? ", their sizes differed from the list's" : "", kept);
    free(text);
    return copied;
}

/* ------------------------------------------------------------------------------------------------ the entry */

static char *g_argv[UTSHIM_MAX_ARGS + 1];

int utshim_entry(int argc, char **argv, char **envp, char **apple)
{
    (void)envp; (void)apple;
    char sys[UTSHIM_PATH_MAX], file[UTSHIM_PATH_MAX];
    const char *home = utshim_plat_home();
    const char *data = data_dir();
    if (data[0]) {
        /* Documents exists in every container; the two levels below are made so the Files app shows where the
         * player's install goes (an empty folder: the game then reports its missing files in its own log) */
        utshim_plat_mkdir(data);
        if (utshim_data_path(home, "System", sys, sizeof sys) < (int)sizeof sys)
            utshim_plat_mkdir(sys);
    }
    utshim_log("UTShim: entry, argc %d, HOME %s, game data %s", argc, home ? home : "(unset)", data);
    if (data[0])
        utshim_install_patch(utshim_plat_bundle_resources(), data);
    utshim_plat_before_main();

    int n = 0;
    g_argv[n++] = (argc > 0 && argv && argv[0]) ? argv[0] : (char *)UTSHIM_EXE_NAME;
    for (int i = 1; i < argc && argv && n < UTSHIM_MAX_ARGS; i++)
        g_argv[n++] = argv[i];
    if (utshim_data_path(home, "System/" UTSHIM_ARGS_FILE, file, sizeof file) < (int)sizeof file) {
        size_t len = 0;
        char *text = utshim_plat_read_file(file, 4096, &len);   /* kept for the life of the program: argv points in */
        if (text) {
            int before = n;
            n = utshim_split_args(text, g_argv, n, UTSHIM_MAX_ARGS);
            utshim_log("UTShim: %d words from %s", n - before, file);
        }
    }
    g_argv[n] = NULL;
    for (int i = 0; i < n; i++)
        utshim_log("UTShim: argv[%d] = %s", i, g_argv[i]);

    utshim_main_fn fn = utshim_plat_find_main();
    if (!fn) {
        utshim_log("UTShim: the executable exports no _main; stopping");
        return 1;
    }
    utshim_log("UTShim: SDL_UIKitRunApp(%d, argv, main)", n);
    return utshim_plat_run_app(n, g_argv, fn);
}

/* Gestalt: LC_MAIN points at this function's stub, so dyld's call (argc, argv, envp, apple) comes first and starts the
 * game. The only other call is appPlatformPreInit's Gestalt('sysv', &response) (0x1003a565c), which zeroes response
 * before and only prints it: gestaltUndefSelectorErr, response untouched. A first call whose arguments cannot be
 * (argc, argv) is answered as Gestalt and does not use up the entry. */
UTSHIM_EXPORT int UTS(Gestalt)(uintptr_t selector_or_argc, void *response_or_argv, char **envp, char **apple)
{
    if (selector_or_argc < 0x10000 && response_or_argv && utshim_take_first_call())
        return utshim_entry((int)selector_or_argc, (char **)response_or_argv, envp, apple);
    return UTSHIM_GESTALT_UNDEF_SELECTOR;
}

/* ------------------------------------------------------------------------------------------------ speech (P10) */
/* USDLViewport opens a channel in OpenWindow (logs an error unless noErr), speaks in UpdateSpeech when SpeechBusy() is
 * 0, and stops and disposes it in Destroy. Here: a channel that says nothing and is never busy. */

static struct UTSpeechChannel { int unused; } g_channel;

UTSHIM_EXPORT int16_t UTS(NewSpeechChannel)(void *voice, SpeechChannel *chan)
{
    (void)voice;
    if (!chan)
        return UTSHIM_PARAM_ERR;
    *chan = &g_channel;
    return 0;
}

UTSHIM_EXPORT int16_t UTS(SpeakText)(SpeechChannel chan, const void *text, unsigned long bytes)
{
    (void)chan; (void)text; (void)bytes;
    return 0;
}

UTSHIM_EXPORT int16_t UTS(SpeechBusy)(void) { return 0; }

UTSHIM_EXPORT int16_t UTS(StopSpeech)(SpeechChannel chan) { (void)chan; return 0; }

UTSHIM_EXPORT int16_t UTS(DisposeSpeechChannel)(SpeechChannel chan) { (void)chan; return 0; }

/* ------------------------------------------------------------------------------------------------ processes (P8) */
/* No process may be started inside the app sandbox. appCreateProc calls fork and, in the child, system; USystem::Exec
 * (the relaunch command) calls posix_spawn. */

UTSHIM_EXPORT int UTS(fork)(void)
{
    utshim_log("UTShim: fork refused (ENOSYS)");
    utshim_plat_set_errno(UTSHIM_ENOSYS);
    return -1;
}

UTSHIM_EXPORT int UTS(system)(const char *command)
{
    if (!command)
        return 0;                              /* POSIX: 0 for a NULL command means "no shell" */
    utshim_log("UTShim: system refused (ENOSYS): %s", command);
    utshim_plat_set_errno(UTSHIM_ENOSYS);
    return -1;
}

UTSHIM_EXPORT int UTS(posix_spawn)(int *pid, const char *path, const void *file_actions, const void *attr,
                                   char *const argv[], char *const envp[])
{
    (void)pid; (void)file_actions; (void)attr; (void)argv; (void)envp;
    utshim_log("UTShim: posix_spawn refused (EPERM): %s", path ? path : "(null)");
    return UTSHIM_EPERM;                       /* what the sandbox itself answers; *pid untouched */
}

/* ------------------------------------------------------------------------------------------------ paths (P3) */
/* appChdirSystem (0x1003a3bf4) passes a 1024-byte buffer, cuts the answer at its last '/' and changes into that folder
 * (the /Contents/MacOS branch is not taken: the answer does not contain it). USystem::Exec asks too, for the relaunch
 * that posix_spawn then refuses. Apple's conventions: 0, or -1 with *bufsize set to the size needed. */
UTSHIM_EXPORT int UTS(_NSGetExecutablePath)(char *buf, uint32_t *bufsize)
{
    const char *home = utshim_plat_home();
    int len = utshim_data_path(home, "System/" UTSHIM_EXE_NAME, NULL, 0);
    if (len < 0 || !bufsize)
        return -1;
    if (!buf || *bufsize < (uint32_t)len + 1) {
        *bufsize = (uint32_t)len + 1;
        return -1;
    }
    utshim_data_path(home, "System/" UTSHIM_EXE_NAME, buf, *bufsize);
    return 0;
}

/* ------------------------------------------------------------------------------------------------ iconvctl (P7) */
/* appPlatformPreInit calls iconvctl(cd, ICONV_SET_DISCARD_ILSEQ = 4, &one) on 5 of its 14 descriptors and does not
 * look at the result. Forwarded to the system's libiconv when it has the function; else -1 and EINVAL, which only
 * means invalid input bytes are not dropped silently on those 5 conversions. */
typedef int (*iconvctl_fn)(void *, int, void *);

UTSHIM_EXPORT int UTS(iconvctl)(void *cd, int request, void *argument)
{
    static int told;
    iconvctl_fn real = (iconvctl_fn)utshim_plat_real_iconvctl();
    if (real)
        return real(cd, request, argument);
    if (!told++)
        utshim_log("UTShim: the system has no iconvctl; request %d answered -1/EINVAL", request);
    utshim_plat_set_errno(UTSHIM_EINVAL);
    return -1;
}
