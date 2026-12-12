#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "brightness.h"

#include <physicalmonitorenumerationapi.h>
#include <highlevelmonitorconfigurationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <wbemidl.h>
#include <combaseapi.h>
#include <oleauto.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cwchar>
#include <mutex>
#include <thread>

namespace {

struct PhysGroup {
    DWORD count = 0;
    std::vector<PHYSICAL_MONITOR> arr;
};

struct NameEntry {
    std::wstring gdi;
    std::wstring friendly;
    std::wstring devPath;
    std::wstring connector;
};

struct MonitorSlot {
    DisplayInfo info;
    HANDLE phys = nullptr;
    bool dirty = false;
    int desiredVal = 50;
    ULONGLONG lastUserTick = 0;
    ULONGLONG lastHwTick = 0;
};

// Shared state protected by g_mtx
std::mutex g_mtx;
std::condition_variable g_cv;
std::vector<MonitorSlot> g_slots;
HWND g_notifyHwnd = nullptr;
bool g_stop = false;
bool g_reqRefresh = false;
bool g_reqPoll = false;
bool g_scanning = false;
std::thread g_worker;

// Worker-thread-only hardware state (no locking needed)
std::vector<PhysGroup> g_groups;
IWbemServices* g_wmi = nullptr;
IWbemClassObject* g_wmiInSig = nullptr;
std::wstring g_wmiInstPath;
std::wstring g_internalToken;
bool g_wmiTried = false;

static int CalcPercent(int cur, int mn, int mx) {
    if (mx <= mn) return 0;
    double p = static_cast<double>(cur - mn) * 100.0 / static_cast<double>(mx - mn);
    return std::clamp(static_cast<int>(std::lround(p)), 0, 100);
}

static int ValueFromPercent(int pct, int mn, int mx) {
    pct = std::clamp(pct, 0, 100);
    if (mx <= mn) return mn;
    double v = static_cast<double>(mn) + static_cast<double>(mx - mn) * (static_cast<double>(pct) / 100.0);
    return std::clamp(static_cast<int>(std::lround(v)), mn, mx);
}

static std::wstring MonToken(const std::wstring& path) {
    std::wstring up = path;
    for (auto& c : up) c = static_cast<wchar_t>(towupper(c));
    size_t p = up.find(L"DISPLAY");
    if (p == std::wstring::npos) return L"";
    p += 7;
    while (p < up.size() && (up[p] == L'\\' || up[p] == L'#' || up[p] == L'?' || up[p] == L'&')) ++p;
    size_t e = p;
    while (e < up.size() && up[e] != L'\\' && up[e] != L'#' && up[e] != L'_') ++e;
    if (e <= p) return L"";
    return up.substr(p, e - p);
}

static std::wstring ConnectorLabel(DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY tech) {
    switch (tech) {
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL:
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED:
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED:
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS:
            return L"内置屏幕";
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI:
            return L"HDMI";
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EXTERNAL:
            return L"DisplayPort";
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DVI:
            return L"DVI";
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HD15:
            return L"VGA";
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_MIRACAST:
            return L"无线显示";
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_WIRED:
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_VIRTUAL:
            return L"虚拟显示";
        default:
            return L"外接显示";
    }
}

static std::vector<NameEntry> CollectDisplayConfig() {
    std::vector<NameEntry> out;
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) return out;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) !=
        ERROR_SUCCESS)
        return out;
    paths.resize(pathCount);

    for (auto& p : paths) {
        DISPLAYCONFIG_TARGET_DEVICE_NAME tn{};
        tn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        tn.header.size = sizeof(tn);
        tn.header.adapterId = p.targetInfo.adapterId;
        tn.header.id = p.targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&tn.header) != ERROR_SUCCESS) continue;

        DISPLAYCONFIG_SOURCE_DEVICE_NAME sn{};
        sn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        sn.header.size = sizeof(sn);
        sn.header.adapterId = p.sourceInfo.adapterId;
        sn.header.id = p.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&sn.header) != ERROR_SUCCESS) continue;

        NameEntry e;
        e.gdi = sn.viewGdiDeviceName;
        e.friendly = tn.monitorFriendlyDeviceName;
        e.devPath = tn.monitorDevicePath;
        e.connector = ConnectorLabel(p.targetInfo.outputTechnology);
        out.push_back(std::move(e));
    }
    return out;
}

static const NameEntry* FindEntry(const std::vector<NameEntry>& list, const std::wstring& gdi) {
    for (const auto& n : list) {
        if (n.gdi == gdi) return &n;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// DDC/CI (External monitors)
// ---------------------------------------------------------------------------
static bool DdcRead(HANDLE h, int& mn, int& cur, int& mx, int attempts) {
    if (!h) return false;
    for (int i = 0; i < attempts; ++i) {
        DWORD c = 0, m = 0;
        if (GetVCPFeatureAndVCPFeatureReply(h, 0x10, nullptr, &c, &m) && m > 0) {
            mn = 0;
            cur = static_cast<int>(c);
            mx = static_cast<int>(m);
            return true;
        }
        if (i + 1 < attempts) Sleep(45);
    }
    DWORD dmn = 0, dc = 0, dmx = 0;
    if (GetMonitorBrightness(h, &dmn, &dc, &dmx) && dmx > dmn) {
        mn = static_cast<int>(dmn);
        cur = static_cast<int>(dc);
        mx = static_cast<int>(dmx);
        return true;
    }
    return false;
}

static bool DdcWrite(HANDLE h, int val) {
    if (!h) return false;
    if (SetVCPFeature(h, 0x10, static_cast<DWORD>(val))) return true;
    return SetMonitorBrightness(h, static_cast<DWORD>(val)) != FALSE;
}

// ---------------------------------------------------------------------------
// WMI (Laptop internal screen) — cached method signature & instance path
// ---------------------------------------------------------------------------
static void WmiResetCache() {
    if (g_wmiInSig) {
        g_wmiInSig->Release();
        g_wmiInSig = nullptr;
    }
    g_wmiInstPath.clear();
}

static void WmiShutdown() {
    WmiResetCache();
    if (g_wmi) {
        g_wmi->Release();
        g_wmi = nullptr;
    }
    g_wmiTried = false;
    g_internalToken.clear();
}

static bool WmiEnsure() {
    if (g_wmi) return true;
    if (g_wmiTried) return false;
    g_wmiTried = true;

    IWbemLocator* loc = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator,
                                  reinterpret_cast<void**>(&loc));
    if (FAILED(hr) || !loc) return false;

    BSTR ns = SysAllocString(L"ROOT\\WMI");
    hr = loc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &g_wmi);
    SysFreeString(ns);
    loc->Release();
    if (FAILED(hr) || !g_wmi) {
        g_wmi = nullptr;
        return false;
    }
    CoSetProxyBlanket(g_wmi, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                      RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    return true;
}

static IWbemClassObject* WmiFirstInstance(const wchar_t* query) {
    if (!WmiEnsure()) return nullptr;
    IEnumWbemClassObject* en = nullptr;
    BSTR lang = SysAllocString(L"WQL");
    BSTR q = SysAllocString(query);
    HRESULT hr = g_wmi->ExecQuery(lang, q, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en);
    SysFreeString(lang);
    SysFreeString(q);
    if (FAILED(hr) || !en) return nullptr;

    IWbemClassObject* obj = nullptr;
    ULONG got = 0;
    hr = en->Next(WBEM_INFINITE, 1, &obj, &got);
    en->Release();
    if (FAILED(hr) || got != 1 || !obj) {
        if (obj) obj->Release();
        return nullptr;
    }
    return obj;
}

static bool WmiEnsureWriteMethod() {
    if (g_wmiInSig && !g_wmiInstPath.empty()) return true;
    if (!WmiEnsure()) return false;
    WmiResetCache();

    IWbemClassObject* obj = WmiFirstInstance(L"SELECT __PATH FROM WmiMonitorBrightnessMethods");
    if (!obj) return false;
    VARIANT path;
    VariantInit(&path);
    if (SUCCEEDED(obj->Get(L"__PATH", 0, &path, nullptr, nullptr)) && path.vt == VT_BSTR && path.bstrVal) {
        g_wmiInstPath = path.bstrVal;
    }
    VariantClear(&path);
    obj->Release();
    if (g_wmiInstPath.empty()) return false;

    IWbemClassObject* cls = nullptr;
    BSTR clsName = SysAllocString(L"WmiMonitorBrightnessMethods");
    HRESULT hr = g_wmi->GetObject(clsName, 0, nullptr, &cls, nullptr);
    SysFreeString(clsName);
    if (FAILED(hr) || !cls) {
        g_wmiInstPath.clear();
        return false;
    }
    hr = cls->GetMethod(L"WmiSetBrightness", 0, &g_wmiInSig, nullptr);
    cls->Release();
    if (FAILED(hr) || !g_wmiInSig) {
        g_wmiInSig = nullptr;
        g_wmiInstPath.clear();
        return false;
    }
    return true;
}

static bool WmiReadBrightness(int& cur) {
    IWbemClassObject* obj = WmiFirstInstance(L"SELECT CurrentBrightness FROM WmiMonitorBrightness");
    if (!obj) return false;
    bool ok = false;
    VARIANT v;
    VariantInit(&v);
    if (SUCCEEDED(obj->Get(L"CurrentBrightness", 0, &v, nullptr, nullptr)) && (v.vt == VT_UI1 || v.vt == VT_I4)) {
        cur = (v.vt == VT_UI1) ? static_cast<int>(v.bVal) : static_cast<int>(v.lVal);
        ok = true;
    }
    VariantClear(&v);
    obj->Release();
    return ok;
}

static bool WmiWriteBrightnessOnce(int value) {
    if (!WmiEnsureWriteMethod()) return false;
    IWbemClassObject* inInst = nullptr;
    if (FAILED(g_wmiInSig->SpawnInstance(0, &inInst)) || !inInst) return false;

    // Timeout MUST be VT_I4 with CIM_UINT32 (VT_UI4 fails with WBEM_E_TYPE_MISMATCH)
    VARIANT timeout;
    VariantInit(&timeout);
    timeout.vt = VT_I4;
    timeout.lVal = 0;
    inInst->Put(L"Timeout", 0, &timeout, CIM_UINT32);

    VARIANT bright;
    VariantInit(&bright);
    bright.vt = VT_UI1;
    bright.bVal = static_cast<BYTE>(std::clamp(value, 0, 100));
    inInst->Put(L"Brightness", 0, &bright, CIM_UINT8);

    IWbemClassObject* out = nullptr;
    BSTR instPath = SysAllocString(g_wmiInstPath.c_str());
    BSTR method = SysAllocString(L"WmiSetBrightness");
    HRESULT hr = g_wmi->ExecMethod(instPath, method, 0, nullptr, inInst, &out, nullptr);
    SysFreeString(method);
    SysFreeString(instPath);
    if (out) out->Release();
    inInst->Release();
    return SUCCEEDED(hr);
}

static bool WmiWriteBrightness(int value) {
    if (WmiWriteBrightnessOnce(value)) return true;
    // Retry once with fresh cache in case display woke from sleep
    WmiResetCache();
    return WmiWriteBrightnessOnce(value);
}

static std::wstring QueryInternalToken() {
    if (!g_internalToken.empty()) return g_internalToken;
    IWbemClassObject* obj = WmiFirstInstance(L"SELECT InstanceName FROM WmiMonitorBrightness");
    if (obj) {
        VARIANT v;
        VariantInit(&v);
        if (SUCCEEDED(obj->Get(L"InstanceName", 0, &v, nullptr, nullptr)) && v.vt == VT_BSTR && v.bstrVal) {
            g_internalToken = MonToken(v.bstrVal);
        }
        VariantClear(&v);
        obj->Release();
    }
    return g_internalToken;
}

// ---------------------------------------------------------------------------
// Hardware enumeration (worker thread only)
// ---------------------------------------------------------------------------
struct EnumCtx {
    const std::vector<NameEntry>* names = nullptr;
    std::vector<MonitorSlot>* outSlots = nullptr;
    std::vector<PhysGroup>* outGroups = nullptr;
    std::vector<std::wstring>* outDevPaths = nullptr;
    int seq = 1;
};

static std::wstring QueryResolution(const std::wstring& gdi, const RECT& monRect) {
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(gdi.c_str(), ENUM_CURRENT_SETTINGS, &dm) && dm.dmPelsWidth > 0 && dm.dmPelsHeight > 0) {
        return std::to_wstring(dm.dmPelsWidth) + L"×" + std::to_wstring(dm.dmPelsHeight);
    }
    int w = monRect.right - monRect.left;
    int h = monRect.bottom - monRect.top;
    if (w > 0 && h > 0) return std::to_wstring(w) + L"×" + std::to_wstring(h);
    return L"";
}

static BOOL CALLBACK MonEnumProc(HMONITOR hMon, HDC, LPRECT, LPARAM lp) {
    auto* ctx = reinterpret_cast<EnumCtx*>(lp);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, reinterpret_cast<MONITORINFO*>(&mi))) return TRUE;

    std::wstring gdi = mi.szDevice;
    bool isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    const NameEntry* ne = FindEntry(*ctx->names, gdi);

    std::wstring name = (ne && !ne->friendly.empty()) ? ne->friendly : L"";
    if (name.empty()) {
        DISPLAY_DEVICEW dd{};
        dd.cb = sizeof(dd);
        if (EnumDisplayDevicesW(gdi.c_str(), 0, &dd, 0) && dd.DeviceString[0]) name = dd.DeviceString;
    }
    if (name.empty()) name = L"显示器 " + std::to_wstring(ctx->seq);
    std::wstring devPath = ne ? ne->devPath : L"";
    std::wstring connector = ne ? ne->connector : L"外接显示";
    std::wstring resolution = QueryResolution(gdi, mi.rcMonitor);
    ctx->seq++;

    auto pushPlain = [&](const wchar_t* reason) {
        MonitorSlot s;
        s.info.key = gdi;
        s.info.name = name;
        s.info.connector = connector;
        s.info.resolution = resolution;
        s.info.sub = reason;
        s.info.isPrimary = isPrimary;
        s.info.controllable = false;
        ctx->outSlots->push_back(std::move(s));
        ctx->outDevPaths->push_back(devPath);
    };

    DWORD count = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &count) || count == 0) {
        pushPlain(L"未获取到物理通道，请检查显示器 DDC/CI 设置或按 F5 重试");
        return TRUE;
    }

    // Critical hardware quirk: on some GPUs/drivers the first call returns a NULL handle
    // while the second call returns the real handle. Do NOT call DestroyPhysicalMonitors
    // or ZeroMemory between retries.
    PhysGroup g;
    g.count = count;
    g.arr.resize(count);
    BOOL got = FALSE;
    for (int attempt = 0; attempt < 5; ++attempt) {
        got = GetPhysicalMonitorsFromHMONITOR(hMon, count, g.arr.data());
        if (got && g.arr[0].hPhysicalMonitor) break;
        Sleep(40);
    }
    if (!got || !g.arr[0].hPhysicalMonitor) {
        pushPlain(L"DDC/CI 通道暂时不可用，请确认显示器已开启 DDC/CI 后重试");
        return TRUE;
    }

    for (DWORD i = 0; i < count; ++i) {
        MonitorSlot s;
        s.info.key = gdi + L"#" + std::to_wstring(i);
        s.info.name = name;
        s.info.connector = connector;
        s.info.resolution = resolution;
        s.info.isPrimary = isPrimary;
        s.phys = g.arr[i].hPhysicalMonitor;
        s.info.controllable = (s.phys != nullptr);
        s.info.minVal = 0;
        s.info.maxVal = 100;
        s.info.curVal = 50;
        s.info.percent = 50;
        s.info.sub = L"DDC/CI";

        int mn = 0, cur = 50, mx = 100;
        if (s.phys && DdcRead(s.phys, mn, cur, mx, 4)) {
            s.info.minVal = mn;
            s.info.maxVal = mx;
            s.info.curVal = std::clamp(cur, mn, mx);
            s.info.percent = CalcPercent(s.info.curVal, mn, mx);
        }
        s.desiredVal = s.info.curVal;
        ctx->outSlots->push_back(std::move(s));
        ctx->outDevPaths->push_back(devPath);
    }
    ctx->outGroups->push_back(std::move(g));
    return TRUE;
}

static void DestroyGroups(std::vector<PhysGroup>& groups) {
    for (auto& g : groups) {
        if (g.count && !g.arr.empty()) DestroyPhysicalMonitors(g.count, g.arr.data());
    }
    groups.clear();
}

static void DoRefreshHardware() {
    DestroyGroups(g_groups);
    WmiResetCache();

    auto names = CollectDisplayConfig();
    std::vector<MonitorSlot> newSlots;
    std::vector<PhysGroup> newGroups;
    std::vector<std::wstring> devPaths;

    EnumCtx ctx;
    ctx.names = &names;
    ctx.outSlots = &newSlots;
    ctx.outGroups = &newGroups;
    ctx.outDevPaths = &devPaths;
    EnumDisplayMonitors(nullptr, nullptr, MonEnumProc, reinterpret_cast<LPARAM>(&ctx));

    // Internal laptop display: force WMI even if a DDC handle was returned
    std::wstring tok = QueryInternalToken();
    if (!tok.empty()) {
        for (size_t i = 0; i < newSlots.size(); ++i) {
            if (MonToken(devPaths[i]) != tok) continue;
            int cur = 0;
            if (!WmiReadBrightness(cur)) continue;
            auto& s = newSlots[i];
            s.info.internal = true;
            s.info.controllable = true;
            s.info.connector = L"内置屏幕";
            s.info.sub = L"WMI 内屏背光";
            s.info.minVal = 0;
            s.info.maxVal = 100;
            s.info.curVal = std::clamp(cur, 0, 100);
            s.info.percent = s.info.curVal;
            s.desiredVal = s.info.curVal;
            WmiEnsureWriteMethod();
        }
    }

    // Sort: controllable first, primary before secondary (keeps stable order)
    g_groups = std::move(newGroups);

    HWND hwnd = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_slots = std::move(newSlots);
        g_scanning = false;
        hwnd = g_notifyHwnd;
    }
    if (hwnd) PostMessageW(hwnd, WM_APP_BRIGHT_CHANGED, 1, 0);
}

static void WorkerMain() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    while (true) {
        bool doRefresh = false;
        bool doPoll = false;
        struct WriteJob {
            size_t idx;
            HANDLE phys;
            bool internal;
            int val;
        };
        std::vector<WriteJob> jobs;

        {
            std::unique_lock<std::mutex> lk(g_mtx);
            while (true) {
                if (g_stop) break;
                if (g_reqRefresh) {
                    doRefresh = true;
                    g_reqRefresh = false;
                    g_scanning = true;
                    break;
                }

                // Check dirty monitors with per-channel rate limiting
                ULONGLONG now = GetTickCount64();
                ULONGLONG earliestWaitMs = 0;
                for (size_t i = 0; i < g_slots.size(); ++i) {
                    auto& s = g_slots[i];
                    if (!s.dirty || !s.info.controllable) continue;
                    ULONGLONG minGap = s.info.internal ? 55 : 22;
                    ULONGLONG elapsed = (now >= s.lastHwTick) ? (now - s.lastHwTick) : minGap;
                    if (elapsed >= minGap) {
                        s.dirty = false;
                        s.lastHwTick = now;
                        jobs.push_back({i, s.phys, s.info.internal, s.desiredVal});
                    } else {
                        ULONGLONG rem = minGap - elapsed;
                        if (earliestWaitMs == 0 || rem < earliestWaitMs) earliestWaitMs = rem;
                    }
                }
                if (!jobs.empty()) break;

                if (g_reqPoll && earliestWaitMs == 0) {
                    doPoll = true;
                    g_reqPoll = false;
                    break;
                }

                if (earliestWaitMs > 0) {
                    g_cv.wait_for(lk, std::chrono::milliseconds(earliestWaitMs));
                } else {
                    g_cv.wait(lk);
                }
            }
            if (g_stop) break;
        }

        if (doRefresh) {
            DoRefreshHardware();
            continue;
        }

        if (!jobs.empty()) {
            for (const auto& j : jobs) {
                if (j.internal) {
                    WmiWriteBrightness(j.val);
                } else {
                    DdcWrite(j.phys, j.val);
                }
            }
            ULONGLONG doneTick = GetTickCount64();
            std::lock_guard<std::mutex> lk(g_mtx);
            for (const auto& j : jobs) {
                if (j.idx < g_slots.size()) g_slots[j.idx].lastHwTick = doneTick;
            }
            continue;
        }

        if (doPoll) {
            struct PollTarget {
                size_t idx;
                std::wstring key;
                HANDLE phys;
                bool internal;
                ULONGLONG seenUserTick;
            };
            std::vector<PollTarget> targets;
            ULONGLONG now = GetTickCount64();
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                for (size_t i = 0; i < g_slots.size(); ++i) {
                    const auto& s = g_slots[i];
                    if (!s.info.controllable || s.dirty) continue;
                    if (now - s.lastUserTick < 1800) continue;
                    targets.push_back({i, s.info.key, s.phys, s.info.internal, s.lastUserTick});
                }
            }

            bool anyChanged = false;
            HWND hwnd = nullptr;
            for (const auto& t : targets) {
                int mn = 0, cur = 0, mx = 100;
                bool ok = false;
                if (t.internal) {
                    ok = WmiReadBrightness(cur);
                } else {
                    ok = DdcRead(t.phys, mn, cur, mx, 2);
                }
                if (!ok) continue;

                std::lock_guard<std::mutex> lk(g_mtx);
                if (t.idx >= g_slots.size()) continue;
                auto& s = g_slots[t.idx];
                if (s.info.key != t.key || s.dirty || s.lastUserTick != t.seenUserTick) continue;
                if (!t.internal) {
                    s.info.minVal = mn;
                    s.info.maxVal = mx;
                }
                int clamped = std::clamp(cur, s.info.minVal, s.info.maxVal);
                int pct = CalcPercent(clamped, s.info.minVal, s.info.maxVal);
                if (clamped != s.info.curVal || pct != s.info.percent) {
                    s.info.curVal = clamped;
                    s.info.percent = pct;
                    s.desiredVal = clamped;
                    anyChanged = true;
                }
                hwnd = g_notifyHwnd;
            }
            if (anyChanged && hwnd) {
                PostMessageW(hwnd, WM_APP_BRIGHT_CHANGED, 0, 0);
            }
        }
    }

    DestroyGroups(g_groups);
    WmiShutdown();
    CoUninitialize();
}

}  // namespace

void BrightInit(HWND notifyHwnd) {
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_notifyHwnd = notifyHwnd;
        g_stop = false;
        g_reqRefresh = true;
        g_scanning = true;
    }
    if (!g_worker.joinable()) {
        g_worker = std::thread(WorkerMain);
    }
    g_cv.notify_one();
}

void BrightShutdown() {
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_stop = true;
        g_notifyHwnd = nullptr;
    }
    g_cv.notify_all();
    if (g_worker.joinable()) g_worker.join();
    std::lock_guard<std::mutex> lk(g_mtx);
    g_slots.clear();
}

void BrightRequestRefresh() {
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_reqRefresh = true;
        g_scanning = true;
    }
    g_cv.notify_one();
}

void BrightRequestPoll() {
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_reqPoll = true;
    }
    g_cv.notify_one();
}

std::vector<DisplayInfo> BrightSnapshot() {
    std::lock_guard<std::mutex> lk(g_mtx);
    std::vector<DisplayInfo> out;
    out.reserve(g_slots.size());
    for (const auto& s : g_slots) out.push_back(s.info);
    return out;
}

void BrightSetPercent(int targetIndex, int percent) {
    percent = std::clamp(percent, 0, 100);
    ULONGLONG now = GetTickCount64();
    bool any = false;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        for (size_t i = 0; i < g_slots.size(); ++i) {
            auto& s = g_slots[i];
            if (!s.info.controllable) continue;
            if (targetIndex >= 0 && static_cast<int>(i) != targetIndex) continue;
            int val = ValueFromPercent(percent, s.info.minVal, s.info.maxVal);
            s.info.curVal = val;
            s.info.percent = percent;
            s.desiredVal = val;
            s.dirty = true;
            s.lastUserTick = now;
            any = true;
        }
    }
    if (any) g_cv.notify_one();
}

int BrightGetTargetPercent(int targetIndex) {
    std::lock_guard<std::mutex> lk(g_mtx);
    if (targetIndex >= 0 && targetIndex < static_cast<int>(g_slots.size()) && g_slots[targetIndex].info.controllable) {
        return g_slots[targetIndex].info.percent;
    }
    int sum = 0, cnt = 0;
    for (const auto& s : g_slots) {
        if (s.info.controllable) {
            sum += s.info.percent;
            cnt++;
        }
    }
    if (cnt == 0) return 0;
    return static_cast<int>(std::lround(static_cast<double>(sum) / static_cast<double>(cnt)));
}

int BrightAdjustPercent(int targetIndex, int delta) {
    int next = std::clamp(BrightGetTargetPercent(targetIndex) + delta, 0, 100);
    BrightSetPercent(targetIndex, next);
    return next;
}

bool BrightIsScanning() {
    std::lock_guard<std::mutex> lk(g_mtx);
    return g_scanning;
}
