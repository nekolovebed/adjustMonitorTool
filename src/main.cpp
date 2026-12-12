#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>
#include <vector>

#include "brightness.h"
#include "gfx.h"
#include "osd.h"
#include "settings.h"
#include "tray.h"

namespace {

static const wchar_t* kMainClass = L"LumaBrightWnd";
static constexpr UINT TIMER_POLL = 1;

static constexpr float kDefaultW = 820.f;
static constexpr float kDefaultH = 560.f;
static constexpr float kMinW = 700.f;
static constexpr float kMinH = 480.f;
static constexpr float kSidebarW = 212.f;

enum Page { PG_DISPLAY = 0, PG_SETTINGS = 1, PG_ABOUT = 2 };

// Hit-test identifiers for clean, unified hover & click dispatch
enum HitKind {
    HIT_NONE = 0,
    HIT_NAV,           // idx = 0..2
    HIT_BTN_PREVIEW,   // Preview OSD
    HIT_BTN_RESCAN,    // Rescan displays
    HIT_MASTER_SLIDER, // Drag all controllable displays
    HIT_PRESET,        // idx = preset brightness percentage (e.g. 20, 45, 70, 100)
    HIT_MON_SLIDER,    // idx = monitor index
    HIT_MON_MINUS,     // idx = monitor index
    HIT_MON_PLUS,      // idx = monitor index
    HIT_MON_TARGET,    // idx = monitor index (set/clear hotkey target)
    HIT_HK_CHIP,       // idx = 0..2
    HIT_HK_TOGGLE,     // idx = 0..2
    HIT_STEP_OPT,      // idx = 0..2 (2, 5, 10)
    HIT_OSD_POS,       // idx = 0..5
    HIT_THEME_OPT,     // idx = 0..2
    HIT_TOGGLE_AUTO,
    HIT_TOGGLE_LITE,
    HIT_TOGGLE_CLOSE,
};

struct HitRegion {
    D2D1_RECT_F rect{};
    HitKind kind = HIT_NONE;
    int idx = 0;
    bool inContent = true;  // true => scrolled by g_scrollY
};

HINSTANCE g_inst = nullptr;
HWND g_hwnd = nullptr;
Surface g_sMain;
bool g_mica = false;
bool g_forceExit = false;

float g_scale = 1.f;
float g_winW = kDefaultW;
float g_winH = kDefaultH;
float g_scrollY = 0.f;
float g_maxScrollY = 0.f;

int g_page = PG_DISPLAY;
int g_captureHk = -1;
bool g_trackingLeave = false;

HitKind g_hoverKind = HIT_NONE;
int g_hoverIdx = -1;
int g_hoverCard = -1;  // Monitor index hovered (for card highlight & target pill)

int g_dragTarget = -2;  // -2 = none, -1 = master slider, >=0 = monitor index
float g_dragX1 = 0.f;
float g_dragX2 = 1.f;

std::vector<DisplayInfo> g_displays;
std::vector<HitRegion> g_hits;

static const wchar_t* kNavNames[3] = {L"显示器", L"设置", L"关于"};
static const wchar_t* kNavIcons[3] = {Icon::Monitor, Icon::Settings, Icon::Info};
static const wchar_t* kPosNames[6] = {L"左上", L"上中", L"右上", L"左下", L"下中", L"右下"};
static const wchar_t* kHkTitles[3] = {L"提高亮度", L"降低亮度", L"显示 / 隐藏调节浮层"};
static const wchar_t* kHkSubs[3] = {
    L"增加亮度并自动弹出 Win11 样式调节浮层",
    L"降低亮度并自动弹出 Win11 样式调节浮层",
    L"手动唤出或收起桌面亮度浮层",
};
static const int kStepVals[3] = {2, 5, 10};
static const wchar_t* kStepLabels[3] = {L"2%", L"5%", L"10%"};
static const wchar_t* kThemeLabels[3] = {L"跟随系统", L"深色", L"浅色"};

static bool PtInRectF(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

static bool IsHovered(HitKind kind, int idx = 0) {
    return g_hoverKind == kind && g_hoverIdx == idx;
}

static int CountControllable() {
    int c = 0;
    for (const auto& d : g_displays)
        if (d.controllable) c++;
    return c;
}

static void SyncDisplaysFromEngine() {
    g_displays = BrightSnapshot();
    int n = static_cast<int>(g_displays.size());
    if (g_set.osdSel >= n || (g_set.osdSel >= 0 && !g_displays[g_set.osdSel].controllable)) {
        g_set.osdSel = -1;
    }
    if (g_set.osdSel < 0 && CountControllable() == 1) {
        for (int i = 0; i < n; ++i) {
            if (g_displays[i].controllable) {
                g_set.osdSel = i;
                break;
            }
        }
    }
}

static void ApplyHotkeys() {
    if (!g_hwnd) return;
    for (UINT i = 0; i < kHotkeyCount; ++i) {
        UnregisterHotKey(g_hwnd, kHotkeyIdBase + i);
        g_set.hk[i].ok = false;
    }
    if (g_captureHk >= 0) return;  // Do not hold hotkeys while recording new one
    for (UINT i = 0; i < kHotkeyCount; ++i) {
        if (!g_set.hk[i].enabled || g_set.hk[i].vk == 0) continue;
        // Allow key-repeat for Up/Down (i=0,1) so holding hotkey glides brightness like Win11 volume keys!
        UINT flags = g_set.hk[i].mods | (i == 2 ? MOD_NOREPEAT : 0);
        g_set.hk[i].ok = RegisterHotKey(g_hwnd, kHotkeyIdBase + i, flags, g_set.hk[i].vk) != FALSE;
    }
}

static void ApplyAllThemes() {
    RefreshTheme(g_set.themeMode);
    if (g_hwnd) {
        ApplyMainBackdrop(g_hwnd, g_mica);
        InvalidateRect(g_hwnd, nullptr, FALSE);
    }
    OsdApplyTheme();
    TrayApplyTheme();
}

static void RecreateAllGraphics() {
    DestroySurface(g_sMain);
    if (!GfxRecreateAll()) return;
    if (g_hwnd) {
        RECT rc{};
        GetClientRect(g_hwnd, &rc);
        g_sMain.scale = g_scale;
        CreateSurface(g_sMain, g_hwnd, static_cast<UINT>(rc.right),
                      static_cast<UINT>(rc.bottom > 0 ? rc.bottom : 1));
    }
    OsdRecreateSurface();
    TrayRecreateSurface();
}

static void OnOsdChanged() {
    SyncDisplaysFromEngine();
    TrayUpdateTip();
    if (g_hwnd && IsWindowVisible(g_hwnd)) InvalidateRect(g_hwnd, nullptr, FALSE);
}

static void DoAdjustHotkey(int delta) {
    int next = BrightAdjustPercent(g_set.osdSel, delta);
    SyncDisplaysFromEngine();
    OsdNotifyAdjust(next);
    TrayUpdateTip();
    if (g_hwnd && IsWindowVisible(g_hwnd)) InvalidateRect(g_hwnd, nullptr, FALSE);
}

static void OnTrayCommand(TrayCmd cmd) {
    switch (cmd) {
        case TRAY_SHOW_MAIN:
            ShowWindow(g_hwnd, SW_SHOWNORMAL);
            SetForegroundWindow(g_hwnd);
            InvalidateRect(g_hwnd, nullptr, FALSE);
            break;
        case TRAY_SHOW_OSD:
            OsdShow(false);
            break;
        case TRAY_BRIGHT_UP:
            DoAdjustHotkey(g_set.step);
            break;
        case TRAY_BRIGHT_DN:
            DoAdjustHotkey(-g_set.step);
            break;
        case TRAY_REFRESH:
            BrightRequestRefresh();
            if (g_hwnd && IsWindowVisible(g_hwnd)) InvalidateRect(g_hwnd, nullptr, FALSE);
            break;
        case TRAY_SETTINGS:
            g_page = PG_SETTINGS;
            g_scrollY = 0.f;
            g_captureHk = -1;
            ApplyHotkeys();
            ShowWindow(g_hwnd, SW_SHOWNORMAL);
            SetForegroundWindow(g_hwnd);
            InvalidateRect(g_hwnd, nullptr, FALSE);
            break;
        case TRAY_EXIT:
            g_forceExit = true;
            PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
            break;
    }
}

static void AddHit(const D2D1_RECT_F& r, HitKind kind, int idx = 0, bool inContent = true) {
    g_hits.push_back({r, kind, idx, inContent});
}

static float DrawBadge(float x, float cy, const std::wstring& text, bool accentStyle) {
    float estW = 14.f;
    for (wchar_t c : text) estW += (c > 127 ? 11.5f : 6.4f);
    D2D1_RECT_F r = {x, cy - 10.f, x + estW, cy + 10.f};
    FillRound(r, 4.f, accentStyle ? g_theme.accentSubtle : g_theme.badgeBg);
    DrawTextIn(text.c_str(), g_gfx.tfMicro, r, accentStyle ? g_theme.accent : g_theme.textDim);
    return estW + 6.f;
}

static std::wstring ActiveTargetName() {
    if (g_displays.empty()) return L"无显示器";
    if (g_set.osdSel >= 0 && g_set.osdSel < static_cast<int>(g_displays.size())) {
        return g_displays[g_set.osdSel].name;
    }
    if (CountControllable() > 1) return L"全部显示器";
    for (const auto& d : g_displays)
        if (d.controllable) return d.name;
    return g_displays[0].name;
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------
static void DrawSidebar() {
    // Top brand emblem
    D2D1_RECT_F logo = {18.f, 18.f, 52.f, 52.f};
    FillRound(logo, 9.f, g_theme.accentSubtle);
    StrokeRound({logo.left + 0.5f, logo.top + 0.5f, logo.right - 0.5f, logo.bottom - 0.5f}, 9.f,
                WithAlpha(g_theme.accent, 0.30f), 1.f);
    DrawGlyph(Icon::Brightness, g_gfx.tfIcon16, logo, g_theme.accent);

    DrawTextIn(L"Luma", g_gfx.tfBodyStrong, {62.f, 16.f, kSidebarW - 12.f, 36.f}, g_theme.text);
    DrawTextIn(L"显示器亮度控制", g_gfx.tfCaption, {62.f, 34.f, kSidebarW - 12.f, 52.f}, g_theme.textFaint);

    // Navigation items
    for (int i = 0; i < 3; ++i) {
        float top = 76.f + i * 44.f;
        D2D1_RECT_F it = {10.f, top, kSidebarW - 10.f, top + 38.f};
        AddHit(it, HIT_NAV, i, false);

        bool sel = (g_page == i);
        bool hov = IsHovered(HIT_NAV, i);
        if (sel) {
            FillRound(it, 6.f, g_theme.subtleSelected);
            FillRound({it.left + 2.f, it.top + 11.f, it.left + 5.f, it.top + 27.f}, 1.5f, g_theme.accent);
        } else if (hov) {
            FillRound(it, 6.f, g_theme.subtleHover);
        }

        DrawGlyph(kNavIcons[i], g_gfx.tfIcon14, {it.left + 12.f, it.top, it.left + 36.f, it.bottom},
                  sel ? g_theme.accent : g_theme.textDim);
        DrawTextIn(kNavNames[i], sel ? g_gfx.tfBodyStrong : g_gfx.tfBody,
                   {it.left + 40.f, it.top, it.right - 8.f, it.bottom}, sel ? g_theme.text : g_theme.textDim);
    }

    // Bottom status card
    float cardH = 54.f;
    D2D1_RECT_F st = {12.f, g_winH - cardH - 14.f, kSidebarW - 12.f, g_winH - 14.f};
    FillRound(st, 8.f, g_theme.cardBg);
    StrokeRound({st.left + 0.5f, st.top + 0.5f, st.right - 0.5f, st.bottom - 0.5f}, 8.f, g_theme.cardBorder, 1.f);

    bool scanning = BrightIsScanning();
    int ctrlCnt = CountControllable();
    D2D1_COLOR_F dotCol = scanning ? g_theme.textFaint : (ctrlCnt > 0 ? g_theme.accent : g_theme.danger);
    g_gfx.brush->SetColor(dotCol);
    g_gfx.dc->FillEllipse({{st.left + 15.f, st.top + 18.f}, 3.5f, 3.5f}, g_gfx.brush);

    std::wstring line1 =
        scanning ? L"正在扫描显示器…" : (L"已连接 " + std::to_wstring(g_displays.size()) + L" 台显示器");
    DrawTextIn(line1.c_str(), g_gfx.tfCaption, {st.left + 25.f, st.top + 8.f, st.right - 10.f, st.top + 27.f},
               g_theme.text);

    std::wstring line2 = L"热键目标: " + ActiveTargetName();
    DrawTextIn(line2.c_str(), g_gfx.tfCaption, {st.left + 12.f, st.top + 28.f, st.right - 10.f, st.bottom - 6.f},
               g_theme.textFaint);
}

static float DrawDisplayPage(float cL, float cR) {
    float y = 20.f;

    // Header + Action Buttons
    DrawTextIn(L"显示器", g_gfx.tfPageTitle, {cL, y, cR - 210.f, y + 36.f}, g_theme.text);
    DrawTextIn(L"拖动滑块、滚轮微调或通过快捷键实时调节硬件背光", g_gfx.tfCaption,
               {cL, y + 36.f, cR - 210.f, y + 54.f}, g_theme.textFaint);

    D2D1_RECT_F btnRescan = {cR - 98.f, y + 6.f, cR, y + 38.f};
    D2D1_RECT_F btnPreview = {cR - 204.f, y + 6.f, cR - 106.f, y + 38.f};
    AddHit(btnPreview, HIT_BTN_PREVIEW, 0);
    AddHit(btnRescan, HIT_BTN_RESCAN, 0);
    DrawFluentButton(btnPreview, L"预览浮层", Icon::Brightness, false, IsHovered(HIT_BTN_PREVIEW, 0));
    DrawFluentButton(btnRescan, BrightIsScanning() ? L"扫描中…" : L"重新扫描", Icon::Refresh, false,
                     IsHovered(HIT_BTN_RESCAN, 0));

    y += 70.f;
    int ctrlCnt = CountControllable();

    if (g_displays.empty()) {
        D2D1_RECT_F emptyCard = {cL, y, cR, y + 110.f};
        FillRound(emptyCard, 8.f, g_theme.cardBg);
        StrokeRound({emptyCard.left + 0.5f, emptyCard.top + 0.5f, emptyCard.right - 0.5f, emptyCard.bottom - 0.5f}, 8.f,
                    g_theme.cardBorder, 1.f);
        const wchar_t* msg = BrightIsScanning() ? L"正在扫描连接的显示器…" : L"未检测到可控制的显示器";
        DrawTextIn(msg, g_gfx.tfBodyStrong, {cL + 20.f, y + 26.f, cR - 20.f, y + 52.f}, g_theme.text);
        DrawTextIn(L"请点击右上角「重新扫描」或按 F5 刷新设备列表。", g_gfx.tfCaption,
                   {cL + 20.f, y + 54.f, cR - 20.f, y + 78.f}, g_theme.textFaint);
        return y + 130.f;
    }

    // Master Sync Card (>=2 controllable) OR Compact Preset Bar (1 controllable)
    if (ctrlCnt >= 2) {
        float ch = 100.f;
        D2D1_RECT_F mc = {cL, y, cR, y + ch};
        FillRound(mc, 8.f, g_theme.accentSubtle);
        StrokeRound({mc.left + 0.5f, mc.top + 0.5f, mc.right - 0.5f, mc.bottom - 0.5f}, 8.f,
                    WithAlpha(g_theme.accent, 0.35f), 1.f);

        D2D1_RECT_F icBox = {cL + 16.f, y + 14.f, cL + 50.f, y + 48.f};
        FillRound(icBox, 8.f, WithAlpha(g_theme.accent, 0.22f));
        DrawGlyph(Icon::AllSync, g_gfx.tfIcon16, icBox, g_theme.accent);

        DrawTextIn(L"全部显示器同步", g_gfx.tfBodyStrong, {cL + 62.f, y + 12.f, cL + 220.f, y + 34.f}, g_theme.text);
        DrawTextIn(L"同时调节所有可用显示器的亮度", g_gfx.tfCaption, {cL + 62.f, y + 32.f, cL + 260.f, y + 50.f},
                   g_theme.textFaint);

        // Quick preset chips on right
        static const int kPresets[4] = {25, 50, 75, 100};
        float px = cR - 66.f - 4 * 52.f;
        for (int p : kPresets) {
            D2D1_RECT_F pr = {px, y + 18.f, px + 46.f, y + 42.f};
            AddHit(pr, HIT_PRESET, p);
            wchar_t lbl[12];
            swprintf(lbl, 12, L"%d%%", p);
            DrawFluentButton(pr, lbl, nullptr, false, IsHovered(HIT_PRESET, p));
            px += 52.f;
        }

        int avg = BrightGetTargetPercent(-1);
        wchar_t avgBuf[16];
        swprintf(avgBuf, 16, L"%d%%", avg);
        DrawTextIn(avgBuf, g_gfx.tfPct, {cR - 64.f, y + 14.f, cR - 16.f, y + 44.f}, g_theme.text);

        float sx1 = cL + 62.f, sx2 = cR - 20.f, scy = y + 74.f;
        AddHit({sx1 - 10.f, scy - 16.f, sx2 + 10.f, scy + 16.f}, HIT_MASTER_SLIDER, -1);
        bool sh = IsHovered(HIT_MASTER_SLIDER, -1);
        DrawFluentSlider(sx1, sx2, scy, avg / 100.f, sh, g_dragTarget == -1, true);
        y += ch + 14.f;
    } else if (ctrlCnt == 1) {
        float ch = 48.f;
        D2D1_RECT_F pc = {cL, y, cR, y + ch};
        FillRound(pc, 8.f, g_theme.cardBg);
        StrokeRound({pc.left + 0.5f, pc.top + 0.5f, pc.right - 0.5f, pc.bottom - 0.5f}, 8.f, g_theme.cardBorder, 1.f);
        DrawTextIn(L"快速预设", g_gfx.tfSection, {cL + 16.f, y, cL + 100.f, y + ch}, g_theme.textDim);

        static const int kPresets[4] = {20, 45, 70, 100};
        static const wchar_t* kPLabels[4] = {L"夜间 20%", L"柔和 45%", L"舒适 70%", L"明亮 100%"};
        float availW = (cR - 14.f) - (cL + 100.f);
        float gap = 8.f;
        float bw = (availW - gap * 3.f) / 4.f;
        int curP = BrightGetTargetPercent(g_set.osdSel);
        for (int i = 0; i < 4; ++i) {
            float bx = cL + 100.f + i * (bw + gap);
            D2D1_RECT_F pr = {bx, y + 9.f, bx + bw, y + ch - 9.f};
            AddHit(pr, HIT_PRESET, kPresets[i]);
            DrawFluentButton(pr, kPLabels[i], nullptr, abs(curP - kPresets[i]) <= 1,
                             IsHovered(HIT_PRESET, kPresets[i]));
        }
        y += ch + 14.f;
    }

    // Individual Monitor Cards
    for (int i = 0; i < static_cast<int>(g_displays.size()); ++i) {
        const auto& d = g_displays[i];
        float ch = d.controllable ? 104.f : 76.f;
        D2D1_RECT_F card = {cL, y, cR, y + ch};
        bool cardHov = (g_hoverCard == i);
        bool isTarget = (g_set.osdSel == i);

        FillRound(card, 8.f, cardHov ? g_theme.cardHover : g_theme.cardBg);
        StrokeRound({card.left + 0.5f, card.top + 0.5f, card.right - 0.5f, card.bottom - 0.5f}, 8.f,
                    isTarget && ctrlCnt > 1 ? WithAlpha(g_theme.accent, 0.45f) : g_theme.cardBorder, 1.f);

        // Left monitor icon box
        D2D1_RECT_F ib = {cL + 16.f, y + 16.f, cL + 56.f, y + 56.f};
        FillRound(ib, 8.f, d.controllable ? g_theme.accentSubtle : g_theme.badgeBg);
        DrawGlyph(d.internal ? Icon::Laptop : Icon::Monitor, g_gfx.tfIcon20, ib,
                  d.controllable ? g_theme.accent : g_theme.textDisabled);

        // Name + Metadata badges
        float nameRight = d.controllable ? (cR - 210.f) : (cR - 18.f);
        DrawTextIn(d.name.c_str(), g_gfx.tfBodyStrong, {cL + 68.f, y + 14.f, nameRight, y + 36.f},
                   d.controllable ? g_theme.text : g_theme.textDisabled);

        float bx = cL + 68.f;
        float bcy = y + 46.f;
        if (d.isPrimary) bx += DrawBadge(bx, bcy, L"主屏", true);
        if (!d.connector.empty()) bx += DrawBadge(bx, bcy, d.connector, false);
        if (!d.sub.empty() && d.controllable) bx += DrawBadge(bx, bcy, d.sub, false);
        if (!d.resolution.empty()) bx += DrawBadge(bx, bcy, d.resolution, false);

        if (!d.controllable) {
            DrawTextIn(d.sub.c_str(), g_gfx.tfCaption, {cL + 68.f, y + 40.f, cR - 18.f, y + 62.f}, g_theme.textFaint);
            y += ch + 12.f;
            continue;
        }

        // Right controls: optional target pill (when multiple controllable displays) + [-] 50% [+]
        if (ctrlCnt > 1) {
            D2D1_RECT_F tgtR = {cR - 212.f, y + 16.f, cR - 134.f, y + 42.f};
            AddHit(tgtR, HIT_MON_TARGET, i);
            bool th = IsHovered(HIT_MON_TARGET, i);
            if (isTarget || cardHov || th) {
                DrawFluentButton(tgtR, isTarget ? L"热键目标" : L"设为目标", nullptr, isTarget, th);
            }
        }

        D2D1_RECT_F minusR = {cR - 124.f, y + 16.f, cR - 98.f, y + 42.f};
        D2D1_RECT_F plusR = {cR - 42.f, y + 16.f, cR - 16.f, y + 42.f};
        AddHit(minusR, HIT_MON_MINUS, i);
        AddHit(plusR, HIT_MON_PLUS, i);
        DrawFluentButton(minusR, nullptr, Icon::Remove, false, IsHovered(HIT_MON_MINUS, i));
        DrawFluentButton(plusR, nullptr, Icon::Add, false, IsHovered(HIT_MON_PLUS, i));

        wchar_t pbuf[16];
        swprintf(pbuf, 16, L"%d%%", d.percent);
        DrawTextIn(pbuf, g_gfx.tfPct, {cR - 98.f, y + 14.f, cR - 46.f, y + 44.f}, g_theme.text);

        // Slider
        float sx1 = cL + 68.f, sx2 = cR - 20.f, scy = y + 78.f;
        AddHit({sx1 - 10.f, scy - 16.f, sx2 + 10.f, scy + 16.f}, HIT_MON_SLIDER, i);
        bool sh = IsHovered(HIT_MON_SLIDER, i);
        DrawFluentSlider(sx1, sx2, scy, d.percent / 100.f, sh, g_dragTarget == i, true);

        y += ch + 12.f;
    }

    // Subtle footer tip
    y += 4.f;
    D2D1_RECT_F tip = {cL, y, cR, y + 42.f};
    FillRound(tip, 8.f, WithAlpha(g_theme.cardBg, g_theme.dark ? 0.035f : 0.45f));
    DrawGlyph(Icon::Info, g_gfx.tfIcon14, {cL + 12.f, y, cL + 36.f, y + 42.f}, g_theme.textFaint);
    std::wstring tipTxt = L"按 " + ComboText(g_set.hk[0]) + L" / " + ComboText(g_set.hk[1]) +
                          L" 随时呼出桌面浮层调光；如外接屏无响应，请确认显示器已开启 DDC/CI";
    DrawTextIn(tipTxt.c_str(), g_gfx.tfCaption, {cL + 38.f, y, cR - 14.f, y + 42.f}, g_theme.textFaint);
    return y + 60.f;
}

static float DrawSettingsPage(float cL, float cR) {
    float y = 20.f;
    DrawTextIn(L"设置", g_gfx.tfPageTitle, {cL, y, cR, y + 36.f}, g_theme.text);
    DrawTextIn(L"全局快捷键、快捷浮层位置与应用外观偏好", g_gfx.tfCaption, {cL, y + 36.f, cR, y + 54.f},
               g_theme.textFaint);
    y += 68.f;

    // ---- Section 1: Global Hotkeys ----
    DrawTextIn(L"全局快捷键", g_gfx.tfSection, {cL + 2.f, y, cR, y + 22.f}, g_theme.textDim);
    y += 28.f;

    float rowH = 58.f;
    float card1H = rowH * 4.f;
    D2D1_RECT_F c1 = {cL, y, cR, y + card1H};
    FillRound(c1, 8.f, g_theme.cardBg);
    StrokeRound({c1.left + 0.5f, c1.top + 0.5f, c1.right - 0.5f, c1.bottom - 0.5f}, 8.f, g_theme.cardBorder, 1.f);

    for (int i = 0; i < 3; ++i) {
        float ry = y + i * rowH;
        if (i > 0) {
            g_gfx.brush->SetColor(g_theme.divider);
            g_gfx.dc->DrawLine({cL + 16.f, ry}, {cR - 16.f, ry}, g_gfx.brush, 1.f);
        }
        DrawTextIn(kHkTitles[i], g_gfx.tfBody, {cL + 18.f, ry + 9.f, cR - 230.f, ry + 31.f}, g_theme.text);
        bool conflict = (g_captureHk != i && g_set.hk[i].enabled && !g_set.hk[i].ok);
        DrawTextIn(conflict ? L"热键已被其他程序占用，点击右侧按键框重新录制" : kHkSubs[i],
                   g_gfx.tfCaption, {cL + 18.f, ry + 30.f, cR - 230.f, ry + 49.f},
                   conflict ? g_theme.danger : g_theme.textFaint);

        D2D1_RECT_F chipR = {cR - 216.f, ry + 14.f, cR - 74.f, ry + 44.f};
        D2D1_RECT_F togR = {cR - 58.f, ry + 19.f, cR - 18.f, ry + 39.f};
        AddHit(chipR, HIT_HK_CHIP, i);
        AddHit(togR, HIT_HK_TOGGLE, i);

        bool capturing = (g_captureHk == i);
        std::wstring label = capturing ? L"请按下新组合键…" : ComboText(g_set.hk[i]);
        DrawFluentButton(chipR, label.c_str(), nullptr, capturing, IsHovered(HIT_HK_CHIP, i), false, conflict);
        DrawFluentToggle(togR, g_set.hk[i].enabled, IsHovered(HIT_HK_TOGGLE, i));
    }

    // Row 4: Step size
    {
        float ry = y + 3.f * rowH;
        g_gfx.brush->SetColor(g_theme.divider);
        g_gfx.dc->DrawLine({cL + 16.f, ry}, {cR - 16.f, ry}, g_gfx.brush, 1.f);
        DrawTextIn(L"调节步进幅度", g_gfx.tfBody, {cL + 18.f, ry + 9.f, cR - 220.f, ry + 31.f}, g_theme.text);
        DrawTextIn(L"每次快捷键或鼠标滚轮增减的亮度百分比", g_gfx.tfCaption,
                   {cL + 18.f, ry + 30.f, cR - 220.f, ry + 49.f}, g_theme.textFaint);

        float bw = 54.f, gap = 6.f;
        float bx = cR - 18.f - (bw * 3.f + gap * 2.f);
        for (int i = 0; i < 3; ++i) {
            D2D1_RECT_F r = {bx + i * (bw + gap), ry + 14.f, bx + i * (bw + gap) + bw, ry + 44.f};
            AddHit(r, HIT_STEP_OPT, i);
            DrawFluentButton(r, kStepLabels[i], nullptr, g_set.step == kStepVals[i], IsHovered(HIT_STEP_OPT, i));
        }
    }
    y += card1H + 20.f;

    // ---- Section 2: OSD Position ----
    DrawTextIn(L"快捷浮层 (OSD)", g_gfx.tfSection, {cL + 2.f, y, cR, y + 22.f}, g_theme.textDim);
    y += 28.f;

    float card2H = 148.f;
    D2D1_RECT_F c2 = {cL, y, cR, y + card2H};
    FillRound(c2, 8.f, g_theme.cardBg);
    StrokeRound({c2.left + 0.5f, c2.top + 0.5f, c2.right - 0.5f, c2.bottom - 0.5f}, 8.f, g_theme.cardBorder, 1.f);

    DrawTextIn(L"浮层弹出位置", g_gfx.tfBody, {cL + 18.f, y + 12.f, cR - 18.f, y + 32.f}, g_theme.text);
    DrawTextIn(L"点击任意位置立即在屏幕对应角落预览（默认「下中」还原 Win11 音量条位置）", g_gfx.tfCaption,
               {cL + 18.f, y + 32.f, cR - 18.f, y + 50.f}, g_theme.textFaint);

    // Visual mini-screen frame containing 3x2 buttons
    D2D1_RECT_F frame = {cL + 18.f, y + 58.f, cR - 18.f, y + 134.f};
    FillRound(frame, 6.f, WithAlpha(g_theme.bgFallback, g_theme.dark ? 0.45f : 0.40f));
    StrokeRound({frame.left + 0.5f, frame.top + 0.5f, frame.right - 0.5f, frame.bottom - 0.5f}, 6.f, g_theme.divider,
                1.f);

    float padX = 10.f, padY = 8.f, gx = 10.f, gy = 8.f;
    float cellW = (frame.right - frame.left - padX * 2.f - gx * 2.f) / 3.f;
    float cellH = (frame.bottom - frame.top - padY * 2.f - gy) / 2.f;
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < 3; ++c) {
            int idx = r * 3 + c;
            float rx = frame.left + padX + c * (cellW + gx);
            float ry = frame.top + padY + r * (cellH + gy);
            D2D1_RECT_F pr = {rx, ry, rx + cellW, ry + cellH};
            AddHit(pr, HIT_OSD_POS, idx);
            DrawFluentButton(pr, kPosNames[idx], nullptr, g_set.osdPos == idx, IsHovered(HIT_OSD_POS, idx));
        }
    }
    y += card2H + 20.f;

    // ---- Section 3: General & Appearance ----
    DrawTextIn(L"常规与外观", g_gfx.tfSection, {cL + 2.f, y, cR, y + 22.f}, g_theme.textDim);
    y += 28.f;

    float card3H = rowH * 4.f;
    D2D1_RECT_F c3 = {cL, y, cR, y + card3H};
    FillRound(c3, 8.f, g_theme.cardBg);
    StrokeRound({c3.left + 0.5f, c3.top + 0.5f, c3.right - 0.5f, c3.bottom - 0.5f}, 8.f, g_theme.cardBorder, 1.f);

    // Theme mode row
    {
        float ry = y;
        DrawTextIn(L"应用主题", g_gfx.tfBody, {cL + 18.f, ry + 9.f, cR - 250.f, ry + 31.f}, g_theme.text);
        DrawTextIn(L"同步切换主窗口 Mica、浮层 Acrylic 与托盘菜单配色", g_gfx.tfCaption,
                   {cL + 18.f, ry + 30.f, cR - 250.f, ry + 49.f}, g_theme.textFaint);
        float bw = 72.f, gap = 6.f;
        float bx = cR - 18.f - (bw * 3.f + gap * 2.f);
        for (int i = 0; i < 3; ++i) {
            D2D1_RECT_F r = {bx + i * (bw + gap), ry + 14.f, bx + i * (bw + gap) + bw, ry + 44.f};
            AddHit(r, HIT_THEME_OPT, i);
            DrawFluentButton(r, kThemeLabels[i], nullptr, g_set.themeMode == i, IsHovered(HIT_THEME_OPT, i));
        }
    }

    auto drawToggleRow = [&](int rowIdx, const wchar_t* title, const wchar_t* sub, bool val, HitKind kind) {
        float ry = y + rowIdx * rowH;
        g_gfx.brush->SetColor(g_theme.divider);
        g_gfx.dc->DrawLine({cL + 16.f, ry}, {cR - 16.f, ry}, g_gfx.brush, 1.f);
        DrawTextIn(title, g_gfx.tfBody, {cL + 18.f, ry + 9.f, cR - 80.f, ry + 31.f}, g_theme.text);
        DrawTextIn(sub, g_gfx.tfCaption, {cL + 18.f, ry + 30.f, cR - 80.f, ry + 49.f}, g_theme.textFaint);
        D2D1_RECT_F tr = {cR - 58.f, ry + 19.f, cR - 18.f, ry + 39.f};
        AddHit(tr, kind, 0);
        DrawFluentToggle(tr, val, IsHovered(kind, 0));
    };

    drawToggleRow(1, L"开机自动启动", L"登录 Windows 时自动运行 Luma", g_set.autostart, HIT_TOGGLE_AUTO);
    drawToggleRow(2, L"静默启动（仅托盘）", L"启动时不显示主窗口，仅驻留托盘并启用全局热键", g_set.lite,
                  HIT_TOGGLE_LITE);
    drawToggleRow(3, L"关闭窗口时最小化到托盘", L"点击右上角 × 隐藏到托盘，右键托盘图标可彻底退出", g_set.closeToTray,
                  HIT_TOGGLE_CLOSE);

    return y + card3H + 24.f;
}

static float DrawAboutPage(float cL, float cR) {
    float y = 20.f;
    DrawTextIn(L"关于", g_gfx.tfPageTitle, {cL, y, cR, y + 36.f}, g_theme.text);
    y += 52.f;

    // Hero card
    D2D1_RECT_F hero = {cL, y, cR, y + 108.f};
    FillRound(hero, 8.f, g_theme.cardBg);
    StrokeRound({hero.left + 0.5f, hero.top + 0.5f, hero.right - 0.5f, hero.bottom - 0.5f}, 8.f, g_theme.cardBorder,
                1.f);

    D2D1_RECT_F ib = {cL + 22.f, y + 22.f, cL + 86.f, y + 86.f};
    FillRound(ib, 14.f, g_theme.accentSubtle);
    StrokeRound({ib.left + 0.5f, ib.top + 0.5f, ib.right - 0.5f, ib.bottom - 0.5f}, 14.f,
                WithAlpha(g_theme.accent, 0.35f), 1.f);
    DrawGlyph(Icon::Brightness, g_gfx.tfIcon20, ib, g_theme.accent);

    DrawTextIn(L"Luma", g_gfx.tfTitle, {cL + 104.f, y + 22.f, cR - 20.f, y + 50.f}, g_theme.text);
    DrawBadge(cL + 160.f, y + 36.f, L"v2.0.0", true);
    DrawTextIn(L"轻量原生 Windows 11 外接显示器与笔记本内屏硬件亮度控制工具", g_gfx.tfCaption,
               {cL + 104.f, y + 54.f, cR - 20.f, y + 76.f}, g_theme.textDim);
    y += 122.f;

    // Architecture card
    D2D1_RECT_F arch = {cL, y, cR, y + 132.f};
    FillRound(arch, 8.f, g_theme.cardBg);
    StrokeRound({arch.left + 0.5f, arch.top + 0.5f, arch.right - 0.5f, arch.bottom - 0.5f}, 8.f, g_theme.cardBorder,
                1.f);
    DrawTextIn(L"引擎与隐私", g_gfx.tfSection, {cL + 20.f, y + 14.f, cR - 20.f, y + 34.f}, g_theme.text);
    DrawTextIn(L"• 异步合并写队列：外接显示器走 DDC/CI (VCP 0x10)，笔记本内屏走 WMI，拖动零卡顿", g_gfx.tfCaption,
               {cL + 20.f, y + 42.f, cR - 20.f, y + 64.f}, g_theme.textDim);
    DrawTextIn(L"• 原生 Win11 视觉：Win32 + Direct2D + DirectComposition，支持 Mica / Acrylic 与深浅主题",
               g_gfx.tfCaption, {cL + 20.f, y + 68.f, cR - 20.f, y + 90.f}, g_theme.textDim);
    DrawTextIn(L"• 纯本地单文件：不联网、不收集任何数据，遵循 MIT License 开源许可", g_gfx.tfCaption,
               {cL + 20.f, y + 94.f, cR - 20.f, y + 116.f}, g_theme.textFaint);
    y += 146.f;

    // Shortcuts summary card
    D2D1_RECT_F sc = {cL, y, cR, y + 108.f};
    FillRound(sc, 8.f, g_theme.cardBg);
    StrokeRound({sc.left + 0.5f, sc.top + 0.5f, sc.right - 0.5f, sc.bottom - 0.5f}, 8.f, g_theme.cardBorder, 1.f);
    DrawTextIn(L"快捷操作速查", g_gfx.tfSection, {cL + 20.f, y + 14.f, cR - 20.f, y + 34.f}, g_theme.text);
    DrawTextIn(L"• 长按快捷键可连续平滑调光并自动呼出 Win11 浮层，点击浮层右侧箭头可切换目标显示器",
               g_gfx.tfCaption, {cL + 20.f, y + 42.f, cR - 20.f, y + 64.f}, g_theme.textDim);
    DrawTextIn(L"• 主窗口内按 F5 重新扫描显示器，按 Esc 隐藏到托盘；托盘左键切换窗口，右键打开快捷菜单",
               g_gfx.tfCaption, {cL + 20.f, y + 68.f, cR - 20.f, y + 90.f}, g_theme.textDim);

    return y + 124.f;
}

static void RenderMain() {
    if (!BindSurface(g_sMain)) return;
    g_hits.clear();

    g_gfx.dc->BeginDraw();
    if (g_mica) {
        D2D1_COLOR_F clear = {0.f, 0.f, 0.f, 0.f};
        g_gfx.dc->Clear(&clear);
    } else {
        g_gfx.dc->Clear(&g_theme.bgFallback);
    }

    // Sidebar (unscrolled)
    DrawSidebar();

    // Right elevated Fluent 2 content layer with subtle 8px top-left corner
    D2D1_RECT_F layer = {kSidebarW, 0.f, g_winW + 24.f, g_winH + 24.f};
    FillRound(layer, 8.f, g_theme.layerBg);
    StrokeRound({kSidebarW + 0.5f, 0.5f, g_winW + 24.f, g_winH + 24.f}, 8.f, g_theme.divider, 1.f);

    // Clipped & scrolled content area
    g_gfx.dc->PushAxisAlignedClip({kSidebarW + 1.f, 1.f, g_winW, g_winH}, D2D1_ANTIALIAS_MODE_ALIASED);
    g_gfx.dc->SetTransform(D2D1::Matrix3x2F::Translation(0.f, -g_scrollY));

    float cL = kSidebarW + 28.f;
    float cR = g_winW - 28.f;
    float contentH = 0.f;
    if (g_page == PG_DISPLAY) contentH = DrawDisplayPage(cL, cR);
    else if (g_page == PG_SETTINGS) contentH = DrawSettingsPage(cL, cR);
    else contentH = DrawAboutPage(cL, cR);

    g_maxScrollY = std::max(0.f, contentH - g_winH);
    if (g_scrollY > g_maxScrollY) g_scrollY = g_maxScrollY;

    g_gfx.dc->SetTransform(D2D1::Matrix3x2F::Identity());
    g_gfx.dc->PopAxisAlignedClip();

    // Sleek Fluent scrollbar indicator if scrollable
    if (g_maxScrollY > 1.f) {
        float trackH = g_winH - 16.f;
        float ratio = g_winH / contentH;
        float thumbH = std::max(32.f, trackH * ratio);
        float thumbY = 8.f + (g_scrollY / g_maxScrollY) * (trackH - thumbH);
        FillRound({g_winW - 7.f, thumbY, g_winW - 3.f, thumbY + thumbH}, 2.f, WithAlpha(g_theme.textFaint, 0.42f));
    }

    HRESULT hr = g_gfx.dc->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        RecreateAllGraphics();
        RenderMain();
        return;
    }
    g_sMain.sc->Present(1, 0);
}

// ---------------------------------------------------------------------------
// Input & Interaction
// ---------------------------------------------------------------------------
static void UpdateHover(float x, float y, bool leave) {
    HitKind hk = HIT_NONE;
    int hi = -1;
    int hc = -1;

    if (!leave) {
        // Reverse order so top-most controls win
        for (auto it = g_hits.rbegin(); it != g_hits.rend(); ++it) {
            float ty = it->inContent ? (y + g_scrollY) : y;
            if (it->inContent && x < kSidebarW) continue;
            if (PtInRectF(it->rect, x, ty)) {
                hk = it->kind;
                hi = it->idx;
                break;
            }
        }
        // Detect hovered monitor card on Displays page
        if (g_page == PG_DISPLAY && x >= kSidebarW + 24.f && x <= g_winW - 24.f) {
            float cy = y + g_scrollY;
            float top = 90.f;
            int ctrlCnt = CountControllable();
            if (ctrlCnt >= 2) top += 114.f;
            else if (ctrlCnt == 1) top += 62.f;
            for (int i = 0; i < static_cast<int>(g_displays.size()); ++i) {
                float ch = g_displays[i].controllable ? 104.f : 76.f;
                if (cy >= top && cy <= top + ch) {
                    hc = i;
                    break;
                }
                top += ch + 12.f;
            }
        }
    }

    if (hk != g_hoverKind || hi != g_hoverIdx || hc != g_hoverCard) {
        g_hoverKind = hk;
        g_hoverIdx = hi;
        g_hoverCard = hc;
        InvalidateRect(g_hwnd, nullptr, FALSE);
    }
}

static void ApplySliderDrag(float x) {
    float t = Clamp01((x - g_dragX1) / (g_dragX2 - g_dragX1));
    int pct = static_cast<int>(lroundf(t * 100.f));
    BrightSetPercent(g_dragTarget, pct);
    SyncDisplaysFromEngine();
    TrayUpdateTip();
    if (OsdIsVisible()) OsdSyncState();
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

static void OnMainClick(float x, float y) {
    UpdateHover(x, y, false);
    if (g_hoverKind == HIT_NONE) {
        if (g_captureHk >= 0) {
            g_captureHk = -1;
            ApplyHotkeys();
            InvalidateRect(g_hwnd, nullptr, FALSE);
        }
        return;
    }

    switch (g_hoverKind) {
        case HIT_NAV:
            if (g_page != g_hoverIdx) {
                g_page = g_hoverIdx;
                g_scrollY = 0.f;
                g_captureHk = -1;
                ApplyHotkeys();
                InvalidateRect(g_hwnd, nullptr, FALSE);
            }
            return;

        case HIT_BTN_PREVIEW:
            OsdShow(false);
            return;

        case HIT_BTN_RESCAN:
            BrightRequestRefresh();
            InvalidateRect(g_hwnd, nullptr, FALSE);
            return;

        case HIT_PRESET:
            BrightSetPercent(CountControllable() >= 2 ? -1 : g_set.osdSel, g_hoverIdx);
            SyncDisplaysFromEngine();
            TrayUpdateTip();
            if (OsdIsVisible()) OsdSyncState();
            InvalidateRect(g_hwnd, nullptr, FALSE);
            return;

        case HIT_MASTER_SLIDER:
        case HIT_MON_SLIDER: {
            g_dragTarget = (g_hoverKind == HIT_MASTER_SLIDER) ? -1 : g_hoverIdx;
            float cL = kSidebarW + 28.f;
            float cR = g_winW - 28.f;
            g_dragX1 = (g_dragTarget == -1) ? (cL + 62.f) : (cL + 68.f);
            g_dragX2 = cR - 20.f;
            SetCapture(g_hwnd);
            ApplySliderDrag(x);
            return;
        }

        case HIT_MON_MINUS:
        case HIT_MON_PLUS: {
            int delta = (g_hoverKind == HIT_MON_PLUS) ? g_set.step : -g_set.step;
            BrightAdjustPercent(g_hoverIdx, delta);
            SyncDisplaysFromEngine();
            TrayUpdateTip();
            if (OsdIsVisible()) OsdSyncState();
            InvalidateRect(g_hwnd, nullptr, FALSE);
            return;
        }

        case HIT_MON_TARGET: {
            if (g_set.osdSel == g_hoverIdx) g_set.osdSel = -1;
            else g_set.osdSel = g_hoverIdx;
            SaveSettings();
            TrayUpdateTip();
            if (OsdIsVisible()) OsdSyncState();
            InvalidateRect(g_hwnd, nullptr, FALSE);
            return;
        }

        case HIT_HK_TOGGLE:
            g_set.hk[g_hoverIdx].enabled = !g_set.hk[g_hoverIdx].enabled;
            SaveSettings();
            ApplyHotkeys();
            InvalidateRect(g_hwnd, nullptr, FALSE);
            return;

        case HIT_HK_CHIP:
            g_captureHk = (g_captureHk == g_hoverIdx) ? -1 : g_hoverIdx;
            ApplyHotkeys();
            SetFocus(g_hwnd);
            InvalidateRect(g_hwnd, nullptr, FALSE);
            return;

        case HIT_STEP_OPT:
            g_set.step = kStepVals[g_hoverIdx];
            SaveSettings();
            InvalidateRect(g_hwnd, nullptr, FALSE);
            return;

        case HIT_OSD_POS:
            g_set.osdPos = g_hoverIdx;
            SaveSettings();
            OsdShow(false);
            InvalidateRect(g_hwnd, nullptr, FALSE);
            return;

        case HIT_THEME_OPT:
            g_set.themeMode = g_hoverIdx;
            SaveSettings();
            ApplyAllThemes();
            return;

        case HIT_TOGGLE_AUTO:
            g_set.autostart = !g_set.autostart;
            SetAutoStart(g_set.autostart);
            InvalidateRect(g_hwnd, nullptr, FALSE);
            return;

        case HIT_TOGGLE_LITE:
            g_set.lite = !g_set.lite;
            SaveSettings();
            InvalidateRect(g_hwnd, nullptr, FALSE);
            return;

        case HIT_TOGGLE_CLOSE:
            g_set.closeToTray = !g_set.closeToTray;
            SaveSettings();
            InvalidateRect(g_hwnd, nullptr, FALSE);
            return;

        default:
            break;
    }
}

static bool HandleCaptureKey(UINT vk) {
    if (g_captureHk < 0) return false;
    if (vk == VK_ESCAPE) {
        g_captureHk = -1;
        ApplyHotkeys();
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return true;
    }
    if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS)
        return true;

    UINT mods = 0;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
    if (GetKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;
    if (GetKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;
    if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) mods |= MOD_WIN;
    if (mods == 0) return true;  // Require at least one modifier key

    int i = g_captureHk;
    g_set.hk[i].mods = mods;
    g_set.hk[i].vk = vk;
    g_set.hk[i].enabled = true;
    g_captureHk = -1;
    SaveSettings();
    ApplyHotkeys();
    InvalidateRect(g_hwnd, nullptr, FALSE);
    return true;
}

static LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_CREATE:
            g_hwnd = hwnd;
            g_scale = static_cast<float>(GetDpiForWindow(hwnd)) / 96.f;
            ApplyMainBackdrop(hwnd, g_mica);
            return 0;

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize.x = static_cast<LONG>(lroundf(kMinW * g_scale));
            mmi->ptMinTrackSize.y = static_cast<LONG>(lroundf(kMinH * g_scale));
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(hwnd, &ps);
            RenderMain();
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_SIZE: {
            UINT w = LOWORD(lp), h = HIWORD(lp);
            if (w > 0 && h > 0) {
                g_winW = static_cast<float>(w) / g_scale;
                g_winH = static_cast<float>(h) / g_scale;
                g_sMain.scale = g_scale;
                ResizeSurface(g_sMain, w, h);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_DPICHANGED: {
            g_scale = static_cast<float>(HIWORD(wp)) / 96.f;
            g_sMain.scale = g_scale;
            auto* r = reinterpret_cast<RECT*>(lp);
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }

        case WM_MOUSEMOVE: {
            float x = static_cast<float>(GET_X_LPARAM(lp)) / g_scale;
            float y = static_cast<float>(GET_Y_LPARAM(lp)) / g_scale;
            if (g_dragTarget >= -1) {
                ApplySliderDrag(x);
                return 0;
            }
            UpdateHover(x, y, false);
            if (!g_trackingLeave) {
                TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                g_trackingLeave = true;
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            g_trackingLeave = false;
            if (g_dragTarget < -1) UpdateHover(0.f, 0.f, true);
            return 0;

        case WM_LBUTTONDOWN: {
            SetFocus(hwnd);
            float x = static_cast<float>(GET_X_LPARAM(lp)) / g_scale;
            float y = static_cast<float>(GET_Y_LPARAM(lp)) / g_scale;
            OnMainClick(x, y);
            return 0;
        }

        case WM_LBUTTONUP:
            if (g_dragTarget >= -1) {
                float x = static_cast<float>(GET_X_LPARAM(lp)) / g_scale;
                ApplySliderDrag(x);
                g_dragTarget = -2;
                ReleaseCapture();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_CAPTURECHANGED:
            g_dragTarget = -2;
            return 0;

        case WM_MOUSEWHEEL: {
            int wheel = GET_WHEEL_DELTA_WPARAM(wp);
            int delta = wheel > 0 ? g_set.step : -g_set.step;
            // On Displays page: wheel directly over a slider (or card when not scrollable) adjusts brightness
            if (g_page == PG_DISPLAY) {
                if (g_hoverKind == HIT_MASTER_SLIDER) {
                    BrightAdjustPercent(-1, delta);
                    SyncDisplaysFromEngine();
                    TrayUpdateTip();
                    if (OsdIsVisible()) OsdSyncState();
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                int monIdx = (g_hoverKind == HIT_MON_SLIDER) ? g_hoverIdx : (g_maxScrollY <= 1.f ? g_hoverCard : -1);
                if (monIdx >= 0 && monIdx < static_cast<int>(g_displays.size()) && g_displays[monIdx].controllable) {
                    BrightAdjustPercent(monIdx, delta);
                    SyncDisplaysFromEngine();
                    TrayUpdateTip();
                    if (OsdIsVisible()) OsdSyncState();
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
            // Otherwise smooth vertical page scroll
            if (g_maxScrollY > 1.f) {
                g_scrollY = std::clamp(g_scrollY - (wheel > 0 ? 48.f : -48.f), 0.f, g_maxScrollY);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_SYSKEYDOWN:
        case WM_KEYDOWN:
            if (HandleCaptureKey(static_cast<UINT>(wp))) return 0;
            if (wp == VK_ESCAPE) {
                if (g_page != PG_DISPLAY) {
                    g_page = PG_DISPLAY;
                    g_scrollY = 0.f;
                    g_captureHk = -1;
                    ApplyHotkeys();
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else {
                    ShowWindow(hwnd, SW_HIDE);
                }
                return 0;
            }
            if (wp == VK_F5) {
                BrightRequestRefresh();
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;

        case WM_TIMER:
            if (wp == TIMER_POLL) {
                if ((IsWindowVisible(hwnd) || OsdIsVisible()) && g_dragTarget < -1) {
                    BrightRequestPoll();
                }
                return 0;
            }
            break;

        case WM_APP_BRIGHT_CHANGED:
            SyncDisplaysFromEngine();
            OsdSyncState();
            TrayUpdateTip();
            if (IsWindowVisible(hwnd)) InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_HOTKEY: {
            UINT id = static_cast<UINT>(wp) - kHotkeyIdBase;
            if (id == 0) DoAdjustHotkey(g_set.step);
            else if (id == 1) DoAdjustHotkey(-g_set.step);
            else if (id == 2) OsdToggle();
            return 0;
        }

        case WM_TRAY:
            if (LOWORD(lp) == WM_LBUTTONUP) {
                if (IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_HIDE);
                else {
                    ShowWindow(hwnd, SW_SHOWNORMAL);
                    SetForegroundWindow(hwnd);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            } else if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) {
                TrayShowMenu();
            }
            return 0;

        case WM_DISPLAYCHANGE:
            BrightRequestRefresh();
            return 0;

        case WM_SETTINGCHANGE:
        case WM_DWMCOLORIZATIONCOLORCHANGED:
            ApplyAllThemes();
            return 0;

        case WM_CLOSE:
            if (!g_forceExit && g_set.closeToTray) {
                ShowWindow(hwnd, SW_HIDE);
                return 0;
            }
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, TIMER_POLL);
            for (UINT i = 0; i < kHotkeyCount; ++i) UnregisterHotKey(hwnd, kHotkeyIdBase + i);
            TrayShutdown();
            OsdShutdown();
            BrightShutdown();
            DestroySurface(g_sMain);
            GfxShutdown();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR cmd, int) {
    g_inst = inst;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    HANDLE mtx = CreateMutexW(nullptr, TRUE, L"Local\\LumaBrightnessTool-Mutex");
    if (mtx && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND old = FindWindowW(kMainClass, nullptr);
        if (old) {
            ShowWindow(old, SW_SHOWNORMAL);
            SetForegroundWindow(old);
        }
        return 0;
    }

    LoadSettings();
    RefreshTheme(g_set.themeMode);

    if (!GfxInit()) {
        MessageBoxW(nullptr, L"Direct2D / DirectComposition 图形初始化失败", L"Luma", MB_ICONERROR);
        return 1;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kMainClass;
    wc.hIcon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
    wc.hIconSm = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    if (!RegisterClassExW(&wc)) return 1;

    DWORD style = WS_OVERLAPPEDWINDOW;
    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    UINT sysDpi = GetDpiForSystem();
    float initScale = static_cast<float>(sysDpi) / 96.f;
    RECT wr = {0, 0, static_cast<LONG>(lroundf(kDefaultW * initScale)),
               static_cast<LONG>(lroundf(kDefaultH * initScale))};
    AdjustWindowRectExForDpi(&wr, style, FALSE, WS_EX_NOREDIRECTIONBITMAP, sysDpi);
    int outerW = wr.right - wr.left;
    int outerH = wr.bottom - wr.top;
    int x = std::max(0, (sw - outerW) / 2);
    int y = std::max(0, (sh - outerH) / 2 - 20);

    HWND hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, kMainClass, L"Luma", style, x, y, outerW, outerH, nullptr,
                                nullptr, inst, nullptr);
    if (!hwnd) return 1;

    RECT rc{};
    GetClientRect(hwnd, &rc);
    g_sMain.scale = g_scale;
    g_winW = static_cast<float>(rc.right) / g_scale;
    g_winH = static_cast<float>(rc.bottom) / g_scale;
    if (!CreateSurface(g_sMain, hwnd, static_cast<UINT>(rc.right), static_cast<UINT>(rc.bottom > 0 ? rc.bottom : 1))) {
        MessageBoxW(hwnd, L"主窗口渲染表面初始化失败", L"Luma", MB_ICONERROR);
        return 1;
    }

    if (!OsdInit(inst, OnOsdChanged)) {
        MessageBoxW(hwnd, L"快捷浮层初始化失败", L"Luma", MB_ICONERROR);
        return 1;
    }

    TrayInit(inst, hwnd, OnTrayCommand);
    BrightInit(hwnd);
    ApplyHotkeys();
    SetTimer(hwnd, TIMER_POLL, 5000, nullptr);

    bool startHidden = g_set.lite || (cmd && wcsstr(cmd, L"--background") != nullptr);
    if (!startHidden) {
        ShowWindow(hwnd, SW_SHOWNORMAL);
        UpdateWindow(hwnd);
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    CoUninitialize();
    if (mtx) CloseHandle(mtx);
    return 0;
}
