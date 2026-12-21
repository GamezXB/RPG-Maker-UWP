/* libretro frontend and game loop for RPG Maker XP UWP.
   Loads cores\mkxp-z_libretro.dll from the app package, feeds it Game.ini from
   LocalState\Game (or install folder / USB), and drives video, audio and input. */
#include <windows.h>
#include <EGL/egl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "libretro.h"

#ifndef RETRO_HW_FRAME_BUFFER_VALID
#define RETRO_HW_FRAME_BUFFER_VALID ((void*)(intptr_t)-1)
#endif
#ifndef RETRO_DEVICE_INDEX_ANALOG_LEFT
#define RETRO_DEVICE_INDEX_ANALOG_LEFT 0
#define RETRO_DEVICE_INDEX_ANALOG_RIGHT 1
#endif
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002u
#endif

/* ------------------------------------------------------------------ core API */

extern "C" int host_vfs_install(struct retro_vfs_interface_info* info);

typedef void (*fn_set_environment)(retro_environment_t);
typedef void (*fn_set_video_refresh)(retro_video_refresh_t);
typedef void (*fn_set_audio_sample)(retro_audio_sample_t);
typedef void (*fn_set_audio_sample_batch)(retro_audio_sample_batch_t);
typedef void (*fn_set_input_poll)(retro_input_poll_t);
typedef void (*fn_set_input_state)(retro_input_state_t);
typedef void (*fn_void)(void);
typedef unsigned (*fn_api_version)(void);
typedef void (*fn_get_system_info)(struct retro_system_info*);
typedef void (*fn_get_system_av_info)(struct retro_system_av_info*);
typedef void (*fn_set_controller_port_device)(unsigned, unsigned);
typedef bool (*fn_load_game)(const struct retro_game_info*);
typedef unsigned (*fn_get_region)(void);
typedef void* (*fn_get_memory_data)(unsigned);
typedef size_t (*fn_get_memory_size)(unsigned);

struct CoreApi {
    HMODULE mod;
    fn_set_environment set_environment;
    fn_set_video_refresh set_video_refresh;
    fn_set_audio_sample set_audio_sample;
    fn_set_audio_sample_batch set_audio_sample_batch;
    fn_set_input_poll set_input_poll;
    fn_set_input_state set_input_state;
    fn_void init;
    fn_void deinit;
    fn_api_version api_version;
    fn_get_system_info get_system_info;
    fn_get_system_av_info get_system_av_info;
    fn_set_controller_port_device set_controller_port_device;
    fn_void reset;
    fn_void run;
    fn_load_game load_game;
    fn_void unload_game;
    fn_get_region get_region;
    fn_get_memory_data get_memory_data;
    fn_get_memory_size get_memory_size;
};

/* ------------------------------------------------------------------ frontend state */

static char g_system_dir[1300];
static char g_save_dir[1300];
static char g_last_error[1024];

static struct retro_system_av_info g_av_info;
static enum retro_pixel_format g_pixel_format = RETRO_PIXEL_FORMAT_XRGB8888;

static retro_keyboard_event_t g_core_key_cb = NULL;
static struct retro_hw_render_callback g_hw;
static int g_hw_accepted = 0;
static int g_hw_rejected_logged = 0;

static int g_pending_fbo_w = 0, g_pending_fbo_h = 0;
static int g_fbo_logged_w = 0, g_fbo_logged_h = 0;

static int g_last_frame_w = 0, g_last_frame_h = 0;
static int g_have_frame = 0;
static int g_last_is_hw = 0;
static int g_core_shutdown = 0;

static volatile LONG g_joypad_mask = 0;
static int32_t g_axis_lx = 0, g_axis_ly = 0, g_axis_rx = 0, g_axis_ry = 0;

/* Watchdog state: the watchdog thread logs the main-loop phase when the loop
   stalls for more than 3 s, so a stuck console log shows whether retro_run,
   present or pacing is blocked. All fields are accessed with interlocked
   helpers because the watchdog runs on its own thread. */
static volatile LONG g_phase = 0; /* 0 idle, 1 retro_run, 2 present, 3 pacing */
static volatile LONG64 g_phase_start_us = 0;
static volatile LONG g_watchdog_on = 0;
static volatile LONG g_frames_total = 0;
static volatile LONG g_rendered_total = 0; /* new frames from the core, not duplicates */
static volatile LONG g_pad_polls = 0;
static volatile LONG g_pad_inpoll = 0;
static volatile LONG g_pad_ok = -1;
static volatile LONG64 g_pad_last_poll_us = 0;
static int g_slow_run_logs = 0;
static int g_slow_present_logs = 0;

static LONG atomic_read_long(volatile LONG* p) { return InterlockedCompareExchange(p, 0, 0); }
static LONG64 atomic_read_long64(volatile LONG64* p) { return InterlockedCompareExchange64(p, 0, 0); }
static void atomic_write_long(volatile LONG* p, LONG v) { InterlockedExchange(p, v); }
static void atomic_write_long64(volatile LONG64* p, LONG64 v) { InterlockedExchange64(p, v); }

static int g_core_log_count = 0;
static int g_show_fps = 1;
static int g_prev_start_phys = 0;

#define MAX_OPTIONS 700
struct OptionEntry {
    char key[96];
    char value[160];
};

struct CoreOptionsIntlLayout {
    struct retro_core_options_v2* us;
    struct retro_core_options_v2* local;
};
static OptionEntry g_options[MAX_OPTIONS];
static int g_option_count = 0;

/* ------------------------------------------------------------------ helpers */

static void set_error(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last_error, sizeof g_last_error, fmt, ap);
    va_end(ap);
    host_log("ERROR: %s", g_last_error);
}

static int clamp_dim(int v) {
    if (v < 16) return 16;
    if (v > 4096) return 4096;
    return v;
}

static int same_str(const char* a, const char* b) {
    return a && b && strcmp(a, b) == 0;
}

/* ------------------------------------------------------------------ core options */

#define MAX_OVERRIDES 64
struct OptionOverride {
    char key[96];
    char value[160];
};
static OptionOverride g_overrides[MAX_OVERRIDES];
static int g_override_count = 0;
static int g_overrides_loaded = 0;

/* Built-in Xbox mapping, used when core_options.json is not in the package. */
static const char* const k_builtin_overrides[][2] = {
    {"mkxp-z_rgssVersion", "1"},
    {"mkxp-z_subImageFix", "enabled"},
    {"mkxp-z_enableBlitting", "enabled"},
    {"mkxp-z_threadedAudio", "disabled"},
    {"mkxp-z_SESourceCount", "16"},
    {"mkxp-z_loadFontsIntoMemory", "enabled"},
    {"mkxp-z_button-15", "joypad-11-0"},
    {"mkxp-z_button-16", "joypad-2-0"},
    {"mkxp-z_button-21", "none"},
    {"mkxp-z_button-22", "none"},
    {"mkxp-z_scancode-6", "button-13"},
    {"mkxp-z_scancode-29", "button-11"},
    {"mkxp-z_preload-6669786e756d2e7262", "enabled"}, /* fixnum.rb */
    {"mkxp-z_preload-706572662e7262", "enabled"}, /* perf.rb */
};

static void trim_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = 0; return; }
    while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') src++;
    size_t n = strlen(src);
    while (n > 0 && (src[n - 1] == ' ' || src[n - 1] == '\t' || src[n - 1] == '\r' || src[n - 1] == '\n')) n--;
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

static void override_add(const char* key, const char* value) {
    char k[96], v[160];
    trim_copy(k, sizeof k, key);
    trim_copy(v, sizeof v, value);
    if (!k[0]) return;
    for (int i = 0; i < g_override_count; i++) {
        if (strcmp(g_overrides[i].key, k) == 0) {
            snprintf(g_overrides[i].value, sizeof g_overrides[i].value, "%s", v);
            return;
        }
    }
    if (g_override_count >= MAX_OVERRIDES) return;
    snprintf(g_overrides[g_override_count].key, sizeof g_overrides[g_override_count].key, "%s", k);
    snprintf(g_overrides[g_override_count].value, sizeof g_overrides[g_override_count].value, "%s", v);
    g_override_count++;
}

static const char* option_override(const char* key) {
    if (!key) return NULL;
    for (int i = 0; i < g_override_count; i++)
        if (strcmp(g_overrides[i].key, key) == 0) return g_overrides[i].value;
    return NULL;
}

/* Flat JSON object parser: {"mkxp-z_key": "value", ...}. */
static int load_overrides_file(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    char buf[32768];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    int parsed = 0;
    const char* p = buf;
    while ((p = strchr(p, '"')) != NULL) {
        char key[128];
        size_t kl = 0;
        p++;
        while (*p && *p != '"') {
            if (*p == '\\' && p[1]) p++;
            if (kl + 1 < sizeof key) key[kl++] = *p;
            p++;
        }
        if (*p != '"') break;
        key[kl] = 0;
        p++;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p != ':') continue;
        p++;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p != '"') continue;
        p++;
        char val[192];
        size_t vl = 0;
        while (*p && *p != '"') {
            if (*p == '\\' && p[1]) p++;
            if (vl + 1 < sizeof val) val[vl++] = *p;
            p++;
        }
        if (*p != '"') break;
        val[vl] = 0;
        p++;
        if (strncmp(key, "mkxp-z_", 7) == 0) {
            override_add(key, val);
            parsed++;
        }
    }
    return parsed;
}

static void load_overrides(void) {
    if (g_overrides_loaded) return;
    g_overrides_loaded = 1;
    g_override_count = 0;
    for (size_t i = 0; i < sizeof k_builtin_overrides / sizeof k_builtin_overrides[0]; i++)
        override_add(k_builtin_overrides[i][0], k_builtin_overrides[i][1]);
    char path[1400];
    snprintf(path, sizeof path, "%s\\core_options.json", g_exe_dir);
    int n = load_overrides_file(path);
    const char* source = "built-in defaults";
    if (n >= 0) {
        source = path;
    } else {
        snprintf(path, sizeof path, "%s\\core_options.json", g_save_root);
        n = load_overrides_file(path);
        if (n >= 0) source = path;
    }
    host_log("core options overrides: %d entries, effective %d, source %s", n, g_override_count, source);
}

static int copy_packaged_file(const char* src, const char* dst) {
    FILE* in = fopen(src, "rb");
    if (!in) return 0;
    FILE* out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return -1;
    }
    char buf[4096];
    int ok = 1;
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            ok = 0;
            break;
        }
    }
    if (ferror(in)) ok = 0;
    fclose(in);
    if (fclose(out) != 0) ok = 0;
    if (!ok) remove(dst);
    return ok ? 1 : -1;
}

/* Install the runtime overrides that are staged inside the app package.
   This runs before the core loads, so a fresh release install has the preload
   scripts and mkxp.json override without a separate deploy step. */
static void install_packaged_overrides(void) {
    char dir[1300], src[1400], dst[1400];
    snprintf(dir, sizeof dir, "%s\\System\\mkxp-z", g_save_root);
    CreateDirectoryA(dir, NULL);
    snprintf(dir, sizeof dir, "%s\\System\\mkxp-z\\Scripts", g_save_root);
    CreateDirectoryA(dir, NULL);
    snprintf(dir, sizeof dir, "%s\\System\\mkxp-z\\Scripts\\Preload", g_save_root);
    CreateDirectoryA(dir, NULL);
    int copied = 0, failed = 0, absent = 0;
    static const char* const preloads[] = { "fixnum.rb", "perf.rb" };
    for (size_t i = 0; i < sizeof preloads / sizeof preloads[0]; i++) {
        snprintf(src, sizeof src, "%s\\overrides\\preload\\%s", g_exe_dir, preloads[i]);
        snprintf(dst, sizeof dst, "%s\\%s", dir, preloads[i]);
        int r = copy_packaged_file(src, dst);
        if (r > 0) {
            copied++;
            host_log("packaged preload installed: %s", dst);
        } else if (r < 0) {
            failed++;
            host_log("packaged preload copy failed: %s", dst);
        } else {
            absent++;
        }
    }
    snprintf(src, sizeof src, "%s\\overrides\\game\\mkxp.json", g_exe_dir);
    snprintf(dst, sizeof dst, "%s\\Game\\mkxp.json", g_save_root);
    int r = copy_packaged_file(src, dst);
    if (r > 0) {
        copied++;
        host_log("packaged override installed: %s", dst);
    } else if (r < 0) {
        failed++;
        host_log("packaged override copy failed: %s", dst);
    } else {
        absent++;
    }
    host_log("packaged overrides installed: %d copied, %d failed, %d absent", copied, failed, absent);
}

static OptionEntry* option_find(const char* key) {
    for (int i = 0; i < g_option_count; i++)
        if (strcmp(g_options[i].key, key) == 0) return &g_options[i];
    return NULL;
}

static void option_set(const char* key, const char* value) {
    if (!key || !*key) return;
    const char* ov = option_override(key);
    if (ov) value = ov;
    if (!value) value = "";
    OptionEntry* e = option_find(key);
    if (!e) {
        if (g_option_count >= MAX_OPTIONS) return;
        e = &g_options[g_option_count++];
        snprintf(e->key, sizeof e->key, "%s", key);
    }
    snprintf(e->value, sizeof e->value, "%s", value);
}

static void options_reset(void) {
    g_option_count = 0;
    memset(g_options, 0, sizeof g_options);
}

static void capture_variables(const struct retro_variable* vars) {
    int before = g_option_count;
    if (!vars) return;
    for (int i = 0; i < MAX_OPTIONS; i++) {
        if (!vars[i].key) break;
        const char* v = vars[i].value ? vars[i].value : "";
        const char* semi = strchr(v, ';');
        const char* def = semi ? semi + 1 : v;
        while (*def == ' ') def++;
        char val[160];
        size_t n = 0;
        while (def[n] && def[n] != '|' && n + 1 < sizeof val) { val[n] = def[n]; n++; }
        val[n] = 0;
        option_set(vars[i].key, val);
    }
    host_log("env: core options (v0 variables): captured %d", g_option_count - before);
}

static void capture_option_definitions(const struct retro_core_option_definition* defs) {
    int before = g_option_count;
    if (!defs) return;
    for (int i = 0; i < MAX_OPTIONS; i++) {
        if (!defs[i].key) break;
        option_set(defs[i].key, defs[i].default_value ? defs[i].default_value : "");
    }
    host_log("env: core options v1: captured %d", g_option_count - before);
}

static void capture_option_definitions_v2(const struct retro_core_options_v2* opts) {
    int before = g_option_count;
    if (!opts || !opts->definitions) return;
    const struct retro_core_option_v2_definition* defs = opts->definitions;
    for (int i = 0; i < MAX_OPTIONS; i++) {
        if (!defs[i].key) break;
        option_set(defs[i].key, defs[i].default_value ? defs[i].default_value : "");
    }
    host_log("env: core options v2: captured %d", g_option_count - before);
}

/* ------------------------------------------------------------------ callbacks */

static void core_log_cb(enum retro_log_level level, const char* fmt, ...) {
    /* The WASI sandbox emits thousands of DBG lines per second; drop them so
       the log stays small and disk I/O does not slow the game loop. */
    if (level == RETRO_LOG_DEBUG) return;
    if (g_core_log_count >= 4000) return;
    char msg[1600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    size_t len = strlen(msg);
    while (len > 0 && (msg[len - 1] == '\n' || msg[len - 1] == '\r')) msg[--len] = 0;
    const char* tag = level == RETRO_LOG_ERROR ? "ERR" : level == RETRO_LOG_WARN ? "WARN" : level == RETRO_LOG_INFO ? "INFO" : "DBG";
    if (g_core_log_count++ < 4000) host_log("core[%s] %s", tag, msg);
}

static uintptr_t hw_get_current_framebuffer(void) {
    return (uintptr_t)host_render_fbo_id();
}

static retro_proc_address_t hw_get_proc_address(const char* sym) {
    if (!sym) return NULL;
    void* p = (void*)eglGetProcAddress(sym);
    if (!p) {
        HMODULE gl = GetModuleHandleW(L"libGLESv2.dll");
        if (gl) p = (void*)GetProcAddress(gl, sym);
    }
    if (!p) {
        static int missing_logs = 0;
        if (missing_logs++ < 12) host_log("GL: could not resolve %s", sym);
    }
    return (retro_proc_address_t)p;
}

static void keyboard_bridge(int down, unsigned retro_key, uint32_t character, uint16_t modifiers) {
    if (g_core_key_cb) g_core_key_cb(down != 0, retro_key, character, modifiers);
}

static void input_poll_cb(void) {
    uint32_t b = 0;
    int32_t lx = 0, ly = 0, rx = 0, ry = 0;
    InterlockedIncrement(&g_pad_inpoll);
    int pad_ok = host_pad_poll(&b, &lx, &ly, &rx, &ry);
    InterlockedDecrement(&g_pad_inpoll);
    if (pad_ok != (int)atomic_read_long(&g_pad_ok)) {
        host_log("pad: host_pad_poll ok=%d", pad_ok);
        atomic_write_long(&g_pad_ok, pad_ok);
    }
    int start_down = pad_ok && (b & HOST_PAD_START);
    if (start_down && !g_prev_start_phys) {
        g_show_fps = !g_show_fps;
        host_render_set_fps_visible(g_show_fps);
        host_log("hud: FPS counter %s", g_show_fps ? "on" : "off");
    }
    g_prev_start_phys = start_down;
    InterlockedIncrement(&g_pad_polls);
    atomic_write_long64(&g_pad_last_poll_us, (LONG64)host_now_us());
    g_axis_lx = lx;
    g_axis_ly = ly;
    g_axis_rx = rx;
    g_axis_ry = ry;

    uint16_t m = 0;
    if (b & HOST_PAD_B) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_B);
    if (b & HOST_PAD_Y) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_Y);
    if (b & HOST_PAD_BACK) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_SELECT);
    if (b & HOST_PAD_START) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_START);
    if (b & HOST_PAD_UP) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_UP);
    if (b & HOST_PAD_DOWN) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_DOWN);
    if (b & HOST_PAD_LEFT) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_LEFT);
    if (b & HOST_PAD_RIGHT) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_RIGHT);
    if (b & HOST_PAD_A) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_A);
    if (b & HOST_PAD_X) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_X);
    if (b & HOST_PAD_LB) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_L);
    if (b & HOST_PAD_RB) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_R);
    if (b & HOST_PAD_LT) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_L2);
    if (b & HOST_PAD_RT) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_R2);
    if (b & HOST_PAD_LS) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_L3);
    if (b & HOST_PAD_RS) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_R3);
    if (ly > 16000) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_UP);
    if (ly < -16000) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_DOWN);
    if (lx < -16000) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_LEFT);
    if (lx > 16000) m |= (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_RIGHT);
    uint16_t old_mask = (uint16_t)atomic_read_long(&g_joypad_mask);
    if (m != old_mask) {
        static int pad_mask_logs = 0;
        if (pad_mask_logs++ < 200) {
            host_log("pad: mask 0x%04x -> 0x%04x (polls=%ld)", (unsigned)old_mask, (unsigned)m,
                     (long)atomic_read_long(&g_pad_polls));
        }
        atomic_write_long(&g_joypad_mask, (LONG)m);
    }

    /* Also deliver keyboard-state edges to the core through its keyboard callback. */
    host_poll_keyboard();
}

static int16_t axis_out(int32_t v) {
    if (v > 32767) v = 32767;
    if (v < -32768) v = -32768;
    return (int16_t)v;
}

static int16_t input_state_cb(unsigned port, unsigned device, unsigned index, unsigned id) {
    if (port != 0) return 0;
    if (device == RETRO_DEVICE_JOYPAD) {
        uint16_t mask = (uint16_t)atomic_read_long(&g_joypad_mask);
        if (id == RETRO_DEVICE_ID_JOYPAD_MASK) return (int16_t)mask;
        if (id < 16) return (mask >> id) & 1u;
        return 0;
    }
    if (device == RETRO_DEVICE_ANALOG) {
        if (index == RETRO_DEVICE_INDEX_ANALOG_LEFT) {
            if (id == RETRO_DEVICE_ID_ANALOG_X) return axis_out(g_axis_lx);
            if (id == RETRO_DEVICE_ID_ANALOG_Y) return axis_out(-g_axis_ly);
        } else if (index == RETRO_DEVICE_INDEX_ANALOG_RIGHT) {
            if (id == RETRO_DEVICE_ID_ANALOG_X) return axis_out(g_axis_rx);
            if (id == RETRO_DEVICE_ID_ANALOG_Y) return axis_out(-g_axis_ry);
        }
    }
    return 0;
}

static void audio_sample_cb(int16_t left, int16_t right) {
    int16_t frame[2] = {left, right};
    host_audio_submit(frame, 1);
}

static size_t audio_sample_batch_cb(const int16_t* data, size_t frames) {
    host_audio_submit(data, (unsigned)frames);
    return frames;
}

static void video_refresh_cb(const void* data, unsigned width, unsigned height, size_t pitch) {
    if (width == 0 || height == 0) return;
    g_last_frame_w = (int)width;
    g_last_frame_h = (int)height;
    g_have_frame = 1;
    if (data == NULL) {
        /* Duplicate of the previous frame: keep the existing texture/FBO. */
        return;
    }
    if (data == RETRO_HW_FRAME_BUFFER_VALID) {
        g_last_is_hw = 1;
    } else {
        g_last_is_hw = 0;
        host_render_upload_soft(data, (int)width, (int)height, (int)pitch);
    }
    InterlockedIncrement(&g_rendered_total);
}

static void note_geometry(int pending) {
    if (pending) {
        int w = (int)g_av_info.geometry.base_width;
        int h = (int)g_av_info.geometry.base_height;
        if (w <= 0 || h <= 0) {
            w = (int)g_av_info.geometry.max_width;
            h = (int)g_av_info.geometry.max_height;
        }
        if (w <= 0 || h <= 0) { w = 512; h = 384; }
        g_pending_fbo_w = clamp_dim(w);
        g_pending_fbo_h = clamp_dim(h);
    }
}

static bool env_cb(unsigned cmd, void* data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        if (data) *(bool*)data = true;
        return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: {
        if (!data) return false;
        enum retro_pixel_format fmt = *(const enum retro_pixel_format*)data;
        if (fmt == RETRO_PIXEL_FORMAT_XRGB8888) {
            g_pixel_format = fmt;
            host_log("env: pixel format XRGB8888");
            return true;
        }
        host_log("env: unsupported pixel format %d", (int)fmt);
        return false;
    }
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        if (!data) return false;
        *(const char**)data = g_system_dir;
        host_log("env: system dir = %s", g_system_dir);
        return true;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        if (!data) return false;
        *(const char**)data = g_save_dir;
        host_log("env: save dir = %s", g_save_dir);
        return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES:
        capture_variables((const struct retro_variable*)data);
        return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS:
        capture_option_definitions((const struct retro_core_option_definition*)data);
        return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL:
        if (cmd == RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL && data) {
            /* struct retro_core_options_v2_intl { us, local } */
            CoreOptionsIntlLayout* intl = (CoreOptionsIntlLayout*)data;
            capture_option_definitions_v2(intl->us);
        } else {
            capture_option_definitions_v2((const struct retro_core_options_v2*)data);
        }
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable* var = (struct retro_variable*)data;
        if (!var || !var->key) return false;
        OptionEntry* e = option_find(var->key);
        var->value = e ? e->value : NULL;
        return e != NULL;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        if (data) *(bool*)data = false;
        return true;
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
        if (data) *(unsigned*)data = 2;
        return true;
    case RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK: {
        const struct retro_keyboard_callback* k = (const struct retro_keyboard_callback*)data;
        g_core_key_cb = k ? k->callback : NULL;
        host_log("env: keyboard callback %s", g_core_key_cb ? "installed" : "cleared");
        return true;
    }
    case RETRO_ENVIRONMENT_SET_HW_RENDER: {
        struct retro_hw_render_callback* hw = (struct retro_hw_render_callback*)data;
        if (!hw) return false;
        if (hw->context_type == RETRO_HW_CONTEXT_OPENGLES2) {
            hw->get_current_framebuffer = hw_get_current_framebuffer;
            hw->get_proc_address = hw_get_proc_address;
            g_hw = *hw;
            g_hw_accepted = 1;
            host_log("env: HW render accepted: OpenGL ES 2 (ANGLE)");
            return true;
        }
        if (g_hw_rejected_logged++ < 8)
            host_log("env: HW render declined context type %d", (int)hw->context_type);
        return false;
    }
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        if (data) ((struct retro_log_callback*)data)->log = core_log_cb;
        return true;
    case RETRO_ENVIRONMENT_GET_LANGUAGE:
        if (data) *(unsigned*)data = 0; /* RETRO_LANGUAGE_ENGLISH */
        return true;
    case RETRO_ENVIRONMENT_GET_USERNAME:
        if (!data) return false;
        *(const char**)data = "Player";
        return true;
    case RETRO_ENVIRONMENT_GET_CORE_ASSETS_DIRECTORY:
        if (!data) return false;
        *(const char**)data = g_system_dir;
        return true;
    case RETRO_ENVIRONMENT_GET_MESSAGE_INTERFACE_VERSION:
        if (data) *(unsigned*)data = 1;
        return true;
    case RETRO_ENVIRONMENT_SET_MESSAGE: {
        const struct retro_message* m = (const struct retro_message*)data;
        if (m && m->msg) host_log("core message: %s", m->msg);
        return true;
    }
    case RETRO_ENVIRONMENT_SET_MESSAGE_EXT: {
        const struct retro_message_ext* m = (const struct retro_message_ext*)data;
        if (m && m->msg) host_log("core message (lvl %d): %s", (int)m->level, m->msg);
        return true;
    }
    case RETRO_ENVIRONMENT_SHUTDOWN:
        host_log("env: core requested shutdown");
        g_core_shutdown = 1;
        return true;
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
        if (data) {
            g_av_info.geometry = *(const struct retro_game_geometry*)data;
            host_log("env: geometry %ux%u (aspect %.4f)", g_av_info.geometry.base_width,
                     g_av_info.geometry.base_height, (double)g_av_info.geometry.aspect_ratio);
            note_geometry(1);
        }
        return true;
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
        if (data) {
            g_av_info = *(const struct retro_system_av_info*)data;
            host_log("env: system AV info %ux%u @ %.3f fps, %.0f Hz", g_av_info.geometry.base_width,
                     g_av_info.geometry.base_height, g_av_info.timing.fps, g_av_info.timing.sample_rate);
            note_geometry(1);
        }
        return true;
    case RETRO_ENVIRONMENT_GET_TARGET_REFRESH_RATE:
        if (data) *(float*)data = 60.0f;
        return true;
    case RETRO_ENVIRONMENT_GET_TARGET_SAMPLE_RATE:
        if (data) *(unsigned*)data = 48000;
        return true;
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
        return true;
    case RETRO_ENVIRONMENT_SET_FRAME_TIME_CALLBACK:
        /* Core falls back to its own 60 Hz clock when this is declined. */
        return false;
    case RETRO_ENVIRONMENT_SET_AUDIO_CALLBACK:
        /* Non-threaded audio: batches arrive from retro_run on the host thread. */
        return false;
    case RETRO_ENVIRONMENT_GET_VFS_INTERFACE:
        return host_vfs_install((struct retro_vfs_interface_info*)data) != 0;
    case RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE:
    case RETRO_ENVIRONMENT_GET_CURRENT_SOFTWARE_FRAMEBUFFER:
    case RETRO_ENVIRONMENT_GET_OVERSCAN:
    case RETRO_ENVIRONMENT_SET_ROTATION:
        return false;
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL:
    case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
        return true;
    default: {
        static int unknown_logs = 0;
        static unsigned last_cmd = 0xFFFFFFFFu;
        if (cmd != last_cmd && unknown_logs++ < 24) {
            host_log("env: unhandled command 0x%x", cmd);
            last_cmd = cmd;
        }
        return false;
    }
    }
}

/* ------------------------------------------------------------------ core loading */

static void* get_sym(HMODULE mod, const char* name) {
    FARPROC p = GetProcAddress(mod, name);
    if (!p) host_log("core: missing export %s", name);
    return (void*)p;
}

static HMODULE load_core_dll(void) {
    static const wchar_t* candidates[] = {
        L"cores\\mkxp-z_libretro.dll",
        L"cores/mkxp-z_libretro.dll",
        L"mkxp-z_libretro.dll"
    };
    char exe_core[1400];
    snprintf(exe_core, sizeof exe_core, "%s\\cores\\mkxp-z_libretro.dll", g_exe_dir);
    DWORD attr = GetFileAttributesA(exe_core);
    host_log("core: expected file %s (%s)", exe_core,
             (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) ? "present" : "not found");

    for (int i = 0; i < (int)(sizeof candidates / sizeof candidates[0]); i++) {
        HMODULE m = LoadPackagedLibrary(candidates[i], 0);
        if (m) {
            host_log("core: LoadPackagedLibrary succeeded for %ls -> %p", candidates[i], (void*)m);
            return m;
        }
        host_log("core: LoadPackagedLibrary failed for %ls (error %lu)", candidates[i], (unsigned long)GetLastError());
    }
    return NULL;
}

static int resolve_core(CoreApi* api, HMODULE mod) {
    memset(api, 0, sizeof *api);
    api->mod = mod;
    api->set_environment = (fn_set_environment)get_sym(mod, "retro_set_environment");
    api->set_video_refresh = (fn_set_video_refresh)get_sym(mod, "retro_set_video_refresh");
    api->set_audio_sample = (fn_set_audio_sample)get_sym(mod, "retro_set_audio_sample");
    api->set_audio_sample_batch = (fn_set_audio_sample_batch)get_sym(mod, "retro_set_audio_sample_batch");
    api->set_input_poll = (fn_set_input_poll)get_sym(mod, "retro_set_input_poll");
    api->set_input_state = (fn_set_input_state)get_sym(mod, "retro_set_input_state");
    api->init = (fn_void)get_sym(mod, "retro_init");
    api->deinit = (fn_void)get_sym(mod, "retro_deinit");
    api->api_version = (fn_api_version)get_sym(mod, "retro_api_version");
    api->get_system_info = (fn_get_system_info)get_sym(mod, "retro_get_system_info");
    api->get_system_av_info = (fn_get_system_av_info)get_sym(mod, "retro_get_system_av_info");
    api->set_controller_port_device = (fn_set_controller_port_device)get_sym(mod, "retro_set_controller_port_device");
    api->reset = (fn_void)get_sym(mod, "retro_reset");
    api->run = (fn_void)get_sym(mod, "retro_run");
    api->load_game = (fn_load_game)get_sym(mod, "retro_load_game");
    api->unload_game = (fn_void)get_sym(mod, "retro_unload_game");
    api->get_region = (fn_get_region)get_sym(mod, "retro_get_region");
    api->get_memory_data = (fn_get_memory_data)get_sym(mod, "retro_get_memory_data");
    api->get_memory_size = (fn_get_memory_size)get_sym(mod, "retro_get_memory_size");
#undef LOAD_FIELD
    return api->set_environment && api->set_video_refresh && api->set_audio_sample &&
           api->set_audio_sample_batch && api->set_input_poll && api->set_input_state && api->init &&
           api->deinit && api->api_version && api->get_system_info && api->get_system_av_info &&
           api->run && api->load_game && api->unload_game;
}

static void apply_pending_fbo(void) {
    if (g_pending_fbo_w <= 0 || g_pending_fbo_h <= 0) return;
    if (g_pending_fbo_w == g_fbo_logged_w && g_pending_fbo_h == g_fbo_logged_h) {
        int cw = 0, ch = 0;
        if (host_render_fbo_size(&cw, &ch) && cw == g_pending_fbo_w && ch == g_pending_fbo_h) return;
    }
    int w = g_pending_fbo_w, h = g_pending_fbo_h;
    g_pending_fbo_w = g_pending_fbo_h = 0;
    if (host_render_resize_fbo(w, h) == 0) {
        g_fbo_logged_w = w;
        g_fbo_logged_h = h;
    }
}

static HANDLE g_pace_timer = NULL;
static int g_pace_timer_failed = 0;

static void wait_until_us(uint64_t target_us) {
    if (!g_pace_timer && !g_pace_timer_failed) {
        g_pace_timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!g_pace_timer) {
            g_pace_timer_failed = 1;
            host_log("pace: high-resolution timer unavailable (%lu)", (unsigned long)GetLastError());
        }
    }
    for (;;) {
        if (host_should_exit()) return;
        uint64_t now = host_now_us();
        if (now >= target_us) return;
        uint64_t rem = target_us - now;
        if (rem > 1500ull) {
            if (g_pace_timer) {
                LARGE_INTEGER due;
                due.QuadPart = -(LONGLONG)((rem - 700ull) * 10ull);
                if (SetWaitableTimer(g_pace_timer, &due, 0, NULL, NULL, FALSE)) {
                    WaitForSingleObject(g_pace_timer, 100);
                    continue;
                }
            }
            unsigned ms = (unsigned)((rem - 700ull) / 1000ull);
            if (ms > 16) ms = 16;
            if (ms > 0) Sleep(ms);
            else YieldProcessor();
        } else {
            /* Short busy-wait for the last part of the frame keeps jitter below 1 ms. */
            YieldProcessor();
        }
    }
}

static void pace_frame(uint64_t* next_us, uint64_t period_us) {
    uint64_t now = host_now_us();
    if (*next_us == 0) *next_us = now;
    *next_us += period_us;
    if (now > *next_us + 150000ull) {
        *next_us = now; /* running far behind: reset the schedule */
        return;
    }
    if (now < *next_us) wait_until_us(*next_us);
}

static void set_phase(LONG phase) {
    atomic_write_long64(&g_phase_start_us, (LONG64)host_now_us());
    atomic_write_long(&g_phase, phase);
}

static DWORD WINAPI watchdog_thread(LPVOID) {
    for (;;) {
        Sleep(1000);
        if (!atomic_read_long(&g_watchdog_on)) continue;
        Sleep(1000);
        if (!atomic_read_long(&g_watchdog_on)) continue;
        uint64_t now = host_now_us();
        LONG frames = atomic_read_long(&g_frames_total);
        if (frames == 0) continue; /* core is still loading on the first frame */
        uint64_t start = (uint64_t)atomic_read_long64(&g_phase_start_us);
        uint64_t last_poll = (uint64_t)atomic_read_long64(&g_pad_last_poll_us);
        uint64_t age_ms = now > start ? (now - start) / 1000ull : 0ull;
        if (age_ms < 3000ull) continue; /* only log when the main loop stalls */
        host_log("wd: phase=%ld for %llu ms, frames=%ld, padpolls=%ld (inpoll=%ld ok=%ld), sincepad=%llu ms, pad=0x%04x",
                 (long)atomic_read_long(&g_phase), (unsigned long long)age_ms,
                 (long)frames, (long)atomic_read_long(&g_pad_polls),
                 (long)atomic_read_long(&g_pad_inpoll), (long)atomic_read_long(&g_pad_ok),
                 (unsigned long long)(last_poll && now > last_poll ? (now - last_poll) / 1000ull : 0ull),
                 (unsigned)atomic_read_long(&g_joypad_mask));
    }
    return 0;
}

/* Returns 1 when the session ended normally or the app is exiting, 0 on load failure. */
static int run_session(void) {
    g_last_error[0] = 0;
    g_core_shutdown = 0;
    g_hw_accepted = 0;
    g_hw_rejected_logged = 0;
    g_have_frame = 0;
    g_last_frame_w = g_last_frame_h = 0;
    g_last_is_hw = 0;
    g_fbo_logged_w = g_fbo_logged_h = 0;
    g_pending_fbo_w = g_pending_fbo_h = 0;
    g_core_key_cb = NULL;
    atomic_write_long(&g_joypad_mask, 0);
    atomic_write_long(&g_pad_polls, 0);
    atomic_write_long(&g_pad_inpoll, 0);
    atomic_write_long(&g_pad_ok, -1);
    atomic_write_long64(&g_pad_last_poll_us, 0);
    atomic_write_long(&g_frames_total, 0);
    g_slow_run_logs = 0;
    g_slow_present_logs = 0;
    g_core_log_count = 0;
    g_prev_start_phys = 0;
    host_render_set_fps_visible(g_show_fps);
    host_render_set_fps(-1.0f);
    memset(&g_hw, 0, sizeof g_hw);
    memset(&g_av_info, 0, sizeof g_av_info);
    g_pixel_format = RETRO_PIXEL_FORMAT_XRGB8888;
    options_reset();

    HMODULE mod = load_core_dll();
    if (!mod) {
        set_error("the packaged core DLL could not be loaded (cores\\mkxp-z_libretro.dll)");
        return 0;
    }
    CoreApi api;
    if (!resolve_core(&api, mod)) {
        set_error("the packaged core is missing one or more libretro exports");
        FreeLibrary(mod);
        return 0;
    }

    api.set_environment(env_cb);
    api.set_video_refresh(video_refresh_cb);
    api.set_audio_sample(audio_sample_cb);
    api.set_audio_sample_batch(audio_sample_batch_cb);
    api.set_input_poll(input_poll_cb);
    api.set_input_state(input_state_cb);

    unsigned ver = api.api_version();
    host_log("core: libretro API version %u", ver);
    if (ver != RETRO_API_VERSION) {
        set_error("core reports libretro API %u, host expects %u", ver, RETRO_API_VERSION);
        FreeLibrary(mod);
        return 0;
    }
    struct retro_system_info si;
    memset(&si, 0, sizeof si);
    api.get_system_info(&si);
    host_log("core: %s %s | extensions=%s | need_fullpath=%d block_extract=%d",
             si.library_name ? si.library_name : "?", si.library_version ? si.library_version : "?",
             si.valid_extensions ? si.valid_extensions : "?", (int)si.need_fullpath, (int)si.block_extract);

    api.init();
    host_log("core: retro_init done; options=%d; keyboard callback %s", g_option_count,
             g_core_key_cb ? "registered" : "not registered");
    {
        static const char* const check_keys[] = {
            "mkxp-z_rgssVersion", "mkxp-z_threadedAudio", "mkxp-z_subImageFix",
            "mkxp-z_button-15", "mkxp-z_button-16", "mkxp-z_button-21", "mkxp-z_button-22",
            "mkxp-z_scancode-6", "mkxp-z_scancode-29"
        };
        for (size_t i = 0; i < sizeof check_keys / sizeof check_keys[0]; i++) {
            OptionEntry* oe = option_find(check_keys[i]);
            host_log("core option %s = %s", check_keys[i], oe ? oe->value : "(unset)");
        }
    }
    host_set_key_callback(keyboard_bridge);

    /* If the core is not yet ready to render (no EGL), fail cleanly with a log. */
    if (!host_render_fbo_ready() && host_render_resize_fbo(512, 384) != 0) {
        set_error("could not create the OpenGL framebuffer (GL context unavailable)");
        api.deinit();
        host_set_key_callback(NULL);
        FreeLibrary(mod);
        return 0;
    }

    char game_path[1400];
    snprintf(game_path, sizeof game_path, "%s\\Game.ini", g_game_root);
    struct retro_game_info info;
    memset(&info, 0, sizeof info);
    info.path = game_path;
    host_log("core: loading game at %s", game_path);
    bool loaded = api.load_game(&info);
    if (!loaded) {
        set_error("retro_load_game returned false for %s", game_path);
        api.deinit();
        host_set_key_callback(NULL);
        FreeLibrary(mod);
        return 0;
    }
    host_log("core: retro_load_game succeeded");
    {
        static const char* const eff_keys[] = {
            "mkxp-z_rgssVersion", "mkxp-z_subImageFix", "mkxp-z_enableBlitting",
            "mkxp-z_textureSync", "mkxp-z_threadedAudio", "mkxp-z_SESourceCount"
        };
        for (size_t i = 0; i < sizeof eff_keys / sizeof eff_keys[0]; i++) {
            OptionEntry* oe = option_find(eff_keys[i]);
            host_log("core option effective %s = %s", eff_keys[i], oe ? oe->value : "(unset)");
        }
    }

    memset(&g_av_info, 0, sizeof g_av_info);
    api.get_system_av_info(&g_av_info);
    host_log("core: AV info %ux%u (max %ux%u, aspect %.4f), %.3f fps, %.0f Hz",
             g_av_info.geometry.base_width, g_av_info.geometry.base_height, g_av_info.geometry.max_width,
             g_av_info.geometry.max_height, (double)g_av_info.geometry.aspect_ratio, g_av_info.timing.fps,
             g_av_info.timing.sample_rate);

    note_geometry(1);
    apply_pending_fbo();

    if (g_hw_accepted) {
        host_log("core: HW render is active (%s); context_reset=%p context_destroy=%p depth=%d stencil=%d bottom_left=%d",
                 g_hw.context_type == RETRO_HW_CONTEXT_OPENGLES2 ? "GLES2" : "other",
                 (void*)g_hw.context_reset, (void*)g_hw.context_destroy, (int)g_hw.depth, (int)g_hw.stencil,
                 (int)g_hw.bottom_left_origin);
        if (g_hw.context_reset) g_hw.context_reset();
    } else {
        host_log("core: no HW renderer requested; using software frame path");
    }

    host_audio_init();
    if (api.set_controller_port_device) api.set_controller_port_device(0, RETRO_DEVICE_JOYPAD);

    double fps = g_av_info.timing.fps;
    if (fps < 1.0 || fps > 240.0) fps = 60.0;
    uint64_t period_us = (uint64_t)(1000000.0 / fps + 0.5);
    if (period_us < 1000) period_us = 1000;
    uint64_t next_us = host_now_us();
    uint64_t t_log = next_us;
    int frames = 0;
    int win_frames = 0;
    uint64_t win_run_sum = 0, win_run_max = 0;
    uint64_t win_draw_sum = 0, win_draw_max = 0;
    uint64_t win_swap_sum = 0, win_swap_max = 0;
    uint64_t win_pace_sum = 0, win_pace_max = 0;
    uint64_t win_gap_max = 0, last_present_done = 0;
    int win_gap_lt15 = 0, win_gap_15_18 = 0, win_gap_18_20 = 0;
    int win_gap_20_25 = 0, win_gap_25_33 = 0, win_gap_gt33 = 0;
    LONG win_polls_start = atomic_read_long(&g_pad_polls);
    atomic_write_long(&g_rendered_total, 0);
    LONG win_rendered_start = 0;
    LONG fps_rendered_last = 0;
    uint64_t fps_time_last = host_now_us();
    host_log("core: entering main loop (%.3f fps target)", fps);
    InterlockedExchange(&g_watchdog_on, 1);

    while (!host_should_exit() && !g_core_shutdown) {
        apply_pending_fbo();
        set_phase(1);
        uint64_t t_run0 = host_now_us();
        api.run();
        uint64_t t_run1 = host_now_us();
        uint64_t run_dt = t_run1 - t_run0;
        if (run_dt > 400000ull && g_slow_run_logs < 30) {
            g_slow_run_logs++;
            host_log("slow: retro_run took %llu ms (frames=%d)",
                     (unsigned long long)(run_dt / 1000ull), frames);
        }
        set_phase(2);
        apply_pending_fbo();
        uint64_t draw_dt = 0, swap_dt = 0;
        int presented = 0;
        if (g_have_frame) {
            uint64_t t_pr0 = host_now_us();
            host_render_present(g_last_frame_w, g_last_frame_h, g_last_is_hw);
            uint64_t t_pr1 = host_now_us();
            uint64_t pres_dt = t_pr1 - t_pr0;
            swap_dt = host_gl_swap_last_us();
            if (swap_dt > pres_dt) swap_dt = pres_dt;
            draw_dt = pres_dt - swap_dt;
            presented = 1;
            if (pres_dt > 400000ull && g_slow_present_logs < 30) {
                g_slow_present_logs++;
                host_log("slow: present took %llu ms (frames=%d)",
                         (unsigned long long)(pres_dt / 1000ull), frames);
            }
            if (frames < 4) {
                host_log("frame %d presented: %dx%d %s (fbo %dx%d, joypad 0x%04x)", frames,
                         g_last_frame_w, g_last_frame_h, g_last_is_hw ? "hw" : "sw",
                         g_fbo_logged_w, g_fbo_logged_h, (unsigned)atomic_read_long(&g_joypad_mask));
            }
        }
        set_phase(3);
        uint64_t after_present = host_now_us();
        frames++;
        win_frames++;
        LONG rendered_now = atomic_read_long(&g_rendered_total);
        atomic_write_long(&g_frames_total, frames);
        win_run_sum += run_dt;
        if (run_dt > win_run_max) win_run_max = run_dt;
        win_draw_sum += draw_dt;
        if (draw_dt > win_draw_max) win_draw_max = draw_dt;
        win_swap_sum += swap_dt;
        if (swap_dt > win_swap_max) win_swap_max = swap_dt;
        if (presented) {
            if (last_present_done && after_present > last_present_done) {
                uint64_t gap = after_present - last_present_done;
                if (gap > win_gap_max) win_gap_max = gap;
                if (gap < 15000ull) win_gap_lt15++;
                else if (gap < 18000ull) win_gap_15_18++;
                else if (gap < 20000ull) win_gap_18_20++;
                else if (gap < 25000ull) win_gap_20_25++;
                else if (gap < 33000ull) win_gap_25_33++;
                else win_gap_gt33++;
            }
            last_present_done = after_present;
        }
        /* The overlay shows the real game frame rate: new frames from the core,
           including duplicates only when the core presents them again. */
        if (after_present - fps_time_last >= 500000ull) {
            uint64_t fdt = after_present - fps_time_last;
            if (fdt <= 1500000ull) {
                host_render_set_fps((float)((double)(rendered_now - fps_rendered_last) * 1e6 / (double)fdt));
            }
            fps_time_last = after_present;
            fps_rendered_last = rendered_now;
        }
        if (after_present - t_log >= 5000000ull) {
            double secs = (double)(after_present - t_log) / 1e6;
            int wf = win_frames > 0 ? win_frames : 1;
            LONG polls_now = atomic_read_long(&g_pad_polls);
            int win_rendered = (int)(rendered_now - win_rendered_start);
            host_log("perf: shown %.1f fps, rendered %.1f fps (%d new / %d presented) | run avg %.2f max %.2f ms | draw avg %.2f max %.2f | swap avg %.2f max %.2f | pace avg %.2f max %.2f | maxgap %.1f ms gaps <15:%d 15-18:%d 18-20:%d 20-25:%d 25-33:%d >33:%d | polls %ld",
                     (double)win_frames / secs, (double)win_rendered / secs, win_rendered, win_frames,
                     win_run_sum / 1000.0 / wf, win_run_max / 1000.0,
                     win_draw_sum / 1000.0 / wf, win_draw_max / 1000.0,
                     win_swap_sum / 1000.0 / wf, win_swap_max / 1000.0,
                     win_pace_sum / 1000.0 / wf, win_pace_max / 1000.0,
                     win_gap_max / 1000.0, win_gap_lt15, win_gap_15_18, win_gap_18_20,
                     win_gap_20_25, win_gap_25_33, win_gap_gt33, (long)(polls_now - win_polls_start));
            win_frames = 0;
            win_run_sum = win_run_max = 0;
            win_draw_sum = win_draw_max = 0;
            win_swap_sum = win_swap_max = 0;
            win_pace_sum = win_pace_max = 0;
            win_gap_max = 0;
            win_gap_lt15 = win_gap_15_18 = win_gap_18_20 = 0;
            win_gap_20_25 = win_gap_25_33 = win_gap_gt33 = 0;
            win_polls_start = polls_now;
            win_rendered_start = rendered_now;
            t_log = after_present;
        }
        uint64_t t_pace0 = host_now_us();
        pace_frame(&next_us, period_us);
        uint64_t t_pace1 = host_now_us();
        uint64_t pace_dt = t_pace1 - t_pace0;
        win_pace_sum += pace_dt;
        if (pace_dt > win_pace_max) win_pace_max = pace_dt;
    }
    InterlockedExchange(&g_watchdog_on, 0);
    set_phase(0);

    host_log("core: main loop ended (exit=%d shutdown=%d frames=%d)", host_should_exit(), g_core_shutdown, frames);

    host_set_key_callback(NULL);
    g_core_key_cb = NULL;
    if (g_hw_accepted && g_hw.context_destroy) {
        host_log("core: calling hw context_destroy");
        g_hw.context_destroy();
    }
    api.unload_game();
    api.deinit();
    host_audio_shutdown();
    FreeLibrary(mod);
    host_log("core: unloaded");
    return 1;
}

/* ------------------------------------------------------------------ screens */

static void trim_path_for_display(const char* in, char* out, size_t n, size_t max_chars) {
    snprintf(out, n, "%s", in ? in : "");
    size_t len = strlen(out);
    if (len > max_chars && max_chars > 3) {
        size_t keep = max_chars - 3;
        memmove(out, out + (len - keep), keep);
        out[keep] = 0;
        out[0] = out[1] = out[2] = '.';
    }
}

static void loading_frame(void) {
    static const char* lines[] = {
        "STARTING THE RPG MAKER XP RUNTIME ..."
    };
    host_render_message("RPG MAKER XP UWP", lines, 1, 0, 235, 72, 60, "POKEMON ETERNAL EMERALD");
}

static void missing_game_screen(void) {
    char searched[220];
    trim_path_for_display(g_game_root, searched, sizeof searched, 54);
    char line_search[260];
    snprintf(line_search, sizeof line_search, "SEARCHED: %s", searched);
    static const char* const static_lines[] = {
        "# GAME FILES NOT FOUND",
        "COPY THE GAME FOLDER TO LOCALSTATE\\GAME\\ ON THIS XBOX.",
        "THE FOLDER MUST CONTAIN GAME.INI AND DATA\\SCRIPTS.RXDATA.",
        "YOU CAN ALSO PUT IT ON A USB DRIVE AT USB:\\GAME\\ OR",
        "USB:\\POKEMON ETERNAL EMERALD\\ (D: TO Z: ARE SCANNED).",
        "THE APP ALSO CHECKS THE INSTALL FOLDER AND LOCALSTATE.",
        "AFTER COPYING, PRESS A OR WAIT: THE APP RESCANS EVERY 2 SECONDS."
    };
    const char* lines[16];
    int n = 0;
    for (int i = 0; i < (int)(sizeof static_lines / sizeof static_lines[0]); i++) lines[n++] = static_lines[i];
    lines[n++] = line_search;

    if (!host_render_fbo_ready()) {
        host_log("game files not found; no GL context, waiting");
        while (!host_should_exit() && !host_find_game()) Sleep(1000);
        return;
    }
    uint64_t next_scan = host_now_us() + 2000000ull;
    uint32_t prev = 0;
    int frame = 0;
    for (;;) {
        if (host_should_exit()) return;
        uint64_t now = host_now_us();
        if (now >= next_scan) {
            if (host_find_game()) break;
            trim_path_for_display(g_game_root, searched, sizeof searched, 54);
            snprintf(line_search, sizeof line_search, "SEARCHED: %s", searched);
            next_scan = now + 2000000ull;
            if ((frame % 60) == 0) host_log("still waiting for game files under %s", g_game_root);
        }
        uint32_t b = 0;
        int32_t lx = 0, ly = 0, rx = 0, ry = 0;
        host_pad_poll(&b, &lx, &ly, &rx, &ry);
        if ((b & HOST_PAD_A) && !(prev & HOST_PAD_A)) {
            if (host_find_game()) break;
            next_scan = host_now_us() + 2000000ull;
        }
        prev = b;
        host_render_message("RPG MAKER XP UWP", lines, n, frame, 235, 72, 60,
                            "PRESS A TO SCAN NOW.   WAITING FOR GAME DATA ...");
        frame++;
        Sleep(33);
    }
    host_log("game data found; starting session");
}

static void session_failure_screen(void) {
    char reason[220], game[220];
    trim_path_for_display(g_last_error, reason, sizeof reason, 66);
    trim_path_for_display(g_game_root, game, sizeof game, 54);
    char line_reason[280], line_game[260];
    snprintf(line_reason, sizeof line_reason, "REASON: %s", reason);
    snprintf(line_game, sizeof line_game, "GAME FOLDER: %s", game);
    static const char* const lines[] = {
        "# COULD NOT START THE GAME",
        line_reason,
        "CHECK THAT CORES\\MKXP-Z_LIBRETRO.DLL IS IN THE APP PACKAGE.",
        "CHECK THAT THE GAME FOLDER CONTAINS GAME.INI AND DATA\\SCRIPTS.RXDATA.",
        line_game,
        "DETAILS ARE IN LOCALSTATE\\RPGMAKERXP.LOG."
    };
    if (!host_render_fbo_ready()) {
        host_log("session failed: %s; waiting", reason);
        while (!host_should_exit()) Sleep(1000);
        return;
    }
    uint32_t prev = 0;
    int frame = 0;
    while (!host_should_exit()) {
        host_render_message("RPG MAKER XP UWP", lines, (int)(sizeof lines / sizeof lines[0]), frame, 240, 150, 50,
                            "PRESS A TO TRY AGAIN");
        uint32_t b = 0;
        int32_t lx = 0, ly = 0, rx = 0, ry = 0;
        host_pad_poll(&b, &lx, &ly, &rx, &ry);
        if ((b & HOST_PAD_A) && !(prev & HOST_PAD_A)) break;
        prev = b;
        frame++;
        Sleep(33);
    }
}

/* ------------------------------------------------------------------ host entry */

extern "C" int host_main(void) {
    host_log("host_main start");
    load_overrides();
    {
        HANDLE wd = CreateThread(NULL, 0, watchdog_thread, NULL, 0, NULL);
        if (wd) CloseHandle(wd);
        else host_log("watchdog thread failed to start (%lu)", (unsigned long)GetLastError());
    }
    snprintf(g_system_dir, sizeof g_system_dir, "%s\\System", g_save_root);
    snprintf(g_save_dir, sizeof g_save_dir, "%s\\Save", g_save_root);
    CreateDirectoryA(g_system_dir, NULL);
    CreateDirectoryA(g_save_dir, NULL);
    install_packaged_overrides();

    if (host_gl_make_current() == 0) {
        if (host_render_init() != 0) host_log("render init failed; running without screen output");
    }
    if (host_render_fbo_ready()) loading_frame();

    while (!host_should_exit()) {
        if (!host_find_game()) {
            missing_game_screen();
            if (host_should_exit()) break;
        }
        /* One quick frame before loading the core keeps first present early. */
        if (host_render_fbo_ready()) loading_frame();
        int r = run_session();
        if (r) {
            host_log("session finished normally");
            break;
        }
        host_log("session failed to start: %s", g_last_error);
        session_failure_screen();
    }

    host_render_shutdown();
    if (!host_should_exit()) host_request_exit();
    host_log("host_main exit; requesting app exit");
    host_exit_app();
    return 0;
}
