using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using NavMaker.App.Services;

namespace NavMaker.App.ViewModels;

/// <summary>One generation setting. The default always comes from the core; units and wording come from the string table.</summary>
public sealed partial class SettingField : ObservableObject
{
    private readonly Action _changed;
    private bool _loading;
    public SettingDef Def { get; }
    public string Name => Def.Name;
    public bool IsBool => Def.Kind == SettingKind.Bool;
    public bool IsNumber => !IsBool;
    public bool IsInt => Def.Kind == SettingKind.Int;
    public string Label => Loc.Has("set." + Name) ? Loc.T("set." + Name) : Name;
    public string Help => Loc.Has("set." + Name + ".help") ? Loc.T("set." + Name + ".help") : "";
    public string Units => Units_.TryGetValue(Name, out var u) ? u : "";
    public string DefaultText { get; }

    [ObservableProperty] private decimal _number;
    [ObservableProperty] private bool _flag;

    public bool IsChanged => IsBool ? Flag != (Def.Default == "true") : Number != Parse(Def.Default);

    /// <summary>Only what is not a game rule: units of the fields the core defines.</summary>
    private static readonly Dictionary<string, string> Units_ = new()
    {
        ["step_size"] = "units", ["slope_limit"] = "normal Z", ["slope_tolerance"] = "normal Z", ["step_height"] = "units",
        ["jump_height"] = "units", ["climb_height"] = "units", ["death_drop"] = "units", ["human_width"] = "units",
        ["human_height"] = "units", ["crouch_height"] = "units", ["area_max_size"] = "steps",
    };

    public SettingField(SettingDef def, Action changed)
    {
        Def = def; _changed = changed; DefaultText = def.Kind == SettingKind.Bool ? (def.Default == "true" ? "on" : "off") : def.Default;
        Reset();
    }

    private static decimal Parse(string s) => decimal.Parse(s, System.Globalization.CultureInfo.InvariantCulture);

    public void Reset() => SetFromText(Def.Default);

    public void SetFromText(string text)
    {
        _loading = true;
        if (IsBool) Flag = text is "true" or "1" or "on"; else Number = decimal.TryParse(text, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var v) ? v : Parse(Def.Default);
        _loading = false;
        OnPropertyChanged(nameof(IsChanged));
    }

    /// <summary>The value as passed to --set.</summary>
    public string ValueText => IsBool ? (Flag ? "true" : "false") : Number.ToString(System.Globalization.CultureInfo.InvariantCulture);

    partial void OnNumberChanged(decimal value) => Edited();
    partial void OnFlagChanged(bool value) => Edited();
    private void Edited() { OnPropertyChanged(nameof(IsChanged)); if (!_loading) _changed(); }

    [RelayCommand] private void ResetThis() { Reset(); _changed(); }
}

public sealed partial class SettingsViewModel : ObservableObject
{
    private readonly SettingsStore _store; private readonly AppSettings _app;
    private bool _bulk;
    private string _game = "";

    public ObservableCollection<SettingField> Numbers { get; } = new();
    public ObservableCollection<SettingField> Flags { get; } = new();
    public string[] ProfileNames => [Loc.T("profile.default"), Loc.T("profile.small"), Loc.T("profile.large"), Loc.T("profile.custom")];
    public const int CustomProfile = 3;
    /// <summary>NPC hull presets: only the fields named here change, everything else keeps the game's default. Approximate sizes the user can edit.</summary>
    private static readonly Dictionary<string, string>[] Presets =
    [
        [],
        new() { ["human_width"] = "16", ["human_height"] = "24", ["crouch_height"] = "24", ["step_height"] = "12" },
        new() { ["human_width"] = "48", ["human_height"] = "96", ["crouch_height"] = "96", ["step_height"] = "24" },
    ];

    [ObservableProperty] private int _profile;
    [ObservableProperty] private string _navVersion = "";
    [ObservableProperty] private string _defaultsError = "";
    [ObservableProperty] private int _threads;
    [ObservableProperty] private bool _optMerge = true, _optDuplicates = true, _optAddLinks = true, _optRemoveLinks = true, _optHeights = true;

    public SettingsViewModel(SettingsStore store, AppSettings app) { _store = store; _app = app; Threads = app.Threads; }

    /// <summary>Loads the defaults the core reports for the game and puts the user's saved changes on top.</summary>
    public void Load(string game, GameDefaults? defaults)
    {
        _game = game; _bulk = true;
        Numbers.Clear(); Flags.Clear();
        DefaultsError = defaults is null || defaults.Settings.Count == 0 ? Loc.T("settings.nodefaults") : "";
        NavVersion = defaults?.NavVersion ?? Loc.T("settings.navversion.unknown");
        _app.Overrides.TryGetValue(game, out var saved);
        foreach (var d in defaults?.Settings ?? [])
        {
            var f = new SettingField(d, OnFieldEdited);
            if (saved is not null && saved.TryGetValue(d.Name, out var v)) f.SetFromText(v);
            (f.IsBool ? Flags : Numbers).Add(f);
        }
        _bulk = false;
        SetProfile(ProfileOfValues());
    }

    private int ProfileOfValues()
    {
        if (!AllFields().Any(f => f.IsChanged)) return 0;
        for (int i = 1; i < Presets.Length; i++)
            if (AllFields().All(f => f.IsChanged == Presets[i].ContainsKey(f.Name) && (!f.IsChanged || f.ValueText == Presets[i][f.Name]))) return i;
        return CustomProfile;
    }

    private void SetProfile(int p) { bool b = _bulk; _bulk = true; Profile = p; _bulk = b; }

    public IEnumerable<SettingField> AllFields() => Numbers.Concat(Flags);

    private void OnFieldEdited()
    {
        if (_bulk) return;
        SetProfile(ProfileOfValues());
        Persist();
    }

    partial void OnProfileChanged(int value)
    {
        if (_bulk || value == CustomProfile) return;
        _bulk = true;
        foreach (var f in AllFields()) { f.Reset(); if (Presets[value].TryGetValue(f.Name, out var v)) f.SetFromText(v); }
        _bulk = false; Persist();
    }

    partial void OnThreadsChanged(int value) { _app.Threads = value; _store.Save(_app); }

    private void Persist()
    {
        if (_game.Length == 0) return;
        _app.Overrides[_game] = AllFields().Where(f => f.IsChanged).ToDictionary(f => f.Name, f => f.ValueText);
        _store.Save(_app);
    }

    [RelayCommand] private void ResetAll() => Profile = 0;

    /// <summary>The changed settings, for --set. Defaults are never sent.</summary>
    public List<KeyValuePair<string, string>> Sets()
    {
        var l = AllFields().Where(f => f.IsChanged).Select(f => new KeyValuePair<string, string>(f.Name, f.ValueText)).ToList();
        return l;
    }

    /// <summary>The optimiser's switches that were turned off, as the change kinds --skip takes.</summary>
    public List<string> OptimiserSkips()
    {
        (bool On, string Kind)[] all = [(OptMerge, "merge"), (OptDuplicates, "remove-duplicate"), (OptAddLinks, "add-link"), (OptRemoveLinks, "remove-link"), (OptHeights, "fix-height")];
        return [.. all.Where(x => !x.On).Select(x => x.Kind)];
    }
}
