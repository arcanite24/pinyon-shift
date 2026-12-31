using System.Text.Json;
using System.Text.RegularExpressions;
using Avalonia.Controls;
using Avalonia.Interactivity;

namespace PinyonShift.Launcher.Desktop;

// Native ForzaTech settings read/written directly from data/config/pinyon_shift.toml
// so binary releases work instantaneously without Python installed. Preserves every
// unrelated TOML key verbatim and keeps a backup for Reset/Restore.
public partial class MainWindow
{
    private const string InGameHint = "Everything else is in the game: press F6 while playing.";
    private JsonElement? _hardware;
    private bool _loadingSettings;

    private string ConfigPath =>
        Path.Combine(_installation?.StateRoot ?? "", "config", "pinyon_shift.toml");

    private string ConfigBackupPath =>
        Path.Combine(_installation?.StateRoot ?? "", "config", "pinyon_shift.toml.bak");

    private async Task<JsonElement?> HardwareAsync()
    {
        if (_hardware is not null || _installation is null) return _hardware;
        if (!File.Exists(Path.Combine(_installation.Root, "tools", "pinyon.py"))) return null;
        var result = await _installation.RunJsonAsync(["hardware"]);
        if (result.Succeeded) _hardware = result.Json;
        return _hardware;
    }

    private async Task LoadSettingsAsync()
    {
        GraphicsStatusText.Text = InGameHint;
        LoadSettingsFromToml();
        await ShowHardwareCheckAsync();
    }

    private static string SelectedTag(ComboBox box, string fallback) =>
        (box.SelectedItem as ComboBoxItem)?.Tag?.ToString() ?? fallback;

    private static void SelectTag(ComboBox box, string value) =>
        box.SelectedItem = box.Items.OfType<ComboBoxItem>()
            .FirstOrDefault(item => string.Equals(item.Tag?.ToString(), value, StringComparison.OrdinalIgnoreCase))
            ?? box.SelectedItem;

    private static Dictionary<string, string> ReadTomlFlat(string path)
    {
        var map = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        if (!File.Exists(path)) return map;
        try
        {
            foreach (var raw in File.ReadAllLines(path))
            {
                var line = raw.Trim();
                if (line.Length == 0 || line.StartsWith('#') || line.StartsWith('[')) continue;
                var eq = line.IndexOf('=');
                if (eq <= 0) continue;
                var key = line[..eq].Trim();
                var val = line[(eq + 1)..].Trim();
                var hash = val.IndexOf('#');
                if (hash >= 0 && !val.StartsWith('"')) val = val[..hash].Trim();
                map[key] = val.Trim('"');
            }
        }
        catch (IOException) { }
        return map;
    }

    private static void WriteTomlUpdates(string path, IReadOnlyDictionary<string, string> updates)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        var lines = File.Exists(path) ? File.ReadAllLines(path).ToList() : new List<string>();
        var remaining = new Dictionary<string, string>(updates, StringComparer.OrdinalIgnoreCase);
        for (var i = 0; i < lines.Count; i++)
        {
            var trimmed = lines[i].TrimStart();
            if (trimmed.Length == 0 || trimmed.StartsWith('#') || trimmed.StartsWith('[')) continue;
            var eq = trimmed.IndexOf('=');
            if (eq <= 0) continue;
            var key = trimmed[..eq].Trim();
            if (!remaining.Remove(key, out var rawVal)) continue;
            lines[i] = $"{key} = {rawVal}";
        }
        foreach (var (key, rawVal) in remaining)
            lines.Add($"{key} = {rawVal}");
        var temp = path + ".tmp";
        File.WriteAllLines(temp, lines);
        File.Move(temp, path, overwrite: true);
    }

    private void LoadSettingsFromToml()
    {
        if (_installation is null) return;
        _loadingSettings = true;
        try
        {
            var map = ReadTomlFlat(ConfigPath);
            string Get(string key, string fallback) =>
                map.TryGetValue(key, out var v) && v.Length > 0 ? v : fallback;
            bool GetBool(string key, bool fallback) =>
                map.TryGetValue(key, out var v) ? !string.Equals(v, "false", StringComparison.OrdinalIgnoreCase) : fallback;

            SelectTag(RendererCombo, Get("pinyon_shift_native_renderer", "native"));
            SelectTag(QualityCombo, Get("pinyon_shift_native_renderer_quality", "4"));
            var tw = Get("pinyon_shift_native_target_width", "0");
            var th = Get("pinyon_shift_native_target_height", "0");
            SelectTag(TargetResCombo, tw is "1920" or "2560" or "3840" && th is "1080" or "1440" or "2160"
                ? $"{tw}x{th}" : "desktop");
            var fs = GetBool("fullscreen", true);
            var borderless = GetBool("present_borderless", true);
            SelectTag(DisplayModeCombo, fs ? (borderless ? "borderless" : "fullscreen") : "windowed");
            SelectTag(VsyncModeCombo, Get("present_vsync_mode", GetBool("vsync", false) ? "on" : "off"));
            SelectTag(OutputScalingCombo, Get("present_effect", "bilinear"));
            SelectTag(FpsLimitCombo, Get("host_present_fps_limit", "0"));
            NativeAudioCheck.IsChecked = GetBool("pinyon_shift_native_audio", true);
            TreasureMapCheck.IsChecked = GetBool("treasure_map", true);
            UpdateResolutionLine();
        }
        finally { _loadingSettings = false; }
    }

    private Dictionary<string, string> BuildTomlUpdates()
    {
        var renderer = SelectedTag(RendererCombo, "native");
        var quality = SelectedTag(QualityCombo, "4");
        var resTag = SelectedTag(TargetResCombo, "desktop");
        var (tw, th) = resTag.Split('x') is [var ws, var hs] && int.TryParse(ws, out _) && int.TryParse(hs, out _)
            ? (ws, hs) : ("0", "0");
        var mode = SelectedTag(DisplayModeCombo, "borderless");
        var fs = mode != "windowed";
        var borderless = mode == "borderless";
        var vsyncMode = SelectedTag(VsyncModeCombo, "off");
        var vsyncBool = vsyncMode is "on" or "adaptive";
        var upscaler = SelectedTag(OutputScalingCombo, "bilinear");
        var fpsLimit = SelectedTag(FpsLimitCombo, "0");
        return new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase)
        {
            ["pinyon_shift_native_renderer"] = $"\"{renderer}\"",
            ["pinyon_shift_native_renderer_quality"] = quality,
            ["pinyon_shift_native_renderer_bypass_stage"] = "4",
            ["pinyon_shift_native_target_width"] = tw,
            ["pinyon_shift_native_target_height"] = th,
            ["fullscreen"] = fs ? "true" : "false",
            ["present_borderless"] = borderless ? "true" : "false",
            ["present_vsync_mode"] = $"\"{vsyncMode}\"",
            ["vsync"] = vsyncBool ? "true" : "false",
            ["present_effect"] = $"\"{upscaler}\"",
            ["host_present_fps_limit"] = fpsLimit,
            ["pinyon_shift_native_audio"] = NativeAudioCheck.IsChecked == true ? "true" : "false",
            ["treasure_map"] = TreasureMapCheck.IsChecked == true ? "true" : "false",
        };
    }

    private void GraphicsChoice_Changed(object? sender, SelectionChangedEventArgs e)
    {
        if (!_loadingSettings) UpdateResolutionLine();
    }

    private void UpdateResolutionLine()
    {
        if (ResolutionLineText is null) return;
        var renderer = SelectedTag(RendererCombo, "native") == "native" ? "Native ForzaTech" : "Xenos";
        var quality = SelectedTag(QualityCombo, "4") switch
        {
            "0" => "Low",
            "1" => "Medium",
            "2" => "High",
            "3" => "Ultra",
            "5" => "Custom",
            "6" => "Next-Gen",
            "7" => "Retail Next-Gen",
            _ => "Retail Pure",
        };
        var res = SelectedTag(TargetResCombo, "desktop") switch
        {
            "1920x1080" => "1080p", "2560x1440" => "1440p", "3840x2160" => "4K", _ => "Desktop native",
        };
        var vsync = SelectedTag(VsyncModeCombo, "off");
        var fps = SelectedTag(FpsLimitCombo, "0");
        ResolutionLineText.Text = $"{renderer} · {quality} · {res} · VSync {vsync}"
            + (fps == "0" ? " · Unlocked FPS" : $" · {fps} FPS cap");
    }

    private async Task ShowHardwareCheckAsync()
    {
        HardwareWarningText.IsVisible = DriverPageButton.IsVisible = false;
        UseRecommendedButton.IsEnabled = false;
        var hardware = await HardwareAsync();
        if (hardware is not { } json)
        {
            HardwareText.Text = "Vulkan 1.3 GPU recommended. Defaults use Native ForzaTech (Retail Pure).";
            RecommendationText.Text = "";
            return;
        }
        HardwareText.Text = json.TryGetProperty("description", out var description) ? description.GetString() : "";
        if (json.TryGetProperty("recommendation", out var recommendation))
        {
            if (recommendation.TryGetProperty("warning", out var warning) && warning.ValueKind == JsonValueKind.String)
            {
                HardwareWarningText.Text = warning.GetString();
                HardwareWarningText.IsVisible = true;
                DriverPageButton.IsVisible = json.TryGetProperty("driver_page", out var page)
                    && page.ValueKind == JsonValueKind.String;
                DriverPageButton.Content = Installation.IsMac
                    ? "Open the troubleshooting guide" : "Open the driver download page";
            }
            RecommendationText.Text = "Recommended: Native ForzaTech · Retail Pure (matches retail Xbox 360 look).";
            UseRecommendedButton.IsEnabled = true;
        }
    }

    private void DriverPage_Click(object? sender, RoutedEventArgs e)
    {
        if (_hardware is { } json && json.TryGetProperty("driver_page", out var page) &&
            page.GetString() is { } url && url.StartsWith("https://", StringComparison.Ordinal))
            Installation.Open(url);
    }

    private void UseRecommended_Click(object? sender, RoutedEventArgs e)
    {
        _loadingSettings = true;
        try
        {
            SelectTag(RendererCombo, "native");
            SelectTag(QualityCombo, "4");
            SelectTag(TargetResCombo, "desktop");
            SelectTag(DisplayModeCombo, "borderless");
            SelectTag(VsyncModeCombo, "off");
            SelectTag(FpsLimitCombo, "0");
            NativeAudioCheck.IsChecked = true;
        }
        finally { _loadingSettings = false; }
        UpdateResolutionLine();
        GraphicsStatusText.Text = "Recommended Native ForzaTech defaults selected. Click Save to apply.";
    }

    private void SaveGraphics_Click(object? sender, RoutedEventArgs e)
    {
        if (_installation is null) return;
        try
        {
            WriteTomlUpdates(ConfigPath, BuildTomlUpdates());
            ShowPanel(Panel.None);
            UpdateSummary();
            StatusText.Text = "Settings saved. They apply at the next start.";
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            GraphicsStatusText.Text = $"Could not save settings: {error.Message}";
        }
    }

    private void CloseGraphics_Click(object? sender, RoutedEventArgs e) => ShowPanel(Panel.None);

    private async void ResetGraphics_Click(object? sender, RoutedEventArgs e)
    {
        if (_installation is null) return;
        if (await Dialog.AskAsync(this, "Reset runtime settings",
                "Reset Pinyon Shift settings to Native ForzaTech defaults? Your current pinyon_shift.toml will be backed up first.",
                "Reset", "Cancel") != "Reset")
            return;
        try
        {
            if (File.Exists(ConfigPath)) File.Copy(ConfigPath, ConfigBackupPath, overwrite: true);
            UseRecommended_Click(null, new RoutedEventArgs());
            WriteTomlUpdates(ConfigPath, BuildTomlUpdates());
            GraphicsStatusText.Text = "Reset to Native ForzaTech defaults (backup saved).";
            UpdateSummary();
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            GraphicsStatusText.Text = $"Reset failed: {error.Message}";
        }
    }

    private void RestoreGraphics_Click(object? sender, RoutedEventArgs e)
    {
        if (_installation is null || !File.Exists(ConfigBackupPath))
        {
            GraphicsStatusText.Text = "No settings backup found.";
            return;
        }
        try
        {
            File.Copy(ConfigBackupPath, ConfigPath, overwrite: true);
            LoadSettingsFromToml();
            GraphicsStatusText.Text = "Backup restored. Applies at the next start.";
            UpdateSummary();
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            GraphicsStatusText.Text = $"Restore failed: {error.Message}";
        }
    }
}
