using System;
using System.ComponentModel;

namespace LumaWinUI;

public sealed class MonitorVm : INotifyPropertyChanged
{
    private readonly Display _d;
    private readonly bool _ready;
    private double _percent;

    public MonitorVm(Display d)
    {
        _d = d;
        _percent = d.Max > d.Min ? (d.Cur - d.Min) * 100.0 / (d.Max - d.Min) : d.Cur;
        if (_percent < 0) _percent = 0;
        if (_percent > 100) _percent = 100;
        _ready = true;
    }

    public string Name => _d.Name;
    public bool Controllable => _d.Controllable;

    public double Percent
    {
        get => _percent;
        set
        {
            if (Math.Abs(value - _percent) < 0.001) return;
            _percent = value;
            OnPropertyChanged(nameof(Percent));
            OnPropertyChanged(nameof(PercentText));
            if (_ready) Brightness.Set(_d, (int)Math.Round(value));
        }
    }

    public string PercentText => ((int)Math.Round(_percent)) + "%";

    public event PropertyChangedEventHandler? PropertyChanged;
    private void OnPropertyChanged(string n) => PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(n));
}
