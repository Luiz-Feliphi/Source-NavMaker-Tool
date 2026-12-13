using Avalonia.Controls;
using Avalonia.Interactivity;
using Avalonia.Platform.Storage;
using NavMaker.App.ViewModels;

namespace NavMaker.App.Views;

public partial class ProgressView : UserControl
{
    public ProgressView()
    {
        InitializeComponent();
        // Follow the newest line, like a terminal.
        Log.Items.CollectionChanged += (_, _) => { if (Log.ItemCount > 0) Log.ScrollIntoView(Log.ItemCount - 1); };
    }

    private async void CopyLog(object? s, RoutedEventArgs e)
    {
        if (DataContext is RunViewModel vm && TopLevel.GetTopLevel(this)?.Clipboard is { } cb) await cb.SetTextAsync(vm.LogText());
    }

    private async void SaveLog(object? s, RoutedEventArgs e)
    {
        if (DataContext is not RunViewModel vm || TopLevel.GetTopLevel(this) is not { } top) return;
        var f = await top.StorageProvider.SaveFilePickerAsync(new FilePickerSaveOptions { Title = "Log", DefaultExtension = "txt", SuggestedFileName = "navmaker-log.txt" });
        if (f?.TryGetLocalPath() is { } p) await File.WriteAllTextAsync(p, vm.LogText());
    }
}
