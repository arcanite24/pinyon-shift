using System.IO;

namespace PinyonShift.Launcher;

// A portable install keeps everything the launcher and game write (extracted
// game files, Title Update 4, saves, settings, logs, crash reports, mods and
// shader caches) in a "data" folder beside the launcher instead of
// %LOCALAPPDATA%\PinyonShift. Chosen by a portable.txt beside the launcher, or
// for one run with --portable. Every location is derived from the launcher's
// own folder at each start, so the whole folder can move to another drive or PC
// and updates never touch user data.
internal static class PortableMode
{
    public const string MarkerFileName = "portable.txt";
    public const string CommandLineSwitch = "--portable";
    public const string DataFolderName = "data";

    // Overrides that would send writes outside the portable folder.
    private static readonly string[] LocationOverrides =
        ["PINYON_SHIFT_INSTALL_ROOT", "PINYON_SHIFT_STATE_ROOT", "PINYON_SHIFT_GAME_ROOT"];

    public static bool IsRequested(string launcherDirectory, IEnumerable<string> arguments) =>
        File.Exists(Path.Combine(launcherDirectory, MarkerFileName)) ||
        arguments.Any(argument => string.Equals(argument, CommandLineSwitch, StringComparison.OrdinalIgnoreCase));

    public static string DataRoot(string launcherDirectory) =>
        Path.Combine(Path.TrimEndingDirectorySeparator(Path.GetFullPath(launcherDirectory)), DataFolderName);

    public static void EnsureWritable(string dataRoot)
    {
        var probe = Path.Combine(dataRoot, $".write-test-{Guid.NewGuid():N}");
        try
        {
            Directory.CreateDirectory(dataRoot);
            File.WriteAllText(probe, "portable");
            File.Delete(probe);
        }
        catch (Exception ex) when (ex is UnauthorizedAccessException or IOException or NotSupportedException
                                       or System.Security.SecurityException)
        {
            throw new PortableFolderException(
                $"Pinyon Shift cannot write to {dataRoot} ({ex.Message.TrimEnd('.')}). A portable install keeps " +
                "your game data, settings and saves beside the launcher, so that folder must be writable. Move the " +
                @"whole launcher folder to one you own, such as D:\Games\PinyonShift (not Program Files), or " +
                $@"delete {MarkerFileName} to store data under %LOCALAPPDATA%\PinyonShift instead.", ex);
        }
    }

    // Binary releases no longer compile on-device, so there is no compiler path-length cap.
    public static string? PathLengthProblem(string dataRoot, string kind = "portable") => null;

    public static IReadOnlyList<string> ApplyToEnvironment(string dataRoot)
    {
        var temporary = Path.Combine(dataRoot, "temp");
        Directory.CreateDirectory(temporary);
        Environment.SetEnvironmentVariable("TEMP", temporary);
        Environment.SetEnvironmentVariable("TMP", temporary);
        var ignored = new List<string>();
        foreach (var name in LocationOverrides)
        {
            if (string.IsNullOrWhiteSpace(Environment.GetEnvironmentVariable(name))) continue;
            ignored.Add(name);
            Environment.SetEnvironmentVariable(name, null);
        }
        return ignored;
    }
}

internal sealed class PortableFolderException(string message, Exception? inner = null) : Exception(message, inner);
