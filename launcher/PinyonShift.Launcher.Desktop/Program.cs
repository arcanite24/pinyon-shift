using System.Diagnostics;
using Avalonia;
using PinyonShift.Launcher.Setup;

namespace PinyonShift.Launcher.Desktop;

internal static class Program
{
    [STAThread]
    public static int Main(string[] args)
    {
        var parsed = LaunchArgs.Parse(args);
        var portable = parsed.Portable || Installation.PortableRequested;

        // Headless Quiver / RecompLauncher Easy-Setup verb: extract + verify ISO & TU4.
        if (parsed.IsHeadlessPrepare)
        {
            if (portable) Installation.PreparePortable();
            return GameInstaller.RunHeadlessPrepareAsync(
                parsed.PreparePath!,
                parsed.TitleUpdatePath,
                Installation.LauncherDirectory,
                portable,
                Console.Out,
                Console.Error,
                CancellationToken.None).GetAwaiter().GetResult();
        }

        // Headless --play verb: launch TU4 + Native ForzaTech directly without opening GUI.
        if (parsed.Play)
        {
            if (portable) Installation.PreparePortable();
            var dir = Installation.LauncherDirectory;
            var exe = GameInstaller.FindGameExecutable(dir);
            if (exe is null)
            {
                Console.Error.WriteLine("error: pinyon_shift executable not found beside launcher.");
                return 1;
            }
            var dataRoot = Installation.ResolvePreferredDataRoot(dir, portable);
            try
            {
                var startInfo = GameInstaller.CreateGameStartInfo(
                    exe,
                    dataRoot,
                    gameRootOverride: null,
                    offlineClub: GameInstaller.ReadOfflineClub(dataRoot));
                using var process = Process.Start(startInfo);
                if (process is null)
                {
                    Console.Error.WriteLine("error: failed to start pinyon_shift.");
                    return 1;
                }
                process.WaitForExit();
                return process.ExitCode;
            }
            catch (Exception error)
            {
                Console.Error.WriteLine($"error: {error.Message}");
                return 1;
            }
        }

        return BuildAvaloniaApp().StartWithClassicDesktopLifetime(args);
    }

    public static AppBuilder BuildAvaloniaApp() =>
        AppBuilder.Configure<App>().UsePlatformDetect().WithInterFont().LogToTrace();
}
