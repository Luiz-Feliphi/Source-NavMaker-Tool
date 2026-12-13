using NavMaker.App.Services;

namespace NavMaker.App.Viewer;

/// <summary>A top view of the collision geometry: the highest surface at or under the slice height, per pixel.
/// This is what makes "hide the ceiling" work in 2D, and it stays cheap for millions of triangles.</summary>
public sealed class Raster
{
    public int Width, Height;
    public float MinX, MaxY, Scale;
    public byte[] Bgra = [];
}

public static class TopDownRaster
{
    public static Raster Render(ViewData d, Layer layers, float sliceZ, int maxSide = 2048, CancellationToken ct = default)
    {
        float w = Math.Max(1, d.Maxs.X - d.Mins.X), h = Math.Max(1, d.Maxs.Y - d.Mins.Y);
        float scale = maxSide / Math.Max(w, h);
        var r = new Raster { Width = Math.Max(1, (int)(w * scale) + 1), Height = Math.Max(1, (int)(h * scale) + 1), MinX = d.Mins.X, MaxY = d.Maxs.Y, Scale = scale };
        r.Bgra = new byte[r.Width * r.Height * 4];
        var depth = new float[r.Width * r.Height];
        Array.Fill(depth, float.NegativeInfinity);
        int bands = Math.Min(16, r.Height);
        Parallel.For(0, bands, new ParallelOptions { CancellationToken = ct }, b =>
        {
            int y0 = r.Height * b / bands, y1 = r.Height * (b + 1) / bands;
            for (int t = 0; t < d.TriCount; t++) Tri(d, t, layers, sliceZ, r, depth, y0, y1);
        });
        return r;
    }

    private static void Tri(ViewData d, int t, Layer layers, float sliceZ, Raster r, float[] depth, int y0, int y1)
    {
        uint color;
        if (d.Walkable[t] != 0 && layers.HasFlag(Layer.Walkable)) color = Palette.GeoWalkable;
        else color = d.Kind[t] switch
        {
            3 => layers.HasFlag(Layer.Props) ? Palette.GeoProp : 0,
            4 => layers.HasFlag(Layer.Obstacles) ? Palette.GeoObstacle : 0,
            _ => layers.HasFlag(Layer.Geometry) ? Palette.GeoWorld : 0,
        };
        if (color == 0) return;
        int o = t * 9; var v = d.Tris;
        float px0 = (v[o] - r.MinX) * r.Scale, py0 = (r.MaxY - v[o + 1]) * r.Scale;
        float px1 = (v[o + 3] - r.MinX) * r.Scale, py1 = (r.MaxY - v[o + 4]) * r.Scale;
        float px2 = (v[o + 6] - r.MinX) * r.Scale, py2 = (r.MaxY - v[o + 7]) * r.Scale;
        float minY = MathF.Min(py0, MathF.Min(py1, py2)), maxY = MathF.Max(py0, MathF.Max(py1, py2));
        if (maxY < y0 || minY >= y1) return;
        float area = (px1 - px0) * (py2 - py0) - (px2 - px0) * (py1 - py0);
        if (MathF.Abs(area) < 1e-6f) return;
        // Shade by how much the triangle faces up; a wall seen from above is a line and costs nothing.
        float ux = v[o + 3] - v[o], uy = v[o + 4] - v[o + 1], uz = v[o + 5] - v[o + 2];
        float wx = v[o + 6] - v[o], wy = v[o + 7] - v[o + 1], wz = v[o + 8] - v[o + 2];
        float nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx;
        float len = MathF.Sqrt(nx * nx + ny * ny + nz * nz); if (len < 1e-9f) return;
        float shade = 0.55f + 0.45f * MathF.Abs(nz / len);
        byte cr = (byte)((color >> 16 & 0xFF) * shade), cg = (byte)((color >> 8 & 0xFF) * shade), cb = (byte)((color & 0xFF) * shade);
        int xa = Math.Max(0, (int)MathF.Floor(MathF.Min(px0, MathF.Min(px1, px2)))), xb = Math.Min(r.Width - 1, (int)MathF.Ceiling(MathF.Max(px0, MathF.Max(px1, px2))));
        int ya = Math.Max(y0, (int)MathF.Floor(minY)), yb = Math.Min(y1 - 1, (int)MathF.Ceiling(maxY));
        float inv = 1f / area, z0 = v[o + 2], z1 = v[o + 5], z2 = v[o + 8];
        for (int y = ya; y <= yb; y++)
            for (int x = xa; x <= xb; x++)
            {
                float cx = x + 0.5f, cy = y + 0.5f;
                float l1 = ((cx - px0) * (py2 - py0) - (px2 - px0) * (cy - py0)) * inv;
                float l2 = ((px1 - px0) * (cy - py0) - (cx - px0) * (py1 - py0)) * inv;
                float l0 = 1 - l1 - l2;
                if (l0 < -0.01f || l1 < -0.01f || l2 < -0.01f) continue;
                float z = l0 * z0 + l1 * z1 + l2 * z2;
                int i = y * r.Width + x;
                if (z > sliceZ || z <= depth[i]) continue;
                depth[i] = z;
                int k = i * 4; r.Bgra[k] = cb; r.Bgra[k + 1] = cg; r.Bgra[k + 2] = cr; r.Bgra[k + 3] = 255;
            }
    }
}
