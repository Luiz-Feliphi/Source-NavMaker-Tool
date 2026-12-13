using System.Text.Json;

namespace NavMaker.App.Services;

public sealed class ReportFormatException(string message, Exception? inner = null) : Exception(message, inner);

public static class ReportReader
{
    public static Report Read(string path)
    {
        try { return Parse(File.ReadAllBytes(path)); }
        catch (IOException ex) { throw new ReportFormatException("Cannot read the report: " + ex.Message, ex); }
    }

    /// <summary>A truncated or invalid file gives <see cref="ReportFormatException"/>; unknown fields are ignored.</summary>
    public static Report Parse(byte[] utf8)
    {
        try
        {
            using var doc = JsonDocument.Parse(utf8);
            var e = doc.RootElement;
            if (e.ValueKind != JsonValueKind.Object) throw new ReportFormatException("The report is not a JSON object.");
            var settings = new Dictionary<string, string>();
            if (e.TryGetProperty("settings", out var s) && s.ValueKind == JsonValueKind.Object)
                foreach (var p in s.EnumerateObject()) settings[p.Name] = p.Value.ToString();
            var issues = new List<Issue>();
            if (e.TryGetProperty("issues", out var iss) && iss.ValueKind == JsonValueKind.Array)
                foreach (var i in iss.EnumerateArray())
                    issues.Add(new Issue(J.Str(i, "kind") ?? "unknown", J.ParseSeverity(J.Str(i, "severity")), (uint)J.Long(i, "area"),
                        (uint)J.Long(i, "other"), (int)J.Long(i, "dir", -1), J.Vec(i, "pos"), J.Dbl(i, "value"), J.Str(i, "link")));
            var changes = new List<Change>();
            if (e.TryGetProperty("changes", out var ch) && ch.ValueKind == JsonValueKind.Array)
                foreach (var c in ch.EnumerateArray())
                    changes.Add(new Change(J.Str(c, "kind") ?? "unknown", (uint)J.Long(c, "area"), (uint)J.Long(c, "other"),
                        (int)J.Long(c, "dir", -1), J.Vec(c, "pos"), J.Dbl(c, "value")));
            var unc = new List<Vec3>();
            if (e.TryGetProperty("uncovered", out var u) && u.ValueKind == JsonValueKind.Array)
                foreach (var p in u.EnumerateArray()) unc.Add(J.VecOf(p));
            return new Report(J.Str(e, "file"), J.Str(e, "bsp"), J.Str(e, "game"), J.Dbl(e, "seconds"), J.Long(e, "memory"),
                SummaryData.FromJson(e), settings, issues, changes, unc);
        }
        catch (JsonException ex) { throw new ReportFormatException("The report is damaged or incomplete: " + ex.Message, ex); }
    }
}
