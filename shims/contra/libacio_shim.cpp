// Clean-room minimal libacio.dll replacement for Contra: Evolution (AMContra.exe)
// Maps Konami HBHI arcade I/O directly to XInput (Steam Deck controller) + keyboard
// with zero online services and zero dependency on TeknoParrotUi.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <tlhelp32.h>
#include <xinput.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../common/teknux_overlay_font.h"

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
constexpr WORD kPadL1     = 0x0100;
constexpr WORD kPadR1     = 0x0200;
constexpr WORD kPadA      = 0x1000;
constexpr WORD kPadB      = 0x2000;
constexpr WORD kPadX      = 0x4000;
constexpr WORD kPadY      = 0x8000;

HWND g_main_hwnd = nullptr;
volatile LONG g_exit_dialog_open = 0;
volatile LONG g_exit_overlay_selected = 1; // 0 = EXIT GAME, 1 = CANCEL
void shim_log(const char* msg);

// ---------------------------------------------------------------------------
// Direct3D 9 Bezel & In-Framebuffer Teknux Penguin Pause/Exit Overlay
// Renders directly inside AMContra's DXVK backbuffer so both bezel.bmp and
// the L1+R1 Pause/Exit menu work 100% reliably in SteamOS Gaming Mode.
// ---------------------------------------------------------------------------
namespace d3d9_overlay {

struct TexVertex {
    float x, y, z, rhw;
    D3DCOLOR color;
    float u, v;
};

struct ColorVertex {
    float x, y, z, rhw;
    D3DCOLOR color;
};

constexpr DWORD kFvfTex   = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;
constexpr DWORD kFvfColor = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;

using Direct3DCreate9Fn = IDirect3D9*(WINAPI*)(UINT);
using CreateDeviceFn = HRESULT(WINAPI*)(
    IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
using ResetFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using EndSceneFn = HRESULT(WINAPI*)(IDirect3DDevice9*);
using PresentFn = HRESULT(WINAPI*)(
    IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);

Direct3DCreate9Fn     g_orig_d3d_create9   = nullptr;
CreateDeviceFn        g_orig_create_device = nullptr;
ResetFn               g_orig_reset         = nullptr;
EndSceneFn            g_orig_end_scene     = nullptr;
PresentFn             g_orig_present       = nullptr;
HWND                  g_device_hwnd        = nullptr;
IDirect3DTexture9*    g_bezel_tex          = nullptr;
IDirect3DTexture9*    g_frame_tex          = nullptr;
UINT                  g_frame_w            = 0;
UINT                  g_frame_h            = 0;
D3DFORMAT             g_frame_fmt          = D3DFMT_UNKNOWN;
IDirect3DStateBlock9* g_state_block        = nullptr;
bool                  g_bezel_load_tried   = false;
bool                  g_device_hooked      = false;
bool                  g_d3d9_hooked        = false;
bool                  g_scene_rendered     = false;
bool                  g_in_overlay_scene   = false;

bool patch_vtable_slot(void* com_obj, size_t index, void* replacement, void** out_orig) {
    if (!com_obj) {
        return false;
    }
    void** vtable = *reinterpret_cast<void***>(com_obj);
    if (!vtable || vtable[index] == replacement) {
        return false;
    }
    DWORD old_prot = 0;
    if (!VirtualProtect(&vtable[index], sizeof(void*), PAGE_READWRITE, &old_prot)) {
        return false;
    }
    if (out_orig && !*out_orig) {
        *out_orig = vtable[index];
    }
    vtable[index] = replacement;
    VirtualProtect(&vtable[index], sizeof(void*), old_prot, &old_prot);
    return true;
}

void load_bezel_texture_if_needed(IDirect3DDevice9* dev) {
    if (g_bezel_load_tried || !dev) {
        return;
    }
    g_bezel_load_tried = true;

    FILE* f = std::fopen("bezel.bmp", "rb");
    if (!f) {
        return;
    }
    uint8_t hdr[54]{};
    if (std::fread(hdr, 1, 54, f) != 54 || hdr[0] != 'B' || hdr[1] != 'M') {
        std::fclose(f);
        return;
    }
    const uint32_t data_off = static_cast<uint32_t>(hdr[10]) | (static_cast<uint32_t>(hdr[11]) << 8) |
                              (static_cast<uint32_t>(hdr[12]) << 16) | (static_cast<uint32_t>(hdr[13]) << 24);
    const int32_t raw_w = static_cast<int32_t>(
        static_cast<uint32_t>(hdr[18]) | (static_cast<uint32_t>(hdr[19]) << 8) |
        (static_cast<uint32_t>(hdr[20]) << 16) | (static_cast<uint32_t>(hdr[21]) << 24));
    const int32_t raw_h = static_cast<int32_t>(
        static_cast<uint32_t>(hdr[22]) | (static_cast<uint32_t>(hdr[23]) << 8) |
        (static_cast<uint32_t>(hdr[24]) << 16) | (static_cast<uint32_t>(hdr[25]) << 24));
    const uint16_t bpp = static_cast<uint16_t>(hdr[28] | (hdr[29] << 8));
    const bool top_down = (raw_h < 0);
    const int w = raw_w;
    const int h = top_down ? -raw_h : raw_h;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || (bpp != 24 && bpp != 32)) {
        std::fclose(f);
        return;
    }

    const int bytes_per_px = bpp / 8;
    const size_t row_stride = static_cast<size_t>((w * bytes_per_px + 3) & ~3);
    std::vector<uint8_t> raw(row_stride * static_cast<size_t>(h));
    std::fseek(f, static_cast<long>(data_off), SEEK_SET);
    const size_t got = std::fread(raw.data(), 1, raw.size(), f);
    std::fclose(f);
    if (got != raw.size()) {
        return;
    }

    IDirect3DTexture9* tex = nullptr;
    if (FAILED(dev->CreateTexture(
            static_cast<UINT>(w), static_cast<UINT>(h), 1, 0,
            D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)) || !tex) {
        return;
    }

    D3DLOCKED_RECT locked{};
    if (SUCCEEDED(tex->LockRect(0, &locked, nullptr, 0))) {
        for (int y = 0; y < h; ++y) {
            const int src_y = top_down ? y : (h - 1 - y);
            const uint8_t* src = raw.data() + static_cast<size_t>(src_y) * row_stride;
            uint32_t* dst = reinterpret_cast<uint32_t*>(
                static_cast<uint8_t*>(locked.pBits) + y * locked.Pitch);
            for (int x = 0; x < w; ++x) {
                const uint8_t b = src[x * bytes_per_px + 0];
                const uint8_t g = src[x * bytes_per_px + 1];
                const uint8_t r = src[x * bytes_per_px + 2];
                dst[x] = D3DCOLOR_ARGB(255, r, g, b);
            }
        }
        tex->UnlockRect(0);
        g_bezel_tex = tex;
    } else {
        tex->Release();
    }
}

void append_solid_rect(std::vector<ColorVertex>& verts, float x, float y, float w, float h, D3DCOLOR color) {
    const ColorVertex v0{x,     y,     0.0f, 1.0f, color};
    const ColorVertex v1{x + w, y,     0.0f, 1.0f, color};
    const ColorVertex v2{x,     y + h, 0.0f, 1.0f, color};
    const ColorVertex v3{x + w, y + h, 0.0f, 1.0f, color};
    verts.push_back(v0); verts.push_back(v1); verts.push_back(v2);
    verts.push_back(v1); verts.push_back(v3); verts.push_back(v2);
}

void append_text(std::vector<ColorVertex>& verts, const char* str, float ox, float oy, float ps, D3DCOLOR color) {
    const size_t len = std::strlen(str);
    for (size_t i = 0; i < len; ++i) {
        uint8_t rows[7];
        teknux_glyph_rows(str[i], rows);
        for (int ry = 0; ry < 7; ++ry) {
            for (int rx = 0; rx < 5; ++rx) {
                if (rows[ry] & (1u << (4 - rx))) {
                    const float px = ox + (static_cast<float>(i) * 6.0f + static_cast<float>(rx)) * ps;
                    const float py = oy + static_cast<float>(ry) * ps;
                    append_solid_rect(verts, px, py, ps, ps, color);
                }
            }
        }
    }
}

void append_text_centered(std::vector<ColorVertex>& verts, const char* str, float W, float cy, float ps, D3DCOLOR color) {
    const float tw = static_cast<float>(std::strlen(str)) * 6.0f * ps - ps;
    append_text(verts, str, (W - tw) * 0.5f, cy, ps, color);
}

void append_text_in_box(
    std::vector<ColorVertex>& verts, const char* str,
    float bx, float by, float bw, float bh, float ps, D3DCOLOR color) {
    const float tw = static_cast<float>(std::strlen(str)) * 6.0f * ps - ps;
    const float th = 7.0f * ps;
    append_text(verts, str, bx + (bw - tw) * 0.5f, by + (bh - th) * 0.5f, ps, color);
}

HRESULT WINAPI hook_EndScene(IDirect3DDevice9* dev) {
    if (!g_in_overlay_scene) {
        g_scene_rendered = true;
    }
    return g_orig_end_scene(dev);
}

HRESULT WINAPI hook_Reset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    if (g_state_block) {
        g_state_block->Release();
        g_state_block = nullptr;
    }
    if (g_frame_tex) {
        g_frame_tex->Release();
        g_frame_tex = nullptr;
        g_frame_w = 0;
        g_frame_h = 0;
        g_frame_fmt = D3DFMT_UNKNOWN;
    }
    g_scene_rendered = false;
    if (pp) {
        if (pp->hDeviceWindow && IsWindow(pp->hDeviceWindow)) {
            g_device_hwnd = pp->hDeviceWindow;
        }
        pp->Windowed = TRUE;
        pp->FullScreen_RefreshRateInHz = 0;
        pp->SwapEffect = D3DSWAPEFFECT_DISCARD;
    }
    return g_orig_reset(dev, pp);
}

HRESULT WINAPI hook_Present(
    IDirect3DDevice9* dev,
    const RECT* /*src_rect*/, const RECT* /*dst_rect*/,
    HWND dst_hwnd, const RGNDATA* /*dirty_rgn*/) {
    const int disp_sw = GetSystemMetrics(SM_CXSCREEN);
    const int disp_sh = GetSystemMetrics(SM_CYSCREEN);
    const int host_w = (disp_sw > 0) ? disp_sw : 1280;
    const int host_h = (disp_sh > 0) ? disp_sh : 800;
    HWND present_hwnd = dst_hwnd ? dst_hwnd : (g_device_hwnd ? g_device_hwnd : g_main_hwnd);
    int present_bb_w = host_w;
    int present_bb_h = host_h;

    if (present_hwnd && IsWindow(present_hwnd)) {
        RECT win_rc{};
        if (GetWindowRect(present_hwnd, &win_rc) &&
            (win_rc.left != 0 || win_rc.top != 0 ||
             (win_rc.right - win_rc.left) != host_w ||
             (win_rc.bottom - win_rc.top) != host_h)) {
            LONG_PTR style = GetWindowLongPtrA(present_hwnd, GWL_STYLE);
            style &= ~(WS_CAPTION | WS_THICKFRAME | WS_BORDER | WS_DLGFRAME | WS_SYSMENU);
            style |= WS_POPUP | WS_VISIBLE;
            SetWindowLongPtrA(present_hwnd, GWL_STYLE, style);
            SetWindowPos(present_hwnd, HWND_TOP, 0, 0, host_w, host_h,
                         SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
    }

    if (dev) {
        load_bezel_texture_if_needed(dev);
        const bool overlay_open = (InterlockedCompareExchange(&g_exit_dialog_open, 1, 1) != 0);

        if (true) {
            IDirect3DSurface9* bb = nullptr;
            if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb) {
                D3DSURFACE_DESC desc{};
                bb->GetDesc(&desc);

                const int bb_w = static_cast<int>(desc.Width);
                const int bb_h = static_cast<int>(desc.Height);
                present_bb_w = bb_w;
                present_bb_h = bb_h;
                const int disp_w = host_w;
                const int disp_h = host_h;
                int screen_4x3_w = (disp_h * 4) / 3;
                if (screen_4x3_w > disp_w) screen_4x3_w = disp_w;
                const int off_x = (disp_w > screen_4x3_w)
                    ? (bb_w * (disp_w - screen_4x3_w)) / (2 * disp_w)
                    : 0;
                const int target_w = bb_w - 2 * off_x;
                static int s_present_logs = 0;
                if (s_present_logs < 5) {
                    ++s_present_logs;
                    char pbuf[256];
                    std::snprintf(pbuf, sizeof(pbuf),
                        "D3D9 Present #%d: bb=%dx%d disp=%dx%d off_x=%d target_w=%d msaa=%d bezel=%p",
                        s_present_logs, bb_w, bb_h, disp_w, disp_h, off_x, target_w,
                        static_cast<int>(desc.MultiSampleType), static_cast<void*>(g_bezel_tex));
                    shim_log(pbuf);
                }

                if (off_x > 0) {
                    if (!g_frame_tex || g_frame_w != desc.Width || g_frame_h != desc.Height || g_frame_fmt != desc.Format) {
                        if (g_frame_tex) {
                            g_frame_tex->Release();
                            g_frame_tex = nullptr;
                        }
                        if (SUCCEEDED(dev->CreateTexture(
                                desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET,
                                desc.Format, D3DPOOL_DEFAULT, &g_frame_tex, nullptr)) && g_frame_tex) {
                            g_frame_w = desc.Width;
                            g_frame_h = desc.Height;
                            g_frame_fmt = desc.Format;
                            g_scene_rendered = true;
                        }
                    }
                    if (g_frame_tex && g_scene_rendered) {
                        IDirect3DSurface9* tex_surf = nullptr;
                        if (SUCCEEDED(g_frame_tex->GetSurfaceLevel(0, &tex_surf)) && tex_surf) {
                            dev->StretchRect(bb, nullptr, tex_surf, nullptr, D3DTEXF_NONE);
                            tex_surf->Release();
                            g_scene_rendered = false;
                        }
                    }
                }
                if ((off_x > 0 && g_frame_tex) || (g_bezel_tex && off_x > 0) || overlay_open) {
                    if (!g_state_block) {
                        dev->CreateStateBlock(D3DSBT_ALL, &g_state_block);
                    }
                    if (g_state_block) {
                        g_state_block->Capture();
                    }

                    // AMContra.exe leaves its persistent 1024x768 offscreen render target
                    // bound in RenderTarget(0) when calling Present(). Explicitly bind the
                    // swapchain backbuffer (bb) before composing the 4:3 frame, side bezels,
                    // and L1+R1 Pause/Exit overlay, then restore prev_rt/prev_ds afterwards.
                    IDirect3DSurface9* prev_rt = nullptr;
                    IDirect3DSurface9* prev_ds = nullptr;
                    dev->GetRenderTarget(0, &prev_rt);
                    dev->GetDepthStencilSurface(&prev_ds);
                    dev->SetRenderTarget(0, bb);
                    dev->SetDepthStencilSurface(nullptr);

                    g_in_overlay_scene = true;
                    if (SUCCEEDED(dev->BeginScene())) {
                        D3DVIEWPORT9 vp{0, 0, desc.Width, desc.Height, 0.0f, 1.0f};
                        dev->SetViewport(&vp);
                        dev->SetVertexShader(nullptr);
                        dev->SetPixelShader(nullptr);
                        dev->SetRenderState(D3DRS_ZENABLE, FALSE);
                        dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
                        dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
                        dev->SetRenderState(D3DRS_LIGHTING, FALSE);
                        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
                        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
                        dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
                        dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
                        dev->SetRenderState(D3DRS_CLIPPING, FALSE);
                        dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
                        dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0x0Fu);
                        dev->SetTexture(1, nullptr);
                        dev->SetTexture(2, nullptr);
                        dev->SetTexture(3, nullptr);
                        dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
                        dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);

                        if (off_x > 0 && g_frame_tex) {
                            const float fh = static_cast<float>(bb_h);
                            const float fx = static_cast<float>(off_x);
                            const float rx = static_cast<float>(off_x + target_w);
                            dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
                            dev->SetFVF(kFvfTex);
                            dev->SetTexture(0, g_frame_tex);
                            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
                            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
                            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
                            dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
                            dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
                            dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
                            dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);

                            const TexVertex game_quad[4] = {
                                {fx - 0.5f, -0.5f,     0.0f, 1.0f, 0xFFFFFFFFu, 0.0f, 0.0f},
                                {rx - 0.5f, -0.5f,     0.0f, 1.0f, 0xFFFFFFFFu, 1.0f, 0.0f},
                                {fx - 0.5f, fh - 0.5f, 0.0f, 1.0f, 0xFFFFFFFFu, 0.0f, 1.0f},
                                {rx - 0.5f, fh - 0.5f, 0.0f, 1.0f, 0xFFFFFFFFu, 1.0f, 1.0f},
                            };
                            dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, game_quad, sizeof(TexVertex));
                        }

                        // 1. Draw custom 4:3 Contra arcade bezel strips on left & right pillarbox edges.
                        if (g_bezel_tex && off_x > 0) {
                            dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
                            dev->SetFVF(kFvfTex);
                            dev->SetTexture(0, g_bezel_tex);
                            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
                            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
                            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
                            dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
                            dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);

                            const float fw = static_cast<float>(bb_w);
                            const float fh = static_cast<float>(bb_h);
                            const float fx = static_cast<float>(off_x);
                            const float rx = static_cast<float>(off_x + target_w);

                            const TexVertex left_quad[4] = {
                                {0.0f, 0.0f, 0.0f, 1.0f, 0xFFFFFFFFu, 0.0f, 0.0f},
                                {fx,   0.0f, 0.0f, 1.0f, 0xFFFFFFFFu, 0.5f, 0.0f},
                                {0.0f, fh,   0.0f, 1.0f, 0xFFFFFFFFu, 0.0f, 1.0f},
                                {fx,   fh,   0.0f, 1.0f, 0xFFFFFFFFu, 0.5f, 1.0f},
                            };
                            dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, left_quad, sizeof(TexVertex));

                            const TexVertex right_quad[4] = {
                                {rx, 0.0f, 0.0f, 1.0f, 0xFFFFFFFFu, 0.5f, 0.0f},
                                {fw, 0.0f, 0.0f, 1.0f, 0xFFFFFFFFu, 1.0f, 0.0f},
                                {rx, fh,   0.0f, 1.0f, 0xFFFFFFFFu, 0.5f, 1.0f},
                                {fw, fh,   0.0f, 1.0f, 0xFFFFFFFFu, 1.0f, 1.0f},
                            };
                            dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, right_quad, sizeof(TexVertex));
                        }

                        // 2. Draw batched Teknux Penguin Pause / Exit overlay when L1 + R1 is active.
                        if (overlay_open) {
                            dev->SetTexture(0, nullptr);
                            dev->SetFVF(kFvfColor);
                            dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
                            dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
                            dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
                            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
                            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
                            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
                            dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);

                            const float W = static_cast<float>(bb_w);
                            const float H = static_cast<float>(bb_h);
                            const float sx = W / 1280.0f;
                            const float sy = H / 800.0f;
                            const float sc = (sx < sy) ? sx : sy;

                            static std::vector<ColorVertex> verts;
                            verts.clear();
                            verts.reserve(4096);

                            append_solid_rect(verts, 0.0f, 0.0f, W, H, D3DCOLOR_ARGB(160, 0, 0, 0));

                            const float cw = 520.0f * sc;
                            const float ch = 240.0f * sc;
                            const float cx = (W - cw) * 0.5f;
                            const float cy = (H - ch) * 0.5f;

                            append_solid_rect(verts, cx - 2.0f * sc, cy - 2.0f * sc, cw + 4.0f * sc, ch + 4.0f * sc, D3DCOLOR_ARGB(255, 42, 54, 72));
                            append_solid_rect(verts, cx, cy, cw, ch, D3DCOLOR_ARGB(250, 21, 28, 38));
                            append_solid_rect(verts, cx, cy, cw, 5.0f * sc, D3DCOLOR_ARGB(255, 224, 26, 34));
                            append_solid_rect(verts, cx, cy + ch - 4.0f * sc, cw, 4.0f * sc, D3DCOLOR_ARGB(255, 27, 161, 226));

                            append_text_centered(verts, "TEKNUX PENGUIN", W, cy + 28.0f * sc, 3.2f * sc, D3DCOLOR_ARGB(255, 242, 246, 250));
                            append_text_centered(verts, "EXIT CONTRA?",   W, cy + 74.0f * sc, 2.2f * sc, D3DCOLOR_ARGB(255, 165, 181, 201));

                            const float btn_w = 210.0f * sc;
                            const float btn_h = 54.0f * sc;
                            const float gap   = 24.0f * sc;
                            const float bx0   = cx + (cw - (btn_w * 2.0f + gap)) * 0.5f;
                            const float bx1   = bx0 + btn_w + gap;
                            const float by    = cy + 122.0f * sc;
                            const LONG sel    = InterlockedCompareExchange(&g_exit_overlay_selected, 0, 0);

                            if (sel == 0) {
                                append_solid_rect(verts, bx0 - 3.0f * sc, by - 3.0f * sc, btn_w + 6.0f * sc, btn_h + 6.0f * sc, D3DCOLOR_ARGB(255, 245, 248, 255));
                                append_solid_rect(verts, bx0, by, btn_w, btn_h, D3DCOLOR_ARGB(255, 245, 46, 54));
                            } else {
                                append_solid_rect(verts, bx0, by, btn_w, btn_h, D3DCOLOR_ARGB(255, 165, 26, 33));
                            }
                            if (sel == 1) {
                                append_solid_rect(verts, bx1 - 3.0f * sc, by - 3.0f * sc, btn_w + 6.0f * sc, btn_h + 6.0f * sc, D3DCOLOR_ARGB(255, 245, 248, 255));
                                append_solid_rect(verts, bx1, by, btn_w, btn_h, D3DCOLOR_ARGB(255, 41, 184, 250));
                            } else {
                                append_solid_rect(verts, bx1, by, btn_w, btn_h, D3DCOLOR_ARGB(255, 26, 115, 166));
                            }

                            append_text_in_box(verts, "EXIT GAME", bx0, by, btn_w, btn_h, 2.2f * sc, D3DCOLOR_ARGB(255, 250, 252, 255));
                            append_text_in_box(verts, "CANCEL",    bx1, by, btn_w, btn_h, 2.2f * sc, D3DCOLOR_ARGB(255, 250, 252, 255));
                            append_text_centered(verts, "A: CONFIRM   B: BACK", W, cy + 198.0f * sc, 1.7f * sc, D3DCOLOR_ARGB(255, 143, 161, 184));

                            if (!verts.empty()) {
                                dev->DrawPrimitiveUP(
                                    D3DPT_TRIANGLELIST,
                                    static_cast<UINT>(verts.size() / 3),
                                    verts.data(),
                                    sizeof(ColorVertex));
                            }
                        }

                        dev->EndScene();
                    }
                    g_in_overlay_scene = false;

                    if (g_state_block) {
                        g_state_block->Apply();
                    }
                    if (prev_rt) {
                        dev->SetRenderTarget(0, prev_rt);
                        prev_rt->Release();
                    }
                    dev->SetDepthStencilSurface(prev_ds);
                    if (prev_ds) {
                        prev_ds->Release();
                    }
                }
                bb->Release();
            }
        }
    }
    const RECT src_all{0, 0, present_bb_w, present_bb_h};
    const RECT dst_screen{0, 0, host_w, host_h};
    return g_orig_present(dev, &src_all, &dst_screen, present_hwnd, nullptr);
}

HRESULT WINAPI hook_CreateDevice(
    IDirect3D9* d3d, UINT adapter, D3DDEVTYPE dev_type, HWND focus_hwnd,
    DWORD behavior_flags, D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out_dev) {
    if (focus_hwnd && IsWindow(focus_hwnd)) {
        g_device_hwnd = focus_hwnd;
    }
    if (pp) {
        if (pp->hDeviceWindow && IsWindow(pp->hDeviceWindow)) {
            g_device_hwnd = pp->hDeviceWindow;
        }
        pp->Windowed = TRUE;
        pp->FullScreen_RefreshRateInHz = 0;
        pp->SwapEffect = D3DSWAPEFFECT_DISCARD;
    }
    const HRESULT hr = g_orig_create_device(d3d, adapter, dev_type, focus_hwnd, behavior_flags, pp, out_dev);
    if (SUCCEEDED(hr) && out_dev && *out_dev && !g_device_hooked) {
        g_device_hooked = true;
        patch_vtable_slot(*out_dev, 16, reinterpret_cast<void*>(&hook_Reset), reinterpret_cast<void**>(&g_orig_reset));
        patch_vtable_slot(*out_dev, 17, reinterpret_cast<void*>(&hook_Present), reinterpret_cast<void**>(&g_orig_present));
        patch_vtable_slot(*out_dev, 42, reinterpret_cast<void*>(&hook_EndScene), reinterpret_cast<void**>(&g_orig_end_scene));
    }
    return hr;
}

IDirect3D9* WINAPI hook_Direct3DCreate9(UINT sdk_version) {
    IDirect3D9* d3d = g_orig_d3d_create9 ? g_orig_d3d_create9(sdk_version) : nullptr;
    if (d3d && !g_d3d9_hooked) {
        g_d3d9_hooked = true;
        patch_vtable_slot(d3d, 16, reinterpret_cast<void*>(&hook_CreateDevice), reinterpret_cast<void**>(&g_orig_create_device));
    }
    return d3d;
}

bool install_pe_d3d9_iat_hook(HMODULE exe) {
    if (!exe) {
        return false;
    }
    auto* base = reinterpret_cast<uint8_t*>(exe);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        return false;
    }
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) {
        return false;
    }
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (dir.VirtualAddress == 0 || dir.Size == 0) {
        return false;
    }
    auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
    for (; imp->Name != 0; ++imp) {
        const char* dll_name = reinterpret_cast<const char*>(base + imp->Name);
        if (_stricmp(dll_name, "d3d9.dll") != 0) {
            continue;
        }
        auto* orig_thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(
            base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        auto* iat_thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        for (; orig_thunk->u1.AddressOfData != 0; ++orig_thunk, ++iat_thunk) {
            if (IMAGE_SNAP_BY_ORDINAL(orig_thunk->u1.Ordinal)) {
                continue;
            }
            auto* by_name = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + orig_thunk->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(by_name->Name), "Direct3DCreate9") == 0) {
                void** slot = reinterpret_cast<void**>(&iat_thunk->u1.Function);
                DWORD old_prot = 0;
                if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_prot)) {
                    g_orig_d3d_create9 = reinterpret_cast<Direct3DCreate9Fn>(*slot);
                    *slot = reinterpret_cast<void*>(&hook_Direct3DCreate9);
                    VirtualProtect(slot, sizeof(void*), old_prot, &old_prot);
                    return true;
                }
            }
        }
    }
    return false;
}

} // namespace d3d9_overlay

// Konami HBHI input layout (25-byte ac_io_hbhi_ty_input_access array,
// verified from AMContra.exe 0x004cdf00..0x004ce156). Each byte is 1=pressed.
struct HbhiInputBuffer {
    uint8_t b[25];
};

HbhiInputBuffer g_input{};
uint32_t g_coin_stock[2] = {0, 0};
bool g_prev_coin = false;
bool g_initialized = false;
FILE* g_log = nullptr;
bool g_xinput_logged = false;
WORD g_last_logged_btns = 0;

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
using ExitProcessFn = void(WINAPI*)(UINT);
using PostQuitMessageFn = void(WINAPI*)(int);
using GetLocalTimeFn = void(WINAPI*)(LPSYSTEMTIME);
using GetSystemTimeAsFileTimeFn = void(WINAPI*)(LPFILETIME);
using AvsClockGetFn = uint32_t(__cdecl*)(void);
using AvsLocaltimeFn = void*(__cdecl*)(void*, uint32_t);

CreateFontAFn g_orig_CreateFontA = nullptr;
SelectObjectFn g_orig_SelectObject = nullptr;
CreateWindowExAFn g_orig_CreateWindowExA = nullptr;
SetWindowPosFn g_orig_SetWindowPos = nullptr;
ExitProcessFn g_orig_ExitProcess = nullptr;
PostQuitMessageFn g_orig_PostQuitMessage = nullptr;
GetLocalTimeFn g_orig_GetLocalTime = nullptr;
GetSystemTimeAsFileTimeFn g_orig_GetSystemTimeAsFileTime = nullptr;
AvsClockGetFn g_orig_avs_clock_get = nullptr;
AvsLocaltimeFn g_orig_avs_localtime = nullptr;
int g_gdi_null_logs = 0;

void WINAPI hook_PostQuitMessage(int exit_code) {
    char buf[160];
    std::snprintf(buf, sizeof(buf), "PostQuitMessage(code=%d) called from %p",
        exit_code, __builtin_return_address(0));
    shim_log(buf);
    if (g_orig_PostQuitMessage) {
        g_orig_PostQuitMessage(exit_code);
    }
}

void* __cdecl hook_avs_localtime(void* out_tm, uint32_t sec) {
    static bool logged = false;
    if (!logged) {
        logged = true;
        char buf[128];
        std::snprintf(buf, sizeof(buf), "avs_time_localtime_from_sec(sec=%u)", sec);
        shim_log(buf);
    }
    if (sec == 0 || sec > 1600000000u) {
        sec = 1434369600u; // 2015-06-15 12:00:00 UTC
    }
    return g_orig_avs_localtime ? g_orig_avs_localtime(out_tm, sec) : out_tm;
}

void WINAPI hook_GetSystemTimeAsFileTime(LPFILETIME ft) {
    if (!ft) {
        return;
    }
    // 2015-06-15 12:00:00 UTC expressed as Windows FILETIME (100ns ticks since 1601).
    SYSTEMTIME st{};
    st.wYear = 2015;
    st.wMonth = 6;
    st.wDay = 15;
    st.wHour = 12;
    SystemTimeToFileTime(&st, ft);
}

uint32_t __cdecl hook_avs_clock_get() {
    static bool logged = false;
    if (!logged) {
        logged = true;
        shim_log("avs_clock_get hooked -> returning 2015-06-15 (1434369600)");
    }
    return 1434369600u; // 2015-06-15 12:00:00 UTC
}

void WINAPI hook_GetLocalTime(LPSYSTEMTIME st) {
    if (!st) {
        return;
    }
    if (g_orig_GetLocalTime) {
        g_orig_GetLocalTime(st);
    }
    static bool logged = false;
    if (!logged) {
        logged = true;
        char buf[128];
        std::snprintf(buf, sizeof(buf), "GetLocalTime original=%04u-%02u-%02u",
            st->wYear, st->wMonth, st->wDay);
        shim_log(buf);
    }
    if (st->wYear < 2013 || st->wYear > 2020) {
        st->wYear = 2015;
    }
}

void WINAPI hook_ExitProcess(UINT code) {
    char buf[160];
    std::snprintf(buf, sizeof(buf), "ExitProcess(code=%u) called from %p",
        static_cast<unsigned int>(code), __builtin_return_address(0));
    shim_log(buf);
    g_orig_ExitProcess(code);
}

HWND WINAPI hook_CreateWindowExA(
    DWORD dwExStyle, LPCSTR lpClassName, LPCSTR lpWindowName, DWORD dwStyle,
    int X, int Y, int nWidth, int nHeight, HWND hWndParent, HMENU hMenu,
    HINSTANCE hInstance, LPVOID lpParam) {
    const bool is_amcontra =
        (lpClassName && reinterpret_cast<uintptr_t>(lpClassName) > 0xFFFF &&
         std::strstr(lpClassName, "AMCONTRA") != nullptr);
    const int sw = GetSystemMetrics(SM_CXSCREEN);
    const int sh = GetSystemMetrics(SM_CYSCREEN);
    const int target_w = (sw > 0) ? sw : 1280;
    const int target_h = (sh > 0) ? sh : 800;

    if (is_amcontra) {
        // Fit AMContra's borderless window exactly to the host display (e.g. 1280x800
        // on Steam Deck Gaming Mode) so DXVK scales the full backbuffer + both 4:3
        // bezels + centered Pause/Exit overlay without clipping the right/bottom edges.
        char buf[256];
        std::snprintf(buf, sizeof(buf),
            "CreateWindowExA('%s') clamping window %dx%d -> %dx%d borderless fullscreen",
            lpWindowName ? lpWindowName : "", nWidth, nHeight, target_w, target_h);
        shim_log(buf);
        dwExStyle = 0;
        dwStyle = WS_POPUP | WS_VISIBLE;
        X = 0;
        Y = 0;
        nWidth = target_w;
        nHeight = target_h;
    }
    HWND hwnd = g_orig_CreateWindowExA(
        dwExStyle, lpClassName, lpWindowName, dwStyle,
        X, Y, nWidth, nHeight, hWndParent, hMenu, hInstance, lpParam);
    if (is_amcontra) {
        g_main_hwnd = hwnd;
        const DWORD err = GetLastError();
        char buf[256];
        std::snprintf(buf, sizeof(buf),
            "CreateWindowExA('AMCONTRA') -> hwnd=%p isWin=%d lastErr=%lu style=%08lx ex=%08lx",
            static_cast<void*>(hwnd), IsWindow(hwnd) ? 1 : 0,
            static_cast<unsigned long>(err),
            static_cast<unsigned long>(dwStyle),
            static_cast<unsigned long>(dwExStyle));
        shim_log(buf);

        if (!IsWindow(hwnd)) {
            // If AMCONTRA's original WndProc/CreateWindowExA failed in Wine, create a
            // clean borderless fullscreen window so D3D9 can initialize and render.
            static bool registered = false;
            if (!registered) {
                WNDCLASSA wc{};
                wc.lpfnWndProc = DefWindowProcA;
                wc.hInstance = hInstance;
                wc.lpszClassName = "TeknuxContraWnd";
                RegisterClassA(&wc);
                registered = true;
            }
            hwnd = g_orig_CreateWindowExA(
                0, "TeknuxContraWnd", "Contra: Evolution",
                WS_POPUP | WS_VISIBLE, 0, 0, target_w, target_h,
                nullptr, nullptr, hInstance, nullptr);
            g_main_hwnd = hwnd;
            std::snprintf(buf, sizeof(buf),
                "Fallback window created -> hwnd=%p isWin=%d",
                static_cast<void*>(hwnd), IsWindow(hwnd) ? 1 : 0);
            shim_log(buf);
        }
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
    if (hWnd == g_main_hwnd) {
        const int sw = GetSystemMetrics(SM_CXSCREEN);
        const int sh = GetSystemMetrics(SM_CYSCREEN);
        const int target_w = (sw > 0) ? sw : 1280;
        const int target_h = (sh > 0) ? sh : 800;
        if (!(uFlags & SWP_NOMOVE)) {
            X = 0;
            Y = 0;
        }
        if (!(uFlags & SWP_NOSIZE) && (cx > target_w || cy > target_h)) {
            cx = target_w;
            cy = target_h;
        }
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

uint8_t __cdecl hook_is_key_held(uint32_t dik);
uint8_t __cdecl hook_is_key_triggered(uint32_t dik);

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
    const bool ok_exit = patch_iat(
        0x00557220u,
        reinterpret_cast<void*>(&hook_ExitProcess),
        reinterpret_cast<void**>(&g_orig_ExitProcess));
    const bool ok_pqm = patch_iat(
        0x00557334u,
        reinterpret_cast<void*>(&hook_PostQuitMessage),
        reinterpret_cast<void**>(&g_orig_PostQuitMessage));
    const bool ok_time = patch_iat(
        0x00557184u,
        reinterpret_cast<void*>(&hook_GetLocalTime),
        reinterpret_cast<void**>(&g_orig_GetLocalTime));
    const bool ok_ft = patch_iat(
        0x0055724Cu,
        reinterpret_cast<void*>(&hook_GetSystemTimeAsFileTime),
        reinterpret_cast<void**>(&g_orig_GetSystemTimeAsFileTime));
    const bool ok_avs_clk = patch_iat(
        0x005574C8u,
        reinterpret_cast<void*>(&hook_avs_clock_get),
        reinterpret_cast<void**>(&g_orig_avs_clock_get));
    const bool ok_avs_lt = patch_iat(
        0x005574C4u,
        reinterpret_cast<void*>(&hook_avs_localtime),
        reinterpret_cast<void**>(&g_orig_avs_localtime));
    const bool ok_d3d9 = d3d9_overlay::install_pe_d3d9_iat_hook(exe);

    char buf[352];
    std::snprintf(buf, sizeof(buf),
        "IAT hooks installed: Font=%d Sel=%d CWin=%d SWP=%d Exit=%d PQM=%d LT=%d FT=%d AVSClk=%d AVSLT=%d D3D9=%d",
        ok_font ? 1 : 0, ok_sel ? 1 : 0, ok_cwin ? 1 : 0, ok_swp ? 1 : 0,
        ok_exit ? 1 : 0, ok_pqm ? 1 : 0, ok_time ? 1 : 0, ok_ft ? 1 : 0,
        ok_avs_clk ? 1 : 0, ok_avs_lt ? 1 : 0, ok_d3d9 ? 1 : 0);
    shim_log(buf);

    // Helper: round integer up to next power of 2 clamped to [8, 1024],
    // matching AMContra.exe's 0x00434f00 texture-dimension logic.
    auto next_pow2_clamped = [](int v) -> int {
        if (v <= 8) return 8;
        if (v <= 16) return 16;
        if (v <= 32) return 32;
        if (v <= 64) return 64;
        if (v <= 128) return 128;
        if (v <= 256) return 256;
        if (v <= 512) return 512;
        return 1024;
    };
    (void)next_pow2_clamped;

    // Install clean C++ replacement at 0x00434f00 (thiscall: ECX=self,
    // stack: const char* str, WORD* out_wh; callee pops 8 bytes).
    auto compute_font_atlas_size = []() -> void* {
        struct FontCtx {
            void* vtbl;
            HDC hdc;
            HFONT font;
            int height;
        };
        struct Fn {
            static int __thiscall impl(FontCtx* self, const char* str, WORD* out_wh) {
                if (!self || !str || !out_wh) {
                    return 0;
                }
                const int len = static_cast<int>(std::strlen(str));
                if (len <= 0) {
                    return 0;
                }
                HDC hdc = self->hdc;
                HFONT font = self->font ? self->font : static_cast<HFONT>(GetStockObject(SYSTEM_FONT));
                HGDIOBJ old = SelectObject(hdc, font);

                SIZE sz{};
                GetTextExtentPoint32A(hdc, str, len, &sz);

                UINT ch = static_cast<unsigned char>(str[len - 1]);
                if (len >= 2 && static_cast<unsigned char>(str[len - 2]) >= 0x80) {
                    ch = (static_cast<unsigned int>(static_cast<unsigned char>(str[len - 2])) << 8) |
                         static_cast<unsigned int>(static_cast<unsigned char>(str[len - 1]));
                }
                ABC abc{};
                int extra = 0;
                if (GetCharABCWidthsA(hdc, ch, ch, &abc)) {
                    extra = (abc.abcC < 0) ? -abc.abcC : abc.abcC;
                }

                auto pow2 = [](int v) -> int {
                    if (v <= 8) return 8;
                    if (v <= 16) return 16;
                    if (v <= 32) return 32;
                    if (v <= 64) return 64;
                    if (v <= 128) return 128;
                    if (v <= 256) return 256;
                    if (v <= 512) return 512;
                    return 1024;
                };

                const int tex_w = pow2(static_cast<int>(sz.cx) + extra);
                const int tex_h = pow2(self->height);
                self->height = tex_h;

                out_wh[0] = static_cast<WORD>(tex_w);
                out_wh[1] = static_cast<WORD>(tex_h);

                SelectObject(hdc, old);
                return 0;
            }
        };
        return reinterpret_cast<void*>(&Fn::impl);
    };

    auto* font_fn = reinterpret_cast<uint8_t*>(0x00434F00u);
    DWORD old_prot = 0;
    if (VirtualProtect(font_fn, 5, PAGE_EXECUTE_READWRITE, &old_prot)) {
        const uintptr_t dst = reinterpret_cast<uintptr_t>(compute_font_atlas_size());
        const uintptr_t src = reinterpret_cast<uintptr_t>(font_fn);
        const int32_t rel = static_cast<int32_t>(dst - (src + 5));
        font_fn[0] = 0xE9; // JMP rel32
        std::memcpy(font_fn + 1, &rel, sizeof(rel));
        VirtualProtect(font_fn, 5, old_prot, &old_prot);
        shim_log("Hooked 0x00434f00 with clean C++ font-atlas size calculator");
    }

    // Hook AMContra.exe's DirectInput key query functions so Steam Deck XInput
    // buttons (A/B/X/Y, D-Pad, Left Stick, Start, Select/Coin, L3+R3) work
    // seamlessly alongside keyboard input with zero dropped edges.
    auto install_jmp5 = [](uintptr_t src_addr, void* dst_fn) -> bool {
        auto* src = reinterpret_cast<uint8_t*>(src_addr);
        DWORD prot = 0;
        if (!VirtualProtect(src, 5, PAGE_EXECUTE_READWRITE, &prot)) return false;
        const int32_t rel = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(dst_fn) - (src_addr + 5));
        src[0] = 0xE9;
        std::memcpy(src + 1, &rel, sizeof(rel));
        VirtualProtect(src, 5, prot, &prot);
        return true;
    };
    const bool ok_kh = install_jmp5(0x0043A960u, reinterpret_cast<void*>(&hook_is_key_held));
    const bool ok_kt = install_jmp5(0x0043A9A0u, reinterpret_cast<void*>(&hook_is_key_triggered));
    {
        char kbuf[128];
        std::snprintf(kbuf, sizeof(kbuf), "Input hooks installed: KeyHeld=%d KeyTrig=%d",
            ok_kh ? 1 : 0, ok_kt ? 1 : 0);
        shim_log(kbuf);
    }

    // Bypass DATACHK5 (5-2503-0000: "The clock is un-setting up.") check on
    // testmode.dat[0x36] at 0x00446192 (75 13 jne -> EB 13 jmp) for offline boot.
    auto* clk_chk = reinterpret_cast<uint8_t*>(0x00446192u);
    if (VirtualProtect(clk_chk, 2, PAGE_EXECUTE_READWRITE, &old_prot)) {
        if (clk_chk[0] == 0x75 && clk_chk[1] == 0x13) {
            clk_chk[0] = 0xEB;
            shim_log("Bypassed DATACHK5 clock-setup flag check at 0x00446192");
        } else {
            char cbuf[128];
            std::snprintf(cbuf, sizeof(cbuf),
                "0x00446192 unexpected bytes: %02x %02x", clk_chk[0], clk_chk[1]);
            shim_log(cbuf);
        }
        VirtualProtect(clk_chk, 2, old_prot, &old_prot);
    }
}

LONG WINAPI shim_vectored_handler(PEXCEPTION_POINTERS ep) {
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_ACCESS_VIOLATION) {
        auto* ctx = ep->ContextRecord;
        // Guard known AMContra.exe 0x0043506d GDI font-size NULL write by
        // jumping cleanly to the function epilogue (0x0043507f: pop/ret 8).
        if (ctx->Eip == 0x0043506Du && ctx->Eax == 0) {
            ctx->Eip = 0x0043507Fu;
            shim_log("VEH cleanly exited 0x00434f00 epilogue");
            return EXCEPTION_CONTINUE_EXECUTION;
        }
        static int s_av_count = 0;
        if (s_av_count < 8) {
            ++s_av_count;
            const ULONG_PTR access_type = ep->ExceptionRecord->ExceptionInformation[0];
            const ULONG_PTR fault_addr = ep->ExceptionRecord->ExceptionInformation[1];
            char buf[256];
            std::snprintf(buf, sizeof(buf),
                "VEH AV #%d: eip=%08lx eax=%08lx ebx=%08lx ecx=%08lx edx=%08lx esi=%08lx edi=%08lx op=%lu addr=%08lx",
                s_av_count,
                static_cast<unsigned long>(ctx->Eip),
                static_cast<unsigned long>(ctx->Eax),
                static_cast<unsigned long>(ctx->Ebx),
                static_cast<unsigned long>(ctx->Ecx),
                static_cast<unsigned long>(ctx->Edx),
                static_cast<unsigned long>(ctx->Esi),
                static_cast<unsigned long>(ctx->Edi),
                static_cast<unsigned long>(access_type),
                static_cast<unsigned long>(fault_addr));
            shim_log(buf);
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// ---------------------------------------------------------------------------
// Clean-room XInput -> AMContra.exe DirectInput key-query hooks.
// AMContra.exe reads player input via two __cdecl helpers:
//   0x0043a960 bool is_key_held(uint32_t dik)
//   0x0043a9a0 bool is_key_triggered(uint32_t dik)
// backed by the 256-bit keyboard buffers at 0x005e1570 + 0x3C (cur) / +0x5C (prev).
// Mapping verified from AMContra.exe table 0x0055cea8:
//   P1: W(0x11) S(0x1F) A(0x1E) D(0x20) U(0x16) J(0x24) K(0x25) I(0x17) ENTER(0x1C)
//   SYS: SPACE(0x39)=Coin, F1(0x3B)=Test
// ---------------------------------------------------------------------------
volatile LONG g_pad_held_bits = 0;
volatile LONG g_pad_trig_pending = 0;

enum PadMask : LONG {
    kPmUp     = 1 << 0,
    kPmDown   = 1 << 1,
    kPmLeft   = 1 << 2,
    kPmRight  = 1 << 3,
    kPmShot   = 1 << 4, // X -> J (0x24)
    kPmJump   = 1 << 5, // A -> K (0x25)
    kPmSelect = 1 << 6, // B -> U (0x16)
    kPmSpec   = 1 << 7, // Y -> I (0x17)
    kPmStart  = 1 << 8, // Menu -> ENTER (0x1C)
    kPmCoin   = 1 << 9, // View -> SPACE (0x39)
    kPmTest   = 1 << 10 // L3+R3 -> F1 (0x3B)
};

LONG dik_to_pad_mask(uint32_t dik) {
    switch (dik) {
        case 0x11: case 0xC8: return kPmUp;     // W / Up
        case 0x1F: case 0xD0: return kPmDown;   // S / Down
        case 0x1E: case 0xCB: return kPmLeft;   // A / Left
        case 0x20: case 0xCD: return kPmRight;  // D / Right
        case 0x24: return kPmShot;              // J
        case 0x25: return kPmJump;              // K
        case 0x16: return kPmSelect;            // U
        case 0x17: return kPmSpec;              // I
        case 0x1C: return kPmStart;             // Enter
        case 0x39: return kPmCoin;              // Space (Coin)
        case 0x3B: return kPmTest;              // F1 (Test)
        default:   return 0;
    }
}

uint8_t __cdecl hook_is_key_held(uint32_t dik) {
    if (dik >= 0xFF) return 0;
    const uint8_t* mgr = reinterpret_cast<const uint8_t*>(0x005E1570u);
    const bool di_held = ((mgr[0x3C + (dik >> 3)] >> (dik & 7)) & 1) != 0;
    const LONG mask = dik_to_pad_mask(dik);
    const bool pad_held = mask && ((g_pad_held_bits & mask) != 0);
    return (di_held || pad_held) ? 1 : 0;
}

uint8_t __cdecl hook_is_key_triggered(uint32_t dik) {
    if (dik >= 0xFF) return 0;
    const uint8_t* mgr = reinterpret_cast<const uint8_t*>(0x005E1570u);
    const uint8_t bit = static_cast<uint8_t>(1u << (dik & 7));
    const bool di_trig = (mgr[0x3C + (dik >> 3)] & bit) != 0 &&
                         (mgr[0x5C + (dik >> 3)] & bit) == 0;
    const LONG mask = dik_to_pad_mask(dik);
    bool pad_trig = false;
    if (mask) {
        const LONG prev = InterlockedAnd(&g_pad_trig_pending, ~mask);
        pad_trig = (prev & mask) != 0;
    }
    return (di_trig || pad_trig) ? 1 : 0;
}

bool read_key(int vk) {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

DWORD WINAPI exit_confirm_thread_proc(LPVOID);

void poll_inputs() {
    std::memset(&g_input, 0, sizeof(g_input));

    XINPUT_STATE state{};
    const DWORD xres = XInputGetState(0, &state);
    const bool has_pad = (xres == ERROR_SUCCESS);
    if (!g_xinput_logged) {
        g_xinput_logged = true;
        char xbuf[128];
        std::snprintf(xbuf, sizeof(xbuf), "XInputGetState(0) -> %lu (has_pad=%d)",
            static_cast<unsigned long>(xres), has_pad ? 1 : 0);
        shim_log(xbuf);
    }
    const WORD btns = has_pad ? state.Gamepad.wButtons : 0;
    const SHORT lx = has_pad ? state.Gamepad.sThumbLX : 0;
    const SHORT ly = has_pad ? state.Gamepad.sThumbLY : 0;

    if (btns != g_last_logged_btns) {
        g_last_logged_btns = btns;
        char bbuf[128];
        std::snprintf(bbuf, sizeof(bbuf), "XInput buttons=0x%04x lx=%d ly=%d",
            static_cast<unsigned int>(btns), static_cast<int>(lx), static_cast<int>(ly));
        shim_log(bbuf);
    }

    constexpr SHORT kDeadzone = 12000;

    // In-framebuffer Teknux Penguin Pause / Exit overlay (L1 + R1 or ESC).
    // Rate-limited and debounced so concurrent calls from input_pump_thread_proc
    // and ac_io_hbhi_update never drop or double-fire button edges.
    static DWORD s_last_overlay_tick = 0;
    static DWORD s_overlay_opened_ms = 0;
    static WORD  s_prev_overlay_btns = 0;
    static bool  s_prev_enter_key    = false;
    static bool  s_combo_latched     = false;

    const DWORD now_ms = GetTickCount();
    if (now_ms - s_last_overlay_tick >= 14) {
        s_last_overlay_tick = now_ms;
        const WORD btn_edge = static_cast<WORD>(btns & ~s_prev_overlay_btns);
        s_prev_overlay_btns = btns;
        const bool enter_now = read_key(VK_RETURN);
        const bool enter_edge = enter_now && !s_prev_enter_key;
        s_prev_enter_key = enter_now;

        const bool exit_combo =
            ((btns & (kPadL1 | kPadR1)) == (kPadL1 | kPadR1)) || read_key(VK_ESCAPE);
        if (exit_combo && !s_combo_latched) {
            s_combo_latched = true;
            if (InterlockedCompareExchange(&g_exit_dialog_open, 1, 0) == 0) {
                InterlockedExchange(&g_exit_overlay_selected, 1); // Default to Cancel
                s_overlay_opened_ms = now_ms;
                shim_log("Opened in-framebuffer D3D9 Pause/Exit overlay (L1+R1 / ESC)");
            } else {
                InterlockedExchange(&g_exit_dialog_open, 0);
            }
        } else if (!exit_combo) {
            s_combo_latched = false;
        }

        if (InterlockedCompareExchange(&g_exit_dialog_open, 1, 1) != 0) {
            if ((btns & kPadLeft) || lx < -18000 || read_key(VK_LEFT)) {
                InterlockedExchange(&g_exit_overlay_selected, 0);
            } else if ((btns & kPadRight) || lx > 18000 || read_key(VK_RIGHT)) {
                InterlockedExchange(&g_exit_overlay_selected, 1);
            }

            // 200 ms debounce prevents accidental confirm while releasing L1+R1.
            if (now_ms - s_overlay_opened_ms >= 200) {
                if ((btn_edge & kPadA) || enter_edge) {
                    if (InterlockedCompareExchange(&g_exit_overlay_selected, 0, 0) == 0) {
                        shim_log("User confirmed Exit Game from D3D9 overlay -> terminating cleanly");
                        TerminateProcess(GetCurrentProcess(), 0);
                    } else {
                        InterlockedExchange(&g_exit_dialog_open, 0);
                    }
                } else if (btn_edge & kPadB) {
                    InterlockedExchange(&g_exit_dialog_open, 0);
                }
            }
        }
    }

    if (InterlockedCompareExchange(&g_exit_dialog_open, 1, 1) != 0) {
        // Suppress gameplay inputs cleanly while Pause/Exit overlay is open.
        std::memset(&g_input, 0, sizeof(g_input));
        InterlockedExchange(&g_pad_held_bits, 0);
        InterlockedExchange(&g_pad_trig_pending, 0);
        return;
    }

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

    // P1 arcade HBHI mapping (AMContra.exe 0x004cdf84..0x004ce156):
    //   0=Start, 1=Up, 2=Down, 3=Left, 4=Right, 5=Shot, 6=Jump, 7=Select
    //   20=Coin1, 21=Coin2, 22=Service, 24=Test
    if (start)  g_input.b[0] = 1;
    if (right)  g_input.b[1] = 1;
    if (left)   g_input.b[2] = 1;
    if (down)   g_input.b[3] = 1;
    if (up)     g_input.b[4] = 1;
    if (shoot)  g_input.b[5] = 1;
    if (jump)   g_input.b[6] = 1;
    if (select) g_input.b[7] = 1;

    if (coin)   g_input.b[20] = 1;
    if (test)   g_input.b[24] = 1;

    // Update global XInput -> DIK state for 0x0043a960 / 0x0043a9a0 hooks.
    LONG cur_mask = 0;
    if (up)     cur_mask |= kPmUp;
    if (down)   cur_mask |= kPmDown;
    if (left)   cur_mask |= kPmLeft;
    if (right)  cur_mask |= kPmRight;
    if (shoot)  cur_mask |= kPmShot;
    if (jump)   cur_mask |= kPmJump;
    if (select) cur_mask |= kPmSelect;
    if (btns & kPadY) cur_mask |= kPmSpec;
    if (start)  cur_mask |= kPmStart;
    if (coin)   cur_mask |= kPmCoin;
    if (test)   cur_mask |= kPmTest;

    const LONG prev_mask = InterlockedExchange(&g_pad_held_bits, cur_mask);
    const LONG rising = cur_mask & ~prev_mask;
    if (rising) {
        InterlockedOr(&g_pad_trig_pending, rising);
    }

    // Rising-edge coin insertion increments local coin stock (View/Back or key 5).
    static int free_play_env = -1;
    if (free_play_env < 0) {
        char env_buf[8]{};
        const DWORD len = GetEnvironmentVariableA("TEKNUX_FREEPLAY", env_buf, sizeof(env_buf));
        free_play_env = (len > 0 && env_buf[0] == '1') ? 1 : 0;
    }
    if (free_play_env && g_coin_stock[0] == 0) {
        g_coin_stock[0] = 9;
    }
    if (coin && !g_prev_coin) {
        g_coin_stock[0] += 1;
        shim_log("Coin inserted (P1)");
    }
    g_prev_coin = coin;
}

volatile LONG g_input_thread_run = 1;

// ---------------------------------------------------------------------------
// Custom Teknux Penguin themed Pause / Exit modal dialog (Win32 + XInput)
// Colors match the launcher: #0F141C bg, #151C26 card, #E01A22 red, #1BA1E2 blue.
// ---------------------------------------------------------------------------
namespace pause_dlg {

constexpr int kWinW = 460;
constexpr int kWinH = 220;
constexpr int kBtnW = 160;
constexpr int kBtnH = 44;

constexpr COLORREF kBgDark   = RGB(0x0F, 0x14, 0x1C);
constexpr COLORREF kCardBg   = RGB(0x15, 0x1C, 0x26);
constexpr COLORREF kBorder   = RGB(0x2B, 0x35, 0x48);
constexpr COLORREF kRed      = RGB(0xE0, 0x1A, 0x22);
constexpr COLORREF kRedHi    = RGB(0xFF, 0x2E, 0x37);
constexpr COLORREF kBlue     = RGB(0x1B, 0xA1, 0xE2);
constexpr COLORREF kBlueHi   = RGB(0x38, 0xB9, 0xF7);
constexpr COLORREF kWhite    = RGB(0xF2, 0xF6, 0xFA);
constexpr COLORREF kMuted    = RGB(0x9F, 0xB0, 0xC4);

int g_selected = 1; // 0 = Exit Game, 1 = Cancel (safe default)
int g_result = -1;  // -1 = running, 0 = Cancel, 1 = Exit Game
bool g_done = false;

RECT exit_btn_rect() {
    return {60, 146, 60 + kBtnW, 146 + kBtnH};
}

RECT cancel_btn_rect() {
    return {kWinW - 60 - kBtnW, 146, kWinW - 60, 146 + kBtnH};
}

void draw_button(HDC hdc, const RECT& r, const char* label, COLORREF fill, COLORREF ring, bool selected, HFONT font) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, selected ? 3 : 1, ring);
    HGDIOBJ old_br = SelectObject(hdc, br);
    HGDIOBJ old_pen = SelectObject(hdc, pen);
    RoundRect(hdc, r.left, r.top, r.right, r.bottom, 10, 10);
    SelectObject(hdc, old_br);
    SelectObject(hdc, old_pen);
    DeleteObject(br);
    DeleteObject(pen);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, kWhite);
    HGDIOBJ old_font = SelectObject(hdc, font);
    RECT tr = r;
    DrawTextA(hdc, label, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, old_font);
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);

            RECT full{0, 0, kWinW, kWinH};
            HBRUSH bg_br = CreateSolidBrush(kBgDark);
            FillRect(hdc, &full, bg_br);
            DeleteObject(bg_br);

            RECT card{6, 6, kWinW - 6, kWinH - 6};
            HBRUSH card_br = CreateSolidBrush(kCardBg);
            HPEN border_pen = CreatePen(PS_SOLID, 1, kBorder);
            HGDIOBJ old_br = SelectObject(hdc, card_br);
            HGDIOBJ old_pen = SelectObject(hdc, border_pen);
            RoundRect(hdc, card.left, card.top, card.right, card.bottom, 12, 12);
            SelectObject(hdc, old_br);
            SelectObject(hdc, old_pen);
            DeleteObject(card_br);
            DeleteObject(border_pen);

            // Top red & bottom blue brand bars
            RECT top_bar{14, 6, kWinW - 14, 10};
            HBRUSH red_br = CreateSolidBrush(kRed);
            FillRect(hdc, &top_bar, red_br);
            DeleteObject(red_br);

            RECT bot_bar{14, kWinH - 9, kWinW - 14, kWinH - 6};
            HBRUSH blue_br = CreateSolidBrush(kBlue);
            FillRect(hdc, &bot_bar, blue_br);
            DeleteObject(blue_br);

            HFONT title_font = CreateFontA(-22, 0, 0, 0, FW_BOLD, 0, 0, 0,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
            HFONT body_font = CreateFontA(-16, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
            HFONT btn_font = CreateFontA(-16, 0, 0, 0, FW_BOLD, 0, 0, 0,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");

            SetBkMode(hdc, TRANSPARENT);
            HGDIOBJ old_font = SelectObject(hdc, title_font);
            SetTextColor(hdc, kWhite);
            RECT tr{24, 28, kWinW - 24, 60};
            DrawTextA(hdc, "TEKNUX PENGUIN", -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            SelectObject(hdc, body_font);
            SetTextColor(hdc, kMuted);
            RECT br_txt{24, 72, kWinW - 24, 120};
            DrawTextA(hdc, "Game Paused\nExit Contra: Evolution?", -1, &br_txt,
                DT_CENTER | DT_WORDBREAK);
            SelectObject(hdc, old_font);

            draw_button(hdc, exit_btn_rect(), "Exit Game",
                g_selected == 0 ? kRedHi : kRed,
                g_selected == 0 ? kWhite : kRed,
                g_selected == 0, btn_font);
            draw_button(hdc, cancel_btn_rect(), "Cancel",
                g_selected == 1 ? kBlueHi : kBlue,
                g_selected == 1 ? kWhite : kBlue,
                g_selected == 1, btn_font);

            DeleteObject(title_font);
            DeleteObject(body_font);
            DeleteObject(btn_font);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            const RECT er = exit_btn_rect();
            const RECT cr = cancel_btn_rect();
            if (PtInRect(&er, pt)) {
                g_result = 1;
                g_done = true;
                DestroyWindow(hwnd);
            } else if (PtInRect(&cr, pt)) {
                g_result = 0;
                g_done = true;
                DestroyWindow(hwnd);
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_LEFT || wp == 'A') {
                g_selected = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (wp == VK_RIGHT || wp == 'D') {
                g_selected = 1;
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (wp == VK_RETURN) {
                g_result = (g_selected == 0) ? 1 : 0;
                g_done = true;
                DestroyWindow(hwnd);
            } else if (wp == VK_ESCAPE) {
                g_result = 0;
                g_done = true;
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_CLOSE:
            g_result = 0;
            g_done = true;
            DestroyWindow(hwnd);
            return 0;
        default:
            return DefWindowProcA(hwnd, msg, wp, lp);
    }
}

bool show_themed_pause_dialog() {
    static bool registered = false;
    HINSTANCE hinst = GetModuleHandleA(nullptr);
    if (!registered) {
        WNDCLASSA wc{};
        wc.lpfnWndProc = wnd_proc;
        wc.hInstance = hinst;
        wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
        wc.lpszClassName = "TeknuxPauseDlg";
        RegisterClassA(&wc);
        registered = true;
    }

    g_selected = 1; // Default to Cancel for safety
    g_result = -1;
    g_done = false;

    const int sw = GetSystemMetrics(SM_CXSCREEN);
    const int sh = GetSystemMetrics(SM_CYSCREEN);
    const int px = (sw > kWinW) ? (sw - kWinW) / 2 : 0;
    const int py = (sh > kWinH) ? (sh - kWinH) / 2 : 0;

    HWND hwnd = CreateWindowExA(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        "TeknuxPauseDlg", "Teknux Penguin",
        WS_POPUP | WS_VISIBLE,
        px, py, kWinW, kWinH,
        nullptr, nullptr, hinst, nullptr);
    if (!hwnd) {
        return false;
    }
    SetForegroundWindow(hwnd);

    // Track previous XInput button state so holding L1+R1 doesn't trigger confirm.
    WORD prev_btns = 0;
    {
        XINPUT_STATE st{};
        if (XInputGetState(0, &st) == ERROR_SUCCESS) prev_btns = st.Gamepad.wButtons;
    }

    while (!g_done) {
        MSG msg{};
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }

        XINPUT_STATE st{};
        if (XInputGetState(0, &st) == ERROR_SUCCESS) {
            const WORD b = st.Gamepad.wButtons;
            const WORD edge = static_cast<WORD>(b & ~prev_btns);
            const SHORT lx = st.Gamepad.sThumbLX;
            if ((edge & kPadLeft) || lx < -18000) {
                if (g_selected != 0) {
                    g_selected = 0;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            } else if ((edge & kPadRight) || lx > 18000) {
                if (g_selected != 1) {
                    g_selected = 1;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            } else if (edge & kPadA) {
                g_result = (g_selected == 0) ? 1 : 0;
                g_done = true;
                DestroyWindow(hwnd);
            } else if (edge & kPadB) {
                g_result = 0;
                g_done = true;
                DestroyWindow(hwnd);
            }
            prev_btns = b;
        }
        Sleep(16);
    }

    return g_result == 1;
}

} // namespace pause_dlg

DWORD WINAPI exit_confirm_thread_proc(LPVOID) {
    const DWORD pid = GetCurrentProcessId();
    const DWORD self_tid = GetCurrentThreadId();
    std::vector<HANDLE> suspended_threads;

    // Suspend all other threads in the process so gameplay pauses cleanly
    // while the themed confirmation dialog is open.
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        THREADENTRY32 te{};
        te.dwSize = sizeof(te);
        if (Thread32First(snap, &te)) {
            do {
                if (te.th32OwnerProcessID == pid && te.th32ThreadID != self_tid) {
                    HANDLE th = OpenThread(THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID);
                    if (th) {
                        if (SuspendThread(th) != static_cast<DWORD>(-1)) {
                            suspended_threads.push_back(th);
                        } else {
                            CloseHandle(th);
                        }
                    }
                }
            } while (Thread32Next(snap, &te));
        }
        CloseHandle(snap);
    }

    const bool confirmed_exit = pause_dlg::show_themed_pause_dialog();

    // Resume all paused threads before exiting or returning to gameplay.
    for (HANDLE th : suspended_threads) {
        ResumeThread(th);
        CloseHandle(th);
    }

    if (confirmed_exit) {
        shim_log("User confirmed exit from themed pause dialog");
        HWND owner = (g_main_hwnd && IsWindow(g_main_hwnd)) ? g_main_hwnd : nullptr;
        if (owner) {
            PostMessageA(owner, WM_CLOSE, 0, 0);
        } else {
            ExitProcess(0);
        }
    } else {
        shim_log("User resumed game from themed pause dialog");
    }
    InterlockedExchange(&g_exit_dialog_open, 0);
    return 0;
}

DWORD WINAPI input_pump_thread_proc(LPVOID) {
    uint8_t prev_slots[23]{};
    int diag_ticks = 0;

    while (InterlockedCompareExchange(&g_input_thread_run, 1, 1) == 1) {
        Sleep(16); // ~60 Hz arcade polling

        if (reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr)) != 0x00400000u) {
            break;
        }

        poll_inputs();

        auto* ac_obj = *reinterpret_cast<uint8_t**>(0x005E22A0u);
        if (!ac_obj) {
            continue;
        }

        // Map 25-byte HBHI buffer directly into AMContra.exe's 23-slot button
        // table (0xda=held, 0xf1=previous, 0xac=rising-edge trigger), matching
        // AMContra.exe 0x004cdf54..0x004ce1a9.
        uint8_t cur[23]{};
        cur[0]  = g_input.b[0];   // 0xda: Start
        cur[1]  = g_input.b[3];   // 0xdb: Down
        cur[2]  = g_input.b[2];   // 0xdc: Left
        cur[3]  = g_input.b[4];   // 0xdd: Up
        cur[4]  = g_input.b[1];   // 0xde: Right
        cur[5]  = g_input.b[5];   // 0xdf: Shot
        cur[6]  = g_input.b[6];   // 0xe0: Jump
        cur[7]  = g_input.b[7];   // 0xe1: Select
        cur[20] = g_input.b[24];  // 0xee: Test
        cur[21] = g_input.b[22];  // 0xef: Service
        cur[22] = g_input.b[20];  // 0xf0: Coin 1

        for (int i = 0; i < 23; ++i) {
            ac_obj[0xF1 + i] = prev_slots[i];
            ac_obj[0xDA + i] = cur[i];
            ac_obj[0xAC + i] = (cur[i] != 0 && prev_slots[i] == 0) ? 1 : 0;
            prev_slots[i] = cur[i];
        }

        // Periodic startup diagnostics (first ~10 seconds).
        if (++diag_ticks % 125 == 0 && diag_ticks <= 625) {
            const uint32_t state = *reinterpret_cast<uint32_t*>(ac_obj + 8);
            const uint8_t skip_io = *reinterpret_cast<uint8_t*>(0x005E22A4u);
            char buf[200];
            std::snprintf(buf, sizeof(buf),
                "PUMP t=%ds: ac_obj=%p state=%u skip=%u last_btns=0x%04x coins=%u",
                diag_ticks / 62, static_cast<void*>(ac_obj), state, skip_io,
                static_cast<unsigned int>(g_last_logged_btns), g_coin_stock[0]);
            shim_log(buf);
        }
    }
    return 0;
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
    static bool logged = false;
    if (!logged) {
        logged = true;
        shim_log("ac_io_update FIRST CALL!");
    }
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
    static bool logged = false;
    if (!logged) {
        logged = true;
        shim_log("ac_io_hbhi_update_control_status_buffer FIRST CALL!");
    }
    poll_inputs();
    return true;
}

void __cdecl shim_ac_io_hbhi_get_control_status_buffer(void* out_buf) {
    static bool logged = false;
    if (!logged) {
        logged = true;
        shim_log("ac_io_hbhi_get_control_status_buffer FIRST CALL!");
    }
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
        AddVectoredExceptionHandler(1, shim_vectored_handler);
        install_gdi_font_hooks();
        HANDLE th = CreateThread(nullptr, 0, input_pump_thread_proc, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
    } else if (reason == DLL_PROCESS_DETACH) {
        InterlockedExchange(&g_input_thread_run, 0);
        if (g_log) {
            shim_log("libacio.dll detached");
            std::fclose(g_log);
            g_log = nullptr;
        }
    }
    return TRUE;
}

} // extern "C"
