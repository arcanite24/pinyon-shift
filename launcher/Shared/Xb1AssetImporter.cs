using System.Diagnostics;
using System.IO;
using System.IO.Compression;

namespace PinyonShift.Launcher.Setup;

public sealed record Xb1AssetStatus(
    bool IsValid,
    string? ResolvedRoot,
    string? MediaRoot,
    bool HasSkyLuts,
    bool HasCarPbrVfx,
    bool HasWorldTextures,
    int WorldGeoChunkCount,
    bool HasCarModels,
    int CarModelFolderCount,
    bool HasAudio,
    int AudioBankCount)
{
    public int TierCount =>
        (HasSkyLuts ? 1 : 0) +
        (HasCarPbrVfx ? 1 : 0) +
        (HasWorldTextures ? 1 : 0) +
        (HasCarModels ? 1 : 0) +
        (HasAudio ? 1 : 0);

    public string Summary
    {
        get
        {
            if (!IsValid)
                return "Not configured. Link an extracted Forza Horizon 2 (Xbox One) dump folder or import a dump folder / archive (.zip, .rar, .7z).";
            var parts = new List<string> { $"{TierCount}/5 tiers ready" };
            if (HasSkyLuts) parts.Add("Sky/LUTs");
            if (HasCarPbrVfx) parts.Add("Car PBR/VFX");
            if (HasWorldTextures) parts.Add($"{WorldGeoChunkCount} GeoChunks (2K World/Cliffs)");
            if (HasCarModels) parts.Add($"{CarModelFolderCount} HD cars");
            if (HasAudio) parts.Add($"{AudioBankCount} audio banks");
            return string.Join(" · ", parts);
        }
    }
}

/// <summary>Clean-room optional Xbox One (Durango) HD Asset Pack inspector,
/// linker, and importer shared by the WPF and Avalonia launchers. Never ships
/// or downloads retail files; validates and mounts the player's own Xbox One
/// Forza Horizon 2 dump for Next-Gen / Retail Next-Gen graphics.</summary>
public static class Xb1AssetImporter
{
    public const string ConfigRootKey = "pinyon_shift_xb1_assets_root";
    public const string ConfigQualityKey = "pinyon_shift_native_renderer_quality";

    private static readonly string[] TopMediaFiles =
    [
        "Sky.zip",
        "PostEffects.zip",
        "Particles.zip",
    ];

    private static readonly string[] AudioBankNames =
    [
        "HZ2_SFX_Weather.bank",
        "HZ2_SFX_Tires.bank",
        "HZ2_SFX_AMB_Quads.bank",
    ];

    public static bool IsArchivePath(string? path)
    {
        if (string.IsNullOrWhiteSpace(path)) return false;
        var ext = Path.GetExtension(path);
        return ext.Equals(".zip", StringComparison.OrdinalIgnoreCase)
            || ext.Equals(".rar", StringComparison.OrdinalIgnoreCase)
            || ext.Equals(".7z", StringComparison.OrdinalIgnoreCase);
    }

    public static string? ResolveMediaDirectory(string? candidatePath)
    {
        if (string.IsNullOrWhiteSpace(candidatePath) || !Directory.Exists(candidatePath))
            return null;
        var full = Path.GetFullPath(candidatePath);
        if (HasCoreMediaMarkers(full)) return full;
        var media = Path.Combine(full, "media");
        if (HasCoreMediaMarkers(media)) return media;
        var mountMedia = Path.Combine(full, "Mount", "media");
        if (HasCoreMediaMarkers(mountMedia)) return mountMedia;
        try
        {
            foreach (var sub in Directory.EnumerateDirectories(full))
            {
                if (HasCoreMediaMarkers(sub)) return sub;
                var subMedia = Path.Combine(sub, "media");
                if (HasCoreMediaMarkers(subMedia)) return subMedia;
            }
        }
        catch (IOException) { }
        catch (UnauthorizedAccessException) { }
        return null;
    }

    private static bool HasCoreMediaMarkers(string dir)
    {
        if (!Directory.Exists(dir)) return false;
        return File.Exists(Path.Combine(dir, "Sky.zip"))
            || File.Exists(Path.Combine(dir, "PostEffects.zip"))
            || File.Exists(Path.Combine(dir, "timeofday", "xboxone", "TimeOfDay.fxb"))
            || File.Exists(Path.Combine(dir, "tracks", "test04", "GeoChunk0.minizip"));
    }

    public static Xb1AssetStatus Inspect(string? rootOrMediaPath)
    {
        var mediaDir = ResolveMediaDirectory(rootOrMediaPath);
        if (mediaDir is null)
        {
            return new Xb1AssetStatus(false, null, null, false, false, false, 0, false, 0, false, 0);
        }

        var resolvedRoot = string.Equals(Path.GetFileName(mediaDir.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar)),
                "media", StringComparison.OrdinalIgnoreCase)
            ? (Directory.GetParent(mediaDir)?.FullName ?? mediaDir)
            : mediaDir;

        var hasSkyLuts = File.Exists(Path.Combine(mediaDir, "Sky.zip"))
            || File.Exists(Path.Combine(mediaDir, "PostEffects.zip"))
            || File.Exists(Path.Combine(mediaDir, "timeofday", "xboxone", "TimeOfDay.fxb"));
        var hasCarPbrVfx = File.Exists(Path.Combine(mediaDir, "Particles.zip"))
            || Directory.Exists(Path.Combine(mediaDir, "cars", "_library"));

        var geoChunks = 0;
        var trackDir = Path.Combine(mediaDir, "tracks", "test04");
        if (Directory.Exists(trackDir))
        {
            try
            {
                geoChunks = Directory.EnumerateFiles(trackDir, "GeoChunk*.minizip", SearchOption.TopDirectoryOnly).Count();
            }
            catch (IOException) { }
        }
        var hasWorldTex = geoChunks > 0;

        var carModelFolders = 0;
        var carsDir = Path.Combine(mediaDir, "cars");
        if (Directory.Exists(carsDir))
        {
            try
            {
                foreach (var carSub in Directory.EnumerateDirectories(carsDir))
                {
                    var name = Path.GetFileName(carSub);
                    if (name.StartsWith("_", StringComparison.Ordinal)) continue;
                    if (Directory.EnumerateFiles(carSub, "*.modelbin", SearchOption.TopDirectoryOnly).Any())
                        carModelFolders++;
                }
            }
            catch (IOException) { }
        }
        var hasCarModels = carModelFolders > 0;

        var audioBanks = 0;
        var banksDir = Path.Combine(mediaDir, "audio", "FMOD", "Banks");
        if (Directory.Exists(banksDir))
        {
            foreach (var bank in AudioBankNames)
            {
                if (File.Exists(Path.Combine(banksDir, bank))) audioBanks++;
            }
        }
        var hasAudio = audioBanks > 0;
        var isValid = hasSkyLuts || hasWorldTex || hasCarModels;

        return new Xb1AssetStatus(
            isValid, resolvedRoot, mediaDir,
            hasSkyLuts, hasCarPbrVfx,
            hasWorldTex, geoChunks,
            hasCarModels, carModelFolders,
            hasAudio, audioBanks);
    }

    public static string? ReadConfiguredRoot(string configPath)
    {
        var map = ReadTomlFlat(configPath);
        return map.TryGetValue(ConfigRootKey, out var value) && !string.IsNullOrWhiteSpace(value)
            ? value
            : null;
    }

    public static Xb1AssetStatus LinkFolder(string folderPath, string configPath)
    {
        var status = Inspect(folderPath);
        if (!status.IsValid || status.ResolvedRoot is null)
            throw new InvalidOperationException(
                "No Forza Horizon 2 (Xbox One) media files were found in that folder. Pick the extracted dump root (containing media\\Sky.zip and media\\tracks\\test04\\GeoChunk*.minizip) or the media folder itself.");
        WriteTomlUpdates(configPath, new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase)
        {
            [ConfigRootKey] = FormatTomlString(status.ResolvedRoot),
        });
        return status;
    }

    public static void ClearConfiguredRoot(string configPath)
    {
        WriteTomlUpdates(configPath, new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase)
        {
            [ConfigRootKey] = "\"\"",
        });
    }

    public static void SetQualityPreset(string configPath, int qualityPreset)
    {
        WriteTomlUpdates(configPath, new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase)
        {
            [ConfigQualityKey] = qualityPreset.ToString(System.Globalization.CultureInfo.InvariantCulture),
        });
    }

    public static async Task<Xb1AssetStatus> ImportAsync(
        string sourcePath,
        string stateRoot,
        string configPath,
        IProgress<InstallProgress>? progress,
        CancellationToken ct)
    {
        if (string.IsNullOrWhiteSpace(sourcePath))
            throw new ArgumentException("Choose an Xbox One dump folder or archive first.", nameof(sourcePath));

        var destRoot = Path.Combine(stateRoot, "xb1-assets");
        var destMedia = Path.Combine(destRoot, "media");
        Directory.CreateDirectory(destMedia);

        if (Directory.Exists(sourcePath))
        {
            var inspected = Inspect(sourcePath);
            if (!inspected.IsValid || inspected.MediaRoot is null)
                throw new InvalidOperationException(
                    "No Forza Horizon 2 (Xbox One) media files were found in that folder. Pick the extracted dump folder containing media\\.");
            await CopySubsetAsync(inspected.MediaRoot, destMedia, progress, ct);
        }
        else if (File.Exists(sourcePath) && IsArchivePath(sourcePath))
        {
            var ext = Path.GetExtension(sourcePath);
            if (ext.Equals(".zip", StringComparison.OrdinalIgnoreCase))
                await ExtractZipSubsetAsync(sourcePath, destMedia, progress, ct);
            else
                await ExtractExternalArchiveAsync(sourcePath, destRoot, progress, ct);
        }
        else
        {
            throw new FileNotFoundException("Selected Xbox One dump folder or archive was not found.", sourcePath);
        }

        progress?.Report(new InstallProgress("xb1", 98, "Verifying imported Xbox One HD Asset Pack…"));
        var finalStatus = Inspect(destRoot);
        if (!finalStatus.IsValid || finalStatus.ResolvedRoot is null)
            throw new InvalidOperationException(
                "Import completed, but no valid Xbox One media assets (Sky.zip / GeoChunk*.minizip / cars) were found inside the imported archive.");

        WriteTomlUpdates(configPath, new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase)
        {
            [ConfigRootKey] = FormatTomlString(finalStatus.ResolvedRoot),
        });
        progress?.Report(new InstallProgress("xb1", 100, $"Xbox One HD Asset Pack ready ({finalStatus.Summary})."));
        return finalStatus;
    }

    private static bool IsNeededMediaRelativePath(string relPosix)
    {
        var rel = relPosix.TrimStart('/');
        foreach (var top in TopMediaFiles)
            if (rel.Equals(top, StringComparison.OrdinalIgnoreCase)) return true;
        if (rel.StartsWith("timeofday/", StringComparison.OrdinalIgnoreCase)) return true;
        if (rel.StartsWith("weather/", StringComparison.OrdinalIgnoreCase)) return true;
        if (rel.StartsWith("lensflare/", StringComparison.OrdinalIgnoreCase)) return true;
        if (rel.StartsWith("cars/", StringComparison.OrdinalIgnoreCase)) return true;
        if (rel.StartsWith("tracks/test04/", StringComparison.OrdinalIgnoreCase))
        {
            var file = Path.GetFileName(rel);
            return (file.StartsWith("GeoChunk", StringComparison.OrdinalIgnoreCase)
                    && file.EndsWith(".minizip", StringComparison.OrdinalIgnoreCase))
                || file.Equals("bin.zip", StringComparison.OrdinalIgnoreCase)
                || file.Equals("AssetManifest.xml", StringComparison.OrdinalIgnoreCase);
        }
        if (rel.StartsWith("audio/FMOD/Banks/", StringComparison.OrdinalIgnoreCase))
        {
            var file = Path.GetFileName(rel);
            return AudioBankNames.Any(b => file.Equals(b, StringComparison.OrdinalIgnoreCase));
        }
        return false;
    }

    private static async Task CopySubsetAsync(
        string srcMedia,
        string dstMedia,
        IProgress<InstallProgress>? progress,
        CancellationToken ct)
    {
        progress?.Report(new InstallProgress("xb1", 2, "Scanning Xbox One HD assets to import…"));
        var files = new List<(string Src, string Dst, long Size)>();
        long totalBytes = 0;
        await Task.Run(() =>
        {
            foreach (var src in Directory.EnumerateFiles(srcMedia, "*", SearchOption.AllDirectories))
            {
                ct.ThrowIfCancellationRequested();
                var rel = Path.GetRelativePath(srcMedia, src).Replace('\\', '/');
                if (!IsNeededMediaRelativePath(rel)) continue;
                var info = new FileInfo(src);
                files.Add((src, Path.Combine(dstMedia, rel.Replace('/', Path.DirectorySeparatorChar)), info.Length));
                totalBytes += info.Length;
            }
        }, ct);

        if (files.Count == 0)
            throw new InvalidOperationException("No supported Xbox One HD assets were found under media/.");

        long copiedBytes = 0;
        var buffer = new byte[1024 * 1024];
        for (var i = 0; i < files.Count; i++)
        {
            ct.ThrowIfCancellationRequested();
            var (src, dst, size) = files[i];
            if (File.Exists(dst) && new FileInfo(dst).Length == size)
            {
                copiedBytes += size;
                continue;
            }
            Directory.CreateDirectory(Path.GetDirectoryName(dst)!);
            var tmp = dst + ".part";
            await using (var input = new FileStream(src, FileMode.Open, FileAccess.Read, FileShare.Read, buffer.Length, true))
            await using (var output = new FileStream(tmp, FileMode.Create, FileAccess.Write, FileShare.None, buffer.Length, true))
            {
                int read;
                while ((read = await input.ReadAsync(buffer, ct)) > 0)
                {
                    await output.WriteAsync(buffer.AsMemory(0, read), ct);
                    copiedBytes += read;
                }
            }
            File.Move(tmp, dst, overwrite: true);
            var pct = totalBytes > 0 ? Math.Clamp((int)(5 + (copiedBytes * 90) / totalBytes), 5, 95) : 50;
            progress?.Report(new InstallProgress("xb1", pct,
                $"Importing {Path.GetFileName(src)} ({i + 1}/{files.Count}, {copiedBytes / (1024.0 * 1024 * 1024):0.00} / {totalBytes / (1024.0 * 1024 * 1024):0.00} GB)…"));
        }
    }

    private static bool TryStripToMediaRelative(string entryFullName, out string mediaRelative)
    {
        var norm = entryFullName.Replace('\\', '/').TrimStart('/');
        if (norm.StartsWith("media/", StringComparison.OrdinalIgnoreCase))
        {
            mediaRelative = norm["media/".Length..];
            return true;
        }
        var idx = norm.IndexOf("/media/", StringComparison.OrdinalIgnoreCase);
        if (idx >= 0)
        {
            mediaRelative = norm[(idx + "/media/".Length)..];
            return true;
        }
        mediaRelative = "";
        return false;
    }

    private static async Task ExtractZipSubsetAsync(
        string zipPath,
        string dstMedia,
        IProgress<InstallProgress>? progress,
        CancellationToken ct)
    {
        await Task.Run(() =>
        {
            progress?.Report(new InstallProgress("xb1", 3, $"Opening {Path.GetFileName(zipPath)}…"));
            using var archive = ZipFile.OpenRead(zipPath);
            var entries = archive.Entries
                .Where(e => !string.IsNullOrEmpty(e.Name) && TryStripToMediaRelative(e.FullName, out var rel) && IsNeededMediaRelativePath(rel))
                .ToList();
            if (entries.Count == 0)
                throw new InvalidOperationException("Archive does not contain a Forza Horizon 2 (Xbox One) media/ folder.");

            long totalBytes = entries.Sum(e => Math.Max(e.Length, 1L));
            long doneBytes = 0;
            var fullDstRoot = Path.GetFullPath(dstMedia);
            for (var i = 0; i < entries.Count; i++)
            {
                ct.ThrowIfCancellationRequested();
                var entry = entries[i];
                TryStripToMediaRelative(entry.FullName, out var rel);
                var dst = Path.GetFullPath(Path.Combine(fullDstRoot, rel.Replace('/', Path.DirectorySeparatorChar)));
                if (!dst.StartsWith(fullDstRoot, StringComparison.OrdinalIgnoreCase)) continue;
                Directory.CreateDirectory(Path.GetDirectoryName(dst)!);
                entry.ExtractToFile(dst, overwrite: true);
                doneBytes += Math.Max(entry.Length, 1L);
                var pct = Math.Clamp((int)(5 + (doneBytes * 90) / totalBytes), 5, 95);
                progress?.Report(new InstallProgress("xb1", pct,
                    $"Extracting {entry.Name} ({i + 1}/{entries.Count})…"));
            }
        }, ct);
    }

    private static string? FindExternalArchiveTool()
    {
        var candidates = new List<string>();
        if (OperatingSystem.IsWindows())
        {
            candidates.Add(@"C:\Program Files\7-Zip\7z.exe");
            candidates.Add(@"C:\Program Files (x86)\7-Zip\7z.exe");
            candidates.Add(@"C:\Program Files\WinRAR\UnRAR.exe");
            candidates.Add(Path.Combine(Environment.SystemDirectory, "tar.exe"));
        }
        var pathEnv = Environment.GetEnvironmentVariable("PATH") ?? "";
        var names = OperatingSystem.IsWindows()
            ? new[] { "7z.exe", "unrar.exe", "tar.exe" }
            : new[] { "7z", "unrar", "bsdtar", "tar" };
        foreach (var dir in pathEnv.Split(Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries))
        {
            foreach (var name in names)
                candidates.Add(Path.Combine(dir.Trim(), name));
        }
        return candidates.FirstOrDefault(File.Exists);
    }

    private static async Task ExtractExternalArchiveAsync(
        string archivePath,
        string destRoot,
        IProgress<InstallProgress>? progress,
        CancellationToken ct)
    {
        var tool = FindExternalArchiveTool();
        if (tool is null)
            throw new InvalidOperationException(
                $"Cannot extract {Path.GetExtension(archivePath)} automatically because neither 7-Zip nor tar was found. Extract the archive once (e.g. with 7-Zip) and then click 'Use dump folder' on the extracted folder.");

        var toolName = Path.GetFileNameWithoutExtension(tool).ToLowerInvariant();
        progress?.Report(new InstallProgress("xb1", 10, $"Extracting {Path.GetFileName(archivePath)} with {Path.GetFileName(tool)} (this may take several minutes)…"));

        var psi = new ProcessStartInfo(tool)
        {
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            WorkingDirectory = destRoot,
        };
        if (toolName == "7z")
        {
            psi.ArgumentList.Add("x");
            psi.ArgumentList.Add("-y");
            psi.ArgumentList.Add($"-o{destRoot}");
            psi.ArgumentList.Add(archivePath);
        }
        else if (toolName == "unrar")
        {
            psi.ArgumentList.Add("x");
            psi.ArgumentList.Add("-o+");
            psi.ArgumentList.Add(archivePath);
            psi.ArgumentList.Add(destRoot.TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar);
        }
        else
        {
            psi.ArgumentList.Add("-xf");
            psi.ArgumentList.Add(archivePath);
            psi.ArgumentList.Add("-C");
            psi.ArgumentList.Add(destRoot);
        }

        using var proc = Process.Start(psi) ?? throw new InvalidOperationException($"Could not start {tool}.");
        using var reg = ct.Register(() => { try { proc.Kill(entireProcessTree: true); } catch { } });
        var stderrTask = proc.StandardError.ReadToEndAsync(ct);
        var stdoutTask = proc.StandardOutput.ReadToEndAsync(ct);
        await proc.WaitForExitAsync(ct);
        var stderr = await stderrTask;
        _ = await stdoutTask;
        if (proc.ExitCode != 0)
            throw new InvalidOperationException(
                $"Archive extraction failed ({Path.GetFileName(tool)} exit {proc.ExitCode}). Extract the archive with 7-Zip and use 'Use dump folder' instead. {stderr.Trim()}");
    }

    public static string FormatTomlString(string path) =>
        "\"" + path.Replace('\\', '/').Replace("\"", "\\\"") + "\"";

    public static Dictionary<string, string> ReadTomlFlat(string path)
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

    public static void WriteTomlUpdates(string path, IReadOnlyDictionary<string, string> updates)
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
}
