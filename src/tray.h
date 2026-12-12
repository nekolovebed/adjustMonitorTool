#pragma once
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>

static constexpr UINT WM_TRAY = WM_APP + 1;

enum TrayCmd {
    TRAY_SHOW_MAIN = 1,
    TRAY_SHOW_OSD = 2,
    TRAY_BRIGHT_UP = 3,
    TRAY_BRIGHT_DN = 4,
    TRAY_REFRESH = 5,
    TRAY_SETTINGS = 6,
    TRAY_EXIT = 7,
};

using TrayCmdCallback = void (*)(TrayCmd cmd);

bool TrayInit(HINSTANCE inst, HWND ownerHwnd, TrayCmdCallback onCmd);
void TrayShutdown();
bool TrayRecreateSurface();
void TrayApplyTheme();
void TrayUpdateTip();
void TrayShowMenu();
