using Avalonia.Interactivity;
using Avalonia.Platform.Storage;
using Avalonia.Threading;
using PinyonShift.Launcher.Setup;

namespace PinyonShift.Launcher.Desktop;

public partial class MainWindow
{
    private bool _xb1Busy;
    private CancellationTokenSource? _xb1Cancel;

    private void RefreshXb1Panel()
    {
        if (_installation is null) return;
        var configured = Xb1AssetImporter.ReadConfiguredRoot(ConfigPath);
        var status = Xb1AssetImporter.Inspect(configured);
        Xb1PathText.Text = string.IsNullOrWhiteSpace(configured)
            ? "No Xbox One dump configured"
            : configured;
        Xb1SummaryText.Text = status.Summary;
        Xb1ClearButton.IsEnabled = !_xb1Busy && !string.IsNullOrWhiteSpace(configured);
        Xb1EnableRetailNextGenButton.IsEnabled = !_xb1Busy && status.IsValid;
        Xb1EnableNextGenButton.IsEnabled = !_xb1Busy && status.IsValid;
        Xb1LinkFolderButton.IsEnabled = !_xb1Busy;
        Xb1ImportFolderButton.IsEnabled = !_xb1Busy;
        Xb1ImportArchiveButton.IsEnabled = !_xb1Busy;
        Xb1ProgressPanel.IsVisible = _xb1Busy;
        Xb1Button.Content = status.IsValid ? "HD Pack: on" : "HD Pack";
    }

    private async Task<string?> PickXb1FolderAsync(string title)
    {
        var folders = await StorageProvider.OpenFolderPickerAsync(new FolderPickerOpenOptions
        {
            Title = title,
            AllowMultiple = false,
        });
        return folders.FirstOrDefault()?.TryGetLocalPath();
    }

    private async void Xb1LinkFolder_Click(object? sender, RoutedEventArgs e)
    {
        if (_installation is null || _xb1Busy) return;
        var folder = await PickXb1FolderAsync("Choose your extracted Forza Horizon 2 (Xbox One) dump folder");
        if (folder is null) return;
        try
        {
            var status = Xb1AssetImporter.LinkFolder(folder, ConfigPath);
            Xb1ActionStatusText.Text = $"Linked Xbox One HD Asset Pack ({status.Summary}). Switch to Retail Next-Gen or Next-Gen to enable it.";
            RefreshXb1Panel();
        }
        catch (Exception ex)
        {
            Xb1ActionStatusText.Text = ex.Message;
        }
    }

    private async void Xb1ImportFolder_Click(object? sender, RoutedEventArgs e)
    {
        if (_installation is null || _xb1Busy) return;
        var folder = await PickXb1FolderAsync("Choose your extracted Forza Horizon 2 (Xbox One) dump folder to import");
        if (folder is null) return;
        await RunXb1ImportAsync(folder);
    }

    private async void Xb1ImportArchive_Click(object? sender, RoutedEventArgs e)
    {
        if (_installation is null || _xb1Busy) return;
        var files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "Choose your Forza Horizon 2 (Xbox One) dump archive",
            AllowMultiple = false,
            FileTypeFilter =
            [
                new FilePickerFileType("Archives") { Patterns = ["*.zip", "*.rar", "*.7z"] },
                FilePickerFileTypes.All,
            ],
        });
        var archive = files.FirstOrDefault()?.TryGetLocalPath();
        if (archive is null) return;
        await RunXb1ImportAsync(archive);
    }

    private async Task RunXb1ImportAsync(string sourcePath)
    {
        if (_installation is null || _xb1Busy) return;
        _xb1Busy = true;
        _xb1Cancel?.Dispose();
        _xb1Cancel = new CancellationTokenSource();
        Xb1ActionStatusText.Text = "Starting Xbox One HD Asset Pack import…";
        Xb1ProgressBar.Value = 0;
        Xb1ProgressText.Text = "Preparing…";
        RefreshXb1Panel();
        var progress = new Progress<InstallProgress>(p => Dispatcher.UIThread.Post(() =>
        {
            Xb1ProgressBar.Value = p.Percent;
            Xb1ProgressText.Text = $"{p.Percent}% · {p.Message}";
        }));
        try
        {
            var status = await Xb1AssetImporter.ImportAsync(
                sourcePath, _installation.StateRoot, ConfigPath, progress, _xb1Cancel.Token);
            Xb1ActionStatusText.Text = $"Imported successfully ({status.Summary}). Retail Pure remains untouched until you choose Retail Next-Gen or Next-Gen.";
        }
        catch (OperationCanceledException)
        {
            Xb1ActionStatusText.Text = "Import cancelled.";
        }
        catch (Exception ex)
        {
            Xb1ActionStatusText.Text = "Import failed: " + ex.Message;
        }
        finally
        {
            _xb1Busy = false;
            _xb1Cancel?.Dispose();
            _xb1Cancel = null;
            RefreshXb1Panel();
        }
    }

    private void Xb1CancelImport_Click(object? sender, RoutedEventArgs e) => _xb1Cancel?.Cancel();

    private void Xb1EnableRetailNextGen_Click(object? sender, RoutedEventArgs e)
    {
        if (_installation is null || _xb1Busy) return;
        Xb1AssetImporter.SetQualityPreset(ConfigPath, 7);
        Xb1ActionStatusText.Text = "Quality preset set to Retail Next-Gen (7). Applies at the next start.";
        UpdateSummary();
    }

    private void Xb1EnableNextGen_Click(object? sender, RoutedEventArgs e)
    {
        if (_installation is null || _xb1Busy) return;
        Xb1AssetImporter.SetQualityPreset(ConfigPath, 6);
        Xb1ActionStatusText.Text = "Quality preset set to Next-Gen (6). Applies at the next start.";
        UpdateSummary();
    }

    private void Xb1Clear_Click(object? sender, RoutedEventArgs e)
    {
        if (_installation is null || _xb1Busy) return;
        Xb1AssetImporter.ClearConfiguredRoot(ConfigPath);
        Xb1ActionStatusText.Text = "Disconnected Xbox One HD Asset Pack. The game will use standard Xbox 360 assets.";
        RefreshXb1Panel();
    }

    private void CloseXb1_Click(object? sender, RoutedEventArgs e)
    {
        if (!_xb1Busy) ShowPanel(Panel.None);
    }
}
