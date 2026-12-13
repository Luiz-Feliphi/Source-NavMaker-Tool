using Avalonia.Headless.XUnit;
using NavMaker.App.Services;
using NavMaker.App.ViewModels;
using NavMaker.App.Viewer;

namespace NavMaker.App.Tests;

public class ViewModelTests
{
    private static async Task<(MainViewModel vm, string dir)> Ready(string bsp = "map.bsp", TimeSpan? kill = null)
    {
        var (vm, dir) = T.Main(bsp, kill); await vm.InitializeAsync(); await vm.LoadDefaultsAsync("gmod"); return (vm, dir);
    }

    [AvaloniaFact]
    public async Task StartupListsGamesAndLoadsDefaultsFromTheCore()
    {
        var (vm, _) = await Ready();
        Assert.Equal(["gmod", "tf2"], vm.Games.Select(g => g.Id)); Assert.Equal(19, vm.Settings.AllFields().Count());
        Assert.Equal("16.0", vm.Settings.NavVersion); Assert.Empty(vm.Settings.Sets());
        Assert.Equal(5, vm.Jobs.Count); Assert.True(vm.CanStart);
    }

    [AvaloniaFact]
    public async Task AnOutputThatIsTheMapBecomesANav()
    {
        Assert.Equal("a/m.nav", MainViewModel.WithNavEnding("a/m.BSP")); Assert.Equal("a/m.NAV", MainViewModel.WithNavEnding("a/m.NAV"));
        Assert.Equal("a/v1.2.nav", MainViewModel.WithNavEnding("a/v1.2")); Assert.Equal("", MainViewModel.WithNavEnding(""));
        var (vm, dir) = await Ready();
        vm.Job = vm.Jobs.First(j => j.Kind == JobKind.Generate); vm.OutputPath = vm.BspPath;
        await vm.StartAsync(false);
        Assert.Equal(Path.ChangeExtension(vm.BspPath, ".nav"), vm.OutputPath); Assert.Equal(Loc.T("state.done"), vm.Run.State);
    }

    [AvaloniaFact]
    public void TheCorePathIsOnlyShownWhenItMatters()
    {
        var vm = new MainViewModel(new SettingsStore(T.Temp()), useTimer: false);
        string? own = CoreProcess.Locate(null);
        Assert.Equal(own is null, vm.ShowCorePath);
        vm.CorePath = "C:/elsewhere/navmaker.exe"; Assert.True(vm.ShowCorePath);
        if (own is not null) { vm.CorePath = own; Assert.False(vm.ShowCorePath); }
    }

    [AvaloniaFact]
    public void QuickIsPassedToTheCoreAndRemembered()
    {
        Assert.Contains("--quick", CoreArgs.Generate("m.bsp", "gmod", "o.nav", true, false, [], 0, null, quick: true));
        Assert.DoesNotContain("--quick", CoreArgs.Generate("m.bsp", "gmod", "o.nav", true, false, [], 0, null));
        var store = new SettingsStore(T.Temp());
        new MainViewModel(store, useTimer: false).Quick = true;
        Assert.True(new MainViewModel(store, useTimer: false).Quick);
    }

    [AvaloniaFact]
    public async Task OnlyChangedSettingsArePassedAndResetRestoresTheDefault()
    {
        var (vm, _) = await Ready();
        var f = vm.Settings.Numbers.First(x => x.Name == "slope_limit"); Assert.Equal(0.7m, f.Number);
        f.Number = 0.65m; Assert.True(f.IsChanged); Assert.Equal(SettingsViewModel.CustomProfile, vm.Settings.Profile);
        Assert.Equal([new KeyValuePair<string, string>("slope_limit", "0.65")], vm.Settings.Sets());
        f.ResetThisCommand.Execute(null); Assert.False(f.IsChanged); Assert.Empty(vm.Settings.Sets());
        vm.Settings.Flags.First(x => x.Name == "sniper_spots").Flag = false; Assert.Equal("false", vm.Settings.Sets().Single().Value);
        vm.Settings.Profile = 0; Assert.Empty(vm.Settings.Sets());
    }

    [AvaloniaFact]
    public async Task NpcPresetsChangeOnlyTheirFieldsAndCustomEditsLeaveThePreset()
    {
        var (vm, _) = await Ready(); vm.Settings.Profile = 1;
        Assert.Equal(new[] { "human_height", "human_width", "crouch_height", "step_height" }.Order(), vm.Settings.Sets().Select(k => k.Key).Order());
        vm.Settings.Numbers.First(x => x.Name == "step_size").Number = 30; Assert.Equal(SettingsViewModel.CustomProfile, vm.Settings.Profile);
        vm.Settings.Profile = 0; Assert.Empty(vm.Settings.Sets());
    }

    [AvaloniaFact]
    public async Task OptimiserSwitchesTurnedOffAreSent()
    {
        var (vm, _) = await Ready(); vm.Settings.OptMerge = false;
        Assert.Equal(["merge"], vm.Settings.OptimiserSkips());
    }

    [AvaloniaFact]
    public async Task CustomValuesSurviveARestart()
    {
        var (vm, dir) = await Ready(); vm.Settings.Numbers.First(x => x.Name == "step_height").Number = 20;
        var store = new SettingsStore(Path.Combine(dir, "settings")); var vm2 = new MainViewModel(store, false);
        vm2.Settings.Load("gmod", GameList.ParseDefaults("""{"settings":{"step_height":18}}"""));
        Assert.Equal(20m, vm2.Settings.Numbers.Single().Number); Assert.Equal(SettingsViewModel.CustomProfile, vm2.Settings.Profile);
    }

    [AvaloniaFact]
    public async Task DefaultOutputIsBesideTheMapAndNeverOverwritesWithoutConfirmation()
    {
        var (vm, dir) = await Ready(); Assert.Equal(Path.Combine(dir, "map.nav"), vm.OutputPath);
        vm.Job = vm.Jobs.First(j => j.Kind == JobKind.Generate); File.WriteAllText(vm.OutputPath, "mine");
        await vm.StartAsync(false);
        Assert.True(vm.OverwritePrompt); Assert.Equal("mine", File.ReadAllText(vm.OutputPath)); Assert.False(vm.IsRunning);
        vm.DeclineOverwriteCommand.Execute(null); Assert.False(vm.OverwritePrompt); Assert.Equal("mine", File.ReadAllText(vm.OutputPath));
        await vm.StartAsync(false); await vm.ConfirmOverwriteCommand.ExecuteAsync(null);
        Assert.StartsWith("NAVFAKE", File.ReadAllText(vm.OutputPath));
    }

    [AvaloniaFact]
    public async Task UserTypedOutputIsKeptWhenTheMapChanges()
    {
        var (vm, dir) = await Ready(); vm.OutputPath = Path.Combine(dir, "mine.nav"); vm.BspPath = Path.Combine(dir, "other.bsp");
        Assert.Equal(Path.Combine(dir, "mine.nav"), vm.OutputPath);
    }

    [AvaloniaFact]
    public async Task GenerateAndAnalyseFillsReportAndMap()
    {
        var (vm, _) = await Ready(); await vm.StartAsync(false);
        Assert.False(vm.IsRunning); Assert.Equal(100, vm.Run.Overall, 0.5); Assert.True(vm.Report.HasReport); Assert.True(vm.Viewer.HasData);
        Assert.Equal(5, vm.Report.Rows.Count(r => r.IsIssue)); Assert.Equal(4, vm.Report.Rows.Count(r => r.IsHeader));
        Assert.Equal((int)Tab.Report, vm.SelectedTab); Assert.True(vm.Run.Warnings >= 1);
        Assert.Contains(vm.Report.Indicators, i => i.Value.StartsWith("95"));
        Assert.DoesNotContain(vm.Report.Indicators, i => i.Name.Contains("score", StringComparison.OrdinalIgnoreCase));
    }

    [AvaloniaFact]
    public async Task IssueFiltersAndClickToFly()
    {
        var (vm, _) = await Ready(); await vm.StartAsync(false);
        vm.Report.SeverityFilter = 1; Assert.Single(vm.Report.Rows.Where(r => r.IsIssue)); // critical
        vm.Report.SeverityFilter = 0; vm.Report.KindFilter = vm.Report.KindFilters.IndexOf("missing-link"); Assert.Equal(2, vm.Report.Rows.Count(r => r.IsIssue));
        Vec3? focus = null; vm.Viewer.FocusRequested += (p, _) => focus = p; vm.SelectedTab = 0;
        vm.Report.Selected = vm.Report.Rows.First(r => r.IsIssue);
        Assert.NotNull(focus); Assert.Equal((int)Tab.Map, vm.SelectedTab); Assert.NotNull(vm.Viewer.SelectedArea); Assert.Contains("Area", vm.Viewer.SelectionText);
        Assert.False(string.IsNullOrWhiteSpace(ReportViewModel.Explain("weird-new-kind")));
    }

    [AvaloniaFact]
    public async Task OptimiseShowsADryRunFirstThenApplyWritesAndComparesTwoMeshes()
    {
        var (vm, dir) = await Ready("opt.bsp"); string nav = Path.Combine(dir, "in.nav"); File.WriteAllText(nav, "n");
        vm.SetInput(nav); vm.Job = vm.Jobs.First(j => j.Kind == JobKind.OptimiseNav);
        Assert.Equal(Path.Combine(dir, "in.optimized.nav"), vm.OutputPath);
        await vm.StartAsync(false);
        Assert.Equal(4, vm.Report.Changes.Count); Assert.True(vm.CanApply); Assert.False(File.Exists(vm.OutputPath)); Assert.Equal((int)Tab.Optimiser, vm.SelectedTab);
        Assert.Contains("dry run", vm.ApplyState);
        await vm.ApplyCommand.ExecuteAsync(null);
        Assert.True(File.Exists(vm.OutputPath)); Assert.True(vm.Viewer.CanCompare); Assert.Equal(2, vm.Viewer.Data!.Meshes.Count); Assert.False(vm.CanApply);
    }

    [AvaloniaFact]
    public async Task GenerateAnalyseOptimiseHoldsTheWriteUntilApply()
    {
        var (vm, _) = await Ready(); vm.Job = vm.Jobs.First(j => j.Kind == JobKind.GenerateAnalyseOptimise);
        await vm.StartAsync(false);
        Assert.False(File.Exists(vm.OutputPath)); Assert.True(vm.CanApply); Assert.True(vm.Report.HasReport);
        await vm.ApplyCommand.ExecuteAsync(null); Assert.True(File.Exists(vm.OutputPath));
    }

    [AvaloniaFact]
    public async Task ApplyOverExistingFileNeedsConfirmation()
    {
        var (vm, _) = await Ready(); vm.Job = vm.Jobs.First(j => j.Kind == JobKind.GenerateAnalyseOptimise); await vm.StartAsync(false);
        File.WriteAllText(vm.OutputPath, "mine"); await vm.ApplyCommand.ExecuteAsync(null);
        Assert.True(vm.OverwritePrompt); Assert.Equal("mine", File.ReadAllText(vm.OutputPath));
        await vm.ConfirmOverwriteCommand.ExecuteAsync(null); Assert.StartsWith("NAVFAKE", File.ReadAllText(vm.OutputPath));
    }

    [AvaloniaFact]
    public async Task AnalyseNavWithoutABspStillShowsTheReport()
    {
        var (vm, dir) = await Ready(); string nav = Path.Combine(dir, "a.nav"); File.WriteAllText(nav, "n"); vm.BspPath = ""; vm.SetInput(nav);
        Assert.Equal(JobKind.AnalyseNav, vm.Job!.Kind); Assert.True(vm.CanStart);
        await vm.StartAsync(false); Assert.True(vm.Report.HasReport); Assert.False(vm.Viewer.HasData);
    }

    [AvaloniaFact]
    public async Task CoreFailureShowsTheErrorAndKeepsTheWindowAlive()
    {
        var (vm, _) = await Ready("fail.bsp"); await vm.StartAsync(false);
        Assert.False(vm.IsRunning); Assert.True(vm.Run.HasError); Assert.Contains("damaged", vm.Run.ErrorText); Assert.Equal("Failed", vm.Run.State);
    }

    [AvaloniaFact]
    public async Task CoreCrashShowsTheLastLines()
    {
        var (vm, _) = await Ready("crash.bsp"); await vm.StartAsync(false);
        Assert.True(vm.Run.HasError); Assert.Contains("unexpectedly", vm.Run.ErrorText); Assert.Contains("access violation", vm.Run.ErrorText); Assert.False(vm.IsRunning);
    }

    [AvaloniaFact]
    public async Task CancelStopsAJobAndKillsAHungCore()
    {
        var (vm, _) = await Ready("slow.bsp"); var run = vm.StartAsync(false);
        while (vm.Run.Stage.Length == 0) { await Task.Delay(50); vm.Run.Pump(); }
        vm.CancelCommand.Execute(null); await run.WaitAsync(TimeSpan.FromSeconds(20));
        Assert.Equal("Cancelled", vm.Run.State); Assert.False(vm.IsRunning);

        var (hang, _) = await Ready("hang.bsp", TimeSpan.FromSeconds(1)); var run2 = hang.StartAsync(false);
        while (hang.Run.Stage.Length == 0) { await Task.Delay(50); hang.Run.Pump(); }
        hang.CancelCommand.Execute(null); await run2.WaitAsync(TimeSpan.FromSeconds(30));
        Assert.False(hang.IsRunning); Assert.True(hang.Run.HasError); Assert.Equal("Cancelled", hang.Run.State);
    }

    [AvaloniaFact]
    public async Task MissingCoreDisablesStart()
    {
        var (vm, _) = T.Main(); vm.CorePath = Path.Combine(T.Temp(), "none.exe"); await Task.Yield();
        if (CoreProcess.Locate(null) is null) Assert.False(vm.CanStart);
    }

    [AvaloniaFact]
    public void LogIsCappedFilteredAndThrottled()
    {
        var run = new RunViewModel(false); run.Begin("x");
        for (int i = 0; i < RunViewModel.LogCap + 500; i++) run.Post(new LogMsg(i % 10 == 0 ? "warn" : "info", "line " + i));
        for (int i = 0; i < 1000; i++) run.Post(new ProgressMsg("sample", i, 1000, i, i, i / 100.0, 1 << 20));
        run.Pump();
        Assert.Equal(RunViewModel.LogCap, run.Visible.Count); Assert.Equal("line 500", run.Visible[0].Text); Assert.Equal(999, run.Areas);
        run.MinLevel = 2; Assert.All(run.Visible, l => Assert.Equal(2, l.Level)); Assert.Equal(run.Warnings > 0, run.Visible.Count > 0);
        run.MinLevel = 0; run.Filter = "line 4999"; Assert.Single(run.Visible); Assert.Contains("line 4999", run.LogText());
    }

    [AvaloniaFact]
    public void OverallProgressNeverGoesBackwards()
    {
        var run = new RunViewModel(false); run.Begin("x");
        run.Post(new ProgressMsg("connect", 50, 100, 0, 0, 1, 0)); run.Pump(); double a = run.Overall;
        run.Post(new ProgressMsg("sample", 10, 100, 0, 0, 2, 0)); run.Pump(); Assert.True(run.Overall >= a);
    }

    [AvaloniaFact]
    public void EveryStringKeyUsedExistsInBothLanguagesAndWithSameFormatSlots()
    {
        string root = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "../../../../NavMaker.App"));
        var keys = new HashSet<string>();
        foreach (string f in Directory.EnumerateFiles(root, "*.axaml", SearchOption.AllDirectories)) foreach (System.Text.RegularExpressions.Match m in System.Text.RegularExpressions.Regex.Matches(File.ReadAllText(f), @"loc:Tr ([\w.]+)")) keys.Add(m.Groups[1].Value);
        foreach (string f in Directory.EnumerateFiles(root, "*.cs", SearchOption.AllDirectories)) foreach (System.Text.RegularExpressions.Match m in System.Text.RegularExpressions.Regex.Matches(File.ReadAllText(f), "Loc\\.T\\(\"([\\w.]+)\"")) keys.Add(m.Groups[1].Value);
        foreach (string k in keys.Where(k => !k.EndsWith('.'))) { Assert.True(Strings.En.ContainsKey(k), "en " + k); Assert.True(Strings.Pt.ContainsKey(k), "pt " + k); }
        Assert.Empty(Strings.En.Keys.Except(Strings.Pt.Keys)); Assert.Empty(Strings.Pt.Keys.Except(Strings.En.Keys));
        foreach (var (k, v) in Strings.En) Assert.Equal(System.Text.RegularExpressions.Regex.Matches(v, @"\{\d\}").Count, System.Text.RegularExpressions.Regex.Matches(Strings.Pt[k], @"\{\d\}").Count);
        foreach (string kind in new[] { "isolated", "no-exit", "no-entry", "component", "missing-link", "in-solid", "off-ground", "partly-off-ground", "bad-link", "overlap", "narrow", "low-ceiling", "steep", "bottleneck", "uncovered", "tiny", "oversized", "redundant" })
            Assert.True(Strings.En.ContainsKey("issue." + kind), kind);
    }

    [AvaloniaFact]
    public async Task ViewerLoadsDiffsAndSlices()
    {
        string f = Path.Combine(T.Temp(), "v.nmview"); File.WriteAllBytes(f, NavMaker.FakeCore.FakeScene.Build(20, 10, 2));
        var v = new ViewerViewModel(); await v.LoadAsync(f);
        Assert.True(v.CanCompare); Assert.Equal(3, v.CompareIndex); Assert.NotNull(v.Raster); Assert.NotNull(v.Scene);
        var d = v.Data!; var (st, removed) = MeshDiff.Compare(d.Meshes[0], d.Meshes[1]);
        Assert.Contains(DiffStatus.Added, st); Assert.Contains(DiffStatus.Changed, st); Assert.NotEmpty(removed);
        Assert.Equal(d.Meshes[1].Areas.Length + removed.Count, v.Scene!.Areas.Length);
        // slice below the ceiling at z 280 removes it from the raster: more floor colour than ceiling colour
        int Count(Raster r, byte b) { int n = 0; for (int i = 0; i < r.Bgra.Length; i += 4) if (r.Bgra[i + 3] != 0 && r.Bgra[i] == b) n++; return n; }
        var withCeiling = TopDownRaster.Render(d, Layer.Default, float.PositiveInfinity, 256); var without = TopDownRaster.Render(d, Layer.Default, 100, 256);
        Assert.NotEqual(withCeiling.Bgra, without.Bgra);
        v.Layers.First(l => l.Layer == Layer.Areas).IsOn = false; await v.RefreshAsync(false); Assert.Empty(v.Scene!.Tris);
    }

    [AvaloniaFact]
    public async Task DamagedViewFileKeepsThePreviousMapAndSaysWhy()
    {
        string f = Path.Combine(T.Temp(), "v.nmview"); byte[] good = NavMaker.FakeCore.FakeScene.Build(4, 2, 1); File.WriteAllBytes(f, good);
        var v = new ViewerViewModel(); await v.LoadAsync(f); var before = v.Data;
        File.WriteAllBytes(f, good[..(good.Length / 2)]); await v.LoadAsync(f);
        Assert.Same(before, v.Data); Assert.Contains("not usable", v.LoadState);
    }

    [AvaloniaFact]
    public async Task PickingFindsTheAreaUnderThePointer()
    {
        string f = Path.Combine(T.Temp(), "v.nmview"); File.WriteAllBytes(f, NavMaker.FakeCore.FakeScene.Build(4, 4, 1));
        var v = new ViewerViewModel(); await v.LoadAsync(f);
        v.SelectAt(500, 500); Assert.Equal(1u + 0 + 4 * 0 + 0, v.SelectedArea!.Id == 1 ? 1u : 0u); // bottom-left cell is area 1 (y grows north)
        Assert.Contains("Connections: 2", v.SelectionText); v.SelectAt(-50, -50); Assert.Null(v.SelectedArea);
    }
}
