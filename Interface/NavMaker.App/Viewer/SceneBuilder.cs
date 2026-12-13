using System.Runtime.InteropServices;
using NavMaker.App.Services;

namespace NavMaker.App.Viewer;

[StructLayout(LayoutKind.Sequential)]
public struct Vertex(float x, float y, float z, uint abgr)
{
    public float X = x, Y = y, Z = z;
    /// <summary>Packed so that the bytes are R, G, B, A in memory (what GL_UNSIGNED_BYTE x4 reads).</summary>
    public uint C = abgr;
}

public sealed record DrawArea(NavArea Area, int Mesh, uint Color, DiffStatus Status, Severity? Worst);

public sealed record Batch(uint Color, float[] Xy);

public sealed class ViewOptions
{
    public Layer Layers = Layer.Default;
    public ColorMode Color;
    public Compare Compare = Compare.First;
    public float SliceZ = float.PositiveInfinity;
}

/// <summary>Everything the map controls draw besides the world triangles. Built off the UI thread, then only read.</summary>
public sealed class AreaScene
{
    public DrawArea[] Areas = [];
    public Batch[] Fill2D = [], Lines2D = [], Outline2D = [];
    public Vertex[] Tris = [], Lines = [], Points = [];
    public (float x, float y, float z, uint color, Shape shape)[] Markers = [];
    /// <summary>For the legend: what each colour means in the current mode.</summary>
    public List<(uint color, string label)> Legend = new();
}

public static class SceneBuilder
{
    private static readonly HashSet<string> InvalidKinds = ["isolated", "no-exit", "no-entry", "component", "in-solid", "off-ground", "partly-off-ground", "overlap", "bad-link"];
    private static readonly HashSet<string> NarrowKinds = ["narrow", "low-ceiling", "steep", "bottleneck"];
    private const int MaxMarkers = 6000;

    /// <summary>Converts 0xAARRGGBB to the byte order R,G,B,A (little endian uint 0xAABBGGRR).</summary>
    public static uint Abgr(uint argb) => argb & 0xFF00FF00 | (argb & 0xFF) << 16 | (argb >> 16 & 0xFF);

    public static AreaScene Build(ViewData d, Report? report, ViewOptions o, CancellationToken ct = default)
    {
        var sc = new AreaScene();
        var chosen = new List<(NavMesh mesh, int index, DiffStatus[]? status)>();
        var removedFrom = (NavMesh?)null; List<int>? removed = null;
        if (o.Compare != Compare.Geometry && d.Meshes.Count > 0)
        {
            int i = o.Compare is Compare.Second or Compare.Differences && d.Meshes.Count > 1 ? 1 : 0;
            DiffStatus[]? st = null;
            if (o.Compare == Compare.Differences && d.Meshes.Count > 1) { (st, removed) = MeshDiff.Compare(d.Meshes[0], d.Meshes[1]); removedFrom = d.Meshes[0]; }
            chosen.Add((d.Meshes[i], i, st));
        }
        var worst = new Dictionary<uint, Severity>(); var kindsOf = new Dictionary<uint, List<(string, Severity)>>();
        var proposed = new HashSet<uint>();
        if (report is not null)
        {
            foreach (var iss in report.Issues)
            {
                if (!worst.TryGetValue(iss.Area, out var w) || iss.Severity > w) worst[iss.Area] = iss.Severity;
                if (!kindsOf.TryGetValue(iss.Area, out var l)) kindsOf[iss.Area] = l = [];
                l.Add((iss.Kind, iss.Severity));
            }
            foreach (var c in report.Changes) { proposed.Add(c.Area); if (c.Other != 0) proposed.Add(c.Other); }
        }

        var draw = new List<DrawArea>();
        foreach (var (mesh, idx, st) in chosen)
            for (int i = 0; i < mesh.Areas.Length; i++)
            {
                var a = mesh.Areas[i];
                if (a.MinZ > o.SliceZ) continue;
                var status = st?[i] ?? DiffStatus.Same;
                Severity? w = worst.TryGetValue(a.Id, out var ww) ? ww : null;
                uint col = o.Compare == Compare.Differences ? Palette.Diff(status) : o.Color switch
                {
                    ColorMode.Component => Palette.ForComponent(a.Component),
                    ColorMode.Severity => w is { } s ? Palette.Severity[(int)s] : Palette.SeverityNone,
                    _ => Palette.ForAttributes(a.Attributes),
                };
                draw.Add(new DrawArea(a, idx, col, status, w));
            }
        if (removedFrom is not null && removed is not null)
            foreach (int i in removed)
                if (removedFrom.Areas[i].MinZ <= o.SliceZ) draw.Add(new DrawArea(removedFrom.Areas[i], 0, Palette.Diff(DiffStatus.Removed), DiffStatus.Removed, null));
        ct.ThrowIfCancellationRequested();
        sc.Areas = [.. draw];
        bool showAreas = o.Layers.HasFlag(Layer.Areas);

        var tris = new List<Vertex>(); var fill = new Dictionary<uint, List<float>>(); var outl = new Dictionary<uint, List<float>>();
        if (showAreas)
            foreach (var da in draw)
            {
                var c = da.Area.Corners; uint col = Abgr(da.Color);
                tris.Add(new(c[0], c[1], c[2], col)); tris.Add(new(c[3], c[4], c[5], col)); tris.Add(new(c[6], c[7], c[8], col));
                tris.Add(new(c[0], c[1], c[2], col)); tris.Add(new(c[6], c[7], c[8], col)); tris.Add(new(c[9], c[10], c[11], col));
                Add(fill, da.Color, c[0], c[1], c[3], c[4], c[6], c[7], c[9], c[10]);
            }
        var lines = new List<Vertex>(); var lines2 = new Dictionary<uint, List<float>>();
        void Seg(float x0, float y0, float z0, float x1, float y1, float z1, uint argb)
        {
            uint c = Abgr(argb); lines.Add(new(x0, y0, z0 + 3, c)); lines.Add(new(x1, y1, z1 + 3, c));
            var l = lines2.TryGetValue(argb, out var v) ? v : lines2[argb] = []; l.AddRange([x0, y0, x1, y1]);
        }
        void Outline(NavArea a, uint argb, Dictionary<uint, List<float>>? into2D)
        {
            var c = a.Corners;
            for (int k = 0; k < 4; k++) { int n = (k + 1) % 4; Seg(c[k * 3], c[k * 3 + 1], c[k * 3 + 2] + 1, c[n * 3], c[n * 3 + 1], c[n * 3 + 2] + 1, argb); }
        }

        if (o.Layers.HasFlag(Layer.Connections) && showAreas)
        {
            var byId = new Dictionary<uint, DrawArea>(draw.Count);
            foreach (var da in draw) byId[da.Area.Id] = da;
            foreach (var da in draw)
                foreach (var l in da.Area.Links)
                {
                    if (!byId.TryGetValue(l.To, out var to)) continue;
                    var a = da.Area; var b = to.Area;
                    float ax = a.CenterX, ay = a.CenterY, az = a.CenterZ, bx = b.CenterX, by = b.CenterY, bz = b.CenterZ;
                    if (l.TwoWay) { if (a.Id < b.Id) Seg(ax, ay, az, bx, by, bz, Palette.Link); }
                    else
                    {
                        float mx = (ax + bx) / 2, my = (ay + by) / 2, mz = (az + bz) / 2;
                        Seg(ax, ay, az, mx, my, mz, 0xFF5E6872); Seg(mx, my, mz, bx, by, bz, Palette.LinkOneWay);
                    }
                }
        }
        if (o.Layers.HasFlag(Layer.Ladders))
            foreach (var m in chosen)
                foreach (var l in m.mesh.Ladders)
                    if (l.Bottom.Z <= o.SliceZ) Seg(l.Top.X, l.Top.Y, l.Top.Z, l.Bottom.X, l.Bottom.Y, l.Bottom.Z, Palette.Ladder);
        if (o.Layers.HasFlag(Layer.Proposed))
            foreach (var da in draw) if (proposed.Contains(da.Area.Id)) Outline(da.Area, Palette.Proposed, null);
        ct.ThrowIfCancellationRequested();

        var marks = new List<(float, float, float, uint, Shape)>();
        if (report is not null)
        {
            if (o.Layers.HasFlag(Layer.Invalid))
                foreach (var da in draw)
                    if (kindsOf.TryGetValue(da.Area.Id, out var ks) && ks.Any(k => InvalidKinds.Contains(k.Item1)))
                        marks.Add((da.Area.CenterX, da.Area.CenterY, da.Area.CenterZ + 6, Palette.Severity[(int)ks.Where(k => InvalidKinds.Contains(k.Item1)).Max(k => k.Item2)], ShapeOf(da.Worst ?? Severity.Info)));
            if (o.Layers.HasFlag(Layer.Narrow))
                foreach (var iss in report.Issues)
                    if (NarrowKinds.Contains(iss.Kind) && iss.Pos.Z <= o.SliceZ) marks.Add((iss.Pos.X, iss.Pos.Y, iss.Pos.Z + 6, Palette.Severity[(int)iss.Severity], ShapeOf(iss.Severity)));
            if (o.Layers.HasFlag(Layer.Uncovered))
            {
                int step = Math.Max(1, report.Uncovered.Count / MaxMarkers);
                for (int i = 0; i < report.Uncovered.Count; i += step)
                    if (report.Uncovered[i].Z <= o.SliceZ) marks.Add((report.Uncovered[i].X, report.Uncovered[i].Y, report.Uncovered[i].Z + 2, Palette.Uncovered, Shape.Square));
            }
            if (o.Layers.HasFlag(Layer.Proposed))
                foreach (var da in draw) if (proposed.Contains(da.Area.Id)) marks.Add((da.Area.CenterX, da.Area.CenterY, da.Area.CenterZ + 8, Palette.Proposed, Shape.Cross));
        }
        if (o.Layers.HasFlag(Layer.Spawns))
            foreach (var s in d.Spawns) if (s.Z <= o.SliceZ) marks.Add((s.X, s.Y, s.Z + 4, Palette.Spawn, Shape.Triangle));
        if (marks.Count > MaxMarkers * 3) marks.RemoveRange(MaxMarkers * 3, marks.Count - MaxMarkers * 3);
        sc.Markers = [.. marks.Select(m => (m.Item1, m.Item2, m.Item3, m.Item4, m.Item5))];
        sc.Points = [.. marks.Select(m => new Vertex(m.Item1, m.Item2, m.Item3, Abgr(m.Item4) & 0x00FFFFFF | (uint)m.Item5 << 24))];
        sc.Tris = [.. tris]; sc.Lines = [.. lines];
        sc.Fill2D = [.. fill.Select(kv => new Batch(kv.Key, [.. kv.Value]))];
        sc.Lines2D = [.. lines2.Select(kv => new Batch(kv.Key, [.. kv.Value]))];
        sc.Legend = Legend(o, chosen.Count > 0);
        return sc;
    }

    private static void Add(Dictionary<uint, List<float>> d, uint key, params float[] v)
    {
        if (!d.TryGetValue(key, out var l)) d[key] = l = new List<float>();
        l.AddRange(v);
    }

    public static Shape ShapeOf(Severity s) => s switch { Severity.Critical => Shape.Triangle, Severity.High => Shape.Diamond, Severity.Medium => Shape.Square, Severity.Low => Shape.Circle, _ => Shape.Cross };

    private static List<(uint, string)> Legend(ViewOptions o, bool any)
    {
        var l = new List<(uint, string)>();
        if (!any) return l;
        if (o.Compare == Compare.Differences) foreach (var s in new[] { DiffStatus.Same, DiffStatus.Added, DiffStatus.Removed, DiffStatus.Changed }) l.Add((Palette.Diff(s), s.ToString().ToLowerInvariant()));
        else if (o.Color == ColorMode.Severity) { l.Add((Palette.SeverityNone, "no issue")); for (int i = 0; i < 5; i++) l.Add((Palette.Severity[i], ((Severity)i).ToString().ToLowerInvariant())); }
        else if (o.Color == ColorMode.Component) { l.Add((Palette.ForComponent(0), "main component")); l.Add((Palette.ForComponent(1), "other components")); }
        else { l.Add((Palette.Plain, "no attributes")); foreach (string n in new[] { "crouch", "jump", "precise", "no-jump" }) l.Add((Palette.ForAttributes(1u << Array.IndexOf(new[] { "crouch", "jump", "precise", "no-jump" }, n)), n)); }
        return l;
    }
}
