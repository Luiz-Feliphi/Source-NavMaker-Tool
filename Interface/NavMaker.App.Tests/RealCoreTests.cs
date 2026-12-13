using Avalonia.Headless.XUnit;
using NavMaker.App.Services;
using NavMaker.App.ViewModels;

namespace NavMaker.App.Tests;

/// <summary>The whole way through the real core and a real map. Passes without checking anything when build/main/navmaker.exe or
/// the map is absent (xunit 2 cannot skip at run time).</summary>
public class RealCoreTests
{
    private static readonly string Map = Path.Combine(Environment.GetEnvironmentVariable("NM_STEAM") ?? "C:/Program Files (x86)/Steam/steamapps/common",
        "Team Fortress 2/tf/maps/koth_viaduct.bsp");

    [AvaloniaFact]
    public async Task GenerateAnalyseOptimiseAndApply()
    {
        if (CoreProcess.Locate(null) is not { } core || !File.Exists(Map)) return;
        string dir = T.Temp(), output = Path.Combine(dir, "viaduct.nav");
        var store = new SettingsStore(Path.Combine(dir, "settings"));
        var s = store.Load(); s.CorePath = core; s.LastGame = "tf2"; store.Save(s);
        var vm = new MainViewModel(store, useTimer: false);
        await vm.InitializeAsync();
        await vm.LoadDefaultsAsync("tf2");
        Assert.Equal("tf2", vm.Game!.Id);
        Assert.Contains(vm.Settings.Numbers, n => n.Name == "step_size");

        vm.Job = vm.Jobs.First(j => j.Kind == JobKind.GenerateAnalyseOptimise);
        vm.BspPath = Map; vm.OutputPath = output; vm.Settings.OptHeights = false;
        await vm.StartCommand.ExecuteAsync(null);
        Assert.Equal(Loc.T("state.done"), vm.Run.State);
        Assert.True(vm.Report.HasReport); Assert.True(vm.CanApply); Assert.False(File.Exists(output));
        Assert.DoesNotContain(vm.Report.Changes, c => c.Kind == "fix-height");

        await vm.ApplyCommand.ExecuteAsync(null);
        Assert.Equal(Loc.T("state.done"), vm.Run.State);
        Assert.True(new FileInfo(output).Length > 100_000);
        vm.Shutdown();
    }
}
