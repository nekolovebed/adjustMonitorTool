#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "osd.h"

#include <windowsx.h>
#include "brightness.h"
#include "gfx.h"
#include "settings.h"

#include <shellscalingapi.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>
#include <vector>

namespace {

static const wchar_t* kOsdClass = L"LumaOsdWnd";
static constexpr UINT TIMER_OSD_HIDE = 1;
static constexpr UINT TIMER_OSD_ANIM = 2;

static constexpr float kOsdW = 344.f;
static constexpr float kBarHMulti = 60.f;
static constexpr float kBarHSingle = 54.f;
static constexpr float kDrawerHeaderH = 26.f;
static constexpr float kDrawerRowH = 38.f;
static constexpr float kDrawerPadBottom = 8.f;

HWND g_osd = nullptr;
Surface g_surf;
bool g_acrylic = false;
float g_scale = 1.f;
OsdChangeCallback g_onChanged = nullptr;

int g_targetPct = 50;
float g_animPct = 50.f;
bool g_expanded = false;
bool g_dragging = false;
bool g_mouseInside = false;
bool g_hoverChevron = false;
bool g_hoverSlider = false;
int g_hoverRow = -1;

static bool IsBottomAnchored() { return g_set.osdPos >= 3; }

static std::vector<DisplayInfo> CurrentList() { return BrightSnapshot(); }

static int ControllableCount(const std::vector<DisplayInfo>& list) {
    int c = 0;
    for (const auto& d : list)
        if (d.controllable) c++;
    return c;
}

static bool HasAllOption(const std::vector<DisplayInfo>& list) { return ControllableCount(list) > 1; }

static int DrawerRowCount(const std::vector<DisplayInfo>& list) {
    int n = static_cast<int>(list.size());
    if (n == 0) return 0;
    return HasAllOption(list) ? (n + 1) : n;
}

static int RowToSel(const std::vector<DisplayInfo>& list, int row) {
    if (HasAllOption(list)) return row == 0 ? -1 : (row - 1);
    return row;
}

static float BarHeight(const std::vector<DisplayInfo>& list) {
    return (list.size() > 1) ? kBarHMulti : kBarHSingle;
}

static float DrawerHeight(const std::vector<DisplayInfo>& list) {
    int rows = DrawerRowCount(list);
    if (rows == 0) return 0.f;
    return 1.f + kDrawerHeaderH + rows * kDrawerRowH + kDrawerPadBottom;
}

static float TotalHeight(const std::vector<DisplayInfo>& list) {
    float bh = BarHeight(list);
    if (!g_expanded) return bh;
    return bh + DrawerHeight(list);
}

static float BarTop(const std::vector<DisplayInfo>& list) {
    if (!g_expanded || !IsBottomAnchored()) return 0.f;
    return DrawerHeight(list);
}

static float DrawerTop(const std::vector<DisplayInfo>& list) {
    if (IsBottomAnchored()) return 0.f;
    return BarHeight(list);
}

static float SliderX1() { return 54.f; }
static float SliderX2() { return kOsdW - 96.f; }

static std::wstring TargetLabel(const std::vector<DisplayInfo>& list) {
    if (list.empty()) return L"未检测到显示器";
    if (g_set.osdSel >= 0 && g_set.osdSel < static_cast<int>(list.size())) {
        return list[g_set.osdSel].name;
    }
    if (HasAllOption(list)) return L"全部显示器";
    for (const auto& d : list) {
        if (d.controllable) return d.name;
    }
    return list[0].name;
}

static void ValidateSelection(const std::vector<DisplayInfo>& list) {
    if (g_set.osdSel >= static_cast<int>(list.size())) {
        g_set.osdSel = -1;
    }
    if (g_set.osdSel >= 0 && !list[g_set.osdSel].controllable) {
        g_set.osdSel = -1;
    }
    if (g_set.osdSel < 0 && !HasAllOption(list)) {
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].controllable) {
                g_set.osdSel = static_cast<int>(i);
                break;
            }
        }
    }
}

static void ResetHideTimer(UINT ms = 0) {
    if (!g_osd) return;
    if (g_dragging || g_mouseInside) {
        KillTimer(g_osd, TIMER_OSD_HIDE);
        return;
    }
    if (ms == 0) ms = g_expanded ? 5200 : 2400;
    SetTimer(g_osd, TIMER_OSD_HIDE, ms, nullptr);
}

static void StartAnim() {
    if (g_osd) SetTimer(g_osd, TIMER_OSD_ANIM, 16, nullptr);
}

static void PlaceOsd(bool showWindow) {
    if (!g_osd) return;
    auto list = CurrentList();
    ValidateSelection(list);

    POINT pt;
    GetCursorPos(&pt);
    HMONITOR hm = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hm, &mi)) return;

    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(hm, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    g_scale = static_cast<float>(dx) / 96.f;
    g_surf.scale = g_scale;

    float hDip = TotalHeight(list);
    int w = static_cast<int>(lroundf(kOsdW * g_scale));
    int h = static_cast<int>(lroundf(hDip * g_scale));
    int marginX = static_cast<int>(lroundf(24.f * g_scale));
    int marginY = static_cast<int>(lroundf(IsBottomAnchored() ? 48.f * g_scale : 24.f * g_scale));
    RECT wa = mi.rcWork;

    int x = (wa.left + wa.right - w) / 2;
    int y = wa.bottom - h - marginY;
    switch (g_set.osdPos) {
        case 0: x = wa.left + marginX; y = wa.top + marginY; break;
        case 1: x = (wa.left + wa.right - w) / 2; y = wa.top + marginY; break;
        case 2: x = wa.right - w - marginX; y = wa.top + marginY; break;
        case 3: x = wa.left + marginX; y = wa.bottom - h - marginY; break;
        case 4: x = (wa.left + wa.right - w) / 2; y = wa.bottom - h - marginY; break;
        default: x = wa.right - w - marginX; y = wa.bottom - h - marginY; break;
    }

    UINT flags = SWP_NOACTIVATE | (showWindow ? SWP_SHOWWINDOW : 0);
    SetWindowPos(g_osd, HWND_TOPMOST, x, y, w, h, flags);
    InvalidateRect(g_osd, nullptr, FALSE);
}

static D2D1_RECT_F ChevronRect(const std::vector<DisplayInfo>& list) {
    float bt = BarTop(list);
    float bh = BarHeight(list);
    float cy = bt + bh * 0.5f;
    return {kOsdW - 44.f, cy - 16.f, kOsdW - 12.f, cy + 16.f};
}

static int HitDrawerRow(const std::vector<DisplayInfo>& list, float y) {
    if (!g_expanded) return -1;
    float dt = DrawerTop(list);
    float listTop = dt + (IsBottomAnchored() ? kDrawerHeaderH : (1.f + kDrawerHeaderH));
    int rows = DrawerRowCount(list);
    if (y < listTop) return -1;
    int idx = static_cast<int>((y - listTop) / kDrawerRowH);
    if (idx < 0 || idx >= rows) return -1;
    return idx;
}

static void RenderOsd() {
    if (!BindSurface(g_surf)) return;
    auto list = CurrentList();
    float w = kOsdW;
    float totalH = TotalHeight(list);
    float bt = BarTop(list);
    float bh = BarHeight(list);
    bool multi = list.size() > 1;
    bool bottom = IsBottomAnchored();

    g_gfx.dc->BeginDraw();
    D2D1_COLOR_F clear = {0.f, 0.f, 0.f, 0.f};
    g_gfx.dc->Clear(&clear);

    // Panel backdrop: over Win11 Acrylic use translucent tint, otherwise crisp opaque fallback
    if (g_acrylic) {
        g_gfx.brush->SetColor(g_theme.osdTint);
        g_gfx.dc->FillRectangle({0.f, 0.f, w, totalH}, g_gfx.brush);
        StrokeRound({0.5f, 0.5f, w - 0.5f, totalH - 0.5f}, 8.f, g_theme.osdBorder, 1.f);
    } else {
        FillRound({0.f, 0.f, w, totalH}, 8.f, g_theme.osdFallback);
        StrokeRound({0.5f, 0.5f, w - 0.5f, totalH - 0.5f}, 8.f, g_theme.osdBorder, 1.f);
    }

    // ---- Main OSD Bar ----
    float barCy = bt + bh * 0.5f;

    // Left sun icon (Segoe Fluent Icons)
    DrawGlyph(Icon::Brightness, g_gfx.tfIcon20, {12.f, bt, 48.f, bt + bh}, g_theme.text);

    // Optional compact target label above track when multiple displays exist
    float sliderCy = barCy;
    if (multi) {
        std::wstring lbl = TargetLabel(list);
        DrawTextIn(lbl.c_str(), g_gfx.tfCaption, {SliderX1(), bt + 7.f, SliderX2() + 8.f, bt + 23.f},
                   g_theme.textFaint);
        sliderCy = bt + 39.f;
    }

    // Slider / Progress bar: clean thumbless Win11 OSD bar when idle, Fluent 2 dual-ring thumb on hover/drag
    float t = Clamp01(g_animPct / 100.f);
    bool showThumb = g_mouseInside || g_dragging;
    DrawFluentSlider(SliderX1(), SliderX2(), sliderCy, t, g_hoverSlider, g_dragging, showThumb);

    // Numeric percentage readout
    wchar_t numBuf[16];
    int dispPct = std::clamp(static_cast<int>(lroundf(g_animPct)), 0, 100);
    swprintf(numBuf, 16, L"%d", dispPct);
    DrawTextIn(numBuf, g_gfx.tfOsdNum, {SliderX2() + 6.f, bt, kOsdW - 52.f, bt + bh}, g_theme.text);

    // Right expand/collapse chevron button
    D2D1_RECT_F chevR = ChevronRect(list);
    D2D1_COLOR_F chevBg = g_hoverChevron ? g_theme.ctrlHover : (g_expanded ? g_theme.subtleSelected : g_theme.subtleHover);
    FillRound(chevR, 6.f, chevBg);
    if (g_hoverChevron || g_expanded) {
        StrokeRound({chevR.left + 0.5f, chevR.top + 0.5f, chevR.right - 0.5f, chevR.bottom - 0.5f}, 6.f,
                    g_theme.ctrlBorder, 1.f);
    }
    bool pointUp = bottom ? !g_expanded : g_expanded;
    DrawGlyph(pointUp ? Icon::ChevronUp : Icon::ChevronDn, g_gfx.tfIcon12, chevR,
              g_hoverChevron ? g_theme.text : g_theme.textDim);

    // ---- Expanded Monitor Switcher Drawer ----
    if (g_expanded && DrawerRowCount(list) > 0) {
        float dt = DrawerTop(list);
        float divY = bottom ? (bt - 0.5f) : (bt + bh + 0.5f);
        g_gfx.brush->SetColor(g_theme.divider);
        g_gfx.dc->DrawLine({12.f, divY}, {w - 12.f, divY}, g_gfx.brush, 1.f);

        float headerTop = bottom ? (dt + 4.f) : (dt + 4.f);
        DrawTextIn(L"选择调节目标", g_gfx.tfCaption, {16.f, headerTop, w - 16.f, headerTop + 20.f}, g_theme.textFaint);

        float y = dt + (bottom ? kDrawerHeaderH : (1.f + kDrawerHeaderH));
        int rows = DrawerRowCount(list);

        for (int i = 0; i < rows; ++i) {
            int sel = RowToSel(list, i);
            bool isAll = (sel < 0);
            bool isSel = (g_set.osdSel == sel) || (isAll && g_set.osdSel < 0);
            bool enabled = isAll ? true : list[sel].controllable;
            bool hover = (g_hoverRow == i) && enabled;

            D2D1_RECT_F rowR = {8.f, y + 1.f, w - 8.f, y + kDrawerRowH - 1.f};
            if (isSel) {
                FillRound(rowR, 6.f, g_theme.accentSubtle);
                // Fluent 2 3x16 selection indicator pill
                FillRound({rowR.left + 2.f, y + 11.f, rowR.left + 5.f, y + 27.f}, 1.5f, g_theme.accent);
            } else if (hover) {
                FillRound(rowR, 6.f, g_theme.subtleHover);
            }

            const wchar_t* glyph = isAll ? Icon::AllSync : (list[sel].internal ? Icon::Laptop : Icon::Monitor);
            D2D1_COLOR_F icCol = !enabled ? g_theme.textDisabled : (isSel ? g_theme.accent : g_theme.textDim);
            DrawGlyph(glyph, g_gfx.tfIcon14, {16.f, y, 38.f, y + kDrawerRowH}, icCol);

            std::wstring title = isAll ? L"全部显示器" : list[sel].name;
            D2D1_COLOR_F txtCol = !enabled ? g_theme.textDisabled : (isSel ? g_theme.text : g_theme.textDim);
            DrawTextIn(title.c_str(), g_gfx.tfBody, {42.f, y, w - 92.f, y + kDrawerRowH}, txtCol);

            if (enabled) {
                int p = isAll ? BrightGetTargetPercent(-1) : list[sel].percent;
                wchar_t pbuf[16];
                swprintf(pbuf, 16, L"%d%%", p);
                DrawTextIn(pbuf, g_gfx.tfCaptionRight, {w - 92.f, y, w - 42.f, y + kDrawerRowH}, g_theme.textFaint);
            } else {
                DrawTextIn(L"不可调", g_gfx.tfCaptionRight, {w - 92.f, y, w - 16.f, y + kDrawerRowH},
                           g_theme.textDisabled);
            }

            if (isSel) {
                DrawGlyph(Icon::Check, g_gfx.tfIcon12, {w - 36.f, y, w - 14.f, y + kDrawerRowH}, g_theme.accent);
            }
            y += kDrawerRowH;
        }
    }

    HRESULT hr = g_gfx.dc->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        OsdRecreateSurface();
        return;
    }
    g_surf.sc->Present(1, 0);
}

static LRESULT CALLBACK OsdProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(hwnd, &ps);
            RenderOsd();
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_SIZE:
            ResizeSurface(g_surf, LOWORD(lp), HIWORD(lp));
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_DPICHANGED: {
            g_scale = static_cast<float>(HIWORD(wp)) / 96.f;
            g_surf.scale = g_scale;
            auto* r = reinterpret_cast<RECT*>(lp);
            SetWindowPos(hwnd, HWND_TOPMOST, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOACTIVATE);
            return 0;
        }

        case WM_MOUSEMOVE: {
            auto list = CurrentList();
            float x = static_cast<float>(GET_X_LPARAM(lp)) / g_scale;
            float y = static_cast<float>(GET_Y_LPARAM(lp)) / g_scale;

            bool entered = !g_mouseInside;
            g_mouseInside = true;
            KillTimer(hwnd, TIMER_OSD_HIDE);

            if (g_dragging) {
                float t = Clamp01((x - SliderX1()) / (SliderX2() - SliderX1()));
                int pct = static_cast<int>(lroundf(t * 100.f));
                g_targetPct = pct;
                g_animPct = static_cast<float>(pct);
                BrightSetPercent(g_set.osdSel, pct);
                if (g_onChanged) g_onChanged();
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }

            D2D1_RECT_F chevR = ChevronRect(list);
            bool ch = (x >= chevR.left && x <= chevR.right && y >= chevR.top && y <= chevR.bottom);
            float bt = BarTop(list), bh = BarHeight(list);
            bool hs = (!ch && y >= bt && y <= bt + bh && x >= SliderX1() - 12.f && x <= SliderX2() + 12.f);
            int hr = HitDrawerRow(list, y);

            if (entered || ch != g_hoverChevron || hs != g_hoverSlider || hr != g_hoverRow) {
                g_hoverChevron = ch;
                g_hoverSlider = hs;
                g_hoverRow = hr;
                InvalidateRect(hwnd, nullptr, FALSE);
            }

            TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            return 0;
        }

        case WM_MOUSELEAVE:
            g_mouseInside = false;
            if (!g_dragging) {
                g_hoverChevron = false;
                g_hoverSlider = false;
                g_hoverRow = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
                ResetHideTimer(g_expanded ? 3200 : 1400);
            }
            return 0;

        case WM_LBUTTONDOWN: {
            auto list = CurrentList();
            float x = static_cast<float>(GET_X_LPARAM(lp)) / g_scale;
            float y = static_cast<float>(GET_Y_LPARAM(lp)) / g_scale;

            int row = HitDrawerRow(list, y);
            if (row >= 0) {
                int sel = RowToSel(list, row);
                if (sel < 0 || (sel < static_cast<int>(list.size()) && list[sel].controllable)) {
                    g_set.osdSel = sel;
                    SaveSettings();
                    g_expanded = false;
                    g_hoverRow = -1;
                    g_targetPct = BrightGetTargetPercent(g_set.osdSel);
                    StartAnim();
                    PlaceOsd(true);
                    if (g_onChanged) g_onChanged();
                }
                return 0;
            }

            D2D1_RECT_F chevR = ChevronRect(list);
            if (x >= chevR.left && x <= chevR.right && y >= chevR.top && y <= chevR.bottom) {
                g_expanded = !g_expanded;
                g_hoverRow = -1;
                PlaceOsd(true);
                return 0;
            }

            float bt = BarTop(list), bh = BarHeight(list);
            if (y >= bt && y <= bt + bh) {
                g_dragging = true;
                SetCapture(hwnd);
                float t = Clamp01((x - SliderX1()) / (SliderX2() - SliderX1()));
                int pct = static_cast<int>(lroundf(t * 100.f));
                g_targetPct = pct;
                g_animPct = static_cast<float>(pct);
                BrightSetPercent(g_set.osdSel, pct);
                if (g_onChanged) g_onChanged();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONUP:
            if (g_dragging) {
                float x = static_cast<float>(GET_X_LPARAM(lp)) / g_scale;
                float t = Clamp01((x - SliderX1()) / (SliderX2() - SliderX1()));
                int pct = static_cast<int>(lroundf(t * 100.f));
                g_targetPct = pct;
                g_animPct = static_cast<float>(pct);
                BrightSetPercent(g_set.osdSel, pct);
                g_dragging = false;
                ReleaseCapture();
                if (g_onChanged) g_onChanged();
                InvalidateRect(hwnd, nullptr, FALSE);
                if (!g_mouseInside) ResetHideTimer(1600);
            }
            return 0;

        case WM_CAPTURECHANGED:
            g_dragging = false;
            return 0;

        case WM_MOUSEWHEEL:
            if (!g_dragging) {
                int delta = (GET_WHEEL_DELTA_WPARAM(wp) > 0) ? g_set.step : -g_set.step;
                int next = BrightAdjustPercent(g_set.osdSel, delta);
                g_targetPct = next;
                StartAnim();
                if (g_onChanged) g_onChanged();
                InvalidateRect(hwnd, nullptr, FALSE);
                ResetHideTimer();
            }
            return 0;

        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) OsdHide();
            return 0;

        case WM_TIMER:
            if (wp == TIMER_OSD_HIDE) {
                KillTimer(hwnd, TIMER_OSD_HIDE);
                if (!g_dragging && !g_mouseInside) OsdHide();
                return 0;
            }
            if (wp == TIMER_OSD_ANIM) {
                float diff = static_cast<float>(g_targetPct) - g_animPct;
                if (fabsf(diff) < 0.35f) {
                    g_animPct = static_cast<float>(g_targetPct);
                    KillTimer(hwnd, TIMER_OSD_ANIM);
                } else {
                    g_animPct += diff * 0.32f;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

bool OsdInit(HINSTANCE inst, OsdChangeCallback onChanged) {
    g_onChanged = onChanged;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = OsdProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kOsdClass;
    RegisterClassExW(&wc);

    g_osd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, kOsdClass,
                            L"", WS_POPUP, 0, 0, static_cast<int>(kOsdW), static_cast<int>(kBarHMulti), nullptr,
                            nullptr, inst, nullptr);
    if (!g_osd) return false;

    ApplyPopupBackdrop(g_osd, g_acrylic);
    return OsdRecreateSurface();
}

void OsdShutdown() {
    if (g_osd) {
        KillTimer(g_osd, TIMER_OSD_HIDE);
        KillTimer(g_osd, TIMER_OSD_ANIM);
    }
    DestroySurface(g_surf);
    if (g_osd) {
        DestroyWindow(g_osd);
        g_osd = nullptr;
    }
}

bool OsdRecreateSurface() {
    if (!g_osd) return false;
    RECT rc{};
    GetClientRect(g_osd, &rc);
    g_surf.scale = g_scale;
    return CreateSurface(g_surf, g_osd, static_cast<UINT>(rc.right), static_cast<UINT>(rc.bottom > 0 ? rc.bottom : 1));
}

void OsdApplyTheme() {
    if (!g_osd) return;
    ApplyPopupBackdrop(g_osd, g_acrylic);
    if (IsWindowVisible(g_osd)) InvalidateRect(g_osd, nullptr, FALSE);
}

void OsdNotifyAdjust(int newPct) {
    if (!g_osd) return;
    bool wasVisible = IsWindowVisible(g_osd) != FALSE;
    g_targetPct = std::clamp(newPct, 0, 100);
    if (!wasVisible) {
        g_animPct = static_cast<float>(g_targetPct);
        g_expanded = false;
        PlaceOsd(true);
    } else {
        StartAnim();
        InvalidateRect(g_osd, nullptr, FALSE);
    }
    ResetHideTimer(g_expanded ? 5200 : 2400);
}

void OsdShow(bool preserveExpanded) {
    if (!g_osd) return;
    auto list = CurrentList();
    ValidateSelection(list);
    g_targetPct = BrightGetTargetPercent(g_set.osdSel);
    g_animPct = static_cast<float>(g_targetPct);
    if (!preserveExpanded) g_expanded = false;
    PlaceOsd(true);
    ResetHideTimer(g_expanded ? 5200 : 2600);
}

void OsdToggle() {
    if (OsdIsVisible()) OsdHide();
    else OsdShow(false);
}

void OsdHide() {
    if (!g_osd) return;
    KillTimer(g_osd, TIMER_OSD_HIDE);
    KillTimer(g_osd, TIMER_OSD_ANIM);
    ShowWindow(g_osd, SW_HIDE);
    g_dragging = false;
    g_expanded = false;
    g_mouseInside = false;
    g_hoverChevron = false;
    g_hoverSlider = false;
    g_hoverRow = -1;
}

bool OsdIsVisible() { return g_osd && IsWindowVisible(g_osd); }

void OsdSyncState() {
    if (!g_osd) return;
    auto list = CurrentList();
    ValidateSelection(list);
    g_targetPct = BrightGetTargetPercent(g_set.osdSel);
    if (IsWindowVisible(g_osd)) {
        if (!g_dragging) StartAnim();
        PlaceOsd(true);
    } else {
        g_animPct = static_cast<float>(g_targetPct);
    }
}
