using Avalonia.Controls;
using Avalonia.Interactivity;
using Avalonia.Platform.Storage;
using NavMaker.App.ViewModels;

namespace NavMaker.App.Views;

public partial class SettingsView : UserControl
{
    public SettingsView() => InitializeComponent();

    private async void BrowseCore(object? s, RoutedEventArgs e)
    {
        if (TopLevel.GetTopLevel(this) is not { } top || DataContext is not MainViewModel vm) return;
        var f = await top.StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions { Title = "navmaker.exe", FileTypeFilter = [new FilePickerFileType("navmaker") { Patterns = ["*.exe"] }] });
        if (f.Count > 0 && f[0].TryGetLocalPath() is { } p) vm.CorePath = p;
    }
}
