using System.IO;
using System.Windows;
using Microsoft.Win32;
using PinyonShift.Launcher.Setup;

namespace PinyonShift.Launcher;

// Optional Forza Horizon 2 (Xbox One) HD Asset Pack panel for Pinyon Shift WPF launcher.
public partial class MainWindow
{
    private bool _xb1Busy;
    private CancellationTokenSource? _xb1Cancel;

    private void Xb1PackButton_Click(object sender, RoutedEventArgs e)
    {
        if (_stateRoot is null || _busy || _pendingReport is not null) return;
        if (_panel == View.Xb1 && !_xb1Busy)
        {
            ShowPanel(_panelBeforeGraphics == View.Xb1 ? View.Ready : _panelBeforeGraphics);
            UpdatePrimaryButton();
            return;
        }
        if (_panel != View.Xb1 && _panel != View.Graphics) _panelBeforeGraphics = _panel;
        ShowPanel(View.Xb1);
        RefreshXb1Panel();
    }

    private void CloseXb1Button_Click(object sender, RoutedEventArgs e)
    {
        if (_xb1Busy) return;
        ShowPanel(_panelBeforeGraphics == View.Xb1 ? View.Ready : _panelBeforeGraphics);
        UpdatePrimaryButton();
    }

    private void RefreshXb1Panel()
    {
        var configPath = HostConfigFile;
        if (configPath is null) return;
        var configured = Xb1AssetImporter.ReadConfiguredRoot(configPath);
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
        Xb1ProgressPanel.Visibility = _xb1Busy ? Visibility.Visible : Visibility.Collapsed;
        Xb1PackButton.Content = status.IsValid ? "HD Pack: on" : "HD Pack";
    }

    private void Xb1LinkFolder_Click(object sender, RoutedEventArgs e)
    {
        var configPath = HostConfigFile;
        if (configPath is null || _xb1Busy) return;
        var dialog = new OpenFolderDialog { Title = "Choose your extracted Forza Horizon 2 (Xbox One) dump folder" };
        if (dialog.ShowDialog(this) != true) return;
        try
        {
            var status = Xb1AssetImporter.LinkFolder(dialog.FolderName, configPath);
            Xb1ActionStatusText.Text = $"Linked Xbox One HD Asset Pack ({status.Summary}). Switch to Retail Next-Gen or Next-Gen to enable it.";
            RefreshXb1Panel();
        }
        catch (Exception ex)
        {
            Xb1ActionStatusText.Text = ex.Message;
        }
    }

    private async void Xb1ImportFolder_Click(object sender, RoutedEventArgs e)
    {
        if (_xb1Busy) return;
        var dialog = new OpenFolderDialog { Title = "Choose your extracted Forza Horizon 2 (Xbox One) dump folder to import" };
        if (dialog.ShowDialog(this) != true) return;
        await RunXb1ImportAsync(dialog.FolderName);
    }

    private async void Xb1ImportArchive_Click(object sender, RoutedEventArgs e)
    {
        if (_xb1Busy) return;
        var dialog = new OpenFileDialog
        {
            Title = "Choose your Forza Horizon 2 (Xbox One) dump archive",
            Filter = "Archives (*.zip;*.rar;*.7z)|*.zip;*.rar;*.7z|All files (*.*)|*.*",
            CheckFileExists = true,
        };
        if (dialog.ShowDialog(this) != true) return;
        await RunXb1ImportAsync(dialog.FileName);
    }

    private async Task RunXb1ImportAsync(string sourcePath)
    {
        var configPath = HostConfigFile;
        if (_stateRoot is null || configPath is null || _xb1Busy) return;
        _xb1Busy = true;
        _xb1Cancel?.Dispose();
        _xb1Cancel = new CancellationTokenSource();
        Xb1ActionStatusText.Text = "Starting Xbox One HD Asset Pack import…";
        Xb1ProgressBar.Value = 0;
        Xb1ProgressText.Text = "Preparing…";
        RefreshXb1Panel();
        var progress = new Progress<InstallProgress>(p => Dispatcher.BeginInvoke(() =>
        {
            Xb1ProgressBar.Value = p.Percent;
            Xb1ProgressText.Text = $"{p.Percent}% · {p.Message}";
            AppendLog($"[{p.Stage}] {p.Message}");
        }));
        try
        {
            var status = await Xb1AssetImporter.ImportAsync(
                sourcePath, _stateRoot, configPath, progress, _xb1Cancel.Token);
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

    private void Xb1CancelImport_Click(object sender, RoutedEventArgs e) => _xb1Cancel?.Cancel();

    private void Xb1EnableRetailNextGen_Click(object sender, RoutedEventArgs e)
    {
        if (HostConfigFile is not { } configPath || _xb1Busy) return;
        Xb1AssetImporter.SetQualityPreset(configPath, 7);
        Xb1ActionStatusText.Text = "Quality preset set to Retail Next-Gen (7). Applies at the next start.";
    }

    private void Xb1EnableNextGen_Click(object sender, RoutedEventArgs e)
    {
        if (HostConfigFile is not { } configPath || _xb1Busy) return;
        Xb1AssetImporter.SetQualityPreset(configPath, 6);
        Xb1ActionStatusText.Text = "Quality preset set to Next-Gen (6). Applies at the next start.";
    }

    private void Xb1Clear_Click(object sender, RoutedEventArgs e)
    {
        if (HostConfigFile is not { } configPath || _xb1Busy) return;
        Xb1AssetImporter.ClearConfiguredRoot(configPath);
        Xb1ActionStatusText.Text = "Disconnected Xbox One HD Asset Pack. The game will use standard Xbox 360 assets.";
        RefreshXb1Panel();
    }
}
