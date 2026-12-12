#pragma once
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <dcomp.h>

struct Surface {
    IDXGISwapChain1* sc = nullptr;
    IDCompositionTarget* target = nullptr;
    IDCompositionVisual* visual = nullptr;
    ID2D1Bitmap1* bmp = nullptr;
    float scale = 1.f;
};

struct Theme {
    bool dark = true;
    D2D1_COLOR_F text{};
    D2D1_COLOR_F textDim{};
    D2D1_COLOR_F textFaint{};
    D2D1_COLOR_F textDisabled{};
    D2D1_COLOR_F textOnAccent{};

    D2D1_COLOR_F accent{};
    D2D1_COLOR_F accentHover{};
    D2D1_COLOR_F accentSubtle{};
    D2D1_COLOR_F accentBorder{};

    D2D1_COLOR_F bgFallback{};
    D2D1_COLOR_F layerBg{};
    D2D1_COLOR_F cardBg{};
    D2D1_COLOR_F cardHover{};
    D2D1_COLOR_F cardBorder{};
    D2D1_COLOR_F ctrlBg{};
    D2D1_COLOR_F ctrlHover{};
    D2D1_COLOR_F ctrlBorder{};
    D2D1_COLOR_F subtleHover{};
    D2D1_COLOR_F subtleSelected{};
    D2D1_COLOR_F divider{};

    D2D1_COLOR_F trackBg{};
    D2D1_COLOR_F thumbOuter{};
    D2D1_COLOR_F thumbStroke{};
    D2D1_COLOR_F toggleOffTrack{};
    D2D1_COLOR_F toggleOffBorder{};
    D2D1_COLOR_F toggleKnobOff{};

    D2D1_COLOR_F osdTint{};
    D2D1_COLOR_F osdFallback{};
    D2D1_COLOR_F osdBorder{};
    D2D1_COLOR_F menuTint{};
    D2D1_COLOR_F menuFallback{};
    D2D1_COLOR_F danger{};
    D2D1_COLOR_F badgeBg{};
};

struct GfxState {
    ID3D11Device* d3d = nullptr;
    ID3D11DeviceContext* d3dCtx = nullptr;
    IDXGIFactory2* dxgiFactory = nullptr;
    IDCompositionDevice* compDevice = nullptr;
    ID2D1Factory1* d2dFactory = nullptr;
    ID2D1Device* d2dDevice = nullptr;
    ID2D1DeviceContext* dc = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;
    ID2D1StrokeStyle* roundStroke = nullptr;
    IDWriteFactory* writeFactory = nullptr;

    IDWriteTextFormat* tfPageTitle = nullptr;
    IDWriteTextFormat* tfTitle = nullptr;
    IDWriteTextFormat* tfSection = nullptr;
    IDWriteTextFormat* tfBody = nullptr;
    IDWriteTextFormat* tfBodyStrong = nullptr;
    IDWriteTextFormat* tfCaption = nullptr;
    IDWriteTextFormat* tfCaptionRight = nullptr;
    IDWriteTextFormat* tfMicro = nullptr;
    IDWriteTextFormat* tfChip = nullptr;
    IDWriteTextFormat* tfPct = nullptr;
    IDWriteTextFormat* tfOsdNum = nullptr;
    IDWriteTextFormat* tfIcon12 = nullptr;
    IDWriteTextFormat* tfIcon14 = nullptr;
    IDWriteTextFormat* tfIcon16 = nullptr;
    IDWriteTextFormat* tfIcon20 = nullptr;
    IDWriteInlineObject* ellipsisBody = nullptr;
    IDWriteInlineObject* ellipsisCaption = nullptr;
    bool hasFluentIcons = false;
};

extern GfxState g_gfx;
extern Theme g_theme;

// Fluent Icon glyphs (Segoe Fluent Icons / Segoe MDL2 Assets)
namespace Icon {
static constexpr const wchar_t* Brightness = L"\uE706";
static constexpr const wchar_t* Monitor    = L"\uE7F4";
static constexpr const wchar_t* Laptop     = L"\uE7F8";
static constexpr const wchar_t* Settings   = L"\uE713";
static constexpr const wchar_t* Info       = L"\uE946";
static constexpr const wchar_t* Refresh    = L"\uE72C";
static constexpr const wchar_t* ChevronUp  = L"\uE70E";
static constexpr const wchar_t* ChevronDn  = L"\uE70D";
static constexpr const wchar_t* Check      = L"\uE73E";
static constexpr const wchar_t* Add        = L"\uE710";
static constexpr const wchar_t* Remove     = L"\uE738";
static constexpr const wchar_t* Power      = L"\uE7E8";
static constexpr const wchar_t* Window     = L"\uE737";
static constexpr const wchar_t* AllSync    = L"\uE71B";
}  // namespace Icon

bool GfxInit();
void GfxShutdown();
bool GfxRecreateAll();  // Re-init after device lost; caller re-creates surfaces

bool CreateSurface(Surface& s, HWND hwnd, UINT w, UINT h);
void DestroySurface(Surface& s);
void ResizeSurface(Surface& s, UINT w, UINT h);
bool BindSurface(Surface& s);

void RefreshTheme(int themeMode);
void ApplyMainBackdrop(HWND hwnd, bool& micaOk);
void ApplyPopupBackdrop(HWND hwnd, bool& acrylicOk);

// Color helpers
inline float Clamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }
D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float a);
D2D1_COLOR_F Lighten(D2D1_COLOR_F c, float amount);
D2D1_COLOR_F Darken(D2D1_COLOR_F c, float amount);

// Drawing primitives
void FillRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c);
void StrokeRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c, float width = 1.f);
void DrawTextIn(const wchar_t* s, IDWriteTextFormat* fmt, const D2D1_RECT_F& r, const D2D1_COLOR_F& c);
void DrawGlyph(const wchar_t* glyph, IDWriteTextFormat* iconFmt, const D2D1_RECT_F& r, const D2D1_COLOR_F& c);
void DrawSunVector(float cx, float cy, float r, const D2D1_COLOR_F& c);

// Fluent 2 controls
void DrawFluentSlider(float x1, float x2, float cy, float t, bool hover, bool dragging, bool showThumb = true);
void DrawFluentToggle(const D2D1_RECT_F& r, bool on, bool hover);
void DrawFluentButton(const D2D1_RECT_F& r, const wchar_t* label, const wchar_t* glyph, bool selected, bool hover,
                      bool accentFill = false, bool dangerText = false);
