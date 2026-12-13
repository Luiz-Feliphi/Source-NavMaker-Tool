using System.Text;
using NavMaker.App.Services;
using NavMaker.FakeCore;

namespace NavMaker.App.Tests;

public class ReaderTests
{
    private const string Full = """
        {"file":"a.nav","game":"gmod","seconds":2.5,"memory":1000,"areas":3,"future":{"x":1},"issuesBySeverity":{"high":1},
        "issues":[{"kind":"missing-link","severity":"medium","area":12,"other":40,"dir":1,"pos":[1,2,3],"value":0,"link":"ok"},{"kind":"isolated","severity":"nonsense","area":5}],
        "changes":[{"kind":"merge","area":1,"other":2,"dir":1,"pos":[0,0,0],"value":0}],"uncovered":[[1,2,3],[4,5,6]]}
        """;

    [Fact]
    public void ReportFields()
    {
        var r = ReportReader.Parse(Encoding.UTF8.GetBytes(Full));
        Assert.Equal(2, r.Issues.Count); Assert.Equal(Severity.Medium, r.Issues[0].Severity); Assert.Equal(new Vec3(1, 2, 3), r.Issues[0].Pos);
        Assert.Equal(40u, r.Issues[0].Other); Assert.Equal("ok", r.Issues[0].Link);
        Assert.Equal(Severity.Info, r.Issues[1].Severity); Assert.Equal(-1, r.Issues[1].Dir);
        Assert.Single(r.Changes); Assert.Equal(2, r.Uncovered.Count); Assert.Equal(3, r.Summary.Areas);
    }

    [Theory]
    [InlineData(10)] [InlineData(60)] [InlineData(200)]
    public void TruncatedReportIsAnErrorNotACrash(int keep) => Assert.Throws<ReportFormatException>(() => ReportReader.Parse(Encoding.UTF8.GetBytes(Full)[..keep]));

    [Fact] public void ReportThatIsNotAnObject() => Assert.Throws<ReportFormatException>(() => ReportReader.Parse("[1]"u8.ToArray()));

    [Fact] public void MissingReportFileIsAnError() => Assert.Throws<ReportFormatException>(() => ReportReader.Read(Path.Combine(Path.GetTempPath(), "nope-" + Guid.NewGuid() + ".json")));

    [Fact]
    public void ViewFileRoundTrip()
    {
        var d = NmViewReader.Parse(FakeScene.Build(8, 4, 2));
        Assert.Equal(8 * 8 * 2 + 2 + 40 + 20 + 20, d.TriCount); Assert.Equal(2, d.Spawns.Length); Assert.Equal(2, d.Meshes.Count);
        Assert.Equal(new Vec3(4000, 4000, 300), d.Maxs);
        Assert.Equal(1, d.Kind[0]); Assert.Equal(1, d.Walkable[0]); Assert.Equal(0, d.Walkable[8 * 8 * 2]);
        var m = d.Meshes[0]; Assert.Equal(16, m.Areas.Length); Assert.Single(m.Ladders); Assert.Equal(2, m.Areas[0].Links.Length); Assert.True(m.Areas[0].Links[0].TwoWay);
        Assert.Equal(m.Areas[0].Id, m.Areas[m.IndexById[1]].Id);
    }

    [Fact]
    public void ViewFileWithAnUnknownChunkIsStillRead()
    {
        var good = FakeScene.Build(4, 2, 1);
        var extra = good.Concat(Encoding.ASCII.GetBytes("ZZZZ")).Concat(BitConverter.GetBytes(3u)).Concat(new byte[] { 1, 2, 3 }).ToArray();
        Assert.Equal(1, NmViewReader.Parse(extra).Meshes.Count);
    }

    [Fact]
    public void EveryTruncationOfAViewFileIsAnErrorOrAShorterValidFile()
    {
        var good = FakeScene.Build(4, 2, 1); int failures = 0;
        for (int cut = 0; cut < good.Length; cut += 7)
        {
            try { NmViewReader.Parse(good[..cut]); }       // a cut exactly between chunks is a valid, shorter file
            catch (ViewFormatException) { failures++; }
        }
        Assert.True(failures > good.Length / 7 * 0.9);
    }

    [Fact]
    public void LyingCountsAreRejected()
    {
        var b = FakeScene.Build(2, 1, 0); int i = IndexOf(b, "TRIS"); BitConverter.GetBytes(0x7FFFFFFFu).CopyTo(b, i + 8);
        Assert.Throws<ViewFormatException>(() => NmViewReader.Parse(b));
    }

    [Fact] public void WrongMagicAndVersion()
    {
        Assert.Throws<ViewFormatException>(() => NmViewReader.Parse("NOPE\x01\0\0\0"u8.ToArray()));
        Assert.Throws<ViewFormatException>(() => NmViewReader.Parse("NMVW\x09\0\0\0"u8.ToArray()));
    }

    private static int IndexOf(byte[] b, string tag) { var t = Encoding.ASCII.GetBytes(tag); for (int i = 0; i < b.Length - 4; i++) if (b.AsSpan(i, 4).SequenceEqual(t)) return i; return -1; }
}
