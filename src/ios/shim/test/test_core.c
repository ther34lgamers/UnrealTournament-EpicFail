/* Unit test of libUTShim's pure-C part (utshim_core.c) and the FMOD stub, built for Linux with -DUTSHIM_TEST: the
 * exports carry a utt_ prefix and the utshim_plat_* hooks are the mocks below. With the re-targeted executable as
 * argv[1] it also checks the F4 guard's constants against the executable's own instruction words.
 *   test_core [build/ut/ios/UnrealTournament] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../utshim.h"

static int checks, failed, skipped;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failed++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                              printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ------------------------------------------------------------------------------------------------ mocks */
static const char *m_home = "/var/mobile/Containers/Data/Application/0A1B";
static char m_mkdirs[64][256]; static int m_nmkdir;
static const char *m_file_path, *m_file_text;
static char m_log[16384];
static int m_errno = -12345;
static int m_iconv_calls; static void *m_iconv_cd; static int m_iconv_req; static void *m_iconv_arg;
static int m_before_main;
static int m_run_argc = -1; static char **m_run_argv; static utshim_main_fn m_run_fn;
static int m_have_main = 1;

static int mock_iconvctl(void *cd, int request, void *arg)
{
    m_iconv_calls++; m_iconv_cd = cd; m_iconv_req = request; m_iconv_arg = arg;
    return 7;
}
static void *m_iconv_real;
static int mock_main(int argc, char **argv) { (void)argc; (void)argv; return 0; }

const char *utshim_plat_home(void) { return m_home; }
void utshim_plat_mkdir(const char *path) { if (m_nmkdir < 64) snprintf(m_mkdirs[m_nmkdir++], 256, "%s", path); }
/* a few more files (the 469e list, the stamp): written by utshim_plat_write_file, read back */
static struct { char path[512], text[4096]; } m_vfs[8]; static int m_nvfs;
static void vfs_put(const char *path, const char *text)
{
    int i = 0;
    while (i < m_nvfs && strcmp(m_vfs[i].path, path))
        i++;
    if (i == m_nvfs && m_nvfs < 8)
        m_nvfs++;
    snprintf(m_vfs[i].path, sizeof m_vfs[i].path, "%s", path);
    snprintf(m_vfs[i].text, sizeof m_vfs[i].text, "%s", text);
}
static const char *vfs_get(const char *path)
{
    for (int i = 0; i < m_nvfs; i++)
        if (!strcmp(m_vfs[i].path, path))
            return m_vfs[i].text;
    return NULL;
}
static const char *m_res;                                     /* the bundle's resources folder (NULL: none) */
static char m_copies[32][2][512]; static int m_ncopy;         /* src, dst of each copy */
static long m_copy_ret[32]; static int m_ncopy_ret;           /* what each copy returns, in call order */

char *utshim_plat_read_file(const char *path, size_t max, size_t *len)
{
    const char *text = (m_file_path && !strcmp(path, m_file_path)) ? m_file_text : vfs_get(path);
    if (!text)
        return NULL;
    size_t n = strlen(text);
    if (n > max)
        n = max;
    char *b = malloc(n + 1);
    memcpy(b, text, n);
    b[n] = 0;
    if (len)
        *len = n;
    return b;
}
void utshim_plat_log_line(const char *data, const char *line)
{
    (void)data;
    strncat(m_log, line, sizeof m_log - strlen(m_log) - 1);
}
void utshim_plat_set_errno(int e) { m_errno = e; }
void *utshim_plat_real_iconvctl(void) { return m_iconv_real; }
utshim_main_fn utshim_plat_find_main(void) { return m_have_main ? mock_main : NULL; }
int utshim_plat_run_app(int argc, char **argv, utshim_main_fn fn)
{
    m_run_argc = argc; m_run_argv = argv; m_run_fn = fn;
    return 42;
}
void utshim_plat_before_main(void) { m_before_main++; }
const char *utshim_plat_bundle_resources(void) { return m_res; }
long utshim_plat_copy_file(const char *src, const char *dst)
{
    int i = m_ncopy < 32 ? m_ncopy++ : 31;
    snprintf(m_copies[i][0], 512, "%s", src);
    snprintf(m_copies[i][1], 512, "%s", dst);
    return i < m_ncopy_ret ? m_copy_ret[i] : -1;
}
int utshim_plat_write_file(const char *path, const char *text) { vfs_put(path, text); return 0; }
static const char *m_size_path; static long m_size;           /* one file with another size; the rest: as listed */
long utshim_plat_file_size(const char *path)
{
    if (m_size_path && !strcmp(path, m_size_path))
        return m_size;
    if (strstr(path, "Core.u")) return 120;
    if (strstr(path, "Core.int")) return 7;
    if (strstr(path, ".ico")) return 33;
    return -1;
}

/* ------------------------------------------------------------------------------------------------ FMOD names */
#define FM(n) int utt_##n(void);
FM(FMOD_ChannelGroup_SetMute) FM(FMOD_ChannelGroup_SetVolume) FM(FMOD_Channel_GetPosition) FM(FMOD_Channel_IsPlaying)
FM(FMOD_Channel_SetLoopCount) FM(FMOD_Channel_SetPan) FM(FMOD_Channel_SetPaused) FM(FMOD_Channel_SetPitch)
FM(FMOD_Channel_SetPosition) FM(FMOD_Channel_SetVolume) FM(FMOD_Channel_Stop) FM(FMOD_DSP_Release)
FM(FMOD_Sound_GetDefaults) FM(FMOD_Sound_GetFormat) FM(FMOD_Sound_Release) FM(FMOD_System_Close)
FM(FMOD_System_CreateChannelGroup) FM(FMOD_System_CreateSound) FM(FMOD_System_GetAdvancedSettings)
FM(FMOD_System_GetDriver) FM(FMOD_System_GetDriverInfo) FM(FMOD_System_GetMasterChannelGroup)
FM(FMOD_System_GetNumDrivers) FM(FMOD_System_GetVersion) FM(FMOD_System_Init) FM(FMOD_System_PlaySound)
FM(FMOD_System_Release) FM(FMOD_System_Set3DSettings) FM(FMOD_System_SetAdvancedSettings) FM(FMOD_System_SetDriver)
int utt_FMOD_System_Create(void **system, unsigned int header_version);

static int (*const fmod_rest[])(void) = {
    utt_FMOD_ChannelGroup_SetMute, utt_FMOD_ChannelGroup_SetVolume, utt_FMOD_Channel_GetPosition,
    utt_FMOD_Channel_IsPlaying, utt_FMOD_Channel_SetLoopCount, utt_FMOD_Channel_SetPan, utt_FMOD_Channel_SetPaused,
    utt_FMOD_Channel_SetPitch, utt_FMOD_Channel_SetPosition, utt_FMOD_Channel_SetVolume, utt_FMOD_Channel_Stop,
    utt_FMOD_DSP_Release, utt_FMOD_Sound_GetDefaults, utt_FMOD_Sound_GetFormat, utt_FMOD_Sound_Release,
    utt_FMOD_System_Close, utt_FMOD_System_CreateChannelGroup, utt_FMOD_System_CreateSound,
    utt_FMOD_System_GetAdvancedSettings, utt_FMOD_System_GetDriver, utt_FMOD_System_GetDriverInfo,
    utt_FMOD_System_GetMasterChannelGroup, utt_FMOD_System_GetNumDrivers, utt_FMOD_System_GetVersion,
    utt_FMOD_System_Init, utt_FMOD_System_PlaySound, utt_FMOD_System_Release, utt_FMOD_System_Set3DSettings,
    utt_FMOD_System_SetAdvancedSettings, utt_FMOD_System_SetDriver,
};

/* ------------------------------------------------------------------------------------------------ tests */
static void test_paths(void)
{
    char b[256];
    int n = utshim_data_path("/var/mobile/X", NULL, b, sizeof b);
    CHECK(!strcmp(b, "/var/mobile/X/Documents/UnrealTournament") && n == (int)strlen(b), "data dir %s", b);
    utshim_data_path("/var/mobile/X/", "System/UnrealTournament", b, sizeof b);
    CHECK(!strcmp(b, "/var/mobile/X/Documents/UnrealTournament/System/UnrealTournament"), "trailing slash: %s", b);
    utshim_data_path(NULL, "System", b, sizeof b);
    CHECK(!strcmp(b, "./Documents/UnrealTournament/System"), "no HOME: %s", b);
    utshim_data_path("", NULL, b, sizeof b);
    CHECK(!strcmp(b, "./Documents/UnrealTournament"), "empty HOME: %s", b);
    char small[8];
    n = utshim_data_path("/h", NULL, small, sizeof small);
    CHECK(n == (int)strlen("/h/Documents/UnrealTournament") && strlen(small) == 7, "short buffer: %d", n);
    CHECK(utshim_data_path("/h", "x", NULL, 0) == (int)strlen("/h/Documents/UnrealTournament/x"), "length only");
}

static void test_exe_path(void)
{
    const char *want = "/var/mobile/Containers/Data/Application/0A1B/Documents/UnrealTournament/System/UnrealTournament";
    uint32_t need = (uint32_t)strlen(want) + 1;
    char buf[1024];
    uint32_t size = sizeof buf;
    CHECK(utt__NSGetExecutablePath(buf, &size) == 0 && !strcmp(buf, want) && size == sizeof buf, "1024: %s", buf);
    /* what appChdirSystem does with it: cut at the last '/', then chdir */
    *strrchr(buf, '/') = 0;
    CHECK(!strcmp(buf, "/var/mobile/Containers/Data/Application/0A1B/Documents/UnrealTournament/System") &&
          !strstr(buf, "/Contents/MacOS"), "folder %s", buf);
    size = 10;
    memset(buf, 'x', sizeof buf);
    CHECK(utt__NSGetExecutablePath(buf, &size) == -1 && size == need && buf[0] == 'x', "too small: size %u", size);
    size = need - 1;
    CHECK(utt__NSGetExecutablePath(buf, &size) == -1 && size == need, "one short: size %u", size);
    size = need;
    CHECK(utt__NSGetExecutablePath(buf, &size) == 0 && !strcmp(buf, want), "exact size");
    size = 0;
    CHECK(utt__NSGetExecutablePath(NULL, &size) == -1 && size == need, "NULL buffer: size %u", size);
    CHECK(utt__NSGetExecutablePath(buf, NULL) == -1, "NULL bufsize");
}

static void test_split(void)
{
    char *v[UTSHIM_MAX_ARGS + 1];
    char t1[] = "  -log \"DM-Deck16][.unr?Game=Botpack.DeathMatchPlus\"\n# a comment -no\n\t-nosound\r\n";
    int n = utshim_split_args(t1, v, 1, UTSHIM_MAX_ARGS);
    CHECK(n == 4 && !strcmp(v[1], "-log") && !strcmp(v[2], "DM-Deck16][.unr?Game=Botpack.DeathMatchPlus") &&
          !strcmp(v[3], "-nosound"), "words %d", n);
    char t2[] = "a\"b c\"d \"\" e";
    n = utshim_split_args(t2, v, 0, UTSHIM_MAX_ARGS);
    CHECK(n == 3 && !strcmp(v[0], "ab cd") && !strcmp(v[1], "") && !strcmp(v[2], "e"), "quotes %d", n);
    char t3[] = "   \n\t ";
    CHECK(utshim_split_args(t3, v, 1, UTSHIM_MAX_ARGS) == 1, "blank file");
    char t4[] = "1 2 3 4 5";
    n = utshim_split_args(t4, v, 1, 3);
    CHECK(n == 3 && !strcmp(v[1], "1") && !strcmp(v[2], "2"), "limit %d", n);
    CHECK(utshim_split_args(NULL, v, 2, 8) == 2, "NULL text");
    char t5[] = "x\"unterminated quote";
    n = utshim_split_args(t5, v, 0, 8);
    CHECK(n == 1 && !strcmp(v[0], "xunterminated quote"), "open quote");
}

static void test_entry(void)
{
    int32_t resp = 0;
    /* a Gestalt('sysv') before the entry would be answered as Gestalt and leave the entry unused */
    CHECK(utt_Gestalt(0x73797376u, &resp, NULL, NULL) == UTSHIM_GESTALT_UNDEF_SELECTOR && resp == 0, "early sysv");
    CHECK(m_run_argc == -1, "early sysv did not enter");
    CHECK(utt_Gestalt(1, NULL, NULL, NULL) == UTSHIM_GESTALT_UNDEF_SELECTOR && m_run_argc == -1, "argv NULL");

    static char a0[] = "/private/var/containers/Bundle/Application/X/UnrealTournament.app/UnrealTournament";
    static char a1[] = "-xcode-arg";
    char *argv[] = {a0, a1, NULL};
    char *envp[] = {NULL}, *apple[] = {NULL};
    static char args_path[512];
    snprintf(args_path, sizeof args_path, "%s/Documents/UnrealTournament/System/CommandLine.txt", m_home);
    m_file_path = args_path;
    m_file_text = "-log \"CTF-Face\" -nosound\n";
    int r = utt_Gestalt(2, argv, envp, apple);
    CHECK(r == 42, "entry returns SDL_UIKitRunApp's value: %d", r);
    CHECK(m_run_fn == mock_main, "main passed to SDL_UIKitRunApp");
    CHECK(m_run_argc == 5 && m_run_argv && !strcmp(m_run_argv[0], a0) && !strcmp(m_run_argv[1], "-xcode-arg") &&
          !strcmp(m_run_argv[2], "-log") && !strcmp(m_run_argv[3], "CTF-Face") && !strcmp(m_run_argv[4], "-nosound") &&
          m_run_argv[5] == NULL, "argv: %d", m_run_argc);
    CHECK(m_before_main == 1, "before_main once: %d", m_before_main);
    CHECK(m_nmkdir == 2 && strstr(m_mkdirs[0], "/Documents/UnrealTournament") &&
          strstr(m_mkdirs[1], "/Documents/UnrealTournament/System"), "folders made: %d", m_nmkdir);
    CHECK(strstr(m_log, "game data /var/mobile/Containers/Data/Application/0A1B/Documents/UnrealTournament") != NULL,
          "log names the data folder");
    CHECK(strstr(m_log, "3 words from") != NULL, "log counts the file's words");

    /* every later call is Gestalt */
    m_run_argc = -1;
    CHECK(utt_Gestalt(2, argv, envp, apple) == UTSHIM_GESTALT_UNDEF_SELECTOR && m_run_argc == -1, "second entry");
    resp = 0;
    CHECK(utt_Gestalt(0x73797376u, &resp, NULL, NULL) == UTSHIM_GESTALT_UNDEF_SELECTOR && resp == 0, "sysv after");
    CHECK(!utshim_take_first_call(), "first call used up");

    /* no _main exported: the entry stops with 1 and does not start SDL */
    m_have_main = 0; m_file_path = NULL;
    char *argv1[] = {a0, NULL};
    r = utshim_entry(1, argv1, envp, apple);
    CHECK(r == 1 && m_run_argc == -1 && strstr(m_log, "exports no _main"), "no main: %d", r);
    m_have_main = 1;
    /* argc 0 and no file: argv[0] is the executable name */
    r = utshim_entry(0, argv1, envp, apple);
    CHECK(r == 42 && m_run_argc == 1 && !strcmp(m_run_argv[0], "UnrealTournament") && !m_run_argv[1], "argc 0");
}

static void test_install_patch(void)
{
    const char *res = "/var/containers/Bundle/Application/B/UnrealTournament.app";
    const char *data = "/var/mobile/C/Documents/UnrealTournament";
    const char *list = "/var/containers/Bundle/Application/B/UnrealTournament.app/UT469e/manifest.txt";
    const char *stamp = "/var/mobile/C/Documents/UnrealTournament/System/UTiOS-Patch.txt";
    m_nvfs = 0; m_ncopy = 0; m_nmkdir = 0; m_log[0] = 0;
    vfs_put(list, "stamp 469e-ios-abc123\n120 System/Core.u\r\n7 SystemLocalized/int/Core.int\n\n33 Help/Unreal Tournament.ico\n");
    long ret3[] = {120, 7, 33};
    memcpy(m_copy_ret, ret3, sizeof ret3); m_ncopy_ret = 3;
    int r = utshim_install_patch(res, data);
    CHECK(r == 3 && m_ncopy == 3, "first start: %d copies (%d)", m_ncopy, r);
    CHECK(!strcmp(m_copies[0][0], "/var/containers/Bundle/Application/B/UnrealTournament.app/UT469e/System/Core.u") &&
          !strcmp(m_copies[0][1], "/var/mobile/C/Documents/UnrealTournament/System/Core.u"), "copy 0: %s -> %s",
          m_copies[0][0], m_copies[0][1]);
    CHECK(!strcmp(m_copies[2][1], "/var/mobile/C/Documents/UnrealTournament/Help/Unreal Tournament.ico"), "a name with a "
          "blank: %s", m_copies[2][1]);
    CHECK(m_nmkdir == 4 && !strcmp(m_mkdirs[1], "/var/mobile/C/Documents/UnrealTournament/SystemLocalized") &&
          !strcmp(m_mkdirs[2], "/var/mobile/C/Documents/UnrealTournament/SystemLocalized/int"), "parents: %d", m_nmkdir);
    CHECK(vfs_get(stamp) && !strcmp(vfs_get(stamp), "469e-ios-abc123"), "stamp written");
    CHECK(strstr(m_log, "3 files copied") != NULL, "log counts");

    m_ncopy = 0;                                  /* the same stamp, the sizes as listed: nothing to do */
    CHECK(utshim_install_patch(res, data) == 0 && m_ncopy == 0, "current: %d copies", m_ncopy);
    /* the player copied an older install over the folder: System/Core.u has another size and is put back, alone */
    m_size_path = "/var/mobile/C/Documents/UnrealTournament/System/Core.u"; m_size = 999;
    m_log[0] = 0;
    CHECK(utshim_install_patch(res, data) == 1 && m_ncopy == 1 && !strcmp(m_copies[0][1], m_size_path) &&
          strstr(m_log, "1 files copied") && strstr(m_log, "sizes differed"), "size differs: %d copies", m_ncopy);
    m_size_path = NULL; m_ncopy = 0;
    vfs_put(stamp, "469e-ios-abc123\r\n");       /* a line end typed by someone does not matter */
    CHECK(utshim_install_patch(res, data) == 0 && m_ncopy == 0, "stamp with CRLF");

    vfs_put(stamp, "469e-ios-old");               /* an update of the app: everything again, whatever the sizes */
    m_ncopy = 0;
    CHECK(utshim_install_patch(res, data) == 3 && m_ncopy == 3 && !strcmp(vfs_get(stamp), "469e-ios-abc123"), "update");

    vfs_put(stamp, "469e-ios-old");               /* a short copy: -1, the stamp stays, the rest is still copied */
    long short_ret[] = {120, 6, 33};
    memcpy(m_copy_ret, short_ret, sizeof short_ret);
    m_ncopy = 0; m_log[0] = 0;
    CHECK(utshim_install_patch(res, data) == -1 && m_ncopy == 3 && !strcmp(vfs_get(stamp), "469e-ios-old"),
          "short copy: %d", m_ncopy);
    CHECK(strstr(m_log, "SystemLocalized/int/Core.int: 6 of 7 bytes") && strstr(m_log, "2 files copied, 1 failed"),
          "short copy logged");

    /* paths that could leave the game folder, and broken lines: not copied, and the install counts as failed */
    vfs_put(list, "stamp s2\n5 ../outside\n5 /abs\n5 System//x\n5 System/./x\n5 System/..\nfive System/y\n5\n"
                  "5 Sys\\tem\n");
    m_ncopy = 0; m_log[0] = 0;
    CHECK(utshim_install_patch(res, data) == -1 && m_ncopy == 0 && strstr(m_log, "line not used: 5 ../outside") &&
          strstr(m_log, "0 files copied, 8 failed"), "unsafe lines: %d copies", m_ncopy);
    vfs_put(list, "1 System/Core.u\n");          /* no stamp line */
    CHECK(utshim_install_patch(res, data) == -1, "no stamp");
    vfs_put(list, "stamp \n");
    CHECK(utshim_install_patch(res, data) == -1, "empty stamp");
    CHECK(utshim_install_patch(NULL, data) == -1 && utshim_install_patch(res, "") == -1, "no bundle, no data");
    CHECK(utshim_install_patch("/nowhere", data) == -1 && strstr(m_log, "no list at /nowhere/UT469e/manifest.txt"),
          "no list");
    m_nvfs = 0; m_ncopy_ret = 0; m_nmkdir = 0;
}

static void test_processes(void)
{
    m_errno = 0;
    CHECK(utt_fork() == -1 && m_errno == UTSHIM_ENOSYS, "fork: errno %d", m_errno);
    m_errno = 0;
    CHECK(utt_system(NULL) == 0 && m_errno == 0, "system(NULL)");
    CHECK(utt_system("open /Applications") == -1 && m_errno == UTSHIM_ENOSYS, "system: errno %d", m_errno);
    int pid = 1234;
    char *av[] = {"UnrealTournament", NULL};
    CHECK(utt_posix_spawn(&pid, "/x/UnrealTournament", NULL, NULL, av, NULL) == UTSHIM_EPERM && pid == 1234,
          "posix_spawn");
}

static void test_iconvctl(void)
{
    int one = 1;
    m_iconv_real = NULL; m_errno = 0;
    CHECK(utt_iconvctl((void *)0x10, 4, &one) == -1 && m_errno == UTSHIM_EINVAL, "no real iconvctl: %d", m_errno);
    m_iconv_real = (void *)mock_iconvctl;
    CHECK(utt_iconvctl((void *)0x20, 4, &one) == 7 && m_iconv_calls == 1 && m_iconv_cd == (void *)0x20 &&
          m_iconv_req == 4 && m_iconv_arg == &one, "forwarded");
    m_iconv_real = NULL;
}

static void test_speech(void)
{
    SpeechChannel ch = NULL;
    CHECK(utt_NewSpeechChannel(NULL, &ch) == 0 && ch != NULL, "NewSpeechChannel");
    CHECK(utt_NewSpeechChannel(NULL, NULL) == UTSHIM_PARAM_ERR, "NewSpeechChannel(NULL)");
    CHECK(utt_SpeakText(ch, "hello", 5) == 0, "SpeakText");
    CHECK(utt_SpeechBusy() == 0, "SpeechBusy");
    CHECK(utt_StopSpeech(ch) == 0 && utt_DisposeSpeechChannel(ch) == 0, "Stop, Dispose");
}

static void test_fmod(void)
{
    void *sys = (void *)0x1;
    CHECK(utt_FMOD_System_Create(&sys, 0x20210) == 68 && sys == NULL, "FMOD_System_Create");
    CHECK(utt_FMOD_System_Create(NULL, 0x20210) == 68, "FMOD_System_Create(NULL)");
    int bad = 0;
    for (size_t i = 0; i < sizeof fmod_rest / sizeof *fmod_rest; i++)
        bad += fmod_rest[i]() != 68;
    CHECK(sizeof fmod_rest / sizeof *fmod_rest == 30 && bad == 0, "30 more FMOD functions return 68: %d bad", bad);
}

static int read_word(FILE *f, uint64_t vmaddr, uint32_t *w)
{
    return !fseek(f, (long)(vmaddr - UTSHIM_TEXT_BASE), SEEK_SET) && fread(w, 4, 1, f) == 1;
}

static void test_guard(const char *exe)
{
    CHECK(utshim_arm64_bl(0, 4) == 0x94000001u && utshim_arm64_bl(8, 0) == 0x97fffffeu, "bl encoding");
    uint32_t good_bl = utshim_arm64_bl(UTSHIM_INIT_BL_CREATE, UTSHIM_STUB_CREATE);
    CHECK(utshim_is_frucore_init_call(0, UTSHIM_INIT_RET, UTSHIM_INIT_MOV_X19_OP, good_bl), "guard, slide 0");
    CHECK(utshim_is_frucore_init_call(0x8c000, UTSHIM_INIT_RET + 0x8c000, UTSHIM_INIT_MOV_X19_OP, good_bl), "slid");
    CHECK(!utshim_is_frucore_init_call(0x8c000, UTSHIM_INIT_RET, UTSHIM_INIT_MOV_X19_OP, good_bl), "unslid ret");
    CHECK(!utshim_is_frucore_init_call(0, UTSHIM_INIT_RET + 4, UTSHIM_INIT_MOV_X19_OP, good_bl), "other ret");
    CHECK(!utshim_is_frucore_init_call(0, UTSHIM_INIT_RET, 0xaa0003f4u, good_bl), "other mov");
    CHECK(!utshim_is_frucore_init_call(0, UTSHIM_INIT_RET, UTSHIM_INIT_MOV_X19_OP, good_bl + 1), "other bl");
    FILE *f = exe ? fopen(exe, "rb") : NULL;
    if (!f) {
        skipped += 3;
        printf("skip: no executable given, 3 checks against its bytes not run\n");
        return;
    }
    uint32_t magic = 0, mov = 0, bl = 0;
    CHECK(fread(&magic, 4, 1, f) == 1 && magic == 0xfeedfacfu, "thin 64-bit Mach-O: %08x", magic);
    CHECK(read_word(f, UTSHIM_INIT_MOV_X19, &mov) && read_word(f, UTSHIM_INIT_BL_CREATE, &bl), "read words");
    CHECK(utshim_is_frucore_init_call(0, UTSHIM_INIT_RET, mov, bl), "the executable's words pass the guard: %08x %08x",
          mov, bl);
    fclose(f);
}

int main(int argc, char **argv)
{
    test_paths();
    test_exe_path();
    test_split();
    test_entry();
    test_install_patch();
    test_processes();
    test_iconvctl();
    test_speech();
    test_fmod();
    test_guard(argc > 1 ? argv[1] : NULL);
    printf("test_core: %d checks, %d failed, %d skipped\n", checks, failed, skipped);
    return failed ? 1 : 0;
}
