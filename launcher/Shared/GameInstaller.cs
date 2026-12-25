using System.Buffers.Binary;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace PinyonShift.Launcher.Setup;

public sealed record InstallProgress(string Stage, int Percent, string Message);

public sealed record GameSourceScan(
    string? DiscSource,
    string? TitleUpdateSource,
    IReadOnlyList<string> Notes);

public sealed record InstallStatus(
    bool BaseGameReady,
    bool TitleUpdateReady,
    bool OfflineClubEnabled,
    string GameRoot,
    string TitleUpdateRoot)
{
    public bool Ready => BaseGameReady && TitleUpdateReady;
}

/// <summary>Binary-release game importer and verifier shared by the WPF and
/// Avalonia launchers. Extracts the player's Forza Horizon (USA, MS-2505) ISO
/// or extracted folder with a built-in read-only XDVDFS reader and verifies
/// Title Update 4 (tu00000001_00000000) against config/supported-*.json using
/// pinyon_shift_fh1_archive_extract. No compiler toolchain is ever used.</summary>
public static class GameInstaller
{
    public const string TitleUpdateFolderName = "title-update-v4";
    public const string TitleUpdatePackageName = "tu00000001_00000000";
    public const string SystemUpdateFolder = "$SystemUpdate";

    private static readonly string[] RequiredTitleUpdateFiles =
        ["default.xexp", "SpeechFacade_default.xexp", "XMediaFacade_default.xexp", "media.zip"];

    private static readonly byte[] XdvdfsMagic = Encoding.ASCII.GetBytes("MICROSOFT*XBOX*MEDIA");
    private static readonly long[] PartitionOffsets = [0L, 0x2080000L, 0xFD90000L, 0x18300000L];
    private const int SectorSize = 2048;

    private sealed record FileSpec(string GuestPath, long SizeBytes, string Sha256);

    private sealed record PinnedModule(string GuestPath, string BaseSha256, string ImageSha256, int Pages);

    private sealed record DumpSpec(
        string Id,
        long IsoSizeBytes,
        string IsoSha256,
        string FileCatalog,
        int FileCount,
        IReadOnlyList<FileSpec> Executables);

    private sealed record UpdateSpec(
        string Id,
        string TitleId,
        string MediaId,
        string SourceVersion,
        string TargetVersion,
        long PackageSizeBytes,
        string PackageSha256,
        IReadOnlyList<FileSpec> Files,
        IReadOnlyDictionary<string, PinnedModule> PinnedBases);

    // ---- Layout discovery (binary release first, dev checkout fallback) ----

    public static string? FindConfigDirectory(string launcherDir)
    {
        var candidates = new List<string>
        {
            Path.Combine(launcherDir, "config"),
            Path.GetFullPath(Path.Combine(launcherDir, "..", "Resources", "config")),
        };
        if (FindCheckoutRoot(launcherDir) is { } repo)
            candidates.Add(Path.Combine(repo, "config"));
        return candidates.FirstOrDefault(dir =>
            File.Exists(Path.Combine(dir, "supported-dumps.json"))
            && File.Exists(Path.Combine(dir, "supported-title-updates.json")));
    }

    public static string? FindGameExecutable(string launcherDir)
    {
        var exeName = OperatingSystem.IsWindows() ? "pinyon_shift.exe" : "pinyon_shift";
        var candidates = new List<string>
        {
            Path.Combine(launcherDir, exeName),
            Path.Combine(launcherDir, "bin", exeName),
            Path.GetFullPath(Path.Combine(launcherDir, "..", "Resources", exeName)),
        };
        if (FindCheckoutRoot(launcherDir) is { } repo)
            candidates.Add(Path.Combine(repo, "out", "build", $"{BuildPreset()}-release", exeName));
        return candidates.FirstOrDefault(File.Exists);
    }

    public static string? FindArchiveExtractor(string launcherDir)
    {
        var exeName = OperatingSystem.IsWindows()
            ? "pinyon_shift_fh1_archive_extract.exe"
            : "pinyon_shift_fh1_archive_extract";
        var candidates = new List<string>
        {
            Path.Combine(launcherDir, exeName),
            Path.Combine(launcherDir, "bin", exeName),
            Path.GetFullPath(Path.Combine(launcherDir, "..", "Resources", exeName)),
        };
        if (FindCheckoutRoot(launcherDir) is { } repo)
            candidates.Add(Path.Combine(repo, "out", "build", $"{BuildPreset()}-release", exeName));
        return candidates.FirstOrDefault(File.Exists);
    }

    public static string? FindCheckoutRoot(string startDirectory)
    {
        var current = Path.GetFullPath(startDirectory);
        for (var i = 0; i < 8; i++)
        {
            if (File.Exists(Path.Combine(current, "CMakeLists.txt"))
                && File.Exists(Path.Combine(current, "src", "main.cpp"))
                && File.Exists(Path.Combine(current, "config", "supported-dumps.json")))
                return current;
            var parent = Directory.GetParent(current);
            if (parent is null) break;
            current = parent.FullName;
        }
        return null;
    }

    public static string BaseGameRoot(string dataRoot) => Path.Combine(dataRoot, "game", "base");

    public static string TitleUpdateRoot(string dataRoot) => Path.Combine(dataRoot, TitleUpdateFolderName);

    public static string ResolveGameRoot(string dataRoot)
    {
        var env = Environment.GetEnvironmentVariable("PINYON_SHIFT_GAME_ROOT");
        return !string.IsNullOrWhiteSpace(env) ? Path.GetFullPath(env) : BaseGameRoot(dataRoot);
    }

    public static string ResolveDataRoot(string launcherDir, bool portableRequested, string? preferredInstallRoot = null)
    {
        if (portableRequested)
            return Path.Combine(Path.TrimEndingDirectorySeparator(Path.GetFullPath(launcherDir)), "data");
        var env = Environment.GetEnvironmentVariable("PINYON_SHIFT_STATE_ROOT")
                  ?? Environment.GetEnvironmentVariable("PINYON_SHIFT_INSTALL_ROOT");
        if (!string.IsNullOrWhiteSpace(env))
            return Path.GetFullPath(env);
        if (!string.IsNullOrWhiteSpace(preferredInstallRoot))
            return Path.GetFullPath(preferredInstallRoot);
        if (FindCheckoutRoot(launcherDir) is { } repo)
            return Path.Combine(repo, ".local", "preview");
        return DefaultUserDataRoot();
    }

    public static string DefaultUserDataRoot()
    {
        if (OperatingSystem.IsWindows())
        {
            var local = Environment.GetEnvironmentVariable("LOCALAPPDATA") is { Length: > 0 } l
                ? l : Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
            return Path.Combine(local, "PinyonShift");
        }
        var home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
        if (OperatingSystem.IsMacOS())
            return Path.Combine(home, "Library", "Application Support", "PinyonShift");
        var xdg = Environment.GetEnvironmentVariable("XDG_DATA_HOME");
        return Path.Combine(string.IsNullOrWhiteSpace(xdg) ? Path.Combine(home, ".local", "share") : xdg, "PinyonShift");
    }

    public static string BuildPreset()
    {
        if (OperatingSystem.IsWindows()) return "win-amd64";
        if (OperatingSystem.IsMacOS())
            return RuntimeInformation.ProcessArchitecture == Architecture.X64 ? "macos-amd64" : "macos-arm64";
        return "linux-amd64";
    }

    // ---- Readiness & offline 1000 Club preference ----

    public static InstallStatus GetStatus(string dataRoot, string configDir, string? gameRootOverride = null)
    {
        var gameRoot = gameRootOverride ?? ResolveGameRoot(dataRoot);
        var tuRoot = TitleUpdateRoot(dataRoot);
        return new InstallStatus(
            BaseGameReady: IsBaseGameReady(gameRoot, configDir),
            TitleUpdateReady: IsTitleUpdateReady(tuRoot, configDir),
            OfflineClubEnabled: ReadOfflineClub(dataRoot),
            GameRoot: gameRoot,
            TitleUpdateRoot: tuRoot);
    }

    public static bool IsBaseGameReady(string gameRoot, string configDir)
    {
        if (Directory.Exists(gameRoot + ".extracting")) return false;
        if (!Directory.Exists(gameRoot)) return false;
        var dump = LoadDumpSpec(configDir);
        foreach (var exe in dump.Executables)
        {
            var path = Path.Combine(gameRoot, exe.GuestPath);
            var info = new FileInfo(path);
            if (!info.Exists || info.Length != exe.SizeBytes) return false;
        }
        var defaultXex = Path.Combine(gameRoot, "default.xex");
        return string.Equals(Sha256File(defaultXex), dump.Executables[0].Sha256, StringComparison.OrdinalIgnoreCase);
    }

    public static bool IsTitleUpdateReady(string titleUpdateRoot, string configDir)
    {
        if (!Directory.Exists(titleUpdateRoot)) return false;
        var update = LoadUpdateSpec(configDir);
        foreach (var file in update.Files)
        {
            var path = Path.Combine(titleUpdateRoot, file.GuestPath);
            var info = new FileInfo(path);
            if (!info.Exists || info.Length != file.SizeBytes) return false;
        }
        return true;
    }

    public static bool ReadOfflineClub(string dataRoot)
    {
        var path = Path.Combine(dataRoot, "config", "title-update.json");
        if (!File.Exists(path)) return false;
        try
        {
            using var doc = JsonDocument.Parse(File.ReadAllText(path));
            return doc.RootElement.TryGetProperty("club", out var club) && club.ValueKind == JsonValueKind.True;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        {
            return false;
        }
    }

    public static void WriteOfflineClub(string dataRoot, bool enabled)
    {
        var dir = Path.Combine(dataRoot, "config");
        Directory.CreateDirectory(dir);
        var path = Path.Combine(dir, "title-update.json");
        var payload = JsonSerializer.Serialize(new { use = true, club = enabled },
            new JsonSerializerOptions { WriteIndented = true });
        var tmp = path + ".tmp";
        File.WriteAllText(tmp, payload + Environment.NewLine);
        File.Move(tmp, path, overwrite: true);
    }

    // ---- Auto-scan for single-folder or dropped ISO + TU4 ----

    public static GameSourceScan ScanFolder(string folder, string configDir)
    {
        var notes = new List<string>();
        if (!Directory.Exists(folder))
            return new GameSourceScan(null, null, [$"Folder does not exist: {folder}"]);

        var update = LoadUpdateSpec(configDir);
        string? disc = null;
        string? tu = null;

        if (LooksLikeExtractedDisc(folder))
        {
            disc = folder;
            notes.Add($"Found extracted disc folder: {folder}");
        }

        // Shallow breadth-first search (max depth 3) inside the selected folder.
        var queue = new Queue<(string Dir, int Depth)>();
        queue.Enqueue((folder, 0));
        while (queue.Count > 0 && (disc is null || tu is null))
        {
            var (dir, depth) = queue.Dequeue();
            IEnumerable<string> files;
            try { files = Directory.EnumerateFiles(dir); }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { continue; }

            foreach (var file in files)
            {
                var name = Path.GetFileName(file);
                if (tu is null && string.Equals(name, TitleUpdatePackageName, StringComparison.OrdinalIgnoreCase))
                {
                    if (new FileInfo(file).Length == update.PackageSizeBytes)
                    {
                        tu = file;
                        notes.Add($"Found TU4 package: {file}");
                    }
                    else
                    {
                        notes.Add($"Skipped {name} (unexpected size).");
                    }
                }
                else if (disc is null && file.EndsWith(".iso", StringComparison.OrdinalIgnoreCase)
                         && HasXdvdfsMagic(file))
                {
                    disc = file;
                    notes.Add($"Found Xbox 360 ISO: {file}");
                }
                else if (tu is null && file.EndsWith(".zip", StringComparison.OrdinalIgnoreCase)
                         && ZipContainsTitleUpdate(file))
                {
                    tu = file;
                    notes.Add($"Found TU4 ZIP: {file}");
                }
            }

            if (depth >= 3) continue;
            IEnumerable<string> subdirs;
            try { subdirs = Directory.EnumerateDirectories(dir); }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { continue; }

            foreach (var sub in subdirs)
            {
                var subName = Path.GetFileName(sub);
                if (string.Equals(subName, SystemUpdateFolder, StringComparison.OrdinalIgnoreCase)) continue;
                if (disc is null && LooksLikeExtractedDisc(sub))
                {
                    disc = sub;
                    notes.Add($"Found extracted disc folder: {sub}");
                    continue;
                }
                queue.Enqueue((sub, depth + 1));
            }
        }

        // Also peek at direct sibling files in the parent folder when one item is still missing.
        if ((disc is null || tu is null) && Directory.GetParent(folder) is { } parent)
        {
            try
            {
                foreach (var file in Directory.EnumerateFiles(parent.FullName))
                {
                    var name = Path.GetFileName(file);
                    if (tu is null && string.Equals(name, TitleUpdatePackageName, StringComparison.OrdinalIgnoreCase)
                        && new FileInfo(file).Length == update.PackageSizeBytes)
                    {
                        tu = file;
                        notes.Add($"Found sibling TU4 package: {file}");
                    }
                    else if (disc is null && file.EndsWith(".iso", StringComparison.OrdinalIgnoreCase)
                             && HasXdvdfsMagic(file))
                    {
                        disc = file;
                        notes.Add($"Found sibling Xbox 360 ISO: {file}");
                    }
                }
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { }
        }

        return new GameSourceScan(disc, tu, notes);
    }

    public static bool IsTitleUpdateFile(string path)
    {
        if (!File.Exists(path)) return false;
        var name = Path.GetFileName(path);
        return string.Equals(name, TitleUpdatePackageName, StringComparison.OrdinalIgnoreCase)
               || (path.EndsWith(".zip", StringComparison.OrdinalIgnoreCase) && ZipContainsTitleUpdate(path));
    }

    public static bool IsIsoFile(string path) =>
        File.Exists(path) && path.EndsWith(".iso", StringComparison.OrdinalIgnoreCase) && HasXdvdfsMagic(path);

    public static bool LooksLikeExtractedDisc(string folder) =>
        Directory.Exists(folder)
        && File.Exists(Path.Combine(folder, "default.xex"))
        && File.Exists(Path.Combine(folder, "SpeechFacade_default.xex"))
        && File.Exists(Path.Combine(folder, "XMediaFacade_default.xex"))
        && Directory.Exists(Path.Combine(folder, "media"));

    // ---- Installation pipeline ----

    public static async Task<InstallStatus> InstallAsync(
        string? discSource,
        string? titleUpdateSource,
        string configDir,
        string dataRoot,
        string? extractorPath,
        IProgress<InstallProgress>? progress,
        CancellationToken cancellationToken)
    {
        Directory.CreateDirectory(dataRoot);
        var gameRoot = BaseGameRoot(dataRoot);
        var tuRoot = TitleUpdateRoot(dataRoot);

        // Step 1: Verify/extract base game (skip if already verified on disk).
        if (!IsBaseGameReady(gameRoot, configDir))
        {
            if (string.IsNullOrWhiteSpace(discSource))
                throw new InvalidDataException("Select your Forza Horizon (USA, MS-2505) ISO or extracted folder.");
            var (dump, catalog) = LoadDumpAndCatalog(configDir);
            if (Directory.Exists(discSource))
            {
                await Task.Run(() => ExtractAndVerifyFolder(discSource, gameRoot, dump, catalog, progress, cancellationToken),
                    cancellationToken);
            }
            else if (File.Exists(discSource))
            {
                await Task.Run(() => ExtractAndVerifyIso(discSource, gameRoot, dump, catalog, progress, cancellationToken),
                    cancellationToken);
            }
            else
            {
                throw new FileNotFoundException($"Game source not found: {discSource}", discSource);
            }
        }
        else
        {
            progress?.Report(new InstallProgress("extract", 60, "Base game files already verified."));
        }

        // Step 2: Verify/install TU4 package (required).
        if (!IsTitleUpdateReady(tuRoot, configDir))
        {
            if (string.IsNullOrWhiteSpace(titleUpdateSource))
                throw new InvalidDataException(
                    "Title Update 4 (tu00000001_00000000) is required. Select the package file, its ZIP, or a folder containing it.");
            if (string.IsNullOrWhiteSpace(extractorPath) || !File.Exists(extractorPath))
                throw new FileNotFoundException(
                    "The title-update archive helper (pinyon_shift_fh1_archive_extract) is missing beside the launcher.",
                    extractorPath);
            var update = LoadUpdateSpec(configDir);
            await Task.Run(() => VerifyAndInstallTitleUpdate(
                    titleUpdateSource, gameRoot, tuRoot, update, extractorPath, progress, cancellationToken),
                cancellationToken);
        }
        else
        {
            progress?.Report(new InstallProgress("tu4", 100, "Title Update 4 already verified."));
        }

        // Ensure standard runtime folders exist without disturbing existing saves.
        foreach (var sub in new[] { "cache", "config", "crashes", "logs", "reports", "user" })
            Directory.CreateDirectory(Path.Combine(dataRoot, sub));

        progress?.Report(new InstallProgress("ready", 100, "Ready to play."));
        return GetStatus(dataRoot, configDir, gameRoot);
    }

    // ---- Process creation for launching pinyon_shift.exe directly ----

    public static ProcessStartInfo CreateGameStartInfo(
        string gameExecutable,
        string dataRoot,
        string? gameRootOverride = null,
        bool offlineClub = false,
        IEnumerable<string>? extraArgs = null)
    {
        var gameRoot = gameRootOverride ?? ResolveGameRoot(dataRoot);
        var tuRoot = TitleUpdateRoot(dataRoot);
        foreach (var name in RequiredTitleUpdateFiles)
        {
            var path = Path.Combine(tuRoot, name);
            if (!File.Exists(path))
                throw new FileNotFoundException(
                    $"FH1 Title Update 4 is required: missing {name} in {tuRoot}. Import TU4 first.", path);
        }
        if (!File.Exists(Path.Combine(gameRoot, "default.xex")))
            throw new FileNotFoundException(
                $"Base game files are missing at {gameRoot}. Import your FH1 ISO or extracted folder first.");

        foreach (var sub in new[] { "cache", "config", "crashes", "logs", "reports", "user" })
            Directory.CreateDirectory(Path.Combine(dataRoot, sub));

        var startInfo = new ProcessStartInfo
        {
            FileName = gameExecutable,
            WorkingDirectory = Path.GetDirectoryName(Path.GetFullPath(gameExecutable))!,
            UseShellExecute = false,
        };
        startInfo.Environment["PINYON_SHIFT_STATE_ROOT"] = Path.GetFullPath(dataRoot);
        startInfo.Environment["PINYON_SHIFT_GAME_ROOT"] = Path.GetFullPath(gameRoot);
        if (offlineClub)
        {
            startInfo.ArgumentList.Add("--pinyon_shift_car_challenge_gate_probe=true");
            startInfo.ArgumentList.Add("--xam_report_live_signin=true");
        }
        if (extraArgs is not null)
        {
            foreach (var arg in extraArgs)
                startInfo.ArgumentList.Add(arg);
        }
        return startInfo;
    }

    // ---- Headless --recomplauncher-prepare runner ----

    public static async Task<int> RunHeadlessPrepareAsync(
        string inputPath,
        string? explicitTitleUpdate,
        string launcherDir,
        bool portableRequested,
        TextWriter output,
        TextWriter error,
        CancellationToken cancellationToken)
    {
        var configDir = FindConfigDirectory(launcherDir);
        if (configDir is null)
        {
            await error.WriteLineAsync("error: config/supported-dumps.json and supported-title-updates.json not found beside launcher.");
            return 1;
        }
        var dataRoot = ResolveDataRoot(launcherDir, portableRequested);
        var extractor = FindArchiveExtractor(launcherDir);

        string? discSource = null;
        string? tuSource = explicitTitleUpdate;
        if (Directory.Exists(inputPath))
        {
            var scan = ScanFolder(inputPath, configDir);
            discSource = scan.DiscSource;
            tuSource ??= scan.TitleUpdateSource;
            foreach (var note in scan.Notes)
                await output.WriteLineAsync(note);
        }
        else if (File.Exists(inputPath))
        {
            discSource = inputPath;
            if (string.IsNullOrWhiteSpace(tuSource) && Path.GetDirectoryName(inputPath) is { } parent)
            {
                var scan = ScanFolder(parent, configDir);
                tuSource = scan.TitleUpdateSource;
            }
        }
        else
        {
            await error.WriteLineAsync($"error: input path does not exist: {inputPath}");
            return 1;
        }

        var lastPct = -1;
        var progress = new Progress<InstallProgress>(p =>
        {
            if (p.Percent == lastPct && p.Stage != "ready") return;
            lastPct = p.Percent;
            output.WriteLine($"::pinyon::{{\"stage\":\"{p.Stage}\",\"percent\":{p.Percent},\"message\":{JsonSerializer.Serialize(p.Message)}}}");
        });

        try
        {
            await InstallAsync(discSource, tuSource, configDir, dataRoot, extractor, progress, cancellationToken);
            return 0;
        }
        catch (Exception ex) when (ex is not OutOfMemoryException)
        {
            await error.WriteLineAsync($"error: {ex.Message}");
            return 1;
        }
    }

    // ---- XDVDFS ISO extraction & catalog verification ----

    private static void ExtractAndVerifyIso(
        string isoPath,
        string destination,
        DumpSpec dump,
        Dictionary<string, FileSpec> catalog,
        IProgress<InstallProgress>? progress,
        CancellationToken ct)
    {
        progress?.Report(new InstallProgress("verify", 5, "Reading Xbox 360 disc image…"));
        using var disc = new XdvdfsImage(isoPath);
        var files = disc.ListFiles()
            .Where(entry => !entry.GuestPath.StartsWith(SystemUpdateFolder + "/", StringComparison.OrdinalIgnoreCase))
            .ToList();

        ValidateFilePaths(files.Select(f => f.GuestPath), catalog, dump.Id);
        // Check default.xex first so an unsupported disc fails in seconds.
        files.Sort((a, b) =>
        {
            var aDef = string.Equals(a.GuestPath, "default.xex", StringComparison.OrdinalIgnoreCase);
            var bDef = string.Equals(b.GuestPath, "default.xex", StringComparison.OrdinalIgnoreCase);
            if (aDef != bDef) return aDef ? -1 : 1;
            return a.Sector.CompareTo(b.Sector);
        });

        var staging = destination + ".extracting";
        ResetDirectory(staging);
        try
        {
            var total = files.Sum(f => f.Size);
            long done = 0;
            for (var i = 0; i < files.Count; i++)
            {
                ct.ThrowIfCancellationRequested();
                var entry = files[i];
                var spec = catalog[entry.GuestPath.ToLowerInvariant()];
                if (entry.Size != spec.SizeBytes)
                    throw new InvalidDataException($"Unsupported disc image: {spec.GuestPath} size mismatch.");

                var target = Path.Combine(staging, spec.GuestPath.Replace('/', Path.DirectorySeparatorChar));
                Directory.CreateDirectory(Path.GetDirectoryName(target)!);
                var hash = disc.CopyFile(entry.Sector, entry.Size, target, ct);
                if (!string.Equals(hash, spec.Sha256, StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException($"Unsupported disc image: {spec.GuestPath} SHA-256 mismatch.");

                done += entry.Size;
                if (i == 0 || i % 25 == 0 || done == total)
                {
                    var pct = total > 0 ? 10 + (int)(done * 55 / total) : 65;
                    progress?.Report(new InstallProgress("extract", pct,
                        $"Extracting game files ({done / 1e9:0.0} / {total / 1e9:0.0} GB)…"));
                }
            }
            AtomicReplaceDirectory(staging, destination);
        }
        catch
        {
            SafeDeleteDirectory(staging);
            throw;
        }
    }

    private static void ExtractAndVerifyFolder(
        string sourceFolder,
        string destination,
        DumpSpec dump,
        Dictionary<string, FileSpec> catalog,
        IProgress<InstallProgress>? progress,
        CancellationToken ct)
    {
        progress?.Report(new InstallProgress("verify", 5, "Scanning extracted game folder…"));
        var files = new List<(string GuestPath, string FullPath, long Size)>();
        var root = Path.GetFullPath(sourceFolder);
        foreach (var fullPath in Directory.EnumerateFiles(root, "*", SearchOption.AllDirectories))
        {
            var relative = Path.GetRelativePath(root, fullPath).Replace('\\', '/');
            if (relative.StartsWith(SystemUpdateFolder + "/", StringComparison.OrdinalIgnoreCase)) continue;
            var info = new FileInfo(fullPath);
            if ((info.Attributes & FileAttributes.ReparsePoint) != 0)
                throw new InvalidDataException($"Linked game files are not supported: {relative}");
            files.Add((relative, fullPath, info.Length));
        }

        ValidateFilePaths(files.Select(f => f.GuestPath), catalog, dump.Id);
        files.Sort((a, b) =>
        {
            var aDef = string.Equals(a.GuestPath, "default.xex", StringComparison.OrdinalIgnoreCase);
            var bDef = string.Equals(b.GuestPath, "default.xex", StringComparison.OrdinalIgnoreCase);
            if (aDef != bDef) return aDef ? -1 : 1;
            return string.CompareOrdinal(a.GuestPath, b.GuestPath);
        });

        var staging = destination + ".extracting";
        ResetDirectory(staging);
        try
        {
            var total = files.Sum(f => f.Size);
            long done = 0;
            for (var i = 0; i < files.Count; i++)
            {
                ct.ThrowIfCancellationRequested();
                var entry = files[i];
                var spec = catalog[entry.GuestPath.ToLowerInvariant()];
                if (entry.Size != spec.SizeBytes)
                    throw new InvalidDataException($"Unsupported game folder: {spec.GuestPath} size mismatch.");

                var target = Path.Combine(staging, spec.GuestPath.Replace('/', Path.DirectorySeparatorChar));
                Directory.CreateDirectory(Path.GetDirectoryName(target)!);
                var hash = CopyAndHashFile(entry.FullPath, target, ct);
                if (!string.Equals(hash, spec.Sha256, StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException($"Unsupported game folder: {spec.GuestPath} SHA-256 mismatch.");

                done += entry.Size;
                if (i == 0 || i % 25 == 0 || done == total)
                {
                    var pct = total > 0 ? 10 + (int)(done * 55 / total) : 65;
                    progress?.Report(new InstallProgress("extract", pct,
                        $"Verifying & copying game files ({done / 1e9:0.0} / {total / 1e9:0.0} GB)…"));
                }
            }
            AtomicReplaceDirectory(staging, destination);
        }
        catch
        {
            SafeDeleteDirectory(staging);
            throw;
        }
    }

    private static void ValidateFilePaths(
        IEnumerable<string> actualPaths,
        Dictionary<string, FileSpec> catalog,
        string dumpId)
    {
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var path in actualPaths)
        {
            var key = path.ToLowerInvariant();
            if (!catalog.ContainsKey(key))
                throw new InvalidDataException($"This is not the supported Forza Horizon (USA, MS-2505) dump ({dumpId}): unexpected file {path}");
            seen.Add(key);
        }
        foreach (var spec in catalog.Values)
        {
            if (!seen.Contains(spec.GuestPath.ToLowerInvariant()))
                throw new InvalidDataException($"This is not the supported Forza Horizon (USA, MS-2505) dump ({dumpId}): missing {spec.GuestPath}");
        }
    }

    // ---- Title Update 4 extraction & XEX2 page verification ----

    private static void VerifyAndInstallTitleUpdate(
        string source,
        string gameRoot,
        string destination,
        UpdateSpec update,
        string extractorPath,
        IProgress<InstallProgress>? progress,
        CancellationToken ct)
    {
        progress?.Report(new InstallProgress("tu4", 70, "Verifying Title Update 4 package…"));
        var tempDir = Path.Combine(Path.GetTempPath(), $"pinyon-tu4-{Guid.NewGuid():N}");
        Directory.CreateDirectory(tempDir);
        try
        {
            var packagePath = ResolveTitleUpdatePackage(source, tempDir);
            var pkgInfo = new FileInfo(packagePath);
            var pkgHash = Sha256File(packagePath);
            if (pkgInfo.Length != update.PackageSizeBytes
                || !string.Equals(pkgHash, update.PackageSha256, StringComparison.OrdinalIgnoreCase))
            {
                throw new InvalidDataException(
                    $"Title Update 4 failed verification (expected {update.PackageSizeBytes} bytes / {update.PackageSha256}, " +
                    $"got {pkgInfo.Length} bytes / {pkgHash}).");
            }

            var extracted = Path.Combine(tempDir, "files");
            progress?.Report(new InstallProgress("tu4", 78, "Extracting Title Update 4 payload…"));
            RunHelper(extractorPath, ["--title-update-files", packagePath, extracted], ct);

            var actualNames = Directory.EnumerateFiles(extracted).Select(Path.GetFileName).ToHashSet(StringComparer.OrdinalIgnoreCase);
            var expectedNames = update.Files.Select(f => f.GuestPath).ToHashSet(StringComparer.OrdinalIgnoreCase);
            if (!actualNames.SetEquals(expectedNames))
                throw new InvalidDataException("Extracted Title Update 4 file list does not match the supported update.");

            foreach (var file in update.Files)
            {
                ct.ThrowIfCancellationRequested();
                var filePath = Path.Combine(extracted, file.GuestPath);
                var info = new FileInfo(filePath);
                var hash = Sha256File(filePath);
                if (info.Length != file.SizeBytes || !string.Equals(hash, file.Sha256, StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException($"Title Update 4 file failed verification: {file.GuestPath}");

                if (!file.GuestPath.EndsWith(".xexp", StringComparison.OrdinalIgnoreCase)) continue;
                var baseName = file.GuestPath[..^1];
                var basePath = Path.Combine(gameRoot, baseName);
                if (!File.Exists(basePath))
                    throw new FileNotFoundException($"Base executable missing for TU4 verification: {baseName}", basePath);

                progress?.Report(new InstallProgress("tu4", 86, $"Verifying patched {baseName}…"));
                var headersPath = Path.Combine(tempDir, file.GuestPath + ".headers");
                var imagePath = Path.Combine(tempDir, file.GuestPath + ".image");
                RunHelper(extractorPath, ["--title-update-image", basePath, filePath, headersPath, imagePath], ct);

                var headers = File.ReadAllBytes(headersPath);
                var image = File.ReadAllBytes(imagePath);
                VerifyXex2PageChain(headers, image, baseName);

                var baseHash = Sha256File(basePath);
                var imageHash = Convert.ToHexString(SHA256.HashData(image));
                if (update.PinnedBases.TryGetValue(baseHash, out var pinned)
                    && !string.Equals(pinned.ImageSha256, imageHash, StringComparison.OrdinalIgnoreCase))
                {
                    throw new InvalidDataException($"Patched {baseName} image SHA-256 did not match pinned TU4 hash.");
                }
            }

            progress?.Report(new InstallProgress("tu4", 94, "Installing Title Update 4…"));
            var parent = Path.GetDirectoryName(Path.GetFullPath(destination))!;
            Directory.CreateDirectory(parent);
            var staging = Path.Combine(parent, TitleUpdateFolderName + ".staging-" + Guid.NewGuid().ToString("N")[..8]);
            Directory.CreateDirectory(staging);
            try
            {
                foreach (var file in update.Files)
                {
                    var src = Path.Combine(extracted, file.GuestPath);
                    var dst = Path.Combine(staging, file.GuestPath);
                    File.Copy(src, dst, overwrite: true);
                    if (new FileInfo(dst).Length != file.SizeBytes
                        || !string.Equals(Sha256File(dst), file.Sha256, StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException($"Copied TU4 file failed verification: {file.GuestPath}");
                }
                if (Directory.Exists(destination))
                {
                    var n = 1;
                    while (Directory.Exists($"{destination}.previous-{n}")) n++;
                    Directory.Move(destination, $"{destination}.previous-{n}");
                }
                Directory.Move(staging, destination);
            }
            catch
            {
                SafeDeleteDirectory(staging);
                throw;
            }
        }
        finally
        {
            SafeDeleteDirectory(tempDir);
        }
    }

    private static string ResolveTitleUpdatePackage(string source, string tempDir)
    {
        if (Directory.Exists(source))
        {
            var matches = Directory.EnumerateFiles(source, "*", SearchOption.AllDirectories)
                .Where(p => string.Equals(Path.GetFileName(p), TitleUpdatePackageName, StringComparison.OrdinalIgnoreCase))
                .ToList();
            if (matches.Count != 1)
                throw new InvalidDataException($"Expected exactly one {TitleUpdatePackageName} file in {source} (found {matches.Count}).");
            return matches[0];
        }
        if (!File.Exists(source))
            throw new FileNotFoundException($"Title Update 4 source not found: {source}", source);

        if (source.EndsWith(".zip", StringComparison.OrdinalIgnoreCase))
        {
            using var archive = ZipFile.OpenRead(source);
            var matches = archive.Entries
                .Where(e => string.Equals(e.Name, TitleUpdatePackageName, StringComparison.OrdinalIgnoreCase))
                .ToList();
            if (matches.Count != 1)
                throw new InvalidDataException($"Expected exactly one {TitleUpdatePackageName} inside {Path.GetFileName(source)}.");
            var dest = Path.Combine(tempDir, TitleUpdatePackageName);
            matches[0].ExtractToFile(dest, overwrite: true);
            return dest;
        }
        return source;
    }

    private static void VerifyXex2PageChain(byte[] headers, byte[] image, string moduleName)
    {
        if (headers.Length < 24 || headers[0] != 'X' || headers[1] != 'E' || headers[2] != 'X' || headers[3] != '2')
            throw new InvalidDataException($"Patched {moduleName} headers are not XEX2.");
        var securityOffset = BinaryPrimitives.ReadInt32BigEndian(headers.AsSpan(16, 4));
        if (securityOffset < 0 || securityOffset + 0x184 > headers.Length)
            throw new InvalidDataException($"Patched {moduleName} has invalid XEX2 security header.");
        var flags = BinaryPrimitives.ReadUInt32BigEndian(headers.AsSpan(securityOffset + 0x10C, 4));
        var pageSize = (flags & 0x10000000u) != 0 ? 0x1000 : 0x10000;
        var pageCount = BinaryPrimitives.ReadInt32BigEndian(headers.AsSpan(securityOffset + 0x180, 4));
        if (pageCount < 0 || securityOffset + 0x184 + pageCount * 24 > headers.Length)
            throw new InvalidDataException($"Patched {moduleName} has invalid XEX2 page table.");

        var expected = headers.AsSpan(securityOffset + 0x114, 20).ToArray();
        var offset = 0;
        for (var i = 0; i < pageCount; i++)
        {
            var descOffset = securityOffset + 0x184 + i * 24;
            var desc = headers.AsSpan(descOffset, 24);
            var blockPages = (int)(BinaryPrimitives.ReadUInt32BigEndian(desc[..4]) >> 4);
            var blockSize = blockPages * pageSize;
            if (blockSize < 0 || offset + blockSize > image.Length)
                throw new InvalidDataException($"Patched {moduleName} page {i} exceeds image bounds.");

            using var sha1 = IncrementalHash.CreateHash(HashAlgorithmName.SHA1);
            sha1.AppendData(image.AsSpan(offset, blockSize));
            sha1.AppendData(desc);
            var digest = sha1.GetHashAndReset();
            if (!digest.AsSpan().SequenceEqual(expected))
                throw new InvalidDataException($"Patched {moduleName} page {i} failed SHA-1 verification.");

            desc[4..].CopyTo(expected);
            offset += blockSize;
        }
        if (offset != image.Length)
            throw new InvalidDataException($"Patched {moduleName} page table does not cover the full image.");
    }

    private static void RunHelper(string executable, IReadOnlyList<string> args, CancellationToken ct)
    {
        var start = new ProcessStartInfo
        {
            FileName = executable,
            UseShellExecute = false,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            CreateNoWindow = true,
        };
        foreach (var arg in args) start.ArgumentList.Add(arg);
        using var process = Process.Start(start)
            ?? throw new InvalidOperationException($"Could not start {Path.GetFileName(executable)}.");
        var stdout = process.StandardOutput.ReadToEndAsync();
        var stderr = process.StandardError.ReadToEndAsync();
        using var reg = ct.Register(() =>
        {
            try { if (!process.HasExited) process.Kill(entireProcessTree: true); } catch (InvalidOperationException) { }
        });
        process.WaitForExit();
        if (process.ExitCode != 0)
        {
            var msg = stderr.GetAwaiter().GetResult().Trim();
            if (string.IsNullOrEmpty(msg)) msg = stdout.GetAwaiter().GetResult().Trim();
            throw new InvalidDataException(string.IsNullOrEmpty(msg)
                ? $"Archive helper exited with code {process.ExitCode}."
                : msg);
        }
    }

    // ---- Config loading ----

    private static DumpSpec LoadDumpSpec(string configDir)
    {
        var path = Path.Combine(configDir, "supported-dumps.json");
        using var doc = JsonDocument.Parse(File.ReadAllText(path));
        var dump = doc.RootElement.GetProperty("dumps")[0];
        var extraction = dump.GetProperty("extraction");
        var iso = dump.GetProperty("iso");
        var exes = dump.GetProperty("executables").EnumerateArray()
            .Select(e => new FileSpec(
                e.GetProperty("guest_path").GetString()!,
                e.GetProperty("size_bytes").GetInt64(),
                e.GetProperty("sha256").GetString()!))
            .ToList();
        return new DumpSpec(
            dump.GetProperty("id").GetString()!,
            iso.GetProperty("size_bytes").GetInt64(),
            iso.GetProperty("sha256").GetString()!,
            extraction.GetProperty("file_catalog").GetString()!,
            extraction.GetProperty("file_count").GetInt32(),
            exes);
    }

    private static (DumpSpec Dump, Dictionary<string, FileSpec> Catalog) LoadDumpAndCatalog(string configDir)
    {
        var dump = LoadDumpSpec(configDir);
        var catalogPath = Path.Combine(configDir, dump.FileCatalog);
        using var doc = JsonDocument.Parse(File.ReadAllText(catalogPath));
        var catalog = new Dictionary<string, FileSpec>(StringComparer.OrdinalIgnoreCase);
        foreach (var entry in doc.RootElement.GetProperty("files").EnumerateArray())
        {
            var spec = new FileSpec(
                entry.GetProperty("guest_path").GetString()!,
                entry.GetProperty("size_bytes").GetInt64(),
                entry.GetProperty("sha256").GetString()!);
            catalog[spec.GuestPath.ToLowerInvariant()] = spec;
        }
        if (catalog.Count != dump.FileCount)
            throw new InvalidDataException($"Catalog count mismatch in {dump.FileCatalog}.");
        return (dump, catalog);
    }

    private static UpdateSpec LoadUpdateSpec(string configDir)
    {
        var path = Path.Combine(configDir, "supported-title-updates.json");
        using var doc = JsonDocument.Parse(File.ReadAllText(path));
        var u = doc.RootElement.GetProperty("updates")[0];
        var pkg = u.GetProperty("package");
        var files = u.GetProperty("files").EnumerateArray()
            .Select(f => new FileSpec(
                f.GetProperty("guest_path").GetString()!,
                f.GetProperty("size_bytes").GetInt64(),
                f.GetProperty("sha256").GetString()!))
            .ToList();
        var pinned = new Dictionary<string, PinnedModule>(StringComparer.OrdinalIgnoreCase);
        if (u.TryGetProperty("verified_bases", out var bases))
        {
            foreach (var b in bases.EnumerateArray())
            {
                foreach (var m in b.GetProperty("modules").EnumerateArray())
                {
                    var pm = new PinnedModule(
                        m.GetProperty("guest_path").GetString()!,
                        m.GetProperty("base_sha256").GetString()!,
                        m.GetProperty("image_sha256").GetString()!,
                        m.GetProperty("pages").GetInt32());
                    pinned[pm.BaseSha256] = pm;
                }
            }
        }
        return new UpdateSpec(
            u.GetProperty("id").GetString()!,
            u.GetProperty("title_id").GetString()!,
            u.GetProperty("media_id").GetString()!,
            u.GetProperty("source_version").GetString()!,
            u.GetProperty("target_version").GetString()!,
            pkg.GetProperty("size_bytes").GetInt64(),
            pkg.GetProperty("sha256").GetString()!,
            files,
            pinned);
    }

    // ---- Low-level file & XDVDFS helpers ----

    private static bool ZipContainsTitleUpdate(string zipPath)
    {
        try
        {
            using var archive = ZipFile.OpenRead(zipPath);
            return archive.Entries.Any(e => string.Equals(e.Name, TitleUpdatePackageName, StringComparison.OrdinalIgnoreCase));
        }
        catch (Exception ex) when (ex is IOException or InvalidDataException or UnauthorizedAccessException)
        {
            return false;
        }
    }

    private static bool HasXdvdfsMagic(string path)
    {
        try
        {
            using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
            Span<byte> buf = stackalloc byte[20];
            foreach (var offset in PartitionOffsets)
            {
                var target = offset + 32L * SectorSize;
                if (target + buf.Length > stream.Length) continue;
                stream.Position = target;
                if (stream.Read(buf) == buf.Length && buf.SequenceEqual(XdvdfsMagic))
                    return true;
            }
            return false;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return false;
        }
    }

    public static string Sha256File(string path)
    {
        using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 20);
        return Convert.ToHexString(SHA256.HashData(stream));
    }

    private static string CopyAndHashFile(string source, string destination, CancellationToken ct)
    {
        var buffer = new byte[4 << 20];
        using var hasher = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        using var input = new FileStream(source, FileMode.Open, FileAccess.Read, FileShare.Read, buffer.Length);
        using var output = new FileStream(destination, FileMode.Create, FileAccess.Write, FileShare.None, buffer.Length);
        int read;
        while ((read = input.Read(buffer, 0, buffer.Length)) > 0)
        {
            ct.ThrowIfCancellationRequested();
            hasher.AppendData(buffer, 0, read);
            output.Write(buffer, 0, read);
        }
        return Convert.ToHexString(hasher.GetHashAndReset());
    }

    private static void ResetDirectory(string path)
    {
        SafeDeleteDirectory(path);
        Directory.CreateDirectory(path);
    }

    private static void SafeDeleteDirectory(string path)
    {
        try { if (Directory.Exists(path)) Directory.Delete(path, recursive: true); }
        catch (IOException) { }
        catch (UnauthorizedAccessException) { }
    }

    private static void AtomicReplaceDirectory(string staging, string destination)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(destination))!);
        if (Directory.Exists(destination))
            Directory.Delete(destination, recursive: true);
        Directory.Move(staging, destination);
    }

    private sealed class XdvdfsImage : IDisposable
    {
        private readonly FileStream _stream;
        private readonly long _partitionOffset;
        private readonly uint _rootSector;
        private readonly uint _rootSize;

        public XdvdfsImage(string path)
        {
            _stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 20);
            var found = false;
            Span<byte> header = stackalloc byte[28];
            foreach (var offset in PartitionOffsets)
            {
                var pos = offset + 32L * SectorSize;
                if (pos + header.Length > _stream.Length) continue;
                _stream.Position = pos;
                if (_stream.Read(header) == header.Length && header[..20].SequenceEqual(XdvdfsMagic))
                {
                    _partitionOffset = offset;
                    _rootSector = BinaryPrimitives.ReadUInt32LittleEndian(header[20..24]);
                    _rootSize = BinaryPrimitives.ReadUInt32LittleEndian(header[24..28]);
                    found = true;
                    break;
                }
            }
            if (!found)
            {
                _stream.Dispose();
                throw new InvalidDataException("This file is not an Xbox 360 disc image (XDVDFS magic not found).");
            }
        }

        public List<(string GuestPath, uint Sector, uint Size)> ListFiles()
        {
            var results = new List<(string, uint, uint)>();
            var pending = new Stack<(string Prefix, uint Sector, uint Size)>();
            pending.Push(("", _rootSector, _rootSize));

            while (pending.Count > 0)
            {
                var (prefix, sector, size) = pending.Pop();
                if (size == 0) continue;
                var table = new byte[size];
                _stream.Position = _partitionOffset + sector * (long)SectorSize;
                _stream.ReadExactly(table);

                var stack = new Stack<int>();
                var seen = new HashSet<int>();
                stack.Push(0);
                while (stack.Count > 0)
                {
                    var pos = stack.Pop();
                    if (!seen.Add(pos) || pos + 14 > table.Length) continue;
                    var left = BinaryPrimitives.ReadUInt16LittleEndian(table.AsSpan(pos, 2));
                    var right = BinaryPrimitives.ReadUInt16LittleEndian(table.AsSpan(pos + 2, 2));
                    if (left == 0xFFFF && right == 0xFFFF) continue;

                    var start = BinaryPrimitives.ReadUInt32LittleEndian(table.AsSpan(pos + 4, 4));
                    var length = BinaryPrimitives.ReadUInt32LittleEndian(table.AsSpan(pos + 8, 4));
                    var attrs = table[pos + 12];
                    var nameLen = table[pos + 13];
                    if (pos + 14 + nameLen > table.Length) continue;
                    var name = Encoding.Latin1.GetString(table, pos + 14, nameLen);

                    if (left != 0) stack.Push(left * 4);
                    if (right != 0) stack.Push(right * 4);

                    var fullPath = prefix + name;
                    if ((attrs & 0x10) != 0)
                        pending.Push((fullPath + "/", start, length));
                    else
                        results.Add((fullPath, start, length));
                }
            }
            return results;
        }

        public string CopyFile(uint sector, uint size, string destination, CancellationToken ct)
        {
            var buffer = new byte[4 << 20];
            using var hasher = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
            using var output = new FileStream(destination, FileMode.Create, FileAccess.Write, FileShare.None, buffer.Length);
            _stream.Position = _partitionOffset + sector * (long)SectorSize;
            long remaining = size;
            while (remaining > 0)
            {
                ct.ThrowIfCancellationRequested();
                var toRead = (int)Math.Min(remaining, buffer.Length);
                var read = _stream.Read(buffer, 0, toRead);
                if (read <= 0)
                    throw new EndOfStreamException("The disc image ended unexpectedly while extracting files.");
                hasher.AppendData(buffer, 0, read);
                output.Write(buffer, 0, read);
                remaining -= read;
            }
            return Convert.ToHexString(hasher.GetHashAndReset());
        }

        public void Dispose() => _stream.Dispose();
    }
}
