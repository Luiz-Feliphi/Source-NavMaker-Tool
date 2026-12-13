using Avalonia;
using Avalonia.Controls;
using Avalonia.Interactivity;
using NavMaker.App.ViewModels;

namespace NavMaker.App.Views;

public partial class MapTab : UserControl
{
    public MapTab() { InitializeComponent(); }

    protected override void OnDataContextChanged(EventArgs e)
    {
        base.OnDataContextChanged(e);
        if (DataContext is ViewerViewModel vm) { View2D.Attach(vm); View3D.Attach(vm); }
    }

    private void OnFit(object? s, RoutedEventArgs e) => (DataContext as ViewerViewModel)?.RequestFit();
}
