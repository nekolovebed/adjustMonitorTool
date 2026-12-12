#pragma once
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <string>

static constexpr UINT kHotkeyCount = 3;
static constexpr UINT kHotkeyIdBase = 1;

struct Hotkey {
    UINT mods = MOD_CONTROL | MOD_ALT;
    UINT vk = 0;
    bool enabled = true;
    bool ok = false;  // Registration succeeded
};

struct AppSettings {
    Hotkey hk[kHotkeyCount];
    int osdPos = 4;        // 0..5: 左上 上中 右上 左下 下中 右下 (default 4 = Win11 下中)
    int osdSel = -1;       // -1 = all monitors, >=0 = specific monitor index
    int step = 5;          // 2, 5, or 10
    int themeMode = 0;     // 0 = 跟随系统, 1 = 深色, 2 = 浅色
    bool autostart = false;
    bool lite = false;     // Start minimized to tray
    bool closeToTray = true;
};

extern AppSettings g_set;

void LoadSettings();
void SaveSettings();
bool IsAutoStart();
void SetAutoStart(bool on);

std::wstring KeyName(UINT vk);
std::wstring ComboText(const Hotkey& hk);
