using System.Diagnostics;
using System.Text;

namespace NavMaker.App.Services;

public enum RunStatus { Ok, Failed, Cancelled, Crashed }

/// <param name="Killed">The core ignored the cancel line and was killed.</param>
public sealed record CoreResult(RunStatus Status, int ExitCode, string? Error, IReadOnlyList<string> LastLines, SummaryData? Summary, bool Killed);

/// <summary>Runs one navmaker command, turns stdout into messages, and handles cancel, kill and crashes.</summary>
public sealed class CoreProcess(string exePath, TimeSpan? killAfter = null)
{
    /// <summary>Set for every core we start: the app quits at once when it finds it, so it can never start itself in a loop.</summary>
    public const string ChildFlag = "NAVMAKER_CORE_CHILD";

    private readonly TimeSpan _killAfter = killAfter ?? TimeSpan.FromSeconds(5);

    /// <summary>Finds the core: setting, beside the app, then build/main/navmaker.exe above the app folder (development).</summary>
    public static string? Locate(string? configured)
    {
        if (!string.IsNullOrWhiteSpace(configured) && File.Exists(configured)) return configured;
        string beside = Path.Combine(AppContext.BaseDirectory, "navmaker.exe");
        if (File.Exists(beside)) return beside;
        for (var dir = new DirectoryInfo(AppContext.BaseDirectory); dir is not null; dir = dir.Parent)
        {
            string dev = Path.Combine(dir.FullName, "build", "main", "navmaker.exe");
            if (File.Exists(dev)) return dev;
        }
        return null;
    }

    /// <summary>Starts the core with --json appended. onMessage is called on a pool thread, in order.</summary>
    public async Task<CoreResult> RunAsync(IEnumerable<string> args, Action<CoreMessage> onMessage, CancellationToken cancel = default)
    {
        var psi = new ProcessStartInfo(exePath)
        {
            RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true,
            UseShellExecute = false, CreateNoWindow = true,
            StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8,
        };
        psi.Environment[ChildFlag] = "1";
        foreach (string a in args) psi.ArgumentList.Add(a);
        psi.ArgumentList.Add("--json");

        var last = new Queue<string>();
        void Remember(string s) { lock (last) { last.Enqueue(s); if (last.Count > 20) last.Dequeue(); } }
        EndMsg? end = null; SummaryData? summary = null;

        using var p = new Process { StartInfo = psi };
        try { p.Start(); }
        catch (Exception ex) when (ex is System.ComponentModel.Win32Exception or IOException or InvalidOperationException)
        {
            return new CoreResult(RunStatus.Failed, -1, "Cannot start the core: " + ex.Message, [], null, false);
        }

        var outTask = Task.Run(async () =>
        {
            string? line;
            while ((line = await p.StandardOutput.ReadLineAsync()) is not null)
            {
                Remember(line);
                if (Contract.TryParse(line, out var m))
                {
                    if (m is EndMsg e) end = e;
                    if (m is SummaryMsg s) summary = s.Data;
                    onMessage(m);
                }
                else if (line.Length > 0) onMessage(new LogMsg("info", line));   // not part of the contract: keep it visible
            }
        });
        var errTask = Task.Run(async () =>
        {
            string? line;
            while ((line = await p.StandardError.ReadLineAsync()) is not null) { Remember("stderr: " + line); onMessage(new LogMsg("warn", line)); }
        });

        bool killed = false;
        using var reg = cancel.Register(() =>
        {
            try { p.StandardInput.WriteLine("cancel"); p.StandardInput.Flush(); } catch (IOException) { } catch (ObjectDisposedException) { }
            _ = Task.Delay(_killAfter).ContinueWith(_ =>
            {
                try { if (!p.HasExited) { killed = true; p.Kill(true); } } catch (InvalidOperationException) { }
            });
        });

        await p.WaitForExitAsync();
        await Task.WhenAll(outTask, errTask);
        List<string> tail; lock (last) tail = [.. last];
        int code = p.ExitCode;
        if (killed) return new CoreResult(RunStatus.Cancelled, code, "The core did not stop and was ended.", tail, summary, true);
        if (end is null) return new CoreResult(RunStatus.Crashed, code, $"The core stopped unexpectedly (exit code {code}).", tail, summary, false);
        var status = end.Status switch { "ok" => RunStatus.Ok, "cancelled" => RunStatus.Cancelled, _ => RunStatus.Failed };
        return new CoreResult(status, code, end.Error, tail, summary, false);
    }
}
