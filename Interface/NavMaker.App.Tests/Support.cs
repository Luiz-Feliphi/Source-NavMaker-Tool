using Avalonia;
using Avalonia.Headless;
using Avalonia.Headless.XUnit;
using NavMaker.App.Services;
using NavMaker.App.ViewModels;

[assembly: AvaloniaTestApplication(typeof(NavMaker.App.Tests.TestAppBuilder))]
[assembly: AvaloniaTestIsolation(AvaloniaTestIsolationLevel.PerAssembly)]

namespace NavMaker.App.Tests;

public static class TestAppBuilder
{
    public static AppBuilder BuildAvaloniaApp() =>
        AppBuilder.Configure<NavMaker.App.App>().UseSkia().WithInterFont().UseHeadless(new AvaloniaHeadlessPlatformOptions { UseHeadlessDrawing = false });
}

internal static class T
{
    public static string FakeExe => Path.Combine(AppContext.BaseDirectory, "NavMaker.FakeCore.exe");

    public static string Temp()
    {
        string d = Path.Combine(Path.GetTempPath(), "navmaker-tests", Guid.NewGuid().ToString("N")); Directory.CreateDirectory(d); return d;
    }

    /// <summary>A view model wired to the fake core with its own, throw-away settings folder (never the user's AppData).</summary>
    public static (MainViewModel vm, string dir) Main(string bspName = "map.bsp", TimeSpan? kill = null)
    {
        string dir = Temp();
        var store = new SettingsStore(Path.Combine(dir, "settings"));
        var s = store.Load(); s.CorePath = FakeExe; store.Save(s);
        var vm = new MainViewModel(store, useTimer: false, killAfter: kill);
        File.WriteAllText(Path.Combine(dir, bspName), "bsp");
        vm.BspPath = Path.Combine(dir, bspName);
        return (vm, dir);
    }

    public static string Scratch => Environment.GetEnvironmentVariable("NAVMAKER_SHOTS") ?? Path.Combine(Path.GetTempPath(), "navmaker-shots");
}
