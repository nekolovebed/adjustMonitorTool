#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "settings.h"

#include <cwchar>

AppSettings g_set;

namespace {

static const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

static void InitDefaults() {
    g_set.hk[0] = {MOD_CONTROL | MOD_ALT, VK_UP, true, false};
    g_set.hk[1] = {MOD_CONTROL | MOD_ALT, VK_DOWN, true, false};
    g_set.hk[2] = {MOD_CONTROL | MOD_ALT, 'B', true, false};
    g_set.osdPos = 4;  // Bottom-center (Win11 native volume OSD position)
    g_set.osdSel = -1;
    g_set.step = 5;
    g_set.themeMode = 0;
    g_set.lite = false;
    g_set.closeToTray = true;
}

static std::wstring SettingsDir() {
    wchar_t buf[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L".";
    return std::wstring(buf) + L"\\Luma";
}

static std::wstring SettingsFile() { return SettingsDir() + L"\\settings.ini"; }

static std::wstring ExePath() {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return buf;
}

}  // namespace

void LoadSettings() {
    InitDefaults();
    std::wstring f = SettingsFile();
    for (UINT i = 0; i < kHotkeyCount; ++i) {
        wchar_t key[16];
        swprintf(key, 16, L"hk%u", i + 1);
        wchar_t buf[64] = {};
        GetPrivateProfileStringW(L"Luma", key, L"", buf, 64, f.c_str());
        int en = 1, mods = 0, vk = 0;
        if (swscanf(buf, L"%d,%d,%d", &en, &mods, &vk) == 3 && vk != 0) {
            g_set.hk[i].enabled = (en != 0);
            g_set.hk[i].mods = static_cast<UINT>(mods);
            g_set.hk[i].vk = static_cast<UINT>(vk);
        }
    }
    int pos = GetPrivateProfileIntW(L"Luma", L"osdpos", 4, f.c_str());
    if (pos < 0 || pos > 5) pos = 4;
    g_set.osdPos = pos;

    g_set.osdSel = GetPrivateProfileIntW(L"Luma", L"osdsel", -1, f.c_str());

    int step = GetPrivateProfileIntW(L"Luma", L"step", 5, f.c_str());
    if (step != 2 && step != 5 && step != 10) step = 5;
    g_set.step = step;

    int theme = GetPrivateProfileIntW(L"Luma", L"theme", 0, f.c_str());
    if (theme < 0 || theme > 2) theme = 0;
    g_set.themeMode = theme;

    g_set.lite = GetPrivateProfileIntW(L"Luma", L"lite", 0, f.c_str()) != 0;
    g_set.closeToTray = GetPrivateProfileIntW(L"Luma", L"closetotray", 1, f.c_str()) != 0;
    g_set.autostart = IsAutoStart();
}

void SaveSettings() {
    CreateDirectoryW(SettingsDir().c_str(), nullptr);
    std::wstring f = SettingsFile();
    for (UINT i = 0; i < kHotkeyCount; ++i) {
        wchar_t key[16], val[64];
        swprintf(key, 16, L"hk%u", i + 1);
        swprintf(val, 64, L"%d,%d,%d", g_set.hk[i].enabled ? 1 : 0, static_cast<int>(g_set.hk[i].mods),
                 static_cast<int>(g_set.hk[i].vk));
        WritePrivateProfileStringW(L"Luma", key, val, f.c_str());
    }
    auto writeInt = [&](const wchar_t* k, int v) {
        wchar_t buf[16];
        swprintf(buf, 16, L"%d", v);
        WritePrivateProfileStringW(L"Luma", k, buf, f.c_str());
    };
    writeInt(L"osdpos", g_set.osdPos);
    writeInt(L"osdsel", g_set.osdSel);
    writeInt(L"step", g_set.step);
    writeInt(L"theme", g_set.themeMode);
    writeInt(L"lite", g_set.lite ? 1 : 0);
    writeInt(L"closetotray", g_set.closeToTray ? 1 : 0);
}

bool IsAutoStart() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD sz = sizeof(buf) - sizeof(wchar_t);
    DWORD type = 0;
    bool exists = RegQueryValueExW(key, L"Luma", nullptr, &type, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS;
    RegCloseKey(key);
    return exists;
}

void SetAutoStart(bool on) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return;
    if (on) {
        std::wstring cmd = L"\"" + ExePath() + L"\"";
        RegSetValueExW(key, L"Luma", 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()),
                       static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, L"Luma");
    }
    RegCloseKey(key);
}

std::wstring KeyName(UINT vk) {
    switch (vk) {
        case VK_UP: return L"↑";
        case VK_DOWN: return L"↓";
        case VK_LEFT: return L"←";
        case VK_RIGHT: return L"→";
        case VK_SPACE: return L"Space";
        case VK_TAB: return L"Tab";
        case VK_RETURN: return L"Enter";
        case VK_HOME: return L"Home";
        case VK_END: return L"End";
        case VK_PRIOR: return L"PgUp";
        case VK_NEXT: return L"PgDn";
        case VK_INSERT: return L"Insert";
        case VK_DELETE: return L"Delete";
        case VK_OEM_PLUS: return L"=";
        case VK_OEM_MINUS: return L"-";
        case VK_OEM_COMMA: return L",";
        case VK_OEM_PERIOD: return L".";
        case VK_OEM_1: return L";";
        case VK_OEM_2: return L"/";
        case VK_OEM_3: return L"`";
        case VK_OEM_4: return L"[";
        case VK_OEM_5: return L"\\";
        case VK_OEM_6: return L"]";
        case VK_OEM_7: return L"'";
        default: break;
    }
    if (vk >= 'A' && vk <= 'Z') return std::wstring(1, static_cast<wchar_t>(vk));
    if (vk >= '0' && vk <= '9') return std::wstring(1, static_cast<wchar_t>(vk));
    if (vk >= VK_F1 && vk <= VK_F24) return L"F" + std::to_wstring(vk - VK_F1 + 1);
    wchar_t buf[32] = {};
    UINT sc = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16;
    if (GetKeyNameTextW(static_cast<LONG>(sc), buf, 32) > 0) return buf;
    return L"?";
}

std::wstring ComboText(const Hotkey& hk) {
    std::wstring s;
    if (hk.mods & MOD_CONTROL) s += L"Ctrl + ";
    if (hk.mods & MOD_SHIFT) s += L"Shift + ";
    if (hk.mods & MOD_ALT) s += L"Alt + ";
    if (hk.mods & MOD_WIN) s += L"Win + ";
    s += KeyName(hk.vk);
    return s;
}
