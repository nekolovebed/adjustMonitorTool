#pragma once
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>

// Callback invoked whenever the OSD changes brightness or monitor selection,
// so the main window and tray tooltip stay synchronized.
using OsdChangeCallback = void (*)();

bool OsdInit(HINSTANCE inst, OsdChangeCallback onChanged);
void OsdShutdown();
bool OsdRecreateSurface();
void OsdApplyTheme();

// Called on brightness up/down hotkey: shows OSD (preserving expanded state if already visible)
// and smoothly animates to the new brightness value.
void OsdNotifyAdjust(int newPct);

// Called on toggle-OSD hotkey (Ctrl+Alt+B)
void OsdToggle();

// Called from tray menu or Settings position picker to force-show/reposition OSD
void OsdShow(bool preserveExpanded = false);
void OsdHide();
bool OsdIsVisible();

// Called when display list refreshes or brightness syncs externally
void OsdSyncState();
