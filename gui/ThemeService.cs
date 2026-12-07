using System.IO;
using System.Text.Json;
using System.Windows;
using Microsoft.Win32;

namespace SizeGui;

// Named AppTheme rather than ThemeMode: Window already exposes a ThemeMode
// property in .NET 10, which would shadow the enum inside MainWindow.
public enum AppTheme
{
    System,
    Light,
    Dark,
}

/// <summary>
/// Swaps the palette resource dictionary at runtime. "System" follows the
/// Windows app theme and keeps following it while the app is running.
/// </summary>
public static class ThemeService
{
    public static AppTheme Mode { get; private set; } = AppTheme.System;
    public static bool IsDark { get; private set; } = true;

    /// <summary>Raised after a palette swap, so custom drawing can refresh.</summary>
    public static event Action? Changed;

    public static string ConfigPath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "SizeGui", "settings.json");

    public static void Initialize()
    {
        Mode = LoadMode();
        Apply(notify: false);
        SystemEvents.UserPreferenceChanged += OnSystemPreferenceChanged;
    }

    public static void SetMode(AppTheme mode)
    {
        Mode = mode;
        SaveMode(mode);
        Apply(notify: true);
    }

    /// <summary>
    /// Re-reads the system preference. Called from both the WM_SETTINGCHANGE
    /// hook and SystemEvents, so a theme switch is picked up either way.
    /// </summary>
    public static void RefreshSystemTheme()
    {
        if (Mode != AppTheme.System) return;
        if (SystemPrefersDark() == IsDark) return;
        Apply(notify: true);
    }

    private static void OnSystemPreferenceChanged(object sender, UserPreferenceChangedEventArgs e)
    {
        if (Mode != AppTheme.System) return;
        if (e.Category != UserPreferenceCategory.General &&
            e.Category != UserPreferenceCategory.VisualStyle) return;

        var dispatcher = Application.Current?.Dispatcher;
        dispatcher?.BeginInvoke(RefreshSystemTheme);
    }

    private static void Apply(bool notify)
    {
        IsDark = Mode switch
        {
            AppTheme.Light => false,
            AppTheme.Dark => true,
            _ => SystemPrefersDark(),
        };

        var app = Application.Current;
        if (app is not null)
        {
            var source = new Uri($"Themes/{(IsDark ? "Dark" : "Light")}.xaml", UriKind.Relative);
            var palette = new ResourceDictionary { Source = source };
            app.Resources.MergedDictionaries.Clear();
            app.Resources.MergedDictionaries.Add(palette);
        }

        if (notify) Changed?.Invoke();
    }

    public static bool SystemPrefersDark()
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(
                @"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize");
            return key?.GetValue("AppsUseLightTheme") is int value && value == 0;
        }
        catch
        {
            return true;
        }
    }

    private static AppTheme LoadMode()
    {
        try
        {
            if (!File.Exists(ConfigPath)) return AppTheme.System;
            using var document = JsonDocument.Parse(File.ReadAllText(ConfigPath));
            if (document.RootElement.TryGetProperty("theme", out var element))
            {
                var text = element.GetString();
                if (Enum.TryParse<AppTheme>(text, ignoreCase: true, out var mode)) return mode;
            }
        }
        catch
        {
            // A broken config must never stop the app from starting.
        }
        return AppTheme.System;
    }

    private static void SaveMode(AppTheme mode)
    {
        try
        {
            var directory = Path.GetDirectoryName(ConfigPath);
            if (!string.IsNullOrEmpty(directory)) Directory.CreateDirectory(directory);
            File.WriteAllText(ConfigPath, JsonSerializer.Serialize(new { theme = mode.ToString() }));
        }
        catch
        {
            // Preferences are best effort.
        }
    }
}
