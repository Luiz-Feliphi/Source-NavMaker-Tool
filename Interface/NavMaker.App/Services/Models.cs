using System.Text.Json;

namespace NavMaker.App.Services;

public readonly record struct Vec3(float X, float Y, float Z);

public enum Severity { Info, Low, Medium, High, Critical }

public sealed record Issue(string Kind, Severity Severity, uint Area, uint Other, int Dir, Vec3 Pos, double Value, string? Link);

public sealed record Change(string Kind, uint Area, uint Other, int Dir, Vec3 Pos, double Value);

/// <summary>The "summary" line of the contract and the same fields at the top of a report file.</summary>
public sealed record SummaryData(
    string? Output, long Areas, long Connections, long Ladders, long Components, long LargestComponent,
    double WalkableArea, double CoveredArea, long PropsMissing,
    IReadOnlyDictionary<string, long> IssuesByKind, IReadOnlyDictionary<string, long> IssuesBySeverity,
    IReadOnlyDictionary<string, long> ChangesByKind)
{
    /// <summary>Covered / walkable; null when the core could not measure walkable ground.</summary>
    public double? Coverage => WalkableArea > 0 ? CoveredArea / WalkableArea : null;

    public static SummaryData FromJson(JsonElement e) => new(
        J.Str(e, "output"), J.Long(e, "areas"), J.Long(e, "connections"), J.Long(e, "ladders"), J.Long(e, "components"),
        J.Long(e, "largestComponent"), J.Dbl(e, "walkableArea"), J.Dbl(e, "coveredArea"), J.Long(e, "propsMissing"),
        J.Counts(e, "issuesByKind"), J.Counts(e, "issuesBySeverity"), J.Counts(e, "changesByKind"));
}

public sealed record Report(
    string? File, string? Bsp, string? Game, double Seconds, long Memory, SummaryData Summary,
    IReadOnlyDictionary<string, string> Settings, IReadOnlyList<Issue> Issues, IReadOnlyList<Change> Changes,
    IReadOnlyList<Vec3> Uncovered);

/// <summary>Tolerant JSON accessors: a missing or wrongly typed field gives a default, never an exception.</summary>
internal static class J
{
    public static string? Str(JsonElement e, string name) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() : null;

    public static double Dbl(JsonElement e, string name, double d = 0) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.Number && v.TryGetDouble(out double x) ? x : d;

    public static long Long(JsonElement e, string name, long d = 0) => (long)Dbl(e, name, d);

    public static IReadOnlyDictionary<string, long> Counts(JsonElement e, string name)
    {
        var r = new Dictionary<string, long>();
        if (e.ValueKind == JsonValueKind.Object && e.TryGetProperty(name, out var o) && o.ValueKind == JsonValueKind.Object)
            foreach (var p in o.EnumerateObject())
                if (p.Value.ValueKind == JsonValueKind.Number) r[p.Name] = (long)p.Value.GetDouble();
        return r;
    }

    public static Vec3 Vec(JsonElement e, string name)
    {
        if (e.ValueKind == JsonValueKind.Object && e.TryGetProperty(name, out var a) && a.ValueKind == JsonValueKind.Array && a.GetArrayLength() >= 3)
            return new Vec3(F(a[0]), F(a[1]), F(a[2]));
        return default;
    }

    public static Vec3 VecOf(JsonElement a) => a.ValueKind == JsonValueKind.Array && a.GetArrayLength() >= 3 ? new Vec3(F(a[0]), F(a[1]), F(a[2])) : default;

    private static float F(JsonElement v) => v.ValueKind == JsonValueKind.Number ? (float)v.GetDouble() : 0;

    public static Severity ParseSeverity(string? s) => s?.ToLowerInvariant() switch
    {
        "critical" => Severity.Critical, "high" => Severity.High, "medium" => Severity.Medium, "low" => Severity.Low, _ => Severity.Info,
    };
}
