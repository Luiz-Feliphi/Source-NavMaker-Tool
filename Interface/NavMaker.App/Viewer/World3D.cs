using NavMaker.App.Services;

namespace NavMaker.App.Viewer;

/// <summary>The collision triangles packed once for the GPU, grouped by layer so that a layer switch is a skipped draw call.</summary>
public sealed class World3D
{
    public Vertex[] Verts = [];
    /// <summary>Order: Geometry, Walkable, Obstacles, Props.</summary>
    public (int First, int Count)[] Ranges = new (int, int)[4];

    public static readonly Layer[] RangeLayers = [Layer.Geometry, Layer.Walkable, Layer.Obstacles, Layer.Props];

    public static World3D Build(ViewData d, CancellationToken ct = default)
    {
        var w = new World3D();
        var cat = new byte[d.TriCount]; var counts = new int[4];
        for (int t = 0; t < d.TriCount; t++)
        {
            byte c = d.Walkable[t] != 0 ? (byte)1 : d.Kind[t] switch { 3 => (byte)3, 4 => (byte)2, _ => (byte)0 };
            cat[t] = c; counts[c]++;
        }
        int first = 0;
        var next = new int[4];
        for (int c = 0; c < 4; c++) { w.Ranges[c] = (first, counts[c] * 3); next[c] = first; first += counts[c] * 3; }
        w.Verts = new Vertex[first];
        uint[] col = [SceneBuilder.Abgr(Palette.GeoWorld), SceneBuilder.Abgr(Palette.GeoWalkable), SceneBuilder.Abgr(Palette.GeoObstacle), SceneBuilder.Abgr(Palette.GeoProp)];
        for (int t = 0; t < d.TriCount; t++)
        {
            if ((t & 0xFFFF) == 0) ct.ThrowIfCancellationRequested();
            int c = cat[t], o = t * 9, n = next[c]; next[c] += 3;
            for (int k = 0; k < 3; k++) w.Verts[n + k] = new Vertex(d.Tris[o + k * 3], d.Tris[o + k * 3 + 1], d.Tris[o + k * 3 + 2], col[c]);
        }
        return w;
    }
}
