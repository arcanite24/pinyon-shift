using System.Text;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.Media;
using Avalonia.Platform.Storage;
using Avalonia.Threading;
using PinyonShift.Launcher.Setup;

namespace PinyonShift.Launcher.Desktop;

// Cross-platform Avalonia launcher for Binary-Release Pinyon Shift v2:
// 1-click import of Forza Horizon (USA, MS-2505) ISO + Title Update 4
// (tu00000001_00000000) directly via shared GameInstaller, zero compilers,
// Native ForzaTech promoted defaults, and save-safe binary GitHub self-updates.
public partial class MainWindow : Window
{
    private const string Repository = "https://github.com/arcanite24/pinyon-shift";
    private enum Mode { Loading, Setup, Installing, Ready, Playing, Crashed }

    private Installation? _installation;
    private string? _discImage;
    private string? _titleUpdatePath;
    private Mode _mode = Mode.Loading;
    private CancellationTokenSource? _cancel;
    private readonly StringBuilder _log = new();
    private StreamWriter? _sessionLog;
    private bool _busy;
    private bool _updateChecked;
    private readonly List<string> _portableNotes = [];

    public MainWindow()
    {
        InitializeComponent();
        VersionText.Text = $"Pinyon Shift {Installation.Version} · Not affiliated with Microsoft or Playground Games";
        AddHandler(DragDrop.DropEvent, OnDrop);
        AddHandler(DragDrop.DragOverEvent, OnDragOver);
        AddHandler(DragDrop.DragLeaveEvent, (_, _) => DropOverlay.IsVisible = false);
        Opened += async (_, _) => await LoadAsync();
    }

    private IBrush Brush(string key) => (IBrush)this.FindResource(key)!;

    private async Task LoadAsync(string? installRoot = null)
    {
        _busy = true;
        IsEnabled = false;
        try
        {
            if (Installation.PortableRequested) _portableNotes.AddRange(Installation.PreparePortable());
            _installation = await Installation.OpenAsync(installRoot);
        }
        catch (Exception error)
        {
            Headline.Text = Installation.PortableRequested && error is IOException
                ? "Portable folder is not writable" : "Something is missing";
            Subhead.Text = error.Message;
            SetupPanel.IsVisible = false;
            PrimaryButton.IsVisible = false;
            return;
        }
        finally
        {
            _busy = false;
            IsEnabled = true;
        }
        StartSessionLog();
        foreach (var note in _portableNotes) AppendLog(note);
        _portableNotes.Clear();
        AppendLog($"Launcher root: {_installation.Root}");
        AppendLog($"Data root: {_installation.StateRoot}");
        AppendLog($"Game executable: {_installation.Executable}");
        if (!_updateChecked)
        {
            _updateChecked = true;
            _ = StartUpdateCheckAsync();
        }
        ShowInstallLocation();
        var status = _installation.Status();
        if (status.BaseGameReady)
            DiscText.Text = "1. Base game files verified ✓";
        if (status.TitleUpdateReady)
            Tu4Text.Text = "2. Title Update 4 verified ✓";
        ShowMode(_installation.IsReady() ? Mode.Ready : Mode.Setup);
        if (_mode == Mode.Ready) await DetectPendingReportAsync();
    }

    private void ShowInstallLocation()
    {
        if (_installation is null) return;
        InstallText.Text = Installation.PortableRequested
            ? $"Portable: {Installation.PortableRoot}. Everything stays in this folder (~9 GB free)."
            : $"Installs game data to {_installation.StateRoot} (~9 GB free). No compilers required.";
        ChooseInstallRootButton.IsVisible = _installation.CanChooseInstallRoot;
    }

    private void ShowMode(Mode mode)
    {
        _mode = mode;
        var ready = mode is Mode.Ready or Mode.Playing;
        SetupPanel.IsVisible = mode == Mode.Setup;
        PrimaryButton.IsVisible = true;
        SteamButton.IsVisible = ready && Installation.IsLinux && _installation?.HasPythonBackend == true;
        NavPanel.IsVisible = mode == Mode.Ready;
        CrashPanel.IsVisible = mode == Mode.Crashed;
        ReportButton.IsVisible = mode != Mode.Crashed;
        LogsButton.Content = mode == Mode.Crashed ? "Report folder" : "Logs";
        if (mode != Mode.Ready) ShowPanel(Panel.None);
        CancelButton.IsVisible = mode is Mode.Installing or Mode.Playing;
        if (mode is Mode.Installing or Mode.Playing) ProgressPanel.IsVisible = true;
        StatusText.Foreground = Brush("MutedBrush");
        switch (mode)
        {
            case Mode.Setup:
                Headline.Text = "Set up Forza Horizon";
                Subhead.Text = "Import your USA disc image and Title Update 4 once, then play. No compilers needed.";
                if (_installation is { } inst)
                {
                    var st = inst.Status();
                    if (st.BaseGameReady && !st.TitleUpdateReady)
                    {
                        Headline.Text = "Import Title Update 4";
                        Subhead.Text = "Base game files are verified. Select tu00000001_00000000 to finish setup.";
                    }
                    else if (!File.Exists(inst.Executable))
                    {
                        Headline.Text = "Game binary missing";
                        Subhead.Text = $"Expected {Path.GetFileName(inst.Executable)} beside the launcher. Re-extract the release archive.";
                    }
                }
                PrimaryButton.Content = "Install and play";
                break;
            case Mode.Installing:
                Headline.Text = "Installing game files";
                Subhead.Text = "Verifying and extracting your disc image and Title Update 4.";
                PrimaryButton.Content = "Installing…";
                break;
            case Mode.Ready:
                Headline.Text = "Ready to drive";
                UpdateSummary();
                PrimaryButton.Content = "▶  Play";
                ProgressPanel.IsVisible = false;
                break;
            case Mode.Playing:
                Headline.Text = "Playing";
                Subhead.Text = "The game opens in its own window.";
                PrimaryButton.Content = "Running…";
                break;
            case Mode.Crashed:
                PrimaryButton.Content = "Report crash";
                ProgressPanel.IsVisible = false;
                break;
        }
        UpdateActions();
    }

    private void UpdateActions()
    {
        var canInstall = false;
        if (_installation is { } inst && File.Exists(inst.Executable))
        {
            var st = inst.Status();
            var needDisc = !st.BaseGameReady;
            var needTu4 = !st.TitleUpdateReady;
            canInstall = (!needDisc || _discImage is not null) && (!needTu4 || _titleUpdatePath is not null)
                         && OwnershipCheck.IsChecked == true;
        }
        PrimaryButton.IsEnabled = !_busy && _mode switch
        {
            Mode.Setup => canInstall,
            Mode.Ready or Mode.Crashed => true,
            _ => false,
        };
        SteamButton.IsEnabled = !_busy;
        NavPanel.IsEnabled = !_busy;
        BrowseButton.IsEnabled = BrowseFolderButton.IsEnabled =
            BrowseTu4Button.IsEnabled = BrowseTu4FolderButton.IsEnabled =
            ChooseInstallRootButton.IsEnabled = !_busy;
    }

    private void SetBusy(bool busy)
    {
        _busy = busy;
        UpdateActions();
    }

    private void UpdateSummary()
    {
        var map = ReadTomlFlat(ConfigPath);
        var renderer = map.TryGetValue("pinyon_shift_native_renderer", out var r) &&
                       string.Equals(r, "xenos", StringComparison.OrdinalIgnoreCase)
            ? "Xenos" : "Native ForzaTech";
        var quality = map.TryGetValue("pinyon_shift_native_renderer_quality", out var q) ? q switch
        {
            "0" => "Low", "1" => "Medium", "2" => "High", "3" => "Ultra", _ => "Retail Pure",
        } : "Retail Pure";
        var tw = map.TryGetValue("pinyon_shift_native_target_width", out var w) ? w : "0";
        var th = map.TryGetValue("pinyon_shift_native_target_height", out var h) ? h : "0";
        var res = tw is "1920" or "2560" or "3840" && th is "1080" or "1440" or "2160"
            ? $"{tw} × {th}" : "Desktop native";
        var vsync = map.TryGetValue("present_vsync_mode", out var v) ? v : "off";
        Subhead.Text = $"{renderer} · {quality} · {res} · VSync {vsync} · TU4";
    }

    private void SetDiscOrFolder(string path)
    {
        if (_installation is null) return;
        if (Directory.Exists(path))
        {
            var scan = GameInstaller.ScanFolder(path, _installation.ConfigDir);
            if (scan.DiscSource is not null)
            {
                _discImage = scan.DiscSource;
                DiscText.Text = $"1. Disc: {Path.GetFileName(Path.TrimEndingDirectorySeparator(scan.DiscSource))}";
            }
            else if (GameInstaller.LooksLikeExtractedDisc(path))
            {
                _discImage = path;
                DiscText.Text = $"1. Folder: {Path.GetFileName(Path.TrimEndingDirectorySeparator(path))}";
            }
            else
            {
                _discImage = path;
                DiscText.Text = $"1. Selected: {Path.GetFileName(Path.TrimEndingDirectorySeparator(path))}";
            }
            if (scan.TitleUpdateSource is not null)
            {
                _titleUpdatePath = scan.TitleUpdateSource;
                Tu4Text.Text = $"2. TU4 (auto-detected): {Path.GetFileName(Path.TrimEndingDirectorySeparator(scan.TitleUpdateSource))}";
            }
            foreach (var note in scan.Notes) AppendLog(note);
        }
        else
        {
            if (GameInstaller.IsTitleUpdateFile(path))
            {
                _titleUpdatePath = path;
                Tu4Text.Text = $"2. TU4: {Path.GetFileName(path)}";
            }
            else
            {
                _discImage = path;
                DiscText.Text = $"1. ISO: {Path.GetFileName(path)}";
                if (_titleUpdatePath is null && Path.GetDirectoryName(path) is { } parent)
                {
                    var scan = GameInstaller.ScanFolder(parent, _installation.ConfigDir);
                    if (scan.TitleUpdateSource is not null)
                    {
                        _titleUpdatePath = scan.TitleUpdateSource;
                        Tu4Text.Text = $"2. TU4 (auto-detected): {Path.GetFileName(Path.TrimEndingDirectorySeparator(scan.TitleUpdateSource))}";
                    }
                }
            }
        }
        UpdateActions();
    }

    private void SetTu4(string path)
    {
        _titleUpdatePath = path;
        Tu4Text.Text = $"2. TU4: {Path.GetFileName(Path.TrimEndingDirectorySeparator(path))}";
        UpdateActions();
    }

    private async void Browse_Click(object? sender, RoutedEventArgs e)
    {
        var files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "Choose your Forza Horizon (USA) disc image",
            AllowMultiple = false,
            FileTypeFilter =
            [
                new FilePickerFileType("Disc image") { Patterns = ["*.iso", "*.ISO"] },
                FilePickerFileTypes.All,
            ],
        });
        if (files.Count > 0 && files[0].TryGetLocalPath() is { } path) SetDiscOrFolder(path);
    }

    private async void BrowseFolder_Click(object? sender, RoutedEventArgs e)
    {
        var folders = await StorageProvider.OpenFolderPickerAsync(new FolderPickerOpenOptions
            { Title = "Choose extracted disc folder or folder containing ISO + TU4", AllowMultiple = false });
        if (folders.Count > 0 && folders[0].TryGetLocalPath() is { } path) SetDiscOrFolder(path);
    }

    private async void BrowseTu4_Click(object? sender, RoutedEventArgs e)
    {
        var files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "Choose Forza Horizon Title Update 4 (tu00000001_00000000 or ZIP)",
            AllowMultiple = false,
            FileTypeFilter = [FilePickerFileTypes.All],
        });
        if (files.Count > 0 && files[0].TryGetLocalPath() is { } path) SetTu4(path);
    }

    private async void BrowseTu4Folder_Click(object? sender, RoutedEventArgs e)
    {
        var folders = await StorageProvider.OpenFolderPickerAsync(new FolderPickerOpenOptions
            { Title = "Choose folder containing Title Update 4", AllowMultiple = false });
        if (folders.Count > 0 && folders[0].TryGetLocalPath() is { } path) SetTu4(path);
    }

    private List<string>? DroppedPaths(DragEventArgs e)
    {
        var paths = e.DataTransfer.TryGetFiles()?.Select(item => item.TryGetLocalPath()).OfType<string>()
            .Where(path => File.Exists(path) || Directory.Exists(path)).ToList();
        var single = _panel == Panel.Mods;
        return paths is { Count: > 0 } && (!single || paths.Count == 1) ? paths : null;
    }

    private bool AcceptsDrop => !_busy && (_mode == Mode.Setup || (_mode == Mode.Ready && _panel is Panel.Dlc or Panel.Mods));

    private void OnDragOver(object? sender, DragEventArgs e)
    {
        var accepted = AcceptsDrop && DroppedPaths(e) is not null;
        e.DragEffects = accepted ? DragDropEffects.Copy : DragDropEffects.None;
        DropOverlayText.Text = _mode == Mode.Setup ? "Drop ISO, extracted disc, TU4, or a folder holding both"
            : _panel == Panel.Mods ? "Drop to install this mod" : "Drop to import this DLC";
        DropOverlay.IsVisible = accepted;
    }

    private async void OnDrop(object? sender, DragEventArgs e)
    {
        DropOverlay.IsVisible = false;
        if (!AcceptsDrop || DroppedPaths(e) is not { } paths) return;
        if (_mode == Mode.Setup)
        {
            foreach (var p in paths) SetDiscOrFolder(p);
        }
        else if (_panel == Panel.Mods) await InstallModAsync(paths[0]);
        else await ImportDlcAsync(paths);
    }

    private void Ownership_Changed(object? sender, RoutedEventArgs e) => UpdateActions();

    private async void ChooseInstallRoot_Click(object? sender, RoutedEventArgs e)
    {
        if (_installation is not { CanChooseInstallRoot: true } || _busy) return;
        var folders = await StorageProvider.OpenFolderPickerAsync(new FolderPickerOpenOptions
        {
            Title = "Choose the installation folder (existing saves stay in place)",
            AllowMultiple = false,
        });
        if (folders.Count == 0 || folders[0].TryGetLocalPath() is not { } folder) return;
        AppendLog($"Installing game data to {folder}.");
        await LoadAsync(folder);
    }

    private async void Primary_Click(object? sender, RoutedEventArgs e)
    {
        if (_installation is null || _busy) return;
        if (_mode == Mode.Crashed) ReportCrash();
        else if (_mode == Mode.Setup) await InstallGameAsync();
        else if (_mode == Mode.Ready) await PlayAsync();
    }

    private async Task InstallGameAsync()
    {
        if (_installation is null) return;
        _log.Clear();
        LogBox.Text = "";
        StatusText.Text = "";
        SetProgress(0, "Starting installation.");
        ShowMode(Mode.Installing);
        _cancel = new CancellationTokenSource();
        var progress = new Progress<InstallProgress>(p => Dispatcher.UIThread.Post(() =>
        {
            SetProgress(p.Percent, p.Message);
            AppendLog(p.Message);
        }));
        try
        {
            await GameInstaller.InstallAsync(
                _discImage,
                _titleUpdatePath,
                _installation.ConfigDir,
                _installation.StateRoot,
                _installation.Extractor,
                progress,
                _cancel.Token);
            _cancel = null;
            ShowMode(Mode.Ready);
            StatusText.Text = "Verified and ready. Click Play to drive!";
        }
        catch (OperationCanceledException)
        {
            _cancel = null;
            ShowMode(Mode.Setup);
            StatusText.Text = "Installation cancelled. Click Install and play to try again.";
        }
        catch (Exception error)
        {
            _cancel = null;
            ShowFailure("Setup stopped", error.Message, Mode.Setup);
        }
    }

    private void AppendLog(string line) => Dispatcher.UIThread.Post(() =>
    {
        _log.AppendLine(line);
        if (_log.Length > 200_000) _log.Remove(0, _log.Length - 150_000);
        try { _sessionLog?.WriteLine($"[{DateTime.Now:HH:mm:ss}] {line}"); }
        catch (IOException) { _sessionLog = null; }
        if (LogBox.IsVisible)
        {
            LogBox.Text = _log.ToString();
            LogBox.CaretIndex = LogBox.Text.Length;
        }
    });

    private void StartSessionLog()
    {
        if (_installation is null) return;
        try
        {
            _sessionLog?.Dispose();
            Directory.CreateDirectory(_installation.Logs);
            _sessionLog = new StreamWriter(Path.Combine(_installation.Logs, "launcher.log"), append: false)
                { AutoFlush = true };
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { _sessionLog = null; }
    }

    private void SetProgress(double percent, string? message)
    {
        Progress.IsVisible = true;
        Progress.IsIndeterminate = percent < 0;
        if (percent >= 0)
        {
            Progress.Value = percent;
            PercentText.Text = $"{percent:0}%";
        }
        else PercentText.Text = "";
        if (!string.IsNullOrWhiteSpace(message)) ProgressMessage.Text = message;
    }

    private void ShowFailure(string headline, string message, Mode mode = Mode.Ready)
    {
        ShowMode(mode);
        Headline.Text = headline;
        Subhead.Text = message;
        ProgressPanel.IsVisible = true;
        CancelButton.IsVisible = false;
        Progress.IsVisible = false;
        ProgressMessage.Text = "";
        PercentText.Text = "";
        if (mode == Mode.Ready) PrimaryButton.Content = "▶  Try again";
        AppendLog($"ERROR: {message}");
    }

    private async void Steam_Click(object? sender, RoutedEventArgs e)
    {
        if (_installation is null) return;
        SteamButton.IsEnabled = false;
        StatusText.Text = "Adding to Steam…";
        var output = new StringBuilder();
        var code = await _installation.RunAsync(["shortcuts", "add"], _ => { },
            line => { lock (output) output.AppendLine(line); });
        SteamButton.IsEnabled = true;
        StatusText.Text = code == 0
            ? "Added to Steam and the applications menu."
            : "Could not add it to Steam: " + output.ToString().Trim();
    }

    private void Details_Click(object? sender, RoutedEventArgs e)
    {
        LogBox.IsVisible = !LogBox.IsVisible;
        DetailsButton.Content = LogBox.IsVisible ? "Hide details" : "Show details";
        if (LogBox.IsVisible)
        {
            LogBox.Text = _log.ToString();
            LogBox.CaretIndex = LogBox.Text.Length;
        }
    }

    private void Cancel_Click(object? sender, RoutedEventArgs e) => _cancel?.Cancel();

    private void Saves_Click(object? sender, RoutedEventArgs e)
    {
        if (_installation is null) return;
        Directory.CreateDirectory(Path.Combine(_installation.StateRoot, "user"));
        Installation.Open(Path.Combine(_installation.StateRoot, "user"));
    }

    private void Logs_Click(object? sender, RoutedEventArgs e)
    {
        if (_installation is null) return;
        if (_mode == Mode.Crashed && _pendingReport is { } report)
        {
            Installation.Reveal(report.Bundle);
            return;
        }
        Directory.CreateDirectory(_installation.Logs);
        Installation.Open(_installation.Logs);
    }

    private void Report_Click(object? sender, RoutedEventArgs e) =>
        Installation.Open($"{Repository}/issues/new?template=bug.yml");

    private void GitHub_Click(object? sender, RoutedEventArgs e) => Installation.Open(Repository);

    private void Support_Click(object? sender, RoutedEventArgs e) =>
        Installation.Open($"{Repository}#supporting-the-project");

    protected override void OnClosing(WindowClosingEventArgs e)
    {
        _cancel?.Cancel();
        StopAndroidShare();
        _sessionLog?.Dispose();
        base.OnClosing(e);
    }
}
