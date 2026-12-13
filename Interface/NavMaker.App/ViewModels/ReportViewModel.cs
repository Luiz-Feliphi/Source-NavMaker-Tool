using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using NavMaker.App.Services;
using NavMaker.App.Viewer;

namespace NavMaker.App.ViewModels;

public sealed record Indicator(string Name, string Value, string Hint);

/// <summary>A row of the issues list: a group header or one issue.</summary>
public sealed record IssueRow(bool IsHeader, string Title, string Detail, Issue? Issue, string Severity)
{
    public bool IsIssue => !IsHeader;
    public override string ToString() => IsHeader ? $"{Title}. {Detail}" : $"{Title} {Detail}";
}

public sealed record ChangeRow(string Kind, string Text, Change Change)
{
    public override string ToString() => $"{Kind} {Text}";
}

public sealed partial class ReportViewModel : ObservableObject
{
    private Report? _report;
    private readonly ViewerViewModel _viewer;
    public ObservableCollection<Indicator> Indicators { get; } = new();
    public ObservableCollection<IssueRow> Rows { get; } = new();
    public ObservableCollection<ChangeRow> Changes { get; } = new();
    public ObservableCollection<string> ChangeSummary { get; } = new();

    public string[] SeverityFilters { get; private set; } = [];
    public ObservableCollection<string> KindFilters { get; } = new();
    [ObservableProperty] private int _severityFilter;      // 0 all, then critical..info
    [ObservableProperty] private int _kindFilter;          // 0 all
    [ObservableProperty] private IssueRow? _selected;
    [ObservableProperty] private bool _hasReport;
    [ObservableProperty] private string _issueCount = "";
    [ObservableProperty] private bool _hasChanges;
    [ObservableProperty] private string _changesTitle = "";

    public ReportViewModel(ViewerViewModel viewer) { _viewer = viewer; Rebuild(); }

    public static string Explain(string kind) => Loc.Has("issue." + kind) ? Loc.T("issue." + kind) : Loc.T("issue.unknown");
    public static string ExplainChange(string kind) => Loc.Has("change." + kind) ? Loc.T("change." + kind) : Loc.T("change.unknown");

    public void Clear() { _report = null; HasReport = false; Rows.Clear(); Indicators.Clear(); Changes.Clear(); ChangeSummary.Clear(); HasChanges = false; IssueCount = ""; ChangesTitle = ""; }

    public void SetSummary(SummaryData s) { if (_report is null) Fill(s, null); }

    public void Load(Report r)
    {
        _report = r; HasReport = true;
        KindFilters.Clear(); KindFilters.Add(Loc.T("filter.allkinds"));
        foreach (string k in r.Issues.Select(i => i.Kind).Distinct().Order()) KindFilters.Add(k);
        KindFilter = 0; SeverityFilter = 0;
        Fill(r.Summary, r);
        Rebuild();
        SetChanges(r.Changes);
    }

    /// <summary>Changes from a dry run, or the ones an applied run reports.</summary>
    public void SetChanges(IReadOnlyList<Change> changes)
    {
        Changes.Clear(); ChangeSummary.Clear();
        foreach (var c in changes) Changes.Add(new ChangeRow(c.Kind, Describe(c), c));
        foreach (var g in changes.GroupBy(c => c.Kind).OrderByDescending(g => g.Count())) ChangeSummary.Add($"{g.Count()} x {g.Key}: {ExplainChange(g.Key)}");
        HasChanges = changes.Count > 0; ChangesTitle = Loc.T("optimiser.count", changes.Count);
    }

    private static string Describe(Change c) => c.Kind switch
    {
        "merge" => Loc.T("change.row.merge", c.Other, c.Area),
        "remove-duplicate" => Loc.T("change.row.dup", c.Area, c.Other),
        "add-link" or "remove-link" => Loc.T("change.row.link", c.Area, c.Other, Decode.Dir(c.Dir)),
        _ => Loc.T("change.row.area", c.Area),
    };

    private void Fill(SummaryData s, Report? r)
    {
        Indicators.Clear();
        void Add(string key, string value) => Indicators.Add(new Indicator(Loc.T("ind." + key), value, Loc.T("ind." + key + ".hint")));
        Add("areas", s.Areas.ToString("N0")); Add("connections", s.Connections.ToString("N0")); Add("ladders", s.Ladders.ToString("N0"));
        Add("components", s.Components.ToString("N0")); Add("largest", s.LargestComponent.ToString("N0"));
        Add("coverage", s.Coverage is { } c ? $"{c * 100:0.0} %" : Loc.T("ind.na"));
        Add("walkable", s.WalkableArea > 0 ? $"{s.WalkableArea:N0}" : Loc.T("ind.na")); Add("covered", s.WalkableArea > 0 ? $"{s.CoveredArea:N0}" : Loc.T("ind.na"));
        Add("props", s.PropsMissing.ToString("N0"));
        foreach (var sev in new[] { "critical", "high", "medium", "low", "info" })
            Indicators.Add(new Indicator(Loc.T("sev." + sev), s.IssuesBySeverity.TryGetValue(sev, out long n) ? n.ToString("N0") : "0", Loc.T("ind.issues.hint")));
        if (r is not null) { Add("seconds", $"{r.Seconds:0.0} s"); }
    }

    partial void OnSeverityFilterChanged(int value) => Rebuild();
    partial void OnKindFilterChanged(int value) => Rebuild();
    partial void OnSelectedChanged(IssueRow? value) { if (value?.Issue is { } i) _viewer.FocusIssue(i); }

    private void Rebuild()
    {
        SeverityFilters = [Loc.T("filter.allsev"), .. new[] { "critical", "high", "medium", "low", "info" }.Select(s => Loc.T("sev." + s))];
        OnPropertyChanged(nameof(SeverityFilters));
        Rows.Clear();
        if (_report is null) return;
        Severity? sev = SeverityFilter == 0 ? null : (Severity)(5 - SeverityFilter);
        string? kind = KindFilter <= 0 || KindFilter >= KindFilters.Count ? null : KindFilters[KindFilter];
        var q = _report.Issues.Where(i => (sev is null || i.Severity == sev) && (kind is null || i.Kind == kind)).ToList();
        IssueCount = Loc.T("issues.count", q.Count, _report.Issues.Count);
        // Many thousands of rows are fine for a virtualised list; the cap keeps the first paint instant.
        int shown = 0;
        foreach (var g in q.GroupBy(i => i.Kind).OrderByDescending(g => g.Max(i => i.Severity)).ThenByDescending(g => g.Count()))
        {
            Rows.Add(new IssueRow(true, $"{g.Key}  ({g.Count()})", Explain(g.Key), null, ""));
            foreach (var i in g.OrderByDescending(i => i.Severity).ThenBy(i => i.Area))
            {
                if (shown++ >= 20000) return;
                string d = i.Other != 0 ? Loc.T("issue.row.two", i.Area, i.Other) : Loc.T("issue.row.one", i.Area);
                if (i.Value != 0) d += $"   {i.Value:0.##}";
                if (i.Link is { Length: > 0 } and not "ok") d += $"   ({i.Link})";
                Rows.Add(new IssueRow(false, Loc.T("sev." + i.Severity.ToString().ToLowerInvariant()).ToUpperInvariant(), d, i, i.Severity.ToString().ToLowerInvariant()));
            }
        }
    }
}
