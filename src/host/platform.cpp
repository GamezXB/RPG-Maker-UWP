/* UWP platform layer for RPG Maker XP UWP (Xbox Dev Mode).
   Hand-written COM IFrameworkView, LocalState and game scanning, ANGLE EGL
   bootstrap, Xbox gamepad, keyboard-state polling, file logging and crash log. */
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.applicationmodel.h>
#include <windows.applicationmodel.core.h>
#include <windows.ui.core.h>
#include <windows.storage.h>
#include <windows.gaming.input.h>
#include <windows.foundation.collections.h>
#include <windows.system.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>

#include "host.h"

using namespace ABI::Windows::ApplicationModel::Core;
using namespace ABI::Windows::UI::Core;
namespace AM = ABI::Windows::ApplicationModel;
namespace AA = ABI::Windows::ApplicationModel::Activation;
namespace WS = ABI::Windows::Storage;
namespace WGI = ABI::Windows::Gaming::Input;
namespace WSY = ABI::Windows::System;

extern "C" {
char g_save_root[1024] = "";
char g_game_root[1024] = "";
char g_exe_dir[1024] = "";
int host_main(void);
}

/* ------------------------------------------------------------------ logging */

static SRWLOCK g_log_lock = SRWLOCK_INIT;
static int g_platform_inited = 0;
static volatile LONG g_exit_flag = 0;
static volatile LONG g_host_done = 0;
static volatile LONG g_inside_crash = 0;
static DWORD g_host_tid = 0;

static uint64_t log_time_us(void) {
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    if (freq.QuadPart <= 0 || now.QuadPart < 0) return 0;
    /* Do not multiply the whole tick count by 1000000: on Xbox the counter
       runs at ~1.75 GHz, so that overflows 64 bits after about 2.9 hours of
       uptime and time jumps backwards (which froze the frame pacing). */
    uint64_t f = (uint64_t)freq.QuadPart;
    uint64_t ticks = (uint64_t)now.QuadPart;
    return (ticks / f) * 1000000ull + ((ticks % f) * 1000000ull) / f;
}

extern "C" uint64_t host_now_us(void) { return log_time_us(); }

extern "C" void host_sleep_ms(unsigned ms) { Sleep(ms ? ms : 1); }

extern "C" void host_log_raw(const char* s) {
    if (!s) return;
    if (!g_save_root[0]) return;
    AcquireSRWLockExclusive(&g_log_lock);
    char path[1200];
    snprintf(path, sizeof path, "%s\\rpgmakerxp.log", g_save_root);
    FILE* f = fopen(path, "ab");
    if (f) {
        fwrite(s, 1, strlen(s), f);
        fflush(f);
        fclose(f);
    }
    ReleaseSRWLockExclusive(&g_log_lock);
}

extern "C" void host_log(const char* fmt, ...) {
    char b[2048];
    uint64_t t = log_time_us();
    int n = snprintf(b, sizeof b, "[%9.3f] ", (double)t / 1e6);
    if (n < 0) n = 0;
    if (n > (int)sizeof b - 2) n = (int)sizeof b - 2;
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(b + n, sizeof b - (size_t)n, fmt, ap);
    va_end(ap);
    if (m < 0) m = 0;
    size_t len = strlen(b);
    if (len > 0 && b[len - 1] == '\n') b[len - 1] = 0;
    if (!g_save_root[0]) return;
    AcquireSRWLockExclusive(&g_log_lock);
    char path[1200];
    snprintf(path, sizeof path, "%s\\rpgmakerxp.log", g_save_root);
    FILE* f = fopen(path, "ab");
    if (f) {
        fputs(b, f);
        fputc('\n', f);
        fflush(f);
        fclose(f);
    }
    ReleaseSRWLockExclusive(&g_log_lock);
}

static void log_reset_file(void) {
    if (!g_save_root[0]) return;
    char path[1200];
    snprintf(path, sizeof path, "%s\\rpgmakerxp.log", g_save_root);
    FILE* f = fopen(path, "wb");
    if (f) fclose(f);
}

/* ------------------------------------------------------------------ crash log */

static void log_module_for(const void* addr, char* out, size_t n) {
    HMODULE hm = NULL;
    char path[300];
    if (GetModuleHandleExA(6 /* FROM_ADDRESS | UNCHANGED_REFCOUNT */, (LPCSTR)addr, &hm) && hm &&
        GetModuleFileNameA(hm, path, sizeof path)) {
        const char* base = path;
        for (const char* p = path; *p; p++)
            if (*p == '\\' || *p == '/') base = p + 1;
        snprintf(out, n, "%s+0x%llx", base, (unsigned long long)((uintptr_t)addr - (uintptr_t)hm));
    } else {
        snprintf(out, n, "%p", addr);
    }
}

static void log_exception(EXCEPTION_POINTERS* ep, const char* tag) {
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) return;
    if (InterlockedCompareExchange(&g_inside_crash, 1, 0) != 0) return;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    CONTEXT* c = ep->ContextRecord;
    char mod[300];
    log_module_for((const void*)c->Rip, mod, sizeof mod);
    char b[1024];
    snprintf(b, sizeof b, "%s: code 0x%08lx rip=%p (%s) rsp=%p rbp=%p", tag, (unsigned long)code,
             (void*)c->Rip, mod, (void*)c->Rsp, (void*)c->Rbp);
    host_log_raw(b);
    host_log_raw("\n");
    snprintf(b, sizeof b, "  rax=%016llx rbx=%016llx rcx=%016llx rdx=%016llx rsi=%016llx rdi=%016llx",
             (unsigned long long)c->Rax, (unsigned long long)c->Rbx, (unsigned long long)c->Rcx,
             (unsigned long long)c->Rdx, (unsigned long long)c->Rsi, (unsigned long long)c->Rdi);
    host_log_raw(b);
    host_log_raw("\n");
    snprintf(b, sizeof b, "  r8=%016llx r9=%016llx r10=%016llx r11=%016llx r12=%016llx r13=%016llx r14=%016llx r15=%016llx",
             (unsigned long long)c->R8, (unsigned long long)c->R9, (unsigned long long)c->R10,
             (unsigned long long)c->R11, (unsigned long long)c->R12, (unsigned long long)c->R13,
             (unsigned long long)c->R14, (unsigned long long)c->R15);
    host_log_raw(b);
    host_log_raw("\n");
    const uint64_t* sp = (const uint64_t*)c->Rsp;
    if (sp && (uintptr_t)sp > 0x10000u) {
        for (int i = 0; i < 64; i++) {
            HMODULE hm = NULL;
            const void* a = (const void*)(uintptr_t)sp[i];
            if (GetModuleHandleExA(6, (LPCSTR)a, &hm) && hm) {
                log_module_for(a, mod, sizeof mod);
                snprintf(b, sizeof b, "  stack[%02d] %016llx -> %s\n", i, (unsigned long long)sp[i], mod);
                host_log_raw(b);
            }
        }
    }
    InterlockedExchange(&g_inside_crash, 0);
}

extern "C" void WINAPI AddVectoredExceptionHandler(unsigned long First, LONG(CALLBACK* Handler)(EXCEPTION_POINTERS*));

static LONG CALLBACK vectored_handler(EXCEPTION_POINTERS* ep) {
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    /* Skip debug prints, managed exceptions, and C++ exceptions that the runtime
       throws and handles itself during WinRT startup. Unhandled C++ exceptions
       still reach unhandled_filter and are logged as UNHANDLED. */
    if (code == 0x40010006u || code == 0x4001000au || code == 0x406d1388u ||
        code == 0xE0434352u || code == 0xE06D7363u)
        return EXCEPTION_CONTINUE_SEARCH;
    if (ep && ep->ExceptionRecord && ep->ContextRecord) {
        log_exception(ep, "CRASH");
        InterlockedExchange(&g_inside_crash, 1); /* unhandled filter must not duplicate it */
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static LONG WINAPI unhandled_filter(EXCEPTION_POINTERS* ep) {
    log_exception(ep, "UNHANDLED");
    return EXCEPTION_EXECUTE_HANDLER;
}

extern "C" void host_install_crash_handler(void) {
    static LONG installed = 0;
    if (InterlockedExchange(&installed, 1)) return;
    SetUnhandledExceptionFilter(unhandled_filter);
    AddVectoredExceptionHandler(1, vectored_handler);
}

/* ------------------------------------------------------------------ COM helpers */

static HRESULT Uwp_Factory(const WCHAR* className, REFIID iid, void** out) {
    HSTRING_HEADER header;
    HSTRING name;
    HRESULT hr = WindowsCreateStringReference(className, (UINT32)wcslen(className), &header, &name);
    if (FAILED(hr)) return hr;
    return RoGetActivationFactory(name, iid, out);
}

template <class T>
static void Uwp_Release(T*& p) {
    if (p) { p->Release(); p = NULL; }
}

template <class I>
class UwpInspectable : public I {
  public:
    UwpInspectable() : m_refs(1) {}
    virtual ~UwpInspectable() {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IInspectable) || iid == __uuidof(I)) {
            *out = static_cast<I*>(this);
            AddRef();
            return S_OK;
        }
        *out = NULL;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&m_refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG left = InterlockedDecrement(&m_refs);
        if (left == 0) delete this;
        return (ULONG)left;
    }
    HRESULT STDMETHODCALLTYPE GetIids(ULONG* count, IID** iids) override { *count = 0; *iids = NULL; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetRuntimeClassName(HSTRING* name) override { *name = NULL; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetTrustLevel(TrustLevel* level) override { *level = BaseTrust; return S_OK; }
  private:
    LONG m_refs;
};

template <class I>
class UwpDelegate : public I {
  public:
    UwpDelegate() : m_refs(1) {}
    virtual ~UwpDelegate() {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IAgileObject) || iid == __uuidof(I)) {
            *out = static_cast<I*>(this);
            AddRef();
            return S_OK;
        }
        *out = NULL;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&m_refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG left = InterlockedDecrement(&m_refs);
        if (left == 0) delete this;
        return (ULONG)left;
    }
  private:
    LONG m_refs;
};

/* ------------------------------------------------------------------ paths and game scan */

static ICoreWindow* g_window = NULL;
static EGLDisplay g_egl_display = EGL_NO_DISPLAY;
static EGLSurface g_egl_surface = EGL_NO_SURFACE;
static EGLContext g_egl_context = EGL_NO_CONTEXT;
static EGLConfig g_egl_config = NULL;
static int g_egl_es3 = 0;
static uint64_t g_last_swap_us = 0;

static int dir_exists(const char* p) {
    if (!p || !*p) return 0;
    DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static void ensure_dir(const char* p) {
    if (!p || !*p || dir_exists(p)) return;
    CreateDirectoryA(p, NULL);
}

static void strip_exe_name(char* path) {
    char* s = strrchr(path, '\\');
    if (!s) s = strrchr(path, '/');
    if (s) *s = 0;
}

static int file_exists(const char* dir, const char* name) {
    char p[1300];
    snprintf(p, sizeof p, "%s\\%s", dir, name);
    DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

extern "C" int host_game_valid(const char* dir) {
    if (!dir || !*dir) return 0;
    return file_exists(dir, "Game.ini") && file_exists(dir, "Data\\Scripts.rxdata");
}

static int try_game_root(const char* dir) {
    if (!host_game_valid(dir)) return 0;
    snprintf(g_game_root, sizeof g_game_root, "%s", dir);
    host_log("game files found: %s", g_game_root);
    return 1;
}

static int scan_drive(const char* root) {
    static const char* common[] = {
        "", "Game", "Pokemon", "pokemon", "Pokemon Eternal Emerald", "Pokemon Eternal Emerald Complete",
        "RPGMakerXP", "RPG Maker XP", "RPG Maker XP UWP", "Games", "Games\\Game", "Games\\Pokemon",
        "Games\\RPG Maker XP", "Games\\RPGMakerXP"
    };
    char cand[700];
    for (int i = 0; i < (int)(sizeof common / sizeof common[0]); i++) {
        if (common[i][0]) snprintf(cand, sizeof cand, "%s%s", root, common[i]);
        else snprintf(cand, sizeof cand, "%s", root);
        if (try_game_root(cand)) return 1;
    }
    enum { MAXQ = 96 };
    static char queue[MAXQ][700];
    static int depth[MAXQ];
    int head = 0, tail = 0;
    snprintf(queue[tail], sizeof queue[tail], "%s", root);
    depth[tail++] = 0;
    while (head < tail) {
        char dir[700];
        snprintf(dir, sizeof dir, "%s", queue[head]);
        int d = depth[head];
        if (d > 0 && try_game_root(dir)) return 1;
        if (d < 2) {
            size_t L = strlen(dir);
            int slash = L > 0 && (dir[L - 1] == '\\' || dir[L - 1] == '/');
            char pat[740];
            snprintf(pat, sizeof pat, "%s%s*", dir, slash ? "" : "\\");
            WIN32_FIND_DATAA fd;
            HANDLE h = FindFirstFileA(pat, &fd);
            if (h != INVALID_HANDLE_VALUE) {
                do {
                    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
                    const char* n = fd.cFileName;
                    if (!strcmp(n, ".") || !strcmp(n, "..")) continue;
                    if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
                    if (!_stricmp(n, "System Volume Information") || !_stricmp(n, "$RECYCLE.BIN") ||
                        !_stricmp(n, "Windows") || !_stricmp(n, "Program Files") ||
                        !_stricmp(n, "Program Files (x86)") || !_stricmp(n, "Config.Msi") ||
                        !_stricmp(n, "Recovery") || !_stricmp(n, "$WinREAgent") ||
                        !_stricmp(n, "XboxGames") || !_stricmp(n, "Applications"))
                        continue;
                    if (tail < MAXQ) {
                        snprintf(queue[tail], sizeof queue[tail], "%s%s%s", dir, slash ? "" : "\\", n);
                        depth[tail++] = d + 1;
                    }
                } while (FindNextFileA(h, &fd));
                FindClose(h);
            }
        }
        head++;
    }
    return 0;
}

extern "C" int host_find_game(void) {
    char cand[1300];
    const char* local_names[] = {
        "Game", "Games\\Game", "Pokemon", "Pokemon Eternal Emerald", "Pokemon Eternal Emerald Complete", "RPGMakerXP"
    };
    for (int i = 0; i < (int)(sizeof local_names / sizeof local_names[0]); i++) {
        snprintf(cand, sizeof cand, "%s\\%s", g_save_root, local_names[i]);
        if (try_game_root(cand)) return 1;
    }

    const char* exe_names[] = { "Game", "Games\\Game", "Pokemon", "RPGMakerXP" };
    for (int i = 0; i < (int)(sizeof exe_names / sizeof exe_names[0]); i++) {
        snprintf(cand, sizeof cand, "%s\\%s", g_exe_dir, exe_names[i]);
        if (try_game_root(cand)) return 1;
    }
    if (try_game_root(g_exe_dir)) return 1;

    static int logged_drives = 0;
    DWORD mask = GetLogicalDrives();
    if (!logged_drives) {
        char list[128] = "";
        size_t used = 0;
        for (char L = 'C'; L <= 'Z'; L++) {
            if (mask & (1u << (L - 'A'))) {
                if (used + 5 < sizeof list)
                    used += (size_t)snprintf(list + used, sizeof list - used, "%s%c:", used ? " " : "", L);
            }
        }
        host_log("drives present:%s; scanning D:..Z: for game data", used ? list : " (none)");
        logged_drives = 1;
    }
    for (char L = 'D'; L <= 'Z'; L++) {
        if (L == 'Q') continue; /* package VFS drive */
        if (!(mask & (1u << (L - 'A')))) continue;
        char root[8];
        snprintf(root, sizeof root, "%c:\\", L);
        UINT dt = GetDriveTypeA(root);
        if (dt == DRIVE_UNKNOWN || dt == DRIVE_NO_ROOT_DIR || dt == DRIVE_CDROM) continue;
        if (scan_drive(root)) return 1;
    }

    snprintf(g_game_root, sizeof g_game_root, "%s\\Game", g_save_root);
    return 0;
}

extern "C" int host_platform_init(void) {
    if (g_platform_inited) return 0;
    g_platform_inited = 1;

    _set_fmode(_O_BINARY);
    g_exe_dir[0] = 0;
    GetModuleFileNameA(NULL, g_exe_dir, sizeof g_exe_dir - 1);
    strip_exe_name(g_exe_dir);

    WS::IApplicationDataStatics* statics = NULL;
    WS::IApplicationData* data = NULL;
    WS::IStorageFolder* folder = NULL;
    WS::IStorageItem* item = NULL;
    HSTRING path = NULL;
    if (SUCCEEDED(Uwp_Factory(RuntimeClass_Windows_Storage_ApplicationData,
                              __uuidof(WS::IApplicationDataStatics), (void**)&statics)) && statics &&
        SUCCEEDED(statics->get_Current(&data)) && data && SUCCEEDED(data->get_LocalFolder(&folder)) &&
        folder && SUCCEEDED(folder->QueryInterface(__uuidof(WS::IStorageItem), (void**)&item)) && item &&
        SUCCEEDED(item->get_Path(&path)) && path) {
        BOOL lossy = FALSE;
        int n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, WindowsGetStringRawBuffer(path, NULL), -1,
                                    g_save_root, (int)sizeof(g_save_root) - 1, NULL, &lossy);
        if (n <= 1 || lossy) g_save_root[0] = 0;
    }
    if (path) WindowsDeleteString(path);
    Uwp_Release(item);
    Uwp_Release(folder);
    Uwp_Release(data);
    Uwp_Release(statics);
    if (!g_save_root[0]) snprintf(g_save_root, sizeof g_save_root, "%s\\LocalState", g_exe_dir);

    log_reset_file();
    host_install_crash_handler();
    host_log("RPG Maker XP UWP host starting");
    host_log("LocalState=%s", g_save_root);
    host_log("exe dir=%s", g_exe_dir);

    char d[1300];
    snprintf(d, sizeof d, "%s\\Game", g_save_root); ensure_dir(d);
    snprintf(d, sizeof d, "%s\\Save", g_save_root); ensure_dir(d);
    snprintf(d, sizeof d, "%s\\System", g_save_root); ensure_dir(d);
    snprintf(g_game_root, sizeof g_game_root, "%s\\Game", g_save_root);
    return 0;
}

/* ------------------------------------------------------------------ ANGLE EGL */

extern "C" void* host_corewindow(void) { return (void*)g_window; }
extern "C" void* host_egl_display(void) { return (void*)g_egl_display; }
extern "C" void* host_egl_surface(void) { return (void*)g_egl_surface; }
extern "C" void* host_egl_context(void) { return (void*)g_egl_context; }
extern "C" int host_egl_is_es3(void) { return g_egl_es3; }

extern "C" int host_gl_bootstrap(void) {
    if (g_egl_surface != EGL_NO_SURFACE && g_egl_context != EGL_NO_CONTEXT) return 0;
    host_log("EGL bootstrap begin");
    if (!g_window) { host_log("EGL bootstrap: no CoreWindow"); return -1; }

    g_egl_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (g_egl_display == EGL_NO_DISPLAY) { host_log("eglGetDisplay failed"); return -1; }
    EGLint major = 0, minor = 0;
    if (!eglInitialize(g_egl_display, &major, &minor)) {
        host_log("eglInitialize failed: 0x%x", eglGetError());
        g_egl_display = EGL_NO_DISPLAY;
        return -1;
    }
    host_log("EGL %d.%d vendor=%s version=%s", major, minor,
             eglQueryString(g_egl_display, EGL_VENDOR) ? eglQueryString(g_egl_display, EGL_VENDOR) : "?",
             eglQueryString(g_egl_display, EGL_VERSION) ? eglQueryString(g_egl_display, EGL_VERSION) : "?");
    eglBindAPI(EGL_OPENGL_ES_API);

    static const EGLint cfg_es2[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 16, EGL_STENCIL_SIZE, 0,
        EGL_NONE
    };
    static const EGLint cfg_es3[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 16, EGL_STENCIL_SIZE, 0,
        EGL_NONE
    };
    EGLint n = 0;
    int es3 = 0;
    if (!eglChooseConfig(g_egl_display, cfg_es2, &g_egl_config, 1, &n) || n < 1) {
        host_log("ES2 EGL config unavailable (0x%x); trying ES3 config", eglGetError());
        if (!eglChooseConfig(g_egl_display, cfg_es3, &g_egl_config, 1, &n) || n < 1) {
            host_log("eglChooseConfig failed: 0x%x", eglGetError());
            return -1;
        }
        es3 = 1;
    }
    EGLNativeWindowType win = (EGLNativeWindowType)g_window;
    g_egl_surface = eglCreateWindowSurface(g_egl_display, g_egl_config, win, NULL);
    if (g_egl_surface == EGL_NO_SURFACE) {
        host_log("eglCreateWindowSurface failed: 0x%x", eglGetError());
        return -1;
    }
    EGLint ctx2[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLint ctx3[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    g_egl_context = eglCreateContext(g_egl_display, g_egl_config, EGL_NO_CONTEXT, es3 ? ctx3 : ctx2);
    if (g_egl_context == EGL_NO_CONTEXT) {
        host_log("ES%d eglCreateContext failed: 0x%x; trying ES3", es3 ? 3 : 2, eglGetError());
        g_egl_context = eglCreateContext(g_egl_display, g_egl_config, EGL_NO_CONTEXT, ctx3);
        es3 = 1;
    }
    if (g_egl_context == EGL_NO_CONTEXT) {
        host_log("eglCreateContext failed: 0x%x", eglGetError());
        return -1;
    }
    g_egl_es3 = es3;
    EGLint w = 0, h = 0;
    eglQuerySurface(g_egl_display, g_egl_surface, EGL_WIDTH, &w);
    eglQuerySurface(g_egl_display, g_egl_surface, EGL_HEIGHT, &h);
    host_log("EGL surface %dx%d created (%s)", w, h, es3 ? "ES3 context" : "ES2 context");
    return 0;
}

extern "C" int host_gl_make_current(void) {
    if (g_egl_display == EGL_NO_DISPLAY || g_egl_surface == EGL_NO_SURFACE || g_egl_context == EGL_NO_CONTEXT)
        return -1;
    if (!eglMakeCurrent(g_egl_display, g_egl_surface, g_egl_surface, g_egl_context)) {
        host_log("eglMakeCurrent failed: 0x%x", eglGetError());
        return -1;
    }
    eglSwapInterval(g_egl_display, 1);
    return 0;
}

extern "C" int host_gl_swap(void) {
    if (g_egl_display == EGL_NO_DISPLAY || g_egl_surface == EGL_NO_SURFACE) return -1;
    uint64_t t0 = log_time_us();
    int r = eglSwapBuffers(g_egl_display, g_egl_surface) ? 0 : -1;
    uint64_t t1 = log_time_us();
    g_last_swap_us = t1 > t0 ? t1 - t0 : 0;
    return r;
}

extern "C" uint64_t host_gl_swap_last_us(void) { return g_last_swap_us; }

/* ------------------------------------------------------------------ gamepad */

static SRWLOCK g_pad_lock = SRWLOCK_INIT;
static WGI::IGamepadStatics* g_pad_statics = NULL;
static int g_pad_watch_tried = 0;

class OnGamepadAdded : public UwpDelegate<__FIEventHandler_1_Windows__CGaming__CInput__CGamepad> {
  public:
    HRESULT STDMETHODCALLTYPE Invoke(IInspectable*, WGI::IGamepad*) override { return S_OK; }
};

static void pad_watch_locked(void) {
    if (g_pad_watch_tried) return;
    g_pad_watch_tried = 1;
    if (FAILED(Uwp_Factory(RuntimeClass_Windows_Gaming_Input_Gamepad,
                           __uuidof(WGI::IGamepadStatics), (void**)&g_pad_statics)) || !g_pad_statics) {
        host_log("Gamepad statics unavailable");
        g_pad_statics = NULL;
        return;
    }
    EventRegistrationToken token;
    OnGamepadAdded* added = new OnGamepadAdded();
    g_pad_statics->add_GamepadAdded(added, &token);
    added->Release();
    host_log("Gamepad statics ready");
}

static int32_t pad_unit(double v) {
    if (v > 1.0) v = 1.0;
    if (v < -1.0) v = -1.0;
    double s = v * 32767.0;
    if (s > 32767.0) s = 32767.0;
    if (s < -32768.0) s = -32768.0;
    return (int32_t)(s >= 0 ? s + 0.5 : s - 0.5);
}

static WGI::IGamepad* g_cached_pad = NULL;
static uint64_t g_pad_next_enum_us = 0;
static unsigned int g_pad_last_count = 0xffffffffu;
static HRESULT g_pad_last_read_hr = S_OK;

extern "C" int host_pad_poll(uint32_t* buttons, int32_t* lx, int32_t* ly, int32_t* rx, int32_t* ry) {
    if (buttons) *buttons = 0;
    if (lx) *lx = 0;
    if (ly) *ly = 0;
    if (rx) *rx = 0;
    if (ry) *ry = 0;
    WGI::IGamepadStatics* st = g_pad_statics;
    if (!st) {
        AcquireSRWLockExclusive(&g_pad_lock);
        pad_watch_locked();
        st = g_pad_statics;
        ReleaseSRWLockExclusive(&g_pad_lock);
    }
    if (!st) return 0;

    /* Re-enumerate at most once per second (or when the pad is lost). Reusing
       the Gamepad object avoids allocating a vector and COM calls every frame. */
    uint64_t now = log_time_us();
    if (!g_cached_pad || now >= g_pad_next_enum_us) {
        if (g_cached_pad) { g_cached_pad->Release(); g_cached_pad = NULL; }
        __FIVectorView_1_Windows__CGaming__CInput__CGamepad* list = NULL;
        unsigned int count = 0;
        HRESULT list_hr = st->get_Gamepads(&list);
        if (FAILED(list_hr) || !list) {
            if (g_pad_last_count != 0xfffffffeu) {
                host_log("pad: get_Gamepads failed hr=0x%08lx", (unsigned long)list_hr);
                g_pad_last_count = 0xfffffffeu;
            }
        } else {
            HRESULT size_hr = list->get_Size(&count);
            if (FAILED(size_hr) || count == 0) {
                if (g_pad_last_count != 0u) {
                    host_log("pad: gamepads=%u size_hr=0x%08lx", count, (unsigned long)size_hr);
                    g_pad_last_count = 0u;
                }
            } else {
                if (count != g_pad_last_count) { host_log("pad: gamepads=%u", count); g_pad_last_count = count; }
                WGI::IGamepad* pad = NULL;
                if (SUCCEEDED(list->GetAt(0, &pad)) && pad) g_cached_pad = pad;
            }
            list->Release();
        }
        g_pad_next_enum_us = now + 1000000ull;
    }
    if (!g_cached_pad) return 0;

    WGI::GamepadReading r;
    memset(&r, 0, sizeof r);
    HRESULT hr = g_cached_pad->GetCurrentReading(&r);
    if (FAILED(hr) != FAILED(g_pad_last_read_hr)) {
        host_log("pad: GetCurrentReading hr=0x%08lx", (unsigned long)hr);
        g_pad_last_read_hr = hr;
    }
    if (FAILED(hr)) {
        g_cached_pad->Release();
        g_cached_pad = NULL;
        g_pad_next_enum_us = 0;
        return 0;
    }

    uint32_t wb = (uint32_t)r.Buttons;
    uint32_t b = 0;
    if (wb & 0x0004u) b |= HOST_PAD_A;
    if (wb & 0x0008u) b |= HOST_PAD_B;
    if (wb & 0x0010u) b |= HOST_PAD_X;
    if (wb & 0x0020u) b |= HOST_PAD_Y;
    if (wb & 0x0040u) b |= HOST_PAD_UP;
    if (wb & 0x0080u) b |= HOST_PAD_DOWN;
    if (wb & 0x0100u) b |= HOST_PAD_LEFT;
    if (wb & 0x0200u) b |= HOST_PAD_RIGHT;
    if (wb & 0x0400u) b |= HOST_PAD_LB;
    if (wb & 0x0800u) b |= HOST_PAD_RB;
    if (wb & 0x1000u) b |= HOST_PAD_LS;
    if (wb & 0x2000u) b |= HOST_PAD_RS;
    if (wb & 0x0001u) b |= HOST_PAD_START; /* Menu */
    if (wb & 0x0002u) b |= HOST_PAD_BACK;  /* View */
    if (r.LeftTrigger > 0.35) b |= HOST_PAD_LT;
    if (r.RightTrigger > 0.35) b |= HOST_PAD_RT;

    if (buttons) *buttons = b;
    if (lx) *lx = pad_unit(r.LeftThumbstickX);
    if (ly) *ly = pad_unit(r.LeftThumbstickY);
    if (rx) *rx = pad_unit(r.RightThumbstickX);
    if (ry) *ry = pad_unit(r.RightThumbstickY);
    return 1;
}

/* ------------------------------------------------------------------ keyboard */

struct KeyMap {
    int vk;
    unsigned retrok;
};

static const KeyMap g_keys[] = {
    { 37, 276 }, /* Left */
    { 38, 273 }, /* Up */
    { 39, 275 }, /* Right */
    { 40, 274 }, /* Down */
    { 13, 13 },  /* Enter */
    { 27, 27 },  /* Escape */
    { 32, 32 },  /* Space */
    { 8, 8 },    /* Backspace */
    { 9, 9 },    /* Tab */
    { 65, 'a' }, { 66, 'b' }, { 67, 'c' }, { 68, 'd' }, { 69, 'e' }, { 70, 'f' }, { 71, 'g' },
    { 72, 'h' }, { 73, 'i' }, { 74, 'j' }, { 75, 'k' }, { 76, 'l' }, { 77, 'm' }, { 78, 'n' },
    { 79, 'o' }, { 80, 'p' }, { 81, 'q' }, { 82, 'r' }, { 83, 's' }, { 84, 't' }, { 85, 'u' },
    { 86, 'v' }, { 87, 'w' }, { 88, 'x' }, { 89, 'y' }, { 90, 'z' },
    { 48, '0' }, { 49, '1' }, { 50, '2' }, { 51, '3' }, { 52, '4' }, { 53, '5' }, { 54, '6' },
    { 55, '7' }, { 56, '8' }, { 57, '9' },
    { 160, 304 }, /* LShift */
    { 161, 303 }, /* RShift */
    { 162, 306 }, /* LCtrl */
    { 163, 305 }, /* RCtrl */
    { 164, 308 }, /* LAlt */
    { 165, 307 }, /* RAlt */
    { 112, 282 }, /* F1 */
    { 113, 283 }, { 114, 284 }, { 115, 285 }, { 116, 286 }, { 117, 287 },
    { 118, 288 }, { 119, 289 }, { 120, 290 }, { 121, 291 }, { 122, 292 },
    { 123, 293 }  /* F12 */
};

static host_key_callback_t g_key_cb = NULL;
static unsigned char g_key_prev[sizeof g_keys / sizeof g_keys[0]];
static uint64_t g_key_last_poll_us = 0;

extern "C" void host_set_key_callback(host_key_callback_t cb) {
    g_key_cb = cb;
    g_key_last_poll_us = 0;
    memset(g_key_prev, 0, sizeof g_key_prev);
}

extern "C" void host_poll_keyboard(void) {
    if (!g_window || !g_key_cb) return;
    /* Keyboard input is an optional fallback. Poll at 20 Hz instead of issuing
       ~70 CoreWindow COM calls on every 60 Hz frame. */
    uint64_t now = log_time_us();
    if (g_key_last_poll_us && now >= g_key_last_poll_us && now - g_key_last_poll_us < 50000ull) return;
    g_key_last_poll_us = now;
    for (unsigned i = 0; i < (unsigned)(sizeof g_keys / sizeof g_keys[0]); i++) {
        CoreVirtualKeyStates st = CoreVirtualKeyStates_None;
        HRESULT hr = g_window->GetKeyState((WSY::VirtualKey)g_keys[i].vk, &st);
        int down = SUCCEEDED(hr) && (st & CoreVirtualKeyStates_Down) ? 1 : 0;
        if (down != g_key_prev[i]) {
            g_key_prev[i] = (unsigned char)down;
            g_key_cb(down, g_keys[i].retrok, 0, 0);
        }
    }
}

/* ------------------------------------------------------------------ BackRequested */

struct ISysNavRaw;
struct ISysNavStaticsRaw : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(ISysNavRaw** mgr) = 0;
};
struct IBackRequestedArgsRaw : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Handled(unsigned char* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Handled(unsigned char value) = 0;
};
struct IBackHandlerRaw : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable* sender, IBackRequestedArgsRaw* args) = 0;
};
struct ISysNavRaw : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE add_BackRequested(IBackHandlerRaw* handler, EventRegistrationToken* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_BackRequested(EventRegistrationToken token) = 0;
};

class OnBackRequested : public IBackHandlerRaw {
  public:
    OnBackRequested() : m_refs(1) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        (void)iid;
        if (!out) return E_POINTER;
        *out = static_cast<IBackHandlerRaw*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&m_refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG left = InterlockedDecrement(&m_refs);
        if (left == 0) delete this;
        return (ULONG)left;
    }
    HRESULT STDMETHODCALLTYPE Invoke(IInspectable*, IBackRequestedArgsRaw* args) override {
        if (args) args->put_Handled(1);
        return S_OK;
    }
  private:
    LONG m_refs;
};

static void install_back_handler(void) {
    static const GUID iid_nav_statics = {0xdc52b5ce, 0xbee0, 0x4305, {0x8c, 0x54, 0x68, 0x22, 0x8e, 0xd6, 0x83, 0xb5}};
    void* factory = NULL;
    HRESULT hr = Uwp_Factory(L"Windows.UI.Core.SystemNavigationManager", iid_nav_statics, &factory);
    if (FAILED(hr) || !factory) {
        host_log("SystemNavigationManager unavailable (0x%08lx)", (unsigned long)hr);
        return;
    }
    ISysNavStaticsRaw* statics = (ISysNavStaticsRaw*)factory;
    ISysNavRaw* mgr = NULL;
    hr = statics->GetForCurrentView(&mgr);
    statics->Release();
    if (FAILED(hr) || !mgr) {
        host_log("SystemNavigationManager GetForCurrentView failed (0x%08lx)", (unsigned long)hr);
        return;
    }
    OnBackRequested* handler = new OnBackRequested();
    EventRegistrationToken tok = {};
    hr = mgr->add_BackRequested(handler, &tok);
    mgr->Release();
    if (SUCCEEDED(hr)) host_log("BackRequested handler installed (B stays in the game)");
    else host_log("add_BackRequested failed (0x%08lx)", (unsigned long)hr);
    handler->Release();
}

/* ------------------------------------------------------------------ app lifetime */

extern "C" int host_should_exit(void) { return g_exit_flag != 0; }
extern "C" void host_request_exit(void) { InterlockedExchange(&g_exit_flag, 1); }

static ICoreApplication* g_core_app = NULL;

extern "C" void host_exit_app(void) {
    InterlockedExchange(&g_exit_flag, 1);
    ICoreApplicationExit* ex = NULL;
    if (g_core_app && SUCCEEDED(g_core_app->QueryInterface(__uuidof(ICoreApplicationExit), (void**)&ex)) && ex) {
        ex->Exit();
        ex->Release();
        return;
    }
    /* Fallback for hosts where ICoreApplicationExit is unavailable. */
    Sleep(80);
    ExitProcess(0);
}

static DWORD WINAPI host_thread_proc(LPVOID) {
    host_log("host thread started (16 MB stack)");
    int r = host_main();
    host_log("host thread ended (%d)", r);
    InterlockedExchange(&g_host_done, 1);
    return 0;
}

class OnViewActivated
    : public UwpDelegate<__FITypedEventHandler_2_Windows__CApplicationModel__CCore__CCoreApplicationView_Windows__CApplicationModel__CActivation__CIActivatedEventArgs> {
  public:
    HRESULT STDMETHODCALLTYPE Invoke(ICoreApplicationView* view, AA::IActivatedEventArgs* args) override {
        (void)args;
        ICoreWindow* window = NULL;
        if (view && SUCCEEDED(view->get_CoreWindow(&window)) && window) {
            window->Activate();
            if (!g_window) {
                g_window = window;
                g_window->AddRef();
            }
            window->Release();
        }
        host_log("view activated");
        return S_OK;
    }
};

class OnWindowClosed
    : public UwpDelegate<__FITypedEventHandler_2_Windows__CUI__CCore__CCoreWindow_Windows__CUI__CCore__CCoreWindowEventArgs> {
  public:
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWindow*, ICoreWindowEventArgs*) override {
        host_log("window closed");
        host_request_exit();
        return S_OK;
    }
};

class OnSuspending : public UwpDelegate<__FIEventHandler_1_Windows__CApplicationModel__CSuspendingEventArgs> {
  public:
    HRESULT STDMETHODCALLTYPE Invoke(IInspectable*, AM::ISuspendingEventArgs* args) override {
        AM::ISuspendingOperation* operation = NULL;
        AM::ISuspendingDeferral* deferral = NULL;
        if (args && SUCCEEDED(args->get_SuspendingOperation(&operation)) && operation)
            operation->GetDeferral(&deferral);
        host_log("suspending");
        fflush(NULL);
        if (deferral) deferral->Complete();
        Uwp_Release(deferral);
        Uwp_Release(operation);
        return S_OK;
    }
};

class OnResuming : public UwpDelegate<__FIEventHandler_1_IInspectable> {
  public:
    HRESULT STDMETHODCALLTYPE Invoke(IInspectable*, IInspectable*) override {
        host_log("resuming");
        return S_OK;
    }
};

class View : public UwpInspectable<IFrameworkView> {
  public:
    HRESULT STDMETHODCALLTYPE Initialize(ICoreApplicationView* view) override {
        host_log("View::Initialize");
        EventRegistrationToken token;
        OnViewActivated* activated = new OnViewActivated();
        view->add_Activated(activated, &token);
        activated->Release();

        if (g_core_app) {
            OnSuspending* susp = new OnSuspending();
            g_core_app->add_Suspending(susp, &token);
            susp->Release();
            OnResuming* res = new OnResuming();
            g_core_app->add_Resuming(res, &token);
            res->Release();
        }

        AcquireSRWLockExclusive(&g_pad_lock);
        pad_watch_locked();
        ReleaseSRWLockExclusive(&g_pad_lock);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetWindow(ICoreWindow* window) override {
        host_log("View::SetWindow");
        if (window && !g_window) {
            g_window = window;
            g_window->AddRef();
            EventRegistrationToken tok = {};
            OnWindowClosed* closed = new OnWindowClosed();
            HRESULT hr = g_window->add_Closed(closed, &tok);
            closed->Release();
            if (SUCCEEDED(hr)) host_log("CoreWindow Closed handler installed");
            else host_log("add_Closed failed (0x%08lx)", (unsigned long)hr);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Load(HSTRING) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Run() override {
        host_log("View::Run enter");
        host_platform_init();
        if (!g_window) host_log("warning: no CoreWindow before Run");
        if (host_gl_bootstrap() != 0) host_log("warning: EGL bootstrap failed; host thread will report it");
        install_back_handler();

        g_host_tid = GetCurrentThreadId();
        HANDLE hth = CreateThread(NULL, 16u * 1024u * 1024u, host_thread_proc, NULL, 0, NULL);
        if (!hth) {
            host_log("CreateThread failed (%lu)", (unsigned long)GetLastError());
            return E_FAIL;
        }

        ICoreDispatcher* disp = NULL;
        if (g_window && SUCCEEDED(g_window->get_Dispatcher(&disp)) && disp) {
            for (;;) {
                HRESULT hr = disp->ProcessEvents(CoreProcessEventsOption_ProcessUntilQuit);
                if (FAILED(hr)) {
                    host_log("ProcessEvents returned 0x%08lx", (unsigned long)hr);
                    break;
                }
                if (g_exit_flag || g_host_done) break;
            }
            disp->Release();
        } else {
            host_log("no CoreWindow dispatcher; waiting for host thread");
            for (int i = 0; i < 600 && !g_host_done && !g_exit_flag; i++) Sleep(50);
        }

        DWORD w = WaitForSingleObject(hth, 1500);
        if (w != WAIT_OBJECT_0) host_log("host thread did not stop within 1.5 s");
        CloseHandle(hth);
        host_log("View::Run exit");
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Uninitialize() override {
        host_log("view uninitialized");
        if (g_window) { g_window->Release(); g_window = NULL; }
        return S_OK;
    }
};

class ViewSource : public UwpInspectable<IFrameworkViewSource> {
  public:
    HRESULT STDMETHODCALLTYPE CreateView(IFrameworkView** view) override {
        *view = new View();
        return S_OK;
    }
};

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) return 1;
    host_platform_init();
    ICoreApplication* app = NULL;
    HRESULT hr = Uwp_Factory(RuntimeClass_Windows_ApplicationModel_Core_CoreApplication,
                             __uuidof(ICoreApplication), (void**)&app);
    if (SUCCEEDED(hr) && app) {
        g_core_app = app;
        g_core_app->AddRef();
        ViewSource* source = new ViewSource();
        hr = app->Run(source);
        source->Release();
        Uwp_Release(g_core_app);
    } else {
        host_log("CoreApplication factory failed (0x%08lx)", (unsigned long)hr);
    }
    Uwp_Release(app);
    RoUninitialize();
    return SUCCEEDED(hr) ? 0 : 1;
}
