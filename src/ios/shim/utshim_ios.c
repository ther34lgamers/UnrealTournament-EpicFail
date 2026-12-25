/* libUTShim.dylib, the iOS-only part: the platform hooks, the Objective-C runtime fixes (M04 F1, F2, F4, F8), Metal,
 * LaunchServices. Every Apple declaration here is written by hand; the symbols resolve against the .tbd files in tbd/.
 * Objective-C messages go through objc_msgSend cast to the exact function type of each call (arm64 ABI). */
#include "utshim.h"

/* ------------------------------------------------------------------------------------------------ libSystem */
typedef long ssize_t_;
int open(const char *path, int flags, ...);
ssize_t_ read(int fd, void *buf, size_t n);
ssize_t_ write(int fd, const void *buf, size_t n);
int close(int fd);
int rename(const char *from, const char *to);
int unlink(const char *path);
long long lseek(int fd, long long offset, int whence);
int mkdir(const char *path, unsigned short mode);
char *getenv(const char *name);
int *__error(void);
void *dlopen(const char *path, int mode);
void *dlsym(void *handle, const char *name);
intptr_t _dyld_get_image_vmaddr_slide(uint32_t image_index);
typedef struct { uint32_t opaque; } os_unfair_lock;
void os_unfair_lock_lock(os_unfair_lock *lock);
void os_unfair_lock_unlock(os_unfair_lock *lock);
#define O_RDONLY 0x0000
#define O_WRONLY 0x0001
#define O_APPEND 0x0008
#define O_CREAT  0x0200
#define O_TRUNC  0x0400
#define RTLD_LAZY 0x1
#define RTLD_LOCAL 0x4
#define RTLD_DEFAULT ((void *)-2)
#define RTLD_MAIN_ONLY ((void *)-5)

/* ------------------------------------------------------------------------------------------------ libobjc */
typedef struct objc_object *id;
typedef struct objc_selector *SEL;
typedef struct objc_class *Class;
typedef void (*IMP)(void);
typedef struct objc_method *Method;
void objc_msgSend(void);
SEL sel_registerName(const char *name);
Class objc_getClass(const char *name);
Class object_getClass(id obj);
const char *class_getName(Class cls);
Method class_getInstanceMethod(Class cls, SEL sel);
bool class_addMethod(Class cls, SEL name, IMP imp, const char *types);
IMP class_replaceMethod(Class cls, SEL name, IMP imp, const char *types);
id objc_retain(id obj);
void objc_release(id obj);
id objc_autorelease(id obj);
void *objc_autoreleasePoolPush(void);
void objc_autoreleasePoolPop(void *pool);

#define SEL_(s) sel_registerName(s)
#define MSG0(R, o, s) ((R (*)(id, SEL))objc_msgSend)((id)(o), SEL_(s))
#define MSG1(R, T1, o, s, a) ((R (*)(id, SEL, T1))objc_msgSend)((id)(o), SEL_(s), (a))
#define MSG3(R, T1, T2, T3, o, s, a, b, c) ((R (*)(id, SEL, T1, T2, T3))objc_msgSend)((id)(o), SEL_(s), (a), (b), (c))

static bool responds(id obj, const char *sel)
{
    return obj && ((bool (*)(id, SEL, SEL))objc_msgSend)(obj, SEL_("respondsToSelector:"), SEL_(sel));
}

static const char *ns_utf8(id str)
{
    const char *s = str ? MSG0(const char *, str, "UTF8String") : NULL;
    return s ? s : "(none)";
}

/* ------------------------------------------------------------------------------------------------ CoreFoundation */
typedef const void *CFTypeRef;
typedef const struct __CFString *CFStringRef;
typedef const struct __CFURL *CFURLRef;
typedef struct __CFBundle *CFBundleRef;
typedef const struct __CFArray *CFArrayRef;
typedef const struct __CFDictionary *CFDictionaryRef;
typedef struct __CFError *CFErrorRef;
typedef const struct __CFAllocator *CFAllocatorRef;
typedef long CFIndex;
typedef unsigned char Boolean;
#define kCFStringEncodingUTF8 0x08000100u
CFBundleRef CFBundleGetMainBundle(void);
CFURLRef CFBundleCopyResourcesDirectoryURL(CFBundleRef bundle);
Boolean CFURLGetFileSystemRepresentation(CFURLRef url, Boolean resolveAgainstBase, uint8_t *buffer, CFIndex maxBufLen);
CFStringRef CFStringCreateWithBytes(CFAllocatorRef a, const uint8_t *bytes, CFIndex n, uint32_t enc, Boolean ext);
CFStringRef CFStringCreateWithCString(CFAllocatorRef a, const char *s, uint32_t enc);
CFArrayRef CFArrayCreate(CFAllocatorRef a, const void **values, CFIndex n, const void *callbacks);
CFDictionaryRef CFDictionaryCreate(CFAllocatorRef a, const void **keys, const void **values, CFIndex n,
                                   const void *key_callbacks, const void *value_callbacks);
CFErrorRef CFErrorCreate(CFAllocatorRef a, CFStringRef domain, CFIndex code, CFDictionaryRef user_info);
void CFRelease(CFTypeRef cf);
extern const uint8_t kCFTypeArrayCallBacks[];
extern const uint8_t kCFTypeDictionaryKeyCallBacks[];
extern const uint8_t kCFTypeDictionaryValueCallBacks[];
extern const CFStringRef kCFErrorLocalizedDescriptionKey;

/* ------------------------------------------------------------------------------------------------ SDL2 */
int SDL_UIKitRunApp(int argc, char **argv, utshim_main_fn main_function);

/* ------------------------------------------------------------------------------------------------ platform hooks */

const char *utshim_plat_home(void) { return getenv("HOME"); }

void utshim_plat_mkdir(const char *path) { mkdir(path, 0755); }

char *utshim_plat_read_file(const char *path, size_t max, size_t *len)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return NULL;
    char *buf = malloc(max + 1);
    size_t have = 0;
    while (buf && have < max) {
        ssize_t_ k = read(fd, buf + have, max - have);
        if (k <= 0)
            break;
        have += (size_t)k;
    }
    close(fd);
    if (buf) {
        buf[have] = 0;
        if (len)
            *len = have;
    }
    return buf;
}

void utshim_plat_log_line(const char *data, const char *line)
{
    size_t n = strlen(line);
    write(2, line, n);
    if (data && *data) {
        char path[UTSHIM_PATH_MAX];
        if (snprintf(path, sizeof path, "%s/%s", data, UTSHIM_LOG_FILE) < (int)sizeof path) {
            int fd = open(path, O_WRONLY | O_APPEND | O_CREAT, 0644);
            if (fd >= 0) {
                write(fd, line, n);
                close(fd);
            }
        }
    }
}

void utshim_plat_set_errno(int e) { *__error() = e; }

/* the main bundle's resources folder: the bundle root on iOS (FruCoRe.metal, UT469e/) */
static char g_res[UTSHIM_PATH_MAX];
const char *utshim_plat_bundle_resources(void)
{
    if (!g_res[0]) {
        CFURLRef url = CFBundleCopyResourcesDirectoryURL(CFBundleGetMainBundle());
        if (url) {
            if (!CFURLGetFileSystemRepresentation(url, 1, (uint8_t *)g_res, sizeof g_res))
                g_res[0] = 0;
            CFRelease(url);
        }
    }
    return g_res[0] ? g_res : NULL;
}

/* into dst.part, then renamed: an interrupted copy never leaves a short file under the real name */
long utshim_plat_copy_file(const char *src, const char *dst)
{
    char tmp[UTSHIM_PATH_MAX + 8];
    if (snprintf(tmp, sizeof tmp, "%s.part", dst) >= (int)sizeof tmp)
        return -1;
    int in = open(src, O_RDONLY);
    if (in < 0)
        return -1;
    int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) {
        close(in);
        return -1;
    }
    enum { CHUNK = 1 << 20 };
    char *buf = malloc(CHUNK);
    long total = 0;
    bool ok = buf != NULL;
    while (ok) {
        ssize_t_ k = read(in, buf, CHUNK);
        if (k == 0)
            break;
        if (k < 0) {
            ok = false;
            break;
        }
        for (ssize_t_ done = 0; done < k;) {
            ssize_t_ w = write(out, buf + done, (size_t)(k - done));
            if (w <= 0) {
                ok = false;
                break;
            }
            done += w;
        }
        total += k;
    }
    free(buf);
    close(in);
    if (close(out) != 0)
        ok = false;
    if (!ok || rename(tmp, dst) != 0) {
        unlink(tmp);
        return -1;
    }
    return total;
}

long utshim_plat_file_size(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    long long n = lseek(fd, 0, 2);             /* SEEK_END */
    close(fd);
    return (long)n;
}

int utshim_plat_write_file(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return -1;
    size_t n = strlen(text);
    bool ok = write(fd, text, n) == (ssize_t_)n;
    return (close(fd) == 0 && ok) ? 0 : -1;
}

void *utshim_plat_real_iconvctl(void)
{
    static void *real;
    static int looked;
    if (!looked) {
        looked = 1;
        /* a handle of libiconv itself: its exports and its dependents', never this library's own iconvctl */
        void *h = dlopen("/usr/lib/libiconv.2.dylib", RTLD_LAZY | RTLD_LOCAL);
        void *f = h ? dlsym(h, "iconvctl") : NULL;
        real = (f == (void *)&iconvctl) ? NULL : f;
    }
    return real;
}

utshim_main_fn utshim_plat_find_main(void)
{
    /* The executable's export trie names _main (0x100005ab8, the function the macOS LC_MAIN named): dyld looks it up
     * by name, so nothing here depends on an address. RTLD_MAIN_ONLY searches the executable alone. */
    void *f = dlsym(RTLD_MAIN_ONLY, "main");
    if (!f)
        f = dlsym(RTLD_DEFAULT, "main");
    return (utshim_main_fn)f;
}

int utshim_plat_run_app(int argc, char **argv, utshim_main_fn fn) { return SDL_UIKitRunApp(argc, argv, fn); }

/* ------------------------------------------------------------------------------------------------ F1: CAMetalLayer */
/* FruCoRe's SetMetalVSync sends setDisplaySyncEnabled: to the layer from Init and PostEditChange; iOS's CAMetalLayer
 * has no such method (macOS only), and the app would stop in Init with an unrecognized selector. Added as a no-op,
 * unless the class already answers it (an iOS app on a Mac). */
static void imp_noop_bool(id self, SEL cmd, bool on) { (void)self; (void)cmd; (void)on; }
static void imp_noop_obj(id self, SEL cmd, id obj) { (void)self; (void)cmd; (void)obj; }

static int g_display_sync;    /* 0 not tried, 1 added, 2 present already, -1 no CAMetalLayer class yet */

static void add_display_sync(void)
{
    if (g_display_sync > 0)
        return;
    Class c = objc_getClass("CAMetalLayer");
    if (!c) {
        g_display_sync = -1;
        return;
    }
    SEL s = SEL_("setDisplaySyncEnabled:");
    if (class_getInstanceMethod(c, s))
        g_display_sync = 2;
    else
        g_display_sync = class_addMethod(c, s, (IMP)imp_noop_bool, "v@:B") ? 1 : -1;
}

__attribute__((constructor)) static void utshim_load(void) { add_display_sync(); }

void utshim_plat_before_main(void)
{
    int before = g_display_sync;
    add_display_sync();
    utshim_log("UTShim: CAMetalLayer setDisplaySyncEnabled: %s (at load: %d)",
               g_display_sync == 1 ? "added as a no-op" : g_display_sync == 2 ? "present" : "NOT added", before);
}

/* ------------------------------------------------------------------------------------------------ F8: shader library */
/* default.metallib is built for macOS. FruCoRe asks [device newDefaultLibraryWithBundle:[NSBundle mainBundle] error:]
 * in GetShaderLibrary, BuildPostprocessPipelineState and SelectPipelineState: on the device's class both default-library
 * methods are replaced by one that compiles FruCoRe.metal (Metal Shading Language source, at the bundle root) with
 * newLibraryWithSource:options:error:. The library is compiled once and kept. */

static os_unfair_lock g_lock;
static id g_lib, g_lib_device;

static CFErrorRef make_error(const char *text)
{
    CFStringRef domain = CFStringCreateWithCString(NULL, "UTShim", kCFStringEncodingUTF8);
    CFStringRef msg = CFStringCreateWithCString(NULL, text, kCFStringEncodingUTF8);
    const void *k[1] = {kCFErrorLocalizedDescriptionKey}, *v[1] = {msg};
    CFDictionaryRef info = CFDictionaryCreate(NULL, k, v, 1, kCFTypeDictionaryKeyCallBacks,
                                              kCFTypeDictionaryValueCallBacks);
    CFErrorRef err = CFErrorCreate(NULL, domain, 1, info);
    CFRelease(info);
    CFRelease(msg);
    CFRelease(domain);
    return err;
}

/* +1 library, or NULL with *error_out an autoreleased NSError */
static id shader_library(id device, id *error_out)
{
    id result = NULL, err = NULL;
    os_unfair_lock_lock(&g_lock);
    if (g_lib && g_lib_device == device) {
        result = objc_retain(g_lib);
        os_unfair_lock_unlock(&g_lock);
        return result;
    }
    char dir[UTSHIM_PATH_MAX], path[UTSHIM_PATH_MAX + 32];
    const char *res = utshim_plat_bundle_resources();
    snprintf(dir, sizeof dir, "%s", res ? res : "");
    snprintf(path, sizeof path, "%s/FruCoRe.metal", dir[0] ? dir : ".");
    size_t len = 0;
    char *src = utshim_plat_read_file(path, 4u << 20, &len);
    if (!src) {
        char text[UTSHIM_PATH_MAX + 64];
        snprintf(text, sizeof text, "UTShim: no shader source at %s", path);
        utshim_log("%s", text);
        err = objc_autorelease((id)make_error(text));
    } else {
        CFStringRef source = CFStringCreateWithBytes(NULL, (const uint8_t *)src, (CFIndex)len, kCFStringEncodingUTF8, 0);
        free(src);
        id lib = source ? MSG3(id, id, id, id *, device, "newLibraryWithSource:options:error:", (id)source, NULL, &err)
                        : NULL;
        if (source)
            CFRelease(source);
        if (lib) {
            utshim_log("UTShim: compiled %s (%lu bytes)%s%s", path, (unsigned long)len, err ? "; compiler says: " : "",
                       err ? ns_utf8(MSG0(id, err, "localizedDescription")) : "");
            if (g_lib)
                objc_release(g_lib);
            if (g_lib_device)
                objc_release(g_lib_device);
            g_lib = lib;
            g_lib_device = objc_retain(device);
            result = objc_retain(lib);
            err = NULL;
        } else {
            if (!err)
                err = objc_autorelease((id)make_error(source ? "UTShim: the shader source did not compile"
                                                             : "UTShim: the shader source is not UTF-8"));
            utshim_log("UTShim: %s did not compile: %s", path, ns_utf8(MSG0(id, err, "localizedDescription")));
        }
    }
    os_unfair_lock_unlock(&g_lock);
    if (error_out)
        *error_out = err;
    return result;
}

static id imp_new_default_library(id self, SEL cmd)
{
    (void)cmd;
    return shader_library(self, NULL);
}

static id imp_new_default_library_with_bundle(id self, SEL cmd, id bundle, id *error)
{
    (void)cmd; (void)bundle;
    id err = NULL;
    id lib = shader_library(self, &err);
    if (error)
        *error = lib ? NULL : err;
    return lib;
}

static void patch_device_class(id device)
{
    static Class done[4];
    Class c = object_getClass(device);
    for (int i = 0; i < 4; i++)
        if (done[i] == c)
            return;
    class_replaceMethod(c, SEL_("newDefaultLibrary"), (IMP)imp_new_default_library, "@16@0:8");
    class_replaceMethod(c, SEL_("newDefaultLibraryWithBundle:error:"), (IMP)imp_new_default_library_with_bundle,
                        "@32@0:8@16^@24");
    for (int i = 0; i < 4; i++)
        if (!done[i]) {
            done[i] = c;
            break;
        }
    utshim_log("UTShim: %s: newDefaultLibrary and newDefaultLibraryWithBundle:error: compile FruCoRe.metal",
               class_getName(c));
}

/* ------------------------------------------------------------------------------------------------ F2: blit encoder */
/* ReadPixels (screenshots) sends synchronizeResource: to a blit encoder: macOS only (managed storage), and on iOS
 * Shared and Private storage need no synchronisation. One encoder is made and thrown away (never committed) to learn
 * the device's blit-encoder class, which gets a no-op unless it answers already. What getBytes: then reads is open. */
static void patch_blit_encoder(id device)
{
    static int done;
    if (done)
        return;
    done = 1;
    void *pool = objc_autoreleasePoolPush();
    id queue = MSG0(id, device, "newCommandQueue");
    id buffer = queue ? MSG0(id, queue, "commandBuffer") : NULL;
    id enc = buffer ? MSG0(id, buffer, "blitCommandEncoder") : NULL;
    if (enc) {
        const char *how = "present";
        if (!responds(enc, "synchronizeResource:"))
            how = class_addMethod(object_getClass(enc), SEL_("synchronizeResource:"), (IMP)imp_noop_obj, "v@:@")
                      ? "added as a no-op" : "NOT added";
        utshim_log("UTShim: %s synchronizeResource: %s", class_getName(object_getClass(enc)), how);
        MSG0(void, enc, "endEncoding");
    } else {
        utshim_log("UTShim: no blit encoder to patch (synchronizeResource: stays missing)");
    }
    if (queue)
        objc_release(queue);
    objc_autoreleasePoolPop(pool);
}

/* ------------------------------------------------------------------------------------------------ F4: BC textures */
/* FruCoRe's SupportsTextureFormat answers URenderDevice::SupportsTC (this+0x94, set to 1 by StaticConstructor) for the
 * seven BC formats, without asking the device. When the call comes from UFruCoReRenderDevice::Init (return address
 * and the two instruction words checked), x19 holds Init's `this`, and the flag is cleared if the device has no BC
 * support (supportsBCTextureCompression: iOS 16.4+, and only some GPUs). */
static void bc_flag(id device, uintptr_t caller_x19, uintptr_t ret)
{
    uint64_t slide = (uint64_t)_dyld_get_image_vmaddr_slide(0);
    if (ret != UTSHIM_INIT_RET + slide)
        return;                                 /* another caller (metal-cpp's wrapper, the shim itself) */
    uint32_t word_mov = *(const uint32_t *)(uintptr_t)(UTSHIM_INIT_MOV_X19 + slide);
    uint32_t word_bl = *(const uint32_t *)(uintptr_t)(UTSHIM_INIT_BL_CREATE + slide);
    if (!utshim_is_frucore_init_call(slide, ret, word_mov, word_bl) || !caller_x19) {
        utshim_log("UTShim: BC check skipped: the call site is not the expected one");
        return;
    }
    bool bc = responds(device, "supportsBCTextureCompression") && MSG0(bool, device, "supportsBCTextureCompression");
    uint32_t *flag = (uint32_t *)(caller_x19 + UTSHIM_SUPPORTS_TC_OFF);
    utshim_log("UTShim: BC texture compression %s; SupportsTC was %u%s", bc ? "supported" : "NOT supported", *flag,
               bc ? "" : ", now 0");
    if (!bc)
        *flag = 0;
}

/* ------------------------------------------------------------------------------------------------ Metal exports */
typedef id (*create_fn)(void);

static id real_create_device(void)
{
    static create_fn real;
    if (!real) {
        /* by a handle of Metal itself: this library exports the same name */
        void *h = dlopen("/System/Library/Frameworks/Metal.framework/Metal", RTLD_LAZY | RTLD_LOCAL);
        real = h ? (create_fn)dlsym(h, "MTLCreateSystemDefaultDevice") : NULL;
        if (!real)
            utshim_log("UTShim: Metal's MTLCreateSystemDefaultDevice not found");
    }
    return real ? real() : NULL;
}

__attribute__((used, visibility("hidden"))) id utshim_create_device_impl(uintptr_t caller_x19, uintptr_t ret)
{
    id device = real_create_device();
    if (!device)
        return NULL;
    patch_device_class(device);
    patch_blit_encoder(device);
    bc_flag(device, caller_x19, ret);
    return device;
}

/* MTLCreateSystemDefaultDevice: hands the caller's x19 and return address to the implementation, which returns
 * straight to the caller (x30 is untouched by the tail branch). */
UTSHIM_EXPORT __attribute__((naked)) id MTLCreateSystemDefaultDevice(void)
{
    __asm__ volatile("mov x0, x19\n\t"
                     "mov x1, x30\n\t"
                     "b _utshim_create_device_impl\n\t");
}

/* only inside metal-cpp's wrappers (M03); FruCoRe does not call it. The one device, and no observer. */
UTSHIM_EXPORT id MTLCopyAllDevicesWithObserver(id *observer, void *handler)
{
    (void)handler;
    if (observer)
        *observer = NULL;
    id device = utshim_create_device_impl(0, 0);
    const void *v[1] = {device};
    CFArrayRef all = CFArrayCreate(NULL, v, device ? 1 : 0, kCFTypeArrayCallBacks);
    if (device)
        objc_release(device);
    return (id)all;
}

UTSHIM_EXPORT void MTLRemoveDeviceObserver(id observer) { (void)observer; }

/* ------------------------------------------------------------------------------------------------ P9: open a URL */
/* appLaunchURL makes a CFURL (NULL when the text is no URL), passes outLaunchedURL NULL and ignores the result. On iOS:
 * [[UIApplication sharedApplication] openURL:url options:@{} completionHandler:nil], which works asynchronously; the
 * game calls this on the main thread (SDL runs the game's main there). */
UTSHIM_EXPORT int32_t LSOpenCFURLRef(CFURLRef url, CFURLRef *launched)
{
    if (launched)
        *launched = NULL;
    if (!url)
        return UTSHIM_PARAM_ERR;
    Class app_class = objc_getClass("UIApplication");
    id app = app_class ? MSG0(id, app_class, "sharedApplication") : NULL;
    if (!responds(app, "openURL:options:completionHandler:")) {
        utshim_log("UTShim: LSOpenCFURLRef: no UIApplication to open the URL");
        return UTSHIM_LS_APP_NOT_FOUND;
    }
    CFDictionaryRef none = CFDictionaryCreate(NULL, NULL, NULL, 0, kCFTypeDictionaryKeyCallBacks,
                                              kCFTypeDictionaryValueCallBacks);
    MSG3(void, id, id, void *, app, "openURL:options:completionHandler:", (id)url, (id)none, NULL);
    CFRelease(none);
    return 0;
}
