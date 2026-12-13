using System.Text.Json;

namespace NavMaker.App.Services;

/// <summary>One parsed stdout line of the core (docs/cli.md, "JSON lines").</summary>
public abstract record CoreMessage;
public sealed record StartMsg(string Command, string Version, int Threads) : CoreMessage;
public sealed record LogMsg(string Level, string Text) : CoreMessage;
public sealed record ProgressMsg(string Stage, double Done, double Total, long Areas, long Connections, double Elapsed, long Memory) : CoreMessage;
public sealed record StageMsg(string Stage, double Seconds) : CoreMessage;
public sealed record SummaryMsg(SummaryData Data) : CoreMessage;
public sealed record EndMsg(string Status, string? Error, double Seconds) : CoreMessage;
/// <summary>A well formed line whose "t" this version does not know. Ignored by readers, kept for the log.</summary>
public sealed record UnknownMsg(string T) : CoreMessage;

public static class Contract
{
    /// <summary>The stages in the order the core runs them.</summary>
    public static readonly string[] Stages =
        ["bsp", "content", "collision", "sample", "areas", "connect", "merge", "ladders", "hiding", "encounters", "sniper", "visibility", "occupy", "quality", "optimize", "validate", "save"];

    /// <summary>False for blank lines, text that is not JSON, JSON that is not an object, and objects without a string "t".</summary>
    public static bool TryParse(string? line, out CoreMessage message)
    {
        message = null!;
        if (string.IsNullOrWhiteSpace(line)) return false;
        try
        {
            using var doc = JsonDocument.Parse(line);
            var e = doc.RootElement;
            string? t = J.Str(e, "t");
            if (t is null) return false;
            message = t switch
            {
                "start" => new StartMsg(J.Str(e, "command") ?? "", J.Str(e, "version") ?? "", (int)J.Long(e, "threads")),
                "log" => new LogMsg(J.Str(e, "level") ?? "info", J.Str(e, "msg") ?? ""),
                "progress" => new ProgressMsg(J.Str(e, "stage") ?? "", J.Dbl(e, "done"), J.Dbl(e, "total"), J.Long(e, "areas"),
                    J.Long(e, "connections"), J.Dbl(e, "elapsed"), J.Long(e, "memory")),
                "stage" => new StageMsg(J.Str(e, "stage") ?? "", J.Dbl(e, "seconds")),
                "summary" => new SummaryMsg(SummaryData.FromJson(e)),
                "end" => new EndMsg(J.Str(e, "status") ?? "failed", J.Str(e, "error"), J.Dbl(e, "seconds")),
                _ => new UnknownMsg(t),
            };
            return true;
        }
        catch (JsonException) { return false; }
    }
}
