using Avalonia;
using Avalonia.Headless;
using Avalonia.Headless.XUnit;
using Avalonia.Threading;
using NavMaker.App.Services;
using NavMaker.App.ViewModels;
using NavMaker.App.Views;

namespace NavMaker.App.Tests;

/// <summary>Renders the real window through the headless Skia platform and saves PNGs for review (NAVMAKER_SHOTS or temp).
/// The 3D view needs OpenGL, which headless does not have: it is only checked by launching the real app.</summary>
public class UiTests
{
    private static async Task<(MainWindow w, MainViewModel vm)> Open(int width, int height, bool run, Tab tab)
    {
        var (vm, _) = T.Main(); await vm.InitializeAsync(); await vm.LoadDefaultsAsync("gmod");
        var w = new MainWindow { DataContext = vm, Width = width, Height = height }; w.Show();
        if (run) { await vm.StartAsync(false); await vm.Viewer.RefreshAsync(true); }
        vm.SelectedTab = (int)tab;
        Dispatcher.UIThread.RunJobs(); w.UpdateLayout();
        return (w, vm);
    }

    private static void Shot(MainWindow w, string name)
    {
        Dispatcher.UIThread.RunJobs(); w.UpdateLayout();
        using var frame = w.CaptureRenderedFrame(); Assert.NotNull(frame);
        Directory.CreateDirectory(T.Scratch); frame!.Save(Path.Combine(T.Scratch, name + ".png"));
    }

    [AvaloniaTheory]
    [InlineData(1100, 700)]
    [InlineData(2560, 1440)]
    public async Task ScreensRender(int width, int height)
    {
        string s = $"{width}x{height}";
        foreach (var (tab, name, run) in new[] { (Tab.Progress, "empty", false), (Tab.Settings, "settings", false), (Tab.Progress, "progress", true), (Tab.Map, "map2d", true), (Tab.Report, "report", true) })
        {
            var (w, vm) = await Open(width, height, run, tab); Shot(w, $"{name}-{s}"); w.Close(); vm.Shutdown();
        }
    }

    [AvaloniaFact]
    public async Task OptimiserAndPortugueseRender()
    {
        var (vm, dir) = T.Main("opt.bsp"); await vm.InitializeAsync(); await vm.LoadDefaultsAsync("gmod");
        string nav = Path.Combine(dir, "in.nav"); File.WriteAllText(nav, "n"); vm.SetInput(nav); vm.Job = vm.Jobs.First(j => j.Kind == JobKind.OptimiseNav);
        var w = new MainWindow { DataContext = vm, Width = 1100, Height = 700 }; w.Show();
        await vm.StartAsync(false); vm.SelectedTab = (int)Tab.Optimiser; Shot(w, "optimiser-1100x700");
        vm.Language = Array.IndexOf(Loc.Languages, "pt-BR"); vm.SelectedTab = (int)Tab.Progress; Shot(w, "portuguese-1100x700");
        vm.Language = 0; w.Close(); vm.Shutdown();
    }
}

public class LanguageTests
{
    [AvaloniaFact]
    public async Task SwitchingLanguageRelabelsStaticTextAtOnce()
    {
        var (vm, _) = T.Main(); await vm.InitializeAsync();
        var w = new MainWindow { DataContext = vm, Width = 1100, Height = 700 }; w.Show();
        static IEnumerable<string> Texts(MainWindow w) => Avalonia.VisualTree.VisualExtensions.GetVisualDescendants(w).OfType<Avalonia.Controls.TextBlock>().Select(t => t.Text ?? "");
        Assert.Contains("Target game", Texts(w), StringComparer.OrdinalIgnoreCase);
        vm.Language = 1; Dispatcher.UIThread.RunJobs(); w.UpdateLayout();
        Assert.DoesNotContain("Target game", Texts(w), StringComparer.OrdinalIgnoreCase);
        vm.Language = 0; w.Close(); vm.Shutdown();
    }
}
