using System.ComponentModel;
using Avalonia.Data;
using Avalonia.Data.Core;
using Avalonia.Markup.Xaml.MarkupExtensions;
using Avalonia.Markup.Xaml;

namespace NavMaker.App.Services;

/// <summary>The one string table. English is the source; Brazilian Portuguese falls back to English per key.</summary>
public sealed class Loc : INotifyPropertyChanged
{
    public static Loc Instance { get; } = new();
    public static readonly string[] Languages = ["en", "pt-BR"];
    private string _lang = "en";

    public Loc() => ApplyCulture();

    /// <summary>Numbers and dates follow the interface language, not the machine's, so "0.7" and "0,7" never mix.</summary>
    private void ApplyCulture()
    {
        var c = System.Globalization.CultureInfo.GetCultureInfo(_lang == "pt-BR" ? "pt-BR" : "en-US");
        System.Globalization.CultureInfo.DefaultThreadCurrentCulture = c; System.Globalization.CultureInfo.CurrentCulture = c;
    }

    public event PropertyChangedEventHandler? PropertyChanged;

    public string Language
    {
        get => _lang;
        set { if (_lang == value) return; _lang = value; ApplyCulture(); PropertyChanged?.Invoke(this, new(nameof(Language))); PropertyChanged?.Invoke(this, new("Item[]")); PropertyChanged?.Invoke(this, new(string.Empty)); }
    }

    public string this[string key] => Get(_lang, key);

    public static string Get(string lang, string key) =>
        (lang == "pt-BR" && Strings.Pt.TryGetValue(key, out var p) ? p : Strings.En.TryGetValue(key, out var e) ? e : key);

    public static bool Has(string key) => Strings.En.ContainsKey(key);

    public static string T(string key) => Instance[key];

    public static string T(string key, params object[] args) => string.Format(System.Globalization.CultureInfo.CurrentCulture, Instance[key], args);
}

/// <summary>XAML: Text="{loc:Tr some.key}". Binds to Loc.Language (a named property, which Avalonia reliably tracks) so every
/// label is re-read when the language changes.</summary>
public sealed class TrExtension(string key) : MarkupExtension
{
    public string Key { get; set; } = key;

    private sealed class Conv : Avalonia.Data.Converters.IValueConverter
    {
        public static readonly Conv I = new();
        public object? Convert(object? value, Type t, object? p, System.Globalization.CultureInfo c) => Loc.Get(value as string ?? "en", (string)p!);
        public object? ConvertBack(object? value, Type t, object? p, System.Globalization.CultureInfo c) => BindingOperations.DoNothing;
    }

    public override object ProvideValue(IServiceProvider serviceProvider) =>
        new Binding(nameof(Loc.Language)) { Source = Instance, Mode = BindingMode.OneWay, Converter = Conv.I, ConverterParameter = Key };

    private static Loc Instance => Loc.Instance;
}
