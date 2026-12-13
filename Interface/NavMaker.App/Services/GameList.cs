using System.Diagnostics;
using System.Text;
using System.Text.Json;

namespace NavMaker.App.Services;

public sealed record GameItem(string Id, string Name, string? Path = null)
{
    public override string ToString() => Name;
}

public enum SettingKind { Bool, Int, Float }

/// <summary>A generation setting as the core reports it. Value is the default, as text.</summary>
public sealed record SettingDef(string Name, SettingKind Kind, string Default);

public sealed record GameDefaults(IReadOnlyList<SettingDef> Settings, string? NavVersion);

/// <summary>Reads `navmaker games` and `navmaker defaults`. The shape of both outputs is not fixed by docs/cli.md, so the
/// readers accept the reasonable ones (see tests) and fall back instead of failing.</summary>
public static class GameList
{
    /// <summary>Ids that docs/cli.md lists for --game; used when the core cannot list installed games.</summary>
    public static readonly GameItem[] Known =
        [new("gmod", "Garry's Mod"), new("tf2", "Team Fortress 2"), new("css", "Counter-Strike: Source"), new("hl2mp", "Half-Life 2: Deathmatch")];

    public static IReadOnlyList<GameItem> ParseGames(string output)
    {
        var list = new List<GameItem>();
        foreach (string line in output.Split('\n'))
        {
            if (!TryDoc(line, out var doc)) continue;
            using (doc)
            {
                var e = doc.RootElement;
                if (e.ValueKind == JsonValueKind.Array) foreach (var g in e.EnumerateArray()) Add(list, g);
                else if (e.TryGetProperty("games", out var gs) && gs.ValueKind == JsonValueKind.Array) foreach (var g in gs.EnumerateArray()) Add(list, g);
                else Add(list, e);
            }
        }
        return list;
    }

    private static void Add(List<GameItem> l, JsonElement e)
    {
        string? id = J.Str(e, "id") ?? J.Str(e, "game");
        if (id is null || l.Any(g => g.Id == id)) return;
        l.Add(new GameItem(id, J.Str(e, "name") ?? id, J.Str(e, "path") ?? J.Str(e, "dir")));
    }

    public static GameDefaults ParseDefaults(string output)
    {
        var defs = new List<SettingDef>(); string? nav = null;
        foreach (string line in output.Split('\n'))
        {
            if (!TryDoc(line, out var doc)) continue;
            using (doc)
            {
                var e = doc.RootElement;
                if (e.ValueKind != JsonValueKind.Object) continue;
                nav ??= J.Str(e, "navVersion") ?? J.Str(e, "nav_version")
                    ?? (e.TryGetProperty("version", out var ver) && ver.ValueKind == JsonValueKind.Number ? $"{ver.GetRawText()}.{(e.TryGetProperty("subversion", out var sv) ? sv.GetRawText() : "0")}" : null);
                if (e.TryGetProperty("settings", out var s)) ReadSettings(s, defs);
                else if (J.Str(e, "t") is "defaults" or null) ReadSettings(e, defs);
            }
        }
        return new GameDefaults(defs, nav);
    }

    private static void ReadSettings(JsonElement s, List<SettingDef> defs)
    {
        if (s.ValueKind == JsonValueKind.Object)
        {
            foreach (var p in s.EnumerateObject())
                if (p.Name is not ("t" or "game" or "navVersion" or "nav_version" or "version" or "subversion" or "settings") && Def(p.Name, p.Value) is { } d) defs.Add(d);
        }
        else if (s.ValueKind == JsonValueKind.Array)
            foreach (var i in s.EnumerateArray())
                if (J.Str(i, "name") is { } n && i.TryGetProperty("value", out var v) && Def(n, v) is { } d) defs.Add(d);
    }

    private static SettingDef? Def(string name, JsonElement v) => v.ValueKind switch
    {
        JsonValueKind.True => new(name, SettingKind.Bool, "true"),
        JsonValueKind.False => new(name, SettingKind.Bool, "false"),
        JsonValueKind.Number => new(name, v.TryGetInt64(out _) ? SettingKind.Int : SettingKind.Float, v.GetRawText()),
        _ => null,
    };

    private static bool TryDoc(string line, out JsonDocument doc)
    {
        doc = null!;
        line = line.Trim();
        if (line.Length == 0 || line[0] is not ('{' or '[')) return false;
        try { doc = JsonDocument.Parse(line); return true; } catch (JsonException) { return false; }
    }

    /// <summary>Runs a short core command and returns its stdout; null when it cannot run or fails.</summary>
    public static Task<string?> RunAsync(string exe, params string[] args) => RunAsync(TimeSpan.FromSeconds(15), exe, args);

    internal static async Task<string?> RunAsync(TimeSpan limit, string exe, params string[] args)
    {
        var psi = new ProcessStartInfo(exe) { RedirectStandardOutput = true, RedirectStandardError = true, UseShellExecute = false, CreateNoWindow = true, StandardOutputEncoding = Encoding.UTF8 };
        psi.Environment[CoreProcess.ChildFlag] = "1";
        foreach (string a in args) psi.ArgumentList.Add(a);
        try
        {
            using var p = Process.Start(psi)!;
            using var cts = new CancellationTokenSource(limit);
            using var reg = cts.Token.Register(() => { try { p.Kill(true); } catch (InvalidOperationException) { } });   // never leave it behind
            var err = p.StandardError.ReadToEndAsync(cts.Token);
            string text = await p.StandardOutput.ReadToEndAsync(cts.Token);
            await p.WaitForExitAsync(cts.Token);
            return p.ExitCode == 0 ? text : null;
        }
        catch (Exception ex) when (ex is System.ComponentModel.Win32Exception or IOException or OperationCanceledException or InvalidOperationException) { return null; }
    }
}
