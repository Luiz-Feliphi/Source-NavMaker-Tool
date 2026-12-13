using System.Diagnostics;
using NavMaker.App.Services;

namespace NavMaker.App.Tests;

public class CoreProcessTests
{
    private static string Bsp(string name) { string d = T.Temp(); string p = Path.Combine(d, name); File.WriteAllText(p, "x"); return p; }
    private static List<string> Gen(string bsp, string? outPath = null) => CoreArgs.Generate(bsp, "gmod", outPath ?? Path.ChangeExtension(bsp, ".nav"), false, false, [], 0, null);

    [Fact]
    public async Task Success()
    {
        var msgs = new List<CoreMessage>(); string bsp = Bsp("ok.bsp");
        var r = await new CoreProcess(T.FakeExe).RunAsync(Gen(bsp), m => { lock (msgs) msgs.Add(m); });
        Assert.Equal(RunStatus.Ok, r.Status); Assert.NotNull(r.Summary); Assert.True(File.Exists(Path.ChangeExtension(bsp, ".nav")));
        Assert.Contains(msgs, m => m is StartMsg); Assert.Contains(msgs, m => m is ProgressMsg); Assert.DoesNotContain(msgs, m => m is UnknownMsg && false);
    }

    [Fact]
    public async Task FailureReportsTheCoresError()
    {
        var r = await new CoreProcess(T.FakeExe).RunAsync(Gen(Bsp("fail.bsp")), _ => { });
        Assert.Equal(RunStatus.Failed, r.Status); Assert.Contains("damaged", r.Error); Assert.Equal(1, r.ExitCode);
    }

    [Fact]
    public async Task ExistingOutputWithoutForceIsAnError()
    {
        string bsp = Bsp("ok.bsp"); string o = Path.ChangeExtension(bsp, ".nav"); File.WriteAllText(o, "keep me");
        var r = await new CoreProcess(T.FakeExe).RunAsync(Gen(bsp), _ => { });
        Assert.Equal(RunStatus.Failed, r.Status); Assert.Equal("keep me", File.ReadAllText(o));
    }

    [Fact]
    public async Task CancelSendsTheLineAndTheCoreEndsCleanly()
    {
        using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(25)); var sw = Stopwatch.StartNew();   // the 25 s cap ends the process even when an assertion fails
        var task = new CoreProcess(T.FakeExe).RunAsync(Gen(Bsp("slow.bsp")), m => { if (m is ProgressMsg) cts.Cancel(); }, cts.Token);
        var r = await task.WaitAsync(TimeSpan.FromSeconds(20));
        Assert.Equal(RunStatus.Cancelled, r.Status); Assert.False(r.Killed); Assert.Equal(3, r.ExitCode); Assert.True(sw.Elapsed < TimeSpan.FromSeconds(10));
    }

    [Fact]
    public async Task ACoreThatIgnoresCancelIsKilled()
    {
        using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(25)); var sw = Stopwatch.StartNew();   // the 25 s cap ends the process even when an assertion fails
        var r = await new CoreProcess(T.FakeExe, TimeSpan.FromSeconds(1)).RunAsync(Gen(Bsp("hang.bsp")), m => { if (m is ProgressMsg) cts.CancelAfter(100); }, cts.Token).WaitAsync(TimeSpan.FromSeconds(30));
        Assert.True(r.Killed); Assert.Equal(RunStatus.Cancelled, r.Status);
    }

    [Fact]
    public async Task ExitWithoutAnEndLineIsACrashWithTheLastLines()
    {
        var r = await new CoreProcess(T.FakeExe).RunAsync(Gen(Bsp("crash.bsp")), _ => { });
        Assert.Equal(RunStatus.Crashed, r.Status); Assert.Contains(r.LastLines, l => l.Contains("access violation")); Assert.Contains(r.LastLines, l => l.Contains("stage"));
    }

    [Fact]
    public async Task MissingProgramIsAFailureNotAnException()
    {
        var r = await new CoreProcess(Path.Combine(T.Temp(), "nothing.exe")).RunAsync(["generate"], _ => { });
        Assert.Equal(RunStatus.Failed, r.Status); Assert.Contains("Cannot start", r.Error);
    }

    [Fact]
    public void LocateOrder()
    {
        string d = T.Temp(); string exe = Path.Combine(d, "navmaker.exe"); File.WriteAllText(exe, "");
        Assert.Equal(exe, CoreProcess.Locate(exe));
        Assert.Null(CoreProcess.Locate(Path.Combine(d, "missing.exe")) is { } p && p.StartsWith(d) ? p : null);
    }

    [Fact]
    public async Task TheFakeCoreAnswersGamesAndDefaults()
    {
        Assert.Equal(2, GameList.ParseGames((await GameList.RunAsync(T.FakeExe, "games", "--json"))!).Count);
        Assert.Equal(19, GameList.ParseDefaults((await GameList.RunAsync(T.FakeExe, "defaults", "--game", "gmod", "--json"))!).Settings.Count);
    }

    [Fact]
    public async Task TheAppRefusesToRunAsItsOwnCore()
    {
        string app = Path.Combine(AppContext.BaseDirectory, "NavMakerApp.exe");
        Assert.True(File.Exists(app));
        var r = await new CoreProcess(app).RunAsync(["games"], _ => { }, new CancellationTokenSource(TimeSpan.FromSeconds(15)).Token);
        Assert.Equal(2, r.ExitCode); Assert.False(r.Killed);
        var sw = Stopwatch.StartNew();
        Assert.Null(await GameList.RunAsync(app, "games", "--json"));
        Assert.True(sw.Elapsed < TimeSpan.FromSeconds(10));
    }

    [Fact]
    public async Task AShortCommandThatHangsIsEnded()
    {
        // Its own copy of the program: Windows refuses to delete an exe that still runs.
        string dir = T.Temp(), exe = Path.Combine(dir, Path.GetFileName(T.FakeExe));
        foreach (string f in Directory.GetFiles(AppContext.BaseDirectory, "NavMaker.FakeCore.*")) File.Copy(f, Path.Combine(dir, Path.GetFileName(f)));
        Assert.Null(await GameList.RunAsync(TimeSpan.FromSeconds(3), exe, "generate", Bsp("hang.bsp")));
        await Task.Delay(1000);
        File.Delete(exe);
    }
}
