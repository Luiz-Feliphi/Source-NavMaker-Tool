using NavMaker.App.Services;

namespace NavMaker.App.Viewer;

[Flags]
public enum Layer
{
    None = 0, Geometry = 1, Walkable = 2, Obstacles = 4, Props = 8, Areas = 16, Connections = 32, Ladders = 64,
    Invalid = 128, Uncovered = 256, Narrow = 512, Proposed = 1024, Spawns = 2048,
    Default = Geometry | Walkable | Obstacles | Props | Areas | Connections | Ladders | Invalid | Uncovered | Narrow | Proposed,
}

public enum ColorMode { Attribute, Component, Severity }

/// <summary>What to show: the geometry alone, either mesh, or the differences between the first two meshes.</summary>
public enum Compare { Geometry, First, Second, Differences }

public enum Shape : byte { Circle = 1, Square = 2, Triangle = 3, Diamond = 4, Cross = 5 }

public enum DiffStatus : byte { Same, Added, Removed, Changed }

public static class Palette
{
    public const uint Plain = 0xFF4D7EA8, Selected = 0xFFFFFFFF, Link = 0xFF9AA5B1, LinkOneWay = 0xFFE6A23C, Ladder = 0xFFB88CE8;
    public static readonly uint[] Severity = [0xFF5C9DDB, 0xFFD6C42E, 0xFFE6A23C, 0xFFE5602B, 0xFFE5334B];
    public const uint SeverityNone = 0xFF4E6E58, Proposed = 0xFF4DD0E1, Uncovered = 0xFFF2D16B, Spawn = 0xFF7CE08A;
    public const uint GeoWorld = 0xFF8A929B, GeoWalkable = 0xFF4F9D69, GeoObstacle = 0xFFB07B4A, GeoProp = 0xFF6B86C9;

    public static uint Diff(DiffStatus s) => s switch { DiffStatus.Added => 0xFF58AE5C, DiffStatus.Removed => 0xFFE5534B, DiffStatus.Changed => 0xFFE6A23C, _ => 0xFF4A5560 };

    public static uint Hue(double h, double s, double v)
    {
        h = (h % 360 + 360) % 360 / 60; int i = (int)h; double f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
        (double r, double g, double b) = i switch { 0 => (v, t, p), 1 => (q, v, p), 2 => (p, v, t), 3 => (p, q, v), 4 => (t, p, v), _ => (v, p, q) };
        return 0xFF000000u | (uint)(r * 255) << 16 | (uint)(g * 255) << 8 | (uint)(b * 255);
    }

    public static uint ForAttributes(uint a) => a == 0 ? Plain : Hue(System.Numerics.BitOperations.TrailingZeroCount(a) * 22.5, 0.6, 0.92);
    public static uint ForComponent(uint c) => c == 0 ? 0xFF3FB6A8 : Hue(c * 47, 0.55, 0.88);
}

/// <summary>Names for the bits and numbers that the .nmview and NAV formats carry.</summary>
public static class Decode
{
    /// <summary>Bit order of nm_mesh.h.</summary>
    private static readonly string[] AttrNames =
        ["crouch", "jump", "precise", "no-jump", "stop", "run", "walk", "avoid", "transient", "dont-hide", "stand", "no-hostages", "stairs", "no-merge", "obstacle-top", "cliff"];
    public static readonly string[] Dirs = ["north", "east", "south", "west"];

    public static IEnumerable<string> Attributes(uint a)
    {
        for (int i = 0; i < 32; i++)
            if ((a >> i & 1) != 0) yield return i < AttrNames.Length ? AttrNames[i] : $"0x{1u << i:X}";
    }

    public static string Dir(int d) => d is >= 0 and < 4 ? Dirs[d] : "-";
}

public static class MeshDiff
{
    /// <summary>Per area of b: Same, Added or Changed; areas of a that b no longer has are in removed (indices into a).</summary>
    public static (DiffStatus[] ofB, List<int> removed) Compare(NavMesh a, NavMesh b)
    {
        var st = new DiffStatus[b.Areas.Length];
        for (int i = 0; i < b.Areas.Length; i++)
        {
            var y = b.Areas[i];
            if (!a.IndexById.TryGetValue(y.Id, out int ia)) { st[i] = DiffStatus.Added; continue; }
            var x = a.Areas[ia];
            st[i] = Same(x, y) ? DiffStatus.Same : DiffStatus.Changed;
        }
        var removed = new List<int>();
        for (int i = 0; i < a.Areas.Length; i++) if (!b.IndexById.ContainsKey(a.Areas[i].Id)) removed.Add(i);
        return (st, removed);
    }

    private static bool Same(NavArea x, NavArea y)
    {
        if (x.Attributes != y.Attributes || x.Links.Length != y.Links.Length) return false;
        for (int k = 0; k < 12; k++) if (Math.Abs(x.Corners[k] - y.Corners[k]) > 0.01f) return false;
        var set = new HashSet<(uint, byte)>(x.Links.Select(l => (l.To, l.Dir)));
        return y.Links.All(l => set.Contains((l.To, l.Dir)));
    }
}
