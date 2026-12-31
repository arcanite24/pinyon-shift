using Microsoft.Win32;
using System.Collections.ObjectModel;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Text.RegularExpressions;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using PinyonShift.Launcher.Setup;
using PinyonShift.Launcher.Sharing;
using PinyonShift.Launcher.Updates;
using PinyonShift.Launcher.Wheel.Bindings;

namespace PinyonShift.Launcher;

public partial class MainWindow : Window
{
    private readonly ObservableCollection<RouteStep> _steps =
    [
        new("VERIFY", "Verify disc", "", "1"),
        new("EXTRACT", "Extract game", "", "2"),
        new("TU4", "Verify TU4", "", "3"),
        new("READY", "Play", "", "4")
    ];

    // The content area shows one of these at a time.
    private enum View { Setup, Ready, Log, Crash, Graphics, Xb1, Dlc, Android, Radio, Mods }

    private CancellationTokenSource? _cancellation;
    private string? _repositoryRoot;
    private string? _configDir;
    private string? _stateRoot;
    private string? _gameExecutable;
    private string? _archiveExtractor;
    private InstallStatus? _installStatus;
    private StreamWriter? _sessionLog;
    private CrashReport? _pendingReport;
    private bool _busy;
    private bool _canChooseInstallRoot;
    // Set when this launcher keeps everything beside itself (PortableMode); the data folder.
    private string? _portableRoot;
    private readonly bool _portableRequested = PortableMode.IsRequested(
        AppContext.BaseDirectory, Environment.GetCommandLineArgs().Skip(1));
    private readonly List<string> _portableNotes = [];
    private View _panel = View.Setup;
    private View _panelBeforeGraphics = View.Setup;
    private View _panelBeforeDlc = View.Ready;
    private XeStatus? _xe;
    private string _headlineBeforeDlc = "Ready to drive";

    private static readonly string InstallRootPreference = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "PinyonShift", "install-root.txt");

    private static readonly Brush WaitingBrush = new SolidColorBrush(Color.FromRgb(52, 73, 59));
    private static readonly Brush ActiveBrush = new SolidColorBrush(Color.FromRgb(241, 174, 54));
    private static readonly Brush CompleteBrush = new SolidColorBrush(Color.FromRgb(92, 208, 138));
    private static readonly Brush FailedBrush = new SolidColorBrush(Color.FromRgb(225, 110, 95));

    // At 300 % scaling on a 4K screen the work area is about 1280 x 680 DIPs,
    // smaller than the designed size and minimum: the window went off screen
    // and could not be resized (#594). Keep both within the screen; the body
    // scrolls when it no longer fits.
    private void FitToWorkArea()
    {
        var area = SystemParameters.WorkArea;
        if (area.Width <= 0 || area.Height <= 0) return;
        MinWidth = Math.Min(MinWidth, area.Width);
        MinHeight = Math.Min(MinHeight, area.Height);
        if (WindowState != WindowState.Normal) return;
        Width = Math.Min(Width, area.Width);
        Height = Math.Min(Height, area.Height);
        Left = Math.Max(area.Left, Math.Min(Left, area.Right - Width));
        Top = Math.Max(area.Top, Math.Min(Top, area.Bottom - Height));
    }

    public MainWindow()
    {
        // Started from a PowerShell 7 prompt, the launcher inherits its PSModulePath, and the
        // Windows PowerShell it starts then fails to load its own modules (Get-FileHash is "not
        // recognized"). Without the variable each PowerShell builds its default.
        Environment.SetEnvironmentVariable("PSModulePath", null);
        InitializeComponent();
        RouteList.ItemsSource = _steps;
        BuildLocationRun.Text = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "PinyonShift");
        if (_portableRequested)
        {
            BuildLocationPrefixRun.Text = "Portable: ";
            BuildLocationRun.Text = PortableMode.DataRoot(AppContext.BaseDirectory);
            ChooseInstallRootButton.Visibility = Visibility.Collapsed;
        }
        VersionRun.Text = $"Pinyon Shift {typeof(MainWindow).Assembly.GetName().Version?.ToString(3) ?? "dev"}";
        Loaded += MainWindow_Loaded;
        SourceInitialized += (_, _) => FitToWorkArea();
        DpiChanged += (_, _) => FitToWorkArea();
        StateChanged += (_, _) =>
        {
            // A maximized borderless window reaches past the screen edge by the
            // resize border; pad it back in.
            RootBorder.Margin = WindowState == WindowState.Maximized ? new Thickness(7) : new Thickness(0);
            // Two overlapping squares while maximized, one otherwise.
            MaximizeGlyph.Data = Geometry.Parse(WindowState == WindowState.Maximized
                ? "M2.5,0.5 H9.5 V7.5 M0.5,2.5 H7.5 V9.5 H0.5 Z"
                : "M0.5,0.5 H9.5 V9.5 H0.5 Z");
        };
        Closing += (_, _) =>
        {
            CloseWheel();
            _androidShare?.Dispose();
            _cancellation?.Cancel();
            _sessionLog?.Dispose();
        };
    }

    private async void MainWindow_Loaded(object sender, RoutedEventArgs e)
    {
        if (await RunWheelSelfTestIfAskedAsync()) return;
        await InitializeSourceAsync();
        ReportUpdateAndCleanUp();
    }

    private async Task InitializeSourceAsync(string? installRoot = null)
    {
        _busy = true;
        IsEnabled = false;
        try
        {
            var launcherDir = AppContext.BaseDirectory;
            _configDir = GameInstaller.FindConfigDirectory(launcherDir)
                ?? throw new FileNotFoundException(
                    "Keep the config/ folder (supported-dumps.json, supported-title-updates.json) beside the launcher.");
            _repositoryRoot = GameInstaller.FindCheckoutRoot(launcherDir) ?? Path.GetFullPath(launcherDir);
            _archiveExtractor = GameInstaller.FindArchiveExtractor(launcherDir);

            string? preferred = installRoot;
            if (_portableRequested)
            {
                var portableRoot = PortableMode.DataRoot(launcherDir);
                _canChooseInstallRoot = false;
                PortableMode.EnsureWritable(portableRoot);
                foreach (var ignored in PortableMode.ApplyToEnvironment(portableRoot))
                    _portableNotes.Add($"Portable mode ignores {ignored}.");
                _portableRoot = portableRoot;
                preferred = portableRoot;
            }
            else
            {
                var hasEnv = !string.IsNullOrWhiteSpace(Environment.GetEnvironmentVariable("PINYON_SHIFT_STATE_ROOT"))
                             || !string.IsNullOrWhiteSpace(Environment.GetEnvironmentVariable("PINYON_SHIFT_INSTALL_ROOT"));
                _canChooseInstallRoot = !hasEnv && GameInstaller.FindCheckoutRoot(launcherDir) is null;
                if (_canChooseInstallRoot && preferred is null && File.Exists(InstallRootPreference))
                    preferred = (await File.ReadAllTextAsync(InstallRootPreference)).Trim();
            }

            var stateRoot = GameInstaller.ResolveDataRoot(launcherDir, _portableRequested, preferred);
            Directory.CreateDirectory(stateRoot);
            if (installRoot is not null && !_portableRequested)
            {
                Directory.CreateDirectory(Path.GetDirectoryName(InstallRootPreference)!);
                await File.WriteAllTextAsync(InstallRootPreference, Path.GetFullPath(installRoot));
            }
            _installRoot = stateRoot;
            _stateRoot = stateRoot;

            _sessionLog?.Dispose();
            _sessionLog = null;
            StartSessionLog(stateRoot);
            ShowReleaseVersion();
            GraphicsSettingsButton.Visibility = Visibility.Visible;
            Xb1PackButton.Visibility = Visibility.Visible;
            RefreshXb1Panel();
            ShowBuildLocation();
            foreach (var note in _portableNotes) AppendLog(note);
            _portableNotes.Clear();
            AppendLog($"Launcher directory: {launcherDir}");
            AppendLog($"Data folder: {_stateRoot}");
            RefreshInstallState();
            DetectPendingReport();
            UpdatePrimaryButton();
            _ = CheckForUpdateAsync();
        }
        catch (PortableFolderException ex)
        {
            SetFailure("Portable folder is not writable", ex.Message);
        }
        catch (Exception ex)
        {
            SetFailure("Launcher files missing", ex.Message);
        }
        finally
        {
            _busy = false;
            IsEnabled = true;
            UpdatePrimaryButton();
        }
    }

    private void ShowBuildLocation()
    {
        BuildLocationPrefixRun.Text = _portableRoot is null ? "Data folder " : "Portable: ";
        BuildLocationRun.Text = _portableRoot ?? _stateRoot ?? BuildLocationRun.Text;
        ChooseInstallRootButton.Visibility = _portableRoot is null ? Visibility.Visible : Visibility.Collapsed;
    }

    private void ShowReleaseVersion()
    {
        if (ReleaseJson is not { } json || !File.Exists(json)) return;
        try
        {
            using var release = JsonDocument.Parse(File.ReadAllText(json));
            var version = release.RootElement.GetProperty("version").GetString();
            if (!string.IsNullOrWhiteSpace(version))
                VersionRun.Text = $"Pinyon Shift {version}";
        }
        catch (Exception ex) when (ex is IOException or JsonException or KeyNotFoundException or InvalidOperationException) { }
    }

    private async void ChooseInstallRootButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || !_canChooseInstallRoot) return;
        var dialog = new OpenFolderDialog
        {
            Title = "Choose installation folder (existing installations and saves stay in place)",
            Multiselect = false
        };
        if (dialog.ShowDialog(this) == true)
            await InitializeSourceAsync(dialog.FolderName);
    }

    private void BrowseButton_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFileDialog
        {
            Title = "Choose your Forza Horizon (USA, MS-2505) disc image",
            Filter = "Xbox 360 disc image (*.iso)|*.iso|All files (*.*)|*.*",
            CheckFileExists = true,
            Multiselect = false,
            AddToRecent = _portableRoot is null
        };
        if (dialog.ShowDialog(this) == true)
            ApplyDiscSource(dialog.FileName);
    }

    private void BrowseTuButton_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFileDialog
        {
            Title = "Choose Forza Horizon Title Update 4 (tu00000001_00000000 or ZIP)",
            Filter = "Title Update 4 or ZIP (tu00000001_00000000;*.zip)|tu00000001_00000000;*.zip|All files (*.*)|*.*",
            CheckFileExists = true,
            Multiselect = false,
            AddToRecent = _portableRoot is null
        };
        if (dialog.ShowDialog(this) == true)
            ApplyTitleUpdateSource(dialog.FileName);
    }

    private void BrowseFolderButton_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFolderDialog
        {
            Title = "Choose a folder containing your FH1 ISO/disc and Title Update 4",
            Multiselect = false,
            AddToRecent = _portableRoot is null
        };
        if (dialog.ShowDialog(this) == true)
            ScanAndApplyFolder(dialog.FolderName);
    }

    private void ApplyDiscSource(string path)
    {
        IsoPathTextBox.Text = path;
        DiscSourceText.Text = Path.GetFileName(path);
        // Auto-detect sibling TU4 when the user picks an ISO directly.
        if (string.IsNullOrWhiteSpace(TuPathTextBox.Text) && _configDir is not null &&
            Path.GetDirectoryName(path) is { } parent)
        {
            var scan = GameInstaller.ScanFolder(parent, _configDir);
            if (scan.TitleUpdateSource is not null)
                ApplyTitleUpdateSource(scan.TitleUpdateSource, resetView: false);
        }
        UpdateDropHint();
        ResetRoute();
        SetReadyState();
        ShowPanel(View.Setup);
        UpdatePrimaryButton();
    }

    private void ApplyTitleUpdateSource(string path, bool resetView = true)
    {
        TuPathTextBox.Text = path;
        TuSourceText.Text = Path.GetFileName(path);
        UpdateDropHint();
        if (resetView)
        {
            ResetRoute();
            SetReadyState();
            ShowPanel(View.Setup);
            UpdatePrimaryButton();
        }
    }

    private void ScanAndApplyFolder(string folder)
    {
        if (_configDir is null) return;
        var scan = GameInstaller.ScanFolder(folder, _configDir);
        if (scan.DiscSource is not null)
        {
            IsoPathTextBox.Text = scan.DiscSource;
            DiscSourceText.Text = Path.GetFileName(scan.DiscSource);
        }
        if (scan.TitleUpdateSource is not null)
        {
            TuPathTextBox.Text = scan.TitleUpdateSource;
            TuSourceText.Text = Path.GetFileName(scan.TitleUpdateSource);
        }
        foreach (var note in scan.Notes) AppendLog(note);
        UpdateDropHint();
        ResetRoute();
        SetReadyState();
        ShowPanel(View.Setup);
        UpdatePrimaryButton();
    }

    private void UpdateDropHint()
    {
        var hasDisc = !string.IsNullOrWhiteSpace(IsoPathTextBox.Text) || _installStatus?.BaseGameReady == true;
        var hasTu = !string.IsNullOrWhiteSpace(TuPathTextBox.Text) || _installStatus?.TitleUpdateReady == true;
        DropHintText.Text = (hasDisc, hasTu) switch
        {
            (true, true) => "Ready to verify and import Forza Horizon + TU4",
            (true, false) => "Now add Title Update 4 (tu00000001_00000000)",
            (false, true) => "Now add your Forza Horizon (USA, MS-2505) ISO or folder",
            _ => "Drop your FH1 ISO, Title Update 4, or a folder containing both"
        };
    }

    private bool CanAcceptDrop(DragEventArgs e, out string[]? paths)
    {
        paths = null;
        if (_busy || _gameExecutable is not null || _pendingReport is not null ||
            !e.Data.GetDataPresent(DataFormats.FileDrop)) return false;
        if (e.Data.GetData(DataFormats.FileDrop) is not string[] { Length: > 0 } files) return false;
        paths = files.Where(p => File.Exists(p) || Directory.Exists(p)).ToArray();
        return paths.Length > 0;
    }

    private void Window_DragOver(object sender, DragEventArgs e)
    {
        var accepted = CanAcceptDrop(e, out _);
        e.Effects = accepted ? DragDropEffects.Copy : DragDropEffects.None;
        DropOverlay.Visibility = accepted ? Visibility.Visible : Visibility.Collapsed;
        e.Handled = true;
    }

    protected override void OnDragLeave(DragEventArgs e)
    {
        base.OnDragLeave(e);
        DropOverlay.Visibility = Visibility.Collapsed;
    }

    private void Window_Drop(object sender, DragEventArgs e)
    {
        DropOverlay.Visibility = Visibility.Collapsed;
        if (CanAcceptDrop(e, out var files) && files is not null)
        {
            foreach (var file in files)
            {
                if (Directory.Exists(file))
                {
                    if (GameInstaller.LooksLikeExtractedDisc(file)) ApplyDiscSource(file);
                    else ScanAndApplyFolder(file);
                }
                else if (GameInstaller.IsTitleUpdateFile(file)) ApplyTitleUpdateSource(file);
                else ApplyDiscSource(file);
            }
        }
        e.Handled = true;
    }

    private void InputChanged(object sender, RoutedEventArgs e) => UpdatePrimaryButton();

    private async void PrimaryButton_Click(object sender, RoutedEventArgs e)
    {
        if (_pendingReport is not null)
        {
            ReportCrash();
            return;
        }
        if (_gameExecutable is not null && File.Exists(_gameExecutable) && _installStatus?.Ready == true)
        {
            await LaunchGameAsync();
            return;
        }

        if (_busy || _configDir is null || _stateRoot is null) return;

        _busy = true;
        ChooseInstallRootButton.IsEnabled = false;
        GraphicsSettingsButton.IsEnabled = false;
        AndroidButton.IsEnabled = false;
        BrowseButton.IsEnabled = false;
        BrowseTuButton.IsEnabled = false;
        BrowseFolderButton.IsEnabled = false;
        OwnershipCheckBox.IsEnabled = false;
        PrimaryButton.IsEnabled = false;
        _cancellation = new CancellationTokenSource();

        SetPrimaryText("Importing…");
        ShowPanel(View.Log);
        SetProgress(0, "Checking disc image and Title Update 4…");
        HeadlineText.Text = "Importing Forza Horizon";
        SetSubhead("Verifying game files locally. Nothing is compiled or uploaded.");

        try
        {
            var progress = new Progress<InstallProgress>(p =>
            {
                var idx = Array.FindIndex(RouteStep.StageOrder,
                    x => string.Equals(x, p.Stage, StringComparison.OrdinalIgnoreCase));
                if (idx >= 0)
                {
                    for (var i = 0; i < _steps.Count; i++)
                        _steps[i].SetState(
                            i < idx ? StepState.Complete : i == idx ? StepState.Active : StepState.Waiting,
                            WaitingBrush, ActiveBrush, CompleteBrush, FailedBrush);
                }
                SetProgress(Math.Clamp(p.Percent, 0, 100), p.Message);
                AppendLog(p.Message);
            });

            var disc = string.IsNullOrWhiteSpace(IsoPathTextBox.Text) ? null : IsoPathTextBox.Text;
            var tu = string.IsNullOrWhiteSpace(TuPathTextBox.Text) ? null : TuPathTextBox.Text;
            _installStatus = await GameInstaller.InstallAsync(
                disc, tu, _configDir, _stateRoot, _archiveExtractor, progress, _cancellation.Token);
            RefreshInstallState();
            if (_installStatus?.Ready != true)
                throw new InvalidOperationException("Import finished without verified base game and Title Update 4 files.");
            SetComplete();
        }
        catch (OperationCanceledException)
        {
            SetFailure("Import cancelled", "Select your ISO and Title Update 4 to resume.");
        }
        catch (Exception ex)
        {
            SetFailure("Import stopped", ex.Message);
        }
        finally
        {
            _busy = false;
            GraphicsSettingsButton.IsEnabled = true;
            BrowseButton.IsEnabled = true;
            BrowseTuButton.IsEnabled = true;
            BrowseFolderButton.IsEnabled = true;
            OwnershipCheckBox.IsEnabled = true;
            UpdatePrimaryButton();
        }
    }

    private void HandleOutput(string? line)
    {
        if (string.IsNullOrWhiteSpace(line)) return;
        const string prefix = "::pinyon::";
        if (!line.StartsWith(prefix, StringComparison.Ordinal))
        {
            if (line.StartsWith(SetupFailureBanner, StringComparison.Ordinal)) _setupFailurePrinted = true;
            AppendLog(line);
            return;
        }

        try
        {
            var message = JsonSerializer.Deserialize<ProgressMessage>(line[prefix.Length..], new JsonSerializerOptions
            {
                PropertyNameCaseInsensitive = true
            });
            if (message is null) return;
            // Shader preparation runs as the game starts, after the build: it belongs
            // to the Play step, so a prepared game never appears to rebuild (#389).
            var stage = string.Equals(message.Stage, "shaders", StringComparison.OrdinalIgnoreCase)
                ? "play" : message.Stage;
            var index = Array.FindIndex(RouteStep.StageOrder, x =>
                string.Equals(x, stage, StringComparison.OrdinalIgnoreCase));
            if (message.Stage == "shaders")
            {
                HeadlineText.Text = "Preparing graphics";
                SetPrimaryText("Preparing…");
            }
            else if (message.Stage == "play" && _gameExecutable is not null)
            {
                HeadlineText.Text = "Game running";
                SetSubhead("Controller A, Space, or left click. Enter is Start, F6 opens settings.");
                SetPrimaryText("Game running");
            }
            if (index >= 0)
            {
                for (var i = 0; i < _steps.Count; i++)
                    _steps[i].SetState(i < index ? StepState.Complete : i == index ? StepState.Active : StepState.Waiting,
                        WaitingBrush, ActiveBrush, CompleteBrush, FailedBrush);
            }
            if (message.Percent is >= 0 and <= 100)
                SetProgress(message.Percent, message.Message);
            else if (!string.IsNullOrWhiteSpace(message.Message))
                ProgressMessageText.Text = message.Message;
            if (!string.IsNullOrWhiteSpace(message.Message))
                AppendLog(message.Message);
        }
        catch (JsonException)
        {
            AppendLog(line);
        }
    }

    // tools/release-common.ps1 (Format-PinyonFailureRecord) starts its failure report with this line.
    private const string SetupFailureBanner = "==================== SETUP FAILED";
    private bool _setupFailurePrinted;

    // The failed step, exit code, log and first error from .local/logs/setup-error.json. The report
    // is repeated in the log only when the setup output did not already show it, so a lost or
    // interleaved stream still leaves the cause on screen.
    private string DescribeSetupFailure(int exitCode, DateTime startedUtc,
        string reportName = "setup-error.json", string what = "Setup")
    {
        var fallback = $"{what} stopped before completing (exit code {exitCode}). The details above contain the cause.";
        _lastFailureKind = null;
        if (_repositoryRoot is null) return fallback;
        var path = Path.Combine(_repositoryRoot, ".local", "logs", reportName);
        SetupFailure? failure;
        try
        {
            if (!File.Exists(path) || File.GetLastWriteTimeUtc(path) < startedUtc.AddSeconds(-2)) return fallback;
            failure = JsonSerializer.Deserialize<SetupFailure>(File.ReadAllText(path));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        {
            return fallback;
        }
        if (failure is null) return fallback;

        _lastFailureKind = failure.ErrorKind;
        var excerpt = new List<string>();
        if (failure.ErrorExcerpt is { ValueKind: JsonValueKind.Array } lines)
            excerpt.AddRange(lines.EnumerateArray().Select(x => x.ValueKind == JsonValueKind.String ? x.GetString() ?? "" : x.ToString()));
        else if (failure.ErrorExcerpt is { ValueKind: JsonValueKind.String } single)
            excerpt.Add(single.GetString() ?? "");
        var code = failure.ExitCode is { ValueKind: JsonValueKind.Number } number ? number.ToString() : null;

        if (!_setupFailurePrinted)
        {
            AppendLog($"{what} failure report ({path}):");
            if (!string.IsNullOrWhiteSpace(failure.Message)) AppendLog($"Error: {failure.Message}");
            if (!string.IsNullOrWhiteSpace(failure.Step)) AppendLog($"Failed step: {failure.Step}");
            if (code is not null) AppendLog($"Exit code: {code}");
            if (!string.IsNullOrWhiteSpace(failure.BuildLog)) AppendLog($"Full log: {failure.BuildLog}");
            if (excerpt.Count > 0)
            {
                AppendLog("First error from the log:");
                foreach (var line in excerpt) AppendLog("    " + line);
            }
            if (!string.IsNullOrWhiteSpace(failure.Hint)) AppendLog($"What to try: {failure.Hint}");
        }

        var summary = string.IsNullOrWhiteSpace(failure.Step) ? $"{what} stopped" : $"{failure.Step} failed";
        if (code is not null) summary += $" (exit code {code})";
        summary += ". ";
        summary += string.IsNullOrWhiteSpace(failure.Hint)
            ? (excerpt.Count > 0 ? "The first error is shown in the log above." : failure.Message ?? "The details above contain the cause.")
            : failure.Hint;
        return summary;
    }

    private void SetProgress(int percent, string? message)
    {
        BuildProgress.Value = percent;
        ProgressText.Text = $"{percent}%";
        if (!string.IsNullOrWhiteSpace(message))
            ProgressMessageText.Text = message;
    }

    private string ConfiguredSetting(string key, string fallback)
    {
        if (_stateRoot is null) return fallback;
        var config = Path.Combine(_stateRoot, "config", "pinyon_shift.toml");
        if (!File.Exists(config)) return fallback;
        try
        {
            var values = GameConfig.Read(config);
            return values.TryGetValue(key, out var val) && !string.IsNullOrWhiteSpace(val) ? val : fallback;
        }
        catch (IOException) { return fallback; }
    }

    // What the next start uses, in one line under the headline.
    private void UpdateSummary()
    {
        var renderer = ConfiguredSetting("pinyon_shift_native_renderer", "native");
        var quality = ConfiguredSetting("pinyon_shift_native_renderer_quality", "4");
        var mode = ConfiguredSetting("display_mode", "borderless");
        var qualityLabel = quality switch
        {
            "0" => "Low", "1" => "Medium", "2" => "High", "3" => "Ultra", "4" => "Retail Pure", "5" => "Custom", _ => "Retail Pure"
        };
        var rendererLabel = string.Equals(renderer, "xenos", StringComparison.OrdinalIgnoreCase)
            ? "Xenos" : $"Native ForzaTech ({qualityLabel})";
        var modeLabel = mode switch { "fullscreen" => "Fullscreen", "windowed" => "Windowed", _ => "Borderless" };
        SetSubhead($"TU4 · {rendererLabel} · {modeLabel} · F6 opens settings in game" + SyncSummary());
    }

    private void RefreshInstallState()
    {
        _gameExecutable = GameInstaller.FindGameExecutable(AppContext.BaseDirectory);
        _installStatus = _configDir is not null && _stateRoot is not null
            ? GameInstaller.GetStatus(_stateRoot, _configDir) : null;

        if (_installStatus is not null)
        {
            DiscSourceText.Text = _installStatus.BaseGameReady
                ? "Verified ✓"
                : (string.IsNullOrWhiteSpace(IsoPathTextBox.Text) ? "Not selected" : Path.GetFileName(IsoPathTextBox.Text));
            TuSourceText.Text = _installStatus.TitleUpdateReady
                ? "Verified ✓"
                : (string.IsNullOrWhiteSpace(TuPathTextBox.Text) ? "Not selected" : Path.GetFileName(TuPathTextBox.Text));
            TitleUpdateClubCheckBox.IsEnabled = _installStatus.TitleUpdateReady;
            TitleUpdateClubCheckBox.IsChecked = _installStatus.OfflineClubEnabled;
            TitleUpdateStatusText.Text = _installStatus.TitleUpdateReady
                ? "Verified and active. TU4 is required for Pinyon Shift."
                : "Not installed yet. Import tu00000001_00000000 (or its ZIP/folder).";
        }

        if (_gameExecutable is null)
        {
            SetFailure("Game binary missing",
                "Keep pinyon_shift.exe and its DLLs beside the launcher (or build the release preset in a checkout).");
            return;
        }
        if (_installStatus?.Ready == true)
        {
            SetComplete();
            return;
        }
        UpdateDropHint();
        ResetRoute();
        SetReadyState();
    }

    private void DetectExistingBuild() => RefreshInstallState();

    private async Task LaunchGameAsync()
    {
        if (_stateRoot is null || _configDir is null || _gameExecutable is null || _busy) return;
        _busy = true;
        ChooseInstallRootButton.IsEnabled = false;
        GraphicsSettingsButton.IsEnabled = false;
        AndroidButton.IsEnabled = false;
        PrimaryButton.IsEnabled = false;
        SetPrimaryText("Starting…");
        HeadlineText.Text = "Starting";
        SetSubhead("The game opens in its own window.");
        ShowPanel(View.Log);
        SetProgress(50, "Launching Pinyon Shift (Forza Horizon TU4)…");
        ReportProblemButton.IsEnabled = false;

        try
        {
            _cancellation?.Dispose();
            _cancellation = new CancellationTokenSource();
            var status = GameInstaller.GetStatus(_stateRoot, _configDir);
            var startInfo = GameInstaller.CreateGameStartInfo(
                _gameExecutable, _stateRoot, status.GameRoot, status.OfflineClubEnabled);
            StageControllerMappings();
            AppendLog($"Launching {startInfo.FileName}");
            using var game = Process.Start(startInfo)
                ?? throw new InvalidOperationException("Windows could not start pinyon_shift.exe.");
            SetProgress(100, "Game running.");
            HeadlineText.Text = "Driving";
            SetSubhead("Controller A, Space, or left click. Enter is Start, F6 opens settings.");
            SetPrimaryText("Game running");
            await game.WaitForExitAsync(_cancellation.Token);

            if (game.ExitCode == 0)
            {
                AppendLog("The game closed normally.");
                SetComplete();
                return;
            }
            DetectPendingReport();
            if (_pendingReport is null)
                SetFailure("The game stopped",
                    $"pinyon_shift.exe exited with code {game.ExitCode} (0x{unchecked((uint)game.ExitCode):X8}). Logs has the details.");
        }
        catch (OperationCanceledException)
        {
            SetFailure("Launch cancelled", "Click Play to start again.");
        }
        catch (Exception ex)
        {
            SetFailure("The game stopped", ex.Message);
        }
        finally
        {
            _busy = false;
            GraphicsSettingsButton.IsEnabled = true;
            ReportProblemButton.IsEnabled = true;
            UpdatePrimaryButton();
        }
    }

    // Windows PowerShell by its full path. A bare "powershell.exe" is found only through PATH,
    // so a PATH that lost the WindowsPowerShell folder made every setup step fail with
    // "The specified file cannot be found". PowerShell 7 serves when Windows PowerShell is gone.
    private static string PowerShellExecutable()
    {
        string[] candidates =
        [
            Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe"),
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "PowerShell", "7",
                "pwsh.exe")
        ];
        return candidates.FirstOrDefault(File.Exists) ?? "powershell.exe";
    }

    private static LaunchResult? ParseLaunchResult(string output)
    {
        foreach (var line in output.Split(['\r', '\n'], StringSplitOptions.RemoveEmptyEntries).Reverse())
        {
            try
            {
                var result = JsonSerializer.Deserialize<LaunchResult>(line, new JsonSerializerOptions
                {
                    PropertyNameCaseInsensitive = true
                });
                if (result is not null) return result;
            }
            catch (JsonException) { }
        }
        return null;
    }

    private void DetectPendingReport()
    {
        if (_stateRoot is null) return;
        var reportsRoot = Path.GetFullPath(Path.Combine(_stateRoot, "reports"));
        var marker = Path.Combine(reportsRoot, "pending-report.json");
        if (!File.Exists(marker)) return;
        try
        {
            var report = JsonSerializer.Deserialize<CrashReport>(File.ReadAllText(marker), new JsonSerializerOptions
            {
                PropertyNameCaseInsensitive = true
            });
            if (report is null || string.IsNullOrWhiteSpace(report.CrashId) ||
                string.IsNullOrWhiteSpace(report.Bundle) || string.IsNullOrWhiteSpace(report.IssueUrl)) return;
            var bundle = Path.GetFullPath(report.Bundle);
            var reportsPrefix = reportsRoot.TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
            // A folder moved since the crash (a portable install) still holds the bundle in its
            // own reports folder.
            if (!bundle.StartsWith(reportsPrefix, StringComparison.OrdinalIgnoreCase))
                bundle = Path.Combine(reportsRoot, Path.GetFileName(bundle));
            if (!bundle.StartsWith(reportsPrefix, StringComparison.OrdinalIgnoreCase) || !File.Exists(bundle)) return;
            if (!Uri.TryCreate(report.IssueUrl, UriKind.Absolute, out var issueUri) ||
                issueUri.Scheme != Uri.UriSchemeHttps || issueUri.Host != "github.com" ||
                !issueUri.AbsolutePath.StartsWith("/arcanite24/pinyon-shift/issues/new", StringComparison.OrdinalIgnoreCase)) return;
            SetPendingReport(report with { Bundle = bundle, IssueUrl = issueUri.AbsoluteUri });
        }
        catch (IOException) { }
        catch (JsonException) { }
    }

    private void SetPendingReport(CrashReport report)
    {
        _pendingReport = report;
        for (var i = 0; i < _steps.Count; i++)
            _steps[i].SetState(i == _steps.Count - 1 ? StepState.Failed : StepState.Complete,
                WaitingBrush, ActiveBrush, CompleteBrush, FailedBrush);
        HeadlineText.Text = "The game crashed";
        SetSubhead("");
        // The game stopped itself on its "dirty disc" error: a file it needs
        // could not be opened, almost always one a mod or DLC pack changed
        // (#901: the XE mod with UDLC).
        if (report.DiscReadError)
        {
            HeadlineText.Text = "The game could not read one of its files";
            SetSubhead("It stopped on a disc read error" +
                (string.IsNullOrWhiteSpace(report.MissingFile) ? "" : $" after it failed to open {report.MissingFile}") +
                ". This usually comes from a mod or a DLC pack that changes the game's files. " +
                "Turn off the mod or DLC you added last, then play again. Report the crash if it " +
                "happens without mods.");
        }
        // Exit 1309: the GPU device was lost (src/pinyon_shift_app.cpp,
        // OnHostGpuLoss). Usually a driver reset on weak graphics, which the
        // player can act on; the report still helps when it is not.
        else if (string.Equals(report.ExitCodeHex, "0x0000051D", StringComparison.OrdinalIgnoreCase))
        {
            HeadlineText.Text = "The graphics driver stopped responding";
            SetSubhead("Install the newest graphics driver. On integrated or older graphics, choose " +
                "Low-spec 60 or a lower resolution scale in Settings, then play again.");
        }
        // The log shows the GPU out of memory (#558, resolution scale 3x):
        // a lower scale is the fix the player has.
        else if (report.GraphicsMemory)
        {
            HeadlineText.Text = "The graphics card ran out of memory";
            SetSubhead("Choose a lower resolution scale in Settings (1x or 2x), or the Low-spec 60 " +
                "preset, then play again. Report the crash if it happens at 1x.");
        }
        // The crash was inside the GPU's Vulkan driver: most reports from
        // Intel graphics are, and a newer driver is the fix the player has.
        else if (!string.IsNullOrWhiteSpace(report.GraphicsDriver))
        {
            HeadlineText.Text = $"The {report.GraphicsDriver} graphics driver crashed";
            SetSubhead($"The game stopped inside the {report.GraphicsDriver} Vulkan driver. Install the " +
                "newest driver from the GPU maker's site (Windows Update's is often older). On integrated " +
                "graphics, also choose Low-spec 60 in Settings. Report the crash if it happens again.");
        }
        CrashIdRun.Text = report.CrashId;
        ShowPanel(View.Crash);
        ReportProblemButton.Visibility = Visibility.Collapsed;
        OpenLogsButton.Content = "Report folder";
        OpenLogsButton.Visibility = Visibility.Visible;
        SetPrimaryText("Report crash");
        PrimaryButton.IsEnabled = true;
    }

    private void ReportCrash()
    {
        if (_pendingReport is null || _stateRoot is null) return;
        Process.Start(new ProcessStartInfo
        {
            FileName = "explorer.exe",
            UseShellExecute = true,
            Arguments = $"/select,\"{_pendingReport.Bundle}\""
        });
        Process.Start(new ProcessStartInfo(_pendingReport.IssueUrl) { UseShellExecute = true });
        var marker = Path.Combine(_stateRoot, "reports", "pending-report.json");
        try { if (File.Exists(marker)) File.Delete(marker); } catch (IOException) { }
        SetPrimaryText("Open GitHub again");
    }

    private void StageControllerMappings()
    {
        if (_configDir is null || _gameExecutable is null) return;
        var source = Path.Combine(_configDir, "gamecontrollerdb.txt");
        if (!File.Exists(source)) return;
        var destination = Path.Combine(Path.GetDirectoryName(_gameExecutable)!, "gamecontrollerdb.txt");
        try { if (!string.Equals(Path.GetFullPath(source), Path.GetFullPath(destination), StringComparison.OrdinalIgnoreCase))
            File.Copy(source, destination, overwrite: true); }
        catch (IOException) { }
    }

    private void ShowPanel(View panel)
    {
        // The DLC, mods, radio and Android panels take the headline while open.
        var wasSide = _panel is View.Dlc or View.Android or View.Radio or View.Mods;
        if (panel is View.Dlc or View.Android or View.Radio or View.Mods && panel != _panel)
        {
            if (!wasSide) _headlineBeforeDlc = HeadlineText.Text;
            HeadlineText.Text = panel switch
            {
                View.Dlc => "Downloadable content",
                View.Radio => "Custom radio",
                View.Mods => "Mods",
                _ => "Android"
            };
        }
        else if (wasSide && panel is not (View.Dlc or View.Android or View.Radio or View.Mods)) HeadlineText.Text = _headlineBeforeDlc;
        // The local network share serves only while its panel is open.
        if (_panel == View.Android && panel != View.Android && _androidShare is not null) StopAndroidShare();
        _panel = panel;
        SubheadText.Visibility = panel is View.Dlc or View.Android or View.Radio or View.Mods || string.IsNullOrEmpty(SubheadText.Text)
            ? Visibility.Collapsed : Visibility.Visible;
        SetupPanel.Visibility = panel == View.Setup ? Visibility.Visible : Visibility.Collapsed;
        LogPanel.Visibility = panel == View.Log ? Visibility.Visible : Visibility.Collapsed;
        CrashPanel.Visibility = panel == View.Crash ? Visibility.Visible : Visibility.Collapsed;
        GraphicsPanel.Visibility = panel == View.Graphics ? Visibility.Visible : Visibility.Collapsed;
        Xb1Panel.Visibility = panel == View.Xb1 ? Visibility.Visible : Visibility.Collapsed;
        DlcPanel.Visibility = panel == View.Dlc ? Visibility.Visible : Visibility.Collapsed;
        AndroidPanel.Visibility = panel == View.Android ? Visibility.Visible : Visibility.Collapsed;
        RadioPanel.Visibility = panel == View.Radio ? Visibility.Visible : Visibility.Collapsed;
        ModsPanel.Visibility = panel == View.Mods ? Visibility.Visible : Visibility.Collapsed;
        // The route only tells something while there is setup left to do.
        RouteList.Visibility = panel is View.Setup or View.Log ? Visibility.Visible : Visibility.Collapsed;
        if (panel == View.Ready) UpdateSummary();
    }

    private void SetPrimaryText(string text)
    {
        PrimaryButtonText.Text = text;
        PrimaryIcon.Visibility = text is "Play" or "Prepare and play"
            ? Visibility.Visible : Visibility.Collapsed;
    }

    private void SetSubhead(string text)
    {
        SubheadText.Text = text;
        SubheadText.Visibility = string.IsNullOrEmpty(text) ? Visibility.Collapsed : Visibility.Visible;
    }

    private void SetReadyState()
    {
        HeadlineText.Text = "Import Forza Horizon";
        SetSubhead("Add your USA disc image and Title Update 4 to start playing immediately. No compiler installs.");
    }

    private void SetComplete()
    {
        _pendingReport = null;
        foreach (var step in _steps)
            step.SetState(StepState.Complete, WaitingBrush, ActiveBrush, CompleteBrush, FailedBrush);
        SetProgress(100, "Ready.");
        HeadlineText.Text = "Ready to drive";
        SetPrimaryText("Play");
        ShowPanel(View.Ready);
        ReportProblemButton.Visibility = Visibility.Visible;
        OpenLogsButton.Content = "Logs";
        OpenLogsButton.Visibility = Visibility.Visible;
        OpenStateFolderButton.Visibility = Visibility.Visible;
        OpenSyncButton.Visibility = Visibility.Visible;
        UpdateSyncButton();
        AppendLog("Build complete. Generated files remain on this computer.");
    }

    private void SetFailure(string headline, string message)
    {
        var active = _steps.FirstOrDefault(x => x.State == StepState.Active);
        active?.SetState(StepState.Failed, WaitingBrush, ActiveBrush, CompleteBrush, FailedBrush);
        HeadlineText.Text = headline;
        SetSubhead(message);
        SetPrimaryText("Try again");
        ShowPanel(View.Log);
        ProgressMessageText.Text = message;
        OpenLogsButton.Visibility = Visibility.Visible;
        AppendLog($"ERROR: {message}");
    }

    private void ResetRoute()
    {
        _pendingReport = null;
        foreach (var step in _steps)
            step.SetState(StepState.Waiting, WaitingBrush, ActiveBrush, CompleteBrush, FailedBrush);
        SetPrimaryText("Import & Play");
        ShowPanel(View.Setup);
        ReportProblemButton.Visibility = Visibility.Visible;
        OwnershipCheckBox.Visibility = Visibility.Visible;
    }

    private void UpdatePrimaryButton()
    {
        ChooseInstallRootButton.IsEnabled = !_busy && _canChooseInstallRoot &&
            _panel is not (View.Graphics or View.Dlc or View.Android or View.Radio or View.Mods);
        var isReadyToPlay = _installStatus?.Ready == true && _gameExecutable is not null && File.Exists(_gameExecutable);
        var hasDisc = _installStatus?.BaseGameReady == true || File.Exists(IsoPathTextBox.Text) || Directory.Exists(IsoPathTextBox.Text);
        var hasTu = _installStatus?.TitleUpdateReady == true || File.Exists(TuPathTextBox.Text) || Directory.Exists(TuPathTextBox.Text);
        PrimaryButton.IsEnabled = !_busy && _panel is not (View.Dlc or View.Android or View.Radio or View.Mods) &&
            (_pendingReport is not null || isReadyToPlay ||
             (_configDir is not null && _gameExecutable is not null && hasDisc && hasTu && OwnershipCheckBox.IsChecked == true));
        AndroidButton.Visibility = isReadyToPlay && _pendingReport is null && _repositoryRoot is not null &&
            File.Exists(Path.Combine(_repositoryRoot, "tools", "build-android.ps1"))
            ? Visibility.Visible : Visibility.Collapsed;
        AndroidButton.IsEnabled = !_busy && _panel is not (View.Dlc or View.Radio or View.Mods);
        DlcButton.Visibility = isReadyToPlay && _pendingReport is null
            ? Visibility.Visible : Visibility.Collapsed;
        DlcButton.IsEnabled = !_busy;
        RadioButton.Visibility = DlcButton.Visibility;
        RadioButton.IsEnabled = !_busy;
        ModsButton.Visibility = DlcButton.Visibility;
        ModsButton.IsEnabled = !_busy;
        WheelButton.Visibility = DlcButton.Visibility;
        WheelButton.IsEnabled = !_busy;
        GraphicsSettingsButton.IsEnabled = !_busy && _panel is not (View.Dlc or View.Radio or View.Mods);
        Xb1PackButton.IsEnabled = !_busy && _panel is not (View.Dlc or View.Radio or View.Mods);
    }

    // ---- Android (ONE_CLICK_SETUP_BACKLOG A-1 to A-5) -----------------------

    private AndroidShare? _androidShare;
    private bool _androidSharePreparing;
    private string? _adbDevice;

    private string? AndroidApk => _repositoryRoot is null ? null
        : Path.Combine(_repositoryRoot, ".local", "android", "pinyon-shift.apk");

    private sealed record AndroidApkRecord(
        [property: JsonPropertyName("title_update_v4")] bool TitleUpdateV4,
        [property: JsonPropertyName("built_utc")] DateTime? BuiltUtc);

    private AndroidApkRecord? ReadAndroidApkRecord()
    {
        if (_repositoryRoot is null) return null;
        var path = Path.Combine(_repositoryRoot, ".local", "android", "pinyon-shift.json");
        try { return File.Exists(path) ? JsonSerializer.Deserialize<AndroidApkRecord>(File.ReadAllText(path)) : null; }
        catch (Exception ex) when (ex is IOException or JsonException) { return null; }
    }

    // TU4 is always required on Pinyon Shift.
    private bool WantsTitleUpdateV4 => true;

    private async void AndroidButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || _repositoryRoot is null || _gameExecutable is null) return;
        if (_panel is not (View.Android or View.Dlc or View.Radio or View.Mods)) _panelBeforeDlc = _panel;
        ShowPanel(View.Android);
        RefreshAndroidPanel();
        await DetectAdbDeviceAsync();
    }

    private void RefreshAndroidPanel()
    {
        var apk = AndroidApk;
        var built = apk is not null && File.Exists(apk);
        var record = ReadAndroidApkRecord();
        var unavailable = _repositoryRoot is null ||
                          !File.Exists(Path.Combine(_repositoryRoot, "tools", "build-android.ps1"));
        if (built)
        {
            var info = new FileInfo(apk!);
            AndroidApkText.Text = $"{apk}\n{info.Length / (1024.0 * 1024.0):0} MB, built {info.LastWriteTime:g}" +
                (record?.TitleUpdateV4 == true ? ", title update v4." : ".") +
                (WantsTitleUpdateV4 != (record?.TitleUpdateV4 == true)
                    ? WantsTitleUpdateV4
                        ? " You play v4 on this PC now: build again for a v4 package."
                        : " You play the base disc on this PC now: build again for a base package."
                    : string.Empty);
        }
        else
        {
            AndroidApkText.Text = unavailable
                ? "This release does not include the Android build."
                : "Not built yet. The first build takes 20 to 60 minutes and about 15 GB of disk" +
                  (WantsTitleUpdateV4 ? "; it is made from title update v4, as you play on this PC." : ".");
        }
        AndroidBuildButton.Content = built ? "Build again" : "Build APK";
        AndroidBuildButton.IsEnabled = !_busy && !unavailable;
        AndroidShowButton.IsEnabled = built;
        AndroidSaveButton.IsEnabled = built;
        AndroidShareButton.IsEnabled = !_busy && built && !_androidSharePreparing;
        AndroidShareButton.Content = _androidShare is null ? "Share on Wi-Fi" : "Stop sharing";
        AndroidUsbButton.IsEnabled = !_busy && built;
    }

    private void CloseAndroidButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy) return;
        StopAndroidShare();
        ShowPanel(_panelBeforeDlc);
        UpdatePrimaryButton();
    }

    private void AndroidShowButton_Click(object sender, RoutedEventArgs e)
    {
        if (AndroidApk is { } apk && File.Exists(apk))
            Process.Start(new ProcessStartInfo("explorer.exe", $"/select,\"{apk}\"") { UseShellExecute = true });
    }

    private async void AndroidSaveButton_Click(object sender, RoutedEventArgs e)
    {
        if (AndroidApk is not { } apk || !File.Exists(apk)) return;
        var dialog = new SaveFileDialog
        {
            Title = "Save a copy of the Android package",
            FileName = "PinyonShift.apk",
            Filter = "Android package|*.apk",
            InitialDirectory = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile) is { } home
                ? Path.Combine(home, "Downloads") : null
        };
        if (dialog.ShowDialog(this) != true) return;
        try
        {
            await Task.Run(() => File.Copy(apk, dialog.FileName, overwrite: true));
            AndroidStatusText.Text = $"Saved {dialog.FileName}. Copy it to the device and open it there to install.";
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            AndroidStatusText.Text = $"The copy failed: {ex.Message}";
        }
    }

    private async void AndroidShareButton_Click(object sender, RoutedEventArgs e)
    {
        if (_androidShare is not null)
        {
            StopAndroidShare();
            AndroidStatusText.Text = "Sharing stopped.";
            return;
        }
        if (_androidSharePreparing) return;
        if (AndroidApk is not { } apk || !File.Exists(apk) || _repositoryRoot is null || _stateRoot is null) return;
        var addresses = AndroidShare.LocalAddresses();
        if (addresses.Count == 0)
        {
            AndroidStatusText.Text = "This PC is not on a local network. Connect it to the same Wi-Fi or router as the device.";
            return;
        }
        var record = ReadAndroidApkRecord();
        var repositoryRoot = _repositoryRoot;
        var stateRoot = _stateRoot;
        // The mods' generated patches, built for the PC's enabled mods as a
        // launch builds them, so the device gets what the PC plays.
        var includeMods = AndroidShareContent.EnabledMods(stateRoot).Count > 0;
        if (includeMods)
        {
            _androidSharePreparing = true;
            RefreshAndroidPanel();
            AndroidStatusText.Text = "Preparing this PC's mods for the device…";
            string? modError;
            if (AndroidShareContent.ToolchainPython(repositoryRoot) is not { } python)
                modError = "The local Python runtime is missing.";
            else
                modError = await AndroidShareContent.BuildModsAsync(python, repositoryRoot, stateRoot,
                    Path.Combine(repositoryRoot, ".local", "game", "base"),
                    _gameExecutable is null ? null
                        : Path.Combine(Path.GetDirectoryName(_gameExecutable)!, "pinyon_shift_fh1_archive_extract.exe"));
            _androidSharePreparing = false;
            if (modError is not null)
            {
                AppendLog($"{modError} Sharing without the mods.");
                includeMods = false;
            }
            if (_panel != View.Android || _androidShare is not null) { RefreshAndroidPanel(); return; }
        }
        ShareContent content;
        try { content = AndroidShareContent.Build(repositoryRoot, stateRoot, record?.TitleUpdateV4 == true, includeMods); }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            AndroidStatusText.Text = $"The game files cannot be read: {ex.Message}";
            RefreshAndroidPanel();
            return;
        }
        var groups = content.Groups;
        var share = new AndroidShare(apk, groups, new
        {
            title_update_v4 = record?.TitleUpdateV4 == true,
            club = record?.TitleUpdateV4 == true && _installStatus?.OfflineClubEnabled == true,
            // The PC's enabled mods the share carries, in load order.
            mods_enabled = content.ModsEnabled
        });
        share.Activity += message => Dispatcher.BeginInvoke(() =>
        {
            AndroidStatusText.Text = message;
            AppendLog(message);
        });
        try { share.Start(); }
        catch (Exception ex) when (ex is System.Net.Sockets.SocketException or UnauthorizedAccessException)
        {
            share.Dispose();
            AndroidStatusText.Text = $"Sharing could not start: {ex.Message}";
            return;
        }
        _androidShare = share;
        var url = share.PageUrl(addresses[0]);
        AndroidQrImage.Source = QrCode.Encode(url).ToBitmap();
        AndroidQrPanel.Visibility = Visibility.Visible;
        AndroidCodeText.Inlines.Clear();
        AndroidCodeText.Inlines.Add(new System.Windows.Documents.Run("Pairing code  "));
        AndroidCodeText.Inlines.Add(new System.Windows.Documents.Run(share.Code[..3] + " " + share.Code[3..])
        { FontSize = 26, FontFamily = new FontFamily("Bahnschrift SemiBold"), Foreground = ActiveBrush });
        AndroidCodeText.Inlines.Add(new System.Windows.Documents.LineBreak());
        AndroidCodeText.Inlines.Add(new System.Windows.Documents.Run(
            $"Without the camera, open {url} in the device's browser." +
            (addresses.Count > 1 ? $" This PC is also at {string.Join(", ", addresses.Skip(1))}." : string.Empty) +
            $" On the device, the app finds this PC by itself, or enter {addresses[0]}.")
        { FontSize = 12, Foreground = (Brush)FindResource("MutedBrush") });
        AndroidCodeText.Visibility = Visibility.Visible;
        var total = groups.Sum(group => group.Bytes);
        AndroidStatusText.Text = $"Sharing: {string.Join(", ", groups.Select(group => group.Label))} " +
            $"({total / (1024.0 * 1024 * 1024):0.0} GB). Windows may ask to allow the launcher on private networks: allow it.";
        AppendLog($"Sharing the Android package and game files at {url}.");
        RefreshAndroidPanel();
    }

    private void StopAndroidShare()
    {
        _androidShare?.Dispose();
        _androidShare = null;
        AndroidQrPanel.Visibility = Visibility.Collapsed;
        AndroidQrImage.Source = null;
        AndroidCodeText.Visibility = Visibility.Collapsed;
        RefreshAndroidPanel();
    }

    private static string? FindAdb(string? repositoryRoot)
    {
        var roots = new List<string?>
        {
            Environment.GetEnvironmentVariable("ANDROID_HOME"),
            Environment.GetEnvironmentVariable("ANDROID_SDK_ROOT"),
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Android", "Sdk"),
            repositoryRoot is null ? null : Path.Combine(repositoryRoot, ".local", "toolchain", "android-sdk")
        };
        return roots.Where(root => !string.IsNullOrWhiteSpace(root))
            .Select(root => Path.Combine(root!, "platform-tools", "adb.exe"))
            .FirstOrDefault(File.Exists);
    }

    // A device with USB debugging on, for developers (A-5); the button stays
    // hidden otherwise.
    private async Task DetectAdbDeviceAsync()
    {
        _adbDevice = null;
        AndroidUsbButton.Visibility = Visibility.Collapsed;
        if (FindAdb(_repositoryRoot) is not { } adb) return;
        try
        {
            var output = await Task.Run(() =>
            {
                using var process = Process.Start(new ProcessStartInfo(adb, "devices")
                {
                    UseShellExecute = false, RedirectStandardOutput = true, CreateNoWindow = true
                })!;
                var text = process.StandardOutput.ReadToEnd();
                if (!process.WaitForExit(10000)) process.Kill();
                return text;
            });
            _adbDevice = output.Split('\n').Skip(1)
                .Select(line => line.Trim().Split('\t'))
                .Where(parts => parts.Length == 2 && parts[1] == "device")
                .Select(parts => parts[0]).FirstOrDefault();
        }
        catch (Exception ex) when (ex is System.ComponentModel.Win32Exception or InvalidOperationException) { }
        if (_adbDevice is not null && _panel == View.Android)
        {
            AndroidUsbButton.Visibility = Visibility.Visible;
            AutomationProperties.SetHelpText(AndroidUsbButton,
                $"Install the app and copy the game to {_adbDevice} over USB with adb.");
        }
    }

    private async void AndroidBuildButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || _repositoryRoot is null || _gameExecutable is null) return;
        var script = Path.Combine(_repositoryRoot, "tools", "build-android.ps1");
        if (!File.Exists(script)) return;
        var v4 = WantsTitleUpdateV4;
        // The player sees what will be downloaded and accepts the Android SDK license
        // before sdkmanager is answered for them.
        var answer = MessageBox.Show(this,
            "Build an Android package (APK) of the game from this PC's build, for your own device" +
            (v4 ? ", with title update v4 as you play it here" : string.Empty) + ". " +
            "The first build takes 20 to 60 minutes and about 15 GB of disk.\n\n" +
            "If this PC has no Android SDK or JDK, the launcher downloads Google's Android SDK command-line " +
            "tools and the Eclipse Temurin JDK 17 into the install folder, then installs the Android NDK, " +
            "build tools and platform. Those packages are covered by the Android Software Development Kit " +
            "License Agreement (https://developer.android.com/studio/terms).\n\n" +
            "Accept the Android SDK license and build?",
            "Build Android APK", MessageBoxButton.YesNo, MessageBoxImage.Question);
        if (answer != MessageBoxResult.Yes) return;
        StopAndroidShare();
        var arguments = new List<string> { "-AcceptAndroidLicenses" };
        if (v4) arguments.Add("-TitleUpdateV4");
        var succeeded = await RunAndroidScriptAsync(script, arguments, "Building for Android",
            "The first build takes 20 to 60 minutes. You can leave it running.", "The Android build");
        if (!succeeded) return;
        if (AndroidApk is not { } apk || !File.Exists(apk))
        {
            SetFailure("Android build stopped", "The Android build completed without producing pinyon-shift.apk.");
            SetPrimaryText("Play");
            return;
        }
        AppendLog($"Android package: {apk}");
        HeadlineText.Text = "Android package ready";
        ShowPanel(View.Android);
        RefreshAndroidPanel();
        AndroidStatusText.Text = "Ready. Share on Wi-Fi to install it on the device, or save a copy.";
    }

    private async void AndroidUsbButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || _repositoryRoot is null || _stateRoot is null || _adbDevice is null) return;
        var script = Path.Combine(_repositoryRoot, "tools", "install-android-usb.ps1");
        if (!File.Exists(script)) return;
        StopAndroidShare();
        var arguments = new List<string> { "-Serial", _adbDevice, "-StateRoot", _stateRoot };
        if (ReadAndroidApkRecord()?.TitleUpdateV4 == true) arguments.Add("-TitleUpdateV4");
        if (!await RunAndroidScriptAsync(script, arguments, "Installing over USB",
                "The game files are about 7 GB; an interrupted copy resumes.", "The USB installation"))
            return;
        HeadlineText.Text = "Installed on the device";
        ShowPanel(View.Android);
        RefreshAndroidPanel();
        AndroidStatusText.Text = $"Installed on {_adbDevice}. Start Pinyon Shift from the device's app list.";
    }

    // Runs an Android script with the launcher's progress events and its
    // failure report (.local/logs/android-error.json); true when it succeeded.
    private async Task<bool> RunAndroidScriptAsync(string script, IEnumerable<string> arguments, string headline,
        string subhead, string what)
    {
        _busy = true;
        ChooseInstallRootButton.IsEnabled = false;
        GraphicsSettingsButton.IsEnabled = false;
        AndroidButton.IsEnabled = false;
        PrimaryButton.IsEnabled = false;
        _cancellation?.Dispose();
        _cancellation = new CancellationTokenSource();
        ShowPanel(View.Log);
        SetProgress(0, $"Starting: {headline.ToLowerInvariant()}.");
        HeadlineText.Text = headline;
        SetSubhead(subhead);
        AppendLog($"{headline}.");
        var startedUtc = DateTime.UtcNow;
        _setupFailurePrinted = false;
        try
        {
            var startInfo = new ProcessStartInfo
            {
                FileName = PowerShellExecutable(),
                WorkingDirectory = _repositoryRoot,
                UseShellExecute = false,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                CreateNoWindow = true
            };
            foreach (var argument in new[] { "-NoLogo", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", script }
                         .Concat(arguments).Append("-JsonEvents"))
                startInfo.ArgumentList.Add(argument);

            using var process = new Process { StartInfo = startInfo, EnableRaisingEvents = true };
            process.OutputDataReceived += (_, args) => Dispatcher.Invoke(() => HandleOutput(args.Data));
            process.ErrorDataReceived += (_, args) => Dispatcher.Invoke(() =>
            {
                if (!string.IsNullOrWhiteSpace(args.Data)) AppendLog(args.Data);
            });
            if (!process.Start())
                throw new InvalidOperationException($"Windows could not start {what.ToLowerInvariant()}.");
            process.BeginOutputReadLine();
            process.BeginErrorReadLine();
            using var registration = _cancellation.Token.Register(() =>
            {
                try { if (!process.HasExited) process.Kill(entireProcessTree: true); } catch { }
            });
            await process.WaitForExitAsync(_cancellation.Token);
            if (process.ExitCode != 0)
                throw new InvalidOperationException(DescribeSetupFailure(process.ExitCode, startedUtc,
                    "android-error.json", what));
            SetProgress(100, $"{what} finished.");
            return true;
        }
        catch (OperationCanceledException)
        {
            SetFailure($"{what} cancelled", "Start it again to resume where it stopped.");
        }
        catch (Exception ex)
        {
            SetFailure($"{what} stopped", ex.Message);
        }
        finally
        {
            _busy = false;
            GraphicsSettingsButton.IsEnabled = true;
            // The game is still built: the primary action stays Play.
            SetPrimaryText("Play");
            UpdatePrimaryButton();
        }
        return false;
    }

    private void AppendLog(string line)
    {
        var entry = $"[{DateTime.Now:HH:mm:ss}] {line}";
        LogTextBox.AppendText(entry + Environment.NewLine);
        try
        {
            _sessionLog?.WriteLine(entry);
        }
        catch (IOException)
        {
            _sessionLog?.Dispose();
            _sessionLog = null;
        }
        const int maximumLogCharacters = 120_000;
        if (LogTextBox.Text.Length > maximumLogCharacters)
            LogTextBox.Text = LogTextBox.Text[^maximumLogCharacters..];
        LogTextBox.ScrollToEnd();
    }

    private void LogToggleButton_Click(object sender, RoutedEventArgs e)
    {
        var show = LogBox.Visibility != Visibility.Visible;
        LogBox.Visibility = show ? Visibility.Visible : Visibility.Collapsed;
        LogToggleButton.Content = show ? "Hide details" : "Show details";
    }

    private void OpenLogsButton_Click(object sender, RoutedEventArgs e)
    {
        if (_repositoryRoot is null || _stateRoot is null) return;
        if (_pendingReport is not null)
        {
            Process.Start(new ProcessStartInfo
            {
                FileName = "explorer.exe",
                UseShellExecute = true,
                Arguments = $"/select,\"{_pendingReport.Bundle}\""
            });
            return;
        }
        // Once the game has run, its own log (runtime.log, with the GPU and
        // driver at the top) is what a report needs; before that, setup's.
        var runtimeLog = Path.Combine(_stateRoot, "logs", "runtime.log");
        if (File.Exists(runtimeLog))
        {
            Process.Start(new ProcessStartInfo
            {
                FileName = "explorer.exe",
                UseShellExecute = true,
                Arguments = $"/select,\"{runtimeLog}\""
            });
            return;
        }
        var logs = Path.Combine(_repositoryRoot, ".local", "logs");
        Directory.CreateDirectory(logs);
        Process.Start(new ProcessStartInfo("explorer.exe", logs) { UseShellExecute = true });
    }

    private void StartSessionLog(string stateRoot)
    {
        try
        {
            var logs = Path.Combine(stateRoot, "logs");
            Directory.CreateDirectory(logs);
            _sessionLog = new StreamWriter(Path.Combine(logs, "launcher.log"), append: false)
            {
                AutoFlush = true
            };
        }
        catch (IOException) { _sessionLog = null; }
        catch (UnauthorizedAccessException) { _sessionLog = null; }
    }

    private void ReportProblemButton_Click(object sender, RoutedEventArgs e) =>
        Process.Start(new ProcessStartInfo(
            "https://github.com/arcanite24/pinyon-shift/issues/new?template=bug.yml")
        { UseShellExecute = true });

    private static void OpenUrl(string url) =>
        Process.Start(new ProcessStartInfo(url) { UseShellExecute = true });

    private void ProjectButton_Click(object sender, RoutedEventArgs e) =>
        Process.Start(new ProcessStartInfo("https://github.com/arcanite24/pinyon-shift") { UseShellExecute = true });

    // Opens the README section listing GitHub Sponsors and Ko-fi; nothing in
    // the launcher depends on or changes with support.
    private void SupportButton_Click(object sender, RoutedEventArgs e) =>
        Process.Start(new ProcessStartInfo(
            "https://github.com/arcanite24/pinyon-shift#supporting-the-project")
        { UseShellExecute = true });

    private void OpenStateFolderButton_Click(object sender, RoutedEventArgs e)
    {
        if (_stateRoot is null) return;
        Directory.CreateDirectory(_stateRoot);
        Process.Start(new ProcessStartInfo("explorer.exe", _stateRoot) { UseShellExecute = true });
    }

    private void MinimizeButton_Click(object sender, RoutedEventArgs e) => WindowState = WindowState.Minimized;

    private void MaximizeButton_Click(object sender, RoutedEventArgs e) =>
        WindowState = WindowState == WindowState.Maximized ? WindowState.Normal : WindowState.Maximized;

    private void CloseButton_Click(object sender, RoutedEventArgs e) => Close();

    private async void GraphicsSettingsButton_Click(object sender, RoutedEventArgs e)
    {
        if (_stateRoot is null || _busy || _pendingReport is not null) return;
        if (_panel != View.Graphics) _panelBeforeGraphics = _panel;
        ShowPanel(View.Graphics);
        ChooseInstallRootButton.IsEnabled = false;
        GraphicsStatusText.Text = InGameHint;
        LoadGraphicsSettingsDirect();
        await ShowHardwareCheckAsync();
    }

    private string? _installRoot;
    private string? _lastFailureKind;

    // LS-1.7: the GPU, its memory and Vulkan version, the CPU and the display,
    // once per launcher run, with the in-game preset that suits them.
    private HardwareInfo? _hardware;
    private Recommendation? _recommendation;

    private async Task ShowHardwareCheckAsync()
    {
        try
        {
            var refresh = DisplayRefresh(_graphicsSettings?.Monitor ?? 0);
            _hardware ??= await Task.Run(() => HardwareCheck.Probe(refresh));
            _recommendation = HardwareCheck.Recommend(_hardware);
            HardwareText.Text = HardwareCheck.Describe(_hardware);
            UpdateRecommendationText();
        }
        catch (Exception ex)
        {
            HardwareText.Text = $"The hardware check failed: {ex.Message}";
            RecommendationText.Text = string.Empty;
            UseRecommendedButton.IsEnabled = false;
        }
    }

    private void UpdateRecommendationText()
    {
        if (_recommendation is not { } recommendation) return;
        var currentQuality = (NativeQualityComboBox.SelectedItem as ComboBoxItem)?.Tag?.ToString() ?? "4";
        var inUse = string.Equals(currentQuality, recommendation.Preset, StringComparison.Ordinal);
        RecommendationText.Text = $"Recommended: {recommendation.Label}. {recommendation.Reason}" +
            (inUse ? " In use." : string.Empty) +
            (recommendation.Warning is { } warning ? $" {warning}" : string.Empty);
        UseRecommendedButton.Content = $"Use {recommendation.Label}";
        UseRecommendedButton.IsEnabled = !inUse && !_busy;
        AutomationProperties.SetHelpText(UseRecommendedButton,
            $"Set Native ForzaTech quality preset to {recommendation.Label}.");
    }

    private void UseRecommendedButton_Click(object sender, RoutedEventArgs e)
    {
        if (_recommendation is not { } recommendation) return;
        SelectTag(RendererComboBox, "native");
        SelectTag(NativeQualityComboBox, recommendation.Preset);
        SaveGraphicsSettingsDirect($"{recommendation.Label} saved. Applies at the next start.");
        UpdateRecommendationText();
    }

    private async void DlcButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || _repositoryRoot is null || _stateRoot is null) return;
        if (_panel is not (View.Dlc or View.Android or View.Radio or View.Mods)) _panelBeforeDlc = _panel;
        ShowPanel(View.Dlc);
        await ChangeDlcAsync("list", success: "Changes apply the next time you start the game.");
        RefreshTitleUpdateStatus();
        await RefreshXeAsync();
    }

    private void RefreshTitleUpdateStatus(string? message = null)
    {
        if (_stateRoot is null || _configDir is null) return;
        _installStatus = GameInstaller.GetStatus(_stateRoot, _configDir);
        TitleUpdateClubCheckBox.IsEnabled = _installStatus.TitleUpdateReady;
        TitleUpdateClubCheckBox.IsChecked = _installStatus.OfflineClubEnabled;
        TitleUpdateStatusText.Text = message ?? (_installStatus.TitleUpdateReady
            ? "Verified and active. TU4 is required for Pinyon Shift."
            : "Not installed yet. Import tu00000001_00000000 (or its ZIP/folder).");
    }

    private async void ImportTitleUpdateButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || _configDir is null || _stateRoot is null) return;
        var file = new OpenFileDialog { Title = "Choose FH1 Title Update 4 (tu00000001_00000000 or ZIP)", Filter = "Title Update 4 or ZIP|*.*" };
        string? source = null;
        if (file.ShowDialog(this) == true) source = file.FileName;
        else
        {
            var folder = new OpenFolderDialog { Title = "Or choose the folder containing tu00000001_00000000" };
            if (folder.ShowDialog(this) == true) source = folder.FolderName;
        }
        if (source is null) return;

        _busy = true;
        TitleUpdateControls.IsEnabled = false;
        TitleUpdateStatusText.Text = "Verifying Title Update 4…";
        try
        {
            await GameInstaller.InstallAsync(null, source, _configDir, _stateRoot, _archiveExtractor, null, CancellationToken.None);
            RefreshTitleUpdateStatus("Title Update 4 verified and installed.");
            RefreshInstallState();
        }
        catch (Exception ex)
        {
            RefreshTitleUpdateStatus(ex.Message);
            AppendLog($"Title Update 4: {ex.Message}");
        }
        finally
        {
            _busy = false;
            TitleUpdateControls.IsEnabled = true;
            UpdatePrimaryButton();
        }
    }

    private void TitleUpdateClubCheckBox_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || _stateRoot is null) return;
        var on = TitleUpdateClubCheckBox.IsChecked == true;
        GameInstaller.WriteOfflineClub(_stateRoot, on);
        RefreshTitleUpdateStatus(on
            ? "1000 Club runs offline the next time you start the game."
            : "1000 Club offline mode is off.");
    }

    private async Task RunStreamingToolAsync(string script, string[] arguments, CancellationToken cancellation)
    {
        if (_repositoryRoot is null) throw new InvalidOperationException("Release source is not ready.");
        var start = new ProcessStartInfo
        {
            FileName = PowerShellExecutable(), WorkingDirectory = _repositoryRoot,
            UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardOutput = true, RedirectStandardError = true
        };
        foreach (var argument in new[] { "-NoLogo", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
            Path.Combine(_repositoryRoot, "tools", script) }.Concat(arguments))
            start.ArgumentList.Add(argument);
        using var process = new Process { StartInfo = start };
        process.OutputDataReceived += (_, args) => { if (args.Data is not null) Dispatcher.Invoke(() => AppendLog(args.Data)); };
        process.ErrorDataReceived += (_, args) => { if (args.Data is not null) Dispatcher.Invoke(() => AppendLog(args.Data)); };
        if (!process.Start()) throw new InvalidOperationException($"Windows could not start {script}.");
        process.BeginOutputReadLine();
        process.BeginErrorReadLine();
        using var registration = cancellation.Register(() =>
        {
            try { if (!process.HasExited) process.Kill(entireProcessTree: true); } catch { }
        });
        await process.WaitForExitAsync(cancellation);
        if (process.ExitCode != 0) throw new InvalidOperationException($"{script} failed. See the log above.");
    }

    private async Task RefreshXeAsync(string? message = null)
    {
        try { ApplyXe(await RunXeToolAsync("status"), message); }
        catch (Exception ex) { XeStatusText.Text = ex.Message; }
    }

    private void ApplyXe(XeStatus status, string? message = null)
    {
        _xe = status;
        XeToggleButton.IsEnabled = status.Installed;
        XeToggleButton.Content = status.Enabled ? "Turn off" : "Use XE";
        XeInstallButton.Content = status.Installed ? "Reinstall" : "Install XE";
        AutomationProperties.SetName(XeToggleButton, status.Enabled ? "Play without the XE mod" : "Play with the XE mod");
        XeStatusText.Text = message ?? (!status.Installed
            ? "Not installed. Download from ModDB opens both downloads in your browser and installs them when they finish; Install XE takes archives you already have."
            : status.Enabled
                ? $"XE {status.Version} is on. It plays its own new save and hides Horizon Rally; your base save is kept."
                : $"XE {status.Version} is installed and off. The game runs as on the disc.")
            // A 1.0-only install from an earlier release (#901).
            + (message is null && status.Installed && !status.Hotfix ? " The 1.01 hotfix is missing: choose Reinstall with both downloads. Until then UDLC is hidden while XE is on (#901)." : "");
    }

    private async void InstallXeButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy) return;
        var picker = new OpenFileDialog
        {
            Title = "Choose the XE 1.0 download and the 1.01 hotfix",
            Filter = "XE mod archives (*.7z)|*.7z|All files|*.*",
            Multiselect = true
        };
        if (picker.ShowDialog(this) != true) return;
        await ChangeXeAsync("install", picker.FileNames,
            "XE is installed and on. Its first start creates a new save.");
    }

    // ModDB disallows automated downloads, so the player's browser fetches both
    // archives and the tool installs them from Downloads when they finish (#426).
    // The wait lasts up to four hours, so the button stops it while it runs, and
    // Done stops it too. Stopping is safe at any point: the install builds XE in a
    // staging folder and only renames it into place at the end.
    private CancellationTokenSource? _xeWait;

    private async void DownloadXeButton_Click(object sender, RoutedEventArgs e)
    {
        if (_xeWait is { } wait)
        {
            wait.Cancel();
            return;
        }
        if (_busy) return;
        await ChangeXeAsync("download", [],
            "XE is installed and on. Its first start creates a new save.");
    }

    private async void XeToggleButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || _xe is null) return;
        if (_xe.Enabled)
        {
            await ChangeXeAsync("disable", [], "XE is off. Your base save is used again.");
            return;
        }
        var answer = MessageBox.Show(this,
            "The XE mod adds cars and replaces the game's database.\n\n" +
            "It plays its own new save, so your current save is kept as it is, and it hides the " +
            "Horizon Rally expansion while it is on. Title update v4 is not used with XE.\n\nUse XE?",
            "Forza Horizon XE mod", MessageBoxButton.YesNo, MessageBoxImage.Information);
        if (answer == MessageBoxResult.Yes)
            await ChangeXeAsync("enable", [], "XE is on. It starts with a new save.");
    }

    private async Task ChangeXeAsync(string action, string[] archives, string success)
    {
        _busy = true;
        var waiting = action == "download";
        if (waiting)
        {
            // Only the download button stays live, as Stop waiting.
            _xeWait = new CancellationTokenSource();
            XeInstallButton.IsEnabled = XeToggleButton.IsEnabled = false;
            XeDownloadButton.Content = "Stop waiting";
            AutomationProperties.SetName(XeDownloadButton, "Stop waiting for the XE downloads");
        }
        else XeControls.IsEnabled = false;
        UpdatePrimaryButton();
        XeStatusText.Text = action switch
        {
            "install" => "Checking and extracting the XE archives. This takes a few minutes…",
            "download" => "Download both files on the ModDB pages that opened (XE by Teancum, 3.7 GB). " +
                          "Installing starts by itself when they finish in your Downloads folder…",
            _ => "Updating…"
        };
        try { ApplyXe(await RunXeToolAsync(action, archives, _xeWait?.Token ?? default), success); }
        catch (OperationCanceledException)
        {
            await RefreshXeAsync("Stopped waiting for the XE downloads. Download from ModDB opens the pages again; " +
                                 "Install XE takes archives you already have.");
            AppendLog("XE mod: stopped waiting for the downloads.");
        }
        catch (Exception ex)
        {
            await RefreshXeAsync(ex.Message);
            AppendLog($"XE mod: {ex.Message}");
        }
        finally
        {
            if (waiting)
            {
                _xeWait?.Dispose();
                _xeWait = null;
                XeDownloadButton.Content = "Download from ModDB";
                AutomationProperties.SetName(XeDownloadButton, "Open the XE mod's ModDB downloads and install them when they finish");
                XeInstallButton.IsEnabled = true;
            }
            _busy = false;
            XeControls.IsEnabled = true;
            UpdatePrimaryButton();
        }
    }

    private async Task<XeStatus> RunXeToolAsync(string action, string[]? archives = null,
        CancellationToken cancel = default)
    {
        if (_repositoryRoot is null || _stateRoot is null)
            throw new InvalidOperationException("Release source is not ready.");
        var start = new ProcessStartInfo
        {
            FileName = PowerShellExecutable(), WorkingDirectory = _repositoryRoot,
            UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardOutput = true, RedirectStandardError = true
        };
        foreach (var argument in new[] { "-NoLogo", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
            Path.Combine(_repositoryRoot, "tools", "manage-xe.ps1"), "-Action", action, "-StateRoot", _stateRoot })
            start.ArgumentList.Add(argument);
        foreach (var archive in archives ?? []) start.ArgumentList.Add(archive);
        using var process = Process.Start(start) ?? throw new InvalidOperationException("Windows could not start XE management.");
        var output = process.StandardOutput.ReadToEndAsync();
        var error = process.StandardError.ReadToEndAsync();
        using (cancel.Register(() =>
               {
                   try { if (!process.HasExited) process.Kill(entireProcessTree: true); } catch { }
               }))
            await process.WaitForExitAsync();
        cancel.ThrowIfCancellationRequested();
        var stdout = (await output).Trim();
        var stderr = (await error).Trim();
        var json = stdout[(stdout.LastIndexOf('\n') + 1)..];
        var status = json.StartsWith('{')
            ? JsonSerializer.Deserialize<XeStatus>(json, new JsonSerializerOptions { PropertyNameCaseInsensitive = true })
            : null;
        if (process.ExitCode != 0 || status is null)
            throw new InvalidOperationException(status?.Error ?? (string.IsNullOrWhiteSpace(stderr) ? "XE management stopped." : stderr));
        // install reports what it did; read the full status afterwards.
        return action == "install" ? await RunXeToolAsync("status") : status;
    }

    // ---- Custom radio stations (#445) ----------------------------------------

    private async void RadioButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || _repositoryRoot is null || _stateRoot is null) return;
        if (_panel is not (View.Dlc or View.Android or View.Radio or View.Mods)) _panelBeforeDlc = _panel;
        ShowPanel(View.Radio);
        await ChangeRadioAsync("list");
    }

    private void CloseRadioButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy) return;
        ShowPanel(_panelBeforeDlc);
        UpdatePrimaryButton();
    }

    private async void RadioNew_Click(object sender, RoutedEventArgs e)
    {
        if (_busy) return;
        await ChangeRadioAsync("create", value: "My Station",
            success: "Station added. Rename it, add a music folder or songs, then build stations.");
    }

    private async void RadioName_LostFocus(object sender, RoutedEventArgs e)
    {
        if (sender is not TextBox { Tag: RadioStation station } box) return;
        var name = box.Text.Trim();
        if (_busy || name.Length == 0 || name == station.Name)
        {
            box.Text = station.Name;
            return;
        }
        await ChangeRadioAsync("rename", station.Slot, name, success: $"Renamed to {name}.");
    }

    private void RadioName_KeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter && sender is TextBox) Keyboard.ClearFocus();
        else if (e.Key == Key.Escape && sender is TextBox { Tag: RadioStation station } box)
        {
            box.Text = station.Name;
            Keyboard.ClearFocus();
        }
    }

    private async void RadioKeepStock_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || sender is not CheckBox { Tag: RadioStation station } box) return;
        var keep = box.IsChecked == true;
        await ChangeRadioAsync("mode", station.Slot, keep ? "add" : "replace",
            success: keep ? "Your songs join the station's own." : "Only your songs play on this station.");
    }

    private async void RadioAddFolder_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || (sender as Button)?.Tag is not RadioStation station) return;
        var picker = new OpenFolderDialog { Title = $"Choose music folders for {station.Name}", Multiselect = true };
        if (picker.ShowDialog(this) == true)
            await ChangeRadioAsync("add", station.Slot, paths: picker.FolderNames, success: "Music added.");
    }

    private async void RadioAddFiles_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || (sender as Button)?.Tag is not RadioStation station) return;
        var picker = new OpenFileDialog
        {
            Title = $"Choose songs for {station.Name}", Multiselect = true,
            Filter = "Music|*.mp3;*.wav;*.flac;*.ogg;*.m4a;*.aac;*.opus;*.wma|All files|*.*"
        };
        if (picker.ShowDialog(this) == true)
            await ChangeRadioAsync("add", station.Slot, paths: picker.FileNames, success: "Songs added.");
    }

    private async void RadioClear_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || (sender as Button)?.Tag is not RadioStation station || station.Sources.Count == 0) return;
        await ChangeRadioAsync("remove", station.Slot, paths: [.. station.Sources],
            success: "Music cleared. Your files were not touched.");
    }

    private async void RadioLogo_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || (sender as Button)?.Tag is not RadioStation station) return;
        if (station.Logo is not null)
        {
            var answer = MessageBox.Show(this, "Choose a new logo? Choose No to go back to the station's own logo.",
                "Station logo", MessageBoxButton.YesNoCancel, MessageBoxImage.Question);
            if (answer == MessageBoxResult.Cancel) return;
            if (answer == MessageBoxResult.No)
            {
                await ChangeRadioAsync("clear-logo", station.Slot, success: "The station's own logo is back.");
                return;
            }
        }
        var picker = new OpenFileDialog { Title = $"Choose a PNG logo for {station.Name}", Filter = "PNG images|*.png" };
        if (picker.ShowDialog(this) == true)
            await ChangeRadioAsync("logo", station.Slot, paths: [picker.FileName],
                success: "Logo set. It is fitted into 210 by 100 pixels.");
    }

    private async void RadioDelete_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || (sender as Button)?.Tag is not RadioStation station) return;
        var answer = MessageBox.Show(this, $"Delete {station.Name}? {station.Replaces} plays as on the disc again " +
            "after you build stations. Your music files are not touched.",
            "Delete station", MessageBoxButton.YesNo, MessageBoxImage.Question);
        if (answer == MessageBoxResult.Yes)
            await ChangeRadioAsync("delete", station.Slot, success: "Station deleted. Build stations to apply.");
    }

    private async void RadioFfmpeg_Click(object sender, RoutedEventArgs e)
    {
        if (_busy) return;
        var picker = new OpenFileDialog { Title = "Choose ffmpeg.exe", Filter = "FFmpeg|ffmpeg.exe|Programs|*.exe" };
        if (picker.ShowDialog(this) == true)
            await ChangeRadioAsync("ffmpeg", paths: [picker.FileName], success: "FFmpeg found. Build stations when ready.");
    }

    private async void RadioBuild_Click(object sender, RoutedEventArgs e)
    {
        if (_busy) return;
        await ChangeRadioAsync("build", success: "Stations built. They play from the next start.");
    }

    private async Task ChangeRadioAsync(string action, string slot = "", string value = "",
        IEnumerable<string>? paths = null, string? success = null)
    {
        _busy = true;
        RadioControls.IsEnabled = false;
        RadioList.IsEnabled = false;
        UpdatePrimaryButton();
        RadioStatusText.Text = action switch
        {
            "build" => "Encoding your music and building the stations. Long playlists take a few minutes…",
            "list" => "Reading stations…",
            _ => "Updating…"
        };
        try
        {
            var result = await RunRadioToolAsync(action, slot, value, paths);
            // build reports what it wrote; read the stations afterwards.
            if (action == "build") result = await RunRadioToolAsync("list");
            ApplyRadio(result, success);
        }
        catch (Exception ex)
        {
            try { ApplyRadio(await RunRadioToolAsync("list"), ex.Message); }
            catch { RadioStatusText.Text = ex.Message; }
            AppendLog($"Radio: {ex.Message}");
        }
        finally
        {
            _busy = false;
            RadioControls.IsEnabled = true;
            RadioList.IsEnabled = true;
            UpdatePrimaryButton();
        }
    }

    private void ApplyRadio(RadioStatus status, string? message)
    {
        RadioList.ItemsSource = status.Stations;
        RadioEmptyText.Visibility = status.Stations.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        RadioNewButton.IsEnabled = status.FreeSlots.Count > 0;
        RadioFfmpegButton.Visibility = status.Ffmpeg is null ? Visibility.Visible : Visibility.Collapsed;
        RadioStatusText.Text = message ?? (status.Ffmpeg is null && status.Stations.Count > 0
            ? "Building stations needs FFmpeg to encode the music. Install it (winget install Gyan.FFmpeg) or locate ffmpeg.exe."
            : status.OutOfDate
                ? "Changes are not built yet. Choose Build stations."
                : status.Stations.Count == 0 ? "" : "Built and on. The stations play from the next start.");
    }

    private async Task<RadioStatus> RunRadioToolAsync(string action, string slot = "", string value = "",
        IEnumerable<string>? paths = null)
    {
        if (_repositoryRoot is null || _stateRoot is null)
            throw new InvalidOperationException("Release source is not ready.");
        var start = new ProcessStartInfo
        {
            FileName = PowerShellExecutable(), WorkingDirectory = _repositoryRoot,
            UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardOutput = true, RedirectStandardError = true
        };
        foreach (var argument in new[] { "-NoLogo", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
            Path.Combine(_repositoryRoot, "tools", "manage-radio.ps1"), "-Action", action, "-StateRoot", _stateRoot })
            start.ArgumentList.Add(argument);
        if (slot.Length > 0) { start.ArgumentList.Add("-Slot"); start.ArgumentList.Add(slot); }
        if (value.Length > 0) { start.ArgumentList.Add("-Value"); start.ArgumentList.Add(value); }
        foreach (var path in paths ?? []) start.ArgumentList.Add(path);
        using var process = Process.Start(start) ?? throw new InvalidOperationException("Windows could not start radio management.");
        var output = process.StandardOutput.ReadToEndAsync();
        var error = process.StandardError.ReadToEndAsync();
        await process.WaitForExitAsync();
        var stdout = (await output).Trim();
        var stderr = (await error).Trim();
        var json = stdout[(stdout.LastIndexOf('\n') + 1)..];
        var status = json.StartsWith('{')
            ? JsonSerializer.Deserialize<RadioStatus>(json, new JsonSerializerOptions { PropertyNameCaseInsensitive = true })
            : null;
        if (process.ExitCode != 0 || status is null || status.Error is not null)
            throw new InvalidOperationException(status?.Error ?? (string.IsNullOrWhiteSpace(stderr) ? "Radio management stopped." : stderr));
        return status;
    }

    public sealed class RadioStatus
    {
        public List<RadioStation> Stations { get; set; } = [];
        [JsonPropertyName("free_slots")] public List<string> FreeSlots { get; set; } = [];
        public string? Ffmpeg { get; set; }
        [JsonPropertyName("out_of_date")] public bool OutOfDate { get; set; }
        public string? Error { get; set; }
    }

    public sealed class RadioStation
    {
        public string Slot { get; set; } = "";
        public string Name { get; set; } = "";
        public string Mode { get; set; } = "replace";
        public List<string> Sources { get; set; } = [];
        public string? Logo { get; set; }
        public int Tracks { get; set; }
        public List<string> Missing { get; set; } = [];
        public string Replaces { get; set; } = "";
        public bool KeepStock => Mode == "add";
        public string LogoText => Logo is null ? "Logo" : "Change logo";
        public string StatusText =>
            $"Instead of {Replaces} · {Tracks} {(Tracks == 1 ? "song" : "songs")}" +
            (Missing.Count > 0 ? $" · {Missing.Count} missing" : "") +
            (Logo is null ? "" : " · own logo");
    }

    public sealed class XeStatus
    {
        public bool Installed { get; set; }
        public bool Enabled { get; set; }
        public string? Version { get; set; }
        // Absent before #901: count an install as complete unless it says otherwise.
        public bool Hotfix { get; set; } = true;
        public string? Error { get; set; }
    }

    public sealed class TitleUpdateStatus
    {
        public bool Installed { get; set; }
        public bool Use { get; set; }
        public bool Built { get; set; }
        public bool Club { get; set; }
        public Dictionary<string, string> Profiles { get; set; } = [];
        [JsonPropertyName("pre_v4_backups")] public List<string> PreV4Backups { get; set; } = [];
    }

    private async void InstallUdlcButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy) return;
        var picker = new OpenFileDialog
        {
            Title = "Choose the UDLC zip and optionally the Traffic Car Unlocker zip",
            Filter = "UDLC archives (*.zip)|*.zip|All files|*.*", Multiselect = true
        };
        if (picker.ShowDialog(this) == true) await ChangeUdlcAsync(picker.FileNames);
    }

    private async void DownloadUdlcButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy) return;
        await ChangeUdlcAsync([], download: true);
    }

    private async Task ChangeUdlcAsync(string[] archives, bool download = false)
    {
        _busy = true;
        UdlcControls.IsEnabled = DlcControls.IsEnabled = DlcList.IsEnabled = false;
        UpdatePrimaryButton();
        UdlcStatusText.Text = download
            ? "Download UDLCv1.2.zip on the ModDB page that opened (UDLC Pack by Warshack4874, about 1 GB). " +
              "Installing starts by itself when it finishes in your Downloads folder…"
            : "Checking and extracting the UDLC archives. This takes a few minutes…";
        try
        {
            await RunDlcToolAsync("udlc", archives: archives, download: download,
                traffic: download && UdlcTrafficCheckBox.IsChecked == true);
            ApplyDlcResult(await RunDlcToolAsync("list"));
        }
        catch (Exception ex)
        {
            try { ApplyDlcResult(await RunDlcToolAsync("list")); } catch { }
            UdlcStatusText.Text = ex.Message;
            AppendLog($"UDLC Pack: {ex.Message}");
        }
        finally
        {
            _busy = false;
            UdlcControls.IsEnabled = DlcControls.IsEnabled = DlcList.IsEnabled = true;
            UpdatePrimaryButton();
        }
    }

    private async void ImportDlcButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy) return;
        var picker = new OpenFileDialog
        {
            Title = "Choose your FH1 DLC packages or ZIPs (several at once are fine)",
            Filter = "DLC packages and ZIPs|*.*", Multiselect = true
        };
        if (picker.ShowDialog(this) == true)
            await ChangeDlcAsync("import", picker.FileNames, success: "Import verified. Enable individual packages when ready to test them.");
    }

    private async void ImportDlcFolderButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy) return;
        var picker = new OpenFolderDialog { Title = "Choose your FH1 DLC folders (subfolders are searched too)", Multiselect = true };
        if (picker.ShowDialog(this) == true)
            await ChangeDlcAsync("import", picker.FolderNames, success: "Import verified. Enable individual packages when ready to test them.");
    }

    private async void ToggleDlcButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busy || (sender as Button)?.Tag is not DlcPackage package) return;
        if (package.Enabled && package.PackageId == "4D5309C900000729" && MessageBox.Show(this,
                "Cars you own from UDLC are hidden while it is off, and the game picks another car for you. " +
                "They come back when you turn UDLC on again. Turn UDLC off?",
                "UDLC Pack", MessageBoxButton.YesNo, MessageBoxImage.Information) != MessageBoxResult.Yes) return;
        await ChangeDlcAsync(package.Enabled ? "disable" : "enable", packageId: package.PackageId,
            success: "Updated. Applies at the next start; saves were not changed.");
    }

    private void CloseDlcButton_Click(object sender, RoutedEventArgs e)
    {
        // Leaving stops waiting for the XE downloads; other DLC work finishes first.
        if (_xeWait is { } wait) wait.Cancel();
        else if (_busy) return;
        ShowPanel(_panelBeforeDlc);
        UpdatePrimaryButton();
    }

    private async Task ChangeDlcAsync(string action, string[]? source = null, string? packageId = null, string success = "")
    {
        _busy = true;
        DlcControls.IsEnabled = false;
        DlcList.IsEnabled = false;
        UdlcControls.IsEnabled = false;
        UpdatePrimaryButton();
        DlcStatusText.Text = action == "import" ? "Verifying and importing packages…" :
            action == "enable" && packageId == "6F6992766050D818245ADD408031E280FB5F4E634D"
                ? "Verifying Rally and preparing its assets…" : "Reading content…";
        try
        {
            ApplyDlcResult(await RunDlcToolAsync(action, source, packageId));
            DlcStatusText.Text = success;
        }
        catch (Exception ex)
        {
            // A batch may have completed some package transactions before an
            // I/O failure. Refresh so the list always reflects disk state.
            try { ApplyDlcResult(await RunDlcToolAsync("list")); } catch { }
            DlcStatusText.Text = ex.Message;
            AppendLog($"DLC: {ex.Message}");
        }
        finally
        {
            _busy = false;
            DlcControls.IsEnabled = true;
            DlcList.IsEnabled = true;
            UdlcControls.IsEnabled = true;
            UpdatePrimaryButton();
        }
    }

    private async Task<DlcResult> RunDlcToolAsync(string action, string[]? source = null, string? packageId = null,
        string[]? archives = null, bool download = false, bool traffic = false)
    {
        if (_repositoryRoot is null || _stateRoot is null)
            throw new InvalidOperationException("Release source is not ready.");
        var start = new ProcessStartInfo
        {
            FileName = PowerShellExecutable(), WorkingDirectory = _repositoryRoot,
            UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardOutput = true, RedirectStandardError = true
        };
        foreach (var argument in new[] { "-NoLogo", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
            Path.Combine(_repositoryRoot, "tools", "manage-dlc.ps1"), "-Action", action, "-StateRoot", _stateRoot })
            start.ArgumentList.Add(argument);
        if (source is { Length: > 0 }) { start.ArgumentList.Add("-InputPath"); start.ArgumentList.Add(source[0]); }
        if (packageId is not null) { start.ArgumentList.Add("-PackageId"); start.ArgumentList.Add(packageId); }
        if (download)
            foreach (var argument in new[] { "-Find", "-OpenPages", "-Wait", "14400" }) start.ArgumentList.Add(argument);
        if (traffic) start.ArgumentList.Add("-Traffic");
        // Further import sources travel as remaining arguments, like UDLC archives.
        foreach (var archive in (archives ?? []).Concat(source?.Skip(1) ?? [])) start.ArgumentList.Add(archive);
        if (action == "udlc")
            AppendLog($"UDLC command: {start.FileName} " + string.Join(" ", start.ArgumentList.Select(argument => $"\"{argument}\"")));
        using var process = Process.Start(start) ?? throw new InvalidOperationException("Windows could not start DLC management.");
        var output = process.StandardOutput.ReadToEndAsync();
        var error = process.StandardError.ReadToEndAsync();
        await process.WaitForExitAsync();
        var stdout = await output;
        var stderr = await error;
        var json = stdout.Trim();
        json = json[(json.LastIndexOf('\n') + 1)..];
        var result = json.StartsWith('{')
            ? JsonSerializer.Deserialize<DlcResult>(json, new JsonSerializerOptions { PropertyNameCaseInsensitive = true })
            : null;
        if (process.ExitCode != 0 || result?.Error is not null)
            throw new InvalidOperationException(result?.Error ?? (string.IsNullOrWhiteSpace(stderr) ? "DLC management stopped." : stderr.Trim()));
        return result ?? throw new InvalidDataException("DLC management returned an invalid result.");
    }

    private void ApplyDlcResult(DlcResult result)
    {
        DlcList.ItemsSource = result.Packages;
        DlcEmptyText.Visibility = result.Packages.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        var udlc = result.Packages.Find(package => package.PackageId == "4D5309C900000729");
        var traffic = result.Packages.Exists(package => package.PackageId == "4D5309C900000732");
        UdlcStatusText.Text = udlc is null
            ? "Not installed. Download from ModDB opens the UDLC page in your browser and installs it when the download finishes; Install UDLC takes a zip you already have."
            : $"UDLC is {(udlc.Enabled ? "on" : "off")}. Traffic Car Unlocker is {(traffic ? "installed" : "not installed")}.";
    }

    public sealed class DlcResult
    {
        public List<DlcPackage> Packages { get; set; } = [];
        public string? Error { get; set; }
    }

    public sealed class DlcPackage
    {
        [JsonPropertyName("package_id")] public string PackageId { get; set; } = "";
        [JsonPropertyName("display_name")] public string DisplayName { get; set; } = "";
        public bool Enabled { get; set; }
        public string Status { get; set; } = "";
        public string Source { get; set; } = "";
        public string? Author { get; set; }
        public string CommunityText => Source == "community"
            ? string.IsNullOrWhiteSpace(Author) ? "Community" : $"Community, by {Author}" : "";
        [JsonPropertyName("rally_assets_cached")] public bool RallyAssetsCached { get; set; }
        public bool CanToggle => Status == "gameplay_unverified" ||
            (Enabled && (Status == "missing" || Status == "metadata_invalid"));
        public string ToggleText => Enabled ? "Disable" : "Enable";
        public string ToggleAccessibleName => $"{ToggleText} {DisplayName}";
        public string StatusText => Status switch
        {
            "missing" => "Content or header missing. Import the original package again.",
            "metadata_invalid" => "Import record damaged. Import the original package again to repair it.",
            "conflict" => "Both enabled and disabled copies exist. Check the content folder.",
            "unmanaged" => "Content imported outside the launcher. Management unavailable.",
            _ when Enabled && PackageId == "6F6992766050D818245ADD408031E280FB5F4E634D" =>
                RallyAssetsCached ? "Enabled · Assets cached · Gameplay unverified" :
                    "Enabled · Assets not prepared · Gameplay unverified",
            _ => $"{(Enabled ? "Enabled" : "Disabled")} · Gameplay unverified"
        };
    }

    private void CloseGraphicsButton_Click(object sender, RoutedEventArgs e)
    {
        ShowPanel(_panelBeforeGraphics == View.Graphics ? View.Setup : _panelBeforeGraphics);
        UpdatePrimaryButton();
    }

    private const string InGameHint = "Everything else is in the game: press F6 while playing.";

    private string? HostConfigFile => _stateRoot is null ? null : Path.Combine(_stateRoot, "config", "pinyon_shift.toml");

    private void LoadGraphicsSettingsDirect()
    {
        var path = HostConfigFile;
        var values = path is not null && File.Exists(path)
            ? GameConfig.Read(path)
            : new Dictionary<string, string>(StringComparer.Ordinal);
        string Get(string key, string fallback) =>
            values.TryGetValue(key, out var v) && !string.IsNullOrWhiteSpace(v) ? v : fallback;

        SelectTag(RendererComboBox, Get("pinyon_shift_native_renderer", "native"));
        SelectTag(NativeQualityComboBox, Get("pinyon_shift_native_renderer_quality", "4"));
        var tw = Get("pinyon_shift_native_target_width", "0");
        var th = Get("pinyon_shift_native_target_height", "0");
        SelectTag(TargetResolutionComboBox, $"{tw}x{th}");
        if (TargetResolutionComboBox.SelectedItem is null) TargetResolutionComboBox.SelectedIndex = 0;
        SelectTag(DisplayModeComboBox, Get("display_mode", "borderless"));
        SelectTag(VsyncModeComboBox, Get("present_vsync_mode", "auto"));
        SelectTag(OutputScalingComboBox, Get("present_effect", "bilinear"));
        SelectTag(FpsLimitComboBox, Get("host_present_fps_limit", "0"));
        if (FpsLimitComboBox.SelectedItem is null) FpsLimitComboBox.SelectedIndex = 0;
        NativeAudioCheckBox.IsChecked = !string.Equals(Get("pinyon_shift_native_audio", "true"), "false", StringComparison.OrdinalIgnoreCase);
        TreasureMapCheckBox.IsChecked = !string.Equals(Get("pinyon_shift_dlc_treasure_map", "true"), "false", StringComparison.OrdinalIgnoreCase);
        UpdateResolutionLine();
        UpdateRecommendationText();
    }

    private bool SaveGraphicsSettingsDirect(string success)
    {
        var path = HostConfigFile;
        if (path is null) return false;
        SetGraphicsControlsEnabled(false);
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            if (!File.Exists(path)) File.WriteAllText(path, "# Pinyon Shift host configuration\n");

            var renderer = SelectedTag(RendererComboBox);
            var quality = SelectedTag(NativeQualityComboBox);
            var resParts = SelectedTag(TargetResolutionComboBox).Split('x');
            var tw = resParts.Length == 2 ? resParts[0] : "0";
            var th = resParts.Length == 2 ? resParts[1] : "0";
            var displayMode = SelectedTag(DisplayModeComboBox);
            var vsyncMode = SelectedTag(VsyncModeComboBox);
            var upscaler = SelectedTag(OutputScalingComboBox);
            var fpsLimit = SelectedTag(FpsLimitComboBox);
            var nativeAudio = NativeAudioCheckBox.IsChecked == true ? "true" : "false";
            var treasureMap = TreasureMapCheckBox.IsChecked == true ? "true" : "false";

            var updates = new List<(string Key, string Value)>
            {
                ("gpu_backend", "\"vulkan\""),
                ("pinyon_shift_native_renderer", $"\"{renderer}\""),
                ("pinyon_shift_native_renderer_quality", quality),
                ("pinyon_shift_native_renderer_bypass_stage", "4"),
                ("pinyon_shift_native_target_width", tw),
                ("pinyon_shift_native_target_height", th),
                ("display_mode", $"\"{displayMode}\""),
                ("fullscreen", displayMode == "windowed" ? "false" : "true"),
                ("present_vsync_mode", $"\"{vsyncMode}\""),
                ("present_effect", $"\"{upscaler}\""),
                ("host_present_fps_limit", fpsLimit),
                ("pinyon_shift_native_audio", nativeAudio),
                ("pinyon_shift_dlc_treasure_map", treasureMap),
            };
            if (vsyncMode is "off" or "adaptive") updates.Add(("vsync", "false"));
            else if (vsyncMode is "on" or "mailbox") updates.Add(("vsync", "true"));

            BackupHostConfig(path);
            GameConfig.Update(path, updates, backup: false);
            GraphicsStatusText.Text = success;
            UpdateSummary();
            return true;
        }
        catch (Exception ex)
        {
            GraphicsStatusText.Text = $"No settings were changed: {ex.Message}";
            return false;
        }
        finally
        {
            SetGraphicsControlsEnabled(true);
        }
    }

    private static void BackupHostConfig(string path)
    {
        if (!File.Exists(path)) return;
        var dir = Path.Combine(Path.GetDirectoryName(path)!, "backups");
        Directory.CreateDirectory(dir);
        var stamp = DateTime.UtcNow.ToString("yyyyMMddTHHmmssfffZ");
        File.Copy(path, Path.Combine(dir, $"pinyon_shift-{stamp}.toml"), overwrite: true);
    }

    private void SaveGraphicsButton_Click(object sender, RoutedEventArgs e)
    {
        if (!SaveGraphicsSettingsDirect("Saved. Applies at the next start.")) return;
        CloseGraphicsButton_Click(sender, e);
    }

    private void ResetGraphicsButton_Click(object sender, RoutedEventArgs e)
    {
        var path = HostConfigFile;
        if (path is null) return;
        if (MessageBox.Show(this,
                "Reset graphics settings to Native ForzaTech defaults? Your current pinyon_shift.toml will be backed up first.",
                "Reset runtime settings", MessageBoxButton.OKCancel, MessageBoxImage.Warning) != MessageBoxResult.OK)
            return;
        BackupHostConfig(path);
        SelectTag(RendererComboBox, "native");
        SelectTag(NativeQualityComboBox, "4");
        SelectTag(TargetResolutionComboBox, "0x0");
        SelectTag(DisplayModeComboBox, "borderless");
        SelectTag(VsyncModeComboBox, "auto");
        SelectTag(OutputScalingComboBox, "bilinear");
        SelectTag(FpsLimitComboBox, "0");
        NativeAudioCheckBox.IsChecked = true;
        TreasureMapCheckBox.IsChecked = true;
        SaveGraphicsSettingsDirect("Reset to Native ForzaTech defaults.");
    }

    private void RestoreGraphicsButton_Click(object sender, RoutedEventArgs e)
    {
        var path = HostConfigFile;
        if (path is null) return;
        var backupDir = Path.Combine(Path.GetDirectoryName(path)!, "backups");
        var newest = Directory.Exists(backupDir)
            ? Directory.EnumerateFiles(backupDir, "pinyon_shift-*.toml")
                .OrderByDescending(File.GetLastWriteTimeUtc).FirstOrDefault()
            : null;
        if (newest is null)
        {
            GraphicsStatusText.Text = "No settings backup is available.";
            return;
        }
        BackupHostConfig(path);
        File.Copy(newest, path, overwrite: true);
        LoadGraphicsSettingsDirect();
        GraphicsStatusText.Text = "Backup restored. Applies at the next start.";
        UpdateSummary();
    }

    private static string SelectedTag(ComboBox comboBox) =>
        (comboBox.SelectedItem as ComboBoxItem)?.Tag?.ToString() ?? throw new InvalidOperationException("Choose a setting first.");

    private void ApplyGraphicsResult(GraphicsResult result)
    {
        _graphicsSettings = result.Settings;
        SelectTag(OutputScalingComboBox, string.IsNullOrWhiteSpace(result.Settings.OutputScaling)
            ? "bilinear" : result.Settings.OutputScaling);
        TreasureMapCheckBox.IsChecked = result.Settings.TreasureMap;
        UpdateResolutionLine();
        UpdateRecommendationText();
    }

    private GraphicsSettings? _graphicsSettings;

    private void GraphicsChoice_SelectionChanged(object sender, SelectionChangedEventArgs e) =>
        UpdateResolutionLine();

    // The resolution line's verb for an output scaling tag. The build stages
    // AMD's FidelityFX runtime and NVIDIA's DLSS runtime beside the game; DLSS
    // needs an RTX GPU and otherwise runs as FSR 1, as the in-game line says.
    private static string UpscalerVerb(string? scaling) => scaling switch
    {
        "fsr" => "FSR 1 upscales",
        "fsr2" => "FSR 2 upscales",
        "fsr3" => "FSR 3 upscales",
        "dlss" => "DLSS (FSR 1 without an RTX GPU) upscales",
        _ => "stretched",
    };

    // What the game renders and what reaches the screen, as the in-game
    // display settings say it: the scaled 1280 x 720 image, fitted to the
    // display (or the window) with the chosen output scaling.
    private void UpdateResolutionLine()
    {
        if (ResolutionLineText is null || RendererComboBox is null || TargetResolutionComboBox is null) return;
        var renderer = (RendererComboBox.SelectedItem as ComboBoxItem)?.Tag?.ToString() ?? "native";
        var resTag = (TargetResolutionComboBox.SelectedItem as ComboBoxItem)?.Tag?.ToString() ?? "0x0";
        var resText = resTag == "0x0" ? "Desktop resolution" : resTag.Replace("x", " × ");
        var scaling = (OutputScalingComboBox?.SelectedItem as ComboBoxItem)?.Tag?.ToString() ?? "bilinear";
        var rendererDesc = string.Equals(renderer, "xenos", StringComparison.OrdinalIgnoreCase)
            ? "Xenos (Xbox 360 legacy renderer)"
            : $"Native ForzaTech Vulkan 1.3 ({(NativeQualityComboBox?.SelectedItem as ComboBoxItem)?.Content ?? "Retail Pure"})";
        ResolutionLineText.Text = $"{rendererDesc} · {resText} · Output scaling: {UpscalerVerb(scaling)}.";
        UpdateRecommendationText();
    }

    private (int Width, int Height)? OutputSize(GraphicsSettings? settings)
    {
        (int Width, int Height)? area;
        if (settings is null || settings.Fullscreen)
        {
            area = DisplaySize(settings?.Monitor ?? 0);
        }
        else
        {
            // The game sizes its window in logical pixels, 1280 x 720 unless set.
            var dpi = VisualTreeHelper.GetDpi(this);
            area = ((int)Math.Round((settings.WindowWidth > 0 ? settings.WindowWidth : 1280) * dpi.DpiScaleX),
                    (int)Math.Round((settings.WindowHeight > 0 ? settings.WindowHeight : 720) * dpi.DpiScaleY));
        }
        if (area is not var (width, height) || width <= 0 || height <= 0) return null;
        if (settings is not null && !settings.Letterbox) return (width, height);
        // Letterboxed to the game's 16:9.
        return (long)width * 9 > (long)height * 16 ? (height * 16 / 9, height) : (width, width * 9 / 16);
    }

    // The display mode of the game's monitor: 0 and 1 are the primary, 2 on
    // the other displays in Windows' order.
    private static DevMode? DisplayMode(int monitor)
    {
        string? deviceName = null;
        if (monitor > 1)
        {
            var others = new List<string>();
            var device = new DisplayDevice { cb = System.Runtime.InteropServices.Marshal.SizeOf<DisplayDevice>() };
            for (uint index = 0; EnumDisplayDevices(null, index, ref device, 0); index++)
            {
                if ((device.StateFlags & 0x1) != 0 && (device.StateFlags & 0x4) == 0) others.Add(device.DeviceName);
                device.cb = System.Runtime.InteropServices.Marshal.SizeOf<DisplayDevice>();
            }
            if (monitor - 2 < others.Count) deviceName = others[monitor - 2];
        }
        var mode = new DevMode { dmSize = (short)System.Runtime.InteropServices.Marshal.SizeOf<DevMode>() };
        return EnumDisplaySettings(deviceName, -1, ref mode) ? mode : null;
    }

    private static (int Width, int Height)? DisplaySize(int monitor) =>
        DisplayMode(monitor) is { } mode ? (mode.dmPelsWidth, mode.dmPelsHeight) : null;

    // Its refresh rate, or 0 if unknown.
    private static int DisplayRefresh(int monitor) => DisplayMode(monitor)?.dmDisplayFrequency ?? 0;

    [System.Runtime.InteropServices.DllImport("user32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
    private static extern bool EnumDisplaySettings(string? deviceName, int modeNum, ref DevMode devMode);

    [System.Runtime.InteropServices.DllImport("user32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
    private static extern bool EnumDisplayDevices(string? device, uint deviceIndex, ref DisplayDevice displayDevice,
        uint flags);

    [System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential,
        CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
    private struct DisplayDevice
    {
        public int cb;
        [System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.ByValTStr, SizeConst = 32)]
        public string DeviceName;
        [System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.ByValTStr, SizeConst = 128)]
        public string DeviceString;
        public int StateFlags;
        [System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.ByValTStr, SizeConst = 128)]
        public string DeviceID;
        [System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.ByValTStr, SizeConst = 128)]
        public string DeviceKey;
    }

    [System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential,
        CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
    private struct DevMode
    {
        [System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.ByValTStr, SizeConst = 32)]
        public string dmDeviceName;
        public short dmSpecVersion;
        public short dmDriverVersion;
        public short dmSize;
        public short dmDriverExtra;
        public int dmFields;
        public int dmPositionX;
        public int dmPositionY;
        public int dmDisplayOrientation;
        public int dmDisplayFixedOutput;
        public short dmColor;
        public short dmDuplex;
        public short dmYResolution;
        public short dmTTOption;
        public short dmCollate;
        [System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.ByValTStr, SizeConst = 32)]
        public string dmFormName;
        public short dmLogPixels;
        public int dmBitsPerPel;
        public int dmPelsWidth;
        public int dmPelsHeight;
        public int dmDisplayFlags;
        public int dmDisplayFrequency;
        public int dmICMMethod;
        public int dmICMIntent;
        public int dmMediaType;
        public int dmDitherType;
        public int dmReserved1;
        public int dmReserved2;
        public int dmPanningWidth;
        public int dmPanningHeight;
    }

    private static void SelectTag(ComboBox comboBox, string value)
    {
        comboBox.SelectedItem = comboBox.Items.OfType<ComboBoxItem>()
            .FirstOrDefault(item => string.Equals(item.Tag?.ToString(), value, StringComparison.OrdinalIgnoreCase));
    }

    private void SetGraphicsControlsEnabled(bool enabled)
    {
        RendererComboBox.IsEnabled = enabled;
        NativeQualityComboBox.IsEnabled = enabled;
        TargetResolutionComboBox.IsEnabled = enabled;
        DisplayModeComboBox.IsEnabled = enabled;
        VsyncModeComboBox.IsEnabled = enabled;
        OutputScalingComboBox.IsEnabled = enabled;
        FpsLimitComboBox.IsEnabled = enabled;
        NativeAudioCheckBox.IsEnabled = enabled;
        TreasureMapCheckBox.IsEnabled = enabled;
        SaveGraphicsButton.IsEnabled = enabled;
        ResetGraphicsButton.IsEnabled = enabled;
        RestoreGraphicsButton.IsEnabled = enabled;
        if (!enabled) UseRecommendedButton.IsEnabled = false;
    }

    private sealed record ProgressMessage(string? Stage, int Percent, string? Message);
    private sealed record SetupFailure(
        [property: JsonPropertyName("message")] string? Message,
        [property: JsonPropertyName("step")] string? Step,
        [property: JsonPropertyName("exit_code")] JsonElement? ExitCode,
        [property: JsonPropertyName("build_log")] string? BuildLog,
        [property: JsonPropertyName("error_excerpt")] JsonElement? ErrorExcerpt,
        [property: JsonPropertyName("hint")] string? Hint,
        [property: JsonPropertyName("error_kind")] string? ErrorKind = null);
    private sealed record LaunchResult(
        [property: JsonPropertyName("result")] string? Result,
        [property: JsonPropertyName("crash_id")] string? CrashId,
        [property: JsonPropertyName("bundle")] string? Bundle,
        [property: JsonPropertyName("issue_url")] string? IssueUrl,
        [property: JsonPropertyName("exit_code")] long ExitCode,
        [property: JsonPropertyName("config")] string? Config = null,
        [property: JsonPropertyName("graphics_driver")] string? GraphicsDriver = null,
        [property: JsonPropertyName("graphics_memory")] bool GraphicsMemory = false,
        [property: JsonPropertyName("disc_read_error")] bool DiscReadError = false,
        [property: JsonPropertyName("missing_file")] string? MissingFile = null);
    private sealed record CrashReport(
        [property: JsonPropertyName("crash_id")] string CrashId,
        [property: JsonPropertyName("bundle")] string Bundle,
        [property: JsonPropertyName("issue_url")] string IssueUrl,
        [property: JsonPropertyName("exit_code_hex")] string? ExitCodeHex,
        [property: JsonPropertyName("graphics_driver")] string? GraphicsDriver = null,
        [property: JsonPropertyName("graphics_memory")] bool GraphicsMemory = false,
        [property: JsonPropertyName("disc_read_error")] bool DiscReadError = false,
        [property: JsonPropertyName("missing_file")] string? MissingFile = null);
    private sealed record GraphicsResult(
        [property: JsonPropertyName("backup_path")] string? BackupPath,
        [property: JsonPropertyName("settings")] GraphicsSettings Settings,
        [property: JsonPropertyName("restart_required")] bool RestartRequired);
    private sealed record GraphicsSettings(
        [property: JsonPropertyName("anisotropy")] int Anisotropy,
        [property: JsonPropertyName("post_effect")] string PostEffect,
        [property: JsonPropertyName("disable_motion_blur")] bool DisableMotionBlur,
        [property: JsonPropertyName("disable_depth_of_field")] bool DisableDepthOfField,
        [property: JsonPropertyName("preset")] string Preset,
        [property: JsonPropertyName("game_preset")] string? GamePreset,
        [property: JsonPropertyName("resolution_scale")] int ResolutionScale,
        [property: JsonPropertyName("graphics_api")] string? GraphicsApi,
        [property: JsonPropertyName("output_scaling")] string? OutputScaling,
        [property: JsonPropertyName("fullscreen")] bool Fullscreen,
        [property: JsonPropertyName("monitor")] int Monitor,
        [property: JsonPropertyName("window_width")] int WindowWidth,
        [property: JsonPropertyName("window_height")] int WindowHeight,
        [property: JsonPropertyName("letterbox")] bool Letterbox,
        [property: JsonPropertyName("treasure_map")] bool TreasureMap,
        [property: JsonPropertyName("clear_memory_page_state")] bool ClearMemoryPageState,
        [property: JsonPropertyName("vsync")] bool Vsync);
}
