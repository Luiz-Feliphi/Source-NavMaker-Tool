using System.Text;
using NavMaker.FakeCore;

// A stand-in for navmaker.exe that follows docs/cli.md. The mode comes from the BSP/NAV file name:
// "fail" ends with status failed, "crash" exits without an end line, "hang" ignores cancel, "slow" runs long but obeys cancel,
// "big" writes a 2 million triangle, 20 thousand area view. Anything else finishes quickly.
System.Globalization.CultureInfo.CurrentCulture = System.Globalization.CultureInfo.InvariantCulture;
Console.OutputEncoding = new UTF8Encoding(false);
var cancel = new ManualResetEventSlim();
if (args.Length == 0) return 2;
string cmd = args[0];
string Opt(string name) { int i = Array.IndexOf(args, name); return i >= 0 && i + 1 < args.Length ? args[i + 1] : ""; }
bool Has(string name) => Array.IndexOf(args, name) >= 0;
string first = args.Length > 1 ? args[1] : "";
string mode = first.ToLowerInvariant();

void Emit(string json) { Console.Out.WriteLine(json); Console.Out.Flush(); }
string Q(string s) => System.Text.Json.JsonSerializer.Serialize(s);

if (cmd == "games")
{
    Emit("""{"t":"game","id":"gmod","name":"Garry's Mod","path":"C:/fake/GarrysMod"}""");
    Emit("""{"t":"game","id":"tf2","name":"Team Fortress 2","path":"C:/fake/tf2"}""");
    return 0;
}
if (cmd == "defaults")
{
    Emit("""{"t":"defaults","game":"gmod","version":16,"subversion":0,"settings":{"step_size":25,"slope_limit":0.7,"slope_tolerance":0.1,"step_height":18,"jump_height":64,"climb_height":200,"death_drop":400,"human_width":32,"human_height":71,"crouch_height":55,"area_max_size":50,"obstacle_tops":false,"jump_connections":true,"extra_seeds":false,"hiding_spots":true,"encounter_spots":true,"sniper_spots":true,"visibility":true,"occupy_times":true}}""");
    Emit("""{"t":"end","status":"ok","seconds":0.01}""");
    return 0;
}

new Thread(() => { string? l; while ((l = Console.In.ReadLine()) is not null) if (l.Trim() == "cancel" && !mode.Contains("hang")) cancel.Set(); }) { IsBackground = true }.Start();
Emit($$"""{"t":"start","command":{{Q(cmd)}},"version":"fake-0.1","threads":4}""");

if (cmd == "view")
{
    int navs = args.Count(a => a == "--nav");
    bool big = mode.Contains("big");
    File.WriteAllBytes(Opt("-o"), FakeScene.Build(big ? 1000 : 40, big ? 141 : 20, navs));
    Emit("""{"t":"end","status":"ok","seconds":0.1}"""); return 0;
}

string[] stages = cmd == "generate" ? ["bsp", "content", "collision", "sample", "areas", "connect", "quality", "save"] : cmd == "analyze" ? ["bsp", "quality"] : ["bsp", "optimize", "validate", "save"];
bool slow = mode.Contains("slow") || mode.Contains("hang");
for (int s = 0; s < stages.Length; s++)
{
    for (int step = 0; step <= 4; step++)
    {
        if (cancel.IsSet) { Emit("""{"t":"end","status":"cancelled","error":"cancelled","seconds":0.2}"""); return 3; }
        Emit($$"""{"t":"progress","stage":"{{stages[s]}}","done":{{step * 25}},"total":100,"areas":{{s * 100 + step}},"connections":{{s * 250}},"elapsed":{{(s * 5 + step) * 0.05:0.00}},"memory":{{104857600 + s * 1000000}}}""");
        Thread.Sleep(slow ? 400 : 15);
    }
    Emit($$"""{"t":"stage","stage":"{{stages[s]}}","seconds":0.25}""");
    Emit($$"""{"t":"log","level":"{{(s == 3 ? "warn" : "info")}}","msg":"stage {{stages[s]}} finished"}""");
    Emit("""{"t":"somethingnew","x":1}""");   // unknown lines must be ignored
    if (mode.Contains("crash") && s == 2) { Console.Error.WriteLine("access violation (fake)"); return 1; }
    if (mode.Contains("fail") && s == 2) { Emit("""{"t":"end","status":"failed","error":"BSP lump is damaged (fake)","seconds":0.3}"""); return 1; }
}
while (mode.Contains("hang")) Thread.Sleep(100);
while (mode.Contains("slow") && !cancel.IsSet) Thread.Sleep(50);
if (cancel.IsSet) { Emit("""{"t":"end","status":"cancelled","error":"cancelled","seconds":0.2}"""); return 3; }

string output = Opt("-o");
if (output.Length > 0)
{
    if (File.Exists(output) && !Has("--force")) { Emit("""{"t":"end","status":"failed","error":"output exists, use --force","seconds":0.1}"""); return 1; }
    File.WriteAllText(output, "NAVFAKE " + cmd);
}
bool dry = Has("--dry-run");
string report = Opt("--report");
const string changes = """[{"kind":"merge","area":12,"other":13,"dir":1,"pos":[250,100,0],"value":0},{"kind":"merge","area":30,"other":31,"dir":1,"pos":[1250,300,0],"value":0},{"kind":"add-link","area":40,"other":60,"dir":0,"pos":[900,900,0],"value":0},{"kind":"remove-duplicate","area":77,"other":78,"pos":[1500,1500,0],"value":0}]""";
if (report.Length > 0)
    File.WriteAllText(report, $$"""
    {"file":"x.nav","bsp":"x.bsp","game":{{Q(Opt("--game"))}},"seconds":1.5,"memory":123456789,"areas":400,"connections":760,"ladders":1,"components":2,"largestComponent":390,
     "walkableArea":16000000,"coveredArea":15200000,"propsMissing":3,"issuesByKind":{"isolated":1,"missing-link":2,"narrow":1,"weird-new-kind":1},"issuesBySeverity":{"critical":1,"high":0,"medium":2,"low":1,"info":1},
     "changesByKind":{"merge":2},"settings":{"step_size":25},
     "issues":[{"kind":"isolated","severity":"critical","area":5,"dir":-1,"pos":[1100,100,0],"value":0},
               {"kind":"missing-link","severity":"medium","area":12,"other":40,"dir":1,"pos":[300,300,0],"value":0,"link":"ok"},
               {"kind":"missing-link","severity":"medium","area":50,"other":51,"dir":1,"pos":[1100,1300,0],"value":0,"link":"too-high"},
               {"kind":"narrow","severity":"low","area":100,"pos":[2000,1500,0],"value":24},
               {"kind":"weird-new-kind","severity":"info","area":120,"pos":[2500,1500,0],"value":1}],
     "changes":{{(dry || cmd == "optimize" ? changes : "[]")}},
     "uncovered":[[3000,3000,0],[3100,3000,0],[3200,3100,0]]}
    """);
Emit($$$"""{"t":"summary","output":{{{Q(output)}}},"areas":400,"connections":760,"ladders":1,"components":2,"largestComponent":390,"walkableArea":16000000,"coveredArea":15200000,"propsMissing":3,"issuesByKind":{"isolated":1},"issuesBySeverity":{"critical":1},"changesByKind":{}}""");
Emit("""{"t":"end","status":"ok","seconds":1.5}""");
return 0;
