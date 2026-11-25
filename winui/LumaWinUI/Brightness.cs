using System;
using System.Collections.Generic;
using System.Management;
using System.Runtime.InteropServices;

namespace LumaWinUI;

/// <summary>一台可调光显示器。hPhysical 为 DDC 句柄；Internal 表示走 WMI。</summary>
public sealed class Display
{
    public string Name { get; set; } = "显示器";
    public bool Controllable { get; set; }
    public bool Internal { get; set; }
    public int Min { get; set; } = 0;
    public int Max { get; set; } = 100;
    public int Cur { get; set; } = 50;

    internal IntPtr hPhysical = IntPtr.Zero;
    internal Brightness.PHYSICAL_MONITOR[]? owner;
}

public static class Brightness
{
    private const byte VCP_BRIGHTNESS = 0x10;

    private static readonly List<Display> _list = new();
    private static readonly List<PHYSICAL_MONITOR[]> _arrays = new();
    private static bool _wmiOk;
    private static bool _wmiTried;

    public static IReadOnlyList<Display> List => _list;

    public static void Refresh()
    {
        foreach (var arr in _arrays)
        {
            try { DestroyPhysicalMonitors((uint)arr.Length, arr); } catch { }
        }
        _arrays.Clear();
        _list.Clear();

        EnumDisplayMonitors(IntPtr.Zero, IntPtr.Zero, (IntPtr hMon, IntPtr hdc, IntPtr rect, IntPtr data) =>
        {
            // 某些机器上 GetNumberOfPhysicalMonitorsFromHMONITOR 第一次返回 0，需要重试
            uint n = 0;
            for (int a = 0; a < 5 && n == 0; a++)
            {
                if (!GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, out n) || n == 0)
                {
                    n = 0;
                    System.Threading.Thread.Sleep(150);
                }
            }
            if (n == 0) return true;

            PHYSICAL_MONITOR[] arr = null!;
            bool got = false;
            for (int a = 0; a < 6 && !got; a++)
            {
                arr = new PHYSICAL_MONITOR[n];
                // 某些机器第一次 GetPhysicalMonitorsFromHMONITOR 返回成功但句柄为 0，需重试
                if (GetPhysicalMonitorsFromHMONITOR(hMon, n, arr) && arr.Length > 0 && arr[0].hPhysicalMonitor != IntPtr.Zero)
                {
                    got = true;
                    break;
                }
                System.Threading.Thread.Sleep(150);
            }
            if (!got) return true;

            _arrays.Add(arr);
            for (int i = 0; i < arr.Length; i++)
            {
                var d = new Display { Name = string.IsNullOrWhiteSpace(arr[i].szPhysicalMonitorDescription) ? "显示器" : arr[i].szPhysicalMonitorDescription! };
                d.hPhysical = arr[i].hPhysicalMonitor;
                d.owner = arr;
                ReadDdc(d);
                _list.Add(d);
            }
            return true;
        }, IntPtr.Zero);

        // 若有重复描述，追加编号
        var counts = new Dictionary<string, int>();
        foreach (var d in _list)
        {
            counts.TryGetValue(d.Name, out int c);
            counts[d.Name] = c + 1;
            if (c > 0) d.Name = d.Name + " (" + (c + 1) + ")";
        }

        // 完全没有物理显示器时，才回退用 WMI 内置屏（避免外接屏读取超时时误加 ghost 内置屏）
        if (_list.Count == 0) AddWmiInternalIfAny();
    }

    private static void AddWmiInternalIfAny()
    {
        if (!_wmiTried)
        {
            _wmiTried = true;
            try
            {
                using var s = new ManagementObjectSearcher(@"root\WMI", "SELECT CurrentBrightness FROM WmiMonitorBrightness");
                foreach (ManagementObject o in s.Get())
                {
                    _wmiOk = true;
                    break;
                }
            }
            catch { _wmiOk = false; }
        }
        if (!_wmiOk) return;

        var d = new Display { Name = "内置显示器", Controllable = true, Internal = true, Min = 0, Max = 100, Cur = 50 };
        try
        {
            using var s = new ManagementObjectSearcher(@"root\WMI", "SELECT CurrentBrightness FROM WmiMonitorBrightness");
            foreach (ManagementObject o in s.Get())
            {
                d.Cur = Convert.ToInt32(o["CurrentBrightness"]);
                break;
            }
        }
        catch { }
        _list.Add(d);
    }

    private static void ReadDdc(Display d)
    {
        if (d.hPhysical == IntPtr.Zero) { d.Controllable = false; return; }
        System.Threading.Thread.Sleep(60);
        for (int attempt = 0; attempt < 9; attempt++)
        {
            if (GetVCPFeatureAndVCPFeatureReply(d.hPhysical, VCP_BRIGHTNESS, IntPtr.Zero, out uint cur, out uint max) && max > 0)
            {
                d.Cur = (int)cur;
                d.Min = 0;
                d.Max = (int)max;
                d.Controllable = true;
                return;
            }
            System.Threading.Thread.Sleep(80);
        }
        d.Controllable = false;
    }

    public static void Set(Display d, int percent)
    {
        if (percent < 0) percent = 0;
        if (percent > 100) percent = 100;
        int v = d.Min + (d.Max - d.Min) * percent / 100;
        if (d.Internal)
        {
            try
            {
                using var cls = new ManagementClass(@"root\WMI", "WmiMonitorBrightnessMethods", null);
                foreach (ManagementObject o in cls.GetInstances())
                {
                    o.InvokeMethod("WmiSetBrightness", new object[] { (uint)0, (byte)v });
                    break;
                }
            }
            catch { }
            return;
        }
        if (d.hPhysical != IntPtr.Zero && d.Controllable)
        {
            try { SetVCPFeature(d.hPhysical, VCP_BRIGHTNESS, (uint)v); } catch { }
            d.Cur = v;
        }
    }

    // ---------------- P/Invoke ----------------

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    internal struct PHYSICAL_MONITOR
    {
        public IntPtr hPhysicalMonitor;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
        public string? szPhysicalMonitorDescription;
    }

    private delegate bool MonitorEnumProc(IntPtr hMonitor, IntPtr hdc, IntPtr lprcMonitor, IntPtr dwData);

    [DllImport("user32.dll")]
    private static extern bool EnumDisplayMonitors(IntPtr hdc, IntPtr lprcClip, MonitorEnumProc lpfnEnum, IntPtr dwData);

    [DllImport("dxva2.dll", SetLastError = true)]
    private static extern bool GetNumberOfPhysicalMonitorsFromHMONITOR(IntPtr hMonitor, out uint pdwNumberOfPhysicalMonitors);

    [DllImport("dxva2.dll", SetLastError = true)]
    private static extern bool GetPhysicalMonitorsFromHMONITOR(IntPtr hMonitor, uint dwPhysicalMonitorArraySize, [Out] PHYSICAL_MONITOR[] pPhysicalMonitorArray);

    [DllImport("dxva2.dll", SetLastError = true)]
    private static extern bool GetVCPFeatureAndVCPFeatureReply(IntPtr hMonitor, byte bVCPCode, IntPtr pvct, out uint pdwCurrentValue, out uint pdwMaximumValue);

    [DllImport("dxva2.dll", SetLastError = true)]
    private static extern bool SetVCPFeature(IntPtr hMonitor, byte bVCPCode, uint dwNewValue);

    [DllImport("dxva2.dll", SetLastError = true)]
    private static extern bool DestroyPhysicalMonitors(uint dwPhysicalMonitorArraySize, [In] PHYSICAL_MONITOR[] pPhysicalMonitorArray);
}
