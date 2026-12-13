using NavMaker.App.Services;

namespace NavMaker.App.Tests;

public class ContractTests
{
    private static CoreMessage P(string line) { Assert.True(Contract.TryParse(line, out var m), line); return m; }

    [Fact]
    public void Start() => Assert.Equal(new StartMsg("generate", "0.1.0", 12), P("""{"t":"start","command":"generate","version":"0.1.0","threads":12}"""));

    [Fact]
    public void LogLevels() { var m = Assert.IsType<LogMsg>(P("""{"t":"log","level":"warn","msg":"héllo \"x\""}""")); Assert.Equal("warn", m.Level); Assert.Equal("héllo \"x\"", m.Text); }

    [Fact]
    public void Progress()
    {
        var m = Assert.IsType<ProgressMsg>(P("""{"t":"progress","stage":"sample","done":1200,"total":0,"areas":5,"connections":7,"elapsed":1.25,"memory":104857600}"""));
        Assert.Equal(("sample", 1200d, 0d, 5L, 7L, 1.25, 104857600L), (m.Stage, m.Done, m.Total, m.Areas, m.Connections, m.Elapsed, m.Memory));
    }

    [Fact]
    public void StageAndEnd()
    {
        Assert.Equal(new StageMsg("sample", 3.1), P("""{"t":"stage","stage":"sample","seconds":3.1}"""));
        Assert.Equal(new EndMsg("failed", "boom", 2), P("""{"t":"end","status":"failed","error":"boom","seconds":2}"""));
        Assert.Null(Assert.IsType<EndMsg>(P("""{"t":"end","status":"ok","seconds":1}""")).Error);
    }

    [Fact]
    public void Summary()
    {
        var s = Assert.IsType<SummaryMsg>(P("""{"t":"summary","output":"a.nav","areas":10,"connections":20,"ladders":1,"components":2,"largestComponent":9,"walkableArea":100.5,"coveredArea":50.25,"propsMissing":3,"issuesByKind":{"isolated":2},"issuesBySeverity":{"critical":1},"changesByKind":{"merge":4}}""")).Data;
        Assert.Equal(10, s.Areas); Assert.Equal(2, s.IssuesByKind["isolated"]); Assert.Equal(4, s.ChangesByKind["merge"]); Assert.Equal(0.5, s.Coverage!.Value, 3);
    }

    [Fact] public void ZeroWalkableAreaGivesNoCoverage() => Assert.Null(Assert.IsType<SummaryMsg>(P("""{"t":"summary","areas":1}""")).Data.Coverage);

    [Fact] public void UnknownTypeIsKept() => Assert.Equal(new UnknownMsg("future"), P("""{"t":"future","a":1}"""));

    [Fact]
    public void UnknownFieldsAreIgnored() => Assert.IsType<LogMsg>(P("""{"t":"log","level":"info","msg":"x","extra":{"deep":[1,2]},"more":null}"""));

    [Theory]
    [InlineData("")] [InlineData("   ")] [InlineData("not json")] [InlineData("{")] [InlineData("[1,2]")] [InlineData("42")]
    [InlineData("""{"msg":"no t"}""")] [InlineData("""{"t":5}""")] [InlineData("""{"t":"log","msg":""")]
    public void BrokenLinesAreRejectedWithoutThrowing(string line) => Assert.False(Contract.TryParse(line, out _));

    [Fact] public void WrongTypedFieldsFallBackToDefaults() { var m = Assert.IsType<ProgressMsg>(P("""{"t":"progress","stage":3,"done":"x","areas":"many"}""")); Assert.Equal("", m.Stage); Assert.Equal(0, m.Areas); }

    [Fact]
    public void ArgumentsFollowTheContract()
    {
        var sets = new[] { new KeyValuePair<string, string>("slope_limit", "0.65") };
        Assert.Equal(["generate", "m.bsp", "-o", "o.nav", "--analyze", "--force", "--game", "gmod", "--set", "slope_limit=0.65", "--threads", "4", "--report", "r.json"],
            CoreArgs.Generate("m.bsp", "gmod", "o.nav", true, true, sets, 4, "r.json"));
        Assert.Equal(["optimize", "a.nav", "--bsp", "m.bsp", "--dry-run", "--skip", "merge", "--game", "tf2"], CoreArgs.Optimize("a.nav", "m.bsp", null, false, "tf2", [], ["merge"], 0, null));
        Assert.DoesNotContain("--force", CoreArgs.Optimize("a.nav", "m.bsp", "o.nav", false, "tf2", [], [], 0, null));
        Assert.Equal(["view", "m.bsp", "--nav", "a.nav", "--nav", "b.nav", "-o", "v.nmview"], CoreArgs.View("m.bsp", ["a.nav", "b.nav"], "v.nmview"));
    }

    [Fact]
    public void GamesAndDefaultsReadersAcceptTheShapesWeKnow()
    {
        var g = GameList.ParseGames("""{"t":"game","id":"gmod","name":"Garry's Mod","path":"C:/x"}""" + "\n" + """{"t":"end","status":"ok"}""" + "\nplain text\n");
        Assert.Single(g); Assert.Equal("gmod", g[0].Id);
        Assert.Equal(2, GameList.ParseGames("""{"games":[{"id":"a"},{"id":"b","name":"B"}]}""").Count);
        var d = GameList.ParseDefaults("""{"t":"defaults","game":"gmod","navVersion":"16.0","settings":{"step_size":25,"slope_limit":0.7,"hiding_spots":true}}""");
        Assert.Equal("16.0", d.NavVersion); Assert.Equal([SettingKind.Int, SettingKind.Float, SettingKind.Bool], d.Settings.Select(s => s.Kind));
        Assert.Equal(2, GameList.ParseDefaults("""{"t":"defaults","settings":[{"name":"a","value":1},{"name":"b","value":false}]}""").Settings.Count);
        Assert.Empty(GameList.ParseDefaults("garbage").Settings);
        var spec = GameList.ParseDefaults("{\"t\":\"defaults\",\"game\":\"gmod\",\"version\":16,\"subversion\":0,\"settings\":{\"step_size\":25}}\n{\"t\":\"end\",\"status\":\"ok\"}");
        Assert.Equal("16.0", spec.NavVersion); Assert.Single(spec.Settings);
    }
}
