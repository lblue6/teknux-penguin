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

LIND_API void glViewport(int x, int y, int w, int h) {
    static void (*real_fn)(int, int, int, int) = NULL;
    static int s_vp_logs = 0;
    static int s_last_w = -1, s_last_h = -1;
    if (!real_fn) {
        real_fn = (void (*)(int, int, int, int))dlsym(RTLD_NEXT, "glViewport");
    }
    if ((w != s_last_w || h != s_last_h) && s_vp_logs < 12) {
        s_last_w = w;
        s_last_h = h;
        ++s_vp_logs;
        char buf[128];
        snprintf(buf, sizeof(buf), "glViewport(%d, %d, %d, %d)", x, y, w, h);
        hook_log(buf);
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
    char buf[128];
    snprintf(buf, sizeof(buf), "glutInitWindowSize(%dx%d) keeping native size for gamescope FSR", w, h);
    hook_log(buf);
    if (real_fn) {
        real_fn(w, h);
    }
}

LIND_API int glutCreateWindow(const char* title) {
    static int (*real_fn)(const char*) = NULL;
    if (!real_fn) {
        real_fn = (int (*)(const char*))dlsym(RTLD_NEXT, "glutCreateWindow");
    }
    int win = real_fn ? real_fn(title) : 0;
    char buf[256];
    snprintf(buf, sizeof(buf), "glutCreateWindow('%s') -> win=%d", title ? title : "", win);
    hook_log(buf);
    return win;
}

typedef int (*AmCreditAddCoinFn)(int slot, int count);
static volatile int g_pending_coins = 0;

LIND_API void glutSwapBuffers(void) {
    static void (*real_fn)(void) = NULL;
    static int s_logged = 0;
    if (!real_fn) {
        real_fn = (void (*)(void))dlsym(RTLD_NEXT, "glutSwapBuffers");
    }
    if (!s_logged) {
        s_logged = 1;
        hook_log("glutSwapBuffers FIRST CALL!");
    }
    // Keep Free Play enabled (0x0a0a0d87 = 1 in amCreditInfo) so the game can
    // always be started cleanly even if amCreditLoadData resets the credit byte.
    *(volatile uint8_t*)0x0a0a0d87u = 1;
    // Insert queued credits safely directly into amCreditInfo (0x0a0a0da0)
    // on the main thread — zero indirect call crash risk.
    while (g_pending_coins > 0) {
        __sync_fetch_and_sub(&g_pending_coins, 1);
        volatile uint8_t* p1_credit = (volatile uint8_t*)0x0a0a0da0u;
        if (*p1_credit < 99) {
            *p1_credit = (uint8_t)(*p1_credit + 1);
        }
        char cbuf[96];
        snprintf(cbuf, sizeof(cbuf), "Coin inserted safely -> credits=%u", (unsigned)(*p1_credit));
        hook_log(cbuf);
    }
    if (real_fn) {
        real_fn();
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

    // Fix NV_vertex_program3 ARL syntax -> strict ARBvp1.0 syntax (requires .x mask)
    replace_all(clean, cap, "ARL _adr, vertex.attrib[7];", "ARL _adr.x, vertex.attrib[7].x;");
    replace_all(clean, cap, "ARL _adr, fresnel_index;", "ARL _adr.x, fresnel_index.x;");
    replace_all(clean, cap, "ARL _adr, ", "ARL _adr.x, ");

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
// Clean-room Steam Deck (/dev/input/js0) -> After Burner Climax input bridge
// ---------------------------------------------------------------------------
static void* deck_js_thread(void* arg) {
    (void)arg;
    int fd = -1;
    uint32_t btn_state = 0;
    int16_t lx = 0, ly = 0;
    int16_t hat_x = 0, hat_y = 0;
    int coin_prev = 0;
    int btn_logs = 0;

    volatile uint32_t* p1_sw = (volatile uint32_t*)0x08347c80u;

    for (;;) {
        if (fd < 0) {
            fd = open("/dev/input/js0", O_RDONLY | O_NONBLOCK);
            if (fd >= 0) {
                hook_log("Steam Deck /dev/input/js0 opened for controls");
            } else {
                usleep(500000);
                continue;
            }
        }

        struct js_event ev;
        while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
            uint8_t type = ev.type & ~JS_EVENT_INIT;
            if (type == JS_EVENT_BUTTON) {
                if (ev.number < 32) {
                    if (ev.value) btn_state |= (1u << ev.number);
                    else          btn_state &= ~(1u << ev.number);
                }
                if (ev.value && btn_logs < 60) {
                    ++btn_logs;
                    char bbuf[96];
                    snprintf(bbuf, sizeof(bbuf), "js0 btn=%u val=%d mask=0x%x",
                        (unsigned)ev.number, (int)ev.value, (unsigned)btn_state);
                    hook_log(bbuf);
                }
            } else if (type == JS_EVENT_AXIS) {
                if (ev.number == 0) lx = ev.value;
                else if (ev.number == 1) ly = ev.value;
                else if (ev.number == 6) hat_x = ev.value;
                else if (ev.number == 7) hat_y = ev.value;
            }
        }

        // Exit cleanly on L1 + R1 (buttons 4 + 5 on Steam Deck / Xbox layout)
        if ((btn_state & (1u << 4)) && (btn_state & (1u << 5))) {
            hook_log("L1+R1 exit combo pressed -> exiting cleanly");
            _exit(0);
        }

        // Rising-edge coin insert on View / Back (button 6) -> queued safely for main thread
        int coin_now = (btn_state & (1u << 6)) ? 1 : 0;
        if (coin_now && !coin_prev) {
            __sync_fetch_and_add(&g_pending_coins, 1);
            hook_log("Coin queued (View/Back pressed)");
        }
        coin_prev = coin_now;

        // Build After Burner Climax raw switch mask (0x08347c80).
        // Verified via disassembly of make_switch_data (0x08078ed0):
        //   0x0020 = UP    -> sw 0x0020
        //   0x0040 = DOWN  -> sw 0x0010
        //   0x0080 = LEFT  -> sw 0x0080
        //   0x0100 = RIGHT -> sw 0x0040
        //   0x0200 = PUSH1 -> sw 0x0100 (Start / Vulcan / Enter / Space!)
        //   0x0400 = PUSH2 -> sw 0x0200 (Missile / X)
        //   0x0800 = PUSH3 -> sw 0x0400 (Climax / B)
        //   0x1000 = PUSH4 -> sw 0x0800 (View / Action / Y)
        // Note: raw bit 0x0010 is NOT read by make_switch_data at all.
        const int16_t deadzone = 12000;
        uint32_t mask = 0;
        if (ly < -deadzone || hat_y < -deadzone)                  mask |= 0x0020u; // Up
        if (ly >  deadzone || hat_y >  deadzone)                  mask |= 0x0040u; // Down
        if (lx < -deadzone || hat_x < -deadzone)                  mask |= 0x0080u; // Left
        if (lx >  deadzone || hat_x >  deadzone)                  mask |= 0x0100u; // Right
        if ((btn_state & (1u << 7)) || (btn_state & (1u << 0)))   mask |= 0x0200u; // Start / Vulcan (Menu or A)
        if (btn_state & (1u << 2))                                mask |= 0x0400u; // Missile (X)
        if (btn_state & (1u << 1))                                mask |= 0x0800u; // Climax (B)
        if (btn_state & (1u << 3))                                mask |= 0x1000u; // View / Action (Y)

        *p1_sw = (*p1_sw & ~0x1FF0u) | mask;
        usleep(16000); // ~60 Hz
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

    int ok = 0;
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
    ok += patch_jmp5(0x0807b9fcu, (void*)set_texture2_offset_guard); // guard bad tex2 offset
    ok += patch_jmp5(0x08065c92u, (void*)load_objset_tex_null_guard); // guard NULL id copy
    ok += patch_fn_ret(0x081df428u, 0); // criauMemSynth_Play()     -> 0 (no NULL voice memcpy)
    ok += patch_fn_ret(0x081e0146u, 0); // criauMemSynth_SetParam() -> 0 (no NULL voice memcpy)

    char buf[128];
    snprintf(buf, sizeof(buf), "Lindbergh patches applied: %d/20", ok);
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

static const char* remap_path(const char* path) {
    if (path && strcmp(path, "/dev/input/jj0") == 0) {
        return "/dev/input/js0";
    }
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
