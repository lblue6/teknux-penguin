// Clean-room 32-bit LD_PRELOAD compatibility shim for Dead Heat (Namco System ES1)
// on SteamOS / Mesa RADV (AMD):
// 1. Enforces centered 4:3 pillarbox presentation with custom bezel.bmp framing.
// 2. Renders Teknux Penguin's in-framebuffer Pause / Exit overlay (L1 + R1) so it
//    works reliably in Steam Deck Gaming Mode (Gamescope).
// 3. Polls Steam Deck gamepad (/dev/input/js0..js3) for overlay navigation and
//    logs startup diagnostics to deadheat_hook.log.

#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/joystick.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "../common/teknux_overlay_font.h"

#define DH_API __attribute__((visibility("default")))

static FILE* g_log = NULL;
static uint32_t g_bezel_tex = 0;
static int g_bezel_load_tried = 0;
static int g_host_win_w = 1280;
static int g_host_win_h = 800;
static int g_in_overlay = 0;
static volatile int g_exit_overlay_open = 0;
static volatile int g_exit_selected = 1; /* 0 = EXIT GAME, 1 = CANCEL */
static int g_pad_thread_started = 0;

typedef void (*GlViewportFn)(int, int, int, int);
static GlViewportFn g_real_glViewport = NULL;

static void dh_log(const char* msg) {
    if (!g_log) {
        g_log = fopen("deadheat_hook.log", "a");
    }
    if (g_log) {
        fprintf(g_log, "[deadheat_hook] %s\n", msg);
        fflush(g_log);
    }
}

static void load_bezel_texture_if_needed(void) {
    if (g_bezel_load_tried) {
        return;
    }
    g_bezel_load_tried = 1;

    FILE* f = fopen("bezel.bmp", "rb");
    if (!f) {
        dh_log("bezel.bmp not found in working directory");
        return;
    }
    uint8_t hdr[54];
    if (fread(hdr, 1, 54, f) != 54 || hdr[0] != 'B' || hdr[1] != 'M') {
        fclose(f);
        return;
    }
    const uint32_t data_off = (uint32_t)hdr[10] | ((uint32_t)hdr[11] << 8) |
                              ((uint32_t)hdr[12] << 16) | ((uint32_t)hdr[13] << 24);
    const int32_t raw_w = (int32_t)((uint32_t)hdr[18] | ((uint32_t)hdr[19] << 8) |
                                    ((uint32_t)hdr[20] << 16) | ((uint32_t)hdr[21] << 24));
    const int32_t raw_h = (int32_t)((uint32_t)hdr[22] | ((uint32_t)hdr[23] << 8) |
                                    ((uint32_t)hdr[24] << 16) | ((uint32_t)hdr[25] << 24));
    const uint16_t bpp = (uint16_t)(hdr[28] | (hdr[29] << 8));
    const int top_down = (raw_h < 0);
    const int w = raw_w;
    const int h = top_down ? -raw_h : raw_h;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || (bpp != 24 && bpp != 32)) {
        fclose(f);
        return;
    }

    const int bytes_per_px = bpp / 8;
    const size_t row_stride = (size_t)((w * bytes_per_px + 3) & ~3);
    uint8_t* raw = (uint8_t*)malloc(row_stride * (size_t)h);
    uint8_t* rgba = (uint8_t*)malloc((size_t)w * (size_t)h * 4);
    if (!raw || !rgba) {
        free(raw);
        free(rgba);
        fclose(f);
        return;
    }

    fseek(f, (long)data_off, SEEK_SET);
    const size_t got = fread(raw, 1, row_stride * (size_t)h, f);
    fclose(f);
    if (got != row_stride * (size_t)h) {
        free(raw);
        free(rgba);
        return;
    }

    for (int y = 0; y < h; ++y) {
        /* OpenGL texture origin (v=0) is bottom-left. */
        const int src_y = top_down ? (h - 1 - y) : y;
        const uint8_t* src = raw + (size_t)src_y * row_stride;
        uint8_t* dst = rgba + (size_t)y * (size_t)w * 4;
        for (int x = 0; x < w; ++x) {
            dst[x * 4 + 0] = src[x * bytes_per_px + 2]; /* R */
            dst[x * 4 + 1] = src[x * bytes_per_px + 1]; /* G */
            dst[x * 4 + 2] = src[x * bytes_per_px + 0]; /* B */
            dst[x * 4 + 3] = 255;
        }
    }
    free(raw);

    typedef void (*GlGenTexFn)(int, uint32_t*);
    typedef void (*GlBindTexFn)(uint32_t, uint32_t);
    typedef void (*GlTexParamiFn)(uint32_t, uint32_t, int);
    typedef void (*GlTexImage2DFn)(uint32_t, int, int, int, int, int, uint32_t, uint32_t, const void*);
    typedef void (*GlPixelStoreiFn)(uint32_t, int);

    GlGenTexFn fn_gen = (GlGenTexFn)dlsym(RTLD_NEXT, "glGenTextures");
    GlBindTexFn fn_bind = (GlBindTexFn)dlsym(RTLD_NEXT, "glBindTexture");
    GlTexParamiFn fn_param = (GlTexParamiFn)dlsym(RTLD_NEXT, "glTexParameteri");
    GlTexImage2DFn fn_img = (GlTexImage2DFn)dlsym(RTLD_NEXT, "glTexImage2D");
    GlPixelStoreiFn fn_store = (GlPixelStoreiFn)dlsym(RTLD_NEXT, "glPixelStorei");

    if (fn_gen && fn_bind && fn_param && fn_img) {
        fn_gen(1, &g_bezel_tex);
        fn_bind(0x0DE1u /* GL_TEXTURE_2D */, g_bezel_tex);
        if (fn_store) fn_store(0x0CF5u /* GL_UNPACK_ALIGNMENT */, 1);
        fn_param(0x0DE1u, 0x2801u /* GL_TEXTURE_MIN_FILTER */, 0x2601 /* GL_LINEAR */);
        fn_param(0x0DE1u, 0x2800u /* GL_TEXTURE_MAG_FILTER */, 0x2601 /* GL_LINEAR */);
        fn_param(0x0DE1u, 0x2802u /* GL_TEXTURE_WRAP_S */, 0x812F /* GL_CLAMP_TO_EDGE */);
        fn_param(0x0DE1u, 0x2803u /* GL_TEXTURE_WRAP_T */, 0x812F /* GL_CLAMP_TO_EDGE */);
        fn_img(0x0DE1u, 0, 0x1908 /* GL_RGBA */, w, h, 0, 0x1908, 0x1401 /* GL_UNSIGNED_BYTE */, rgba);
        dh_log("Loaded Dead Heat 4:3 arcade bezel texture (bezel.bmp)");
    }
    free(rgba);
}

static void draw_bezel_and_exit_overlay(void) {
    if (!g_real_glViewport) {
        g_real_glViewport = (GlViewportFn)dlsym(RTLD_NEXT, "glViewport");
    }
    if (!g_real_glViewport) {
        return;
    }

    typedef void (*GlPushAttribFn)(uint32_t);
    typedef void (*GlPopAttribFn)(void);
    typedef void (*GlGetIntegervFn)(uint32_t, int*);
    typedef void (*GlMatrixModeFn)(uint32_t);
    typedef void (*GlPushMatrixFn)(void);
    typedef void (*GlPopMatrixFn)(void);
    typedef void (*GlLoadIdentFn)(void);
    typedef void (*GlEnableFn)(uint32_t);
    typedef void (*GlDisableFn)(uint32_t);
    typedef void (*GlBindTexFn)(uint32_t, uint32_t);
    typedef void (*GlTexEnviFn)(uint32_t, uint32_t, int);
    typedef void (*GlColor4fFn)(float, float, float, float);
    typedef void (*GlBeginFn)(uint32_t);
    typedef void (*GlEndFn)(void);
    typedef void (*GlTexCoord2fFn)(float, float);
    typedef void (*GlVertex2fFn)(float, float);
    typedef void (*GlBlendFuncFn)(uint32_t, uint32_t);
    typedef void (*GlUseProgramFn)(uint32_t);
    typedef void (*GlActiveTexFn)(uint32_t);

    static GlPushAttribFn  fn_push_attrib = NULL;
    static GlPopAttribFn   fn_pop_attrib  = NULL;
    static GlGetIntegervFn fn_get_iv      = NULL;
    static GlMatrixModeFn  fn_matrix_mode = NULL;
    static GlPushMatrixFn  fn_push_matrix = NULL;
    static GlPopMatrixFn   fn_pop_matrix  = NULL;
    static GlLoadIdentFn   fn_load_ident  = NULL;
    static GlEnableFn      fn_enable      = NULL;
    static GlDisableFn     fn_disable     = NULL;
    static GlBindTexFn     fn_bind_tex    = NULL;
    static GlTexEnviFn     fn_tex_envi    = NULL;
    static GlColor4fFn     fn_color4f     = NULL;
    static GlBeginFn       fn_begin       = NULL;
    static GlEndFn         fn_end         = NULL;
    static GlTexCoord2fFn  fn_texcoord2f  = NULL;
    static GlVertex2fFn    fn_vertex2f    = NULL;
    static GlBlendFuncFn   fn_blend_func  = NULL;
    static GlUseProgramFn  fn_use_prog    = NULL;
    static GlActiveTexFn   fn_active_tex  = NULL;

    if (!fn_push_attrib) {
        fn_push_attrib = (GlPushAttribFn)dlsym(RTLD_NEXT, "glPushAttrib");
        fn_pop_attrib  = (GlPopAttribFn)dlsym(RTLD_NEXT, "glPopAttrib");
        fn_get_iv      = (GlGetIntegervFn)dlsym(RTLD_NEXT, "glGetIntegerv");
        fn_matrix_mode = (GlMatrixModeFn)dlsym(RTLD_NEXT, "glMatrixMode");
        fn_push_matrix = (GlPushMatrixFn)dlsym(RTLD_NEXT, "glPushMatrix");
        fn_pop_matrix  = (GlPopMatrixFn)dlsym(RTLD_NEXT, "glPopMatrix");
        fn_load_ident  = (GlLoadIdentFn)dlsym(RTLD_NEXT, "glLoadIdentity");
        fn_enable      = (GlEnableFn)dlsym(RTLD_NEXT, "glEnable");
        fn_disable     = (GlDisableFn)dlsym(RTLD_NEXT, "glDisable");
        fn_bind_tex    = (GlBindTexFn)dlsym(RTLD_NEXT, "glBindTexture");
        fn_tex_envi    = (GlTexEnviFn)dlsym(RTLD_NEXT, "glTexEnvi");
        fn_color4f     = (GlColor4fFn)dlsym(RTLD_NEXT, "glColor4f");
        fn_begin       = (GlBeginFn)dlsym(RTLD_NEXT, "glBegin");
        fn_end         = (GlEndFn)dlsym(RTLD_NEXT, "glEnd");
        fn_texcoord2f  = (GlTexCoord2fFn)dlsym(RTLD_NEXT, "glTexCoord2f");
        fn_vertex2f    = (GlVertex2fFn)dlsym(RTLD_NEXT, "glVertex2f");
        fn_blend_func  = (GlBlendFuncFn)dlsym(RTLD_NEXT, "glBlendFunc");
        fn_use_prog    = (GlUseProgramFn)dlsym(RTLD_NEXT, "glUseProgram");
        fn_active_tex  = (GlActiveTexFn)dlsym(RTLD_NEXT, "glActiveTexture");
    }

    if (!fn_push_attrib || !fn_pop_attrib || !fn_get_iv || !fn_matrix_mode ||
        !fn_push_matrix || !fn_pop_matrix || !fn_load_ident || !fn_enable ||
        !fn_disable || !fn_bind_tex || !fn_color4f || !fn_begin || !fn_end ||
        !fn_texcoord2f || !fn_vertex2f) {
        return;
    }

    int target_w = (g_host_win_h * 4) / 3;
    if (target_w > g_host_win_w) target_w = g_host_win_w;
    const int off_x = (g_host_win_w - target_w) / 2;

    load_bezel_texture_if_needed();
    if ((g_bezel_tex == 0 || off_x <= 0) && !g_exit_overlay_open) {
        return;
    }

    g_in_overlay = 1;
    fn_push_attrib(0x000FFFFFu);

    int prev_vp[4] = {0, 0, g_host_win_w, g_host_win_h};
    int prev_mm = 0x1700;
    int prev_tex = 0;
    int prev_prog = 0;
    fn_get_iv(0x0BA2u /* GL_VIEWPORT */, prev_vp);
    fn_get_iv(0x0BA0u /* GL_MATRIX_MODE */, &prev_mm);
    if (fn_use_prog) {
        fn_get_iv(0x8B8Du /* GL_CURRENT_PROGRAM */, &prev_prog);
        if (prev_prog != 0) fn_use_prog(0);
    }
    if (fn_active_tex) fn_active_tex(0x84C0u /* GL_TEXTURE0 */);
    fn_get_iv(0x8069u /* GL_TEXTURE_BINDING_2D */, &prev_tex);

    fn_matrix_mode(0x1701u); fn_push_matrix(); fn_load_ident();
    fn_matrix_mode(0x1700u); fn_push_matrix(); fn_load_ident();
    fn_matrix_mode(0x1702u); fn_push_matrix(); fn_load_ident();

    fn_disable(0x0B71u /* GL_DEPTH_TEST */);
    fn_disable(0x0BE2u /* GL_BLEND */);
    fn_disable(0x0C11u /* GL_SCISSOR_TEST */);
    fn_disable(0x0BC0u /* GL_ALPHA_TEST */);
    fn_disable(0x0B50u /* GL_LIGHTING */);
    fn_disable(0x0B44u /* GL_CULL_FACE */);
    fn_disable(0x0B60u /* GL_FOG */);

    if (g_bezel_tex != 0 && off_x > 0) {
        fn_enable(0x0DE1u /* GL_TEXTURE_2D */);
        fn_bind_tex(0x0DE1u, g_bezel_tex);
        if (fn_tex_envi) fn_tex_envi(0x2300u, 0x2200u, 0x1E01);
        fn_color4f(1.0f, 1.0f, 1.0f, 1.0f);

        g_real_glViewport(0, 0, off_x, g_host_win_h);
        fn_begin(0x0007u);
        fn_texcoord2f(0.0f, 0.0f); fn_vertex2f(-1.0f, -1.0f);
        fn_texcoord2f(0.5f, 0.0f); fn_vertex2f( 1.0f, -1.0f);
        fn_texcoord2f(0.5f, 1.0f); fn_vertex2f( 1.0f,  1.0f);
        fn_texcoord2f(0.0f, 1.0f); fn_vertex2f(-1.0f,  1.0f);
        fn_end();

        const int right_w = g_host_win_w - (off_x + target_w);
        if (right_w > 0) {
            g_real_glViewport(off_x + target_w, 0, right_w, g_host_win_h);
            fn_begin(0x0007u);
            fn_texcoord2f(0.5f, 0.0f); fn_vertex2f(-1.0f, -1.0f);
            fn_texcoord2f(1.0f, 0.0f); fn_vertex2f( 1.0f, -1.0f);
            fn_texcoord2f(1.0f, 1.0f); fn_vertex2f( 1.0f,  1.0f);
            fn_texcoord2f(0.5f, 1.0f); fn_vertex2f(-1.0f,  1.0f);
            fn_end();
        }
    }

    if (g_exit_overlay_open) {
        const float W = (float)g_host_win_w;
        const float H = (float)g_host_win_h;
        const float sx = W / 1280.0f;
        const float sy = H / 800.0f;
        const float sc = (sx < sy) ? sx : sy;

        g_real_glViewport(0, 0, g_host_win_w, g_host_win_h);
        fn_disable(0x0DE1u);
        fn_enable(0x0BE2u);
        if (fn_blend_func) fn_blend_func(0x0302u, 0x0303u);

        #define DH_RECT(px, py, pw, ph, r, g, b, a) do { \
            float x0 = ((px) / W) * 2.0f - 1.0f; \
            float x1 = (((px) + (pw)) / W) * 2.0f - 1.0f; \
            float y0 = 1.0f - ((py) / H) * 2.0f; \
            float y1 = 1.0f - (((py) + (ph)) / H) * 2.0f; \
            fn_color4f((r), (g), (b), (a)); \
            fn_begin(0x0007u); \
            fn_vertex2f(x0, y0); fn_vertex2f(x1, y0); \
            fn_vertex2f(x1, y1); fn_vertex2f(x0, y1); \
            fn_end(); \
        } while (0)

        #define DH_TEXT_AT(str, ox, oy, scale_px, r, g, b) do { \
            const char* _s = (str); \
            size_t _len = strlen(_s); \
            float _ps = (scale_px) * sc; \
            fn_color4f((r), (g), (b), 1.0f); \
            fn_begin(0x0007u); \
            for (size_t _i = 0; _i < _len; ++_i) { \
                uint8_t _rows[7]; \
                teknux_glyph_rows(_s[_i], _rows); \
                for (int _ry = 0; _ry < 7; ++_ry) { \
                    for (int _rx = 0; _rx < 5; ++_rx) { \
                        if (_rows[_ry] & (1u << (4 - _rx))) { \
                            float _px = (ox) + ((float)_i * 6.0f + (float)_rx) * _ps; \
                            float _py = (oy) + (float)_ry * _ps; \
                            float _x0 = (_px / W) * 2.0f - 1.0f; \
                            float _x1 = ((_px + _ps) / W) * 2.0f - 1.0f; \
                            float _y0 = 1.0f - (_py / H) * 2.0f; \
                            float _y1 = 1.0f - ((_py + _ps) / H) * 2.0f; \
                            fn_vertex2f(_x0, _y0); fn_vertex2f(_x1, _y0); \
                            fn_vertex2f(_x1, _y1); fn_vertex2f(_x0, _y1); \
                        } \
                    } \
                } \
            } \
            fn_end(); \
        } while (0)

        #define DH_TEXT_CENTER(str, cy, scale_px, r, g, b) do { \
            float _ps = (scale_px) * sc; \
            float _tw = (float)strlen(str) * 6.0f * _ps - _ps; \
            DH_TEXT_AT(str, (W - _tw) * 0.5f, (cy), (scale_px), (r), (g), (b)); \
        } while (0)

        #define DH_TEXT_BOX(str, bx, by, bw, bh, scale_px, r, g, b) do { \
            float _ps = (scale_px) * sc; \
            float _tw = (float)strlen(str) * 6.0f * _ps - _ps; \
            float _th = 7.0f * _ps; \
            DH_TEXT_AT(str, (bx) + ((bw) - _tw) * 0.5f, (by) + ((bh) - _th) * 0.5f, (scale_px), (r), (g), (b)); \
        } while (0)

        DH_RECT(0.0f, 0.0f, W, H, 0.0f, 0.0f, 0.0f, 0.60f);

        const float cw = 520.0f * sc;
        const float ch = 240.0f * sc;
        const float cx = (W - cw) * 0.5f;
        const float cy = (H - ch) * 0.5f;

        DH_RECT(cx - 2.0f * sc, cy - 2.0f * sc, cw + 4.0f * sc, ch + 4.0f * sc, 0.165f, 0.212f, 0.282f, 1.0f);
        DH_RECT(cx, cy, cw, ch, 0.082f, 0.110f, 0.149f, 0.98f);
        DH_RECT(cx, cy, cw, 5.0f * sc, 0.878f, 0.102f, 0.133f, 1.0f);
        DH_RECT(cx, cy + ch - 4.0f * sc, cw, 4.0f * sc, 0.106f, 0.631f, 0.886f, 1.0f);

        DH_TEXT_CENTER("TEKNUX PENGUIN", cy + 28.0f * sc, 3.2f, 0.949f, 0.965f, 0.980f);
        DH_TEXT_CENTER("EXIT DEAD HEAT?", cy + 74.0f * sc, 2.2f, 0.647f, 0.710f, 0.788f);

        const float btn_w = 210.0f * sc;
        const float btn_h = 54.0f * sc;
        const float gap   = 24.0f * sc;
        const float bx0   = cx + (cw - (btn_w * 2.0f + gap)) * 0.5f;
        const float bx1   = bx0 + btn_w + gap;
        const float by    = cy + 122.0f * sc;
        const int sel     = g_exit_selected;

        if (sel == 0) {
            DH_RECT(bx0 - 3.0f * sc, by - 3.0f * sc, btn_w + 6.0f * sc, btn_h + 6.0f * sc, 0.95f, 0.97f, 1.0f, 1.0f);
            DH_RECT(bx0, by, btn_w, btn_h, 0.96f, 0.18f, 0.21f, 1.0f);
        } else {
            DH_RECT(bx0, by, btn_w, btn_h, 0.65f, 0.10f, 0.13f, 1.0f);
        }
        if (sel == 1) {
            DH_RECT(bx1 - 3.0f * sc, by - 3.0f * sc, btn_w + 6.0f * sc, btn_h + 6.0f * sc, 0.95f, 0.97f, 1.0f, 1.0f);
            DH_RECT(bx1, by, btn_w, btn_h, 0.16f, 0.72f, 0.98f, 1.0f);
        } else {
            DH_RECT(bx1, by, btn_w, btn_h, 0.10f, 0.45f, 0.65f, 1.0f);
        }

        DH_TEXT_BOX("EXIT GAME", bx0, by, btn_w, btn_h, 2.2f, 0.98f, 0.99f, 1.0f);
        DH_TEXT_BOX("CANCEL",    bx1, by, btn_w, btn_h, 2.2f, 0.98f, 0.99f, 1.0f);
        DH_TEXT_CENTER("A: CONFIRM   B: BACK", cy + 198.0f * sc, 1.7f, 0.56f, 0.63f, 0.72f);

        #undef DH_TEXT_BOX
        #undef DH_TEXT_CENTER
        #undef DH_TEXT_AT
        #undef DH_RECT
        fn_disable(0x0BE2u);
    }

    fn_bind_tex(0x0DE1u, (uint32_t)prev_tex);
    if (fn_use_prog && prev_prog != 0) fn_use_prog((uint32_t)prev_prog);
    fn_matrix_mode(0x1702u); fn_pop_matrix();
    fn_matrix_mode(0x1700u); fn_pop_matrix();
    fn_matrix_mode(0x1701u); fn_pop_matrix();
    fn_matrix_mode((uint32_t)prev_mm);
    g_real_glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
    fn_pop_attrib();
    g_in_overlay = 0;
}

/* Clamp default-framebuffer (FBO 0) fullscreen viewports cleanly into the centered
   4:3 region on 1280x800 without altering internal offscreen 1360x768 FBO passes. */
DH_API void glViewport(int x, int y, int w, int h) {
    typedef void (*GlGetIntegervFn)(uint32_t, int*);
    static GlGetIntegervFn fn_get_iv = NULL;
    if (!g_real_glViewport) {
        g_real_glViewport = (GlViewportFn)dlsym(RTLD_NEXT, "glViewport");
    }
    if (!fn_get_iv) {
        fn_get_iv = (GlGetIntegervFn)dlsym(RTLD_NEXT, "glGetIntegerv");
    }
    if (!g_real_glViewport) {
        return;
    }
    if (!g_in_overlay && x == 0 && y == 0 && w >= 640 && h >= 480) {
        int cur_fbo = 0;
        if (fn_get_iv) {
            fn_get_iv(0x8CA6u /* GL_DRAW_FRAMEBUFFER_BINDING */, &cur_fbo);
        }
        if (cur_fbo == 0) {
            int target_w = (g_host_win_h * 4) / 3;
            if (target_w > g_host_win_w) target_w = g_host_win_w;
            int off_x = (g_host_win_w - target_w) / 2;
            if (off_x > 0) {
                g_real_glViewport(off_x, 0, target_w, g_host_win_h);
                return;
            }
        }
    }
    g_real_glViewport(x, y, w, h);
}

DH_API void glXSwapBuffers(void* dpy, unsigned long drawable) {
    static void (*real_fn)(void*, unsigned long) = NULL;
    if (!real_fn) {
        real_fn = (void (*)(void*, unsigned long))dlsym(RTLD_NEXT, "glXSwapBuffers");
    }
    draw_bezel_and_exit_overlay();
    if (real_fn) {
        real_fn(dpy, drawable);
    }
}

DH_API void SDL_GL_SwapBuffers(void) {
    static void (*real_fn)(void) = NULL;
    if (!real_fn) {
        real_fn = (void (*)(void))dlsym(RTLD_NEXT, "SDL_GL_SwapBuffers");
    }
    draw_bezel_and_exit_overlay();
    if (real_fn) {
        real_fn();
    }
}

/* Suppress shell commands like `su -c 'sh ./data/arping.sh ...'` that otherwise
   hang on stdin waiting for a root password prompt on SteamOS. */
DH_API int system(const char* command) {
    char buf[192];
    snprintf(buf, sizeof(buf), "Suppressed system('%s')", command ? command : "");
    dh_log(buf);
    return 0;
}

/* Strip unsupported GLX alpha / multisample / accumulation / swap-control attributes
   so XWayland + Mesa RADV always selects a valid 24/32-bit GLX visual on Steam Deck. */
DH_API int SDL_GL_SetAttribute(int attr, int value) {
    typedef int (*SdlGlSetAttrFn)(int, int);
    static SdlGlSetAttrFn real_fn = NULL;
    if (!real_fn) {
        real_fn = (SdlGlSetAttrFn)dlsym(RTLD_NEXT, "SDL_GL_SetAttribute");
    }
    /* attr 3 = SDL_GL_ALPHA_SIZE (XWayland root visual has 0 alpha bits),
       7..14 = ACCUM / STEREO / MULTISAMPLE, >=15 = deprecated/swap-control */
    if (attr == 3) {
        value = 0;
    } else if (attr >= 7) {
        return 0;
    }
    return real_fn ? real_fn(attr, value) : 0;
}

DH_API void* SDL_SetVideoMode(int width, int height, int bpp, uint32_t flags) {
    typedef void* (*SdlSetVideoModeFn)(int, int, int, uint32_t);
    static SdlSetVideoModeFn real_fn = NULL;
    if (!real_fn) {
        real_fn = (SdlSetVideoModeFn)dlsym(RTLD_NEXT, "SDL_SetVideoMode");
    }
    if (!real_fn) {
        return NULL;
    }
    /* Force 1280x800 OpenGL surface on Steam Deck; fall back to windowed mode if
       X11/Desktop Mode rejects an exclusive fullscreen visual/mode switch. */
    g_host_win_w = 1280;
    g_host_win_h = 800;
    uint32_t fs_flags = flags | 0x80000000u /* SDL_FULLSCREEN */;
    void* surf = real_fn(1280, 800, 32, fs_flags);
    if (!surf) {
        surf = real_fn(1280, 800, 0, flags & ~0x80000000u);
    }
    char buf[192];
    snprintf(buf, sizeof(buf), "SDL_SetVideoMode(%dx%d bpp=%d flags=0x%x) -> surf=%p",
             width, height, bpp, (unsigned)flags, surf);
    dh_log(buf);
    return surf;
}

DH_API void glutSwapBuffers(void) {
    static void (*real_fn)(void) = NULL;
    if (!real_fn) {
        real_fn = (void (*)(void))dlsym(RTLD_NEXT, "glutSwapBuffers");
    }
    draw_bezel_and_exit_overlay();
    if (real_fn) {
        real_fn();
    }
}

static void* pad_thread_proc(void* arg) {
    (void)arg;
    int fd = -1;
    uint32_t btn_state = 0;
    uint32_t prev_btn_state = 0;
    int16_t lx = 0;
    int16_t hat_x = 0;
    int combo_latched = 0;

    for (;;) {
        if (fd < 0) {
            for (int i = 0; i < 4; ++i) {
                char path[32];
                snprintf(path, sizeof(path), "/dev/input/js%d", i);
                fd = open(path, O_RDONLY | O_NONBLOCK);
                if (fd >= 0) {
                    dh_log("Connected Steam Deck gamepad for Dead Heat Pause/Exit overlay");
                    break;
                }
            }
            if (fd < 0) {
                usleep(250000);
                continue;
            }
        }

        struct js_event ev;
        while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
            uint8_t type = ev.type & ~JS_EVENT_INIT;
            if (type == JS_EVENT_BUTTON && ev.number < 32) {
                if (ev.value) btn_state |= (1u << ev.number);
                else          btn_state &= ~(1u << ev.number);
            } else if (type == JS_EVENT_AXIS) {
                if (ev.number == 0)      lx = ev.value;
                else if (ev.number == 6) hat_x = ev.value;
            }
        }

        const uint32_t edge = btn_state & ~prev_btn_state;
        prev_btn_state = btn_state;

        const int combo_now = ((btn_state & (1u << 4)) && (btn_state & (1u << 5))) ? 1 : 0;
        if (combo_now && !combo_latched) {
            combo_latched = 1;
            if (!g_exit_overlay_open) {
                g_exit_selected = 1;
                g_exit_overlay_open = 1;
                dh_log("Opened Dead Heat Pause/Exit overlay (L1+R1)");
            } else {
                g_exit_overlay_open = 0;
            }
        } else if (!combo_now) {
            combo_latched = 0;
        }

        if (g_exit_overlay_open) {
            if (lx < -18000 || hat_x < -16000) g_exit_selected = 0;
            else if (lx > 18000 || hat_x > 16000) g_exit_selected = 1;

            if (edge & (1u << 0)) {
                if (g_exit_selected == 0) {
                    dh_log("User confirmed Exit Game -> exiting Dead Heat cleanly");
                    _exit(0);
                } else {
                    g_exit_overlay_open = 0;
                }
            } else if (edge & (1u << 1)) {
                g_exit_overlay_open = 0;
            }
        }
        usleep(12000);
    }
    return NULL;
}

/* ---------------------------------------------------------------------------
 * Clean-room Namco ES1 / Dead Heat (rev 6273) binary patches for SteamOS AMD:
 *  - Bypass Intel ICC __intel_new_proc_init_T / __intel_cpu_indicator_init
 *    vendor check so Dead Heat runs natively on Steam Deck's AMD Zen 2 APU.
 *  - Emulate HASP security dongle & PCB ID without external hardware.
 *  - Route ALSA audio from surround51 -> sysdefault (Steam Deck stereo).
 *  - Disable missing arcade camera buffer check and clean up exit paths.
 * ------------------------------------------------------------------------- */
static void unprotect_page(uintptr_t addr) {
    uintptr_t page = addr & ~(uintptr_t)0xFFFu;
    mprotect((void*)page, 8192, PROT_READ | PROT_WRITE | PROT_EXEC);
}

static void write_jmp_detour(uintptr_t target_addr, void* dest_fn) {
    unprotect_page(target_addr);
    int32_t rel = (int32_t)((uintptr_t)dest_fn - target_addr - 5);
    *(uint8_t*)target_addr = 0xE9u;
    *(int32_t*)(target_addr + 1) = rel;
}

static int dh_hasp_login(int feature_id, void* vendor_code, int handle) {
    (void)feature_id; (void)vendor_code; (void)handle;
    return 0; /* HASP_SUCCESS */
}

static int dh_hasp_read(int handle, int fileid, int offset, int length, unsigned char* buffer) {
    (void)handle; (void)fileid; (void)offset;
    if (buffer && length > 0) {
        memset(buffer, 0, (size_t)length);
        const char* tag = "TEKNUXDH";
        size_t n = strlen(tag);
        if (n > (size_t)length) n = (size_t)length;
        memcpy(buffer, tag, n);
    }
    return 0;
}

static int dh_hasp_decrypt(int handle, unsigned char* buffer, int length) {
    (void)handle;
    if (buffer && length > 0) {
        memset(buffer, 0, (size_t)length);
        const char* tag = "TEKNUXDH";
        size_t n = strlen(tag);
        if (n > (size_t)length) n = (size_t)length;
        memcpy(buffer, tag, n);
    }
    return 0;
}

static int dh_get_total_machine(int obj);
static void dh_set_total_machine(void* self, int n);

static int dh_get_pcbid(void* self) {
    /* clNet PCB IDs are 0-indexed internally (0 = PCB ID:1 .. 3 = PCB ID:4).
       Also ensure clNet::clPimpl->m_totalMachine (offset 0x3B) defaults to 1. */
    dh_set_total_machine(self, 1);
    const char* env_id = getenv("DH_PCB_ID");
    return (env_id && env_id[0] != '\0') ? atoi(env_id) : 0;
}

static int dh_is_connect(void* self, int slot) {
    (void)self;
    return (slot == dh_get_pcbid(NULL)) ? 1 : 0;
}

static int dh_get_allow_flag(void* self, int slot) {
    (void)self; (void)slot;
    return 0x0F;
}

static int dh_get_link_groupid(int obj, int arg) {
    (void)obj; (void)arg;
    const char* env_grp = getenv("DH_LINK_GROUP");
    return (env_grp && env_grp[0] != '\0') ? atoi(env_grp) : 1;
}

static int dh_get_total_machine(int obj) {
    (void)obj;
    const char* env_tot = getenv("DH_TOTAL_MACHINES");
    return (env_tot && env_tot[0] != '\0') ? atoi(env_tot) : 1;
}

static void dh_set_total_machine(void* self, int n) {
    (void)n;
    int val = dh_get_total_machine(0);
    if (val < 1) val = 1;
    if (val > 4) val = 4;
    if (self) {
        uint8_t* pimpl = *(uint8_t**)((uint8_t*)self + 0x24);
        if (pimpl) {
            pimpl[0x3B] = (uint8_t)val;
        }
    }
}

static int dh_is_single(int obj, int arg) {
    (void)obj; (void)arg;
    return (dh_get_total_machine(0) <= 1) ? 1 : 0;
}

static int dh_no_conflict(int obj, int a, int b) {
    (void)obj; (void)a; (void)b;
    return 0;
}

static int dh_no_conflict_ip(int obj) {
    (void)obj;
    return 0;
}

static int dh_is_freeplay(int obj) {
    (void)obj;
    const char* fp = getenv("TEKNUX_FREEPLAY");
    return (!fp || fp[0] != '0') ? 1 : 0;
}

static void apply_deadheat_binary_patches(void) {
    /* Verify we are loaded inside Dead Heat (rev 6273) a.elf by checking the
       known __intel_new_proc_init_T call inside main (0x08054003: E8 18 B6 4A 00). */
    const uint8_t* sig = (const uint8_t*)0x08054003u;
    if (sig[0] != 0xE8u || sig[1] != 0x18u || sig[2] != 0xB6u || sig[3] != 0x4Au) {
        dh_log("Binary signature mismatch; skipping Dead Heat rev 6273 binary patches");
        return;
    }

    /* 1. Bypass Intel ICC CPU vendor check on AMD Steam Deck (Zen 2 supports SSSE3+). */
    unprotect_page(0x084FF620u);
    *(uint8_t*)0x084FF620u = 0xC3u; /* __intel_new_proc_init_T -> ret */
    unprotect_page(0x084FECA0u);
    *(uint8_t*)0x084FECA0u = 0xC3u; /* __intel_cpu_indicator_init -> ret */
    *(uint32_t*)0x092FF24Cu = 0x00000800u; /* __intel_cpu_indicator = SSSE3/Core2 */

    /* 2. HASP dongle, single-cabinet standalone mode (TotalMachine=1), & Free Play detours. */
    write_jmp_detour(0x084B9FD0u, (void*)&dh_hasp_login);
    write_jmp_detour(0x084BADC8u, (void*)&dh_hasp_read);
    write_jmp_detour(0x084BA248u, (void*)&dh_hasp_decrypt);
    write_jmp_detour(0x08452890u, (void*)&dh_get_pcbid);
    write_jmp_detour(0x08452AC0u, (void*)&dh_is_connect);
    write_jmp_detour(0x08452280u, (void*)&dh_get_allow_flag);
    write_jmp_detour(0x08458500u, (void*)&dh_get_link_groupid);
    write_jmp_detour(0x084528D0u, (void*)&dh_set_total_machine);
    write_jmp_detour(0x08452910u, (void*)&dh_get_total_machine);
    write_jmp_detour(0x08453890u, (void*)&dh_is_single);
    write_jmp_detour(0x08452AF0u, (void*)&dh_no_conflict);
    write_jmp_detour(0x0845C0C0u, (void*)&dh_no_conflict_ip);
    write_jmp_detour(0x08087EC0u, (void*)&dh_is_freeplay);

    /* 3. Route ALSA 5.1 surround -> sysdefault for Steam Deck stereo speakers. */
    unprotect_page(0x0858E84Fu);
    strcpy((char*)0x0858E84Fu, "sysdefault");

    /* 4. Camera buffer check bypass + clean network/audio shutdown. */
    unprotect_page(0x080A685Bu);
    *(uint8_t*)0x080A685Bu = 0x00u;
    unprotect_page(0x0845D9D0u);
    *(uint8_t*)0x0845D9D0u = 0xC3u;
    unprotect_page(0x08465C70u);
    *(uint8_t*)0x08465C70u = 0xC3u;

    dh_log("Applied AMD ICC CPU bypass + HASP + ALSA stereo + camera patches");
}

__attribute__((constructor))
static void deadheat_shim_init(void) {
    dh_log("Dead Heat 32-bit OpenGL/4:3/Overlay shim initialized");
    apply_deadheat_binary_patches();
    if (!g_pad_thread_started) {
        g_pad_thread_started = 1;
        pthread_t th;
        if (pthread_create(&th, NULL, pad_thread_proc, NULL) == 0) {
            pthread_detach(th);
        }
    }
}
