/* Shared C ABI for the RPG Maker XP UWP host modules. */
#ifndef RPGMAKERXP_HOST_H
#define RPGMAKERXP_HOST_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

extern char g_save_root[1024];
extern char g_game_root[1024];
extern char g_exe_dir[1024];

/* Physical pad bits returned by host_pad_poll. */
enum {
    HOST_PAD_A     = 1u << 0,
    HOST_PAD_B     = 1u << 1,
    HOST_PAD_X     = 1u << 2,
    HOST_PAD_Y     = 1u << 3,
    HOST_PAD_LB    = 1u << 4,
    HOST_PAD_RB    = 1u << 5,
    HOST_PAD_LT    = 1u << 6,
    HOST_PAD_RT    = 1u << 7,
    HOST_PAD_BACK  = 1u << 8,
    HOST_PAD_START = 1u << 9,
    HOST_PAD_LS    = 1u << 10,
    HOST_PAD_RS    = 1u << 11,
    HOST_PAD_UP    = 1u << 12,
    HOST_PAD_DOWN  = 1u << 13,
    HOST_PAD_LEFT  = 1u << 14,
    HOST_PAD_RIGHT = 1u << 15
};

/* platform.cpp */
int host_platform_init(void);
int host_find_game(void);
int host_game_valid(const char* dir);
uint64_t host_now_us(void);
void host_sleep_ms(unsigned ms);
void host_log(const char* fmt, ...);
void host_log_raw(const char* s);
void host_install_crash_handler(void);
int host_should_exit(void);
void host_request_exit(void);
void host_exit_app(void);
void* host_corewindow(void);
int host_gl_bootstrap(void);
void* host_egl_display(void);
void* host_egl_surface(void);
void* host_egl_context(void);
int host_gl_make_current(void);
int host_gl_swap(void);
uint64_t host_gl_swap_last_us(void);
int host_pad_poll(uint32_t* buttons, int32_t* lx, int32_t* ly, int32_t* rx, int32_t* ry);
typedef void (*host_key_callback_t)(int down, unsigned retro_key, uint32_t character, uint16_t modifiers);
void host_set_key_callback(host_key_callback_t cb);
void host_poll_keyboard(void);

/* audio.cpp */
int host_audio_init(void);
int host_audio_submit(const int16_t* frames, unsigned nframes);
void host_audio_shutdown(void);

/* render.cpp */
int host_render_init(void);
void host_render_shutdown(void);
int host_render_resize_fbo(int w, int h);
int host_render_fbo_ready(void);
unsigned host_render_fbo_id(void);
int host_render_fbo_size(int* w, int* h);
void host_render_upload_soft(const void* xrgb, int w, int h, int pitch);
void host_render_present(int src_w, int src_h, int is_hw);
void host_render_set_fps(float fps);
void host_render_set_fps_visible(int visible);
void host_render_set_vkb(int visible, int page, int shift, int cursor, int flash);
void host_render_message(const char* title, const char* const* lines, int nlines, int frame,
                         int accent_r, int accent_g, int accent_b, const char* footer);

#ifdef __cplusplus
}
#endif

#endif
