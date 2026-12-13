using System.Text;

namespace NavMaker.FakeCore;

/// <summary>Writes .nmview files exactly as docs/cli.md describes them (little endian), for tests and demos.</summary>
public static class FakeScene
{
    public sealed record AreaSpec(uint Id, uint Attr, float[] C, uint Comp, (uint to, byte dir, bool two)[] Links);

    public static List<AreaSpec> Areas(int m, float size, bool second)
    {
        var l = new List<AreaSpec>(); float cell = size / m;
        for (int y = 0; y < m; y++)
            for (int x = 0; x < m; x++)
            {
                uint id = (uint)(y * m + x + 1);
                if (second && id % 17 == 0) continue;                       // removed in the optimised mesh
                float x0 = x * cell, y0 = y * cell, x1 = x0 + cell, y1 = y0 + cell, z = 0 + (second && id % 23 == 0 ? 6 : 0);   // changed
                var links = new List<(uint, byte, bool)>();
                if (x + 1 < m) links.Add(((uint)(id + 1), 1, true));
                if (y + 1 < m) links.Add(((uint)(id + m), 0, id % 5 != 0));
                l.Add(new AreaSpec(id, (uint)(id % 7 == 0 ? 1 : id % 11 == 0 ? 2 : 0), [x0, y1, z, x1, y1, z, x1, y0, z, x0, y0, z], id % 29 == 0 ? 1u : 0u, [.. links]));
            }
        if (second) l.Add(new AreaSpec(900001, 0, [0, 40, 0, 40, 40, 0, 40, 0, 0, 0, 0, 0], 0, []));   // added
        return l;
    }

    public static byte[] Build(int grid, int areaGrid, int meshes, float size = 4000)
    {
        using var ms = new MemoryStream(); using var w = new BinaryWriter(ms, Encoding.ASCII);
        w.Write("NMVW"u8.ToArray()); w.Write(1u);
        Chunk(w, "BNDS", b => { foreach (float f in new float[] { 0, 0, 0, size, size, 300 }) b.Write(f); });
        Chunk(w, "TRIS", b =>
        {
            int n = grid * grid * 2 + 2 + 40 + 20 + 20; b.Write((uint)n); float cell = size / grid;
            void Tri(float[] v, uint contents, byte kind, byte walk) { foreach (float f in v) b.Write(f); b.Write(contents); b.Write(kind); b.Write(walk); b.Write((ushort)0); }
            for (int y = 0; y < grid; y++)
                for (int x = 0; x < grid; x++)
                {
                    float x0 = x * cell, y0 = y * cell, x1 = x0 + cell, y1 = y0 + cell;
                    Tri([x0, y0, 0, x1, y0, 0, x1, y1, 0], 1, 1, 1); Tri([x0, y0, 0, x1, y1, 0, x0, y1, 0], 1, 1, 1);
                }
            Tri([0, 0, 280, size, 0, 280, size, size, 280], 1, 1, 0); Tri([0, 0, 280, size, size, 280, 0, size, 280], 1, 1, 0);   // ceiling
            for (int i = 0; i < 40; i++) { float p = 100 + i * 90; Tri([p, 1500, 0, p + 80, 1500, 0, p + 80, 1500, 128], 1, 1, 0); }   // wall
            for (int i = 0; i < 20; i++) { float p = 200 + i * 150; Tri([p, 2500, 0, p + 60, 2500, 0, p + 30, 2560, 70], 1, 3, 0); }   // props
            for (int i = 0; i < 20; i++) { float p = 300 + i * 150; Tri([p, 3200, 0, p + 60, 3200, 0, p + 30, 3260, 90], 1, 4, 0); }  // entities
        });
        Chunk(w, "SPWN", b => { b.Write(2u); foreach (float f in new float[] { 100, 100, 10, 3900, 3900, 10 }) b.Write(f); });
        for (int k = 0; k < meshes; k++)
            Chunk(w, "NAVM", b =>
            {
                var a = Areas(areaGrid, size, k == 1); b.Write((uint)a.Count);
                foreach (var s in a)
                {
                    b.Write(s.Id); b.Write(s.Attr); foreach (float f in s.C) b.Write(f); b.Write(s.Comp); b.Write((uint)s.Links.Length);
                    foreach (var (to, dir, two) in s.Links) { b.Write(to); b.Write(dir); b.Write((byte)(two ? 1 : 0)); b.Write((ushort)0); }
                }
                b.Write(1u); b.Write(1u); foreach (float f in new float[] { 50, 50, 120, 50, 50, 0, 32 }) b.Write(f); b.Write(0u);
            });
        w.Flush(); return ms.ToArray();
    }

    private static void Chunk(BinaryWriter w, string id, Action<BinaryWriter> body)
    {
        using var ms = new MemoryStream(); using var b = new BinaryWriter(ms); body(b); b.Flush();
        w.Write(Encoding.ASCII.GetBytes(id)); w.Write((uint)ms.Length); w.Write(ms.ToArray());
    }
}
