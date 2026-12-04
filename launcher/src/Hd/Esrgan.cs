using System;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Security.Cryptography;
using System.Threading;
using System.Threading.Tasks;

namespace Requiem.Launcher.Hd
{
    // Real-ESRGAN (realesrgan-ncnn-vulkan, MIT; model realesrgan-x4plus, BSD-3-Clause), which
    // enlarges the pictures on the graphics card through Vulkan: NVIDIA, AMD and Intel alike.
    //
    // It is taken from its authors' own release on GitHub, checked against the SHA-256 below,
    // and only its program, its OpenMP runtime and the one model used are kept, in
    // %LOCALAPPDATA%\Requiem\realesrgan.
    internal static class Esrgan
    {
        public const string URL =
            "https://github.com/xinntao/Real-ESRGAN/releases/download/v0.2.5.0/realesrgan-ncnn-vulkan-20220424-windows.zip";
        public const string SHA256 = "abc02804e17982a3be33675e4d471e91ea374e65b70167abc09e31acb412802d";
        public const long SIZE = 45474481; // bytes of the archive, for the progress bar
        public const string MODEL = "realesrgan-x4plus";
        private static readonly string[] FILES =
        {
            "realesrgan-ncnn-vulkan.exe", "vcomp140.dll", "models/" + MODEL + ".bin", "models/" + MODEL + ".param",
        };

        // Where it is; another folder holding the same files can be given (the command line's
        // --esrgan), for development.
        public static string Folder = Path.Combine(Paths.Data, "realesrgan");

        public static string Exe => Path.Combine(Folder, "realesrgan-ncnn-vulkan.exe");

        public static bool Installed => FILES.All(f => File.Exists(Path.Combine(Folder, f)));

        public static async Task Install(Action<double> progress, CancellationToken cancel)
        {
            if (Installed)
                return;
            string zip = Net.TempFile(".zip");
            try
            {
                long total = 0;
                await Net.Download(URL, zip, SHA256, received => progress?.Invoke(total += received), cancel);
                string temp = Folder + ".tmp";
                if (Directory.Exists(temp))
                    Directory.Delete(temp, true);
                Directory.CreateDirectory(Path.Combine(temp, "models"));
                using (ZipArchive archive = ZipFile.OpenRead(zip))
                    foreach (string wanted in FILES)
                    {
                        ZipArchiveEntry entry = archive.Entries.FirstOrDefault(e =>
                            e.FullName.Replace('\\', '/').EndsWith(wanted, StringComparison.OrdinalIgnoreCase));
                        if (entry == null)
                            throw new BridgeError("esrgan_incomplete", wanted);
                        entry.ExtractToFile(Path.Combine(temp, wanted.Replace('/', '\\')), true);
                    }
                if (Directory.Exists(Folder))
                    Directory.Delete(Folder, true);
                Directory.Move(temp, Folder);
            }
            finally
            {
                Net.Delete(zip);
            }
        }

        // Real-ESRGAN x4 over every picture of "input", into "output". "done" is called with the
        // name of each picture as soon as it is written. Below normal priority: the computer stays
        // usable. Returns the program's exit code.
        public static Task<int> Run(string input, string output, int tile, Action<string> done, CancellationToken cancel)
        {
            var info = new ProcessStartInfo(Exe)
            {
                Arguments = $"-i \"{input}\" -o \"{output}\" -n {MODEL} -m \"{Path.Combine(Folder, "models")}\" -f png -v -t {tile}",
                WorkingDirectory = Folder,
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
            };
            var process = new Process { StartInfo = info, EnableRaisingEvents = true };
            var finished = new TaskCompletionSource<int>();
            DataReceivedEventHandler line = (sender, e) =>
            {
                // "<input> -> <output> done"
                string text = e.Data;
                if (text == null || !text.EndsWith(" done"))
                    return;
                int arrow = text.LastIndexOf(" -> ", StringComparison.Ordinal);
                if (arrow < 0)
                    return;
                string written = text.Substring(arrow + 4, text.Length - arrow - 4 - 5);
                done(Path.GetFileName(written));
            };
            process.OutputDataReceived += line;
            process.ErrorDataReceived += line;
            process.Exited += (sender, e) =>
            {
                // the last lines may still be on their way: WaitForExit() drains them
                process.WaitForExit();
                finished.TrySetResult(process.ExitCode);
            };
            process.Start();
            try
            {
                process.PriorityClass = ProcessPriorityClass.BelowNormal;
            }
            catch (Exception)
            {
            }
            process.BeginOutputReadLine();
            process.BeginErrorReadLine();
            CancellationTokenRegistration stop = cancel.Register(() =>
            {
                try
                {
                    if (!process.HasExited)
                        process.Kill();
                }
                catch (Exception)
                {
                }
            });
            return finished.Task.ContinueWith(t =>
            {
                stop.Dispose();
                process.Dispose();
                cancel.ThrowIfCancellationRequested();
                return t.Result;
            });
        }

        public static string Sum(string path)
        {
            using (var sha = System.Security.Cryptography.SHA256.Create())
            using (FileStream stream = File.OpenRead(path))
                return BitConverter.ToString(sha.ComputeHash(stream)).Replace("-", "").ToLowerInvariant();
        }
    }
}
