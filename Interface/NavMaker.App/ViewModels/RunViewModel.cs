using System.Collections.ObjectModel;
using System.Collections.Concurrent;
using System.Globalization;
using Avalonia.Threading;
using CommunityToolkit.Mvvm.ComponentModel;
using NavMaker.App.Services;

namespace NavMaker.App.ViewModels;

public sealed record LogLine(int Level, string Level_, string Text, double At)
{
    public string Display => $"{At,7:0.0}s  {Level_,-5} {Text}";
}

/// <summary>Progress and log of the running core. Messages arrive on pool threads and are shown at most ten times a second.</summary>
public sealed partial class RunViewModel : ObservableObject
{
    public const int LogCap = 5000;
    private readonly ConcurrentQueue<CoreMessage> _queue = new();
    private readonly List<LogLine> _all = new();
    private readonly DispatcherTimer? _timer;
    private double _clock;

    [ObservableProperty] private string _step = "";
    [ObservableProperty] private string _stage = "";
    [ObservableProperty] private double _overall;
    [ObservableProperty] private long _areas;
    [ObservableProperty] private long _connections;
    [ObservableProperty] private string _elapsed = "0.0 s";
    [ObservableProperty] private string _memory = "-";
    [ObservableProperty] private string _threads = "-";
    [ObservableProperty] private int _warnings;
    [ObservableProperty] private int _errors;
    [ObservableProperty] private string _state = "";
    [ObservableProperty] private string _errorText = "";
    [ObservableProperty] private bool _hasError;
    [ObservableProperty] private int _minLevel;
    [ObservableProperty] private string _filter = "";
    [ObservableProperty] private SummaryData? _summary;

    public ObservableCollection<LogLine> Visible { get; } = new();
    public string[] Levels { get; } = ["debug", "info", "warn", "error"];

    public RunViewModel(bool useTimer = true)
    {
        if (useTimer && Avalonia.Application.Current is not null)
        {
            _timer = new DispatcherTimer(TimeSpan.FromMilliseconds(100), DispatcherPriority.Background, (_, _) => Pump());
        }
    }

    public void Begin(string state)
    {
        while (_queue.TryDequeue(out _)) { }
        _all.Clear(); Visible.Clear(); Warnings = Errors = 0; Overall = 0; Stage = ""; ErrorText = ""; HasError = false; Summary = null;
        Areas = Connections = 0; Elapsed = "0.0 s"; State = state; _timer?.Start();
    }

    public void End(string state) { _timer?.Stop(); Pump(); State = state; }

    public void Fail(string text, IEnumerable<string>? lastLines = null)
    {
        ErrorText = lastLines is null ? text : text + "\n" + string.Join("\n", lastLines);
        HasError = true;
    }

    /// <summary>Safe from any thread.</summary>
    public void Post(CoreMessage m) => _queue.Enqueue(m);

    /// <summary>Takes everything queued; only the newest progress line is kept.</summary>
    public void Pump()
    {
        ProgressMsg? last = null; var fresh = new List<LogLine>();
        while (_queue.TryDequeue(out var m))
        {
            switch (m)
            {
                case ProgressMsg p: last = p; break;
                case StartMsg s: Threads = s.Threads.ToString(CultureInfo.InvariantCulture); fresh.Add(Line(1, $"core {s.Version}: {s.Command}")); break;
                case LogMsg l: fresh.Add(Line(l.Level switch { "debug" => 0, "warn" => 2, "error" => 3, _ => 1 }, l.Text)); break;
                case StageMsg g: fresh.Add(Line(1, $"stage {g.Stage} done in {g.Seconds:0.00} s")); break;
                case SummaryMsg s: Summary = s.Data; break;
                case EndMsg e: if (e.Error is not null) fresh.Add(Line(3, e.Error)); break;
            }
        }
        if (last is not null) Apply(last);
        foreach (var l in fresh) AddLine(l);
    }

    private LogLine Line(int level, string text) => new(level, Levels[level], text, _clock);

    private void Apply(ProgressMsg p)
    {
        _clock = p.Elapsed;
        Stage = p.Stage; Areas = p.Areas; Connections = p.Connections; Elapsed = $"{p.Elapsed:0.0} s"; Memory = FormatBytes(p.Memory);
        int i = Array.IndexOf(Contract.Stages, p.Stage);
        if (i >= 0)
        {
            double frac = p.Total > 0 ? Math.Clamp(p.Done / p.Total, 0, 1) : 0;
            Overall = Math.Max(Overall, (i + frac) / Contract.Stages.Length * 100);   // an estimate: stages count equally
        }
    }

    private void AddLine(LogLine l)
    {
        if (l.Level == 2) Warnings++; else if (l.Level == 3) Errors++;
        _all.Add(l);
        if (_all.Count > LogCap) { var gone = _all[0]; _all.RemoveAt(0); if (Visible.Count > 0 && ReferenceEquals(Visible[0], gone)) Visible.RemoveAt(0); }
        if (Matches(l)) Visible.Add(l);
    }

    private bool Matches(LogLine l) => l.Level >= MinLevel && (Filter.Length == 0 || l.Text.Contains(Filter, StringComparison.OrdinalIgnoreCase));

    partial void OnMinLevelChanged(int value) => Refilter();
    partial void OnFilterChanged(string value) => Refilter();

    private void Refilter()
    {
        Visible.Clear();
        foreach (var l in _all) if (Matches(l)) Visible.Add(l);
    }

    public string LogText() => string.Join(Environment.NewLine, Visible.Select(l => l.Display));

    public static string FormatBytes(long b) => b >= 1L << 30 ? $"{b / (double)(1L << 30):0.0} GB" : b >= 1L << 20 ? $"{b / (double)(1L << 20):0} MB" : $"{b / 1024.0:0} KB";
}
