using System.Diagnostics;
using System.Text.Json;
using Avalonia.Interactivity;
using PinyonShift.Launcher.Setup;

namespace PinyonShift.Launcher.Desktop;

// Direct binary launch of pinyon_shift with TU4 + Native ForzaTech defaults.
// Zero on-device compilation, zero base-disc fallback, zero Python dependency.
public partial class MainWindow
{
    private sealed record CrashReport(string CrashId, string Bundle, string IssueUrl, long ExitCode,
        string GraphicsDriver = "", bool GraphicsMemory = false, bool DiscReadError = false,
        string MissingFile = "");

    private CrashReport? _pendingReport;

    private static bool IsGpuLoss(long exitCode) =>
        exitCode == 1309 || (!Installation.IsWindows && exitCode == (1309 & 0xFF));

    private string[] StateArguments() => _installation is null ? []
        : ["--state-root", _installation.StateRoot];

    private string[] GameArguments() => _installation is null ? []
        : ["--state-root", _installation.StateRoot, "--game-root", _installation.GameRoot];

    private async Task PlayAsync()
    {
        if (_installation is null) return;
        _log.Clear();
        LogBox.Text = "";
        StatusText.Text = "";
        ShowMode(Mode.Playing);
        _cancel = new CancellationTokenSource();
        SetProgress(-1, "Starting Forza Horizon (TU4 · Native ForzaTech)…");
        AppendLog($"Launching {_installation.Executable}");

        try
        {
            var startInfo = GameInstaller.CreateGameStartInfo(
                _installation.Executable,
                _installation.StateRoot,
                _installation.GameRoot,
                offlineClub: GameInstaller.ReadOfflineClub(_installation.StateRoot));
            using var process = Process.Start(startInfo)
                ?? throw new InvalidOperationException("Failed to start pinyon_shift.");
            using var registration = _cancel.Token.Register(() =>
            {
                try { process.Kill(entireProcessTree: true); } catch (InvalidOperationException) { }
            });
            await process.WaitForExitAsync(CancellationToken.None);
            var cancelled = _cancel.IsCancellationRequested;
            _cancel = null;
            if (cancelled)
            {
                ShowFailure("Game stopped", "Play again whenever you are ready.");
                return;
            }
            if (process.ExitCode == 0)
            {
                AppendLog("The game closed normally.");
                ShowMode(Mode.Ready);
                return;
            }
            if (IsGpuLoss(process.ExitCode))
            {
                ShowFailure("The graphics driver stopped responding",
                    (Installation.IsMac ? "Update macOS, then retry. " : "Install the newest graphics driver, then retry. ")
                    + "You can also lower Quality Preset in Settings.");
                return;
            }
            ShowFailure("The game stopped unexpectedly",
                $"Exited with code {process.ExitCode}. Open Logs for runtime.log details.");
        }
        catch (FileNotFoundException error)
        {
            _cancel = null;
            ShowFailure("Game files missing", error.Message, Mode.Setup);
        }
        catch (Exception error)
        {
            _cancel = null;
            ShowFailure("Could not start the game", error.Message);
        }
    }

    private static bool Bool(JsonElement? json, string name) =>
        json is { } element && element.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.True;

    private CrashReport? ValidReport(CrashReport report)
    {
        if (_installation is null) return null;
        var reports = Path.GetFullPath(Path.Combine(_installation.StateRoot, "reports"));
        var prefix = Path.TrimEndingDirectorySeparator(reports) + Path.DirectorySeparatorChar;
        var bundle = Path.GetFullPath(report.Bundle);
        if (!bundle.StartsWith(prefix, StringComparison.Ordinal)) bundle = Path.Combine(reports, Path.GetFileName(bundle));
        if (!File.Exists(bundle)) return null;
        if (!Uri.TryCreate(report.IssueUrl, UriKind.Absolute, out var issue) || issue.Scheme != Uri.UriSchemeHttps ||
            issue.Host != "github.com" ||
            !issue.AbsolutePath.StartsWith("/arcanite24/pinyon-shift/issues/new", StringComparison.OrdinalIgnoreCase))
            return null;
        return report with { Bundle = bundle, IssueUrl = issue.AbsoluteUri };
    }

    private async Task DetectPendingReportAsync()
    {
        if (_installation is null || !_installation.HasPythonBackend) return;
        var pending = await _installation.RunJsonAsync(["crash-report", "pending", .. StateArguments()]);
        if (!pending.Succeeded || !Bool(pending.Json, "pending") || _mode != Mode.Ready) return;
        long exitCode = 0;
        var hex = pending.String("exit_code_hex");
        if (hex.StartsWith("0x", StringComparison.OrdinalIgnoreCase))
            long.TryParse(hex[2..], System.Globalization.NumberStyles.HexNumber, null, out exitCode);
        if (ValidReport(new CrashReport(pending.String("crash_id"), pending.String("bundle"),
                pending.String("issue_url"), exitCode, pending.String("graphics_driver"),
                Bool(pending.Json, "graphics_memory"), Bool(pending.Json, "disc_read_error"),
                pending.String("missing_file"))) is { } report)
            ShowCrash(report);
    }

    private void ShowCrash(CrashReport report)
    {
        _pendingReport = report;
        ShowMode(Mode.Crashed);
        Headline.Text = report.DiscReadError ? "The game could not read one of its files"
            : IsGpuLoss(report.ExitCode) ? "The graphics driver stopped responding"
            : report.GraphicsMemory ? "The graphics card ran out of memory"
            : "The game crashed";
        Subhead.Text = report.DiscReadError
            ? "Turn off the mod or DLC you added last, then play again."
            : IsGpuLoss(report.ExitCode) || report.GraphicsMemory
                ? "Lower Quality Preset or Target Resolution in Settings and update your GPU driver, then retry."
                : "Logs has the details; Report crash opens a prefilled GitHub issue.";
        CrashIdText.Text = report.CrashId;
        AppendLog($"Crash report {report.CrashId}: {report.Bundle}");
    }

    private void ReportCrash()
    {
        if (_pendingReport is not { } report || _installation is null) return;
        Installation.Reveal(report.Bundle);
        Installation.Open(report.IssueUrl);
        var marker = Path.Combine(_installation.StateRoot, "reports", "pending-report.json");
        try { if (File.Exists(marker)) File.Delete(marker); } catch (IOException) { }
        PrimaryButton.Content = "Open GitHub again";
    }

    private void DismissCrash_Click(object? sender, RoutedEventArgs e)
    {
        if (_installation is not null)
        {
            var marker = Path.Combine(_installation.StateRoot, "reports", "pending-report.json");
            try { if (File.Exists(marker)) File.Delete(marker); } catch (IOException) { }
        }
        _pendingReport = null;
        ShowMode(Mode.Ready);
    }
}
