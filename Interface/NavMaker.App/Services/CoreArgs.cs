using System.Globalization;

namespace NavMaker.App.Services;

public enum JobKind { Generate, GenerateAnalyse, GenerateAnalyseOptimise, AnalyseNav, OptimiseNav }

/// <summary>Builds the command lines of docs/cli.md. Pure functions, tested without a process.</summary>
public static class CoreArgs
{
    public static string Num(double v) => v.ToString("R", CultureInfo.InvariantCulture);

    private static void Common(List<string> a, string game, IEnumerable<KeyValuePair<string, string>> sets, int threads, string? report)
    {
        if (game.Length > 0) { a.Add("--game"); a.Add(game); }
        foreach (var (k, v) in sets) { a.Add("--set"); a.Add($"{k}={v}"); }
        if (threads > 0) { a.Add("--threads"); a.Add(threads.ToString(CultureInfo.InvariantCulture)); }
        if (report is not null) { a.Add("--report"); a.Add(report); }
    }

    /// <summary>generate [--analyze]. The optimiser is a separate, reviewed step (see <see cref="Optimize"/>).</summary>
    public static List<string> Generate(string bsp, string game, string output, bool analyze, bool force, IEnumerable<KeyValuePair<string, string>> sets, int threads, string? report, bool quick = false)
    {
        var a = new List<string> { "generate", bsp, "-o", output };
        if (analyze) a.Add("--analyze");
        if (quick) a.Add("--quick");
        if (force) a.Add("--force");
        Common(a, game, sets, threads, report);
        return a;
    }

    public static List<string> Analyze(string nav, string? bsp, string game, IEnumerable<KeyValuePair<string, string>> sets, int threads, string report)
    {
        var a = new List<string> { "analyze", nav };
        if (bsp is not null) { a.Add("--bsp"); a.Add(bsp); }
        Common(a, game, sets, threads, report);
        return a;
    }

    /// <summary>Dry run when output is null. skips: change kinds that the optimiser must leave alone.</summary>
    public static List<string> Optimize(string nav, string bsp, string? output, bool force, string game, IEnumerable<KeyValuePair<string, string>> sets, IEnumerable<string> skips, int threads, string? report)
    {
        var a = new List<string> { "optimize", nav, "--bsp", bsp };
        if (output is null) a.Add("--dry-run"); else { a.Add("-o"); a.Add(output); if (force) a.Add("--force"); }
        foreach (string s in skips) { a.Add("--skip"); a.Add(s); }
        Common(a, game, sets, threads, report);
        return a;
    }

    public static List<string> View(string bsp, IEnumerable<string> navs, string output)
    {
        var a = new List<string> { "view", bsp };
        foreach (string n in navs) { a.Add("--nav"); a.Add(n); }
        a.Add("-o"); a.Add(output);
        return a;
    }
}
