using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text.Json;
using PinyonShift.Launcher.Setup;
using PinyonShift.Launcher.Updates;

namespace PinyonShift.Launcher.Desktop;

/// <summary>A progress line from tools/pinyon.py (`::pinyon::{...}`).</summary>
public sealed record SetupEvent(string Stage, double Percent, string? Message, string? Error);

/// <summary>What a `pinyon.py ... --json` command printed: its exit code and
/// the one JSON object (the last stdout line starting with `{`), if any.</summary>
public sealed record CommandResult(int ExitCode, JsonElement? Json, string? LastError)
{
    public bool Succeeded => ExitCode == 0 && Json is { } json && !json.TryGetProperty("error", out _);

    public string String(string name) =>
        Json is { } json && json.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.String
            ? value.GetString() ?? "" : "";

    /// <summary>The player-facing error: the JSON's, else the last "error:"
    /// line on stderr, else the exit code.</summary>
    public string Error(string what) =>
        String("error") is { Length: > 0 } error ? error
        : LastError is { Length: > 0 } line ? line
        : $"{what} stopped (exit {ExitCode}).";
}

/// <summary>Binary-release installation layout for the cross-platform Avalonia
/// launcher. Base game and Title Update 4 are imported directly via shared
/// GameInstaller with zero on-device compiler toolchain.</summary>
public sealed class Installation
{
    public const string PortableMarker = "portable.txt";
    public const string PortableSwitch = LaunchArgs.PortableSwitch;
    public const string PortableDataFolder = "data";
    private static readonly string[] LocationOverrides =
        ["PINYON_SHIFT_INSTALL_ROOT", "PINYON_SHIFT_STATE_ROOT", "PINYON_SHIFT_GAME_ROOT"];

    public string Root { get; }
    public string ConfigDir { get; }
    public string Platform { get; }
    /// <summary>A repository checkout rather than a packaged binary release.</summary>
    public bool IsCheckout { get; }
    public string StateRoot { get; }
    public string GameRoot { get; }
    public string TitleUpdateRoot => GameInstaller.TitleUpdateRoot(StateRoot);
    public string Logs => Path.Combine(StateRoot, "logs");
    public string Executable { get; }
    public string? Extractor { get; }
    public string AndroidApk => Path.Combine(StateRoot, "android", "pinyon-shift.apk");
    public string AndroidRecord => Path.Combine(StateRoot, "android", "pinyon-shift.json");
    public bool HasPythonBackend => File.Exists(Path.Combine(Root, "tools", "pinyon.py"));

    public static bool IsLinux => RuntimeInformation.IsOSPlatform(OSPlatform.Linux);
    public static bool IsMac => RuntimeInformation.IsOSPlatform(OSPlatform.OSX);
    public static bool IsIntelMac => IsMac && RuntimeInformation.ProcessArchitecture == Architecture.X64;
    public static bool IsWindows => RuntimeInformation.IsOSPlatform(OSPlatform.Windows);
    public static string Version =>
        typeof(Installation).Assembly.GetName().Version?.ToString(3) ?? "dev";

    private Installation(string root, string configDir, string stateRoot, string executable, string? extractor, bool checkout)
    {
        Root = root;
        ConfigDir = configDir;
        IsCheckout = checkout;
        Platform = IsMac ? (IsIntelMac ? "macos-x86_64" : "macos-arm64")
            : IsWindows ? "windows-x86_64" : "linux-x86_64";
        StateRoot = stateRoot;
        GameRoot = GameInstaller.ResolveGameRoot(stateRoot);
        Executable = executable;
        Extractor = extractor;
    }

    public static string LauncherDirectory
    {
        get
        {
            var installed = LauncherUpdate.InstalledLauncher();
            return installed.EndsWith(".app", StringComparison.OrdinalIgnoreCase)
                ? Path.GetDirectoryName(installed)! : installed;
        }
    }

    public static bool PortableRequested =>
        File.Exists(Path.Combine(LauncherDirectory, PortableMarker))
        || Environment.GetCommandLineArgs().Skip(1).Any(argument =>
            string.Equals(argument, PortableSwitch, StringComparison.OrdinalIgnoreCase));

    public static string PortableRoot =>
        Path.Combine(Path.TrimEndingDirectorySeparator(Path.GetFullPath(LauncherDirectory)), PortableDataFolder);

    public static string DefaultInstallRoot() => GameInstaller.DefaultUserDataRoot();

    public static string InstallRootPreference => Path.Combine(DefaultInstallRoot(), "install-root.txt");

    public static bool InstallRootOverridden =>
        !string.IsNullOrWhiteSpace(Environment.GetEnvironmentVariable("PINYON_SHIFT_INSTALL_ROOT"))
        || !string.IsNullOrWhiteSpace(Environment.GetEnvironmentVariable("PINYON_SHIFT_STATE_ROOT"));

    public static string? ReadPreferredInstallRoot()
    {
        try
        {
            if (File.Exists(InstallRootPreference) &&
                File.ReadAllText(InstallRootPreference).Trim() is { Length: > 0 } chosen)
                return Path.GetFullPath(chosen);
        }
        catch (IOException) { }
        return null;
    }

    public static string ResolvePreferredDataRoot(string launcherDir, bool portableRequested, string? overrideRoot = null)
    {
        if (!string.IsNullOrWhiteSpace(overrideRoot)) return Path.GetFullPath(overrideRoot);
        return GameInstaller.ResolveDataRoot(launcherDir, portableRequested, ReadPreferredInstallRoot());
    }

    public bool CanChooseInstallRoot => !IsCheckout && !PortableRequested && !InstallRootOverridden;

    public static IReadOnlyList<string> PreparePortable()
    {
        var root = PortableRoot;
        var probe = Path.Combine(root, $".write-test-{Guid.NewGuid():N}");
        try
        {
            Directory.CreateDirectory(root);
            File.WriteAllText(probe, "portable");
            File.Delete(probe);
        }
        catch (Exception error) when (error is UnauthorizedAccessException or IOException)
        {
            throw new IOException(
                $"Pinyon Shift cannot write to {root} ({error.Message.TrimEnd('.')}). A portable install keeps its " +
                "game files and saves beside the launcher, so that folder must be writable. Move the launcher " +
                $"folder to one you own, or delete {PortableMarker} to install in the usual place.", error);
        }
        var temporary = Path.Combine(root, "temp");
        Directory.CreateDirectory(temporary);
        foreach (var name in IsWindows ? new[] { "TEMP", "TMP" } : new[] { "TMPDIR" })
            Environment.SetEnvironmentVariable(name, temporary);
        var notes = new List<string>();
        foreach (var name in LocationOverrides)
        {
            if (string.IsNullOrWhiteSpace(Environment.GetEnvironmentVariable(name))) continue;
            notes.Add($"Portable mode ignores {name}.");
            Environment.SetEnvironmentVariable(name, null);
        }
        return notes;
    }

    public static Task<Installation> OpenAsync(string? installRoot = null)
    {
        var launcherDir = LauncherDirectory;
        var checkoutRoot = GameInstaller.FindCheckoutRoot(launcherDir);
        var root = checkoutRoot ?? launcherDir;
        var configDir = GameInstaller.FindConfigDirectory(launcherDir)
            ?? throw new FileNotFoundException(
                "Missing config/supported-dumps.json and supported-title-updates.json beside the launcher.");
        var exe = GameInstaller.FindGameExecutable(launcherDir)
            ?? Path.Combine(launcherDir, IsWindows ? "pinyon_shift.exe" : "pinyon_shift");
        var extractor = GameInstaller.FindArchiveExtractor(launcherDir);
        var dataRoot = ResolvePreferredDataRoot(launcherDir, PortableRequested, installRoot);
        if (installRoot is not null && !PortableRequested)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(InstallRootPreference)!);
            File.WriteAllText(InstallRootPreference, Path.GetFullPath(installRoot) + Environment.NewLine);
        }
        return Task.FromResult(new Installation(root, configDir, dataRoot, exe, extractor, checkout: checkoutRoot is not null));
    }

    public InstallStatus Status() => GameInstaller.GetStatus(StateRoot, ConfigDir, GameRoot);

    public bool GameFilesMissing => File.Exists(Executable) && !Status().BaseGameReady;

    public bool TitleUpdateMissing => !Status().TitleUpdateReady;

    public bool IsReady() => File.Exists(Executable) && Status().Ready;

    public string Python()
    {
        if (IsWindows) return "python.exe";
        if (IsMac) return "/usr/bin/python3";
        foreach (var candidate in new[] { "/usr/bin/python3", "/usr/local/bin/python3" })
            if (File.Exists(candidate)) return candidate;
        return "python3";
    }

    /// <summary>Runs optional tools/pinyon.py helpers (DLC/Mods/Radio/Saves) when present.</summary>
    public async Task<int> RunAsync(IEnumerable<string> arguments, Action<SetupEvent> onEvent,
        Action<string> onLine, CancellationToken cancel = default, Action<string>? onOutput = null)
    {
        var script = Path.Combine(Root, "tools", "pinyon.py");
        if (!File.Exists(script))
        {
            onLine("This helper tool is not bundled in the standalone binary release.");
            return 1;
        }
        var start = new ProcessStartInfo(Python())
        {
            WorkingDirectory = Root,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            UseShellExecute = false,
            CreateNoWindow = true,
        };
        start.ArgumentList.Add(script);
        foreach (var argument in arguments) start.ArgumentList.Add(argument);
        start.Environment["PYTHONUNBUFFERED"] = "1";
        start.Environment["PYTHONUTF8"] = "1";
        using var process = Process.Start(start) ?? throw new InvalidOperationException("Python did not start.");
        void Read(string? line, bool output)
        {
            if (line is null) return;
            const string prefix = "::pinyon::";
            if (line.StartsWith(prefix, StringComparison.Ordinal))
            {
                try
                {
                    using var document = JsonDocument.Parse(line[prefix.Length..]);
                    var root = document.RootElement;
                    onEvent(new SetupEvent(
                        root.TryGetProperty("stage", out var stage) ? stage.GetString() ?? "" : "",
                        root.TryGetProperty("percent", out var percent) && percent.ValueKind == JsonValueKind.Number
                            ? percent.GetDouble() : -1,
                        root.TryGetProperty("message", out var message) ? message.GetString() : null,
                        root.TryGetProperty("error", out var error) ? error.GetString() : null));
                    return;
                }
                catch (JsonException) { }
            }
            if (output) onOutput?.Invoke(line);
            onLine(line);
        }
        process.OutputDataReceived += (_, e) => Read(e.Data, true);
        process.ErrorDataReceived += (_, e) => Read(e.Data, false);
        process.BeginOutputReadLine();
        process.BeginErrorReadLine();
        using var registration = cancel.Register(() =>
        {
            try { process.Kill(entireProcessTree: true); } catch (InvalidOperationException) { }
        });
        await process.WaitForExitAsync(CancellationToken.None);
        return process.ExitCode;
    }

    public async Task<CommandResult> RunJsonAsync(IEnumerable<string> arguments, Action<SetupEvent>? onEvent = null,
        Action<string>? onLine = null, CancellationToken cancel = default)
    {
        string? json = null, lastError = null;
        var gate = new object();
        var code = await RunAsync(arguments.Append("--json"), onEvent ?? (_ => { }), line =>
        {
            if (line.StartsWith("error: ", StringComparison.Ordinal))
                lock (gate) lastError = line["error: ".Length..].Trim();
            if (!line.StartsWith('{')) onLine?.Invoke(line);
        }, cancel, line =>
        {
            if (line.StartsWith('{')) lock (gate) json = line;
        });
        JsonElement? parsed = null;
        if (json is not null)
        {
            try { parsed = JsonDocument.Parse(json).RootElement.Clone(); }
            catch (JsonException) { }
        }
        return new CommandResult(code, parsed, lastError);
    }

    public static void Open(string target)
    {
        try
        {
            if (IsWindows) Process.Start(new ProcessStartInfo(target) { UseShellExecute = true });
            else Process.Start(new ProcessStartInfo(IsMac ? "open" : "xdg-open") { UseShellExecute = false, ArgumentList = { target } });
        }
        catch (Exception) { }
    }

    public static void Reveal(string file)
    {
        try
        {
            if (IsMac) Process.Start(new ProcessStartInfo("open") { UseShellExecute = false, ArgumentList = { "-R", file } });
            else if (IsWindows) Process.Start(new ProcessStartInfo("explorer.exe", $"/select,\"{file}\"") { UseShellExecute = true });
            else Open(Path.GetDirectoryName(file) ?? file);
        }
        catch (Exception) { }
    }
}
