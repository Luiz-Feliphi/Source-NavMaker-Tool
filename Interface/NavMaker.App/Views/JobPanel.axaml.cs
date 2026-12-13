using Avalonia.Controls;
using Avalonia.Interactivity;
using Avalonia.Platform.Storage;
using NavMaker.App.ViewModels;

namespace NavMaker.App.Views;

public partial class JobPanel : UserControl
{
    public JobPanel() => InitializeComponent();

    private MainViewModel? Vm => DataContext as MainViewModel;

    private async Task<string?> Pick(string title, params string[] patterns)
    {
        var top = TopLevel.GetTopLevel(this); if (top is null) return null;
        var files = await top.StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions { Title = title, AllowMultiple = false, FileTypeFilter = [new FilePickerFileType(title) { Patterns = patterns }] });
        return files.Count > 0 ? files[0].TryGetLocalPath() : null;
    }

    private async void BrowseBsp(object? s, RoutedEventArgs e) { if (await Pick("BSP / NAV", "*.bsp", "*.nav") is { } p) Vm?.SetInput(p); }
    private async void BrowseNav(object? s, RoutedEventArgs e) { if (await Pick("NAV", "*.nav") is { } p) Vm?.SetInput(p); }

    private async void BrowseOutput(object? s, RoutedEventArgs e)
    {
        var top = TopLevel.GetTopLevel(this); if (top is null || Vm is null) return;
        var f = await top.StorageProvider.SaveFilePickerAsync(new FilePickerSaveOptions { Title = "NAV", DefaultExtension = "nav", SuggestedFileName = System.IO.Path.GetFileName(Vm.OutputPath), ShowOverwritePrompt = false });
        if (f?.TryGetLocalPath() is { } p) Vm.OutputPath = MainViewModel.WithNavEnding(p);
    }
}
