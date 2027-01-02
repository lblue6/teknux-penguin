// Clean-room LD_PRELOAD compatibility shim for SEGA Lindbergh (After Burner Climax)
// on SteamOS / Mesa RADV (AMD).

#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/joystick.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "../common/teknux_overlay_font.h"

#define LIND_API __attribute__((visibility("default")))

// Standard GLUT display mode flags (freeglut).
#define GLUT_RGBA        0x0000
#define GLUT_DOUBLE      0x0002
#define GLUT_DEPTH       0x0010
#define GLUT_STENCIL     0x0020
#define GLUT_ALPHA       0x0008
#define GLUT_MULTISAMPLE 0x0080

static FILE* g_log = NULL;

static void hook_log(const char* msg) {
    if (!g_log) {
        g_log = fopen("lindbergh_hook.log", "a");
    }
    if (g_log) {
        fprintf(g_log, "[lindbergh_hook] %s\n", msg);
        fflush(g_log);
    }
}

LIND_API void glutInitDisplayMode(unsigned int mode) {
    static void (*real_fn)(unsigned int) = NULL;
    if (!real_fn) {
        real_fn = (void (*)(unsigned int))dlsym(RTLD_NEXT, "glutInitDisplayMode");
    }
    // Strip GLUT_MULTISAMPLE (0x80), GLUT_ALPHA (0x08), and GLUT_ACCUM (0x04)
    // so Mesa/AMD RADV selects a valid 32-bit GLX FBConfig on Steam Deck.
    unsigned int safe = (mode & ~(GLUT_MULTISAMPLE | GLUT_ALPHA | 0x0004)) | GLUT_DOUBLE | GLUT_DEPTH;
    char buf[128];
    snprintf(buf, sizeof(buf), "glutInitDisplayMode(orig=0x%x -> safe=0x%x)", mode, safe);
    hook_log(buf);
    if (real_fn) {
        real_fn(safe);
    }
}

LIND_API void glutGameModeString(const char* str) {
    static void (*real_fn)(const char*) = NULL;
    if (!real_fn) {
        real_fn = (void (*)(const char*))dlsym(RTLD_NEXT, "glutGameModeString");
    }
    char buf[128];
    snprintf(buf, sizeof(buf), "glutGameModeString('%s') -> clamping to 1280x720:32@60", str ? str : "");
    hook_log(buf);
    if (real_fn) {
        real_fn("1280x720:32@60");
    }
}

LIND_API int glutEnterGameMode(void) {
    hook_log("glutEnterGameMode -> skipping exclusive mode, using window");
    return 1;
}

// ---------------------------------------------------------------------------
// Native 640x480 Virtual Arcade FBO -> 4:3 Fullscreen Pillarbox Presenter
// ---------------------------------------------------------------------------
// After Burner Climax authors its 2D AET HUD layers, ranking tables, title
// logos, and glCopyTexSubImage2D post-process passes strictly for 640x480 (4:3).
// Rendering all game passes into a dedicated 640x480 RGBA8 + D24S8 FBO and
// presenting it as a centered 4:3 quad (e.g. 1066x800 on 1280x800) with pure
// black pillarbox bars guarantees 100% pixel-aligned HUD + authentic 4:3
// arcade aspect ratio regardless of host window/fullscreen resolution.
#define ARCADE_FB_W 640
#define ARCADE_FB_H 480

#define GL_FRAMEBUFFER_EXT              0x8D40u
#define GL_RENDERBUFFER_EXT             0x8D41u
#define GL_COLOR_ATTACHMENT0_EXT        0x8CE0u
#define GL_DEPTH_ATTACHMENT_EXT         0x8D00u
#define GL_STENCIL_ATTACHMENT_EXT       0x8D20u
#define GL_DEPTH24_STENCIL8_EXT         0x88F0u
#define GL_FRAMEBUFFER_COMPLETE_EXT     0x8CD5u

typedef void (*GlGenFramebuffersEXTFn)(int, uint32_t*);
typedef void (*GlBindFramebufferEXTFn)(uint32_t, uint32_t);
typedef void (*GlFramebufferTexture2DEXTFn)(uint32_t, uint32_t, uint32_t, uint32_t, int);
typedef uint32_t (*GlCheckFramebufferStatusEXTFn)(uint32_t);
typedef void (*GlGenRenderbuffersEXTFn)(int, uint32_t*);
typedef void (*GlBindRenderbufferEXTFn)(uint32_t, uint32_t);
typedef void (*GlRenderbufferStorageEXTFn)(uint32_t, uint32_t, int, int);
typedef void (*GlFramebufferRenderbufferEXTFn)(uint32_t, uint32_t, uint32_t, uint32_t);
typedef void (*GlViewportFn)(int, int, int, int);

static GlBindFramebufferEXTFn g_real_glBindFramebufferEXT = NULL;
static GlViewportFn           g_real_glViewport           = NULL;

static uint32_t      g_arcade_fbo        = 0;
static uint32_t      g_arcade_tex        = 0;
static uint32_t      g_arcade_ds_rb      = 0;
static uint32_t      g_bezel_tex         = 0;
static int           g_bezel_load_tried  = 0;
static uint32_t      g_current_fbo       = 0;
static int           g_in_present        = 0;
static int           g_on_main_drawable  = 1;
static unsigned long g_main_drawable     = 0;
static int           g_host_win_w        = 1280;
static int           g_host_win_h        = 800;
static volatile int  g_exit_overlay_open = 0;
static volatile int  g_exit_selected     = 1; /* 0 = EXIT GAME, 1 = CANCEL */

static void load_bezel_texture_if_needed(void) {
    if (g_bezel_load_tried) {
        return;
    }
    g_bezel_load_tried = 1;

    FILE* f = fopen("bezel.bmp", "rb");
    if (!f) {
        return;
    }
    uint8_t hdr[54];
    if (fread(hdr, 1, 54, f) != 54 || hdr[0] != 'B' || hdr[1] != 'M') {
        fclose(f);
        return;
    }
    uint32_t data_off = (uint32_t)hdr[10] | ((uint32_t)hdr[11] << 8) |
                        ((uint32_t)hdr[12] << 16) | ((uint32_t)hdr[13] << 24);
    int32_t bmp_w = (int32_t)((uint32_t)hdr[18] | ((uint32_t)hdr[19] << 8) |
                              ((uint32_t)hdr[20] << 16) | ((uint32_t)hdr[21] << 24));
    int32_t bmp_h = (int32_t)((uint32_t)hdr[22] | ((uint32_t)hdr[23] << 8) |
                              ((uint32_t)hdr[24] << 16) | ((uint32_t)hdr[25] << 24));
    uint16_t bpp  = (uint16_t)(hdr[28] | (hdr[29] << 8));
    if (bpp != 24 || bmp_w <= 0 || bmp_h <= 0 || bmp_w > 2048 || bmp_h > 2048) {
        fclose(f);
        return;
    }

    size_t row_stride = (size_t)(((bmp_w * 3) + 3) & ~3);
    size_t img_bytes  = row_stride * (size_t)bmp_h;
    uint8_t* raw = (uint8_t*)malloc(img_bytes);
    uint8_t* rgb = (uint8_t*)malloc((size_t)bmp_w * (size_t)bmp_h * 3u);
    if (!raw || !rgb) {
        free(raw);
        free(rgb);
        fclose(f);
        return;
    }
    fseek(f, (long)data_off, SEEK_SET);
    if (fread(raw, 1, img_bytes, f) != img_bytes) {
        free(raw);
        free(rgb);
        fclose(f);
        return;
    }
    fclose(f);

    // Convert 24-bit BGR (bottom-up BMP matches OpenGL v=0..1) to tightly packed RGB.
    for (int y = 0; y < bmp_h; ++y) {
        const uint8_t* src = raw + (size_t)y * row_stride;
        uint8_t* dst = rgb + (size_t)y * (size_t)bmp_w * 3u;
        for (int x = 0; x < bmp_w; ++x) {
            dst[x * 3 + 0] = src[x * 3 + 2];
            dst[x * 3 + 1] = src[x * 3 + 1];
            dst[x * 3 + 2] = src[x * 3 + 0];
        }
    }
    free(raw);

    void (*fn_gen_tex)(int, uint32_t*) = (void (*)(int, uint32_t*))dlsym(RTLD_NEXT, "glGenTextures");
    void (*fn_bind_tex)(uint32_t, uint32_t) = (void (*)(uint32_t, uint32_t))dlsym(RTLD_NEXT, "glBindTexture");
    void (*fn_tex_parami)(uint32_t, uint32_t, int) = (void (*)(uint32_t, uint32_t, int))dlsym(RTLD_NEXT, "glTexParameteri");
    void (*fn_pixel_storei)(uint32_t, int) = (void (*)(uint32_t, int))dlsym(RTLD_NEXT, "glPixelStorei");
    void (*fn_tex_image2d)(uint32_t, int, int, int, int, int, uint32_t, uint32_t, const void*) =
        (void (*)(uint32_t, int, int, int, int, int, uint32_t, uint32_t, const void*))dlsym(RTLD_NEXT, "glTexImage2D");

    if (fn_gen_tex && fn_bind_tex && fn_tex_parami && fn_tex_image2d) {
        fn_gen_tex(1, &g_bezel_tex);
        fn_bind_tex(0x0DE1u /* GL_TEXTURE_2D */, g_bezel_tex);
        if (fn_pixel_storei) {
            fn_pixel_storei(0x0CF5u /* GL_UNPACK_ALIGNMENT */, 1);
        }
        fn_tex_parami(0x0DE1u, 0x2801u /* GL_TEXTURE_MIN_FILTER */, 0x2601 /* GL_LINEAR */);
        fn_tex_parami(0x0DE1u, 0x2800u /* GL_TEXTURE_MAG_FILTER */, 0x2601 /* GL_LINEAR */);
        fn_tex_parami(0x0DE1u, 0x2802u /* GL_TEXTURE_WRAP_S */, 0x812F /* GL_CLAMP_TO_EDGE */);
        fn_tex_parami(0x0DE1u, 0x2803u /* GL_TEXTURE_WRAP_T */, 0x812F /* GL_CLAMP_TO_EDGE */);
        fn_tex_image2d(0x0DE1u, 0, 0x1907 /* GL_RGB */, bmp_w, bmp_h, 0,
                       0x1907u /* GL_RGB */, 0x1401u /* GL_UNSIGNED_BYTE */, rgb);
        hook_log("Loaded custom 4:3 arcade bezel texture (bezel.bmp)");
    }
    free(rgb);
}

static void lock_internal_screen_640x480(void) {
    // Keep -sc disabled and lock ScreenInfo to 640x480 (scale 1.0 x 1.0).
    *(volatile uint8_t*)0x08346161u &= (uint8_t)~0x04u;
    *(volatile float*)0x09657950u = (float)ARCADE_FB_W;
    *(volatile float*)0x09657954u = (float)ARCADE_FB_H;
    *(volatile float*)0x09657960u = (float)ARCADE_FB_W / (float)ARCADE_FB_H;
    *(volatile float*)0x09657964u = 1.0f;
    *(volatile float*)0x09657968u = 1.0f;
}

static void init_virtual_arcade_fbo_if_needed(void) {
    if (g_arcade_fbo != 0) {
        return;
    }
    if (!g_real_glBindFramebufferEXT) {
        g_real_glBindFramebufferEXT =
            (GlBindFramebufferEXTFn)dlsym(RTLD_NEXT, "glBindFramebufferEXT");
    }
    GlGenFramebuffersEXTFn fn_gen_fb =
        (GlGenFramebuffersEXTFn)dlsym(RTLD_NEXT, "glGenFramebuffersEXT");
    GlFramebufferTexture2DEXTFn fn_fb_tex =
        (GlFramebufferTexture2DEXTFn)dlsym(RTLD_NEXT, "glFramebufferTexture2DEXT");
    GlCheckFramebufferStatusEXTFn fn_check_fb =
        (GlCheckFramebufferStatusEXTFn)dlsym(RTLD_NEXT, "glCheckFramebufferStatusEXT");
    GlGenRenderbuffersEXTFn fn_gen_rb =
        (GlGenRenderbuffersEXTFn)dlsym(RTLD_NEXT, "glGenRenderbuffersEXT");
    GlBindRenderbufferEXTFn fn_bind_rb =
        (GlBindRenderbufferEXTFn)dlsym(RTLD_NEXT, "glBindRenderbufferEXT");
    GlRenderbufferStorageEXTFn fn_rb_storage =
        (GlRenderbufferStorageEXTFn)dlsym(RTLD_NEXT, "glRenderbufferStorageEXT");
    GlFramebufferRenderbufferEXTFn fn_fb_rb =
        (GlFramebufferRenderbufferEXTFn)dlsym(RTLD_NEXT, "glFramebufferRenderbufferEXT");

    void (*fn_gen_tex)(int, uint32_t*) =
        (void (*)(int, uint32_t*))dlsym(RTLD_NEXT, "glGenTextures");
    void (*fn_bind_tex)(uint32_t, uint32_t) =
        (void (*)(uint32_t, uint32_t))dlsym(RTLD_NEXT, "glBindTexture");
    void (*fn_tex_img2d)(uint32_t, int, int, int, int, int, uint32_t, uint32_t, const void*) =
        (void (*)(uint32_t, int, int, int, int, int, uint32_t, uint32_t, const void*))
        dlsym(RTLD_NEXT, "glTexImage2D");
    void (*fn_tex_parami)(uint32_t, uint32_t, int) =
        (void (*)(uint32_t, uint32_t, int))dlsym(RTLD_NEXT, "glTexParameteri");
    unsigned long (*fn_cur_drawable)(void) =
        (unsigned long (*)(void))dlsym(RTLD_NEXT, "glXGetCurrentDrawable");

    if (!g_real_glBindFramebufferEXT || !fn_gen_fb || !fn_fb_tex || !fn_check_fb ||
        !fn_gen_rb || !fn_bind_rb || !fn_rb_storage || !fn_fb_rb ||
        !fn_gen_tex || !fn_bind_tex || !fn_tex_img2d || !fn_tex_parami) {
        hook_log("WARNING: FBO entry points missing; falling back to default backbuffer");
        return;
    }

    if (fn_cur_drawable && g_main_drawable == 0) {
        g_main_drawable = fn_cur_drawable();
    }

    fn_gen_tex(1, &g_arcade_tex);
    fn_bind_tex(0x0DE1u /* GL_TEXTURE_2D */, g_arcade_tex);
    fn_tex_parami(0x0DE1u, 0x2801u /* GL_TEXTURE_MIN_FILTER */, 0x2601 /* GL_LINEAR */);
    fn_tex_parami(0x0DE1u, 0x2800u /* GL_TEXTURE_MAG_FILTER */, 0x2601 /* GL_LINEAR */);
    fn_tex_parami(0x0DE1u, 0x2802u /* GL_TEXTURE_WRAP_S */, 0x812F /* GL_CLAMP_TO_EDGE */);
    fn_tex_parami(0x0DE1u, 0x2803u /* GL_TEXTURE_WRAP_T */, 0x812F /* GL_CLAMP_TO_EDGE */);
    fn_tex_img2d(0x0DE1u, 0, 0x8058 /* GL_RGBA8 */, ARCADE_FB_W, ARCADE_FB_H, 0,
                 0x1908u /* GL_RGBA */, 0x1401u /* GL_UNSIGNED_BYTE */, NULL);
    fn_bind_tex(0x0DE1u, 0);

    fn_gen_rb(1, &g_arcade_ds_rb);
    fn_bind_rb(GL_RENDERBUFFER_EXT, g_arcade_ds_rb);
    fn_rb_storage(GL_RENDERBUFFER_EXT, GL_DEPTH24_STENCIL8_EXT, ARCADE_FB_W, ARCADE_FB_H);
    fn_bind_rb(GL_RENDERBUFFER_EXT, 0);

    fn_gen_fb(1, &g_arcade_fbo);
    g_real_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, g_arcade_fbo);
    fn_fb_tex(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, 0x0DE1u, g_arcade_tex, 0);
    fn_fb_rb(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, g_arcade_ds_rb);
    fn_fb_rb(GL_FRAMEBUFFER_EXT, GL_STENCIL_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, g_arcade_ds_rb);

    uint32_t status = fn_check_fb(GL_FRAMEBUFFER_EXT);
    g_current_fbo = g_arcade_fbo;

    char buf[160];
    snprintf(buf, sizeof(buf),
        "Virtual 640x480 4:3 FBO ready (fbo=%u tex=%u status=0x%x)",
        g_arcade_fbo, g_arcade_tex, status);
    hook_log(buf);

    if (status != GL_FRAMEBUFFER_COMPLETE_EXT) {
        g_real_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
        g_arcade_fbo = 0;
        g_current_fbo = 0;
    } else {
        if (!g_real_glViewport) {
            g_real_glViewport = (GlViewportFn)dlsym(RTLD_NEXT, "glViewport");
        }
        if (g_real_glViewport) {
            g_real_glViewport(0, 0, ARCADE_FB_W, ARCADE_FB_H);
        }
    }
}

LIND_API void glBindFramebufferEXT(uint32_t target, uint32_t framebuffer) {
    if (!g_real_glBindFramebufferEXT) {
        g_real_glBindFramebufferEXT =
            (GlBindFramebufferEXTFn)dlsym(RTLD_NEXT, "glBindFramebufferEXT");
    }
    if (!g_in_present && g_on_main_drawable && g_arcade_fbo != 0 && framebuffer == 0) {
        framebuffer = g_arcade_fbo;
    }
    g_current_fbo = framebuffer;
    if (g_real_glBindFramebufferEXT) {
        g_real_glBindFramebufferEXT(target, framebuffer);
    }
}

LIND_API void glDrawBuffer(uint32_t mode) {
    static void (*real_fn)(uint32_t) = NULL;
    if (!real_fn) {
        real_fn = (void (*)(uint32_t))dlsym(RTLD_NEXT, "glDrawBuffer");
    }
    if (!g_in_present && g_on_main_drawable && g_arcade_fbo != 0 &&
        g_current_fbo == g_arcade_fbo && (mode == 0x0405u || mode == 0x0404u)) {
        mode = GL_COLOR_ATTACHMENT0_EXT;
    }
    if (real_fn) {
        real_fn(mode);
    }
}

LIND_API void glReadBuffer(uint32_t mode) {
    static void (*real_fn)(uint32_t) = NULL;
    if (!real_fn) {
        real_fn = (void (*)(uint32_t))dlsym(RTLD_NEXT, "glReadBuffer");
    }
    if (!g_in_present && g_on_main_drawable && g_arcade_fbo != 0 &&
        g_current_fbo == g_arcade_fbo && (mode == 0x0405u || mode == 0x0404u)) {
        mode = GL_COLOR_ATTACHMENT0_EXT;
    }
    if (real_fn) {
        real_fn(mode);
    }
}

LIND_API int glXMakeCurrent(void* dpy, unsigned long drawable, void* ctx) {
    static int (*real_fn)(void*, unsigned long, void*) = NULL;
    if (!real_fn) {
        real_fn = (int (*)(void*, unsigned long, void*))dlsym(RTLD_NEXT, "glXMakeCurrent");
    }
    int res = real_fn ? real_fn(dpy, drawable, ctx) : 0;
    if (res && ctx != NULL) {
        if (g_main_drawable == 0 && drawable != 0) {
            g_main_drawable = drawable;
        }
        g_on_main_drawable = (drawable == g_main_drawable) ? 1 : 0;
        if (g_arcade_fbo != 0 && g_real_glBindFramebufferEXT) {
            uint32_t target_fb = g_on_main_drawable ? g_arcade_fbo : 0u;
            g_current_fbo = target_fb;
            g_real_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, target_fb);
        }
    }
    return res;
}

// Intercepts reshape_callback(int w, int h) at 0x08060ab8 so host window
// resizes (e.g. 1280x800 fullscreen or 1280x718 KDE maximize) update our 4:3
// pillarbox presenter without ever altering abc's internal 640x480 HUD layout.
static void hook_reshape_callback(int w, int h) {
    if (w > 0 && h > 0) {
        g_host_win_w = w;
        g_host_win_h = h;
    }
    lock_internal_screen_640x480();
    init_virtual_arcade_fbo_if_needed();
    if (g_real_glViewport) {
        g_real_glViewport(0, 0, ARCADE_FB_W, ARCADE_FB_H);
    }
    char buf[128];
    snprintf(buf, sizeof(buf),
        "hook_reshape_callback(host=%dx%d -> internal locked 640x480 4:3)",
        g_host_win_w, g_host_win_h);
    hook_log(buf);
}

static void present_arcade_fbo_4x3(void) {
    if (g_arcade_fbo == 0 || g_arcade_tex == 0 || !g_real_glBindFramebufferEXT || !g_real_glViewport) {
        return;
    }

    static void (*fn_push_attrib)(uint32_t)       = NULL;
    static void (*fn_pop_attrib)(void)            = NULL;
    static void (*fn_get_iv)(uint32_t, int*)      = NULL;
    static void (*fn_active_tex)(uint32_t)        = NULL;
    static void (*fn_matrix_mode)(uint32_t)       = NULL;
    static void (*fn_push_matrix)(void)           = NULL;
    static void (*fn_pop_matrix)(void)            = NULL;
    static void (*fn_load_identity)(void)         = NULL;
    static void (*fn_enable)(uint32_t)            = NULL;
    static void (*fn_disable)(uint32_t)           = NULL;
    static void (*fn_bind_tex)(uint32_t, uint32_t)= NULL;
    static void (*fn_tex_envi)(uint32_t, uint32_t, int) = NULL;
    static void (*fn_clear_color)(float, float, float, float) = NULL;
    static void (*fn_clear)(uint32_t)             = NULL;
    static void (*fn_color4f)(float, float, float, float) = NULL;
    static void (*fn_begin)(uint32_t)             = NULL;
    static void (*fn_end)(void)                   = NULL;
    static void (*fn_texcoord2f)(float, float)    = NULL;
    static void (*fn_vertex2f)(float, float)      = NULL;

    if (!fn_push_attrib) {
        fn_push_attrib   = (void (*)(uint32_t))dlsym(RTLD_NEXT, "glPushAttrib");
        fn_pop_attrib    = (void (*)(void))dlsym(RTLD_NEXT, "glPopAttrib");
        fn_get_iv        = (void (*)(uint32_t, int*))dlsym(RTLD_NEXT, "glGetIntegerv");
        fn_active_tex    = (void (*)(uint32_t))dlsym(RTLD_NEXT, "glActiveTexture");
        fn_matrix_mode   = (void (*)(uint32_t))dlsym(RTLD_NEXT, "glMatrixMode");
        fn_push_matrix   = (void (*)(void))dlsym(RTLD_NEXT, "glPushMatrix");
        fn_pop_matrix    = (void (*)(void))dlsym(RTLD_NEXT, "glPopMatrix");
        fn_load_identity = (void (*)(void))dlsym(RTLD_NEXT, "glLoadIdentity");
        fn_enable        = (void (*)(uint32_t))dlsym(RTLD_NEXT, "glEnable");
        fn_disable       = (void (*)(uint32_t))dlsym(RTLD_NEXT, "glDisable");
        fn_bind_tex      = (void (*)(uint32_t, uint32_t))dlsym(RTLD_NEXT, "glBindTexture");
        fn_tex_envi      = (void (*)(uint32_t, uint32_t, int))dlsym(RTLD_NEXT, "glTexEnvi");
        fn_clear_color   = (void (*)(float, float, float, float))dlsym(RTLD_NEXT, "glClearColor");
        fn_clear         = (void (*)(uint32_t))dlsym(RTLD_NEXT, "glClear");
        fn_color4f       = (void (*)(float, float, float, float))dlsym(RTLD_NEXT, "glColor4f");
        fn_begin         = (void (*)(uint32_t))dlsym(RTLD_NEXT, "glBegin");
        fn_end           = (void (*)(void))dlsym(RTLD_NEXT, "glEnd");
        fn_texcoord2f    = (void (*)(float, float))dlsym(RTLD_NEXT, "glTexCoord2f");
        fn_vertex2f      = (void (*)(float, float))dlsym(RTLD_NEXT, "glVertex2f");
    }

    g_in_present = 1;
    g_real_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);

    fn_push_attrib(0x000FFFFFu /* GL_ALL_ATTRIB_BITS */);

    int prev_mm = 0x1700;
    int prev_tex = 0;
    fn_get_iv(0x0BA0u /* GL_MATRIX_MODE */, &prev_mm);
    if (fn_active_tex) {
        fn_active_tex(0x84C0u /* GL_TEXTURE0 */);
    }
    fn_get_iv(0x8069u /* GL_TEXTURE_BINDING_2D */, &prev_tex);

    fn_matrix_mode(0x1701u /* GL_PROJECTION */);
    fn_push_matrix();
    fn_load_identity();
    fn_matrix_mode(0x1700u /* GL_MODELVIEW */);
    fn_push_matrix();
    fn_load_identity();
    fn_matrix_mode(0x1702u /* GL_TEXTURE */);
    fn_push_matrix();
    fn_load_identity();

    fn_disable(0x8620u /* GL_VERTEX_PROGRAM_ARB */);
    fn_disable(0x8804u /* GL_FRAGMENT_PROGRAM_ARB */);
    fn_disable(0x0B71u /* GL_DEPTH_TEST */);
    fn_disable(0x0BE2u /* GL_BLEND */);
    fn_disable(0x0C11u /* GL_SCISSOR_TEST */);
    fn_disable(0x0BC0u /* GL_ALPHA_TEST */);
    fn_disable(0x0B50u /* GL_LIGHTING */);
    fn_disable(0x0B44u /* GL_CULL_FACE */);
    fn_disable(0x0B60u /* GL_FOG */);
    fn_disable(0x0B90u /* GL_STENCIL_TEST */);
    fn_disable(0x8513u /* GL_TEXTURE_CUBE_MAP */);
    fn_disable(0x806Fu /* GL_TEXTURE_3D */);
    fn_disable(0x84F5u /* GL_TEXTURE_RECTANGLE_ARB */);
    fn_enable(0x0DE1u  /* GL_TEXTURE_2D */);

    // Clear full host window to pure black to form clean 4:3 pillarbox/letterbox bars.
    g_real_glViewport(0, 0, g_host_win_w, g_host_win_h);
    fn_clear_color(0.0f, 0.0f, 0.0f, 1.0f);
    fn_clear(0x00004000u /* GL_COLOR_BUFFER_BIT */);

    // Compute centered 4:3 arcade viewport inside host window (e.g. 1066x800 on 1280x800).
    int vp_w = g_host_win_w;
    int vp_h = g_host_win_h;
    if (g_host_win_w * 3 > g_host_win_h * 4) {
        vp_w = (g_host_win_h * 4) / 3;
        vp_h = g_host_win_h;
    } else {
        vp_w = g_host_win_w;
        vp_h = (g_host_win_w * 3) / 4;
    }
    int vp_x = (g_host_win_w - vp_w) / 2;
    int vp_y = (g_host_win_h - vp_h) / 2;

    // Draw custom left & right arcade bezel strips in the 4:3 pillarbox area when available.
    load_bezel_texture_if_needed();
    if (g_bezel_tex != 0 && vp_x > 0) {
        fn_bind_tex(0x0DE1u, g_bezel_tex);
        fn_tex_envi(0x2300u /* GL_TEXTURE_ENV */, 0x2200u /* GL_TEXTURE_ENV_MODE */, 0x1E01 /* GL_REPLACE */);
        fn_color4f(1.0f, 1.0f, 1.0f, 1.0f);

        // Left bezel strip (u = 0.0 .. 0.5)
        g_real_glViewport(0, 0, vp_x, g_host_win_h);
        fn_begin(0x0007u /* GL_QUADS */);
        fn_texcoord2f(0.0f, 0.0f); fn_vertex2f(-1.0f, -1.0f);
        fn_texcoord2f(0.5f, 0.0f); fn_vertex2f( 1.0f, -1.0f);
        fn_texcoord2f(0.5f, 1.0f); fn_vertex2f( 1.0f,  1.0f);
        fn_texcoord2f(0.0f, 1.0f); fn_vertex2f(-1.0f,  1.0f);
        fn_end();

        // Right bezel strip (u = 0.5 .. 1.0)
        int right_w = g_host_win_w - (vp_x + vp_w);
        if (right_w > 0) {
            g_real_glViewport(vp_x + vp_w, 0, right_w, g_host_win_h);
            fn_begin(0x0007u /* GL_QUADS */);
            fn_texcoord2f(0.5f, 0.0f); fn_vertex2f(-1.0f, -1.0f);
            fn_texcoord2f(1.0f, 0.0f); fn_vertex2f( 1.0f, -1.0f);
            fn_texcoord2f(1.0f, 1.0f); fn_vertex2f( 1.0f,  1.0f);
            fn_texcoord2f(0.5f, 1.0f); fn_vertex2f(-1.0f,  1.0f);
            fn_end();
        }
    }

    g_real_glViewport(vp_x, vp_y, vp_w, vp_h);

    fn_bind_tex(0x0DE1u, g_arcade_tex);
    fn_tex_envi(0x2300u /* GL_TEXTURE_ENV */, 0x2200u /* GL_TEXTURE_ENV_MODE */, 0x1E01 /* GL_REPLACE */);
    fn_color4f(1.0f, 1.0f, 1.0f, 1.0f);

    fn_begin(0x0007u /* GL_QUADS */);
    fn_texcoord2f(0.0f, 0.0f); fn_vertex2f(-1.0f, -1.0f);
    fn_texcoord2f(1.0f, 0.0f); fn_vertex2f( 1.0f, -1.0f);
    fn_texcoord2f(1.0f, 1.0f); fn_vertex2f( 1.0f,  1.0f);
    fn_texcoord2f(0.0f, 1.0f); fn_vertex2f(-1.0f,  1.0f);
    fn_end();

    // Draw Teknux Penguin in-framebuffer Pause / Exit overlay when L1 + R1 is active.
    if (g_exit_overlay_open) {
        typedef void (*GlBlendFuncFn)(uint32_t, uint32_t);
        static GlBlendFuncFn fn_blend_func = NULL;
        if (!fn_blend_func) {
            fn_blend_func = (GlBlendFuncFn)dlsym(RTLD_NEXT, "glBlendFunc");
        }

        const float W = (float)g_host_win_w;
        const float H = (float)g_host_win_h;
        const float sx = W / 1280.0f;
        const float sy = H / 800.0f;
        const float sc = (sx < sy) ? sx : sy;

        g_real_glViewport(0, 0, g_host_win_w, g_host_win_h);
        fn_disable(0x0DE1u /* GL_TEXTURE_2D */);
        fn_enable(0x0BE2u  /* GL_BLEND */);
        if (fn_blend_func) {
            fn_blend_func(0x0302u /* GL_SRC_ALPHA */, 0x0303u /* GL_ONE_MINUS_SRC_ALPHA */);
        }

        #define LIND_RECT(px, py, pw, ph, r, g, b, a) do { \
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

        #define LIND_TEXT_CENTER(str, cy, scale_px, r, g, b) do { \
            const char* _s = (str); \
            size_t _len = strlen(_s); \
            float _ps = (scale_px) * sc; \
            float _tw = (float)_len * 6.0f * _ps - _ps; \
            float _bx = (W - _tw) * 0.5f; \
            fn_color4f((r), (g), (b), 1.0f); \
            fn_begin(0x0007u); \
            for (size_t _i = 0; _i < _len; ++_i) { \
                uint8_t _rows[7]; \
                teknux_glyph_rows(_s[_i], _rows); \
                for (int _ry = 0; _ry < 7; ++_ry) { \
                    for (int _rx = 0; _rx < 5; ++_rx) { \
                        if (_rows[_ry] & (1u << (4 - _rx))) { \
                            float _px = _bx + ((float)_i * 6.0f + (float)_rx) * _ps; \
                            float _py = (cy) + (float)_ry * _ps; \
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

        #define LIND_TEXT_IN_BOX(str, bx, by, bw, bh, scale_px, r, g, b) do { \
            const char* _s = (str); \
            size_t _len = strlen(_s); \
            float _ps = (scale_px) * sc; \
            float _tw = (float)_len * 6.0f * _ps - _ps; \
            float _th = 7.0f * _ps; \
            float _ox = (bx) + ((bw) - _tw) * 0.5f; \
            float _oy = (by) + ((bh) - _th) * 0.5f; \
            fn_color4f((r), (g), (b), 1.0f); \
            fn_begin(0x0007u); \
            for (size_t _i = 0; _i < _len; ++_i) { \
                uint8_t _rows[7]; \
                teknux_glyph_rows(_s[_i], _rows); \
                for (int _ry = 0; _ry < 7; ++_ry) { \
                    for (int _rx = 0; _rx < 5; ++_rx) { \
                        if (_rows[_ry] & (1u << (4 - _rx))) { \
                            float _px = _ox + ((float)_i * 6.0f + (float)_rx) * _ps; \
                            float _py = _oy + (float)_ry * _ps; \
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

        /* Dimmed full-screen backdrop */
        LIND_RECT(0.0f, 0.0f, W, H, 0.0f, 0.0f, 0.0f, 0.60f);

        const float cw = 520.0f * sc;
        const float ch = 240.0f * sc;
        const float cx = (W - cw) * 0.5f;
        const float cy = (H - ch) * 0.5f;

        /* Outer border & dark surface card */
        LIND_RECT(cx - 2.0f * sc, cy - 2.0f * sc, cw + 4.0f * sc, ch + 4.0f * sc, 0.165f, 0.212f, 0.282f, 1.0f);
        LIND_RECT(cx, cy, cw, ch, 0.082f, 0.110f, 0.149f, 0.98f);
        /* Top Tekno Red bar & bottom Parrot Blue bar */
        LIND_RECT(cx, cy, cw, 5.0f * sc, 0.878f, 0.102f, 0.133f, 1.0f);
        LIND_RECT(cx, cy + ch - 4.0f * sc, cw, 4.0f * sc, 0.106f, 0.631f, 0.886f, 1.0f);

        LIND_TEXT_CENTER("TEKNUX PENGUIN", cy + 28.0f * sc, 3.2f, 0.949f, 0.965f, 0.980f);
        LIND_TEXT_CENTER("EXIT AFTER BURNER?", cy + 74.0f * sc, 2.2f, 0.647f, 0.710f, 0.788f);

        const float btn_w = 210.0f * sc;
        const float btn_h = 54.0f * sc;
        const float gap   = 24.0f * sc;
        const float bx0   = cx + (cw - (btn_w * 2.0f + gap)) * 0.5f;
        const float bx1   = bx0 + btn_w + gap;
        const float by    = cy + 122.0f * sc;
        const int sel     = g_exit_selected;

        if (sel == 0) {
            LIND_RECT(bx0 - 3.0f * sc, by - 3.0f * sc, btn_w + 6.0f * sc, btn_h + 6.0f * sc, 0.95f, 0.97f, 1.0f, 1.0f);
            LIND_RECT(bx0, by, btn_w, btn_h, 0.96f, 0.18f, 0.21f, 1.0f);
        } else {
            LIND_RECT(bx0, by, btn_w, btn_h, 0.65f, 0.10f, 0.13f, 1.0f);
        }
        if (sel == 1) {
            LIND_RECT(bx1 - 3.0f * sc, by - 3.0f * sc, btn_w + 6.0f * sc, btn_h + 6.0f * sc, 0.95f, 0.97f, 1.0f, 1.0f);
            LIND_RECT(bx1, by, btn_w, btn_h, 0.16f, 0.72f, 0.98f, 1.0f);
        } else {
            LIND_RECT(bx1, by, btn_w, btn_h, 0.10f, 0.45f, 0.65f, 1.0f);
        }

        LIND_TEXT_IN_BOX("EXIT GAME", bx0, by, btn_w, btn_h, 2.2f, 0.98f, 0.99f, 1.0f);
        LIND_TEXT_IN_BOX("CANCEL",    bx1, by, btn_w, btn_h, 2.2f, 0.98f, 0.99f, 1.0f);
        LIND_TEXT_CENTER("A: CONFIRM   B: BACK", cy + 198.0f * sc, 1.7f, 0.56f, 0.63f, 0.72f);

        #undef LIND_TEXT_IN_BOX
        #undef LIND_TEXT_CENTER
        #undef LIND_RECT
        fn_disable(0x0BE2u /* GL_BLEND */);
        fn_enable(0x0DE1u  /* GL_TEXTURE_2D */);
    }

    fn_bind_tex(0x0DE1u, (uint32_t)prev_tex);
    fn_matrix_mode(0x1702u);
    fn_pop_matrix();
    fn_matrix_mode(0x1700u);
    fn_pop_matrix();
    fn_matrix_mode(0x1701u);
    fn_pop_matrix();
    fn_matrix_mode((uint32_t)prev_mm);
    fn_pop_attrib();

    g_in_present = 0;
}

LIND_API void glViewport(int x, int y, int w, int h) {
    static int s_vp_logs = 0;
    static int s_last_w = -1, s_last_h = -1;
    if (!g_real_glViewport) {
        g_real_glViewport = (GlViewportFn)dlsym(RTLD_NEXT, "glViewport");
    }
    // Prevent FreeGLUT ConfigureNotify (1280x800) or stale pushed viewports from
    // exceeding our 640x480 4:3 virtual arcade FBO and zooming 2D HUD layers.
    if (!g_in_present && g_on_main_drawable && g_arcade_fbo != 0 &&
        g_current_fbo == g_arcade_fbo) {
        if (w > ARCADE_FB_W || h > ARCADE_FB_H) {
            x = 0;
            y = 0;
            w = ARCADE_FB_W;
            h = ARCADE_FB_H;
        }
    }
    if ((w != s_last_w || h != s_last_h) && s_vp_logs < 12) {
        s_last_w = w;
        s_last_h = h;
        ++s_vp_logs;
        char buf[128];
        snprintf(buf, sizeof(buf), "glViewport(%d, %d, %d, %d)", x, y, w, h);
        hook_log(buf);
    }
    if (g_real_glViewport) {
        g_real_glViewport(x, y, w, h);
    }
}

LIND_API void glScissor(int x, int y, int w, int h) {
    static void (*real_fn)(int, int, int, int) = NULL;
    if (!real_fn) {
        real_fn = (void (*)(int, int, int, int))dlsym(RTLD_NEXT, "glScissor");
    }
    if (!g_in_present && g_on_main_drawable && g_arcade_fbo != 0 &&
        g_current_fbo == g_arcade_fbo) {
        if (w > ARCADE_FB_W || h > ARCADE_FB_H) {
            x = 0;
            y = 0;
            w = ARCADE_FB_W;
            h = ARCADE_FB_H;
        }
    }
    if (real_fn) {
        real_fn(x, y, w, h);
    }
}

LIND_API void glutInitWindowSize(int w, int h) {
    static void (*real_fn)(int, int) = NULL;
    if (!real_fn) {
        real_fn = (void (*)(int, int))dlsym(RTLD_NEXT, "glutInitWindowSize");
    }
    lock_internal_screen_640x480();
    char buf[128];
    snprintf(buf, sizeof(buf),
        "glutInitWindowSize(%dx%d -> host 1280x800 fullscreen with 4:3 640x480 FBO)", w, h);
    hook_log(buf);
    if (real_fn) {
        real_fn(1280, 800);
    }
}

LIND_API int glutGet(unsigned int state) {
    static int (*real_fn)(unsigned int) = NULL;
    if (!real_fn) {
        real_fn = (int (*)(unsigned int))dlsym(RTLD_NEXT, "glutGet");
    }
    // Post-process passes (task_effect_filter_disp_postprocess at 0x080db4c8,
    // ogl_composite_texture at 0x080ea4e7, ogl_util_composite_texture_simple at
    // 0x080eba14) query GLUT_WINDOW_WIDTH (0x66) / GLUT_WINDOW_HEIGHT (0x67) to
    // size the fullscreen 3D scene sprite drawn onto the main framebuffer.
    // Returning our 640x480 virtual arcade FBO dimensions prevents 2x zoom when
    // the host fullscreen window is 1280x800.
    if (state == 0x0066u /* GLUT_WINDOW_WIDTH */ || state == 0x00C8u /* GLUT_SCREEN_WIDTH */) {
        return ARCADE_FB_W;
    }
    if (state == 0x0067u /* GLUT_WINDOW_HEIGHT */ || state == 0x00C9u /* GLUT_SCREEN_HEIGHT */) {
        return ARCADE_FB_H;
    }
    return real_fn ? real_fn(state) : 0;
}

LIND_API int glutCreateWindow(const char* title) {
    static int (*real_fn)(const char*) = NULL;
    static void (*fullscreen_fn)(void) = NULL;
    static void (*set_cursor_fn)(int) = NULL;
    if (!real_fn) {
        real_fn = (int (*)(const char*))dlsym(RTLD_NEXT, "glutCreateWindow");
    }
    if (!fullscreen_fn) {
        fullscreen_fn = (void (*)(void))dlsym(RTLD_NEXT, "glutFullScreen");
    }
    if (!set_cursor_fn) {
        set_cursor_fn = (void (*)(int))dlsym(RTLD_NEXT, "glutSetCursor");
    }
    lock_internal_screen_640x480();
    const char* clean_title = "After Burner Climax";
    int win = real_fn ? real_fn(clean_title) : 0;
    if (win > 0) {
        init_virtual_arcade_fbo_if_needed();
        if (fullscreen_fn) {
            fullscreen_fn();
        }
        if (set_cursor_fn) {
            set_cursor_fn(101 /* GLUT_CURSOR_NONE */);
        }
    }
    char buf[256];
    snprintf(buf, sizeof(buf), "glutCreateWindow('%s' -> '%s') -> win=%d (4:3 fullscreen)",
        title ? title : "", clean_title, win);
    hook_log(buf);
    return win;
}

typedef int (*AmCreditAddCoinFn)(int slot, int count);
static volatile int g_pending_coins = 0;
static int g_free_play_mode = 1;
static int g_host_exit_dialog = 0;

LIND_API void glutSwapBuffers(void) {
    static void (*real_fn)(void) = NULL;
    static int s_logged = 0;
    static int s_last_mode = -999;
    static int s_mode_logs = 0;
    if (!real_fn) {
        real_fn = (void (*)(void))dlsym(RTLD_NEXT, "glutSwapBuffers");
    }
    if (!s_logged) {
        s_logged = 1;
        hook_log("glutSwapBuffers FIRST CALL!");
    }
    lock_internal_screen_640x480();
    *(volatile uint8_t*)0x0a0a0d87u = g_free_play_mode ? 1 : 0;
    *(volatile uint8_t*)0x09f3ab4bu = g_free_play_mode ? 1 : 0;

    int cur_mode = *(volatile int*)0x08348340u;
    if (cur_mode != s_last_mode && s_mode_logs < 24) {
        s_last_mode = cur_mode;
        ++s_mode_logs;
        char mbuf[96];
        snprintf(mbuf, sizeof(mbuf), "Main mode transition -> mode=%d", cur_mode);
        hook_log(mbuf);
    }

    while (g_pending_coins > 0) {
        __sync_fetch_and_sub(&g_pending_coins, 1);
        volatile uint8_t* disp_credit = (volatile uint8_t*)0x09f3ab64u;
        volatile uint8_t* am_credit   = (volatile uint8_t*)0x0a0a0da0u;
        uint8_t before = *disp_credit;
        // Call the real SEGA AM credit handler so coin chimes & credit counters stay in sync.
        AmCreditAddCoinFn add_coin = (AmCreditAddCoinFn)0x081e2929u;
        add_coin(0, 1);
        // Ensure both the AM shadow byte and live display byte (get_credit_num) reflect the coin.
        if (*disp_credit == before && *disp_credit < 99) {
            *disp_credit = (uint8_t)(*disp_credit + 1);
        }
        if (*am_credit < *disp_credit) {
            *am_credit = *disp_credit;
        }
        char cbuf[96];
        snprintf(cbuf, sizeof(cbuf), "Coin inserted -> live=%u am=%u",
            (unsigned)(*disp_credit), (unsigned)(*am_credit));
        hook_log(cbuf);
    }

    init_virtual_arcade_fbo_if_needed();
    present_arcade_fbo_4x3();

    if (real_fn) {
        real_fn();
    }

    // Re-bind the 640x480 virtual arcade FBO for the next frame's game passes.
    if (g_arcade_fbo != 0 && g_real_glBindFramebufferEXT) {
        g_current_fbo = g_arcade_fbo;
        g_real_glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, g_arcade_fbo);
        if (g_real_glViewport) {
            g_real_glViewport(0, 0, ARCADE_FB_W, ARCADE_FB_H);
        }
    }
}

LIND_API void glutMainLoop(void) {
    static void (*real_fn)(void) = NULL;
    if (!real_fn) {
        real_fn = (void (*)(void))dlsym(RTLD_NEXT, "glutMainLoop");
    }
    hook_log("glutMainLoop ENTERED!");
    if (real_fn) {
        real_fn();
    }
}

LIND_API int sem_wait(void* sem) {
    static int (*real_fn)(void*) = NULL;
    static int s_logged = 0;
    if (!real_fn) {
        real_fn = (int (*)(void*))dlsym(RTLD_NEXT, "sem_wait");
    }
    // amCreditInfo semaphore (0x0a0a0f88) is never initialized when /dev/lbb
    // is absent on SteamOS, causing an infinite futex deadlock at boot.
    if (sem == (void*)0x0a0a0f88u) {
        if (!s_logged) {
            s_logged = 1;
            hook_log("sem_wait(amCreditInfo 0x0a0a0f88) -> bypassed cleanly");
        }
        return 0;
    }
    return real_fn ? real_fn(sem) : 0;
}

LIND_API int sem_post(void* sem) {
    static int (*real_fn)(void*) = NULL;
    if (!real_fn) {
        real_fn = (int (*)(void*))dlsym(RTLD_NEXT, "sem_post");
    }
    if (sem == (void*)0x0a0a0f88u) {
        return 0;
    }
    return real_fn ? real_fn(sem) : 0;
}

// ---------------------------------------------------------------------------
// AMD / Mesa ARBfp1.0 & ARBvp1.0 shader sanitizer (strips NVIDIA-only options)
// ---------------------------------------------------------------------------
typedef void (*GlProgramStringARBFn)(uint32_t target, uint32_t format, int len, const void* str);
static GlProgramStringARBFn g_real_glProgramStringARB = NULL;
static int g_shader_logs = 0;

static void replace_all(char* buf, size_t cap, const char* from, const char* to) {
    size_t flen = strlen(from);
    size_t tlen = strlen(to);
    char* p = buf;
    while ((p = strstr(p, from)) != NULL) {
        size_t tail_len = strlen(p + flen) + 1;
        if ((size_t)(p - buf) + tlen + tail_len > cap) break;
        memmove(p + tlen, p + flen, tail_len);
        memcpy(p, to, tlen);
        p += tlen;
    }
}

typedef void (*GlGetIntegervFn)(uint32_t pname, int* params);
typedef const unsigned char* (*GlGetStringFn)(uint32_t name);

static void log_shader_error_if_any(uint32_t target, const char* src) {
    static GlGetIntegervFn fn_getiv = NULL;
    static GlGetStringFn fn_gets = NULL;
    static int s_err_logs = 0;
    if (s_err_logs >= 8) return;
    if (!fn_getiv) fn_getiv = (GlGetIntegervFn)dlsym(RTLD_NEXT, "glGetIntegerv");
    if (!fn_gets)  fn_gets  = (GlGetStringFn)dlsym(RTLD_NEXT, "glGetString");
    if (!fn_getiv || !fn_gets) return;

    int err_pos = -1;
    fn_getiv(0x864Bu /* GL_PROGRAM_ERROR_POSITION_ARB */, &err_pos);
    if (err_pos >= 0) {
        ++s_err_logs;
        const char* err_str = (const char*)fn_gets(0x8874u /* GL_PROGRAM_ERROR_STRING_ARB */);
        char buf[512];
        int start = (err_pos > 40) ? err_pos - 40 : 0;
        snprintf(buf, sizeof(buf),
            "SHADER ERR #%d (target=0x%x pos=%d): %s | ctx='%.80s'",
            s_err_logs, target, err_pos, err_str ? err_str : "", src + start);
        hook_log(buf);
    }
}

LIND_API void glProgramStringARB(uint32_t target, uint32_t format, int len, const void* str) {
    if (!g_real_glProgramStringARB) {
        g_real_glProgramStringARB = (GlProgramStringARBFn)dlsym(RTLD_NEXT, "glProgramStringARB");
    }
    if (!g_real_glProgramStringARB || !str || len <= 0) return;

    size_t cap = (size_t)len + 256;
    char* clean = (char*)malloc(cap);
    if (!clean) {
        g_real_glProgramStringARB(target, format, len, str);
        return;
    }
    memcpy(clean, str, (size_t)len);
    clean[len] = '\0';

    // Strip NVIDIA-only extensions unsupported by Mesa/AMD RADV
    replace_all(clean, cap, "OPTION NV_fragment_program2;", "");
    replace_all(clean, cap, "OPTION NV_vertex_program3;", "");
    replace_all(clean, cap, "SHORT TEMP", "TEMP");
    replace_all(clean, cap, "FIXED TEMP", "TEMP");
    replace_all(clean, cap, "LONG TEMP", "TEMP");
    replace_all(clean, cap, "SHORT OUTPUT", "OUTPUT");
    replace_all(clean, cap, "FIXED OUTPUT", "OUTPUT");
    replace_all(clean, cap, "LONG OUTPUT", "OUTPUT");
    replace_all(clean, cap, "SHORT ", "");
    replace_all(clean, cap, "FIXED ", "");
    replace_all(clean, cap, "LONG ", "");

    // Fix NV_vertex_program3 ARL & multi-component ADDRESS register syntax -> strict ARBvp1.0 (.x only)
    replace_all(clean, cap, "ARL _adr, vertex.attrib[7];", "ARL _adr.x, vertex.attrib[7].x;");
    replace_all(clean, cap, "ARL _adr, fresnel_index;", "ARL _adr.x, fresnel_index.x;");
    replace_all(clean, cap, "ARL _adr.xy,", "ARL _adr.x,");
    replace_all(clean, cap, "ARL _adr.xyz,", "ARL _adr.x,");
    replace_all(clean, cap, "ARL _adr.xyzw,", "ARL _adr.x,");
    replace_all(clean, cap, "ARL _adr, ", "ARL _adr.x, ");
    replace_all(clean, cap, "_adr.y", "_adr.x");
    replace_all(clean, cap, "_adr.z", "_adr.x");
    replace_all(clean, cap, "_adr.w", "_adr.x");

    // Normalize NV_fragment_program2 half-precision / condition-code opcodes to ARBfp1.0
    replace_all(clean, cap, "MOVH\t", "MOV\t");
    replace_all(clean, cap, "MOVH ",  "MOV ");
    replace_all(clean, cap, "SUBH\t", "SUB\t");
    replace_all(clean, cap, "SUBH ",  "SUB ");
    replace_all(clean, cap, "ADDH\t", "ADD\t");
    replace_all(clean, cap, "ADDH ",  "ADD ");
    replace_all(clean, cap, "MULH\t", "MUL\t");
    replace_all(clean, cap, "MULH ",  "MUL ");
    replace_all(clean, cap, "MADH\t", "MAD\t");
    replace_all(clean, cap, "MADH ",  "MAD ");
    replace_all(clean, cap, "LRPH\t", "LRP\t");
    replace_all(clean, cap, "LRPH ",  "LRP ");
    replace_all(clean, cap, "DP3H\t", "DP3\t");
    replace_all(clean, cap, "DP3H ",  "DP3 ");
    replace_all(clean, cap, "DP4H\t", "DP4\t");
    replace_all(clean, cap, "DP4H ",  "DP4 ");
    replace_all(clean, cap, "RSQH\t", "RSQ\t");
    replace_all(clean, cap, "RSQH ",  "RSQ ");
    replace_all(clean, cap, "RCPH\t", "RCP\t");
    replace_all(clean, cap, "RCPH ",  "RCP ");
    replace_all(clean, cap, "MAXH\t", "MAX\t");
    replace_all(clean, cap, "MAXH ",  "MAX ");
    replace_all(clean, cap, "MINH\t", "MIN\t");
    replace_all(clean, cap, "MINH ",  "MIN ");
    replace_all(clean, cap, "SUBC\t", "SUB\t");
    replace_all(clean, cap, "SUBC ",  "SUB ");
    replace_all(clean, cap, "ADDC\t", "ADD\t");
    replace_all(clean, cap, "ADDC ",  "ADD ");
    replace_all(clean, cap, "MULC\t", "MUL\t");
    replace_all(clean, cap, "MULC ",  "MUL ");
    replace_all(clean, cap, "MOVC\t", "MOV\t");
    replace_all(clean, cap, "MOVC ",  "MOV ");
    replace_all(clean, cap, "MADC\t", "MAD\t");
    replace_all(clean, cap, "MADC ",  "MAD ");
    replace_all(clean, cap, "DP3C\t", "DP3\t");
    replace_all(clean, cap, "DP3C ",  "DP3 ");
    replace_all(clean, cap, "DP4C\t", "DP4\t");
    replace_all(clean, cap, "DP4C ",  "DP4 ");
    replace_all(clean, cap, "MAXC\t", "MAX\t");
    replace_all(clean, cap, "MAXC ",  "MAX ");
    replace_all(clean, cap, "MINC\t", "MIN\t");
    replace_all(clean, cap, "MINC ",  "MIN ");
    replace_all(clean, cap, "(LT.a)", ".a");
    replace_all(clean, cap, "(GE.a)", ".a");
    replace_all(clean, cap, "(GT.a)", ".a");
    replace_all(clean, cap, "(LE.a)", ".a");
    replace_all(clean, cap, "(EQ.a)", ".a");
    replace_all(clean, cap, "(NE.a)", ".a");

    // In ARBvp1.0 (target == 0x8620), literal float constants, |x| abs syntax, and NV_vp3 BRA are illegal.
    if (target == 0x8620u) {
        replace_all(clean, cap, "SUB _tmp0.x, 1.0, |tmp.w|;", "ABS _tmp0.x, tmp.w; SUB _tmp0.x, _tk_c.y, _tmp0.x;");
        replace_all(clean, cap, "SUB _tmp0.x, 1.0, |_tmp0.x|;", "ABS _tmp0.x, _tmp0.x; SUB _tmp0.x, _tk_c.y, _tmp0.x;");
        replace_all(clean, cap, ", 1.0;", ", _tk_c.y;");
        replace_all(clean, cap, ", 0.0;", ", _tk_c.x;");
        replace_all(clean, cap, "BRA point_lit0_skip (LT.w);", "");
        replace_all(clean, cap, "BRA point_lit1_skip (LT.w);", "");
        replace_all(clean, cap, "BRA point_lit2_skip (LT.w);", "");
        replace_all(clean, cap, "BRA point_lit3_skip (LT.w);", "");
        replace_all(clean, cap, "BRA point_lit0_skip (EQ.w);", "");
        replace_all(clean, cap, "BRA point_lit1_skip (EQ.w);", "");
        replace_all(clean, cap, "BRA point_lit2_skip (EQ.w);", "");
        replace_all(clean, cap, "BRA point_lit3_skip (EQ.w);", "");
        replace_all(clean, cap, "point_lit0_skip:", "");
        replace_all(clean, cap, "point_lit1_skip:", "");
        replace_all(clean, cap, "point_lit2_skip:", "");
        replace_all(clean, cap, "point_lit3_skip:", "");

        const char* hdr = "!!ARBvp1.0";
        char* hpos = strstr(clean, hdr);
        if (hpos) {
            const char* inject = "!!ARBvp1.0\nPARAM _tk_c = { 0.0, 1.0, 0.5, 2.0 };\n";
            size_t rest_len = strlen(hpos + strlen(hdr)) + 1;
            if ((size_t)(hpos - clean) + strlen(inject) + rest_len < cap) {
                memmove(hpos + strlen(inject), hpos + strlen(hdr), rest_len);
                memcpy(hpos, inject, strlen(inject));
            }
        }
    }

    int new_len = (int)strlen(clean);
    if (g_shader_logs < 5) {
        ++g_shader_logs;
        char logbuf[160];
        snprintf(logbuf, sizeof(logbuf),
            "Sanitized ARB shader #%d (target=0x%x, %d -> %d bytes)",
            g_shader_logs, target, len, new_len);
        hook_log(logbuf);
    }
    g_real_glProgramStringARB(target, format, new_len, clean);
    log_shader_error_if_any(target, clean);
    free(clean);
}

static void hook_glProgramStringARB(uint32_t target, uint32_t format, int len, const void* str) {
    glProgramStringARB(target, format, len, str);
}

LIND_API void* glXGetProcAddressARB(const unsigned char* proc_name) {
    static void* (*real_fn)(const unsigned char*) = NULL;
    if (!real_fn) {
        real_fn = (void* (*)(const unsigned char*))dlsym(RTLD_NEXT, "glXGetProcAddressARB");
    }
    void* res = real_fn ? real_fn(proc_name) : NULL;
    if (proc_name && strcmp((const char*)proc_name, "glProgramStringARB") == 0 && res) {
        g_real_glProgramStringARB = (GlProgramStringARBFn)res;
        hook_log("Hooked glProgramStringARB via glXGetProcAddressARB");
        return (void*)hook_glProgramStringARB;
    }
    if (proc_name && strcmp((const char*)proc_name, "glBindFramebufferEXT") == 0 && res) {
        g_real_glBindFramebufferEXT = (GlBindFramebufferEXTFn)res;
        return (void*)glBindFramebufferEXT;
    }
    return res;
}

LIND_API void* glXGetProcAddress(const unsigned char* proc_name) {
    static void* (*real_fn)(const unsigned char*) = NULL;
    if (!real_fn) {
        real_fn = (void* (*)(const unsigned char*))dlsym(RTLD_NEXT, "glXGetProcAddress");
    }
    void* res = real_fn ? real_fn(proc_name) : NULL;
    if (proc_name && strcmp((const char*)proc_name, "glProgramStringARB") == 0 && res) {
        g_real_glProgramStringARB = (GlProgramStringARBFn)res;
        hook_log("Hooked glProgramStringARB via glXGetProcAddress");
        return (void*)hook_glProgramStringARB;
    }
    if (proc_name && strcmp((const char*)proc_name, "glBindFramebufferEXT") == 0 && res) {
        g_real_glBindFramebufferEXT = (GlBindFramebufferEXTFn)res;
        return (void*)glBindFramebufferEXT;
    }
    return res;
}

// Guard stub for load_objset_texture (0x08065c92) so NULL entries skipped by
// load_textures/set_texture2 safely store texture id 0 instead of crashing.
static void __attribute__((naked)) load_objset_tex_null_guard(void) {
    __asm__ volatile(
        "mov (%ecx, %edx, 4), %eax\n"
        "test %eax, %eax\n"
        "jz 1f\n"
        "mov 0xc(%eax), %edi\n"
        "jmp 2f\n"
        "1:\n"
        "xor %edi, %edi\n"
        "2:\n"
        "push $0x08065c98\n"
        "ret\n"
    );
}

// Guard stub for set_texture2 (0x0807b9fc) so corrupted/huge texture offsets
// return NULL cleanly instead of segfaulting at 0x0807ba04.
static void __attribute__((naked)) set_texture2_offset_guard(void) {
    __asm__ volatile(
        "push %eax\n"
        "mov 0xc(%ebx, %edx, 4), %eax\n"
        "cmp $0x04000000, %eax\n"
        "ja 1f\n"
        "add %eax, %ebx\n"
        "pop %eax\n"
        "test %edx, %edx\n"
        "jnz 2f\n"
        "push $0x0807ba04\n"
        "ret\n"
        "2:\n"
        "push $0x0807ba45\n"
        "ret\n"
        "1:\n"
        "pop %eax\n"
        "xor %eax, %eax\n"
        "push $0x0807b877\n"
        "ret\n"
    );
}

// Guard stub for load_textures (0x0807bd6f) so NULL return from set_texture skips safely.
static void __attribute__((naked)) load_textures_null_guard(void) {
    __asm__ volatile(
        "test %eax, %eax\n"
        "jz 1f\n"
        "cmpl $1, (%eax)\n"
        "je 2f\n"
        "1:\n"
        "push $0x0807bd74\n"
        "ret\n"
        "2:\n"
        "push $0x0807bda9\n"
        "ret\n"
    );
}

// Guard stub for load_textures_index (0x0807beea) used when streaming player
// aircraft textures one-by-one upon confirming Aircraft Select.
static void __attribute__((naked)) load_textures_index_null_guard(void) {
    __asm__ volatile(
        "test %eax, %eax\n"
        "jz 1f\n"
        "cmpl $1, (%eax)\n"
        "je 2f\n"
        "1:\n"
        "push $0x0807be6d\n"
        "ret\n"
        "2:\n"
        "push $0x0807bef3\n"
        "ret\n"
    );
}

// Guard stub for load_objset_texture_one (0x08065db1) so NULL texture entries
// store GL texture id 0 instead of dereferencing eax+0xc.
static void __attribute__((naked)) load_objset_tex_one_null_guard(void) {
    __asm__ volatile(
        "mov (%edx, %ecx, 4), %eax\n"
        "test %eax, %eax\n"
        "jz 1f\n"
        "mov 0xc(%eax), %edx\n"
        "jmp 2f\n"
        "1:\n"
        "xor %edx, %edx\n"
        "2:\n"
        "push $0x08065db7\n"
        "ret\n"
    );
}

static int patch_jmp5(uintptr_t addr, void* dst) {
    long page = sysconf(_SC_PAGESIZE);
    if (page <= 0) page = 4096;
    uintptr_t aligned = addr & ~((uintptr_t)page - 1);
    if (mprotect((void*)aligned, (size_t)page * 2, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        return 0;
    }
    uint8_t* p = (uint8_t*)addr;
    int32_t rel = (int32_t)((uintptr_t)dst - (addr + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, sizeof(rel));
    return 1;
}

static int patch_fn_ret(uintptr_t addr, int ret_val) {
    long page = sysconf(_SC_PAGESIZE);
    if (page <= 0) page = 4096;
    uintptr_t aligned = addr & ~((uintptr_t)page - 1);
    if (mprotect((void*)aligned, (size_t)page * 2, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        return 0;
    }
    uint8_t* p = (uint8_t*)addr;
    // mov eax, imm32; ret
    p[0] = 0xB8;
    p[1] = (uint8_t)(ret_val & 0xFF);
    p[2] = (uint8_t)((ret_val >> 8) & 0xFF);
    p[3] = (uint8_t)((ret_val >> 16) & 0xFF);
    p[4] = (uint8_t)((ret_val >> 24) & 0xFF);
    p[5] = 0xC3;
    return 1;
}

// ---------------------------------------------------------------------------
// Clean-room Steam Deck (/dev/input/js0) -> After Burner Climax JVS bridge
// ---------------------------------------------------------------------------
static volatile uint32_t g_p1_buttons  = 0;
static volatile float    g_p1_stick_x  = 0.0f;
static volatile float    g_p1_stick_y  = 0.0f;
static volatile float    g_p1_throttle = 0.0f;

// Hook for get_io_jvs_input(int player, tag_InputSwitch* out) at 0x08095052.
// Called synchronously on the main game thread AFTER ctrl_io_jvs() (0x080944f8)
// finishes zeroing 0x0958bce8, so our digital switches and 3 analog flight axes
// are delivered cleanly every frame without race conditions or overwrites.
static void hook_get_io_jvs_input(int player, uint32_t* out) {
    if (!out) {
        return;
    }
    memset(out, 0, 0x34);
    if (player == 0) {
        out[0] = g_p1_buttons;
        float* analog_out = (float*)out;
        analog_out[5] = g_p1_stick_x;  // +0x14 -> get_switch_analog(0, 6) Flight Stick X
        analog_out[6] = g_p1_stick_y;  // +0x18 -> get_switch_analog(0, 7) Flight Stick Y
        analog_out[8] = g_p1_throttle; // +0x20 -> get_switch_analog(0, 8) Throttle Lever
    }
}

static float normalize_stick_axis(int16_t raw, float deadzone) {
    float v = (float)raw / 32767.0f;
    if (v > 1.0f)  v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    if (v > -deadzone && v < deadzone) {
        return 0.0f;
    }
    if (v > 0.0f) {
        return (v - deadzone) / (1.0f - deadzone);
    }
    return (v + deadzone) / (1.0f - deadzone);
}

static float normalize_trigger_axis(int16_t raw) {
    float v = ((float)raw + 32767.0f) / 65534.0f;
    if (v < 0.05f) return 0.0f;
    if (v > 1.0f)  return 1.0f;
    return v;
}

static void* deck_js_thread(void* arg) {
    (void)arg;
    int fd = -1;
    uint32_t btn_state = 0;
    int16_t lx = 0, ly = 0;
    int16_t l2_raw = -32767, r2_raw = -32767;
    int16_t hat_x = 0, hat_y = 0;
    int coin_prev = 0;
    int btn_logs = 0;

    for (;;) {
        if (fd < 0) {
            fd = open("/dev/input/js0", O_RDONLY | O_NONBLOCK);
            if (fd >= 0) {
                hook_log("Steam Deck /dev/input/js0 opened for JVS digital + analog flight controls");
            } else {
                usleep(500000);
                continue;
            }
        }

        struct js_event ev;
        while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
            int is_init = (ev.type & JS_EVENT_INIT) != 0;
            uint8_t type = ev.type & ~JS_EVENT_INIT;
            if (type == JS_EVENT_BUTTON) {
                if (ev.number < 32) {
                    if (ev.value) btn_state |= (1u << ev.number);
                    else          btn_state &= ~(1u << ev.number);
                }
                if (!is_init && ev.value && btn_logs < 60) {
                    ++btn_logs;
                    char bbuf[96];
                    snprintf(bbuf, sizeof(bbuf), "js0 btn=%u val=%d mask=0x%x",
                        (unsigned)ev.number, (int)ev.value, (unsigned)btn_state);
                    hook_log(bbuf);
                }
            } else if (type == JS_EVENT_AXIS) {
                if (ev.number == 0)      lx = ev.value;
                else if (ev.number == 1) ly = ev.value;
                else if (ev.number == 2 && !is_init) l2_raw = ev.value;
                else if (ev.number == 5 && !is_init) r2_raw = ev.value;
                else if (ev.number == 6) hat_x = ev.value;
                else if (ev.number == 7) hat_y = ev.value;
            }
        }

        // In-framebuffer Teknux Penguin Pause / Exit overlay (L1 + R1).
        static uint32_t prev_btn_state = 0;
        static int combo_latched = 0;
        const uint32_t edge = btn_state & ~prev_btn_state;
        prev_btn_state = btn_state;

        const int combo_now = ((btn_state & (1u << 4)) && (btn_state & (1u << 5))) ? 1 : 0;
        if (!g_host_exit_dialog && combo_now && !combo_latched) {
            combo_latched = 1;
            if (!g_exit_overlay_open) {
                g_exit_selected = 1; /* Default to Cancel for safety */
                g_exit_overlay_open = 1;
                hook_log("Opened in-framebuffer Teknux Pause/Exit overlay (L1+R1)");
            } else {
                g_exit_overlay_open = 0;
            }
        } else if (!combo_now) {
            combo_latched = 0;
        }

        if (g_exit_overlay_open) {
            /* Suppress game inputs while exit confirmation is shown. */
            g_p1_buttons  = 0;
            g_p1_stick_x  = 0.0f;
            g_p1_stick_y  = 0.0f;
            g_p1_throttle = 0.0f;

            if (lx < -18000 || hat_x < -16000) {
                g_exit_selected = 0;
            } else if (lx > 18000 || hat_x > 16000) {
                g_exit_selected = 1;
            }

            if (edge & (1u << 0)) { /* A button: confirm */
                if (g_exit_selected == 0) {
                    hook_log("User confirmed Exit Game from overlay -> exiting cleanly");
                    _exit(0);
                } else {
                    g_exit_overlay_open = 0;
                }
            } else if (edge & (1u << 1)) { /* B button: cancel */
                g_exit_overlay_open = 0;
            }

            usleep(8000);
            continue;
        }

        // Rising-edge coin insert on View / Back (button 6) or L3 (button 9)
        int coin_now = ((btn_state & (1u << 6)) || (btn_state & (1u << 9))) ? 1 : 0;
        if (coin_now && !coin_prev) {
            __sync_fetch_and_add(&g_pending_coins, 1);
            hook_log("Coin queued (View/Back pressed)");
        }
        coin_prev = coin_now;

        // Verified via disassembly of make_switch_data (0x08078ed0) and
        // check_player_game_start (0x08095a36):
        //   0x0001 = START -> sw 0x0001 (enters gameplay mode 7 & confirms Continue!)
        //   0x0020 = UP    -> sw 0x0020
        //   0x0040 = DOWN  -> sw 0x0010
        //   0x0080 = LEFT  -> sw 0x0080
        //   0x0100 = RIGHT -> sw 0x0040
        //   0x0200 = PUSH1 -> sw 0x0100 (Vulcan Machine Gun / Menu Confirm - A)
        //   0x0400 = PUSH2 -> sw 0x0200 (Fire Missile - X)
        //   0x0800 = PUSH3 -> sw 0x0400 (Climax Mode Slow-Mo - B)
        //   0x1000 = PUSH4 -> sw 0x0800 (Auxiliary / View - Y)
        const int16_t deadzone = 12000;
        uint32_t mask = 0;
        if (btn_state & (1u << 7))                mask |= 0x0001u; // Start (Menu / Hamburger)
        if (ly < -deadzone || hat_y < -deadzone)  mask |= 0x0020u; // Up
        if (ly >  deadzone || hat_y >  deadzone)  mask |= 0x0040u; // Down
        if (lx < -deadzone || hat_x < -deadzone)  mask |= 0x0080u; // Left
        if (lx >  deadzone || hat_x >  deadzone)  mask |= 0x0100u; // Right
        if (btn_state & (1u << 0))                mask |= 0x0200u; // Vulcan / Confirm (A)
        if (btn_state & (1u << 2))                mask |= 0x0400u; // Missile (X)
        if (btn_state & (1u << 1))                mask |= 0x0800u; // Climax Mode (B)
        if (btn_state & (1u << 3))                mask |= 0x1000u; // Auxiliary / View (Y)

        float ax = normalize_stick_axis(lx, 0.12f);
        float ay = normalize_stick_axis(ly, 0.12f);
        if (ax == 0.0f && hat_x != 0) {
            ax = (hat_x < 0) ? -1.0f : 1.0f;
        }
        if (ay == 0.0f && hat_y != 0) {
            ay = (hat_y < 0) ? -1.0f : 1.0f;
        }

        // R2 accelerates into Afterburner (+1.0); L2 engages Air Brake (-1.0).
        // Negated before writing because ctrl_player_input (0x080998ba) executes fchs.
        float throttle = normalize_trigger_axis(r2_raw) - normalize_trigger_axis(l2_raw);

        g_p1_buttons  = mask;
        g_p1_stick_x  = ax;
        g_p1_stick_y  = ay;
        g_p1_throttle = -throttle;

        usleep(8000); // ~125 Hz low-latency polling
    }
    return NULL;
}

__attribute__((constructor))
static void install_lindbergh_patches(void) {
    // Only patch when preloaded into After Burner Climax (`abc`), leaving helper
    // processes like sh/bash completely untouched.
    char exe[512];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) return;
    exe[n] = '\0';
    if (!strstr(exe, "/abc")) return;

    // Keep Free Play enabled for After Burner Climax (verified reliable on Steam Deck).
    g_free_play_mode = 1;
    const char* env_host_exit = getenv("TEKNUX_HOST_EXIT_DIALOG");
    g_host_exit_dialog = (env_host_exit && strcmp(env_host_exit, "1") == 0) ? 1 : 0;

    int ok = 0;
    int expected = 22;
    ok += patch_fn_ret(0x081e7b2au, 1); // amLibIsBasebdAvailable() -> 1
    ok += patch_fn_ret(0x081e3424u, 0); // amDongleInit()           -> 0 (OK)
    ok += patch_fn_ret(0x081e3772u, 1); // amDongleIsAvailable()    -> 1
    ok += patch_fn_ret(0x081e3792u, 1); // amDongleIsDevelop()      -> 1
    ok += patch_fn_ret(0x081e369eu, 0); // amDongleUpdate()         -> 0
    ok += patch_fn_ret(0x0816903cu, 1); // check_dongle_validate_internal() -> 1
    ok += patch_fn_ret(0x08168ff6u, 1); // is_dongle_validate()     -> 1 (clears Error 15)
    ok += patch_fn_ret(0x08169002u, 1); // check_dongle_validate()  -> 1 (clears Error 15)
    ok += patch_fn_ret(0x08064cb8u, 0); // check_security_error()   -> 0 (OK)
    ok += patch_fn_ret(0x080617e2u, 0); // get_io_error()           -> 0 (no JVS board error)
    ok += patch_fn_ret(0x08175ae2u, 0); // is_cabinet_sensor_respond() -> 0 (no motion cabinet)
    ok += patch_fn_ret(0x08175ab2u, 0); // is_cabinet_error()          -> 0 (no cabinet error)
    ok += patch_fn_ret(0x08175a10u, 1); // is_cabinet_initialized()    -> 1 (cabinet ready!)
    ok += patch_fn_ret(0x08064c04u, 0); // check_error_mode()       -> 0 (skip hardware err screen)
    ok += patch_fn_ret(0x08198390u, 3); // mwPlyGetStat()           -> 3 (PLAYEND, avoid NULL crash)
    ok += patch_jmp5(0x0807bd6fu, (void*)load_textures_null_guard); // guard NULL texture ptr
    ok += patch_jmp5(0x0807beeau, (void*)load_textures_index_null_guard); // guard NULL single-tex ptr
    ok += patch_jmp5(0x0807b9fcu, (void*)set_texture2_offset_guard); // guard bad tex2 offset
    ok += patch_jmp5(0x08065c92u, (void*)load_objset_tex_null_guard); // guard NULL id copy
    ok += patch_jmp5(0x08065db1u, (void*)load_objset_tex_one_null_guard); // guard NULL single-tex id copy
    if (g_free_play_mode) {
        expected = 23;
        ok += patch_fn_ret(0x081e2d7bu, 1); // amCreditIsEnough() -> 1 (Free Play enabled in Setting)
    }
    ok += patch_jmp5(0x08095052u, (void*)hook_get_io_jvs_input); // JVS P1 buttons + analog flight stick
    ok += patch_jmp5(0x08060ab8u, (void*)hook_reshape_callback); // Lock internal 640x480 + 4:3 pillarbox

    char buf[160];
    snprintf(buf, sizeof(buf),
        "Lindbergh patches applied: %d/%d (4:3 FBO + JVS + SEGAAPI audio | free_play=%d host_exit=%d)",
        ok, expected, g_free_play_mode, g_host_exit_dialog);
    hook_log(buf);

    pthread_t tid;
    if (pthread_create(&tid, NULL, deck_js_thread, NULL) == 0) {
        pthread_detach(tid);
    }
}

static int is_lindbergh_dev(const char* path) {
    if (!path) return 0;
    return (strcmp(path, "/dev/lbb") == 0 ||
            strcmp(path, "/dev/input/jj0") == 0 ||
            strncmp(path, "/dev/i2c/", 9) == 0 ||
            strncmp(path, "/dev/tts/", 9) == 0);
}

// Do NOT remap /dev/input/jj0 to /dev/input/js0: abc's built-in ctrl_js
// (0x08094232) maps Linux button 7 (Steam Deck Start/Menu) to raw 0x00010000
// -> sw 0x8000 (Developer Reset!) and misinterprets resting L2/R2 triggers.
// Leaving /dev/input/jj0 absent keeps ctrl_js inactive while deck_js_thread
// drives clean arcade JVS digital + analog flight controls from /dev/input/js0.
static const char* remap_path(const char* path) {
    return path;
}

LIND_API int open(const char* path, int flags, ...) {
    static int (*real_open)(const char*, int, ...) = NULL;
    if (!real_open) {
        real_open = (int (*)(const char*, int, ...))dlsym(RTLD_NEXT, "open");
    }
    if (is_lindbergh_dev(path)) {
        char buf[160];
        snprintf(buf, sizeof(buf), "open('%s', flags=0x%x) -> '%s'",
            path, flags, remap_path(path));
        hook_log(buf);
    }
    path = remap_path(path);
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        int mode = va_arg(ap, int);
        va_end(ap);
        return real_open ? real_open(path, flags, mode) : -1;
    }
    return real_open ? real_open(path, flags) : -1;
}

LIND_API int open64(const char* path, int flags, ...) {
    static int (*real_open64)(const char*, int, ...) = NULL;
    if (!real_open64) {
        real_open64 = (int (*)(const char*, int, ...))dlsym(RTLD_NEXT, "open64");
    }
    if (is_lindbergh_dev(path)) {
        char buf[160];
        snprintf(buf, sizeof(buf), "open64('%s', flags=0x%x) -> '%s'",
            path, flags, remap_path(path));
        hook_log(buf);
    }
    path = remap_path(path);
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        int mode = va_arg(ap, int);
        va_end(ap);
        return real_open64 ? real_open64(path, flags, mode) : -1;
    }
    return real_open64 ? real_open64(path, flags) : -1;
}
