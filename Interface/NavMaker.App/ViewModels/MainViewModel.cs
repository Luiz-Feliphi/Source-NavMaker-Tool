using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using NavMaker.App.Services;

namespace NavMaker.App.ViewModels;

public sealed record JobItem(JobKind Kind, string Title, string Description)
{
    public override string ToString() => Title;   // the accessible name of the list entry
}

public enum Tab { Progress, Settings, Map, Report, Optimiser }

public sealed partial class MainViewModel : ObservableObject
{
    private readonly SettingsStore _store;
    private readonly AppSettings _app;
    private readonly string _temp;
    private CancellationTokenSource? _cts;
    private bool _setOutput;
    private bool _outputEdited;
    private Func<Task>? _pending;
    private ApplyPlan? _plan;
    private readonly TimeSpan _killAfter;

    private sealed record ApplyPlan(string Nav, string Bsp, string Output, string? Generated);
    private sealed class StepFailed : Exception;

    public RunViewModel Run { get; }
    public SettingsViewModel Settings { get; }
    public ViewerViewModel Viewer { get; } = new();
    public ReportViewModel Report { get; }
    public ObservableCollection<GameItem> Games { get; } = new();
    public ObservableCollection<string> Recent { get; } = new();
    public ObservableCollection<JobItem> Jobs { get; } = new();
    public string[] Languages => Loc.Languages;

    [ObservableProperty] private string _bspPath = "";
    [ObservableProperty] private string _navPath = "";
    [ObservableProperty] private string _outputPath = "";
    [ObservableProperty] private GameItem? _game;
    [ObservableProperty] private JobItem? _job;
    [ObservableProperty] private bool _isRunning;
    [ObservableProperty] private bool _overwritePrompt;
    [ObservableProperty] private string _corePath = "";
    [ObservableProperty] private string _coreStatus = "";
    [ObservableProperty] private string _message = "";
    [ObservableProperty] private int _selectedTab;
    [ObservableProperty] private string? _selectedRecent;
    [ObservableProperty] private int _language;
    [ObservableProperty] private bool _quick;
    [ObservableProperty] private bool _canApply;
    [ObservableProperty] private string _applyState = "";

    public bool NeedsBsp => Job?.Kind != JobKind.AnalyseNav;
    public bool NeedsNav => Job?.Kind is JobKind.AnalyseNav or JobKind.OptimiseNav;
    public bool Generates => !NeedsNav;
    public bool WritesOutput => Job?.Kind != JobKind.AnalyseNav;
    public bool CanStart => !IsRunning && ResolvedCore() is not null && Game is not null && Job is not null
        && (!NeedsBsp && BspPath.Length == 0 || File.Exists(BspPath)) && (!NeedsNav || File.Exists(NavPath))
        && (Job.Kind == JobKind.AnalyseNav || OutputPath.Length > 0);

    public MainViewModel(SettingsStore store, bool useTimer = true, TimeSpan? killAfter = null)
    {
        _store = store; _app = store.Load(); _killAfter = killAfter ?? TimeSpan.FromSeconds(5);
        _temp = Path.Combine(Path.GetTempPath(), $"NavMaker-{Environment.ProcessId}-{Guid.NewGuid():N}");
        Loc.Instance.Language = _app.Language; Language = Math.Max(0, Array.IndexOf(Loc.Languages, _app.Language));
        Run = new RunViewModel(useTimer); Report = new ReportViewModel(Viewer); Settings = new SettingsViewModel(store, _app);
        CorePath = _app.CorePath ?? ""; Quick = _app.Quick;
        foreach (string r in _app.RecentFiles) Recent.Add(r);
        BuildJobs(); Job = Jobs[1];
        Viewer.MapRequested += () => SelectedTab = (int)Tab.Map;
        Loc.Instance.PropertyChanged += (_, e) => { if (e.PropertyName == nameof(Loc.Language)) BuildJobs(); };
    }

    private void BuildJobs()
    {
        var kind = Job?.Kind ?? JobKind.GenerateAnalyse;
        Jobs.Clear();
        foreach (var (k, key) in new[] { (JobKind.Generate, "job.generate"), (JobKind.GenerateAnalyse, "job.ga"), (JobKind.GenerateAnalyseOptimise, "job.gao"), (JobKind.AnalyseNav, "job.analyse"), (JobKind.OptimiseNav, "job.optimise") })
            Jobs.Add(new JobItem(k, Loc.T(key), Loc.T(key + ".desc")));
        Job = Jobs.First(j => j.Kind == kind);
    }

    public string? ResolvedCore() => CoreProcess.Locate(CorePath);
    /// <summary>The core comes with the app, so its path is only worth asking for when it is missing or set to another file.</summary>
    public bool ShowCorePath => CoreProcess.Locate(null) is not { } own || CorePath.Length > 0 && !string.Equals(CorePath, own, StringComparison.OrdinalIgnoreCase);
    public bool ResolvedCoreFound => ResolvedCore() is not null;

    // ---- startup -----------------------------------------------------------------------------------------------------
    /// <summary>Finds the core, lists the games and loads the defaults of the selected one.</summary>
    public async Task InitializeAsync()
    {
        string? exe = ResolvedCore();
        CoreStatus = exe is null ? Loc.T("core.missing") : Loc.T("core.found", exe);
        IReadOnlyList<GameItem> games = [];
        if (exe is not null && await GameList.RunAsync(exe, "games", "--json") is { } text) games = GameList.ParseGames(text);
        Games.Clear();
        foreach (var g in games.Count > 0 ? games : GameList.Known) Games.Add(g);
        Game = Games.FirstOrDefault(g => g.Id == _app.LastGame) ?? Games[0];
        OnPropertyChanged(nameof(CanStart));
    }

    partial void OnGameChanged(GameItem? value) { if (value is not null) { _app.LastGame = value.Id; _store.Save(_app); _ = LoadDefaultsAsync(value.Id); } OnPropertyChanged(nameof(CanStart)); }

    private int _defaultsSeq; private readonly object _defaultsLock = new();

    public async Task LoadDefaultsAsync(string game)
    {
        int seq = Interlocked.Increment(ref _defaultsSeq);   // only the newest request may apply its result
        GameDefaults? d = null;
        if (ResolvedCore() is { } exe && await GameList.RunAsync(exe, "defaults", "--game", game, "--json") is { } text) d = GameList.ParseDefaults(text);
        lock (_defaultsLock) if (seq == _defaultsSeq && Game?.Id == game) Settings.Load(game, d);
    }

    partial void OnCorePathChanged(string value) { _app.CorePath = value.Length == 0 ? null : value; _store.Save(_app); CoreStatus = ResolvedCore() is { } e ? Loc.T("core.found", e) : Loc.T("core.missing"); OnPropertyChanged(nameof(CanStart)); OnPropertyChanged(nameof(ResolvedCoreFound)); OnPropertyChanged(nameof(ShowCorePath)); }
    partial void OnLanguageChanged(int value) { Loc.Instance.Language = Loc.Languages[Math.Clamp(value, 0, Loc.Languages.Length - 1)]; _app.Language = Loc.Instance.Language; _store.Save(_app); }
    partial void OnQuickChanged(bool value) { _app.Quick = value; _store.Save(_app); }
    partial void OnBspPathChanged(string value) { UpdateDefaultOutput(); OnPropertyChanged(nameof(CanStart)); }
    partial void OnNavPathChanged(string value) { UpdateDefaultOutput(); OnPropertyChanged(nameof(CanStart)); }
    partial void OnIsRunningChanged(bool value) => OnPropertyChanged(nameof(CanStart));
    partial void OnOutputPathChanged(string value) { if (!_setOutput) _outputEdited = true; OnPropertyChanged(nameof(CanStart)); }
    partial void OnSelectedRecentChanged(string? value) { if (value is not null) SetInput(value); }
    partial void OnJobChanged(JobItem? value)
    {
        OnPropertyChanged(nameof(NeedsBsp)); OnPropertyChanged(nameof(NeedsNav)); OnPropertyChanged(nameof(Generates)); OnPropertyChanged(nameof(WritesOutput)); OnPropertyChanged(nameof(CanStart)); UpdateDefaultOutput();
    }

    /// <summary>The output beside the map name, or beside the NAV for an existing one. Never replaces what the user typed.</summary>
    public string DefaultOutput()
    {
        if (Job?.Kind == JobKind.OptimiseNav && NavPath.Length > 0)
            return Path.Combine(Path.GetDirectoryName(NavPath) ?? "", Path.GetFileNameWithoutExtension(NavPath) + ".optimized.nav");
        if (BspPath.Length == 0) return "";
        return Path.Combine(Path.GetDirectoryName(BspPath) ?? "", Path.GetFileNameWithoutExtension(BspPath) + ".nav");
    }

    /// <summary>Picking the map itself as the output is an easy mistake: map.bsp becomes map.nav, any other name gets .nav added.</summary>
    public static string WithNavEnding(string path) =>
        path.Length == 0 || path.EndsWith(".nav", StringComparison.OrdinalIgnoreCase) ? path
        : path.EndsWith(".bsp", StringComparison.OrdinalIgnoreCase) ? Path.ChangeExtension(path, ".nav") : path + ".nav";

    private void UpdateDefaultOutput()
    {
        if (_outputEdited && OutputPath.Length > 0) return;
        _setOutput = true; OutputPath = DefaultOutput(); _setOutput = false; _outputEdited = false;
    }

    /// <summary>Drop or recent list: a .bsp is the map, a .nav the mesh (and switches to a NAV job when a generate job is chosen).</summary>
    public void SetInput(string path)
    {
        if (path.EndsWith(".nav", StringComparison.OrdinalIgnoreCase))
        {
            NavPath = path;
            if (!NeedsNav) Job = Jobs.First(j => j.Kind == JobKind.AnalyseNav);
        }
        else BspPath = path;
        _app.RecentFiles.Remove(path); _app.RecentFiles.Insert(0, path); if (_app.RecentFiles.Count > 10) _app.RecentFiles.RemoveRange(10, _app.RecentFiles.Count - 10);
        Recent.Clear(); foreach (string r in _app.RecentFiles) Recent.Add(r);
        _store.Save(_app);
    }

    // ---- running -----------------------------------------------------------------------------------------------------
    [RelayCommand]
    private async Task StartAsync() => await StartAsync(false);

    public async Task StartAsync(bool replaceConfirmed)
    {
        if (!CanStart) return;
        OutputPath = WithNavEnding(OutputPath.Trim());
        if (Job!.Kind is JobKind.Generate or JobKind.GenerateAnalyse && File.Exists(OutputPath) && !replaceConfirmed)
        {
            _pending = () => StartAsync(true); OverwritePrompt = true; return;
        }
        await ExecuteAsync(replaceConfirmed);
    }

    [RelayCommand]
    private async Task ConfirmOverwriteAsync()
    {
        OverwritePrompt = false; var p = _pending; _pending = null;
        if (p is not null) await p();
    }

    [RelayCommand] private void DeclineOverwrite() { OverwritePrompt = false; _pending = null; }

    [RelayCommand] private void Cancel() { _cts?.Cancel(); Run.State = Loc.T("state.cancelling"); }

    private string Game_ => Game?.Id ?? "";

    private async Task ExecuteAsync(bool force)
    {
        string exe = ResolvedCore()!; var core = new CoreProcess(exe, _killAfter);
        Directory.CreateDirectory(_temp);
        IsRunning = true; Message = ""; CanApply = false; _plan = null; ApplyState = "";
        _cts = new CancellationTokenSource();
        Run.Begin(Loc.T("state.running")); SelectedTab = (int)Tab.Progress;
        Report.Clear(); Viewer.Clear(); Viewer.SetReport(null);
        string report = Path.Combine(_temp, "report.json"), dry = Path.Combine(_temp, "dry.json"), view = Path.Combine(_temp, "view.nmview");
        var sets = Settings.Sets(); int threads = Settings.Threads;
        try
        {
            switch (Job!.Kind)
            {
                case JobKind.Generate:
                    await Step(core, "generate", CoreArgs.Generate(BspPath, Game_, OutputPath, false, force, sets, threads, null, Quick));
                    await Show(core, BspPath, [OutputPath], view, null);
                    break;
                case JobKind.GenerateAnalyse:
                    await Step(core, "generate", CoreArgs.Generate(BspPath, Game_, OutputPath, true, force, sets, threads, report, Quick));
                    await Show(core, BspPath, [OutputPath], view, report);
                    break;
                case JobKind.GenerateAnalyseOptimise:
                {
                    // Generated to a temporary file so that the optimiser can be reviewed before anything is written.
                    string gen = Path.Combine(_temp, "generated.nav");
                    await Step(core, "generate", CoreArgs.Generate(BspPath, Game_, gen, true, true, sets, threads, report, Quick));
                    await DryRun(core, gen, BspPath, dry, report, view, OutputPath, gen);
                    break;
                }
                case JobKind.AnalyseNav:
                    await Step(core, "analyze", CoreArgs.Analyze(NavPath, BspPath.Length > 0 ? BspPath : null, Game_, sets, threads, report));
                    if (BspPath.Length > 0) await Show(core, BspPath, [NavPath], view, report); else LoadReportOnly(report);
                    break;
                case JobKind.OptimiseNav:
                    await DryRun(core, NavPath, BspPath, dry, null, view, OutputPath, null);
                    break;
            }
            Run.End(Loc.T("state.done"));
        }
        catch (StepFailed) { }
        finally { IsRunning = false; _cts?.Dispose(); _cts = null; }
    }

    private async Task DryRun(CoreProcess core, string nav, string bsp, string dryReport, string? analysisReport, string view, string output, string? generated)
    {
        await Step(core, "optimize (dry run)", CoreArgs.Optimize(nav, bsp, null, false, Game_, Settings.Sets(), Settings.OptimiserSkips(), Settings.Threads, dryReport));
        Report? analysis = analysisReport is not null && File.Exists(analysisReport) ? TryReadReport(analysisReport) : null;
        var dryRep = TryReadReport(dryReport);
        var merged = analysis is null ? dryRep : dryRep is null ? analysis : analysis with { Changes = dryRep.Changes };
        if (merged is not null) { Report.Load(merged); Viewer.SetReport(merged); }
        await Show(core, bsp, [nav], view, null, keepReport: true);
        _plan = new ApplyPlan(nav, bsp, output, generated); CanApply = Report.HasChanges;
        ApplyState = Report.HasChanges ? Loc.T("optimiser.review") : Loc.T("optimiser.nochanges");
        SelectedTab = (int)Tab.Optimiser;
    }

    /// <summary>Writes the optimised file, then shows both meshes so that they can be compared.</summary>
    [RelayCommand]
    private async Task ApplyAsync()
    {
        if (_plan is null || IsRunning) return;
        if (File.Exists(_plan.Output) && !_applyReplace) { _pending = () => { _applyReplace = true; return ApplyAsync(); }; OverwritePrompt = true; return; }
        bool force = _applyReplace; _applyReplace = false;
        var plan = _plan; string exe = ResolvedCore()!; var core = new CoreProcess(exe, _killAfter);
        IsRunning = true; _cts = new CancellationTokenSource(); Run.Begin(Loc.T("state.running"));
        try
        {
            await Step(core, "optimize", CoreArgs.Optimize(plan.Nav, plan.Bsp, plan.Output, force, Game_, Settings.Sets(), Settings.OptimiserSkips(), Settings.Threads, null));
            await Show(core, plan.Bsp, [plan.Nav, plan.Output], Path.Combine(_temp, "view.nmview"), null, keepReport: true);
            ApplyState = Loc.T("optimiser.written", plan.Output); CanApply = false;
            Run.End(Loc.T("state.done"));
        }
        catch (StepFailed) { }
        finally { IsRunning = false; _cts?.Dispose(); _cts = null; }
    }

    private bool _applyReplace;

    private Report? TryReadReport(string path)
    {
        try { return ReportReader.Read(path); }
        catch (ReportFormatException ex) { Run.Fail(Loc.T("error.report", ex.Message)); return null; }
    }

    private void LoadReportOnly(string path)
    {
        if (TryReadReport(path) is { } r) { Report.Load(r); Viewer.SetReport(r); SelectedTab = (int)Tab.Report; }
    }

    /// <summary>Runs one core command and stops the job (throws) unless it ended ok.</summary>
    private async Task Step(CoreProcess core, string name, List<string> args)
    {
        Run.Step = name;
        var r = await core.RunAsync(args, Run.Post, _cts!.Token);
        Run.Pump();
        if (r.Summary is { } s) { Report.SetSummary(s); }
        if (r.Status == RunStatus.Ok) return;
        string state = r.Status switch { RunStatus.Cancelled => Loc.T("state.cancelled"), RunStatus.Crashed => Loc.T("state.crashed"), _ => Loc.T("state.failed") };
        Run.End(state);
        if (r.Status != RunStatus.Cancelled || r.Killed) Run.Fail(r.Error ?? state, r.Status == RunStatus.Crashed ? r.LastLines : null);
        Message = state;
        throw new StepFailed();
    }

    /// <summary>`view` writes the .nmview that the map shows; the report (when given) is read for the issues.</summary>
    private async Task Show(CoreProcess core, string bsp, IEnumerable<string> navs, string view, string? reportFile, bool keepReport = false)
    {
        if (reportFile is not null && TryReadReport(reportFile) is { } r) { Report.Load(r); Viewer.SetReport(r); }
        if (!File.Exists(bsp)) return;
        Run.Step = "view";
        var res = await core.RunAsync(CoreArgs.View(bsp, navs, view), Run.Post, _cts!.Token);
        Run.Pump();
        if (res.Status != RunStatus.Ok) { Run.Fail(Loc.T("error.view", res.Error ?? res.Status.ToString()), res.LastLines); return; }
        await Viewer.LoadAsync(view);
        if (!keepReport || SelectedTab == (int)Tab.Progress) SelectedTab = Report.HasReport ? (int)Tab.Report : (int)Tab.Map;
    }

    public void Shutdown() { _cts?.Cancel(); try { if (Directory.Exists(_temp)) Directory.Delete(_temp, true); } catch (IOException) { } catch (UnauthorizedAccessException) { } }
}
