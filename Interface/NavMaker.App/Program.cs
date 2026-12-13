using Avalonia;
using NavMaker.App.Services;

namespace NavMaker.App;

internal static class Program
{
    [STAThread]
    public static int Main(string[] args) =>
        Environment.GetEnvironmentVariable(CoreProcess.ChildFlag) is null ? BuildAvaloniaApp().StartWithClassicDesktopLifetime(args) : 2;

    public static AppBuilder BuildAvaloniaApp() => AppBuilder.Configure<App>().UsePlatformDetect().WithInterFont().LogToTrace();
}
