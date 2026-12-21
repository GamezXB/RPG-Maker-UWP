/* OpenGL ES 2 renderer for the RPG Maker XP UWP frontend.
   - Owns the frontend FBO that mkxp-z renders into (libretro hardware renderer).
   - Composites the frame to the ANGLE window surface with 4:3 integer scaling.
   - Draws the missing-data / error screens with a small GLES2 text renderer. */
#include <windows.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "menu_font.h"
#include "vkb.h"

extern "C" int host_egl_is_es3(void);

namespace {

/* ------------------------------------------------------------------ helpers */

struct Vtx { float x, y, u, v, r, g, b, a; };

struct GlyphUV { float u0, v0, u1, v1; int w; };

const int ATLAS_W = 1024;
const int ATLAS_H = 64;

EGLDisplay g_dpy = EGL_NO_DISPLAY;
EGLSurface g_surf = EGL_NO_SURFACE;
EGLContext g_ctx = EGL_NO_CONTEXT;

int g_win_w = 1920, g_win_h = 1080;
int g_ready = 0;
GLint g_max_tex = 2048;

/* Frontend framebuffer given to the libretro core. */
GLuint g_fbo = 0, g_fbo_tex = 0;
int g_fbo_w = 0, g_fbo_h = 0;
int g_fbo_ok = 0;

/* Software-frame texture (used only if a core sends CPU frames). */
GLuint g_soft_tex = 0;
int g_soft_w = 0, g_soft_h = 0;
unsigned char* g_soft_scratch = NULL;
size_t g_soft_scratch_cap = 0;

/* Presenter. */
GLuint g_pres_prog = 0;
GLint g_pres_pos = -1, g_pres_uv = -1, g_pres_tex = -1;
float g_fps_value = -1.0f;
int g_show_fps = 1;
int g_kb_visible = 0, g_kb_page = 0, g_kb_shift = 1, g_kb_cursor = 0, g_kb_flash = -1;
unsigned int g_present_count = 0;

/* UI (solid quads and font atlas text). */
GLuint g_ui_prog = 0, g_atlas_tex = 0;
GLint g_ui_pos = -1, g_ui_uv = -1, g_ui_col = -1, g_ui_screen = -1, g_ui_tex = -1, g_ui_tex_on = -1;
unsigned char g_atlas[ATLAS_W * ATLAS_H * 4];
GlyphUV g_glyphs[95];
Vtx g_solid[2048];
int g_nsolid = 0;
Vtx g_text[32768];
int g_ntext = 0;

const char* PRES_VS =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "  v_uv = a_uv;\n"
    "}\n";
const char* PRES_FS =
    "precision mediump float;\n"
    "uniform sampler2D u_tex;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  gl_FragColor = vec4(texture2D(u_tex, v_uv).rgb, 1.0);\n"
    "}\n";

const char* UI_VS =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "attribute vec4 a_color;\n"
    "uniform vec2 u_screen;\n"
    "varying vec2 v_uv;\n"
    "varying vec4 v_color;\n"
    "void main() {\n"
    "  vec2 p = a_pos / u_screen * 2.0 - 1.0;\n"
    "  gl_Position = vec4(p.x, -p.y, 0.0, 1.0);\n"
    "  v_uv = a_uv;\n"
    "  v_color = a_color;\n"
    "}\n";
const char* UI_FS =
    "precision mediump float;\n"
    "uniform sampler2D u_tex;\n"
    "uniform float u_tex_on;\n"
    "varying vec2 v_uv;\n"
    "varying vec4 v_color;\n"
    "void main() {\n"
    "  float a = mix(1.0, texture2D(u_tex, v_uv).a, u_tex_on);\n"
    "  gl_FragColor = vec4(v_color.rgb, v_color.a * a);\n"
    "}\n";

GLuint compile_shader(GLenum type, const char* src, const char* label) {
    GLuint s = glCreateShader(type);
    if (!s) return 0;
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        GLsizei n = 0;
        glGetShaderInfoLog(s, sizeof log - 1, &n, log);
        log[n < (GLsizei)sizeof log ? n : (GLsizei)sizeof log - 1] = 0;
        host_log("GL: %s shader compile failed: %s", label, log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint link_program(const char* vs_src, const char* fs_src, const char* label, const char* attribs[], int nattribs) {
    GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src, label);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src, label);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    for (int i = 0; i < nattribs; i++) glBindAttribLocation(p, i, attribs[i]);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        GLsizei n = 0;
        glGetProgramInfoLog(p, sizeof log - 1, &n, log);
        log[n < (GLsizei)sizeof log ? n : (GLsizei)sizeof log - 1] = 0;
        host_log("GL: %s program link failed: %s", label, log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

void build_atlas(void) {
    memset(g_atlas, 0, sizeof g_atlas);
    int ax = 0, ay = 0;
    for (int i = 0; i < 95; i++) {
        int w = menu_font_w[i];
        if (w <= 0) {
            g_glyphs[i] = {0, 0, 0, 0, 0};
            continue;
        }
        if (ax + w > ATLAS_W) {
            ax = 0;
            ay += MENU_FONT_H + 2;
        }
        if (ay + MENU_FONT_H > ATLAS_H) {
            host_log("UI: font atlas overflow at glyph %d", i);
            return;
        }
        for (int row = 0; row < MENU_FONT_H; row++) {
            for (int col = 0; col < w && ax + col < ATLAS_W; col++) {
                unsigned char a = menu_font_px[menu_font_off[i] + row * w + col];
                unsigned char* d = &g_atlas[((ay + row) * ATLAS_W + ax + col) * 4];
                d[0] = 255;
                d[1] = 255;
                d[2] = 255;
                d[3] = a;
            }
        }
        g_glyphs[i].w = w;
        g_glyphs[i].u0 = (float)ax / (float)ATLAS_W;
        g_glyphs[i].v0 = (float)ay / (float)ATLAS_H;
        g_glyphs[i].u1 = (float)(ax + w) / (float)ATLAS_W;
        g_glyphs[i].v1 = (float)(ay + MENU_FONT_H) / (float)ATLAS_H;
        ax += w + 1;
    }
}

void query_window_size(void) {
    EGLint w = 0, h = 0;
    if (eglQuerySurface(g_dpy, g_surf, EGL_WIDTH, &w) && eglQuerySurface(g_dpy, g_surf, EGL_HEIGHT, &h)) {
        if (w > 0 && h > 0) {
            g_win_w = w;
            g_win_h = h;
        }
    }
}

/* ------------------------------------------------------------------ UI draw */

void add_rect(float x, float y, float w, float h, float r, float gr, float b, float a) {
    if (g_nsolid + 6 > (int)(sizeof g_solid / sizeof g_solid[0])) return;
    Vtx* v = &g_solid[g_nsolid];
    float x1 = x + w, y1 = y + h;
    v[0] = {x, y, 0, 0, r, gr, b, a};
    v[1] = {x1, y, 0, 0, r, gr, b, a};
    v[2] = {x, y1, 0, 0, r, gr, b, a};
    v[3] = {x1, y, 0, 0, r, gr, b, a};
    v[4] = {x1, y1, 0, 0, r, gr, b, a};
    v[5] = {x, y1, 0, 0, r, gr, b, a};
    g_nsolid += 6;
}

float text_width(const char* s, float scale) {
    float w = 0;
    for (; *s; s++) {
        int i = (unsigned char)*s - 32;
        if (i < 0 || i >= 95) continue;
        w += (menu_font_w[i] + 1) * scale;
    }
    return w;
}

void add_text(const char* s, float x, float y, float scale, float r, float gr, float b, float a) {
    for (; *s; s++) {
        int i = (unsigned char)*s - 32;
        if (i < 0 || i >= 95) continue;
        int gw = menu_font_w[i];
        const GlyphUV& gl = g_glyphs[i];
        if (gw > 0 && *s != ' ') {
            if (g_ntext + 6 > (int)(sizeof g_text / sizeof g_text[0])) return;
            Vtx* v = &g_text[g_ntext];
            float x1 = x + gw * scale, y1 = y + MENU_FONT_H * scale;
            v[0] = {x, y, gl.u0, gl.v0, r, gr, b, a};
            v[1] = {x1, y, gl.u1, gl.v0, r, gr, b, a};
            v[2] = {x, y1, gl.u0, gl.v1, r, gr, b, a};
            v[3] = {x1, y, gl.u1, gl.v0, r, gr, b, a};
            v[4] = {x1, y1, gl.u1, gl.v1, r, gr, b, a};
            v[5] = {x, y1, gl.u0, gl.v1, r, gr, b, a};
            g_ntext += 6;
        }
        x += (gw + 1) * scale;
    }
}

void add_centered(const char* s, float cx, float y, float scale, float r, float gr, float b, float a) {
    add_text(s, cx - text_width(s, scale) * 0.5f, y, scale, r, gr, b, a);
}

void flush_ui_batch(Vtx* verts, int n, int use_tex);

void draw_vkb_overlay(float top) {
    if (!g_kb_visible || !g_ui_prog || !g_atlas_tex) return;
    float W = (float)g_win_w, H = (float)g_win_h;
    float unit = H / 1080.0f;
    if (unit < 0.5f) unit = 0.5f;
    if (top < 0.0f) top = 0.0f;
    float panel_h = H - top;
    if (panel_h < 20.0f) return;
    g_nsolid = 0;
    g_ntext = 0;

    /* Panel background and accent lines. */
    add_rect(0.0f, top, W, panel_h, 0.032f, 0.042f, 0.072f, 0.99f);
    add_rect(0.0f, top, W, 4.0f * unit, 0.96f, 0.76f, 0.36f, 1.0f);
    add_rect(0.0f, top + 4.0f * unit, W, 2.0f * unit, 0.20f, 0.26f, 0.40f, 1.0f);

    /* Hint bar. */
    static const char* HINT = "A TYPE   B DELETE   X SPACE   Y CASE   START OK   VIEW CANCEL";
    float hint_h = panel_h * 0.105f;
    float hint_scale = 0.92f * unit;
    float hw = text_width(HINT, hint_scale);
    float max_w = W * 0.94f;
    if (hw > max_w) hint_scale *= max_w / hw;
    float hint_y = top + 4.0f * unit + (hint_h - (float)MENU_FONT_H * hint_scale) * 0.5f;
    add_centered(HINT, W * 0.5f, hint_y, hint_scale, 0.70f, 0.78f, 0.92f, 1.0f);

    /* Key grid. */
    int count = 0;
    const VkbKey* keys = g_kb_page ? g_vkb_symbols : g_vkb_letters;
    count = g_kb_page ? (int)(sizeof g_vkb_symbols / sizeof g_vkb_symbols[0])
                      : (int)(sizeof g_vkb_letters / sizeof g_vkb_letters[0]);
    float pad_x = W * 0.028f;
    float gap = W * 0.006f;
    float grid_x = pad_x;
    float grid_w = W - 2.0f * pad_x;
    float cell = (grid_w - 9.0f * gap) / 10.0f;
    float rows_top = top + 4.0f * unit + hint_h;
    float rows_bottom_pad = panel_h * 0.045f;
    float rows_h = panel_h - (rows_top - top) - rows_bottom_pad;
    float row_h = (rows_h - 3.0f * gap) / 4.0f;
    if (cell < 4.0f || row_h < 4.0f) return;

    for (int i = 0; i < count; i++) {
        const VkbKey& k = keys[i];
        float kx = grid_x + k.x * (cell + gap);
        float kw = k.w * cell + (k.w - 1.0f) * gap;
        float ky = rows_top + (float)k.row * (row_h + gap);
        int selected = (i == g_kb_cursor);
        int flashing = (i == g_kb_flash);
        int is_ctrl = (k.action != VKB_ACT_LETTER && k.action != VKB_ACT_CHAR);
        int shift_key = (k.action == VKB_ACT_SHIFT && g_kb_shift);
        float br, bg, bb, fr, fg, fb, tr, tg, tb;
        if (selected) {
            br = 1.00f; bg = 0.86f; bb = 0.48f;
            fr = 0.93f; fg = 0.66f; fb = 0.24f;
            tr = 0.06f; tg = 0.07f; tb = 0.10f;
        } else if (flashing) {
            br = 0.72f; bg = 1.00f; bb = 0.78f;
            fr = 0.24f; fg = 0.62f; fb = 0.42f;
            tr = 0.95f; tg = 1.00f; tb = 0.96f;
        } else if (shift_key) {
            br = 0.96f; bg = 0.76f; bb = 0.36f;
            fr = 0.34f; fg = 0.31f; fb = 0.24f;
            tr = 1.00f; tg = 0.86f; tb = 0.52f;
        } else if (is_ctrl) {
            br = 0.25f; bg = 0.32f; bb = 0.48f;
            fr = 0.13f; fg = 0.17f; fb = 0.28f;
            tr = 0.88f; tg = 0.92f; tb = 1.00f;
        } else {
            br = 0.22f; bg = 0.29f; bb = 0.44f;
            fr = 0.09f; fg = 0.13f; fb = 0.23f;
            tr = 0.92f; tg = 0.95f; tb = 1.00f;
        }
        float bw = 2.5f * unit;
        if (bw > row_h * 0.09f) bw = row_h * 0.09f;
        add_rect(kx, ky, kw, row_h, br, bg, bb, 1.0f);
        add_rect(kx + bw, ky + bw, kw - 2.0f * bw, row_h - 2.0f * bw, fr, fg, fb, 1.0f);

        char label[8];
        const char* text = NULL;
        if (k.action == VKB_ACT_LETTER) {
            char c = (char)k.ch;
            if (g_kb_shift) c = (char)(c - 'a' + 'A');
            label[0] = c;
            label[1] = 0;
            text = label;
        } else {
            text = k.label ? k.label : "";
        }
        if (!text[0]) continue;
        float max_tw = kw - 4.0f * bw - 8.0f * unit;
        float max_th = row_h - 4.0f * bw - 4.0f * unit;
        float tw1 = text_width(text, 1.0f);
        float scale = max_th / (float)MENU_FONT_H;
        if (tw1 > 0.0f) {
            float sw = max_tw / tw1;
            if (sw < scale) scale = sw;
        }
        if (scale < 0.05f) scale = 0.05f;
        float tx = kx + (kw - text_width(text, scale)) * 0.5f;
        float ty = ky + (row_h - (float)MENU_FONT_H * scale) * 0.5f;
        add_text(text, tx, ty, scale, tr, tg, tb, 1.0f);
    }

    glViewport(0, 0, g_win_w, g_win_h);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    flush_ui_batch(g_solid, g_nsolid, 0);
    flush_ui_batch(g_text, g_ntext, 1);
    glDisable(GL_BLEND);
    glUseProgram(0);
}

void draw_fps_overlay(void) {
    if (!g_show_fps || !g_ui_prog || !g_atlas_tex) return;
    char text[32];
    if (g_fps_value >= 0.5f) snprintf(text, sizeof text, "%.1f FPS", g_fps_value);
    else snprintf(text, sizeof text, "-- FPS");
    float unit = (float)g_win_h / 1080.0f;
    if (unit < 0.5f) unit = 0.5f;
    float scale = 1.05f * unit;
    float pad_x = 12.0f * unit;
    float pad_y = 7.0f * unit;
    float margin = 28.0f * unit;
    float tw = text_width(text, scale);
    float th = (float)MENU_FONT_H * scale;
    float bx = margin, by = margin;
    if (bx + tw + pad_x * 2.0f > (float)g_win_w) bx = 0.0f;
    if (by + th + pad_y * 2.0f > (float)g_win_h) by = 0.0f;
    float fr = 0.86f, fg = 0.90f, fb = 0.95f;
    if (g_fps_value >= 55.0f) { fr = 0.55f; fg = 1.00f; fb = 0.62f; }
    else if (g_fps_value >= 45.0f) { fr = 1.00f; fg = 0.88f; fb = 0.40f; }
    else if (g_fps_value >= 0.5f) { fr = 1.00f; fg = 0.48f; fb = 0.42f; }
    g_nsolid = 0;
    g_ntext = 0;
    add_rect(bx, by, tw + pad_x * 2.0f, th + pad_y * 2.0f, 0.0f, 0.0f, 0.0f, 0.58f);
    add_text(text, bx + pad_x, by + pad_y, scale, fr, fg, fb, 1.0f);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    flush_ui_batch(g_solid, g_nsolid, 0);
    flush_ui_batch(g_text, g_ntext, 1);
    glDisable(GL_BLEND);
    glUseProgram(0);
}

void flush_ui_batch(Vtx* verts, int n, int use_tex) {
    if (n <= 0 || !g_ui_prog) return;
    glUseProgram(g_ui_prog);
    glUniform2f(g_ui_screen, (float)g_win_w, (float)g_win_h);
    glUniform1i(g_ui_tex, 0);
    glUniform1f(g_ui_tex_on, use_tex ? 1.0f : 0.0f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_atlas_tex);
    glEnableVertexAttribArray((GLuint)g_ui_pos);
    glEnableVertexAttribArray((GLuint)g_ui_uv);
    glEnableVertexAttribArray((GLuint)g_ui_col);
    glVertexAttribPointer((GLuint)g_ui_pos, 2, GL_FLOAT, GL_FALSE, sizeof(Vtx), &verts[0].x);
    glVertexAttribPointer((GLuint)g_ui_uv, 2, GL_FLOAT, GL_FALSE, sizeof(Vtx), &verts[0].u);
    glVertexAttribPointer((GLuint)g_ui_col, 4, GL_FLOAT, GL_FALSE, sizeof(Vtx), &verts[0].r);
    glDrawArrays(GL_TRIANGLES, 0, n);
    glDisableVertexAttribArray((GLuint)g_ui_pos);
    glDisableVertexAttribArray((GLuint)g_ui_uv);
    glDisableVertexAttribArray((GLuint)g_ui_col);
}

/* ------------------------------------------------------------------ FBO */

void destroy_fbo(void) {
    if (g_fbo) glDeleteFramebuffers(1, &g_fbo);
    if (g_fbo_tex) glDeleteTextures(1, &g_fbo_tex);
    g_fbo = 0;
    g_fbo_tex = 0;
    g_fbo_w = g_fbo_h = 0;
    g_fbo_ok = 0;
}

} /* namespace */

extern "C" int host_render_fbo_ready(void) { return g_fbo_ok; }
extern "C" unsigned host_render_fbo_id(void) { return (unsigned)g_fbo; }
extern "C" int host_render_fbo_size(int* w, int* h) {
    if (w) *w = g_fbo_w;
    if (h) *h = g_fbo_h;
    return g_fbo_ok;
}

extern "C" int host_render_resize_fbo(int w, int h) {
    if (!g_ready) return -1;
    if (w < 16) w = 16;
    if (h < 16) h = 16;
    if (w > g_max_tex) w = g_max_tex;
    if (h > g_max_tex) h = g_max_tex;
    if (g_fbo_ok && w == g_fbo_w && h == g_fbo_h) return 0;

    destroy_fbo();
    glGenTextures(1, &g_fbo_tex);
    glBindTexture(GL_TEXTURE_2D, g_fbo_tex);
    /* Host presentation samples this texture with bilinear filtering. FBO
       rendering does not use the sampler state, so set it once here. */
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) host_log("GL: FBO texture %dx%d upload error 0x%x", w, h, err);

    glGenFramebuffers(1, &g_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_fbo_tex, 0);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    g_fbo_w = w;
    g_fbo_h = h;
    g_fbo_ok = (st == GL_FRAMEBUFFER_COMPLETE) ? 1 : 0;
    host_log("GL: frontend FBO %ux%u %s (status 0x%x)", w, h, g_fbo_ok ? "ready" : "INCOMPLETE", st);
    return g_fbo_ok ? 0 : -1;
}

extern "C" int host_render_init(void) {
    if (g_ready) return 0;
    g_dpy = (EGLDisplay)host_egl_display();
    g_surf = (EGLSurface)host_egl_surface();
    g_ctx = (EGLContext)host_egl_context();
    if (g_dpy == EGL_NO_DISPLAY || g_surf == EGL_NO_SURFACE || g_ctx == EGL_NO_CONTEXT) {
        host_log("GL: no EGL display/surface/context");
        return -1;
    }
    if (host_gl_make_current() != 0) return -1;
    query_window_size();
    const char* ver = (const char*)glGetString(GL_VERSION);
    const char* ren = (const char*)glGetString(GL_RENDERER);
    const char* ven = (const char*)glGetString(GL_VENDOR);
    host_log("GL: version=%s | renderer=%s | vendor=%s", ver ? ver : "?", ren ? ren : "?", ven ? ven : "?");
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &g_max_tex);
    if (g_max_tex < 512) g_max_tex = 512;
    host_log("GL: max texture size %d, %s", (int)g_max_tex, host_egl_is_es3() ? "ES3 context" : "ES2 context");

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);

    static const char* ui_attribs[] = {"a_pos", "a_uv", "a_color"};
    g_ui_prog = link_program(UI_VS, UI_FS, "UI", ui_attribs, 3);
    if (g_ui_prog) {
        g_ui_pos = glGetAttribLocation(g_ui_prog, "a_pos");
        g_ui_uv = glGetAttribLocation(g_ui_prog, "a_uv");
        g_ui_col = glGetAttribLocation(g_ui_prog, "a_color");
        g_ui_screen = glGetUniformLocation(g_ui_prog, "u_screen");
        g_ui_tex = glGetUniformLocation(g_ui_prog, "u_tex");
        g_ui_tex_on = glGetUniformLocation(g_ui_prog, "u_tex_on");
    }

    build_atlas();
    glGenTextures(1, &g_atlas_tex);
    glBindTexture(GL_TEXTURE_2D, g_atlas_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, ATLAS_W, ATLAS_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, g_atlas);

    static const char* pres_attribs[] = {"a_pos", "a_uv"};
    g_pres_prog = link_program(PRES_VS, PRES_FS, "presenter", pres_attribs, 2);
    if (g_pres_prog) {
        g_pres_pos = glGetAttribLocation(g_pres_prog, "a_pos");
        g_pres_uv = glGetAttribLocation(g_pres_prog, "a_uv");
        g_pres_tex = glGetUniformLocation(g_pres_prog, "u_tex");
    }

    g_ready = 1;
    int r = host_render_resize_fbo(512, 384);
    if (r != 0) host_log("GL: initial FBO creation failed");
    host_log("GL: renderer ready (window %dx%d, ui program %s, presenter %s)", g_win_w, g_win_h,
             g_ui_prog ? "ok" : "MISSING", g_pres_prog ? "ok" : "MISSING");
    return 0;
}

extern "C" void host_render_upload_soft(const void* xrgb, int w, int h, int pitch) {
    if (!g_ready || !xrgb || w <= 0 || h <= 0) return;
    if (w > g_max_tex) w = g_max_tex;
    if (h > g_max_tex) h = g_max_tex;
    size_t need = (size_t)w * (size_t)h * 4u;
    if (need > g_soft_scratch_cap) {
        unsigned char* p = (unsigned char*)realloc(g_soft_scratch, need);
        if (!p) return;
        g_soft_scratch = p;
        g_soft_scratch_cap = need;
    }
    if ((size_t)pitch < (size_t)w * 4u) pitch = w * 4;
    const unsigned char* src = (const unsigned char*)xrgb;
    unsigned char* dst = g_soft_scratch;
    for (int y = 0; y < h; y++) {
        const unsigned char* row = src + (size_t)y * (size_t)pitch;
        unsigned char* out = dst + (size_t)y * (size_t)w * 4u;
        for (int x = 0; x < w; x++) {
            out[x * 4 + 0] = row[x * 4 + 2];
            out[x * 4 + 1] = row[x * 4 + 1];
            out[x * 4 + 2] = row[x * 4 + 0];
            out[x * 4 + 3] = 255;
        }
    }
    if (!g_soft_tex) {
        glGenTextures(1, &g_soft_tex);
        glBindTexture(GL_TEXTURE_2D, g_soft_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(GL_TEXTURE_2D, g_soft_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, dst);
    g_soft_w = w;
    g_soft_h = h;
}

extern "C" void host_render_set_fps(float fps) { g_fps_value = fps; }
extern "C" void host_render_set_fps_visible(int visible) { g_show_fps = visible != 0; }
extern "C" void host_render_set_vkb(int visible, int page, int shift, int cursor, int flash) {
    g_kb_visible = visible != 0;
    g_kb_page = page ? 1 : 0;
    g_kb_shift = shift != 0;
    g_kb_cursor = cursor;
    g_kb_flash = flash;
}

extern "C" void host_render_present(int src_w, int src_h, int is_hw) {
    if (!g_ready) return;
    /* Window size is fixed in practice; refresh it about twice per second. */
    if ((g_present_count++ & 127u) == 0u) query_window_size();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, g_win_w, g_win_h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    GLuint tex = 0;
    int tex_w = 0, tex_h = 0;
    if (is_hw) {
        if (g_fbo_tex && g_fbo_ok) { tex = g_fbo_tex; tex_w = g_fbo_w; tex_h = g_fbo_h; }
    } else if (g_soft_tex && g_soft_w > 0 && g_soft_h > 0) {
        tex = g_soft_tex; tex_w = g_soft_w; tex_h = g_soft_h;
    }
    if (!tex || !g_pres_prog) {
        host_gl_swap();
        return;
    }
    if (src_w <= 0 || src_h <= 0) { src_w = tex_w; src_h = tex_h; }

    /* Fit the source aspect ratio (512x384 = 4:3) into the window, as large as
       possible (1440x1080 at 1080p, 1920x1440 at 1440p, 2880x2160 at 4K).
       While the on-screen keyboard is open, the game moves to the top part of
       the screen so the text field stays visible above the keys. */
    float area_h = (float)g_win_h;
    if (g_kb_visible) area_h = floorf((float)g_win_h * 0.57f);
    float fit = (float)g_win_w / (float)src_w;
    float fy = area_h / (float)src_h;
    if (fy < fit) fit = fy;
    float scale = fit;
    int dst_w = (int)((float)src_w * scale + 0.5f);
    int dst_h = (int)((float)src_h * scale + 0.5f);
    if (dst_w > g_win_w) dst_w = g_win_w;
    if (dst_h > (int)area_h) dst_h = (int)area_h;
    int dst_x = (g_win_w - dst_w) / 2;
    int dst_y = (int)((area_h - (float)dst_h) * 0.5f + 0.5f);
    if (dst_x < 0) dst_x = 0;
    if (dst_y < 0) dst_y = 0;

    float x0 = (float)dst_x / (float)g_win_w * 2.0f - 1.0f;
    float x1 = (float)(dst_x + dst_w) / (float)g_win_w * 2.0f - 1.0f;
    float y0 = 1.0f - (float)dst_y / (float)g_win_h * 2.0f;
    float y1 = 1.0f - (float)(dst_y + dst_h) / (float)g_win_h * 2.0f;
    /* mkxp-z sets bottom_left_origin=false: the FBO image is already stored
       top-left origin (the core flips its projection for libretro), so v=0 is
       the top row for hardware frames as well as software XRGB8888 frames.
       Flipping V here showed the game upside down on the console. */
    float vtop = 0.0f;
    float vbot = 1.0f;
    const float verts[] = {
        x0, y0, 0.0f, vtop,
        x1, y0, 1.0f, vtop,
        x0, y1, 0.0f, vbot,
        x1, y0, 1.0f, vtop,
        x1, y1, 1.0f, vbot,
        x0, y1, 0.0f, vbot
    };
    glUseProgram(g_pres_prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUniform1i(g_pres_tex, 0);
    glEnableVertexAttribArray((GLuint)g_pres_pos);
    glEnableVertexAttribArray((GLuint)g_pres_uv);
    glVertexAttribPointer((GLuint)g_pres_pos, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), &verts[0]);
    glVertexAttribPointer((GLuint)g_pres_uv, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), &verts[2]);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisableVertexAttribArray((GLuint)g_pres_pos);
    glDisableVertexAttribArray((GLuint)g_pres_uv);
    glUseProgram(0);

    draw_fps_overlay();
    if (g_kb_visible) draw_vkb_overlay(area_h);

    host_gl_swap();
}

extern "C" void host_render_message(const char* title, const char* const* lines, int nlines, int frame,
                                    int accent_r, int accent_g, int accent_b, const char* footer) {
    if (!g_ready) return;
    query_window_size();
    float W = (float)g_win_w, H = (float)g_win_h;
    float unit = H / 1080.0f;

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, g_win_w, g_win_h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.035f, 0.035f, 0.045f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    g_nsolid = 0;
    g_ntext = 0;
    float ar = accent_r / 255.0f, ag = accent_g / 255.0f, ab = accent_b / 255.0f;
    add_rect(0, H * 0.06f, W, H * 0.19f, 0.10f, 0.10f, 0.12f, 0.98f);
    add_rect(0, H * 0.06f, W, 6.0f * unit, ar, ag, ab, 1.0f);
    add_rect(0, H * 0.25f, W, 4.0f * unit, 0.32f, 0.32f, 0.36f, 1.0f);
    add_rect(0, H * 0.87f, W, 4.0f * unit, 0.32f, 0.32f, 0.36f, 1.0f);

    float title_scale = 2.5f * unit;
    if (title) {
        float tw = text_width(title, title_scale);
        if (tw > W * 0.88f) title_scale *= (W * 0.88f) / tw;
    }
    if (title) add_centered(title, W * 0.5f, H * 0.105f, title_scale, ar * 1.20f > 1 ? 1.0f : ar * 1.20f,
                            ag * 1.20f > 1 ? 1.0f : ag * 1.20f, ab * 1.20f > 1 ? 1.0f : ab * 1.20f, 1.0f);
    if (footer) {
        float fs = 1.15f * unit;
        float fw = text_width(footer, fs);
        if (fw > W * 0.90f) fs *= (W * 0.90f) / fw;
        float blink = (float)(0.72 + 0.28 * (((frame / 24) & 1) ? 1.0 : 0.0));
        add_centered(footer, W * 0.5f, H * 0.915f, fs, ar * blink, ag * blink, ab * blink, 1.0f);
    }

    float x = W * 0.075f;
    float y = H * 0.30f;
    float base_scale = 1.32f * unit;
    float step = 37.0f * unit;
    if (nlines > 0) {
        float avail = H * 0.52f;
        if ((nlines - 1) * step > avail) step = avail / (float)(nlines - 1 > 0 ? nlines - 1 : 1);
        if (step < 24.0f * unit) step = 24.0f * unit;
    }
    for (int i = 0; i < nlines; i++) {
        const char* s = lines[i];
        if (!s) continue;
        float scale = base_scale;
        int heading = (s[0] == '#'); /* '#' marks a heading line */
        if (heading) s++;
        if (heading) scale *= 1.10f;
        float tw = text_width(s, scale);
        if (tw > W * 0.86f) scale *= (W * 0.86f) / tw;
        if (heading) add_text(s, x, y, scale, 1.0f, 0.93f, 0.72f, 1.0f);
        else add_text(s, x, y, scale, 0.88f, 0.90f, 0.93f, 1.0f);
        y += step;
    }

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    flush_ui_batch(g_solid, g_nsolid, 0);
    flush_ui_batch(g_text, g_ntext, 1);
    glDisable(GL_BLEND);
    glUseProgram(0);
    host_gl_swap();
}

extern "C" void host_render_shutdown(void) {
    if (!g_ready) return;
    destroy_fbo();
    if (g_soft_tex) glDeleteTextures(1, &g_soft_tex);
    if (g_atlas_tex) glDeleteTextures(1, &g_atlas_tex);
    if (g_pres_prog) glDeleteProgram(g_pres_prog);
    if (g_ui_prog) glDeleteProgram(g_ui_prog);
    g_soft_tex = g_atlas_tex = g_pres_prog = g_ui_prog = 0;
    free(g_soft_scratch);
    g_soft_scratch = NULL;
    g_soft_scratch_cap = 0;
    g_soft_w = g_soft_h = 0;
    g_win_w = g_win_h = 0;
    g_fps_value = -1.0f;
    g_kb_visible = 0;
    g_kb_page = 0;
    g_kb_shift = 1;
    g_kb_cursor = 0;
    g_kb_flash = -1;
    g_ready = 0;
}
