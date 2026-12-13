using System.Text.Json;

namespace NavMaker.App.Services;

/// <summary>User preferences, JSON in %AppData%\NavMaker (or NAVMAKER_HOME, or the folder given: tests always give one).</summary>
public sealed class AppSettings
{
    public string? CorePath { get; set; }
    public string Language { get; set; } = "en";
    public List<string> RecentFiles { get; set; } = new();
    public string? LastGame { get; set; }
    public int Threads { get; set; }
    public bool Quick { get; set; }
    /// <summary>Settings the user changed, per game: name to value text.</summary>
    public Dictionary<string, Dictionary<string, string>> Overrides { get; set; } = new();
}

public sealed class SettingsStore(string? directory = null)
{
    private static readonly JsonSerializerOptions Json = new() { WriteIndented = true };

    public string Directory { get; } = directory
        ?? Environment.GetEnvironmentVariable("NAVMAKER_HOME")
        ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "NavMaker");

    private string FilePath => Path.Combine(Directory, "settings.json");

    public AppSettings Load()
    {
        try { return JsonSerializer.Deserialize<AppSettings>(File.ReadAllText(FilePath)) ?? new(); }
        catch (Exception ex) when (ex is IOException or JsonException or UnauthorizedAccessException) { return new(); }
    }

    /// <summary>Written through a temporary name so a crash cannot leave a half file.</summary>
    public void Save(AppSettings s)
    {
        try
        {
            System.IO.Directory.CreateDirectory(Directory);
            string tmp = FilePath + ".tmp";
            File.WriteAllText(tmp, JsonSerializer.Serialize(s, Json));
            File.Move(tmp, FilePath, true);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { /* settings are a convenience: never fail the run */ }
    }
}
