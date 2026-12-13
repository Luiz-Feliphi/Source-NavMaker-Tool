using Avalonia.Controls;
using NavMaker.App.Services;
using NavMaker.App.ViewModels;

namespace NavMaker.App.Views;

public partial class OptimiserView : UserControl
{
    public OptimiserView() => InitializeComponent();

    /// <summary>Picking a proposed change shows where it is on the map.</summary>
    private void OnChangePicked(object? s, SelectionChangedEventArgs e)
    {
        if (DataContext is MainViewModel vm && e.AddedItems.Count > 0 && e.AddedItems[0] is ChangeRow r)
            vm.Viewer.FocusIssue(new Issue(r.Change.Kind, Severity.Info, r.Change.Area, r.Change.Other, r.Change.Dir, r.Change.Pos, r.Change.Value, null));
    }
}
