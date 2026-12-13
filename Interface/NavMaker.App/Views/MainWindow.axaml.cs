using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Platform.Storage;
using NavMaker.App.ViewModels;

namespace NavMaker.App.Views;

public partial class MainWindow : Window
{
    public MainWindow()
    {
        InitializeComponent();
        AddHandler(DragDrop.DragOverEvent, (_, e) => e.DragEffects = e.Data.Contains(DataFormats.Files) ? DragDropEffects.Copy : DragDropEffects.None);
        AddHandler(DragDrop.DropEvent, OnDrop);
    }

    private void OnDrop(object? sender, DragEventArgs e)
    {
        if (DataContext is not MainViewModel vm || e.Data.GetFiles() is not { } files) return;
        foreach (var f in files)
            if (f.TryGetLocalPath() is { } p && (p.EndsWith(".bsp", StringComparison.OrdinalIgnoreCase) || p.EndsWith(".nav", StringComparison.OrdinalIgnoreCase)))
                vm.SetInput(p);
    }
}
