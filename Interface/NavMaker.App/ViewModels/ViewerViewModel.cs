using System.Collections.ObjectModel;
using System.Text;
using CommunityToolkit.Mvvm.ComponentModel;
using NavMaker.App.Services;
using NavMaker.App.Viewer;

namespace NavMaker.App.ViewModels;

public sealed partial class LayerToggle(Layer layer, string key, ViewerViewModel owner) : ObservableObject
{
    public Layer Layer { get; } = layer;
    public string Label => Loc.T("layer." + key);
    [ObservableProperty] private bool _isOn = (Layer.Default & layer) != 0;
    partial void OnIsOnChanged(bool value) => owner.SetLayer(Layer, value);
}

/// <summary>State of the map viewer. Loading and scene building run on pool threads; the controls only draw finished buffers.</summary>
public sealed partial class ViewerViewModel : ObservableObject
{
    private CancellationTokenSource _cts = new();
    private readonly object _gate = new();
    public ViewData? Data { get; private set; }
    public Report? Report { get; private set; }
    public World3D? World { get; private set; }
    public AreaScene? Scene { get; private set; }
    public Raster? Raster { get; private set; }
    public ViewOptions Options { get; } = new();
    public ObservableCollection<LayerToggle> Layers { get; } = new();
    public string[] ColorNames => [Loc.T("color.attribute"), Loc.T("color.component"), Loc.T("color.severity")];
    public string[] CompareNames => [Loc.T("compare.geometry"), Loc.T("compare.first"), Loc.T("compare.second"), Loc.T("compare.diff")];

    public event Action? SceneChanged, FitRequested, DataChanged, MapRequested;
    public event Action<Vec3, float>? FocusRequested;

    [ObservableProperty] private bool _is3D;
    [ObservableProperty] private bool _flyMode;
    [ObservableProperty] private int _colorIndex;
    [ObservableProperty] private int _compareIndex = 1;
    [ObservableProperty] private double _slice = 1;
    [ObservableProperty] private string _sliceText = "";
    [ObservableProperty] private string _cursor = "";
    [ObservableProperty] private string _glStatus = "";
    [ObservableProperty] private string _loadState = "";
    [ObservableProperty] private bool _hasData;
    [ObservableProperty] private bool _hasMeshes;
    [ObservableProperty] private bool _canCompare;
    [ObservableProperty] private NavArea? _selectedArea;
    [ObservableProperty] private string _selectionText = "";
    [ObservableProperty] private IReadOnlyList<LegendItem> _legend = [];

    public ViewerViewModel()
    {
        foreach (var (l, k) in new[] { (Layer.Geometry, "geometry"), (Layer.Walkable, "walkable"), (Layer.Obstacles, "obstacles"), (Layer.Props, "props"), (Layer.Areas, "areas"),
                     (Layer.Connections, "connections"), (Layer.Ladders, "ladders"), (Layer.Invalid, "invalid"), (Layer.Uncovered, "uncovered"), (Layer.Narrow, "narrow"),
                     (Layer.Proposed, "proposed"), (Layer.Spawns, "spawns") })
            Layers.Add(new LayerToggle(l, k, this));
        Options.Layers = Layer.Default;
        Options.Compare = Compare.First;
        SelectionText = Loc.T("viewer.nothingselected");
    }

    public void SetLayer(Layer l, bool on)
    {
        Options.Layers = on ? Options.Layers | l : Options.Layers & ~l;
        _ = RefreshAsync(raster: (l & (Layer.Geometry | Layer.Walkable | Layer.Obstacles | Layer.Props)) != 0);
    }

    partial void OnColorIndexChanged(int value) { Options.Color = (ColorMode)Math.Clamp(value, 0, 2); _ = RefreshAsync(raster: false); }
    partial void OnCompareIndexChanged(int value) { Options.Compare = (Compare)Math.Clamp(value, 0, 3); _ = RefreshAsync(raster: false); }
    partial void OnIs3DChanged(bool value) { if (value) _ = RefreshAsync(raster: false); }

    partial void OnSliceChanged(double value)
    {
        if (Data is null) return;
        Options.SliceZ = value >= 0.999 ? float.PositiveInfinity : Data.Mins.Z + (float)value * (Data.Maxs.Z - Data.Mins.Z);
        SliceText = float.IsPositiveInfinity(Options.SliceZ) ? Loc.T("viewer.slice.off") : $"z <= {Options.SliceZ:0}";
        _ = RefreshAsync(raster: true);
    }

    /// <summary>Reads the file in the background. A damaged file sets LoadState and keeps the previous map.</summary>
    public async Task LoadAsync(string path)
    {
        LoadState = Loc.T("viewer.loading");
        try
        {
            var d = await Task.Run(() => NmViewReader.Read(path));
            Data = d; World = null; HasData = true; HasMeshes = d.Meshes.Count > 0; CanCompare = d.Meshes.Count > 1;
            CompareIndex = d.Meshes.Count > 1 ? 3 : 1;
            if (d.Meshes.Count == 0) CompareIndex = 0;
            Select(null);
            Slice = 1; OnSliceChanged(1);
            DataChanged?.Invoke();
            await RefreshAsync(raster: true);
            LoadState = Loc.T("viewer.loaded", d.TriCount, d.Meshes.Sum(m => m.Areas.Length));
        }
        catch (Exception ex) when (ex is ViewFormatException or IOException or UnauthorizedAccessException)
        {
            LoadState = Loc.T("viewer.loadfailed", ex.Message);
        }
    }

    public void SetReport(Report? r) { Report = r; _ = RefreshAsync(raster: false); }

    public void Clear() { Data = null; World = null; Scene = null; Raster = null; HasData = false; HasMeshes = false; CanCompare = false; LoadState = ""; SelectedArea = null; SceneChanged?.Invoke(); }

    /// <summary>Rebuilds the buffers the controls draw. Later calls cancel earlier ones; the awaited task ends with the newest build.</summary>
    public async Task RefreshAsync(bool raster)
    {
        var d = Data; if (d is null) return;
        CancellationToken ct; lock (_gate) { _cts.Cancel(); _cts = new CancellationTokenSource(); ct = _cts.Token; }
        var opts = new ViewOptions { Layers = Options.Layers, Color = Options.Color, Compare = Options.Compare, SliceZ = Options.SliceZ };
        var rep = Report; bool want3D = Is3D && World is null;
        try
        {
            var tasks = new List<Task>();
            AreaScene? scene = null; Raster? ras = null; World3D? world = null;
            tasks.Add(Task.Run(() => scene = SceneBuilder.Build(d, rep, opts, ct), ct));
            if (raster || Raster is null) tasks.Add(Task.Run(() => ras = TopDownRaster.Render(d, opts.Layers, opts.SliceZ, 2048, ct), ct));
            if (want3D) tasks.Add(Task.Run(() => world = World3D.Build(d, ct), ct));
            await Task.WhenAll(tasks);
            ct.ThrowIfCancellationRequested();
            Scene = scene; if (ras is not null) Raster = ras; if (world is not null) World = world;
            Legend = scene!.Legend.Select(l => new LegendItem(new Avalonia.Media.SolidColorBrush(Avalonia.Media.Color.FromUInt32(l.color)), Loc.Has("legend." + l.label) ? Loc.T("legend." + l.label) : l.label)).ToList();
            SceneChanged?.Invoke();
        }
        catch (OperationCanceledException) { }
    }

    public void RequestFit() => FitRequested?.Invoke();
    public void RequestMap() => MapRequested?.Invoke();

    // ---- selection ---------------------------------------------------------------------------------------------------
    /// <summary>2D pick: the shown area under the point, highest first.</summary>
    public void SelectAt(double x, double y)
    {
        NavArea? hit = null; float bestZ = float.MinValue;
        if (Scene is null || !Options.Layers.HasFlag(Layer.Areas)) { Select(null); return; }
        foreach (var da in Scene.Areas)
        {
            var c = da.Area.Corners;
            if (x < Math.Min(Math.Min(c[0], c[3]), Math.Min(c[6], c[9])) || x > Math.Max(Math.Max(c[0], c[3]), Math.Max(c[6], c[9]))) continue;
            if (!InQuad(c, x, y)) continue;
            if (da.Area.CenterZ > bestZ) { bestZ = da.Area.CenterZ; hit = da.Area; }
        }
        Select(hit);
    }

    private static bool InQuad(float[] c, double x, double y)
    {
        bool inside = false;
        for (int i = 0, j = 3; i < 4; j = i++)
        {
            double xi = c[i * 3], yi = c[i * 3 + 1], xj = c[j * 3], yj = c[j * 3 + 1];
            if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) inside = !inside;
        }
        return inside;
    }

    public void Select(NavArea? a)
    {
        SelectedArea = a;
        SelectionText = a is null ? Loc.T("viewer.nothingselected") : Describe(a);
        SceneChanged?.Invoke();
    }

    private string Describe(NavArea a)
    {
        var sb = new StringBuilder();
        sb.AppendLine(Loc.T("sel.id", a.Id));
        sb.AppendLine(Loc.T("sel.size", a.SizeX.ToString("0"), a.SizeY.ToString("0")));
        sb.AppendLine(Loc.T("sel.height", a.MinZ.ToString("0"), a.MaxZ.ToString("0")));
        string attrs = string.Join(", ", Decode.Attributes(a.Attributes));
        sb.AppendLine(Loc.T("sel.attributes", attrs.Length == 0 ? Loc.T("sel.none") : attrs));
        sb.AppendLine(Loc.T("sel.component", a.Component));
        sb.AppendLine(Loc.T("sel.connections", a.Links.Length));
        foreach (var l in a.Links.Take(12)) sb.AppendLine($"   {Decode.Dir(l.Dir)} to {l.To}{(l.TwoWay ? "" : " (one way)")}");
        if (a.Links.Length > 12) sb.AppendLine("   ...");
        if (Report is { } r)
        {
            var mine = r.Issues.Where(i => i.Area == a.Id || i.Other == a.Id).ToList();
            sb.AppendLine(Loc.T("sel.issues", mine.Count));
            foreach (var i in mine.Take(8)) sb.AppendLine($"   {Loc.T("sev." + i.Severity.ToString().ToLowerInvariant())}: {i.Kind} - {ReportViewModel.Explain(i.Kind)}");
            foreach (var c in r.Changes.Where(c => c.Area == a.Id || c.Other == a.Id).Take(4)) sb.AppendLine(Loc.T("sel.proposed", c.Kind, c.Area, c.Other));
        }
        return sb.ToString().TrimEnd();
    }

    /// <summary>Selects the area of an issue, flies the camera to it and asks the window to show the map.</summary>
    public void FocusIssue(Issue i)
    {
        NavArea? a = null;
        foreach (var m in Data?.Meshes ?? []) if (m.IndexById.TryGetValue(i.Area, out int ix)) { a = m.Areas[ix]; break; }
        var p = i.Pos != default ? i.Pos : a is null ? default : new Vec3(a.CenterX, a.CenterY, a.CenterZ);
        if (a is not null) Select(a);
        if (Data is not null) FocusRequested?.Invoke(p, Math.Max(200, (a?.SizeX ?? 100) * 2));
        MapRequested?.Invoke();
    }
}

public sealed record LegendItem(Avalonia.Media.IBrush Brush, string Label);
