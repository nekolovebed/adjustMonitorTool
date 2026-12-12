#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "tray.h"

#include <windowsx.h>
#include "brightness.h"
#include "gfx.h"
#include "settings.h"

#include <shellapi.h>
#include <shellscalingapi.h>
#include <cmath>
#include <cwchar>
#include <string>

namespace {

static const wchar_t* kMenuClass = L"LumaMenuWnd";
static constexpr float kMenuW = 224.f;
static constexpr float kHeaderH = 44.f;
static constexpr float kItemH = 34.f;
static constexpr float kSepH = 9.f;
static constexpr float kPadY = 6.f;

struct MenuEntry {
    int cmd;  // 0 = separator
    const wchar_t* glyph;
    const wchar_t* label;
    bool danger;
};

static const MenuEntry kEntries[] = {
    {TRAY_SHOW_MAIN, Icon::Window, L"显示主界面", false},
    {TRAY_SHOW_OSD, Icon::Brightness, L"打开亮度浮层", false},
    {0, nullptr, nullptr, false},
    {TRAY_BRIGHT_UP, Icon::Add, nullptr, false},    // Dynamic label: 提高亮度 (+5%)
    {TRAY_BRIGHT_DN, Icon::Remove, nullptr, false}, // Dynamic label: 降低亮度 (-5%)
    {TRAY_REFRESH, Icon::Refresh, L"重新扫描显示器", false},
    {0, nullptr, nullptr, false},
    {TRAY_SETTINGS, Icon::Settings, L"设置", false},
    {TRAY_EXIT, Icon::Power, L"退出 Luma", true},
};

static constexpr int kEntryCount = static_cast<int>(sizeof(kEntries) / sizeof(kEntries[0]));

HWND g_menu = nullptr;
Surface g_surf;
bool g_acrylic = false;
float g_scale = 1.f;
int g_hover = -1;
NOTIFYICONDATAW g_nid{};
bool g_trayAdded = false;
TrayCmdCallback g_onCmd = nullptr;

static float MenuTotalHeight() {
    float h = kHeaderH + kPadY;
    for (int i = 0; i < kEntryCount; ++i) h += (kEntries[i].cmd == 0 ? kSepH : kItemH);
    return h + kPadY;
}

static float ItemTop(int idx) {
    float y = kHeaderH + kPadY;
    for (int i = 0; i < idx; ++i) y += (kEntries[i].cmd == 0 ? kSepH : kItemH);
    return y;
}

static int HitEntry(float y) {
    for (int i = 0; i < kEntryCount; ++i) {
        float t = ItemTop(i);
        float hh = (kEntries[i].cmd == 0 ? kSepH : kItemH);
        if (y >= t && y < t + hh) return kEntries[i].cmd == 0 ? -1 : i;
    }
    return -1;
}

static std::wstring EntryText(int idx) {
    if (kEntries[idx].cmd == TRAY_BRIGHT_UP) {
        return L"提高亮度 (+" + std::to_wstring(g_set.step) + L"%)";
    }
    if (kEntries[idx].cmd == TRAY_BRIGHT_DN) {
        return L"降低亮度 (-" + std::to_wstring(g_set.step) + L"%)";
    }
    return kEntries[idx].label ? kEntries[idx].label : L"";
}

static std::wstring HeaderSubtitle() {
    auto list = BrightSnapshot();
    int pct = BrightGetTargetPercent(g_set.osdSel);
    std::wstring target = L"全部显示器";
    if (g_set.osdSel >= 0 && g_set.osdSel < static_cast<int>(list.size())) {
        target = list[g_set.osdSel].name;
    } else if (list.size() == 1) {
        target = list[0].name;
    } else if (list.empty()) {
        return L"未检测到显示器";
    }
    return std::to_wstring(pct) + L"% · " + target;
}

static void RenderMenu() {
    if (!BindSurface(g_surf)) return;
    float w = kMenuW;
    float h = MenuTotalHeight();

    g_gfx.dc->BeginDraw();
    D2D1_COLOR_F clear = {0.f, 0.f, 0.f, 0.f};
    g_gfx.dc->Clear(&clear);

    if (g_acrylic) {
        g_gfx.brush->SetColor(g_theme.menuTint);
        g_gfx.dc->FillRectangle({0.f, 0.f, w, h}, g_gfx.brush);
        StrokeRound({0.5f, 0.5f, w - 0.5f, h - 0.5f}, 8.f, g_theme.osdBorder, 1.f);
    } else {
        FillRound({0.f, 0.f, w, h}, 8.f, g_theme.menuFallback);
        StrokeRound({0.5f, 0.5f, w - 0.5f, h - 0.5f}, 8.f, g_theme.osdBorder, 1.f);
    }

    // Top compact status header
    DrawGlyph(Icon::Brightness, g_gfx.tfIcon14, {12.f, 8.f, 36.f, 36.f}, g_theme.accent);
    DrawTextIn(L"Luma", g_gfx.tfBodyStrong, {40.f, 6.f, w - 12.f, 24.f}, g_theme.text);
    std::wstring sub = HeaderSubtitle();
    DrawTextIn(sub.c_str(), g_gfx.tfCaption, {40.f, 23.f, w - 12.f, 39.f}, g_theme.textFaint);

    g_gfx.brush->SetColor(g_theme.divider);
    g_gfx.dc->DrawLine({10.f, kHeaderH}, {w - 10.f, kHeaderH}, g_gfx.brush, 1.f);

    for (int i = 0; i < kEntryCount; ++i) {
        float t = ItemTop(i);
        if (kEntries[i].cmd == 0) {
            g_gfx.brush->SetColor(g_theme.divider);
            g_gfx.dc->DrawLine({10.f, t + kSepH * 0.5f}, {w - 10.f, t + kSepH * 0.5f}, g_gfx.brush, 1.f);
            continue;
        }
        bool hov = (g_hover == i);
        D2D1_RECT_F r = {6.f, t + 1.f, w - 6.f, t + kItemH - 1.f};
        if (hov) {
            D2D1_COLOR_F hcol = kEntries[i].danger ? WithAlpha(g_theme.danger, 0.16f) : g_theme.subtleHover;
            FillRound(r, 6.f, hcol);
        }
        D2D1_COLOR_F icCol = kEntries[i].danger ? (hov ? g_theme.danger : g_theme.textDim) : g_theme.textDim;
        D2D1_COLOR_F txCol = kEntries[i].danger ? (hov ? g_theme.danger : g_theme.text) : g_theme.text;
        DrawGlyph(kEntries[i].glyph, g_gfx.tfIcon14, {14.f, t, 36.f, t + kItemH}, icCol);
        std::wstring label = EntryText(i);
        DrawTextIn(label.c_str(), g_gfx.tfBody, {40.f, t, w - 12.f, t + kItemH}, txCol);
    }

    HRESULT hr = g_gfx.dc->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        TrayRecreateSurface();
        return;
    }
    g_surf.sc->Present(1, 0);
}

static LRESULT CALLBACK MenuProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(hwnd, &ps);
            RenderMenu();
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_SIZE:
            ResizeSurface(g_surf, LOWORD(lp), HIWORD(lp));
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_MOUSEMOVE: {
            float y = static_cast<float>(GET_Y_LPARAM(lp)) / g_scale;
            int hit = HitEntry(y);
            if (hit != g_hover) {
                g_hover = hit;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (g_hover != -1) {
                g_hover = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            float y = static_cast<float>(GET_Y_LPARAM(lp)) / g_scale;
            int hit = HitEntry(y);
            ShowWindow(hwnd, SW_HIDE);
            if (hit >= 0 && g_onCmd) g_onCmd(static_cast<TrayCmd>(kEntries[hit].cmd));
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) ShowWindow(hwnd, SW_HIDE);
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) ShowWindow(hwnd, SW_HIDE);
            return 0;
        case WM_KILLFOCUS:
            ShowWindow(hwnd, SW_HIDE);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

bool TrayInit(HINSTANCE inst, HWND ownerHwnd, TrayCmdCallback onCmd) {
    g_onCmd = onCmd;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MenuProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kMenuClass;
    RegisterClassExW(&wc);

    g_menu = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kMenuClass, L"", WS_POPUP,
                             0, 0, static_cast<int>(kMenuW), static_cast<int>(MenuTotalHeight()), nullptr, nullptr,
                             inst, nullptr);
    if (!g_menu) return false;

    ApplyPopupBackdrop(g_menu, g_acrylic);
    if (!TrayRecreateSurface()) return false;

    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = ownerHwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
    if (!g_nid.hIcon) g_nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy(g_nid.szTip, L"Luma · 显示器亮度控制");
    g_trayAdded = Shell_NotifyIconW(NIM_ADD, &g_nid) != FALSE;
    return true;
}

void TrayShutdown() {
    if (g_trayAdded) {
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        g_trayAdded = false;
    }
    if (g_nid.hIcon) {
        DestroyIcon(g_nid.hIcon);
        g_nid.hIcon = nullptr;
    }
    DestroySurface(g_surf);
    if (g_menu) {
        DestroyWindow(g_menu);
        g_menu = nullptr;
    }
}

bool TrayRecreateSurface() {
    if (!g_menu) return false;
    RECT rc{};
    GetClientRect(g_menu, &rc);
    g_surf.scale = g_scale;
    return CreateSurface(g_surf, g_menu, static_cast<UINT>(rc.right),
                         static_cast<UINT>(rc.bottom > 0 ? rc.bottom : 1));
}

void TrayApplyTheme() {
    if (!g_menu) return;
    ApplyPopupBackdrop(g_menu, g_acrylic);
    if (IsWindowVisible(g_menu)) InvalidateRect(g_menu, nullptr, FALSE);
}

void TrayUpdateTip() {
    if (!g_trayAdded) return;
    int pct = BrightGetTargetPercent(g_set.osdSel);
    swprintf(g_nid.szTip, 128, L"Luma · 亮度 %d%%", pct);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

void TrayShowMenu() {
    if (!g_menu) return;
    POINT pt;
    GetCursorPos(&pt);
    HMONITOR hm = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(hm, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    g_scale = static_cast<float>(dx) / 96.f;
    g_surf.scale = g_scale;

    int w = static_cast<int>(lroundf(kMenuW * g_scale));
    int h = static_cast<int>(lroundf(MenuTotalHeight() * g_scale));
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(hm, &mi);

    int x = pt.x;
    int y = pt.y - h - static_cast<int>(6.f * g_scale);
    if (y < mi.rcWork.top) y = pt.y + static_cast<int>(6.f * g_scale);
    if (x + w > mi.rcWork.right) x = mi.rcWork.right - w - static_cast<int>(8.f * g_scale);
    if (y + h > mi.rcWork.bottom) y = mi.rcWork.bottom - h - static_cast<int>(8.f * g_scale);
    if (x < mi.rcWork.left) x = mi.rcWork.left + static_cast<int>(8.f * g_scale);

    g_hover = -1;
    SetWindowPos(g_menu, HWND_TOPMOST, x, y, w, h, SWP_SHOWWINDOW);
    SetForegroundWindow(g_menu);
    InvalidateRect(g_menu, nullptr, FALSE);
}
