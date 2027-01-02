// Teknux Penguin — Clean-Room Global VR HID & Light-Gun Shim for Aliens: Extermination
//
// Responsibilities:
// 1. Restores the in-memory HASP dongle response table at 0x00456DB6 when Wine/Proton
//    zero-fills past `.text`'s VirtualSize (0x55DB6), preventing the startup page fault
//    without modifying the game binary on disk.
// 2. Hooks `joyGetPosEx` (IAT 0x059892B8) to translate Steam Deck XInput sticks/triggers
//    (and optional mouse/trackpad movement) into smooth light-gun aiming and fire/grenade/
//    flamethrower buttons.
// 3. Hooks `GetAsyncKeyState` (IAT 0x059892B0) so Steam Deck View/Back inserts credits
//    with a valid 80 ms arcade coin-mech pulse (20..400 ms window) and Start triggers P1 Start.
// 4. Exports the 4 `hid.dll` entry points imported by `aliens dehasped.exe`.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <xinput.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../common/teknux_overlay_font.h"

namespace {

// ---------------------------------------------------------------------------
// Verified addresses for `aliens dehasped.exe` (PE32, ImageBase 0x00400000)
// ---------------------------------------------------------------------------
constexpr uintptr_t kHaspStubAddr            = 0x00456DB6u;
constexpr uintptr_t kIatGlViewport           = 0x059891D4u;
constexpr uintptr_t kIatGetAsyncKeyState     = 0x059892B0u;
constexpr uintptr_t kIatJoyGetPosEx          = 0x059892B8u;
constexpr uintptr_t kIatGlutPostRedisplay    = 0x059892D8u;
constexpr uintptr_t kIatGlutCreateWindowExit = 0x059892DCu;
constexpr uintptr_t kIatGlutInitWithExit     = 0x059892E0u;
constexpr uintptr_t kIatGlutInitWindowSize   = 0x059892E4u;
constexpr uintptr_t kIatGlutInitWindowPos    = 0x059892E8u;
constexpr uintptr_t kIatGlutGameModeString   = 0x059892F0u;
constexpr uintptr_t kIatGlutEnterGameMode    = 0x059892F4u;
constexpr uintptr_t kIatGlutDisplayFunc      = 0x05989300u;
constexpr uintptr_t kIatGlutMainLoop         = 0x0598930Cu;

// Original 192-byte dehasped stub + "ALIENS1.0CTRYUS CAB1" payload that lives in
// `.text` raw padding (file offset 0x56DB6) beyond VirtualSize (0x55DB6).
constexpr uint8_t kHaspStubPayload[] = {
    0x80, 0xff, 0x01, 0x75, 0x05, 0x66, 0xb8, 0x01, 0x00, 0xc3, 0x80, 0xff,
    0x05, 0x75, 0x20, 0x66, 0x81, 0xfa, 0xd7, 0x5d, 0x75, 0x0b, 0x66, 0xb8,
    0x01, 0x00, 0x66, 0x89, 0xc3, 0x66, 0x89, 0xc1, 0xc3, 0x66, 0xb8, 0x00,
    0x00, 0x66, 0x89, 0xc3, 0x66, 0x89, 0xc1, 0x66, 0x89, 0xc2, 0xc3, 0x80,
    0xff, 0x06, 0x75, 0x11, 0x66, 0xb8, 0xb1, 0x78, 0x66, 0xbb, 0x58, 0x33,
    0x66, 0xb9, 0x00, 0x00, 0x66, 0xba, 0xf0, 0x23, 0xc3, 0x80, 0xff, 0x32,
    0x75, 0xd7, 0x66, 0x83, 0xfe, 0x38, 0x76, 0x16, 0x66, 0xb8, 0x00, 0x00,
    0x66, 0x89, 0xc3, 0x66, 0xb9, 0xfe, 0xff, 0x66, 0x89, 0xc2, 0xc3, 0x90,
    0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0xbb, 0x3a, 0x6e, 0x45, 0x00, 0x66,
    0x89, 0xf1, 0x66, 0xd1, 0xe7, 0x8d, 0x34, 0x3b, 0x90, 0x90, 0x66, 0xd1,
    0xef, 0x97, 0x90, 0x90, 0xf3, 0x66, 0xa5, 0x97, 0x66, 0x31, 0xc9, 0xc3,
    // 0x00456E3A: "ALIENS1.0CTRYUS CAB1" followed by 0xFF padding
    0x41, 0x4c, 0x49, 0x45, 0x4e, 0x53, 0x31, 0x2e, 0x30, 0x43, 0x54, 0x52,
    0x59, 0x55, 0x53, 0x20, 0x43, 0x41, 0x42, 0x31,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff
};

using GlViewportFn           = void(WINAPI*)(int, int, int, int);
using GetAsyncKeyStateFn     = SHORT(WINAPI*)(int);
using JoyGetPosExFn          = MMRESULT(WINAPI*)(UINT, LPJOYINFOEX);
using GlutInitWithExitFn     = void(WINAPI*)(int*, char**, void(__cdecl*)(int));
using GlutCreateWindowExitFn = int(WINAPI*)(const char*, void(__cdecl*)(int));
using GlutInitWindowSizeFn   = void(WINAPI*)(int, int);
using GlutInitWindowPosFn    = void(WINAPI*)(int, int);
using GlutGameModeStringFn   = void(WINAPI*)(const char*);
using GlutEnterGameModeFn    = int(WINAPI*)(void);
using GlutDisplayFuncFn      = void(WINAPI*)(void(__cdecl*)(void));
using GlutPostRedisplayFn    = void(WINAPI*)(void);
using GlutMainLoopFn         = void(WINAPI*)(void);
using XInputGetStateFn       = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);

GlViewportFn           g_real_gl_viewport             = nullptr;
GetAsyncKeyStateFn     g_real_get_async_key_state     = nullptr;
JoyGetPosExFn          g_real_joy_get_pos_ex          = nullptr;
GlutInitWithExitFn     g_real_glut_init_with_exit     = nullptr;
GlutCreateWindowExitFn g_real_glut_create_window_exit = nullptr;
GlutInitWindowSizeFn   g_real_glut_init_window_size   = nullptr;
GlutInitWindowPosFn    g_real_glut_init_window_pos    = nullptr;
GlutGameModeStringFn   g_real_glut_game_mode_string   = nullptr;
GlutEnterGameModeFn    g_real_glut_enter_game_mode    = nullptr;
GlutDisplayFuncFn      g_real_glut_display_func       = nullptr;
GlutPostRedisplayFn    g_real_glut_post_redisplay     = nullptr;
GlutMainLoopFn         g_real_glut_main_loop          = nullptr;
void(__cdecl*          g_game_display_cb)(void)       = nullptr;
HWND                   g_game_hwnd                    = nullptr;
void(__cdecl*          g_saved_exit_func)(int)        = nullptr;
XInputGetStateFn       g_xinput_get_state             = nullptr;

// Virtual light-gun cursor state in normalized [0.0, 1.0] coordinates.
float g_gun_x = 0.5f;
float g_gun_y = 0.5f;
DWORD g_last_tick = 0;

// Arcade coin pulse generator (Aliens requires a 20..400 ms key pulse on VK_LCONTROL).
bool  g_prev_back_btn      = false;
DWORD g_coin_pulse_end_ms  = 0;
DWORD g_freeplay_last_ms   = 0;
bool  g_freeplay_enabled   = false;
bool  g_start_held         = false;

// In-framebuffer Teknux Penguin Pause / Exit overlay state (works in Gaming Mode).
volatile LONG g_exit_overlay_open = 0;
volatile LONG g_exit_selected     = 1; // 0 = EXIT GAME, 1 = CANCEL

void pump_win32_messages() {
    MSG msg{};
    while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            TerminateProcess(GetCurrentProcess(), 0);
        }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

void log_line(const char* msg) {
    OutputDebugStringA("[Teknux-Aliens] ");
    OutputDebugStringA(msg);
    OutputDebugStringA("\n");
    static FILE* s_log = nullptr;
    if (!s_log) {
        s_log = std::fopen("teknux_aliens.log", "w");
    }
    if (s_log) {
        std::fprintf(s_log, "[%lu] %s\n", static_cast<unsigned long>(GetTickCount()), msg);
        std::fflush(s_log);
    }
}

void init_xinput() {
    if (g_xinput_get_state) {
        return;
    }
    const char* dlls[] = {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"};
    for (const char* name : dlls) {
        HMODULE mod = LoadLibraryA(name);
        if (mod) {
            g_xinput_get_state = reinterpret_cast<XInputGetStateFn>(
                GetProcAddress(mod, "XInputGetState"));
            if (g_xinput_get_state) {
                log_line("Loaded XInput for Steam Deck light-gun controls");
                return;
            }
        }
    }
}

float normalize_stick(SHORT raw, float deadzone) {
    float v = static_cast<float>(raw) / 32767.0f;
    if (v > 1.0f)  v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    if (std::fabs(v) < deadzone) {
        return 0.0f;
    }
    return (v > 0.0f) ? (v - deadzone) / (1.0f - deadzone)
                      : (v + deadzone) / (1.0f - deadzone);
}

// Non-blocking gamepad state updated on a background thread via XInput so the
// main GLUT / game thread never stalls on Wine HID/winmm enumeration.
volatile float g_pad_dx    = 0.0f;
volatile float g_pad_dy    = 0.0f;
volatile DWORD g_pad_btns  = 0;
volatile LONG  g_pad_back  = 0;
volatile LONG  g_pad_start = 0;
volatile DWORD g_main_tid  = 0;

DWORD WINAPI gamepad_poll_thread(LPVOID /*param*/) {
    // Wait briefly for GLUT & game initialization to finish before loading XInput.
    Sleep(1500);
    init_xinput();
    if (!g_xinput_get_state) {
        log_line("Background XInput poll: no XInput DLL available (mouse/keyboard still active)");
    } else {
        log_line("Background XInput poll thread running for Steam Deck controls");
    }

    for (;;) {
        XINPUT_STATE st{};
        bool found = false;
        if (g_xinput_get_state) {
            for (DWORD i = 0; i < 4; ++i) {
                if (g_xinput_get_state(i, &st) == ERROR_SUCCESS) {
                    found = true;
                    break;
                }
            }
        }
        if (found) {
            float dx = normalize_stick(st.Gamepad.sThumbLX, 0.14f) +
                       normalize_stick(st.Gamepad.sThumbRX, 0.14f);
            float dy = -(normalize_stick(st.Gamepad.sThumbLY, 0.14f) +
                         normalize_stick(st.Gamepad.sThumbRY, 0.14f));
            if (dx > 1.0f)  dx = 1.0f;
            if (dx < -1.0f) dx = -1.0f;
            if (dy > 1.0f)  dy = 1.0f;
            if (dy < -1.0f) dy = -1.0f;

            const WORD btns = st.Gamepad.wButtons;
            if (btns & XINPUT_GAMEPAD_DPAD_LEFT)  dx = -0.75f;
            if (btns & XINPUT_GAMEPAD_DPAD_RIGHT) dx =  0.75f;
            if (btns & XINPUT_GAMEPAD_DPAD_UP)    dy = -0.75f;
            if (btns & XINPUT_GAMEPAD_DPAD_DOWN)  dy =  0.75f;

            DWORD gun = 0;
            if (st.Gamepad.bRightTrigger > 40 || (btns & XINPUT_GAMEPAD_A)) gun |= 0x01u;
            if (st.Gamepad.bLeftTrigger > 40  || (btns & XINPUT_GAMEPAD_B)) gun |= 0x02u;
            if ((btns & XINPUT_GAMEPAD_X)     || (btns & XINPUT_GAMEPAD_Y)) gun |= 0x04u;

            g_pad_dx    = dx;
            g_pad_dy    = dy;
            g_pad_btns  = gun;
            g_pad_back  = (btns & XINPUT_GAMEPAD_BACK)  ? 1 : 0;
            g_pad_start = (btns & XINPUT_GAMEPAD_START) ? 1 : 0;

            // In-framebuffer Teknux Penguin Pause / Exit overlay (L1 + R1).
            static WORD s_prev_btns = 0;
            static bool s_combo_latched = false;
            const WORD edge = static_cast<WORD>(btns & ~s_prev_btns);
            s_prev_btns = btns;

            const bool combo_now =
                ((btns & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0) &&
                ((btns & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0);
            if (combo_now && !s_combo_latched) {
                s_combo_latched = true;
                if (InterlockedCompareExchange(&g_exit_overlay_open, 1, 0) == 0) {
                    InterlockedExchange(&g_exit_selected, 1); // Default to Cancel
                    log_line("Opened in-framebuffer Teknux Pause/Exit overlay (L1+R1)");
                } else {
                    InterlockedExchange(&g_exit_overlay_open, 0);
                }
            } else if (!combo_now) {
                s_combo_latched = false;
            }

            if (InterlockedCompareExchange(&g_exit_overlay_open, 1, 1) != 0) {
                // Suppress gameplay inputs while exit overlay is visible.
                g_pad_dx    = 0.0f;
                g_pad_dy    = 0.0f;
                g_pad_btns  = 0;
                g_pad_back  = 0;
                g_pad_start = 0;

                if (st.Gamepad.sThumbLX < -18000 || (btns & XINPUT_GAMEPAD_DPAD_LEFT)) {
                    InterlockedExchange(&g_exit_selected, 0);
                } else if (st.Gamepad.sThumbLX > 18000 || (btns & XINPUT_GAMEPAD_DPAD_RIGHT)) {
                    InterlockedExchange(&g_exit_selected, 1);
                }

                if (edge & XINPUT_GAMEPAD_A) {
                    if (InterlockedCompareExchange(&g_exit_selected, 0, 0) == 0) {
                        log_line("User confirmed Exit Game from overlay");
                        TerminateProcess(GetCurrentProcess(), 0);
                    } else {
                        InterlockedExchange(&g_exit_overlay_open, 0);
                    }
                } else if (edge & XINPUT_GAMEPAD_B) {
                    InterlockedExchange(&g_exit_overlay_open, 0);
                }
            }
        }
        Sleep(8);
    }
    return 0;
}

bool read_deck_gamepad(float& out_dx, float& out_dy, DWORD& out_gun_btns,
                       bool& out_back, bool& out_start) {
    out_dx       = g_pad_dx;
    out_dy       = g_pad_dy;
    out_gun_btns = g_pad_btns;
    out_back     = (g_pad_back != 0);
    out_start    = (g_pad_start != 0);
    return true;
}

void update_coin_and_start(bool back_now, bool start_now, DWORD now) {
    if (back_now && !g_prev_back_btn) {
        // Trigger a clean 80 ms pulse (well inside the game's 20..400 ms coin window).
        g_coin_pulse_end_ms = now + 80;
        log_line("Coin pulse queued (View/Back pressed)");
    }
    g_prev_back_btn = back_now;

    if (g_freeplay_enabled && now > 4000 && (now - g_freeplay_last_ms) > 3500) {
        g_freeplay_last_ms = now;
        g_coin_pulse_end_ms = now + 80;
    }

    g_start_held = start_now;
}

// Direct hook for Global VR USB gun reader `0x0042EE60(int gun_idx, uint8_t* state)`.
// Feeds Steam Deck XInput aim + fire/grenade/flamethrower directly into P1's gun state
// and enforces valid [0..65535] calibration so aiming never divides by zero or clips off-screen.
int __cdecl hook_read_gun_usb(int gun_idx, uint8_t* state) {
    if (!state) {
        return 0;
    }

    auto get_cfg = reinterpret_cast<int(__cdecl*)(int)>(0x0043E540u);
    const int swap_guns = get_cfg ? get_cfg(0x21) : 0;
    const int p1_gun_idx = (swap_guns != 0) ? 1 : 0;

    auto* btns_out = reinterpret_cast<uint32_t*>(state + 0x00);
    auto* raw_x    = reinterpret_cast<uint32_t*>(state + 0x1EC);
    auto* raw_y    = reinterpret_cast<uint32_t*>(state + 0x1F0);
    auto* conn_out = reinterpret_cast<uint32_t*>(state + 0x310);

    // Force valid [0..65535] calibration in both USB (+0x2CC) and Joystick (+0x2EC) blocks.
    auto set_cal = [](float* cal) {
        cal[0] = 0.0f;      // min_x
        cal[1] = 65535.0f;  // max_x
        cal[2] = 65535.0f;  // span_x
        cal[3] = 1.0f;      // sign_x (+1: left=-1, right=+1)
        cal[4] = 0.0f;      // min_y
        cal[5] = 65535.0f;  // max_y
        cal[6] = 65535.0f;  // span_y
        cal[7] = 1.0f;      // sign_y (+1: up=up, down=down on Steam Deck)
    };
    set_cal(reinterpret_cast<float*>(state + 0x2CC));
    set_cal(reinterpret_cast<float*>(state + 0x2EC));
    *conn_out = 1u;

    if (gun_idx != p1_gun_idx) {
        *btns_out = 0u;
        *raw_x    = 32768u;
        *raw_y    = 32768u;
        return 1;
    }

    const DWORD now = GetTickCount();
    float dt = (g_last_tick == 0) ? 0.016f : static_cast<float>(now - g_last_tick) / 1000.0f;
    if (dt < 0.001f) dt = 0.001f;
    if (dt > 0.050f) dt = 0.050f;
    g_last_tick = now;

    DWORD gun_buttons = 0;
    float dx = 0.0f, dy = 0.0f;
    bool back_now = false, start_now = false;
    if (read_deck_gamepad(dx, dy, gun_buttons, back_now, start_now)) {
        update_coin_and_start(back_now, start_now, now);

        constexpr float kAimSpeed = 1.15f;
        g_gun_x += dx * kAimSpeed * dt;
        g_gun_y += dy * kAimSpeed * dt;
        if (g_gun_x < 0.0f) g_gun_x = 0.0f;
        if (g_gun_x > 1.0f) g_gun_x = 1.0f;
        if (g_gun_y < 0.0f) g_gun_y = 0.0f;
        if (g_gun_y > 1.0f) g_gun_y = 1.0f;
    }

    uint32_t mapped = 0u;
    if (gun_buttons & 0x01u) mapped |= 0x10u; // Trigger (R2 / A)
    if (gun_buttons & 0x02u) mapped |= 0x20u; // Grenade (L2 / B)
    if (gun_buttons & 0x04u) mapped |= 0x40u; // Flamethrower (X / Y)

    *btns_out = mapped;
    *raw_x    = static_cast<uint32_t>(g_gun_x * 65535.0f);
    *raw_y    = static_cast<uint32_t>(g_gun_y * 65535.0f);
    return 1;
}

MMRESULT WINAPI hook_joy_get_pos_ex(UINT uJoyID, LPJOYINFOEX pji) {
    if (!pji) {
        return JOYERR_PARMS;
    }
    if (uJoyID != 0) {
        // Return a centered idle P2 gun with JOYERR_NOERROR so the game never
        // triggers a hardware-unplugged error handler for P2.
        pji->dwXpos = 32768u;
        pji->dwYpos = 32768u;
        pji->dwZpos = 32768u;
        pji->dwRpos = 32768u;
        pji->dwUpos = 32768u;
        pji->dwVpos = 32768u;
        pji->dwButtons = 0u;
        pji->dwButtonNumber = 0u;
        pji->dwPOV = JOY_POVCENTERED;
        return JOYERR_NOERROR;
    }

    const DWORD now = GetTickCount();
    float dt = (g_last_tick == 0) ? 0.016f : static_cast<float>(now - g_last_tick) / 1000.0f;
    if (dt < 0.001f) dt = 0.001f;
    if (dt > 0.050f) dt = 0.050f;
    g_last_tick = now;

    DWORD gun_buttons = 0;
    float dx = 0.0f, dy = 0.0f;
    bool back_now = false, start_now = false;
    if (read_deck_gamepad(dx, dy, gun_buttons, back_now, start_now)) {
        update_coin_and_start(back_now, start_now, now);

        constexpr float kAimSpeed = 1.15f;
        g_gun_x += dx * kAimSpeed * dt;
        g_gun_y += dy * kAimSpeed * dt;
        if (g_gun_x < 0.0f) g_gun_x = 0.0f;
        if (g_gun_x > 1.0f) g_gun_x = 1.0f;
        if (g_gun_y < 0.0f) g_gun_y = 0.0f;
        if (g_gun_y > 1.0f) g_gun_y = 1.0f;
    }

    pji->dwXpos   = static_cast<DWORD>(g_gun_x * 65535.0f);
    pji->dwYpos   = static_cast<DWORD>(g_gun_y * 65535.0f);
    pji->dwZpos   = 32768u;
    pji->dwRpos   = 32768u;
    pji->dwUpos   = 32768u;
    pji->dwVpos   = 32768u;
    pji->dwButtons = gun_buttons;
    pji->dwButtonNumber = (gun_buttons ? 1u : 0u);
    pji->dwPOV    = JOY_POVCENTERED;
    return JOYERR_NOERROR;
}

SHORT WINAPI hook_get_async_key_state(int vKey) {
    // Throttle the game's background cabinet-key polling thread (0x0042F430)
    // which otherwise spins at 100% CPU without Sleep().
    if (g_main_tid != 0 && GetCurrentThreadId() != g_main_tid) {
        Sleep(2);
    }

    const DWORD now = GetTickCount();

    float dx = 0.0f, dy = 0.0f;
    DWORD gun_btns = 0;
    bool back_now = false, start_now = false;
    if (read_deck_gamepad(dx, dy, gun_btns, back_now, start_now)) {
        update_coin_and_start(back_now, start_now, now);
    }

    // Coin 1 key: VK_LCONTROL (0xA2) / VK_NUMPAD0 (0x60).
    // NOTE: '5' (0x35) is the Operator Test Menu switch at 0x0085EE20 — never pulse it for coins!
    if ((vKey == VK_LCONTROL || vKey == VK_NUMPAD0) && now < g_coin_pulse_end_ms) {
        return static_cast<SHORT>(0x8001);
    }

    // P1 Start key: '1' (0x31, Table 0 at 0x0085EE10) and VK_NUMPAD1 (0x61, Table 1 at 0x0085EE68)
    if ((vKey == '1' || vKey == VK_NUMPAD1) && g_start_held) {
        return static_cast<SHORT>(0x8001);
    }

    // Return 0 directly without calling Wine's win32u NtUserGetAsyncKeyState
    // (which deadlocks under concurrent polling from 0x0042F430 + display()).
    return 0;
}

void WINAPI hook_gl_viewport(int x, int y, int width, int height) {
    if (!g_real_gl_viewport) {
        return;
    }
    const int screen_w = GetSystemMetrics(SM_CXSCREEN);
    const int screen_h = GetSystemMetrics(SM_CYSCREEN);
    const int disp_w = (screen_w > 0) ? screen_w : 1280;
    const int disp_h = (screen_h > 0) ? screen_h : 800;

    // Fit 4:3 (800x600) cleanly inside the display with centered black pillarboxes.
    int target_w = (disp_h * 4) / 3;
    int target_h = disp_h;
    if (target_w > disp_w) {
        target_w = disp_w;
        target_h = (disp_w * 3) / 4;
    }
    const int off_x = (disp_w - target_w) / 2;
    const int off_y = (disp_h - target_h) / 2;

    if (width <= 800 && height <= 600 && width > 0 && height > 0) {
        const int sx = off_x + (x * target_w) / 800;
        const int sy = off_y + (y * target_h) / 600;
        const int sw = (width * target_w) / 800;
        const int sh = (height * target_h) / 600;
        g_real_gl_viewport(sx, sy, sw, sh);
        return;
    }
    g_real_gl_viewport(off_x, off_y, target_w, target_h);
}

void WINAPI hook_glut_init_with_exit(int* /*argcp*/, char** /*argv*/, void(__cdecl* exitfunc)(int)) {
    // `aliens dehasped.exe` can pass an uninitialized/corrupt argv pointer to
    // legacy glut32.dll when launched from a path containing spaces. Supply a
    // clean, null-terminated argv so __glutInitWithExit never crashes in strdup.
    static char s_prog[] = "aliens.exe";
    static char* s_argv[] = { s_prog, nullptr };
    static int s_argc = 1;
    g_saved_exit_func = exitfunc;
    log_line("Sanitized __glutInitWithExit(argc=1, argv=['aliens.exe'])");
    if (g_real_glut_init_with_exit) {
        g_real_glut_init_with_exit(&s_argc, s_argv, exitfunc);
    }
}

void WINAPI hook_glut_game_mode_string(const char* /*str*/) {
    // Suppress legacy XF86VidMode resolution switching on SteamOS/Wine.
}

int WINAPI hook_glut_enter_game_mode(void) {
    // Legacy glutEnterGameMode triggers a crash in Wine's winex11.drv xvidmode
    // (`xf86vm_free_modes` assertion). Create a clean fullscreen-sized GLUT window
    // without mutating GWL_STYLE after GLX/WGL context creation.
    const int sw = GetSystemMetrics(SM_CXSCREEN);
    const int sh = GetSystemMetrics(SM_CYSCREEN);
    const int w = (sw > 0) ? sw : 1280;
    const int h = (sh > 0) ? sh : 800;

    if (g_real_glut_init_window_pos) {
        g_real_glut_init_window_pos(0, 0);
    }
    if (g_real_glut_init_window_size) {
        g_real_glut_init_window_size(w, h);
    }

    int win = 0;
    if (g_real_glut_create_window_exit) {
        win = g_real_glut_create_window_exit("Aliens: Extermination", g_saved_exit_func);
    }

    HWND hwnd = FindWindowA(nullptr, "Aliens: Extermination");
    g_game_hwnd = hwnd;
    if (hwnd) {
        LONG_PTR style = GetWindowLongPtrA(hwnd, GWL_STYLE);
        style &= ~(WS_CAPTION | WS_THICKFRAME | WS_BORDER | WS_DLGFRAME |
                   WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU);
        style |= WS_POPUP | WS_VISIBLE;
        SetWindowLongPtrA(hwnd, GWL_STYLE, style);

        LONG_PTR ex_style = GetWindowLongPtrA(hwnd, GWL_EXSTYLE);
        ex_style &= ~(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE);
        SetWindowLongPtrA(hwnd, GWL_EXSTYLE, ex_style);

        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, w, h, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
        BringWindowToTop(hwnd);
        SetForegroundWindow(hwnd);
        pump_win32_messages();
    }
    log_line("Replaced glutEnterGameMode with borderless fullscreen GLUT window");
    return win;
}

static uint32_t g_bezel_tex = 0;
static bool     g_bezel_load_tried = false;

void load_aliens_bezel_if_needed(HMODULE ogl) {
    if (g_bezel_load_tried || !ogl) {
        return;
    }
    g_bezel_load_tried = true;

    FILE* f = std::fopen("bezel.bmp", "rb");
    if (!f) {
        return;
    }
    uint8_t hdr[54];
    if (std::fread(hdr, 1, 54, f) != 54 || hdr[0] != 'B' || hdr[1] != 'M') {
        std::fclose(f);
        return;
    }
    const uint32_t data_off = static_cast<uint32_t>(hdr[10]) |
                              (static_cast<uint32_t>(hdr[11]) << 8) |
                              (static_cast<uint32_t>(hdr[12]) << 16) |
                              (static_cast<uint32_t>(hdr[13]) << 24);
    const int32_t bmp_w = static_cast<int32_t>(
        static_cast<uint32_t>(hdr[18]) | (static_cast<uint32_t>(hdr[19]) << 8) |
        (static_cast<uint32_t>(hdr[20]) << 16) | (static_cast<uint32_t>(hdr[21]) << 24));
    const int32_t bmp_h = static_cast<int32_t>(
        static_cast<uint32_t>(hdr[22]) | (static_cast<uint32_t>(hdr[23]) << 8) |
        (static_cast<uint32_t>(hdr[24]) << 16) | (static_cast<uint32_t>(hdr[25]) << 24));
    const uint16_t bpp = static_cast<uint16_t>(hdr[28] | (hdr[29] << 8));
    if (bpp != 24 || bmp_w <= 0 || bmp_h <= 0 || bmp_w > 2048 || bmp_h > 2048) {
        std::fclose(f);
        return;
    }

    const size_t row_stride = static_cast<size_t>(((bmp_w * 3) + 3) & ~3);
    const size_t img_bytes = row_stride * static_cast<size_t>(bmp_h);
    auto* raw = static_cast<uint8_t*>(std::malloc(img_bytes));
    auto* rgb = static_cast<uint8_t*>(std::malloc(static_cast<size_t>(bmp_w) * static_cast<size_t>(bmp_h) * 3u));
    if (!raw || !rgb) {
        std::free(raw);
        std::free(rgb);
        std::fclose(f);
        return;
    }
    std::fseek(f, static_cast<long>(data_off), SEEK_SET);
    if (std::fread(raw, 1, img_bytes, f) != img_bytes) {
        std::free(raw);
        std::free(rgb);
        std::fclose(f);
        return;
    }
    std::fclose(f);

    for (int y = 0; y < bmp_h; ++y) {
        const uint8_t* src = raw + static_cast<size_t>(y) * row_stride;
        uint8_t* dst = rgb + static_cast<size_t>(y) * static_cast<size_t>(bmp_w) * 3u;
        for (int x = 0; x < bmp_w; ++x) {
            dst[x * 3 + 0] = src[x * 3 + 2];
            dst[x * 3 + 1] = src[x * 3 + 1];
            dst[x * 3 + 2] = src[x * 3 + 0];
        }
    }
    std::free(raw);

    using GlGenTexturesFn   = void(WINAPI*)(int, uint32_t*);
    using GlBindTextureFn   = void(WINAPI*)(uint32_t, uint32_t);
    using GlTexParameteriFn = void(WINAPI*)(uint32_t, uint32_t, int);
    using GlPixelStoreiFn   = void(WINAPI*)(uint32_t, int);
    using GlTexImage2DFn    = void(WINAPI*)(uint32_t, int, int, int, int, int, uint32_t, uint32_t, const void*);
    auto pGenTex    = reinterpret_cast<GlGenTexturesFn>(GetProcAddress(ogl, "glGenTextures"));
    auto pBindTex   = reinterpret_cast<GlBindTextureFn>(GetProcAddress(ogl, "glBindTexture"));
    auto pTexParam  = reinterpret_cast<GlTexParameteriFn>(GetProcAddress(ogl, "glTexParameteri"));
    auto pPixStore  = reinterpret_cast<GlPixelStoreiFn>(GetProcAddress(ogl, "glPixelStorei"));
    auto pTexImage  = reinterpret_cast<GlTexImage2DFn>(GetProcAddress(ogl, "glTexImage2D"));
    if (pGenTex && pBindTex && pTexParam && pTexImage) {
        pGenTex(1, &g_bezel_tex);
        pBindTex(0x0DE1u /*GL_TEXTURE_2D*/, g_bezel_tex);
        if (pPixStore) pPixStore(0x0CF5u /*GL_UNPACK_ALIGNMENT*/, 1);
        pTexParam(0x0DE1u, 0x2801u /*GL_TEXTURE_MIN_FILTER*/, 0x2601 /*GL_LINEAR*/);
        pTexParam(0x0DE1u, 0x2800u /*GL_TEXTURE_MAG_FILTER*/, 0x2601 /*GL_LINEAR*/);
        pTexParam(0x0DE1u, 0x2802u /*GL_TEXTURE_WRAP_S*/, 0x812F /*GL_CLAMP_TO_EDGE*/);
        pTexParam(0x0DE1u, 0x2803u /*GL_TEXTURE_WRAP_T*/, 0x812F /*GL_CLAMP_TO_EDGE*/);
        pTexImage(0x0DE1u, 0, 0x1907 /*GL_RGB*/, bmp_w, bmp_h, 0,
                  0x1907u /*GL_RGB*/, 0x1401u /*GL_UNSIGNED_BYTE*/, rgb);
        log_line("Loaded custom 4:3 arcade bezel texture (bezel.bmp)");
    }
    std::free(rgb);
}

void draw_pillarbox_bezel() {
    HMODULE ogl = GetModuleHandleA("opengl32.dll");
    if (!ogl || !g_real_gl_viewport) {
        return;
    }
    const int sw = GetSystemMetrics(SM_CXSCREEN);
    const int sh = GetSystemMetrics(SM_CYSCREEN);
    const int disp_w = (sw > 0) ? sw : 1280;
    const int disp_h = (sh > 0) ? sh : 800;
    int target_w = (disp_h * 4) / 3;
    if (target_w > disp_w) target_w = disp_w;
    const int off_x = (disp_w - target_w) / 2;
    const bool overlay_open = (InterlockedCompareExchange(&g_exit_overlay_open, 1, 1) != 0);
    if (off_x <= 0 && !overlay_open) {
        return;
    }

    load_aliens_bezel_if_needed(ogl);

    using GlPushAttribFn  = void(WINAPI*)(uint32_t);
    using GlPopAttribFn   = void(WINAPI*)(void);
    using GlGetIntegervFn = void(WINAPI*)(uint32_t, int*);
    using GlMatrixModeFn  = void(WINAPI*)(uint32_t);
    using GlPushMatrixFn  = void(WINAPI*)(void);
    using GlPopMatrixFn   = void(WINAPI*)(void);
    using GlLoadIdentFn   = void(WINAPI*)(void);
    using GlEnableFn      = void(WINAPI*)(uint32_t);
    using GlDisableFn     = void(WINAPI*)(uint32_t);
    using GlScissorFn     = void(WINAPI*)(int, int, int, int);
    using GlClearColorFn  = void(WINAPI*)(float, float, float, float);
    using GlClearFn       = void(WINAPI*)(uint32_t);
    using GlBindTextureFn = void(WINAPI*)(uint32_t, uint32_t);
    using GlTexEnviFn     = void(WINAPI*)(uint32_t, uint32_t, int);
    using GlColor4fFn     = void(WINAPI*)(float, float, float, float);
    using GlBeginFn       = void(WINAPI*)(uint32_t);
    using GlEndFn         = void(WINAPI*)(void);
    using GlTexCoord2fFn  = void(WINAPI*)(float, float);
    using GlVertex2fFn    = void(WINAPI*)(float, float);
    using WglGetProcFn    = void*(WINAPI*)(const char*);
    using GlUseProgramFn  = void(WINAPI*)(uint32_t);
    using GlActiveTexFn   = void(WINAPI*)(uint32_t);

    auto pPushAttrib = reinterpret_cast<GlPushAttribFn>(GetProcAddress(ogl, "glPushAttrib"));
    auto pPopAttrib  = reinterpret_cast<GlPopAttribFn>(GetProcAddress(ogl, "glPopAttrib"));
    auto pGetInt     = reinterpret_cast<GlGetIntegervFn>(GetProcAddress(ogl, "glGetIntegerv"));
    auto pMatMode    = reinterpret_cast<GlMatrixModeFn>(GetProcAddress(ogl, "glMatrixMode"));
    auto pPushMat    = reinterpret_cast<GlPushMatrixFn>(GetProcAddress(ogl, "glPushMatrix"));
    auto pPopMat     = reinterpret_cast<GlPopMatrixFn>(GetProcAddress(ogl, "glPopMatrix"));
    auto pLoadId     = reinterpret_cast<GlLoadIdentFn>(GetProcAddress(ogl, "glLoadIdentity"));
    auto pEnable     = reinterpret_cast<GlEnableFn>(GetProcAddress(ogl, "glEnable"));
    auto pDisable    = reinterpret_cast<GlDisableFn>(GetProcAddress(ogl, "glDisable"));
    auto pScissor    = reinterpret_cast<GlScissorFn>(GetProcAddress(ogl, "glScissor"));
    auto pClearColor = reinterpret_cast<GlClearColorFn>(GetProcAddress(ogl, "glClearColor"));
    auto pClear      = reinterpret_cast<GlClearFn>(GetProcAddress(ogl, "glClear"));
    auto pBindTex    = reinterpret_cast<GlBindTextureFn>(GetProcAddress(ogl, "glBindTexture"));
    auto pTexEnvi    = reinterpret_cast<GlTexEnviFn>(GetProcAddress(ogl, "glTexEnvi"));
    auto pColor4f    = reinterpret_cast<GlColor4fFn>(GetProcAddress(ogl, "glColor4f"));
    auto pBegin      = reinterpret_cast<GlBeginFn>(GetProcAddress(ogl, "glBegin"));
    auto pEnd        = reinterpret_cast<GlEndFn>(GetProcAddress(ogl, "glEnd"));
    auto pTexCoord   = reinterpret_cast<GlTexCoord2fFn>(GetProcAddress(ogl, "glTexCoord2f"));
    auto pVertex     = reinterpret_cast<GlVertex2fFn>(GetProcAddress(ogl, "glVertex2f"));
    auto pWglGetProc = reinterpret_cast<WglGetProcFn>(GetProcAddress(ogl, "wglGetProcAddress"));

    if (!pPushAttrib || !pPopAttrib || !pGetInt || !pMatMode || !pPushMat || !pPopMat ||
        !pLoadId || !pEnable || !pDisable || !pBindTex || !pBegin || !pEnd || !pTexCoord || !pVertex) {
        return;
    }

    if (g_bezel_tex == 0 && !overlay_open) {
        if (pScissor && pClearColor && pClear) {
            pEnable(0x0C11u /*GL_SCISSOR_TEST*/);
            pClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            pScissor(0, 0, off_x, disp_h);
            pClear(0x00004000u);
            pScissor(off_x + target_w, 0, disp_w - (off_x + target_w), disp_h);
            pClear(0x00004000u);
            pDisable(0x0C11u);
        }
        return;
    }

    static GlUseProgramFn s_use_program = nullptr;
    static GlActiveTexFn  s_active_tex  = nullptr;
    static bool s_ext_checked = false;
    if (!s_ext_checked && pWglGetProc) {
        s_ext_checked = true;
        s_use_program = reinterpret_cast<GlUseProgramFn>(pWglGetProc("glUseProgram"));
        s_active_tex  = reinterpret_cast<GlActiveTexFn>(pWglGetProc("glActiveTexture"));
    }

    pPushAttrib(0x000FFFFFu /*GL_ALL_ATTRIB_BITS*/);
    int prev_vp[4] = {0, 0, disp_w, disp_h};
    int prev_mm = 0x1700;
    int prev_prog = 0;
    int prev_tex = 0;
    pGetInt(0x0BA2u /*GL_VIEWPORT*/, prev_vp);
    pGetInt(0x0BA0u /*GL_MATRIX_MODE*/, &prev_mm);
    if (s_use_program) {
        pGetInt(0x8B8Du /*GL_CURRENT_PROGRAM*/, &prev_prog);
        if (prev_prog != 0) s_use_program(0);
    }
    if (s_active_tex) {
        s_active_tex(0x84C0u /*GL_TEXTURE0*/);
    }
    pGetInt(0x8069u /*GL_TEXTURE_BINDING_2D*/, &prev_tex);

    pMatMode(0x1701u /*GL_PROJECTION*/);
    pPushMat();
    pLoadId();
    pMatMode(0x1700u /*GL_MODELVIEW*/);
    pPushMat();
    pLoadId();
    pMatMode(0x1702u /*GL_TEXTURE*/);
    pPushMat();
    pLoadId();

    pDisable(0x0B71u /*GL_DEPTH_TEST*/);
    pDisable(0x0BE2u /*GL_BLEND*/);
    pDisable(0x0C11u /*GL_SCISSOR_TEST*/);
    pDisable(0x0BC0u /*GL_ALPHA_TEST*/);
    pDisable(0x0B50u /*GL_LIGHTING*/);
    pDisable(0x0B44u /*GL_CULL_FACE*/);
    pDisable(0x0B60u /*GL_FOG*/);
    pEnable(0x0DE1u  /*GL_TEXTURE_2D*/);

    if (g_bezel_tex != 0 && off_x > 0) {
        pBindTex(0x0DE1u, g_bezel_tex);
        if (pTexEnvi) pTexEnvi(0x2300u /*GL_TEXTURE_ENV*/, 0x2200u /*GL_TEXTURE_ENV_MODE*/, 0x1E01 /*GL_REPLACE*/);
        if (pColor4f) pColor4f(1.0f, 1.0f, 1.0f, 1.0f);

        // Left bezel strip (u = 0.0 .. 0.5)
        g_real_gl_viewport(0, 0, off_x, disp_h);
        pBegin(0x0007u /*GL_QUADS*/);
        pTexCoord(0.0f, 0.0f); pVertex(-1.0f, -1.0f);
        pTexCoord(0.5f, 0.0f); pVertex( 1.0f, -1.0f);
        pTexCoord(0.5f, 1.0f); pVertex( 1.0f,  1.0f);
        pTexCoord(0.0f, 1.0f); pVertex(-1.0f,  1.0f);
        pEnd();

        // Right bezel strip (u = 0.5 .. 1.0)
        const int right_w = disp_w - (off_x + target_w);
        if (right_w > 0) {
            g_real_gl_viewport(off_x + target_w, 0, right_w, disp_h);
            pBegin(0x0007u /*GL_QUADS*/);
            pTexCoord(0.5f, 0.0f); pVertex(-1.0f, -1.0f);
            pTexCoord(1.0f, 0.0f); pVertex( 1.0f, -1.0f);
            pTexCoord(1.0f, 1.0f); pVertex( 1.0f,  1.0f);
            pTexCoord(0.5f, 1.0f); pVertex(-1.0f,  1.0f);
            pEnd();
        }
    }

    // Draw Teknux Penguin in-framebuffer Pause / Exit overlay when L1 + R1 is active.
    if (overlay_open && pColor4f) {
        using GlBlendFuncFn = void(WINAPI*)(uint32_t, uint32_t);
        auto pBlendFunc = reinterpret_cast<GlBlendFuncFn>(GetProcAddress(ogl, "glBlendFunc"));

        const float W = static_cast<float>(disp_w);
        const float H = static_cast<float>(disp_h);
        const float sx = W / 1280.0f;
        const float sy = H / 800.0f;
        const float sc = (sx < sy) ? sx : sy;

        g_real_gl_viewport(0, 0, disp_w, disp_h);
        pDisable(0x0DE1u /*GL_TEXTURE_2D*/);
        pEnable(0x0BE2u  /*GL_BLEND*/);
        if (pBlendFunc) {
            pBlendFunc(0x0302u /*GL_SRC_ALPHA*/, 0x0303u /*GL_ONE_MINUS_SRC_ALPHA*/);
        }

        auto draw_rect = [&](float px, float py, float pw, float ph, float r, float g, float b, float a) {
            const float x0 = (px / W) * 2.0f - 1.0f;
            const float x1 = ((px + pw) / W) * 2.0f - 1.0f;
            const float y0 = 1.0f - (py / H) * 2.0f;
            const float y1 = 1.0f - ((py + ph) / H) * 2.0f;
            pColor4f(r, g, b, a);
            pBegin(0x0007u);
            pVertex(x0, y0); pVertex(x1, y0);
            pVertex(x1, y1); pVertex(x0, y1);
            pEnd();
        };

        auto draw_text = [&](const char* str, float ox, float oy, float scale_px, float r, float g, float b) {
            const size_t len = std::strlen(str);
            const float ps = scale_px * sc;
            pColor4f(r, g, b, 1.0f);
            pBegin(0x0007u);
            for (size_t i = 0; i < len; ++i) {
                uint8_t rows[7];
                teknux_glyph_rows(str[i], rows);
                for (int ry = 0; ry < 7; ++ry) {
                    for (int rx = 0; rx < 5; ++rx) {
                        if (rows[ry] & (1u << (4 - rx))) {
                            const float px = ox + (static_cast<float>(i) * 6.0f + static_cast<float>(rx)) * ps;
                            const float py = oy + static_cast<float>(ry) * ps;
                            const float x0 = (px / W) * 2.0f - 1.0f;
                            const float x1 = ((px + ps) / W) * 2.0f - 1.0f;
                            const float y0 = 1.0f - (py / H) * 2.0f;
                            const float y1 = 1.0f - ((py + ps) / H) * 2.0f;
                            pVertex(x0, y0); pVertex(x1, y0);
                            pVertex(x1, y1); pVertex(x0, y1);
                        }
                    }
                }
            }
            pEnd();
        };

        auto draw_text_centered = [&](const char* str, float cy, float scale_px, float r, float g, float b) {
            const float ps = scale_px * sc;
            const float tw = static_cast<float>(std::strlen(str)) * 6.0f * ps - ps;
            draw_text(str, (W - tw) * 0.5f, cy, scale_px, r, g, b);
        };

        auto draw_text_in_box = [&](const char* str, float bx, float by, float bw, float bh,
                                    float scale_px, float r, float g, float b) {
            const float ps = scale_px * sc;
            const float tw = static_cast<float>(std::strlen(str)) * 6.0f * ps - ps;
            const float th = 7.0f * ps;
            draw_text(str, bx + (bw - tw) * 0.5f, by + (bh - th) * 0.5f, scale_px, r, g, b);
        };

        draw_rect(0.0f, 0.0f, W, H, 0.0f, 0.0f, 0.0f, 0.60f);

        const float cw = 520.0f * sc;
        const float ch = 240.0f * sc;
        const float cx = (W - cw) * 0.5f;
        const float cy = (H - ch) * 0.5f;

        draw_rect(cx - 2.0f * sc, cy - 2.0f * sc, cw + 4.0f * sc, ch + 4.0f * sc, 0.165f, 0.212f, 0.282f, 1.0f);
        draw_rect(cx, cy, cw, ch, 0.082f, 0.110f, 0.149f, 0.98f);
        draw_rect(cx, cy, cw, 5.0f * sc, 0.878f, 0.102f, 0.133f, 1.0f);
        draw_rect(cx, cy + ch - 4.0f * sc, cw, 4.0f * sc, 0.106f, 0.631f, 0.886f, 1.0f);

        draw_text_centered("TEKNUX PENGUIN", cy + 28.0f * sc, 3.2f, 0.949f, 0.965f, 0.980f);
        draw_text_centered("EXIT ALIENS?", cy + 74.0f * sc, 2.2f, 0.647f, 0.710f, 0.788f);

        const float btn_w = 210.0f * sc;
        const float btn_h = 54.0f * sc;
        const float gap   = 24.0f * sc;
        const float bx0   = cx + (cw - (btn_w * 2.0f + gap)) * 0.5f;
        const float bx1   = bx0 + btn_w + gap;
        const float by    = cy + 122.0f * sc;
        const LONG sel    = InterlockedCompareExchange(&g_exit_selected, 0, 0);

        if (sel == 0) {
            draw_rect(bx0 - 3.0f * sc, by - 3.0f * sc, btn_w + 6.0f * sc, btn_h + 6.0f * sc, 0.95f, 0.97f, 1.0f, 1.0f);
            draw_rect(bx0, by, btn_w, btn_h, 0.96f, 0.18f, 0.21f, 1.0f);
        } else {
            draw_rect(bx0, by, btn_w, btn_h, 0.65f, 0.10f, 0.13f, 1.0f);
        }
        if (sel == 1) {
            draw_rect(bx1 - 3.0f * sc, by - 3.0f * sc, btn_w + 6.0f * sc, btn_h + 6.0f * sc, 0.95f, 0.97f, 1.0f, 1.0f);
            draw_rect(bx1, by, btn_w, btn_h, 0.16f, 0.72f, 0.98f, 1.0f);
        } else {
            draw_rect(bx1, by, btn_w, btn_h, 0.10f, 0.45f, 0.65f, 1.0f);
        }

        draw_text_in_box("EXIT GAME", bx0, by, btn_w, btn_h, 2.2f, 0.98f, 0.99f, 1.0f);
        draw_text_in_box("CANCEL",    bx1, by, btn_w, btn_h, 2.2f, 0.98f, 0.99f, 1.0f);
        draw_text_centered("A: CONFIRM   B: BACK", cy + 198.0f * sc, 1.7f, 0.56f, 0.63f, 0.72f);

        pDisable(0x0BE2u /*GL_BLEND*/);
        pEnable(0x0DE1u  /*GL_TEXTURE_2D*/);
    }

    pBindTex(0x0DE1u, static_cast<uint32_t>(prev_tex));
    if (s_use_program && prev_prog != 0) {
        s_use_program(static_cast<uint32_t>(prev_prog));
    }
    pMatMode(0x1702u);
    pPopMat();
    pMatMode(0x1700u);
    pPopMat();
    pMatMode(0x1701u);
    pPopMat();
    pMatMode(static_cast<uint32_t>(prev_mm));
    g_real_gl_viewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
    pPopAttrib();
}

void __cdecl hook_end_frame_swap(void) {
    draw_pillarbox_bezel();
    using GlutSwapBuffersFn = void(WINAPI*)(void);
    static GlutSwapBuffersFn s_swap = nullptr;
    if (!s_swap) {
        HMODULE glut = GetModuleHandleA("glut32.dll");
        if (glut) {
            s_swap = reinterpret_cast<GlutSwapBuffersFn>(GetProcAddress(glut, "glutSwapBuffers"));
        }
    }
    if (s_swap) {
        s_swap();
    }
}

void __cdecl wrapped_display_cb(void) {
    if (g_game_display_cb) {
        g_game_display_cb();
    }
}

void WINAPI hook_glut_display_func(void(__cdecl* cb)(void)) {
    g_game_display_cb = cb;
    log_line("Wrapped glutDisplayFunc callback");
    if (g_real_glut_display_func) {
        g_real_glut_display_func(&wrapped_display_cb);
    }
}

void WINAPI hook_glut_main_loop(void) {
    g_main_tid = GetCurrentThreadId();
    log_line("Running direct 60 FPS display() loop + reshape");
    ShowCursor(FALSE);
    const int sw = GetSystemMetrics(SM_CXSCREEN);
    const int sh = GetSystemMetrics(SM_CYSCREEN);
    const int w = (sw > 0) ? sw : 1280;
    const int h = (sh > 0) ? sh : 800;
    reinterpret_cast<void(__cdecl*)(int, int)>(0x0042E9C0u)(w, h);

    for (;;) {
        // Pump Win32 messages every frame so Wine's winex11.drv processes
        // WM_SHOWWINDOW / WM_ACTIVATE / ConfigureNotify cleanly in SteamOS Gaming Mode.
        pump_win32_messages();

        // Accelerate modeId == 1 asset preloading (0x00411320 loads 1 texture/mesh
        // per call, which otherwise takes ~20s behind 60/90Hz VSync SwapBuffers).
        const uint32_t pre_mode = *reinterpret_cast<const volatile uint32_t*>(0x0087C960u);
        if (pre_mode == 1 &&
            *reinterpret_cast<const volatile int*>(0x0596C1BCu) != 0 &&
            *reinterpret_cast<const volatile int*>(0x0596C1B4u) != 0 &&
            *reinterpret_cast<const volatile int*>(0x0596C1A0u) != 0) {
            auto preload_step = reinterpret_cast<void(__cdecl*)(void)>(0x00411320u);
            for (int b = 0; b < 32 && *reinterpret_cast<const volatile int*>(0x0596C1A0u) != 0; ++b) {
                preload_step();
            }
        }

        if (g_game_display_cb) {
            wrapped_display_cb();
        }
        // Run boot asset loading (modeId == 1) at full speed; cap normal gameplay at ~60 FPS.
        const uint32_t cur_mode = *reinterpret_cast<const volatile uint32_t*>(0x0087C960u);
        Sleep(cur_mode == 1 ? 0 : 16);
    }
}

int WINAPI hook_message_box_a(HWND /*hwnd*/, LPCSTR text, LPCSTR caption, UINT /*type*/) {
    char buf[512];
    std::snprintf(buf, sizeof(buf), "HIDDEN MESSAGEBOX [%s]: %s",
        caption ? caption : "", text ? text : "");
    log_line(buf);
    return IDOK;
}

bool patch_iat_slot(uintptr_t slot_addr, void* replacement, void** out_original);

void install_late_input_iat_hooks() {
    // Wine resolves winmm.dll imports AFTER hid.dll's DllMain runs, which
    // overwrites early IAT patches to joyGetPosEx / GetAsyncKeyState.
    // Applying them inside hook_zio_powerup() guarantees all DLL imports are
    // fully resolved and our hooks stay permanently active.
    if (patch_iat_slot(kIatJoyGetPosEx,
                       reinterpret_cast<void*>(&hook_joy_get_pos_ex),
                       reinterpret_cast<void**>(&g_real_joy_get_pos_ex))) {
        log_line("Late-hooked joyGetPosEx IAT (after winmm.dll resolution)");
    }
    if (patch_iat_slot(kIatGetAsyncKeyState,
                       reinterpret_cast<void*>(&hook_get_async_key_state),
                       reinterpret_cast<void**>(&g_real_get_async_key_state))) {
        log_line("Late-hooked GetAsyncKeyState IAT (after user32.dll resolution)");
    }
    if (patch_iat_slot(kIatGlViewport,
                       reinterpret_cast<void*>(&hook_gl_viewport),
                       reinterpret_cast<void**>(&g_real_gl_viewport))) {
        log_line("Late-hooked glViewport IAT for centered 4:3 pillarbox scaling");
    }
}

void __cdecl hook_zio_powerup(void) {
    log_line("hook_zio_powerup() enter");
    install_late_input_iat_hooks();
    *reinterpret_cast<volatile uint32_t*>(0x0527AE88u) = 0;
    *reinterpret_cast<volatile uint32_t*>(0x0527AE8Cu) = 1; // Report Global VR I/O board OK on boot screen
    *reinterpret_cast<volatile uint16_t*>(0x0527AEA0u) = 0xAAAAu;
    *reinterpret_cast<volatile uint16_t*>(0x0527AEA2u) = 0xAAAAu;
    *reinterpret_cast<volatile uint8_t*>(0x0527AEA4u)  = 0;
    *reinterpret_cast<volatile uint8_t*>(0x0527AEA5u)  = 0;
    *reinterpret_cast<volatile uint8_t*>(0x0527AEA6u)  = 0;
    *reinterpret_cast<volatile uint8_t*>(0x0527AEA7u)  = 0;
    *reinterpret_cast<volatile uint16_t*>(0x0527AF20u) = 0x5555u;
    *reinterpret_cast<volatile uint16_t*>(0x0527AF22u) = 0x5555u;
    *reinterpret_cast<volatile uint8_t*>(0x0527AF24u)  = 0xFFu;
    *reinterpret_cast<volatile uint8_t*>(0x0527AF25u)  = 0xFFu;
    *reinterpret_cast<volatile uint32_t*>(0x0527AF10u) = 0;
    *reinterpret_cast<volatile uint32_t*>(0x0527AF14u) = 0;
    *reinterpret_cast<volatile uint32_t*>(0x0527AF18u) = 0;
    *reinterpret_cast<volatile uint32_t*>(0x0527AF1Cu) = 0;

    // Start the game's cabinet key/coin polling thread (0x0042F430).
    DWORD* tid_out = reinterpret_cast<DWORD*>(0x05279FE4u);
    HANDLE h = CreateThread(nullptr, 0,
        reinterpret_cast<LPTHREAD_START_ROUTINE>(0x0042F430u),
        nullptr, 0, tid_out);
    *reinterpret_cast<volatile HANDLE*>(0x05279FE0u) = h;
    log_line("hook_zio_powerup() done -> returning to init_game");
}

void __cdecl hook_debug_checkpoint(const char* msg) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "CHECKPOINT: %s", msg ? msg : "(null)");
    log_line(buf);
}

bool patch_jmp5(uintptr_t addr, void* dst) {
    DWORD old_prot = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(addr), 8, PAGE_EXECUTE_READWRITE, &old_prot)) {
        return false;
    }
    auto* p = reinterpret_cast<uint8_t*>(addr);
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(dst) - (addr + 5));
    p[0] = 0xE9;
    std::memcpy(p + 1, &rel, sizeof(rel));
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return true;
}

bool patch_iat_slot(uintptr_t slot_addr, void* replacement, void** out_original) {
    auto** slot = reinterpret_cast<void**>(slot_addr);
    if (*slot == replacement) {
        return true; // Already hooked — never overwrite out_original with replacement!
    }
    DWORD old_prot = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_prot)) {
        return false;
    }
    if (out_original) {
        *out_original = *slot;
    }
    *slot = replacement;
    VirtualProtect(slot, sizeof(void*), old_prot, &old_prot);
    return true;
}

void install_aliens_patches() {
    // Verify we are inside `aliens dehasped.exe` by checking the call at 0x00454026.
    const auto* check_call = reinterpret_cast<const uint8_t*>(0x00454026u);
    if (IsBadReadPtr(check_call, 5) || check_call[0] != 0xE8) {
        return;
    }

    const char* env_fp = std::getenv("TEKNUX_FREEPLAY");
    g_freeplay_enabled = (env_fp && std::strcmp(env_fp, "1") == 0);

    // 1. Restore the 192-byte HASP response stub + "ALIENS1.0CTRYUS CAB1" in memory.
    DWORD old_prot = 0;
    if (VirtualProtect(reinterpret_cast<void*>(kHaspStubAddr),
                       sizeof(kHaspStubPayload),
                       PAGE_EXECUTE_READWRITE,
                       &old_prot)) {
        std::memcpy(reinterpret_cast<void*>(kHaspStubAddr),
                    kHaspStubPayload,
                    sizeof(kHaspStubPayload));
        FlushInstructionCache(GetCurrentProcess(),
                              reinterpret_cast<void*>(kHaspStubAddr),
                              sizeof(kHaspStubPayload));
        log_line("Restored in-memory HASP stub at 0x00456DB6 (ALIENS1.0CTRYUS CAB1)");
    } else {
        log_line("WARNING: VirtualProtect failed for HASP stub at 0x00456DB6");
    }

    // 1b. Force the display-loop HASP gate (0x0042E560) to always return 1 so
    // the main game state machine never stalls on a black/dongle-error screen.
    DWORD gate_prot = 0;
    if (VirtualProtect(reinterpret_cast<void*>(0x0042E560u), 8, PAGE_EXECUTE_READWRITE, &gate_prot)) {
        static constexpr uint8_t kRetOne[6] = { 0xB8, 0x01, 0x00, 0x00, 0x00, 0xC3 };
        std::memcpy(reinterpret_cast<void*>(0x0042E560u), kRetOne, sizeof(kRetOne));
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(0x0042E560u), sizeof(kRetOne));
        log_line("Patched HASP gate 0x0042E560 -> return 1");
    }

    // 2. Hook joyGetPosEx and GetAsyncKeyState via IAT for Steam Deck controls.
    if (patch_iat_slot(kIatJoyGetPosEx,
                       reinterpret_cast<void*>(&hook_joy_get_pos_ex),
                       reinterpret_cast<void**>(&g_real_joy_get_pos_ex))) {
        log_line("Hooked joyGetPosEx IAT for Steam Deck light-gun aiming & fire");
    }
    if (patch_iat_slot(kIatGetAsyncKeyState,
                       reinterpret_cast<void*>(&hook_get_async_key_state),
                       reinterpret_cast<void**>(&g_real_get_async_key_state))) {
        log_line("Hooked GetAsyncKeyState IAT for View/Back coin pulse & Start");
    }
    if (patch_iat_slot(kIatGlutInitWithExit,
                       reinterpret_cast<void*>(&hook_glut_init_with_exit),
                       reinterpret_cast<void**>(&g_real_glut_init_with_exit))) {
        log_line("Hooked __glutInitWithExit IAT to sanitize argv");
    }
    g_real_glut_create_window_exit = *reinterpret_cast<GlutCreateWindowExitFn*>(kIatGlutCreateWindowExit);
    g_real_glut_init_window_size   = *reinterpret_cast<GlutInitWindowSizeFn*>(kIatGlutInitWindowSize);
    g_real_glut_init_window_pos    = *reinterpret_cast<GlutInitWindowPosFn*>(kIatGlutInitWindowPos);
    patch_iat_slot(kIatGlutGameModeString,
                   reinterpret_cast<void*>(&hook_glut_game_mode_string),
                   reinterpret_cast<void**>(&g_real_glut_game_mode_string));
    if (patch_iat_slot(kIatGlutEnterGameMode,
                       reinterpret_cast<void*>(&hook_glut_enter_game_mode),
                       reinterpret_cast<void**>(&g_real_glut_enter_game_mode))) {
        log_line("Hooked glutEnterGameMode IAT -> borderless fullscreen window");
    }
    g_real_glut_post_redisplay = *reinterpret_cast<GlutPostRedisplayFn*>(kIatGlutPostRedisplay);
    patch_iat_slot(kIatGlutDisplayFunc,
                   reinterpret_cast<void*>(&hook_glut_display_func),
                   reinterpret_cast<void**>(&g_real_glut_display_func));
    patch_iat_slot(kIatGlutMainLoop,
                   reinterpret_cast<void*>(&hook_glut_main_loop),
                   reinterpret_cast<void**>(&g_real_glut_main_loop));
    if (patch_iat_slot(0x059892A0u,
                       reinterpret_cast<void*>(&hook_message_box_a),
                       nullptr)) {
        log_line("Hooked MessageBoxA IAT to log hidden dialogs non-blockingly");
    }
    if (patch_jmp5(0x0042FEC0u, reinterpret_cast<void*>(&hook_debug_checkpoint))) {
        log_line("Hooked debug checkpoint logger at 0x0042FEC0");
    }
    // Replace zio_powerup (0x0042F1F0) with a clean non-blocking C implementation
    // that skips physical Global VR USB HID enumeration and starts the coin/key thread.
    if (patch_jmp5(0x0042F1F0u, reinterpret_cast<void*>(&hook_zio_powerup))) {
        log_line("Replaced zio_powerup (0x0042F1F0) with clean C implementation");
    }
    // Hook Global VR USB gun reader (0x0042EE60) to deliver Steam Deck light-gun
    // aiming + fire/grenade/flamethrower with guaranteed valid [0..65535] calibration.
    if (patch_jmp5(0x0042EE60u, reinterpret_cast<void*>(&hook_read_gun_usb))) {
        log_line("Hooked USB gun reader (0x0042EE60) for Steam Deck aiming & shooting");
    }
    // Hook end-of-frame glutSwapBuffers wrapper (0x0042EC60) to render custom 4:3 bezels.
    if (patch_jmp5(0x0042EC60u, reinterpret_cast<void*>(&hook_end_frame_swap))) {
        log_line("Hooked end-of-frame swap (0x0042EC60) for 4:3 arcade bezel rendering");
    }

    HANDLE hthr = CreateThread(nullptr, 0, gamepad_poll_thread, nullptr, 0, nullptr);
    if (hthr) {
        CloseHandle(hthr);
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Exported `hid.dll` entry points forwarded to Wine's real system32\hid.dll
// so XInput / DirectInput gamepad HID stacks work normally alongside our hooks.
// ---------------------------------------------------------------------------
namespace {

HMODULE g_self_hinst = nullptr;

HMODULE get_system_hid() {
    static HMODULE s_sys_hid = nullptr;
    static bool s_checked = false;
    if (!s_checked) {
        s_checked = true;
        char sys_dir[MAX_PATH] = {};
        if (GetSystemDirectoryA(sys_dir, MAX_PATH) > 0) {
            char path[MAX_PATH] = {};
            std::snprintf(path, sizeof(path), "%s\\hid.dll", sys_dir);
            HMODULE mod = LoadLibraryA(path);
            // Never recurse into our own shim if Wine/Windows returns the already-loaded module.
            if (mod && mod != g_self_hinst) {
                s_sys_hid = mod;
            }
        }
    }
    return s_sys_hid;
}

template <typename Fn>
Fn sys_hid_proc(const char* name) {
    HMODULE mod = get_system_hid();
    return mod ? reinterpret_cast<Fn>(GetProcAddress(mod, name)) : nullptr;
}

} // namespace

extern "C" {

__declspec(dllexport) void WINAPI HidD_GetHidGuid(GUID* hid_guid) {
    if (auto fn = sys_hid_proc<void(WINAPI*)(GUID*)>("HidD_GetHidGuid")) {
        fn(hid_guid);
        return;
    }
    if (hid_guid) {
        hid_guid->Data1 = 0x4D1E55B2u;
        hid_guid->Data2 = 0xF16Fu;
        hid_guid->Data3 = 0x11CFu;
        hid_guid->Data4[0] = 0x88;
        hid_guid->Data4[1] = 0xCB;
        hid_guid->Data4[2] = 0x00;
        hid_guid->Data4[3] = 0x11;
        hid_guid->Data4[4] = 0x11;
        hid_guid->Data4[5] = 0x00;
        hid_guid->Data4[6] = 0x00;
        hid_guid->Data4[7] = 0x30;
    }
}

__declspec(dllexport) BOOLEAN WINAPI HidD_GetAttributes(HANDLE dev, void* attrs) {
    auto fn = sys_hid_proc<BOOLEAN(WINAPI*)(HANDLE, void*)>("HidD_GetAttributes");
    return fn ? fn(dev, attrs) : FALSE;
}

__declspec(dllexport) BOOLEAN WINAPI HidD_GetPreparsedData(HANDLE dev, void** data) {
    auto fn = sys_hid_proc<BOOLEAN(WINAPI*)(HANDLE, void**)>("HidD_GetPreparsedData");
    if (fn) return fn(dev, data);
    if (data) *data = nullptr;
    return FALSE;
}

__declspec(dllexport) BOOLEAN WINAPI HidD_FreePreparsedData(void* data) {
    auto fn = sys_hid_proc<BOOLEAN(WINAPI*)(void*)>("HidD_FreePreparsedData");
    return fn ? fn(data) : TRUE;
}

__declspec(dllexport) BOOLEAN WINAPI HidD_GetProductString(HANDLE dev, void* buf, ULONG len) {
    auto fn = sys_hid_proc<BOOLEAN(WINAPI*)(HANDLE, void*, ULONG)>("HidD_GetProductString");
    return fn ? fn(dev, buf, len) : FALSE;
}

__declspec(dllexport) BOOLEAN WINAPI HidD_GetManufacturerString(HANDLE dev, void* buf, ULONG len) {
    auto fn = sys_hid_proc<BOOLEAN(WINAPI*)(HANDLE, void*, ULONG)>("HidD_GetManufacturerString");
    return fn ? fn(dev, buf, len) : FALSE;
}

__declspec(dllexport) BOOLEAN WINAPI HidD_GetSerialNumberString(HANDLE dev, void* buf, ULONG len) {
    auto fn = sys_hid_proc<BOOLEAN(WINAPI*)(HANDLE, void*, ULONG)>("HidD_GetSerialNumberString");
    return fn ? fn(dev, buf, len) : FALSE;
}

__declspec(dllexport) BOOLEAN WINAPI HidD_GetFeature(HANDLE dev, void* buf, ULONG len) {
    auto fn = sys_hid_proc<BOOLEAN(WINAPI*)(HANDLE, void*, ULONG)>("HidD_GetFeature");
    return fn ? fn(dev, buf, len) : FALSE;
}

__declspec(dllexport) BOOLEAN WINAPI HidD_SetFeature(HANDLE dev, void* buf, ULONG len) {
    auto fn = sys_hid_proc<BOOLEAN(WINAPI*)(HANDLE, void*, ULONG)>("HidD_SetFeature");
    return fn ? fn(dev, buf, len) : FALSE;
}

__declspec(dllexport) BOOLEAN WINAPI HidD_GetInputReport(HANDLE dev, void* buf, ULONG len) {
    auto fn = sys_hid_proc<BOOLEAN(WINAPI*)(HANDLE, void*, ULONG)>("HidD_GetInputReport");
    return fn ? fn(dev, buf, len) : FALSE;
}

__declspec(dllexport) BOOLEAN WINAPI HidD_SetOutputReport(HANDLE dev, void* buf, ULONG len) {
    auto fn = sys_hid_proc<BOOLEAN(WINAPI*)(HANDLE, void*, ULONG)>("HidD_SetOutputReport");
    return fn ? fn(dev, buf, len) : FALSE;
}

__declspec(dllexport) BOOLEAN WINAPI HidD_FlushQueue(HANDLE dev) {
    auto fn = sys_hid_proc<BOOLEAN(WINAPI*)(HANDLE)>("HidD_FlushQueue");
    return fn ? fn(dev) : TRUE;
}

__declspec(dllexport) BOOLEAN WINAPI HidD_SetNumInputBuffers(HANDLE dev, ULONG num) {
    auto fn = sys_hid_proc<BOOLEAN(WINAPI*)(HANDLE, ULONG)>("HidD_SetNumInputBuffers");
    return fn ? fn(dev, num) : TRUE;
}

__declspec(dllexport) LONG WINAPI HidP_GetCaps(void* preparsed, void* caps) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(void*, void*)>("HidP_GetCaps");
    return fn ? fn(preparsed, caps) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_GetButtonCaps(int type, void* caps, USHORT* len, void* pp) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(int, void*, USHORT*, void*)>("HidP_GetButtonCaps");
    return fn ? fn(type, caps, len, pp) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_GetValueCaps(int type, void* caps, USHORT* len, void* pp) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(int, void*, USHORT*, void*)>("HidP_GetValueCaps");
    return fn ? fn(type, caps, len, pp) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_GetSpecificButtonCaps(int type, USHORT page, USHORT col, USHORT usage, void* caps, USHORT* len, void* pp) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(int, USHORT, USHORT, USHORT, void*, USHORT*, void*)>("HidP_GetSpecificButtonCaps");
    return fn ? fn(type, page, col, usage, caps, len, pp) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_GetSpecificValueCaps(int type, USHORT page, USHORT col, USHORT usage, void* caps, USHORT* len, void* pp) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(int, USHORT, USHORT, USHORT, void*, USHORT*, void*)>("HidP_GetSpecificValueCaps");
    return fn ? fn(type, page, col, usage, caps, len, pp) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_GetUsages(int type, USHORT page, USHORT col, USHORT* list, ULONG* len, void* pp, char* rep, ULONG rlen) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(int, USHORT, USHORT, USHORT*, ULONG*, void*, char*, ULONG)>("HidP_GetUsages");
    return fn ? fn(type, page, col, list, len, pp, rep, rlen) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_GetUsagesEx(int type, USHORT col, void* list, ULONG* len, void* pp, char* rep, ULONG rlen) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(int, USHORT, void*, ULONG*, void*, char*, ULONG)>("HidP_GetUsagesEx");
    return fn ? fn(type, col, list, len, pp, rep, rlen) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_GetUsageValue(int type, USHORT page, USHORT col, USHORT usage, ULONG* val, void* pp, char* rep, ULONG rlen) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(int, USHORT, USHORT, USHORT, ULONG*, void*, char*, ULONG)>("HidP_GetUsageValue");
    return fn ? fn(type, page, col, usage, val, pp, rep, rlen) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_GetScaledUsageValue(int type, USHORT page, USHORT col, USHORT usage, LONG* val, void* pp, char* rep, ULONG rlen) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(int, USHORT, USHORT, USHORT, LONG*, void*, char*, ULONG)>("HidP_GetScaledUsageValue");
    return fn ? fn(type, page, col, usage, val, pp, rep, rlen) : 0;
}

__declspec(dllexport) ULONG WINAPI HidP_MaxUsageListLength(int type, USHORT page, void* pp) {
    auto fn = sys_hid_proc<ULONG(WINAPI*)(int, USHORT, void*)>("HidP_MaxUsageListLength");
    return fn ? fn(type, page, pp) : 0;
}

__declspec(dllexport) ULONG WINAPI HidP_MaxDataListLength(int type, void* pp) {
    auto fn = sys_hid_proc<ULONG(WINAPI*)(int, void*)>("HidP_MaxDataListLength");
    return fn ? fn(type, pp) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_GetData(int type, void* list, ULONG* len, void* pp, char* rep, ULONG rlen) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(int, void*, ULONG*, void*, char*, ULONG)>("HidP_GetData");
    return fn ? fn(type, list, len, pp, rep, rlen) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_GetLinkCollectionNodes(void* nodes, ULONG* len, void* pp) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(void*, ULONG*, void*)>("HidP_GetLinkCollectionNodes");
    return fn ? fn(nodes, len, pp) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_InitializeReportForID(int /*type*/, UCHAR /*id*/, void* /*pp*/, char* rep, ULONG rlen) {
    if (rep && rlen > 0) {
        std::memset(rep, 0, rlen);
    }
    return 0x00110000L; // HIDP_STATUS_SUCCESS
}

__declspec(dllexport) LONG WINAPI HidP_SetUsages(int type, USHORT page, USHORT col, USHORT* list, ULONG* len, void* pp, char* rep, ULONG rlen) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(int, USHORT, USHORT, USHORT*, ULONG*, void*, char*, ULONG)>("HidP_SetUsages");
    return fn ? fn(type, page, col, list, len, pp, rep, rlen) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_UnsetUsages(int type, USHORT page, USHORT col, USHORT* list, ULONG* len, void* pp, char* rep, ULONG rlen) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(int, USHORT, USHORT, USHORT*, ULONG*, void*, char*, ULONG)>("HidP_UnsetUsages");
    return fn ? fn(type, page, col, list, len, pp, rep, rlen) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_SetUsageValue(int type, USHORT page, USHORT col, USHORT usage, ULONG val, void* pp, char* rep, ULONG rlen) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(int, USHORT, USHORT, USHORT, ULONG, void*, char*, ULONG)>("HidP_SetUsageValue");
    return fn ? fn(type, page, col, usage, val, pp, rep, rlen) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_GetUsageValueArray(int type, USHORT page, USHORT col, USHORT usage, char* val, USHORT vlen, void* pp, char* rep, ULONG rlen) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(int, USHORT, USHORT, USHORT, char*, USHORT, void*, char*, ULONG)>("HidP_GetUsageValueArray");
    return fn ? fn(type, page, col, usage, val, vlen, pp, rep, rlen) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_SetUsageValueArray(int type, USHORT page, USHORT col, USHORT usage, char* val, USHORT vlen, void* pp, char* rep, ULONG rlen) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(int, USHORT, USHORT, USHORT, char*, USHORT, void*, char*, ULONG)>("HidP_SetUsageValueArray");
    return fn ? fn(type, page, col, usage, val, vlen, pp, rep, rlen) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_SetData(int type, void* list, ULONG* len, void* pp, char* rep, ULONG rlen) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(int, void*, ULONG*, void*, char*, ULONG)>("HidP_SetData");
    return fn ? fn(type, list, len, pp, rep, rlen) : 0;
}

__declspec(dllexport) LONG WINAPI HidP_UsageListDifference(USHORT* prev, USHORT* curr, USHORT* brk, USHORT* mk, ULONG len) {
    auto fn = sys_hid_proc<LONG(WINAPI*)(USHORT*, USHORT*, USHORT*, USHORT*, ULONG)>("HidP_UsageListDifference");
    return fn ? fn(prev, curr, brk, mk, len) : 0;
}

__declspec(dllexport) BOOLEAN WINAPI HidD_GetNumInputBuffers(HANDLE dev, ULONG* num) {
    auto fn = sys_hid_proc<BOOLEAN(WINAPI*)(HANDLE, ULONG*)>("HidD_GetNumInputBuffers");
    return fn ? fn(dev, num) : FALSE;
}

__declspec(dllexport) BOOLEAN WINAPI HidD_GetIndexedString(HANDLE dev, ULONG idx, void* buf, ULONG len) {
    auto fn = sys_hid_proc<BOOLEAN(WINAPI*)(HANDLE, ULONG, void*, ULONG)>("HidD_GetIndexedString");
    return fn ? fn(dev, idx, buf, len) : FALSE;
}

__declspec(dllexport) BOOLEAN WINAPI HidD_GetPhysicalDescriptor(HANDLE dev, void* buf, ULONG len) {
    auto fn = sys_hid_proc<BOOLEAN(WINAPI*)(HANDLE, void*, ULONG)>("HidD_GetPhysicalDescriptor");
    return fn ? fn(dev, buf, len) : FALSE;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self_hinst = hinst;
        install_aliens_patches();
    }
    return TRUE;
}

} // extern "C"
