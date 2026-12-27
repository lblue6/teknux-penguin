// Clean-room minimal libacio.dll replacement for Contra: Evolution (AMContra.exe)
// Maps Konami HBHI arcade I/O directly to XInput (Steam Deck controller) + keyboard
// with zero online services and zero dependency on TeknoParrotUi.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xinput.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

// Minimal XInput button/trigger masks (compatible with both xinput1_3/1_4 and Wine).
constexpr WORD kPadUp     = 0x0001;
constexpr WORD kPadDown   = 0x0002;
constexpr WORD kPadLeft   = 0x0004;
constexpr WORD kPadRight  = 0x0008;
constexpr WORD kPadStart  = 0x0010;
constexpr WORD kPadBack   = 0x0020;
constexpr WORD kPadLThumb = 0x0040;
constexpr WORD kPadRThumb = 0x0080;
constexpr WORD kPadA      = 0x1000;
constexpr WORD kPadB      = 0x2000;
constexpr WORD kPadX      = 0x4000;
constexpr WORD kPadY      = 0x8000;

// Konami HBHI input bit layout (written into ac_io_hbhi_ty_input_access buffer).
// Note: diagnostic logging records transitions so exact bit positions can be
// verified live on Steam Deck hardware.
struct HbhiInputBuffer {
    uint32_t raw_buttons;
    uint32_t system_buttons;
    uint32_t reserved[6];
};

HbhiInputBuffer g_input{};
uint32_t g_coin_stock[2] = {0, 0};
bool g_prev_coin = false;
bool g_initialized = false;
FILE* g_log = nullptr;

void shim_log(const char* msg) {
    if (!g_log) {
        g_log = std::fopen("libacio_shim.log", "a");
    }
    if (g_log) {
        std::fprintf(g_log, "[libacio_shim] %s\n", msg);
        std::fflush(g_log);
    }
}

// ---------------------------------------------------------------------------
// Clean-room GDI32 font resilience hooks for AMContra.exe (0x00434f00 crash).
// Some Proton/Wine builds fail SelectObject/CreateFontA on embedded fonts,
// leaving a NULL HGDIOBJ that triggers a NULL dereference at 0x0043506d.
// ---------------------------------------------------------------------------
using CreateFontAFn = HFONT(WINAPI*)(
    int, int, int, int, int, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, LPCSTR);
using SelectObjectFn = HGDIOBJ(WINAPI*)(HDC, HGDIOBJ);
using CreateWindowExAFn = HWND(WINAPI*)(
    DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
using SetWindowPosFn = BOOL(WINAPI*)(HWND, HWND, int, int, int, int, UINT);

CreateFontAFn g_orig_CreateFontA = nullptr;
SelectObjectFn g_orig_SelectObject = nullptr;
CreateWindowExAFn g_orig_CreateWindowExA = nullptr;
SetWindowPosFn g_orig_SetWindowPos = nullptr;
int g_gdi_null_logs = 0;

HWND WINAPI hook_CreateWindowExA(
    DWORD dwExStyle, LPCSTR lpClassName, LPCSTR lpWindowName, DWORD dwStyle,
    int X, int Y, int nWidth, int nHeight, HWND hWndParent, HMENU hMenu,
    HINSTANCE hInstance, LPVOID lpParam) {
    const bool is_amcontra =
        (lpClassName && reinterpret_cast<uintptr_t>(lpClassName) > 0xFFFF &&
         std::strstr(lpClassName, "AMCONTRA") != nullptr);
    if (is_amcontra && (nWidth > 1280 || nHeight > 800)) {
        char buf[256];
        std::snprintf(buf, sizeof(buf),
            "CreateWindowExA('%s') clamping %dx%d -> 1280x800 for Steam Deck",
            lpWindowName ? lpWindowName : "", nWidth, nHeight);
        shim_log(buf);
        X = 0;
        Y = 0;
        nWidth = 1280;
        nHeight = 800;
    }
    HWND hwnd = g_orig_CreateWindowExA(
        dwExStyle, lpClassName, lpWindowName, dwStyle,
        X, Y, nWidth, nHeight, hWndParent, hMenu, hInstance, lpParam);
    if (is_amcontra) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "CreateWindowExA('AMCONTRA') -> hwnd=%p",
            static_cast<void*>(hwnd));
        shim_log(buf);
    }
    return hwnd;
}

BOOL WINAPI hook_SetWindowPos(
    HWND hWnd, HWND hWndInsertAfter, int X, int Y, int cx, int cy, UINT uFlags) {
    if (!hWnd || !IsWindow(hWnd)) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "SetWindowPos skipped invalid hwnd=%p",
            static_cast<void*>(hWnd));
        shim_log(buf);
        return TRUE;
    }
    return g_orig_SetWindowPos(hWnd, hWndInsertAfter, X, Y, cx, cy, uFlags);
}

HFONT WINAPI hook_CreateFontA(
    int cHeight, int cWidth, int cEscapement, int cOrientation, int cWeight,
    DWORD bItalic, DWORD bUnderline, DWORD bStrikeOut, DWORD iCharSet,
    DWORD iOutPrecision, DWORD iClipPrecision, DWORD iQuality,
    DWORD iPitchAndFamily, LPCSTR pszFaceName) {
    HFONT font = g_orig_CreateFontA(
        cHeight, cWidth, cEscapement, cOrientation, cWeight,
        bItalic, bUnderline, bStrikeOut, iCharSet,
        iOutPrecision, iClipPrecision, iQuality, iPitchAndFamily, pszFaceName);
    if (g_gdi_null_logs < 20) {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "CreateFontA(h=%d, face='%s') -> %p",
            cHeight, pszFaceName ? pszFaceName : "(null)", static_cast<void*>(font));
        shim_log(buf);
        ++g_gdi_null_logs;
    }
    if (!font) {
        font = g_orig_CreateFontA(
            cHeight, cWidth, cEscapement, cOrientation, cWeight,
            bItalic, bUnderline, bStrikeOut, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, "Arial");
        if (!font) {
            font = static_cast<HFONT>(GetStockObject(SYSTEM_FONT));
        }
        shim_log("CreateFontA fallback applied");
    }
    return font;
}

HGDIOBJ WINAPI hook_SelectObject(HDC hdc, HGDIOBJ h) {
    if (!h) {
        shim_log("SelectObject called with NULL object -> substituting SYSTEM_FONT");
        h = GetStockObject(SYSTEM_FONT);
    }
    HGDIOBJ prev = g_orig_SelectObject(hdc, h);
    if (!prev && g_gdi_null_logs < 25) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "SelectObject(hdc=%p, h=%p) -> NULL",
            static_cast<void*>(hdc), static_cast<void*>(h));
        shim_log(buf);
        ++g_gdi_null_logs;
    }
    return prev;
}

void install_gdi_font_hooks() {
    // Only hook when attached inside AMContra.exe (image base 0x00400000).
    HMODULE exe = GetModuleHandleA(nullptr);
    if (reinterpret_cast<uintptr_t>(exe) != 0x00400000u) {
        return;
    }

    auto patch_iat = [](uintptr_t slot_addr, void* replacement, void** out_orig) -> bool {
        auto* slot = reinterpret_cast<void**>(slot_addr);
        DWORD old_prot = 0;
        if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_prot)) {
            return false;
        }
        if (out_orig) *out_orig = *slot;
        *slot = replacement;
        VirtualProtect(slot, sizeof(void*), old_prot, &old_prot);
        return true;
    };

    const bool ok_font = patch_iat(
        0x00557044u,
        reinterpret_cast<void*>(&hook_CreateFontA),
        reinterpret_cast<void**>(&g_orig_CreateFontA));
    const bool ok_sel = patch_iat(
        0x0055704Cu,
        reinterpret_cast<void*>(&hook_SelectObject),
        reinterpret_cast<void**>(&g_orig_SelectObject));
    const bool ok_cwin = patch_iat(
        0x0055730Cu,
        reinterpret_cast<void*>(&hook_CreateWindowExA),
        reinterpret_cast<void**>(&g_orig_CreateWindowExA));
    const bool ok_swp = patch_iat(
        0x005572ECu,
        reinterpret_cast<void*>(&hook_SetWindowPos),
        reinterpret_cast<void**>(&g_orig_SetWindowPos));

    char buf[192];
    std::snprintf(buf, sizeof(buf),
        "IAT hooks installed: CreateFontA=%d SelectObject=%d CreateWindowExA=%d SetWindowPos=%d",
        ok_font ? 1 : 0, ok_sel ? 1 : 0, ok_cwin ? 1 : 0, ok_swp ? 1 : 0);
    shim_log(buf);
}

bool read_key(int vk) {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

void poll_inputs() {
    std::memset(&g_input, 0, sizeof(g_input));

    XINPUT_STATE state{};
    const bool has_pad = (XInputGetState(0, &state) == ERROR_SUCCESS);
    const WORD btns = has_pad ? state.Gamepad.wButtons : 0;
    const SHORT lx = has_pad ? state.Gamepad.sThumbLX : 0;
    const SHORT ly = has_pad ? state.Gamepad.sThumbLY : 0;

    constexpr SHORT kDeadzone = 12000;

    const bool up    = (btns & kPadUp)    || (ly >  kDeadzone) || read_key(VK_UP)    || read_key('W');
    const bool down  = (btns & kPadDown)  || (ly < -kDeadzone) || read_key(VK_DOWN)  || read_key('S');
    const bool left  = (btns & kPadLeft)  || (lx < -kDeadzone) || read_key(VK_LEFT)  || read_key('A');
    const bool right = (btns & kPadRight) || (lx >  kDeadzone) || read_key(VK_RIGHT) || read_key('D');

    const bool shoot  = (btns & kPadX) || read_key('Z') || read_key(VK_SPACE);
    const bool jump   = (btns & kPadA) || read_key('X');
    const bool select = (btns & (kPadB | kPadY)) || read_key('C');
    const bool start  = (btns & kPadStart) || read_key(VK_RETURN) || read_key('1');
    const bool coin   = (btns & kPadBack)  || read_key('5');
    const bool test   = ((btns & (kPadLThumb | kPadRThumb)) == (kPadLThumb | kPadRThumb)) || read_key(VK_F1);

    uint32_t bits = 0;
    if (up)     bits |= (1u << 0);
    if (down)   bits |= (1u << 1);
    if (left)   bits |= (1u << 2);
    if (right)  bits |= (1u << 3);
    if (shoot)  bits |= (1u << 4);
    if (jump)   bits |= (1u << 5);
    if (select) bits |= (1u << 6);
    if (start)  bits |= (1u << 7);

    uint32_t sys = 0;
    if (test) sys |= (1u << 0);
    if (coin) sys |= (1u << 1);

    // Rising-edge coin insertion increments local coin stock (free offline play).
    if (coin && !g_prev_coin) {
        g_coin_stock[0] += 1;
        shim_log("Coin inserted (P1)");
    }
    g_prev_coin = coin;

    g_input.raw_buttons = bits;
    g_input.system_buttons = sys;
}

} // namespace

// All exported functions use extern "C" with exact MSVC decorated names
// mapped via libacio.def so AMContra.exe resolves every import cleanly.
extern "C" {

// Lifecycle
bool __cdecl shim_ac_io_begin(unsigned char, const char*, int*, int) {
    g_initialized = true;
    shim_log("ac_io_begin -> OK");
    return true;
}

bool __cdecl shim_ac_io_begin_get_status(int) {
    return g_initialized;
}

void __cdecl shim_ac_io_end() {
    g_initialized = false;
    shim_log("ac_io_end");
}

void __cdecl shim_ac_io_end_get_status() {}

void __cdecl shim_ac_io_update() {
    poll_inputs();
}

bool __cdecl shim_ac_io_enable_game_ios(bool enable) {
    shim_log(enable ? "ac_io_enable_game_ios(true)" : "ac_io_enable_game_ios(false)");
    return true;
}

bool __cdecl shim_ac_io_is_active_device(int) {
    return true;
}

bool __cdecl shim_ac_io_is_active2(int, int* status) {
    if (status) *status = 1;
    return true;
}

// Security plug & board IDs (offline local stub)
void __cdecl shim_ac_io_secplug_set_encodedpasswd(const unsigned char*, int) {}

bool __cdecl shim_ac_io_hbhi_req_secplug_check_softwareplug(const char*) {
    shim_log("secplug software check requested -> OK");
    return true;
}

bool __cdecl shim_ac_io_hbhi_req_secplug_check_systemplug() {
    shim_log("secplug system check requested -> OK");
    return true;
}

bool __cdecl shim_ac_io_hbhi_req_secplug_check_isfinished(int* result) {
    if (result) *result = 0; // AC_IO_HBHI_SECPLUG_CHECK_OK
    return true;
}

bool __cdecl shim_ac_io_hbhi_get_softwareid(char* out_id) {
    if (out_id) std::strcpy(out_id, "TEKNUX-CNTR");
    return true;
}

bool __cdecl shim_ac_io_hbhi_get_systemid(char* out_id) {
    if (out_id) std::strcpy(out_id, "TEKNUX-SYS1");
    return true;
}

// Controls
bool __cdecl shim_ac_io_hbhi_update_control_status_buffer() {
    poll_inputs();
    return true;
}

void __cdecl shim_ac_io_hbhi_get_control_status_buffer(void* out_buf) {
    if (out_buf) {
        std::memcpy(out_buf, &g_input, sizeof(g_input));
    }
}

// Watchdog, lamps, parallel outputs
void __cdecl shim_ac_io_set_soft_watch_dog(int) {}
void __cdecl shim_ac_io_soft_watch_dog_on() {}
void __cdecl shim_ac_io_soft_watch_dog_off() {}
void __cdecl shim_ac_io_hbhi_watchdog_off() {}
void __cdecl shim_ac_io_hbhi_control_lamp_on(int) {}
void __cdecl shim_ac_io_hbhi_control_lamp_off(int) {}
void __cdecl shim_ac_io_hbhi_control_parallel_on(int) {}
void __cdecl shim_ac_io_hbhi_control_parallel_off(int) {}

// Coin counter & stock
bool __cdecl shim_ac_io_hbhi_lock_coincounter(int) { return true; }
bool __cdecl shim_ac_io_hbhi_unlock_coincounter(int) { return true; }
void __cdecl shim_ac_io_hbhi_control_coin_blocker_open(int) {}
void __cdecl shim_ac_io_hbhi_control_coin_blocker_close(int) {}

bool __cdecl shim_ac_io_hbhi_consume_coinstock(int slot, unsigned int amount) {
    const int idx = (slot == 1) ? 1 : 0;
    if (g_coin_stock[idx] >= amount) {
        g_coin_stock[idx] -= amount;
        return true;
    }
    return true; // Allow local free play
}

bool __cdecl shim_ac_io_hbhi_current_coinstock(int slot, unsigned int* out_stock) {
    const int idx = (slot == 1) ? 1 : 0;
    if (out_stock) *out_stock = g_coin_stock[idx];
    return true;
}

// Card reader unit (offline no-card stub)
bool __cdecl shim_ac_io_icca_cardunit_init(int) {
    shim_log("icca_cardunit_init -> OK");
    return true;
}

bool __cdecl shim_ac_io_icca_cardunit_init_isfinished(int, int* status) {
    if (status) *status = 0;
    return true;
}

bool __cdecl shim_ac_io_icca_req_uid(int) { return true; }

bool __cdecl shim_ac_io_icca_req_uid_isfinished(int, int* status) {
    if (status) *status = 1; // No card present
    return true;
}

bool __cdecl shim_ac_io_icca_get_uid(int, void* out_uid) {
    if (out_uid) std::memset(out_uid, 0, 8);
    return false;
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        shim_log("Teknux Penguin clean-room libacio.dll attached");
        install_gdi_font_hooks();
    } else if (reason == DLL_PROCESS_DETACH && g_log) {
        shim_log("libacio.dll detached");
        std::fclose(g_log);
        g_log = nullptr;
    }
    return TRUE;
}

} // extern "C"
