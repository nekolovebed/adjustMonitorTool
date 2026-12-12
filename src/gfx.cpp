#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "gfx.h"

#include <dwmapi.h>
#include <cmath>
#include <cwchar>

GfxState g_gfx;
Theme g_theme;

namespace {

static const IID kIID_IDXGIDevice = {0x54ec77fa, 0x1377, 0x44e6, {0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c}};
static const IID kIID_IDXGIFactory2 = {0x50c83a1c, 0xe072, 0x4c48, {0x87, 0xb0, 0x36, 0x30, 0xfa, 0x36, 0xa6, 0xd0}};
static const IID kIID_IDXGISurface = {0xcafcb56c, 0x6ac3, 0x4889, {0xbf, 0x47, 0x9e, 0x23, 0xbb, 0xd2, 0x60, 0xec}};
static const IID kIID_ID2D1Factory1 = {0xbb12d362, 0xdaee, 0x4b9a, {0xaa, 0x1d, 0x14, 0xba, 0x40, 0x1c, 0xfa, 0x1f}};
static const IID kIID_IDCompositionDevice = {0xc37ea93a, 0xe7aa, 0x450d, {0xb1, 0x6f, 0x97, 0x46, 0xcb, 0x04, 0x07, 0xf3}};
static const IID kIID_IDWriteFactory = {0xb859ee5a, 0xd838, 0x4b5b, {0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48}};

static bool IsSystemLight() {
    DWORD val = 0, sz = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val, &sz) == ERROR_SUCCESS) {
        return val != 0;
    }
    return false;
}

static D2D1_COLOR_F LoadSystemAccent(bool dark) {
    DWORD v = 0, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", RRF_RT_REG_DWORD, nullptr,
                     &v, &sz) == ERROR_SUCCESS) {
        float r = static_cast<float>(v & 0xFF) / 255.f;
        float g = static_cast<float>((v >> 8) & 0xFF) / 255.f;
        float b = static_cast<float>((v >> 16) & 0xFF) / 255.f;
        if (r + g + b > 0.12f) {
            D2D1_COLOR_F c = {r, g, b, 1.f};
            float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
            if (dark && lum < 0.48f) c = Lighten(c, 0.36f);
            if (!dark && lum > 0.55f) c = Darken(c, 0.28f);
            return c;
        }
    }
    return dark ? D2D1_COLOR_F{0.376f, 0.804f, 1.00f, 1.f} : D2D1_COLOR_F{0.00f, 0.373f, 0.722f, 1.f};
}

static bool HasFontFamily(IDWriteFactory* wf, const wchar_t* family) {
    IDWriteFontCollection* col = nullptr;
    if (FAILED(wf->GetSystemFontCollection(&col, FALSE)) || !col) return false;
    UINT32 idx = 0;
    BOOL exists = FALSE;
    col->FindFamilyName(family, &idx, &exists);
    col->Release();
    return exists != FALSE;
}

static IDWriteTextFormat* MakeFmt(const wchar_t* family, float size, DWRITE_FONT_WEIGHT weight,
                                  DWRITE_TEXT_ALIGNMENT align, bool wrap = false) {
    IDWriteTextFormat* f = nullptr;
    if (FAILED(g_gfx.writeFactory->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                                    DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", &f)))
        return nullptr;
    f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    f->SetTextAlignment(align);
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    return f;
}

static bool MakeTargetBitmap(Surface& s) {
    IDXGISurface* surf = nullptr;
    if (FAILED(s.sc->GetBuffer(0, kIID_IDXGISurface, reinterpret_cast<void**>(&surf))) || !surf) return false;
    D2D1_BITMAP_PROPERTIES1 props = {};
    props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    props.dpiX = 96.f * s.scale;
    props.dpiY = 96.f * s.scale;
    HRESULT hr = g_gfx.dc->CreateBitmapFromDxgiSurface(surf, &props, &s.bmp);
    surf->Release();
    return SUCCEEDED(hr);
}

static void ReleaseTextFormats() {
    auto rel = [](auto*& p) {
        if (p) {
            p->Release();
            p = nullptr;
        }
    };
    rel(g_gfx.ellipsisBody);
    rel(g_gfx.ellipsisCaption);
    rel(g_gfx.tfPageTitle);
    rel(g_gfx.tfTitle);
    rel(g_gfx.tfSection);
    rel(g_gfx.tfBody);
    rel(g_gfx.tfBodyStrong);
    rel(g_gfx.tfCaption);
    rel(g_gfx.tfCaptionRight);
    rel(g_gfx.tfMicro);
    rel(g_gfx.tfChip);
    rel(g_gfx.tfPct);
    rel(g_gfx.tfOsdNum);
    rel(g_gfx.tfIcon12);
    rel(g_gfx.tfIcon14);
    rel(g_gfx.tfIcon16);
    rel(g_gfx.tfIcon20);
}

static bool CreateDeviceResources() {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                  D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_1};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 5, D3D11_SDK_VERSION,
                                   &g_gfx.d3d, nullptr, &g_gfx.d3dCtx);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, 5, D3D11_SDK_VERSION, &g_gfx.d3d,
                               nullptr, &g_gfx.d3dCtx);
        if (FAILED(hr)) return false;
    }

    IDXGIDevice* dxgiDevice = nullptr;
    if (FAILED(g_gfx.d3d->QueryInterface(kIID_IDXGIDevice, reinterpret_cast<void**>(&dxgiDevice))) || !dxgiDevice)
        return false;

    if (FAILED(g_gfx.d2dFactory->CreateDevice(dxgiDevice, &g_gfx.d2dDevice)) || !g_gfx.d2dDevice) {
        dxgiDevice->Release();
        return false;
    }
    if (FAILED(g_gfx.d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &g_gfx.dc)) || !g_gfx.dc) {
        dxgiDevice->Release();
        return false;
    }
    if (FAILED(g_gfx.dc->CreateSolidColorBrush(D2D1_COLOR_F{1, 1, 1, 1}, &g_gfx.brush)) || !g_gfx.brush) {
        dxgiDevice->Release();
        return false;
    }

    IDXGIAdapter* adapter = nullptr;
    dxgiDevice->GetAdapter(&adapter);
    if (!adapter) {
        dxgiDevice->Release();
        return false;
    }
    HRESULT hf = adapter->GetParent(kIID_IDXGIFactory2, reinterpret_cast<void**>(&g_gfx.dxgiFactory));
    adapter->Release();
    if (FAILED(hf) || !g_gfx.dxgiFactory) {
        dxgiDevice->Release();
        return false;
    }

    if (FAILED(DCompositionCreateDevice(dxgiDevice, kIID_IDCompositionDevice,
                                        reinterpret_cast<void**>(&g_gfx.compDevice))) ||
        !g_gfx.compDevice) {
        dxgiDevice->Release();
        return false;
    }
    dxgiDevice->Release();
    return true;
}

static void ReleaseDeviceResources() {
    if (g_gfx.dc) g_gfx.dc->SetTarget(nullptr);
    auto rel = [](auto*& p) {
        if (p) {
            p->Release();
            p = nullptr;
        }
    };
    rel(g_gfx.brush);
    rel(g_gfx.dc);
    rel(g_gfx.d2dDevice);
    rel(g_gfx.compDevice);
    rel(g_gfx.dxgiFactory);
    rel(g_gfx.d3dCtx);
    rel(g_gfx.d3d);
}

}  // namespace

D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float a) {
    c.a = a;
    return c;
}

D2D1_COLOR_F Lighten(D2D1_COLOR_F c, float amount) {
    return {c.r + (1.f - c.r) * amount, c.g + (1.f - c.g) * amount, c.b + (1.f - c.b) * amount, c.a};
}

D2D1_COLOR_F Darken(D2D1_COLOR_F c, float amount) {
    float k = 1.f - amount;
    return {c.r * k, c.g * k, c.b * k, c.a};
}

void RefreshTheme(int themeMode) {
    bool dark = (themeMode == 1) ? true : (themeMode == 2 ? false : !IsSystemLight());
    Theme t{};
    t.dark = dark;
    t.accent = LoadSystemAccent(dark);
    float accLum = 0.2126f * t.accent.r + 0.7152f * t.accent.g + 0.0722f * t.accent.b;
    t.textOnAccent = (accLum > 0.56f) ? D2D1_COLOR_F{0.05f, 0.05f, 0.05f, 1.f} : D2D1_COLOR_F{1.f, 1.f, 1.f, 1.f};

    if (dark) {
        t.accentHover = Lighten(t.accent, 0.14f);
        t.accentSubtle = WithAlpha(t.accent, 0.16f);
        t.accentBorder = WithAlpha(t.accent, 0.72f);

        t.text = {1.f, 1.f, 1.f, 1.00f};
        t.textDim = {1.f, 1.f, 1.f, 0.78f};
        t.textFaint = {1.f, 1.f, 1.f, 0.54f};
        t.textDisabled = {1.f, 1.f, 1.f, 0.36f};

        t.bgFallback = {0.125f, 0.125f, 0.125f, 1.f};       // #202020
        t.layerBg = {1.f, 1.f, 1.f, 0.036f};                 // LayerFillColorDefault
        t.cardBg = {1.f, 1.f, 1.f, 0.055f};                  // CardBackgroundFillColorDefault
        t.cardHover = {1.f, 1.f, 1.f, 0.082f};               // CardBackground hover
        t.cardBorder = {1.f, 1.f, 1.f, 0.078f};              // CardStrokeColorDefault
        t.ctrlBg = {1.f, 1.f, 1.f, 0.060f};                  // ControlFillColorDefault
        t.ctrlHover = {1.f, 1.f, 1.f, 0.095f};               // ControlFillColorSecondary
        t.ctrlBorder = {1.f, 1.f, 1.f, 0.095f};              // ControlStrokeColorDefault
        t.subtleHover = {1.f, 1.f, 1.f, 0.060f};             // SubtleFillColorSecondary
        t.subtleSelected = {1.f, 1.f, 1.f, 0.075f};          // Selected nav item
        t.divider = {1.f, 1.f, 1.f, 0.080f};                 // DividerStrokeColorDefault

        t.trackBg = {1.f, 1.f, 1.f, 0.28f};
        t.thumbOuter = {0.27f, 0.27f, 0.27f, 1.f};           // Fluent 2 dark thumb outer ring
        t.thumbStroke = {1.f, 1.f, 1.f, 0.14f};
        t.toggleOffTrack = {1.f, 1.f, 1.f, 0.04f};
        t.toggleOffBorder = {1.f, 1.f, 1.f, 0.56f};
        t.toggleKnobOff = {1.f, 1.f, 1.f, 0.78f};

        t.osdTint = {0.14f, 0.14f, 0.15f, 0.42f};            // Over Win11 Acrylic
        t.osdFallback = {0.165f, 0.165f, 0.175f, 0.96f};
        t.osdBorder = {1.f, 1.f, 1.f, 0.11f};
        t.menuTint = {0.13f, 0.13f, 0.14f, 0.45f};
        t.menuFallback = {0.155f, 0.155f, 0.165f, 0.97f};
        t.danger = {1.00f, 0.60f, 0.55f, 1.f};
        t.badgeBg = {1.f, 1.f, 1.f, 0.08f};
    } else {
        t.accentHover = Darken(t.accent, 0.10f);
        t.accentSubtle = WithAlpha(t.accent, 0.12f);
        t.accentBorder = WithAlpha(t.accent, 0.65f);

        t.text = {0.09f, 0.09f, 0.09f, 0.92f};
        t.textDim = {0.09f, 0.09f, 0.09f, 0.68f};
        t.textFaint = {0.09f, 0.09f, 0.09f, 0.50f};
        t.textDisabled = {0.09f, 0.09f, 0.09f, 0.34f};

        t.bgFallback = {0.953f, 0.953f, 0.953f, 1.f};        // #F3F3F3
        t.layerBg = {1.f, 1.f, 1.f, 0.52f};
        t.cardBg = {1.f, 1.f, 1.f, 0.72f};
        t.cardHover = {1.f, 1.f, 1.f, 0.88f};
        t.cardBorder = {0.f, 0.f, 0.f, 0.075f};
        t.ctrlBg = {1.f, 1.f, 1.f, 0.72f};
        t.ctrlHover = {0.97f, 0.97f, 0.97f, 0.88f};
        t.ctrlBorder = {0.f, 0.f, 0.f, 0.11f};
        t.subtleHover = {0.f, 0.f, 0.f, 0.042f};
        t.subtleSelected = {0.f, 0.f, 0.f, 0.055f};
        t.divider = {0.f, 0.f, 0.f, 0.080f};

        t.trackBg = {0.f, 0.f, 0.f, 0.22f};
        t.thumbOuter = {1.f, 1.f, 1.f, 1.f};
        t.thumbStroke = {0.f, 0.f, 0.f, 0.16f};
        t.toggleOffTrack = {0.f, 0.f, 0.f, 0.03f};
        t.toggleOffBorder = {0.f, 0.f, 0.f, 0.48f};
        t.toggleKnobOff = {0.f, 0.f, 0.f, 0.58f};

        t.osdTint = {0.98f, 0.98f, 0.99f, 0.56f};
        t.osdFallback = {0.965f, 0.965f, 0.975f, 0.96f};
        t.osdBorder = {0.f, 0.f, 0.f, 0.095f};
        t.menuTint = {0.98f, 0.98f, 0.99f, 0.58f};
        t.menuFallback = {0.97f, 0.97f, 0.98f, 0.97f};
        t.danger = {0.77f, 0.17f, 0.11f, 1.f};
        t.badgeBg = {0.f, 0.f, 0.f, 0.06f};
    }

    g_theme = t;
}

void ApplyMainBackdrop(HWND hwnd, bool& micaOk) {
    BOOL dark = g_theme.dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

    int corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));

    // Match titlebar cleanly to Mica base tone so ColorPrevalence=1 doesn't stain it bright accent blue
    COLORREF capColor = g_theme.dark ? RGB(32, 32, 32) : RGB(243, 243, 243);
    COLORREF txtColor = g_theme.dark ? RGB(240, 240, 240) : RGB(24, 24, 24);
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &capColor, sizeof(capColor));
    DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, &txtColor, sizeof(txtColor));

    MARGINS m = {-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd, &m);

    int backdrop = DWMSBT_MAINWINDOW;
    micaOk = SUCCEEDED(DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop)));
}

void ApplyPopupBackdrop(HWND hwnd, bool& acrylicOk) {
    BOOL dark = g_theme.dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

    int corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));

    MARGINS m = {-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd, &m);

    int backdrop = DWMSBT_TRANSIENTWINDOW;  // Win11 Acrylic frosted glass + OS flyout shadow
    acrylicOk = SUCCEEDED(DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop)));
}

bool GfxInit() {
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, kIID_IDWriteFactory,
                                   reinterpret_cast<IUnknown**>(&g_gfx.writeFactory))) ||
        !g_gfx.writeFactory)
        return false;

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, kIID_ID2D1Factory1, nullptr,
                                 reinterpret_cast<void**>(&g_gfx.d2dFactory))) ||
        !g_gfx.d2dFactory)
        return false;

    const wchar_t* dispFont = HasFontFamily(g_gfx.writeFactory, L"Segoe UI Variable Display")
                                  ? L"Segoe UI Variable Display"
                                  : L"Segoe UI";
    const wchar_t* textFont = HasFontFamily(g_gfx.writeFactory, L"Segoe UI Variable Text")
                                  ? L"Segoe UI Variable Text"
                                  : L"Segoe UI";

    const wchar_t* iconFont = nullptr;
    if (HasFontFamily(g_gfx.writeFactory, L"Segoe Fluent Icons")) {
        iconFont = L"Segoe Fluent Icons";
        g_gfx.hasFluentIcons = true;
    } else if (HasFontFamily(g_gfx.writeFactory, L"Segoe MDL2 Assets")) {
        iconFont = L"Segoe MDL2 Assets";
        g_gfx.hasFluentIcons = true;
    }

    g_gfx.tfPageTitle = MakeFmt(dispFont, 24.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    g_gfx.tfTitle = MakeFmt(dispFont, 18.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    g_gfx.tfSection = MakeFmt(textFont, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    g_gfx.tfBody = MakeFmt(textFont, 14.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    g_gfx.tfBodyStrong = MakeFmt(textFont, 14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    g_gfx.tfCaption = MakeFmt(textFont, 12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    g_gfx.tfCaptionRight = MakeFmt(textFont, 12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
    g_gfx.tfMicro = MakeFmt(textFont, 11.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
    g_gfx.tfChip = MakeFmt(textFont, 12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
    g_gfx.tfPct = MakeFmt(dispFont, 18.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING);
    g_gfx.tfOsdNum = MakeFmt(dispFont, 17.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING);

    if (iconFont) {
        g_gfx.tfIcon12 = MakeFmt(iconFont, 12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        g_gfx.tfIcon14 = MakeFmt(iconFont, 14.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        g_gfx.tfIcon16 = MakeFmt(iconFont, 16.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        g_gfx.tfIcon20 = MakeFmt(iconFont, 20.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    DWRITE_TRIMMING trim = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    if (g_gfx.tfBody && g_gfx.writeFactory->CreateEllipsisTrimmingSign(g_gfx.tfBody, &g_gfx.ellipsisBody) == S_OK) {
        g_gfx.tfBody->SetTrimming(&trim, g_gfx.ellipsisBody);
    }
    if (g_gfx.tfCaption &&
        g_gfx.writeFactory->CreateEllipsisTrimmingSign(g_gfx.tfCaption, &g_gfx.ellipsisCaption) == S_OK) {
        g_gfx.tfCaption->SetTrimming(&trim, g_gfx.ellipsisCaption);
    }

    D2D1_STROKE_STYLE_PROPERTIES ssp = {};
    ssp.startCap = D2D1_CAP_STYLE_ROUND;
    ssp.endCap = D2D1_CAP_STYLE_ROUND;
    g_gfx.d2dFactory->CreateStrokeStyle(ssp, nullptr, 0, &g_gfx.roundStroke);

    return CreateDeviceResources();
}

bool GfxRecreateAll() {
    ReleaseDeviceResources();
    return CreateDeviceResources();
}

void GfxShutdown() {
    ReleaseDeviceResources();
    ReleaseTextFormats();
    if (g_gfx.roundStroke) {
        g_gfx.roundStroke->Release();
        g_gfx.roundStroke = nullptr;
    }
    if (g_gfx.d2dFactory) {
        g_gfx.d2dFactory->Release();
        g_gfx.d2dFactory = nullptr;
    }
    if (g_gfx.writeFactory) {
        g_gfx.writeFactory->Release();
        g_gfx.writeFactory = nullptr;
    }
}

void DestroySurface(Surface& s) {
    if (s.bmp) { s.bmp->Release(); s.bmp = nullptr; }
    if (s.target) { s.target->Release(); s.target = nullptr; }
    if (s.visual) { s.visual->Release(); s.visual = nullptr; }
    if (s.sc) { s.sc->Release(); s.sc = nullptr; }
}

bool CreateSurface(Surface& s, HWND hwnd, UINT w, UINT h) {
    DestroySurface(s);
    if (!g_gfx.dxgiFactory || !g_gfx.compDevice || !g_gfx.dc) return false;
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = w < 1 ? 1 : w;
    desc.Height = h < 1 ? 1 : h;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    if (FAILED(g_gfx.dxgiFactory->CreateSwapChainForComposition(g_gfx.d3d, &desc, nullptr, &s.sc)) || !s.sc)
        return false;
    if (FAILED(g_gfx.compDevice->CreateTargetForHwnd(hwnd, TRUE, &s.target)) || !s.target) return false;
    if (FAILED(g_gfx.compDevice->CreateVisual(&s.visual)) || !s.visual) return false;
    s.visual->SetContent(s.sc);
    s.target->SetRoot(s.visual);
    g_gfx.compDevice->Commit();
    return MakeTargetBitmap(s);
}

void ResizeSurface(Surface& s, UINT w, UINT h) {
    if (!s.sc || w < 1 || h < 1) return;
    if (g_gfx.dc) g_gfx.dc->SetTarget(nullptr);
    if (s.bmp) { s.bmp->Release(); s.bmp = nullptr; }
    if (FAILED(s.sc->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0))) return;
    MakeTargetBitmap(s);
}

bool BindSurface(Surface& s) {
    if (!g_gfx.dc || !s.bmp) return false;
    g_gfx.dc->SetTarget(s.bmp);
    g_gfx.dc->SetDpi(96.f * s.scale, 96.f * s.scale);
    g_gfx.dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return true;
}

void FillRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c) {
    g_gfx.brush->SetColor(c);
    D2D1_ROUNDED_RECT rr = {r, radius, radius};
    g_gfx.dc->FillRoundedRectangle(&rr, g_gfx.brush);
}

void StrokeRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c, float width) {
    g_gfx.brush->SetColor(c);
    D2D1_ROUNDED_RECT rr = {r, radius, radius};
    g_gfx.dc->DrawRoundedRectangle(&rr, g_gfx.brush, width, nullptr);
}

void DrawTextIn(const wchar_t* s, IDWriteTextFormat* fmt, const D2D1_RECT_F& r, const D2D1_COLOR_F& c) {
    if (!s || !fmt) return;
    g_gfx.brush->SetColor(c);
    g_gfx.dc->DrawTextW(s, static_cast<UINT32>(wcslen(s)), fmt, &r, g_gfx.brush, D2D1_DRAW_TEXT_OPTIONS_CLIP,
                        DWRITE_MEASURING_MODE_NATURAL);
}

void DrawGlyph(const wchar_t* glyph, IDWriteTextFormat* iconFmt, const D2D1_RECT_F& r, const D2D1_COLOR_F& c) {
    if (g_gfx.hasFluentIcons && iconFmt && glyph) {
        DrawTextIn(glyph, iconFmt, r, c);
        return;
    }
    // Vector fallback if Fluent icon font is somehow unavailable
    float cx = (r.left + r.right) * 0.5f;
    float cy = (r.top + r.bottom) * 0.5f;
    DrawSunVector(cx, cy, 7.f, c);
}

void DrawSunVector(float cx, float cy, float r, const D2D1_COLOR_F& c) {
    g_gfx.brush->SetColor(c);
    D2D1_ELLIPSE e = {D2D1_POINT_2F{cx, cy}, r * 0.38f, r * 0.38f};
    g_gfx.dc->FillEllipse(&e, g_gfx.brush);
    const float pi = 3.14159265358979f;
    for (int i = 0; i < 8; ++i) {
        float a = static_cast<float>(i) * pi / 4.f;
        float dx = cosf(a), dy = sinf(a);
        D2D1_POINT_2F p1 = {cx + dx * r * 0.66f, cy + dy * r * 0.66f};
        D2D1_POINT_2F p2 = {cx + dx * r * 0.96f, cy + dy * r * 0.96f};
        g_gfx.dc->DrawLine(p1, p2, g_gfx.brush, 1.3f, g_gfx.roundStroke);
    }
}

void DrawFluentSlider(float x1, float x2, float cy, float t, bool hover, bool dragging, bool showThumb) {
    t = Clamp01(t);
    float tx = x1 + t * (x2 - x1);
    float halfH = 2.f;

    // Background track
    FillRound({x1, cy - halfH, x2, cy + halfH}, halfH, g_theme.trackBg);
    // Active accent fill
    if (tx > x1 + 0.5f) {
        FillRound({x1, cy - halfH, tx, cy + halfH}, halfH, g_theme.accent);
    }

    if (showThumb) {
        // Authentic Win11 Fluent 2 dual-ring slider thumb
        float outerR = 9.5f;
        float innerR = dragging ? 4.5f : (hover ? 6.6f : 5.4f);

        // Subtle drop shadow
        g_gfx.brush->SetColor({0.f, 0.f, 0.f, g_theme.dark ? 0.34f : 0.14f});
        g_gfx.dc->FillEllipse(D2D1_ELLIPSE{D2D1_POINT_2F{tx, cy + 1.f}, outerR + 0.6f, outerR + 0.6f}, g_gfx.brush);

        // Outer shell
        g_gfx.brush->SetColor(g_theme.thumbOuter);
        g_gfx.dc->FillEllipse(D2D1_ELLIPSE{D2D1_POINT_2F{tx, cy}, outerR, outerR}, g_gfx.brush);
        g_gfx.brush->SetColor(g_theme.thumbStroke);
        g_gfx.dc->DrawEllipse(D2D1_ELLIPSE{D2D1_POINT_2F{tx, cy}, outerR - 0.5f, outerR - 0.5f}, g_gfx.brush, 1.f);

        // Inner accent circle
        g_gfx.brush->SetColor(hover ? g_theme.accentHover : g_theme.accent);
        g_gfx.dc->FillEllipse(D2D1_ELLIPSE{D2D1_POINT_2F{tx, cy}, innerR, innerR}, g_gfx.brush);
    }
}

void DrawFluentToggle(const D2D1_RECT_F& r, bool on, bool hover) {
    float h = r.bottom - r.top;
    float rad = h * 0.5f;
    if (on) {
        FillRound(r, rad, hover ? g_theme.accentHover : g_theme.accent);
    } else {
        FillRound(r, rad, hover ? g_theme.ctrlHover : g_theme.toggleOffTrack);
        StrokeRound({r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f}, rad - 0.5f,
                    g_theme.toggleOffBorder, 1.2f);
    }

    float knobR = hover ? (h * 0.34f) : (h * 0.30f);
    float pad = h * 0.5f;
    float cx = on ? (r.right - pad) : (r.left + pad);
    float cy = (r.top + r.bottom) * 0.5f;
    g_gfx.brush->SetColor(on ? g_theme.textOnAccent : g_theme.toggleKnobOff);
    g_gfx.dc->FillEllipse(D2D1_ELLIPSE{D2D1_POINT_2F{cx, cy}, knobR, knobR}, g_gfx.brush);
}

void DrawFluentButton(const D2D1_RECT_F& r, const wchar_t* label, const wchar_t* glyph, bool selected, bool hover,
                      bool accentFill, bool dangerText) {
    D2D1_COLOR_F bg = g_theme.ctrlBg;
    D2D1_COLOR_F border = g_theme.ctrlBorder;
    D2D1_COLOR_F fg = dangerText ? g_theme.danger : g_theme.text;

    if (accentFill) {
        bg = hover ? g_theme.accentHover : g_theme.accent;
        border = WithAlpha(bg, 0.f);
        fg = g_theme.textOnAccent;
    } else if (selected) {
        bg = g_theme.accentSubtle;
        border = g_theme.accentBorder;
        fg = g_theme.text;
    } else if (hover) {
        bg = g_theme.ctrlHover;
    }

    FillRound(r, 6.f, bg);
    if (border.a > 0.01f) StrokeRound({r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f}, 6.f, border, 1.f);

    if (glyph && label && *label) {
        DrawGlyph(glyph, g_gfx.tfIcon14, {r.left + 10.f, r.top, r.left + 28.f, r.bottom}, fg);
        DrawTextIn(label, g_gfx.tfChip, {r.left + 24.f, r.top, r.right - 6.f, r.bottom}, fg);
    } else if (glyph) {
        DrawGlyph(glyph, g_gfx.tfIcon14, r, fg);
    } else if (label) {
        DrawTextIn(label, g_gfx.tfChip, r, fg);
    }
}
