using System.Collections.ObjectModel;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Windows.Graphics;

namespace LumaWinUI;

public sealed partial class MainWindow : Window
{
    public ObservableCollection<MonitorVm> Monitors { get; } = new();

    public MainWindow()
    {
        this.InitializeComponent();
        Title = "Luma";

        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);
        SystemBackdrop = new MicaBackdrop();

        if (Content is FrameworkElement fe) fe.RequestedTheme = ElementTheme.Dark;

        try { AppWindow.Resize(new SizeInt32(900, 620)); } catch { }

        Brightness.Refresh();
        foreach (var d in Brightness.List) Monitors.Add(new MonitorVm(d));
        MonitorList.ItemsSource = Monitors;

        Nav.SelectedItem = Nav.MenuItems[0];
        ShowPage("display");
    }

    private void Nav_SelectionChanged(NavigationView sender, NavigationViewSelectionChangedEventArgs args)
    {
        if (args.SelectedItem is NavigationViewItem it && it.Tag is string tag)
            ShowPage(tag);
    }

    private void ShowPage(string tag)
    {
        PageDisplay.Visibility = tag == "display" ? Visibility.Visible : Visibility.Collapsed;
        PageSettings.Visibility = tag == "settings" ? Visibility.Visible : Visibility.Collapsed;
        PageAbout.Visibility = tag == "about" ? Visibility.Visible : Visibility.Collapsed;
    }

    private void Rescan_Click(object sender, RoutedEventArgs e)
    {
        Brightness.Refresh();
        Monitors.Clear();
        foreach (var d in Brightness.List) Monitors.Add(new MonitorVm(d));
    }
}
