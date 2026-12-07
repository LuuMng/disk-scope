using System.Diagnostics;
using System.IO;
using System.Security.Principal;
using System.Text;

namespace SizeGui;

public sealed record ScanOutcome(bool Ok, string Message, string TreeFile, double Seconds);

/// <summary>
/// Drives the existing console scanner. The GUI never re-implements the scan:
/// it starts <c>size.exe</c>, relays the progress lines, and reads back the
/// binary tree the CLI exports.
/// </summary>
public static class ScanRunner
{
    public static bool IsElevated()
    {
        using var identity = WindowsIdentity.GetCurrent();
        return new WindowsPrincipal(identity).IsInRole(WindowsBuiltInRole.Administrator);
    }

    public static string FindCli()
    {
        // With PublishSingleFile, AppContext.BaseDirectory points at the temp
        // extraction folder; only the exe path survives next to size.exe.
        var dir = Path.GetDirectoryName(Environment.ProcessPath) ?? AppContext.BaseDirectory;
        var candidates = new[]
        {
            Path.Combine(dir, "size.exe"),
            Path.Combine(dir, "..", "size.exe"),
            Path.Combine(dir, "..", "..", "build", "size.exe"),
        };
        foreach (var candidate in candidates)
        {
            var full = Path.GetFullPath(candidate);
            if (File.Exists(full)) return full;
        }
        return "size.exe";
    }

    /// <summary>Restarts the GUI through the UAC prompt so $MFT becomes readable.</summary>
    public static bool RelaunchElevated()
    {
        var exe = Environment.ProcessPath;
        if (string.IsNullOrEmpty(exe)) return false;
        try
        {
            Process.Start(new ProcessStartInfo(exe)
            {
                UseShellExecute = true,
                Verb = "runas",
                Arguments = $"--elevated --lang {Strings.CliLanguage}",
            });
            return true;
        }
        catch
        {
            return false;
        }
    }

    public static async Task<ScanOutcome> RunAsync(string cli, string path, bool logical,
                                                    Action<string> onProgress,
                                                    CancellationToken ct = default)
    {
        ct.ThrowIfCancellationRequested();
        // A fresh private directory with a random name: the old PID+tick file
        // name was predictable, so another process could pre-create it as a
        // link and redirect the export (CWE-377).
        var treeDir = Directory.CreateTempSubdirectory("sizegui-");
        var treeFile = Path.Combine(treeDir.FullName, "tree.bin");

        var psi = new ProcessStartInfo(cli)
        {
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8,
            StandardErrorEncoding = Encoding.UTF8,
        };
        psi.ArgumentList.Add("-m");
        psi.ArgumentList.Add("auto");
        psi.ArgumentList.Add("--progress");
        psi.ArgumentList.Add("--lang");
        psi.ArgumentList.Add(Strings.CliLanguage);
        psi.ArgumentList.Add("-t");
        psi.ArgumentList.Add("8");
        psi.ArgumentList.Add("--export");
        psi.ArgumentList.Add(treeFile);
        if (logical) psi.ArgumentList.Add("--logical");
        psi.ArgumentList.Add(path);

        var sw = Stopwatch.StartNew();
        using var process = Process.Start(psi);
        if (process is null)
            return new ScanOutcome(false, Strings.CannotStartCli, treeFile, 0);

        using var registration = ct.Register(() => TryKill(process));
        try
        {
            // stdout holds the text report; it has to be drained or the child blocks.
            var stdoutTask = process.StandardOutput.ReadToEndAsync(ct);

            var report = new StringBuilder();
            var buffer = new char[2048];
            var line = new StringBuilder();
            var read = 0;
            while ((read = await process.StandardError.ReadAsync(buffer.AsMemory(), ct)) > 0)
            {
                for (var i = 0; i < read; i++)
                {
                    var ch = buffer[i];
                    if (ch == '\r' || ch == '\n')
                    {
                        if (line.Length == 0) continue;
                        var text = line.ToString();
                        line.Clear();
                        report.AppendLine(text);
                        onProgress(text);
                    }
                    else
                    {
                        line.Append(ch);
                    }
                }
            }
            if (line.Length > 0) onProgress(line.ToString());

            await process.WaitForExitAsync(ct);
            await stdoutTask;
            sw.Stop();

            if (process.ExitCode != 0 || !File.Exists(treeFile))
            {
                var message = report.ToString().Trim();
                if (message.Length == 0) message = Strings.ExitCode(process.ExitCode);
                TryDelete(treeFile);
                return new ScanOutcome(false, message, treeFile, sw.Elapsed.TotalSeconds);
            }
            return new ScanOutcome(true, string.Empty, treeFile, sw.Elapsed.TotalSeconds);
        }
        catch (OperationCanceledException)
        {
            TryKill(process);
            TryDelete(treeFile);
            throw;
        }
        finally
        {
            sw.Stop();
        }
    }

    private static void TryKill(Process process)
    {
        try
        {
            if (!process.HasExited) process.Kill(entireProcessTree: true);
        }
        catch
        {
            // The process may have exited between the check and the kill.
        }
    }

    /// <summary>
    /// Removes scratch directories left behind by a crash. They hold a full
    /// file-name listing, so they should not pile up in <c>%TEMP%</c>.
    /// </summary>
    public static void CleanupStaleTemp()
    {
        try
        {
            var temp = Path.GetTempPath();
            foreach (var dir in Directory.EnumerateDirectories(temp, "sizegui-*"))
            {
                try
                {
                    if (DateTime.UtcNow - Directory.GetLastWriteTimeUtc(dir) <
                        TimeSpan.FromDays(7))
                        continue;
                    Directory.Delete(dir, recursive: true);
                }
                catch
                {
                    // Another instance may still own it; try again next launch.
                }
            }
        }
        catch
        {
            // An unreadable %TEMP% is not worth failing startup over.
        }
    }

    public static void TryDelete(string path)
    {
        try
        {
            if (File.Exists(path)) File.Delete(path);
            // Only tidy up the scratch directory this class created itself.
            var dir = Path.GetDirectoryName(path);
            if (dir is not null && Path.GetFileName(dir).StartsWith("sizegui-", StringComparison.Ordinal))
                Directory.Delete(dir, recursive: false);
        }
        catch
        {
            // A locked temp file is harmless; the OS cleans %TEMP% eventually.
        }
    }
}
