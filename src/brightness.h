#pragma once
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <string>
#include <vector>

// Posted asynchronously to notifyHwnd when displays or hardware brightness update.
// wParam: 1 = display list refreshed, 0 = brightness synced from hardware
static constexpr UINT WM_APP_BRIGHT_CHANGED = WM_APP + 10;

struct DisplayInfo {
    std::wstring key;         // Unique identifier (e.g. \\.\DISPLAY1#0)
    std::wstring name;        // Friendly name, e.g. "H25T7-2"
    std::wstring connector;   // e.g. "HDMI", "DisplayPort", "内置屏幕"
    std::wstring resolution;  // e.g. "1920×1080"
    std::wstring sub;         // Secondary description or reason if uncontrollable
    int minVal = 0;
    int maxVal = 100;
    int curVal = 50;
    int percent = 50;         // Rounded 0..100
    bool controllable = false;
    bool internal = false;    // True => WMI channel; False => DDC/CI channel
    bool isPrimary = false;
};

void BrightInit(HWND notifyHwnd);
void BrightShutdown();

// Non-blocking requests processed on the background worker thread
void BrightRequestRefresh();
void BrightRequestPoll();

// Thread-safe snapshot of current displays for UI rendering
std::vector<DisplayInfo> BrightSnapshot();

// Optimistic, coalescing brightness write (returns immediately; hardware write runs off-thread).
// targetIndex: >= 0 for a single monitor, -1 for all controllable monitors.
void BrightSetPercent(int targetIndex, int percent);

// Adjust target by delta (clamped 0..100) and return the new representative percent.
int BrightAdjustPercent(int targetIndex, int delta);

// Current representative percentage for targetIndex (-1 = average of controllable monitors).
int BrightGetTargetPercent(int targetIndex);

// True while a display scan is running on the worker thread.
bool BrightIsScanning();
