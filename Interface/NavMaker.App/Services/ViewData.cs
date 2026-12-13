using System.Buffers.Binary;

namespace NavMaker.App.Services;

public readonly record struct NavLink(uint To, byte Dir, bool TwoWay);

public sealed class NavArea
{
    public uint Id, Attributes, Component;
    /// <summary>NW, NE, SE, SW as x,y,z triples.</summary>
    public float[] Corners = new float[12];
    public NavLink[] Links = [];
    public float CenterX => (Corners[0] + Corners[3] + Corners[6] + Corners[9]) * 0.25f;
    public float CenterY => (Corners[1] + Corners[4] + Corners[7] + Corners[10]) * 0.25f;
    public float CenterZ => (Corners[2] + Corners[5] + Corners[8] + Corners[11]) * 0.25f;
    public float MinZ => Math.Min(Math.Min(Corners[2], Corners[5]), Math.Min(Corners[8], Corners[11]));
    public float MaxZ => Math.Max(Math.Max(Corners[2], Corners[5]), Math.Max(Corners[8], Corners[11]));
    public float SizeX => Math.Max(Math.Abs(Corners[3] - Corners[0]), Math.Abs(Corners[6] - Corners[9]));
    public float SizeY => Math.Max(Math.Abs(Corners[10] - Corners[1]), Math.Abs(Corners[7] - Corners[4]));
}

public readonly record struct NavLadder(uint Id, Vec3 Top, Vec3 Bottom, float Width, uint Dir);

public sealed class NavMesh
{
    public NavArea[] Areas = [];
    public NavLadder[] Ladders = [];
    public Dictionary<uint, int> IndexById = new();
    public void Index() { IndexById = new Dictionary<uint, int>(Areas.Length); for (int i = 0; i < Areas.Length; i++) IndexById[Areas[i].Id] = i; }
}

/// <summary>Triangle soup of the collision geometry plus the meshes, as read from a .nmview file.</summary>
public sealed class ViewData
{
    public Vec3 Mins, Maxs;
    public int TriCount;
    /// <summary>9 floats per triangle.</summary>
    public float[] Tris = [];
    public uint[] Contents = [];
    /// <summary>1 world, 2 displacement, 3 static prop, 4 entity.</summary>
    public byte[] Kind = [];
    public byte[] Walkable = [];
    public Vec3[] Spawns = [];
    public List<NavMesh> Meshes = new();
}

public sealed class ViewFormatException(string message) : Exception(message);

public static class NmViewReader
{
    public static ViewData Read(string path) => Parse(File.ReadAllBytes(path));

    /// <summary>Every count and size is checked against what is left of the file; a truncated file is an exception, not a crash.</summary>
    public static ViewData Parse(ReadOnlySpan<byte> b)
    {
        if (b.Length < 8 || b[0] != 'N' || b[1] != 'M' || b[2] != 'V' || b[3] != 'W') throw new ViewFormatException("Not a NavMaker view file.");
        uint version = BinaryPrimitives.ReadUInt32LittleEndian(b[4..]);
        if (version != 1) throw new ViewFormatException($"View file version {version} is not supported.");
        var d = new ViewData();
        int pos = 8;
        while (pos < b.Length)
        {
            if (b.Length - pos < 8) throw new ViewFormatException("The view file ends inside a chunk header.");
            string id = System.Text.Encoding.ASCII.GetString(b.Slice(pos, 4));
            uint size = BinaryPrimitives.ReadUInt32LittleEndian(b[(pos + 4)..]);
            pos += 8;
            if (size > (uint)(b.Length - pos)) throw new ViewFormatException($"The view file is truncated in chunk {id}.");
            var p = b.Slice(pos, (int)size);
            pos += (int)size;
            switch (id)
            {
                case "BNDS": ReadBounds(p, d); break;
                case "TRIS": ReadTris(p, d); break;
                case "SPWN": ReadSpawns(p, d); break;
                case "NAVM": d.Meshes.Add(ReadMesh(p)); break;
            }
        }
        return d;
    }

    private static float F(ReadOnlySpan<byte> s, int o) => BinaryPrimitives.ReadSingleLittleEndian(s[o..]);
    private static uint U(ReadOnlySpan<byte> s, int o) => BinaryPrimitives.ReadUInt32LittleEndian(s[o..]);

    private static void ReadBounds(ReadOnlySpan<byte> p, ViewData d)
    {
        if (p.Length < 24) throw new ViewFormatException("BNDS chunk too short.");
        d.Mins = new Vec3(F(p, 0), F(p, 4), F(p, 8));
        d.Maxs = new Vec3(F(p, 12), F(p, 16), F(p, 20));
    }

    private static void ReadTris(ReadOnlySpan<byte> p, ViewData d)
    {
        if (p.Length < 4) throw new ViewFormatException("TRIS chunk too short.");
        uint n = U(p, 0);
        if ((ulong)n * 44 > (ulong)(p.Length - 4)) throw new ViewFormatException("TRIS chunk holds fewer triangles than it declares.");
        d.TriCount = (int)n;
        d.Tris = new float[n * 9]; d.Contents = new uint[n]; d.Kind = new byte[n]; d.Walkable = new byte[n];
        int o = 4;
        for (int i = 0; i < n; i++, o += 44)
        {
            for (int k = 0; k < 9; k++) d.Tris[i * 9 + k] = F(p, o + k * 4);
            d.Contents[i] = U(p, o + 36);
            d.Kind[i] = p[o + 40]; d.Walkable[i] = p[o + 41];
        }
    }

    private static void ReadSpawns(ReadOnlySpan<byte> p, ViewData d)
    {
        if (p.Length < 4) throw new ViewFormatException("SPWN chunk too short.");
        uint n = U(p, 0);
        if ((ulong)n * 12 > (ulong)(p.Length - 4)) throw new ViewFormatException("SPWN chunk is truncated.");
        d.Spawns = new Vec3[n];
        for (int i = 0; i < n; i++) d.Spawns[i] = new Vec3(F(p, 4 + i * 12), F(p, 8 + i * 12), F(p, 12 + i * 12));
    }

    private static NavMesh ReadMesh(ReadOnlySpan<byte> p)
    {
        int o = 0;
        static void Need(int len, int o, long n) { if (n > len - o) throw new ViewFormatException("NAVM chunk is truncated."); }
        Need(p.Length, o, 4);
        uint count = U(p, o); o += 4;
        if ((ulong)count * 64 > (ulong)(p.Length - o)) throw new ViewFormatException("NAVM chunk holds fewer areas than it declares.");
        var m = new NavMesh { Areas = new NavArea[count] };
        for (int i = 0; i < count; i++)
        {
            Need(p.Length, o, 64);
            var a = new NavArea { Id = U(p, o), Attributes = U(p, o + 4) };
            for (int k = 0; k < 12; k++) a.Corners[k] = F(p, o + 8 + k * 4);
            a.Component = U(p, o + 56);
            uint links = U(p, o + 60);
            o += 64;
            if ((ulong)links * 8 > (ulong)(p.Length - o)) throw new ViewFormatException("NAVM chunk is truncated inside an area's links.");
            a.Links = new NavLink[links];
            for (int k = 0; k < links; k++, o += 8) a.Links[k] = new NavLink(U(p, o), p[o + 4], p[o + 5] != 0);
            m.Areas[i] = a;
        }
        Need(p.Length, o, 4);
        uint lad = U(p, o); o += 4;
        if ((ulong)lad * 36 > (ulong)(p.Length - o)) throw new ViewFormatException("NAVM chunk holds fewer ladders than it declares.");
        m.Ladders = new NavLadder[lad];
        for (int i = 0; i < lad; i++, o += 36)
            m.Ladders[i] = new NavLadder(U(p, o), new Vec3(F(p, o + 4), F(p, o + 8), F(p, o + 12)), new Vec3(F(p, o + 16), F(p, o + 20), F(p, o + 24)), F(p, o + 28), U(p, o + 32));
        m.Index();
        return m;
    }
}
